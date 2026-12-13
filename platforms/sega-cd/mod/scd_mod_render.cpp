// SEG-148-T015: see scd_mod_render.h. The rules are mod_render_adapter.hpp's (shared with the Genesis scheduled-mod host); this unit only binds them to the Sega CD scheduler and machine.
#include "mod_render_adapter.hpp"

extern "C" {
#include "scd_mod_render.h"
#include "vdp_render.h"
#include "virtual_sprite.h"
}

#include <array>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

namespace ra = segarecomp::render_adapter;

ScdModScheduler *g_scheduler = nullptr;
SegaModProvider g_wrapped{};

bool bind_in_render() { return g_scheduler != nullptr && g_scheduler->in_callback != 0U && g_scheduler->phase == SEGA_MOD_PHASE_RENDER; }
void bind_fault(const char *cause) { scd_mod_fault_current(cause); }
bool bind_granted(unsigned capability) { return g_scheduler != nullptr && sega_mod_is_granted(&g_scheduler->host, capability); }
bool bind_callback_ok() { return g_scheduler->fault_status == SEGA_MOD_OK && g_scheduler->external_cause == nullptr; }
bool bind_usable() { return g_scheduler != nullptr && g_scheduler->machine != nullptr && g_scheduler->fault.faulted == 0U && g_scheduler->disabled == 0U; }
bool bind_exact() { return g_scheduler != nullptr && g_scheduler->exact_frame != 0U; }
int bind_present(const ra::ExactFrame &f) {
  ScdModExactFrame ef{};
  ef.work_ram = f.work_ram;
  ef.vram = f.vram;
  ef.lines = f.lines;
  ef.line_count = f.line_count;
  ef.width = f.width; ef.height = f.height; ef.side = f.side; ef.requested = f.requested;
  // a journaled frame hands out the journal's frame-start VRAM (the producer's frame->vram), any other the onset's VRAM: never claimed as frame-start
  ef.flags = f.vram != nullptr && f.vram == scd_vdp_present_frame_start_vram(g_scheduler->machine) ? SEGA_GEN_FRAME_VRAM_FRAME_START : 0U;
  return scd_mod_scheduler_present(g_scheduler, &ef);
}
// The ordinary render callback of guest frame N runs at the onset that ends frame N, before that onset's presentation; the frame presented there is onset N + 1 (ScdMachine::vdp_frames once the onset was
// processed). A callback of any other frame (a restore, a rewind, a skipped onset) is never served.
bool bind_epoch_current(std::uint64_t frame) { return g_scheduler != nullptr && g_scheduler->machine != nullptr && frame + 1U == g_scheduler->machine->vdp_frames; }
const std::uint8_t *bind_render_copy() { return g_scheduler->render_ram_valid != 0U ? g_scheduler->render_ram : nullptr; }
const GenesisFrameExtension *bind_target() { return g_scheduler != nullptr && g_scheduler->machine != nullptr ? scd_vdp_present_extension(g_scheduler->machine) : nullptr; }

ra::Binding sega_cd_binding() {
  ra::Binding b;
  b.in_render = bind_in_render; b.fault = bind_fault; b.granted = bind_granted; b.callback_ok = bind_callback_ok; b.usable = bind_usable; b.exact = bind_exact; b.present = bind_present;
  b.epoch_current = bind_epoch_current; b.render_copy = bind_render_copy; b.target = bind_target;
  return b;
}

// ---- the headless presentation target ----
constexpr std::size_t kRecordedFramesMax = 256U;
constexpr std::size_t kScenesMax = 64U;
struct Recorded {
  std::uint64_t onset = 0;
  GenesisExtensionResult result{};
  bool journal = false;              // SEG-148-T015: the frame had a VRAM journal
  std::uint32_t journal_bytes = 0;   // its active-display VRAM byte writes
};
struct Headless {
  bool attached = false;
  std::uint32_t margin = 0;
  std::string dir;
  GenesisFrameExtension ext{};
  std::vector<std::uint8_t> surface = std::vector<std::uint8_t>(GENESIS_EXT_SURFACE_BYTES);
  std::vector<std::uint8_t> classes = std::vector<std::uint8_t>(static_cast<std::size_t>(GENESIS_EXT_MAX_WIDTH) * GENESIS_FRAME_MAX_HEIGHT);
  std::array<std::uint8_t, GENESIS_COMPAT_RAM_BYTES> compat_ram{};
  std::vector<std::uint8_t> overlay = std::vector<std::uint8_t>(GENESIS_COMPAT_OVERLAY_BYTES);
  std::vector<std::uint8_t> layers = std::vector<std::uint8_t>(GENESIS_COMPAT_LAYER_BYTES);
  GenesisVirtualSpriteSet set{};
  std::unique_ptr<GenesisVdpFrameAux> aux = std::make_unique<GenesisVdpFrameAux>();
  std::unique_ptr<GenesisFrameArtifact> scratch = std::make_unique<GenesisFrameArtifact>();
  std::vector<std::uint8_t> composed = std::vector<std::uint8_t>(GENESIS_EXT_SURFACE_BYTES);
  bool composed_valid = false;
  std::vector<Recorded> frames;   // the first kRecordedFramesMax presented frames, in order
  // Whole-run aggregates of every presented frame (never truncated; a rewind's replayed frames are presented, and counted, again). Fixed size: no growth per frame.
  std::uint64_t presented = 0, by_status[4] = {}, authored = 0, approximate = 0, served[3] = {}, declined = 0, decline_reasons[8] = {};
  std::uint64_t journal_frames = 0, active_frames = 0, active_total = 0, active_max = 0;
  struct Scene {
    char token[GENESIS_COMPAT_SCENE_MAX + 1] = {};
    std::uint64_t frames = 0, declines = 0;
  };
  std::array<Scene, kScenesMax> scenes{};
  std::size_t scene_count = 0;
  std::uint64_t scenes_untracked = 0;   // frames whose scene token arrived after kScenesMax distinct ones
  FILE *jsonl = nullptr;                // <dir>/present.jsonl: one line per presented frame, streamed
};
Headless *g_headless = nullptr;

int headless_plan(void *ctx, unsigned, unsigned, unsigned *side_out) {
  const Headless *h = static_cast<const Headless *>(ctx);
  *side_out = h->margin != 0U ? h->margin : 16U;   // Original: a production-only margin (nothing of it is shown: extension_shown = 0), as the viewer's legacy plan for a verified HUD
  return 0;
}

// The viewer's compositor call (viewer_sdl3.c viewer_vsprite_compose) without a window: every planned column is presented.
int headless_compose(void *ctx, const GenesisVirtualSpriteSet *set, unsigned host_flags, const std::uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster, const GenesisFrameArtifact *native,
                     const std::uint8_t *surface, const std::uint8_t *classes, unsigned side, int shift, GenesisVirtualSpriteOutcome *out) {
  Headless *h = static_cast<Headless *>(ctx);
  GenesisVirtualSpriteReport report{};
  h->composed_valid = false;
  if (genesis_vdp_produce_frame_raster_presented_aux(vram, raster, h->scratch.get(), h->aux.get()) != 0) return -1;
  GenesisVirtualSpriteSurface target{};
  target.rgb = surface;
  target.side = side;
  target.visible = h->ext.extension_shown != 0U ? side : 0U;
  target.layer = classes;
  target.shift = shift;
  if (genesis_virtual_sprites_compose_wide(set, host_flags, vram, native, h->aux.get(), &target, h->composed.data(), h->composed.size(), &report) != 0) return -1;
  h->composed_valid = true;
  out->space = set->space;
  out->pixels_left_verified = report.pixels_left_verified;
  out->pixels_left_authored = report.pixels_left_authored;
  out->pixels_right_verified = report.pixels_right_verified;
  out->pixels_right_authored = report.pixels_right_authored;
  out->status = report.status;
  out->reason = report.reason;
  out->index = report.reject_index;
  out->commands = report.commands;
  out->pixels_verified = report.pixels_drawn_verified;
  out->pixels_authored = report.pixels_drawn_authored;
  out->rows_over_sprite_limit = report.rows_over_sprite_limit;
  out->rows_over_cell_budget = report.rows_over_cell_budget;
  return 0;
}

// One presented frame as a compact JSON object (the `frames` entries of MOD_SUMMARY and the lines of present.jsonl).
void write_frame(FILE *out, const Recorded &f) {
  const GenesisExtensionResult &r = f.result;
  char scene[GENESIS_COMPAT_SCENE_MAX + 1] = {};
  std::memcpy(scene, r.scene, GENESIS_COMPAT_SCENE_MAX);   // a validated token ([a-z0-9_-]) or empty
  std::fprintf(out, "{\"onset\":%llu,\"status\":%u,\"reason\":%u,\"flags\":%u,\"side\":%u,\"width\":%u,\"height\":%u,\"shift\":%d,\"compat_accepted\":%u,\"compat_reason\":%u,\"authored\":%u,\"scene\":\"%s\","
                    "\"overlay\":[%u,%u],\"layers\":%u,\"vsprite\":{\"status\":%u,\"reason\":%u,\"commands\":%u,\"authored\":%u,\"verified\":%u},\"authored_rows\":%u,\"plane_authored_rows\":[%u,%u],\"approximate_rows\":[%u,%u],\"sprites_suppressed\":%u,\"active_vram_writes\":%s}",
               static_cast<unsigned long long>(f.onset), static_cast<unsigned>(r.status), static_cast<unsigned>(r.reason), static_cast<unsigned>(r.flags), static_cast<unsigned>(r.side),
               static_cast<unsigned>(r.native_w), static_cast<unsigned>(r.native_h), static_cast<int>(r.shift), static_cast<unsigned>(r.compat_accepted), static_cast<unsigned>(r.compat_reason),
               static_cast<unsigned>(r.authored), scene, static_cast<unsigned>(r.overlay_w), static_cast<unsigned>(r.overlay_h), static_cast<unsigned>(r.layer_count), static_cast<unsigned>(r.vsprite.status),
               static_cast<unsigned>(r.vsprite.reason), static_cast<unsigned>(r.vsprite.commands), static_cast<unsigned>(r.vsprite.pixels_authored), static_cast<unsigned>(r.vsprite.pixels_verified),
               static_cast<unsigned>(r.authored_row_count), static_cast<unsigned>(r.plane_authored_row_count[0]),
               static_cast<unsigned>(r.plane_authored_row_count[1]), static_cast<unsigned>(r.approximate_row_count[0]), static_cast<unsigned>(r.approximate_row_count[1]), static_cast<unsigned>(r.sprites_suppressed), f.journal ? std::to_string(f.journal_bytes).c_str() : "null");
}

// Adds one presented frame to the whole-run aggregates. `current`: the extension result is this frame's own (a provider's contribution is counted only then).
void count_frame(Headless &h, const Recorded &f, bool current) {
  const GenesisExtensionResult &r = f.result;
  ++h.presented;
  ++h.by_status[r.status < 4U ? r.status : 0U];
  if (f.journal) {
    ++h.journal_frames;
    h.active_total += f.journal_bytes;
    if (f.journal_bytes != 0U) ++h.active_frames;
    if (f.journal_bytes > h.active_max) h.active_max = f.journal_bytes;
  }
  if (!current) return;
  const bool produced = r.status == GENESIS_EXT_AVAILABLE || r.status == GENESIS_EXT_PARTIAL;
  if (produced && r.authored != 0U) ++h.authored;
  if (produced && r.approximate_row_count[0] + r.approximate_row_count[1] != 0) ++h.approximate;   // SEG-148-T019: frames that presented approximate scenery
  if (produced) {
    // SEG-148-T015: a replacement withdrawn whole (ADR 0360) served no HUD and no sprites
    if (r.replacement_withdrawn == 0U && (r.compat_accepted & GENESIS_COMPAT_HUD) != 0U) ++h.served[0];
    if ((r.compat_accepted & GENESIS_COMPAT_SCENERY) != 0U) ++h.served[1];
    if (r.replacement_withdrawn == 0U && (r.compat_accepted & GENESIS_COMPAT_SPRITES) != 0U) ++h.served[2];
  }
  const bool declined = r.compat_reason != 0U;
  if (declined) {
    ++h.declined;
    ++h.decline_reasons[r.compat_reason < 7U ? r.compat_reason : 7U];
  }
  char token[GENESIS_COMPAT_SCENE_MAX + 1] = {};
  std::memcpy(token, r.scene, GENESIS_COMPAT_SCENE_MAX);
  std::size_t i = 0;
  while (i < h.scene_count && std::strcmp(h.scenes[i].token, token) != 0) ++i;
  if (i == h.scene_count) {
    if (h.scene_count == kScenesMax) {
      ++h.scenes_untracked;
      return;
    }
    std::memcpy(h.scenes[h.scene_count++].token, token, sizeof token);
  }
  ++h.scenes[i].frames;
  if (declined) ++h.scenes[i].declines;
}

void write_file(const std::string &path, const std::uint8_t *data, std::size_t size) {
  if (FILE *f = std::fopen(path.c_str(), "wb"); f != nullptr) {
    (void)std::fwrite(data, 1U, size, f);
    std::fclose(f);
  }
}

}  // namespace

extern "C" {

void scd_mod_render_prepare(ScdModScheduler *scheduler, ScdModConfig *config) {
  g_scheduler = scheduler;
  ra::bind(sega_cd_binding(), config->provider->phase);
  std::memcpy(&g_wrapped, config->provider, config->provider->size < sizeof g_wrapped ? config->provider->size : sizeof g_wrapped);   // a smaller table is refused by the negotiation (E_ABI_TABLE_SIZE), never read past
  g_wrapped.phase = ra::wrapped_phase;
  config->provider = &g_wrapped;
  config->render_api = ra::render_api();
  config->vdp_helpers = ra::vdp_helpers();
}

int scd_mod_render_attached(ScdMachine *machine) {
  const unsigned caps = ra::compat_caps(bind_granted);
  if ((caps & (GENESIS_CAP_OVERLAY_RGBA | GENESIS_CAP_SCENERY_WORDS)) == 0U) return 1;
  machine->mod_present_compat = ra::compat_table();
  machine->mod_present_caps = caps;
  return 0;
}

void scd_mod_render_frame_done(ScdMachine *machine, std::uint64_t frame) {
  GenesisFrameExtension *ext = scd_vdp_present_extension(machine);
  if (ext == nullptr || ext->compat != ra::compat_table() || ext->compat_ram == nullptr) return;
  std::memcpy(ext->compat_ram, machine->work_ram, GENESIS_COMPAT_RAM_BYTES);   // after this onset's frame-end: the state the frame presented at this onset is a picture of
  ext->compat_ram_stamp = frame + 1U;                                           // the onset number that presentation carries (scd_present_frame checks it)
}

int scd_mod_render_headless(ScdMachine *machine, std::uint32_t margin, const char *dir) {
  if (margin > GENESIS_EXT_MAX_SIDE || (margin != 0U && margin < 8U) || machine->mod_present_compat == nullptr) return 1;
  static Headless headless;
  Headless *h = &headless;
  h->attached = true;
  h->margin = margin;
  h->dir = dir != nullptr ? dir : "";
  if (!h->dir.empty() && (h->jsonl = std::fopen((h->dir + "/present.jsonl").c_str(), "wb")) == nullptr) return 1;   // fail closed: the requested per-frame record cannot be written
  GenesisFrameExtension &e = h->ext;
  std::memset(&e, 0, sizeof e);
  e.producer = genesis_vdp_produce_extension;
  e.plan = headless_plan;
  e.plan_ctx = h;
  e.pixels = h->surface.data();
  e.capacity = h->surface.size();
  e.classes = h->classes.data();
  e.classes_capacity = h->classes.size();
  e.vsprite_set = &h->set;
  e.vsprite_compose = headless_compose;
  e.vsprite_ctx = h;
  // The viewer's attach (genesis_sdl3_viewer_attach_native_compat + the trusted scheduled-mod flag) for a fixed margin.
  const unsigned caps = machine->mod_present_caps;
  const unsigned components = ((caps & GENESIS_CAP_SCENERY_WORDS) != 0U ? GENESIS_COMPAT_SCENERY : 0U) | ((caps & GENESIS_CAP_OVERLAY_RGBA) != 0U ? GENESIS_COMPAT_HUD | GENESIS_COMPAT_SPRITES : 0U);
  e.compat = machine->mod_present_compat;
  e.compat_state = nullptr;
  e.compat_caps = caps;
  e.compat_private_words = 1U;
  e.compat_components = margin != 0U ? components : components & (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SPRITES);   // Original: the HUD and the in-picture sprites only
  e.extension_shown = margin != 0U ? 1U : 0U;
  e.request = margin != 0U ? static_cast<std::uint8_t>(GENESIS_EXT_MODE_SPRITES) : (e.compat_components & GENESIS_COMPAT_HUD) != 0U ? static_cast<std::uint8_t>(GENESIS_EXT_MODE_BACKGROUNDS) : 0U;
  e.compat_ram = h->compat_ram.data();
  e.overlay_rgba = h->overlay.data();
  e.layer_rgba = h->layers.data();
  g_headless = h;
  if (scd_vdp_present_enable(machine) != 0 || scd_vdp_present_set_extension(machine, &e) != 0) return 1;
  return 0;
}

void scd_mod_render_headless_collect(ScdMachine *machine) {
  Headless *h = g_headless;
  if (h == nullptr) return;
  std::uint64_t onset = 0;
  const GenesisFrameArtifact *native = scd_vdp_present_take(machine, &onset);
  if (native == nullptr) return;
  const GenesisExtensionResult &r = h->ext.result;
  Recorded rec;
  rec.onset = onset;
  rec.result = r;
  rec.journal = scd_vdp_present_journal(machine, &rec.journal_bytes) != 0;
  const bool produced = r.sequence == onset && (r.status == GENESIS_EXT_AVAILABLE || r.status == GENESIS_EXT_PARTIAL);
  if (!produced) rec.result.status = r.sequence == onset ? r.status : static_cast<std::uint8_t>(GENESIS_EXT_NONE);
  if (h->frames.size() < kRecordedFramesMax) h->frames.push_back(rec);
  count_frame(*h, rec, r.sequence == onset);
  if (h->jsonl != nullptr) {
    write_frame(h->jsonl, rec);
    std::fputc('\n', h->jsonl);
  }
  if (h->dir.empty() || !produced) return;
  const std::size_t width = static_cast<std::size_t>(r.native_w) + 2U * r.side, bytes = width * r.native_h * 3U;
  const bool sprites = h->composed_valid && r.vsprite.status == GENESIS_VSPRITE_STATUS_COMPOSED;
  if (bytes != 0U && bytes <= h->surface.size()) write_file(h->dir + "/present_" + std::to_string(onset) + ".rgb", sprites ? h->composed.data() : h->surface.data(), bytes);
  if (r.overlay_w != 0U && r.overlay_h != 0U) write_file(h->dir + "/hud_" + std::to_string(onset) + ".rgba", h->overlay.data(), static_cast<std::size_t>(r.overlay_w) * r.overlay_h * 4U);
  h->composed_valid = false;
}

void scd_mod_render_summary(FILE *out) {
  Headless *h = g_headless;
  if (h == nullptr) return;
  const char *record = "none";   // present.jsonl: not requested / complete / a write failed (never silently truncated)
  if (h->jsonl != nullptr) {
    const bool bad = std::ferror(h->jsonl) != 0;
    record = std::fclose(h->jsonl) != 0 || bad ? "failed" : "ok";
    h->jsonl = nullptr;
  }
  // SEG-148-T015: the VRAM journal per frame ("active_vram_writes": active-display VRAM byte writes, null when the frame had no journal), the overflows, and the Word RAM copies of frame.word_ram
  std::fprintf(out, ",\"present\":{\"margin\":%u,\"exact_calls\":%llu,\"active_vram_writes_total\":%llu,\"journal_overflows\":%llu,\"journal_declines\":%llu,\"word_ram_snapshots\":%llu,\"word_ram_snapshots_unowned\":%llu,\"frames\":[",
               static_cast<unsigned>(h->margin), static_cast<unsigned long long>(g_scheduler != nullptr ? g_scheduler->exact_calls : 0U), static_cast<unsigned long long>(h->active_total),
               static_cast<unsigned long long>(g_scheduler != nullptr && g_scheduler->machine != nullptr ? scd_vdp_present_journal_overflows(g_scheduler->machine) : 0U),
               static_cast<unsigned long long>(g_scheduler != nullptr && g_scheduler->machine != nullptr ? scd_vdp_present_journal_declines(g_scheduler->machine) : 0U),
               static_cast<unsigned long long>(g_scheduler != nullptr ? g_scheduler->word_snaps : 0U), static_cast<unsigned long long>(g_scheduler != nullptr ? g_scheduler->word_snaps_unowned : 0U));
  for (std::size_t i = 0; i < h->frames.size(); ++i) {
    if (i != 0U) std::fputc(',', out);
    write_frame(out, h->frames[i]);
  }
  // The whole-run aggregates (every presented frame, whatever the length of `frames`).
  const auto u = [](std::uint64_t v) { return static_cast<unsigned long long>(v); };
  std::fprintf(out, "],\"frames_recorded_max\":%llu,\"totals\":{\"presented\":%llu,\"status\":{\"none\":%llu,\"unavailable\":%llu,\"partial\":%llu,\"available\":%llu},\"authored\":%llu,\"approximate\":%llu,"
                    "\"served\":{\"hud\":%llu,\"scenery\":%llu,\"sprites\":%llu},\"declined\":%llu,\"decline_reasons\":{\"stale_state\":%llu,\"unsupported_scene\":%llu,\"bad_state\":%llu,"
                    "\"bad_scroll\":%llu,\"fault\":%llu,\"mismatch\":%llu,\"other\":%llu},\"journal\":{\"frames\":%llu,\"frames_with_active_writes\":%llu,\"active_writes_total\":%llu,\"active_writes_max\":%llu,"
                    "\"overflows\":%llu},\"word_ram_snapshots\":{\"owned\":%llu,\"unowned\":%llu},\"scenes\":[",
               u(kRecordedFramesMax), u(h->presented), u(h->by_status[0]), u(h->by_status[1]), u(h->by_status[2]), u(h->by_status[3]), u(h->authored), u(h->approximate), u(h->served[0]), u(h->served[1]), u(h->served[2]),
               u(h->declined), u(h->decline_reasons[1]), u(h->decline_reasons[2]), u(h->decline_reasons[3]), u(h->decline_reasons[4]), u(h->decline_reasons[5]), u(h->decline_reasons[6]), u(h->decline_reasons[7]),
               u(h->journal_frames), u(h->active_frames), u(h->active_total), u(h->active_max),
               u(g_scheduler != nullptr && g_scheduler->machine != nullptr ? scd_vdp_present_journal_overflows(g_scheduler->machine) : 0U),
               u(g_scheduler != nullptr ? g_scheduler->word_snaps - g_scheduler->word_snaps_unowned : 0U), u(g_scheduler != nullptr ? g_scheduler->word_snaps_unowned : 0U));
  for (std::size_t i = 0; i < h->scene_count; ++i)
    std::fprintf(out, "%s{\"scene\":\"%s\",\"frames\":%llu,\"declines\":%llu}", i != 0U ? "," : "", h->scenes[i].token, u(h->scenes[i].frames), u(h->scenes[i].declines));
  std::fprintf(out, "],\"scenes_untracked\":%llu},\"present_record\":\"%s\"}", u(h->scenes_untracked), record);
}

}  // extern "C"
