// SEG-148-T015: the ONE Genesis VDP presentation adapter (platforms/genesis/viewer/mod_render_adapter.hpp) driven through the Sega CD mod host (scd_mod_render.cpp + the Sega CD scheduler + the real
// Sega CD presentation seam scd_present_frame) and through the Genesis scheduled-mod host (mod_capture.cpp, compiled as a played native program is), with the SAME synthetic provider compiled for each
// platform (tests/fixtures/mod_sdk/widescreen_artist.h).
//
//   sega_cd        the presented frame of a synthetic Sega CD machine (tests/sega_cd_mod_rig.hpp) with a known VDP state: the side columns, the virtual sprite, the HUD (whose colour carries the work-RAM byte the
//                  provider saw) are checked against values computed here from the VDP state and the documented colour scaling (3-bit channel c -> c * 255 / 7), never against output of the code under test;
//                  one exact-frame callback per presented frame; Original; a placement made for another margin withdraws the windows with it.
//   parity         the same frame (raster state, VRAM, native picture and work-RAM copy captured inside the Sega CD production) produced through the Genesis host: identical result, surface, HUD and sprites.
//   ordinary       an ordinary (not exact-frame) provider on the Sega CD: its output is served for the frame presented at the onset that ran it.
//   capability     overlay / scenery / frame.vdp without the adapter or without the grant: refused or a capability fault; an optional frame.vdp is inconsistent.
//   minor6         a provider built for ABI 2 minor 6 still builds (placeholders) and runs.
//   approximate    (SEG-148-T019, ADR 0362) scenery_approximate per plane and row: pixels unchanged, credit withheld for exactly the marked plane rows, negatives, both hosts.
//   columns        (ADR 0380) scenery_column_scroll: the values reach the producer of exactly that frame; range, phase and capability refusals.
//   vanilla        the native frame and the guest state are those of the same machine without a mod.
//   journal        (ADR 0358) the active-display VRAM journal of the Sega CD presentation: a write-then-restore is journaled while the endpoint comparison sees nothing, a 68K->VDP DMA is spread over
//                  the lines of the slot model, a vertical-blank write is not journaled, an overflow leaves the frame without a journal, and the native frames equal those of an unmodded machine.
//   bound          view_bound: the HUD and sprites bound to a placement go with it (Sega CD composed pixels and one Genesis frame); unbound output stays.
//   suppress       (ADR 0360) suppress_sprites: named sprite-table entries leave the presented picture and margins only; overlap, priority, limits, every withdrawal, range faults, Genesis parity.
//   word_ram       frame.word_ram: the render-phase Word RAM copy (its value is the one at frame-end), unavailability when the graphics side owns Word RAM (a stamp scene: the provider declines and
//                  the frame presents natively, truthfully reported), 1M main bank, the declaration limits.
// No ROM, BIOS, disc or commercial byte; no SDL; no wall clock.
#include "sega_cd_mod_rig.hpp"

extern "C" {
#include "scd_mod_render.h"
#include "vdp_render.h"
#include "virtual_sprite.h"
int segarecomp_capture_mod_begin(GenesisRuntime *runtime);
void segarecomp_capture_mod_end(GenesisRuntime *runtime);
const GenesisNativeCompat *segarecomp_patch_provider(void **state_out);
const SegaModProvider *widescreen_scd_provider(void **state_out);
const SegaModProvider *scd_minor6_provider(void **state_out);
typedef struct WidescreenState {
  unsigned calls, views, overlay_status, scenery_status;
  uint64_t last_frame;
  uint32_t last_side, last_flags, last_requested, margin_seen;
  int mode;
  int word_status;
  uint32_t word_value;
  uint32_t suppress_count;
  uint8_t suppress[4];
  int suppress_status;
  uint32_t both_planes, approx_planes, approx_from[2], approx_to[2], generic_b, approx_probe, approx_rows, approx_bytes, approx_last;
  int approx_status;
  uint32_t column_probe;   // ADR 0380, the layout of widescreen_artist.h
  int column_status;
} WidescreenState;
extern WidescreenState g_widescreen_scd, g_widescreen_gen;
extern unsigned g_scd_minor6_calls, g_scd_minor6_audio_null, g_scd_minor6_placeholders_null;
}

#include <array>
#include <cstdio>
#include <filesystem>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

int failures = 0;
void check(bool ok, const std::string &label) {
  if (!ok) {
    std::printf("FAIL: %s\n", label.c_str());
    ++failures;
  }
}
constexpr uint64_t cap(unsigned id) { return UINT64_C(1) << id; }
constexpr uint32_t bit(uint32_t phase) { return 1U << phase; }
constexpr uint32_t kAllPhases = bit(SEGA_MOD_PHASE_RESET) | bit(SEGA_MOD_PHASE_FRAME_BEGIN) | bit(SEGA_MOD_PHASE_INPUT) | bit(SEGA_MOD_PHASE_POST_INPUT) | bit(SEGA_MOD_PHASE_FRAME_END) | bit(SEGA_MOD_PHASE_RENDER);
constexpr uint64_t kExactCaps = cap(SEGA_MOD_CAP_FRAME_VDP) | cap(SEGA_MOD_CAP_FRAME_WORK_RAM) | cap(SEGA_MOD_CAP_SCENERY_WORDS) | cap(SEGA_MOD_CAP_OVERLAY_RGBA);
constexpr unsigned kSide = 32U;

// The synthetic VDP state: H40, display on, plane A $C000, plane B $E000, sprites $F000, horizontal scroll $FC00 (all zero), 64 x 32 planes. Plane A's name table is all tile 0 (transparent), so the picture is the
// backdrop (CRAM 0). Tile 2 is colour 2 everywhere, tile 3 colour 3. CRAM words: 0000 BBB0 GGG0 RRR0.
constexpr uint16_t kCram0 = 0x0000U, kCram2 = 0x0246U, kCram3 = 0x0A42U;
void set_vdp(ScdMachine *m) {
  GenesisRuntime *host = static_cast<GenesisRuntime *>(m->vdp_host);
  GenesisVdpState &v = host->devices.vdp;
  std::memset(v.vram, 0, sizeof v.vram);
  std::memset(v.cram, 0, sizeof v.cram);
  std::memset(v.vsram, 0, sizeof v.vsram);
  v.registers[0] = 0x04U; v.registers[1] = 0x44U; v.registers[2] = 0x30U; v.registers[4] = 0x07U; v.registers[5] = 0x78U; v.registers[7] = 0x00U;
  v.registers[11] = 0x00U; v.registers[12] = 0x81U; v.registers[13] = 0x3FU; v.registers[15] = 0x02U; v.registers[16] = 0x01U;
  std::memset(&v.vram[0x40], 0x22, 32U);
  std::memset(&v.vram[0x60], 0x33, 32U);
  const auto put = [&](unsigned index, uint16_t word) { v.cram[2U * index] = static_cast<uint8_t>(word >> 8); v.cram[2U * index + 1U] = static_cast<uint8_t>(word); };
  put(0U, kCram0); put(2U, kCram2); put(3U, kCram3);
}
// The documented 3-bit channel scaling (c * 255 / 7), computed here independently of the renderer.
std::array<uint8_t, 3> rgb_of(uint16_t word) {
  const auto level = [](unsigned c) { return static_cast<uint8_t>(c * 255U / 7U); };
  return {level((word >> 1) & 7U), level((word >> 5) & 7U), level((word >> 9) & 7U)};
}

// One presentation target, configured as the viewer's trusted scheduled-mod attach configures one (genesis_sdl3_viewer_attach_scheduled_mod_compat), plus a compositor that presents every planned column and
// snapshots the producer's inputs of the frame it composes.
struct Target {
  GenesisFrameExtension ext{};
  unsigned side = kSide;
  std::vector<uint8_t> surface = std::vector<uint8_t>(GENESIS_EXT_SURFACE_BYTES), classes = std::vector<uint8_t>(static_cast<std::size_t>(GENESIS_EXT_MAX_WIDTH) * GENESIS_FRAME_MAX_HEIGHT);
  std::vector<uint8_t> compat_ram = std::vector<uint8_t>(GENESIS_COMPAT_RAM_BYTES), overlay = std::vector<uint8_t>(GENESIS_COMPAT_OVERLAY_BYTES), layers = std::vector<uint8_t>(GENESIS_COMPAT_LAYER_BYTES);
  std::unique_ptr<GenesisVirtualSpriteSet> set = std::make_unique<GenesisVirtualSpriteSet>();
  std::unique_ptr<GenesisVdpFrameAux> aux = std::make_unique<GenesisVdpFrameAux>();
  std::unique_ptr<GenesisFrameArtifact> scratch = std::make_unique<GenesisFrameArtifact>();
  std::vector<uint8_t> composed = std::vector<uint8_t>(GENESIS_EXT_SURFACE_BYTES);
  // the producer's inputs of the last composed frame
  std::unique_ptr<GenesisRasterFrameState> raster = std::make_unique<GenesisRasterFrameState>();
  std::vector<uint8_t> vram = std::vector<uint8_t>(GENESIS_VDP_VRAM_BYTES);
  std::unique_ptr<GenesisFrameArtifact> native = std::make_unique<GenesisFrameArtifact>();
  std::vector<uint8_t> work_ram = std::vector<uint8_t>(GENESIS_COMPAT_RAM_BYTES);
  unsigned composes = 0;

  static int plan(void *ctx, unsigned, unsigned, unsigned *side_out) {
    *side_out = static_cast<Target *>(ctx)->side;
    return 0;
  }
  static int compose(void *ctx, const GenesisVirtualSpriteSet *s, unsigned host_flags, const uint8_t vram_in[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster_in, const GenesisFrameArtifact *native_in,
                     const uint8_t *surface_in, const uint8_t *classes_in, unsigned side, int shift, GenesisVirtualSpriteOutcome *out) {
    Target *t = static_cast<Target *>(ctx);
    ++t->composes;
    std::memcpy(t->raster.get(), raster_in, sizeof *t->raster);
    std::memcpy(t->vram.data(), vram_in, t->vram.size());
    std::memcpy(t->native.get(), native_in, sizeof *t->native);
    if (t->ext.compat_ram != nullptr) std::memcpy(t->work_ram.data(), t->ext.compat_ram, t->work_ram.size());
    if (genesis_vdp_produce_frame_raster_presented_aux(vram_in, raster_in, t->scratch.get(), t->aux.get()) != 0) return -1;
    GenesisVirtualSpriteSurface target{};
    target.rgb = surface_in; target.side = side; target.visible = t->ext.extension_shown != 0U ? side : 0U; target.layer = classes_in; target.shift = shift;
    GenesisVirtualSpriteReport report{};
    if (genesis_virtual_sprites_compose_wide(s, host_flags, vram_in, native_in, t->aux.get(), &target, t->composed.data(), t->composed.size(), &report) != 0) return -1;
    out->space = s->space; out->status = report.status; out->reason = report.reason; out->index = report.reject_index; out->commands = report.commands;
    out->pixels_verified = report.pixels_drawn_verified; out->pixels_authored = report.pixels_drawn_authored;
    out->pixels_left_verified = report.pixels_left_verified; out->pixels_left_authored = report.pixels_left_authored; out->pixels_right_verified = report.pixels_right_verified; out->pixels_right_authored = report.pixels_right_authored;
    out->rows_over_sprite_limit = report.rows_over_sprite_limit; out->rows_over_cell_budget = report.rows_over_cell_budget;
    return 0;
  }
  void attach(const GenesisNativeCompat *table, unsigned caps) {
    std::memset(&ext, 0, sizeof ext);
    ext.producer = genesis_vdp_produce_extension;
    ext.plan = plan; ext.plan_ctx = this;
    ext.pixels = surface.data(); ext.capacity = surface.size();
    ext.classes = classes.data(); ext.classes_capacity = classes.size();
    ext.vsprite_set = set.get(); ext.vsprite_compose = compose; ext.vsprite_ctx = this;
    ext.compat = table; ext.compat_state = nullptr; ext.compat_caps = caps; ext.compat_private_words = 1U;
    wide();
    ext.compat_ram = compat_ram.data();
    ext.overlay_rgba = overlay.data(); ext.layer_rgba = layers.data();
  }
  void wide() { side = kSide; ext.extension_shown = 1U; ext.compat_components = GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_SPRITES; ext.request = GENESIS_EXT_MODE_SPRITES; }
  void original() { side = 16U; ext.extension_shown = 0U; ext.compat_components = GENESIS_COMPAT_HUD | GENESIS_COMPAT_SPRITES; ext.request = GENESIS_EXT_MODE_BACKGROUNDS; }
  std::array<uint8_t, 3> pixel(const std::vector<uint8_t> &rgb, unsigned x, unsigned y) const {
    const std::size_t at = (static_cast<std::size_t>(y) * (320U + 2U * ext.result.side) + x) * 3U;
    return {rgb[at], rgb[at + 1U], rgb[at + 2U]};
  }
};

// The work-RAM byte $10 at the end of each frame (what the frame-end copy holds); the scheduler's frame observer also feeds the adapter's copy.
std::map<uint64_t, uint8_t> g_ram10;
void frame_done(void *context, uint64_t frame) {
  ScdMachine *m = static_cast<ScdMachine *>(context);
  scd_mod_render_frame_done(m, frame);
  g_ram10[frame] = m->work_ram[0x10];
}

struct Session {
  scd_rig::Machine machine;
  std::unique_ptr<ScdModScheduler> sched = std::make_unique<ScdModScheduler>();
  ScdModConfig config{};
  std::string rejection;
  bool init(const SegaModProvider *provider, uint64_t required, uint64_t optional, bool adapter) {
    if (!machine.init()) return false;
    set_vdp(machine.m.get());
    config.mod_id = "widescreen";
    config.identity_sha256[0] = 0x15;
    config.provider = provider;
    config.phase_mask = kAllPhases;
    config.required[0] = required;
    config.optional[0] = optional;
    if (config.frame_done == nullptr) config.frame_done = frame_done;
    config.frame_done_context = machine.m.get();
    if (adapter) scd_mod_render_prepare(sched.get(), &config);
    const char *why = "";
    const bool ok = scd_mod_scheduler_attach(sched.get(), machine.m.get(), &config, &why) == 0;
    rejection = why;
    return ok;
  }
  ~Session() { scd_mod_scheduler_detach(sched.get()); }
};

bool equal_rgb(const std::array<uint8_t, 3> &a, const std::array<uint8_t, 3> &b) { return a == b; }
std::string text(const std::array<uint8_t, 3> &c) { char b[32]; std::snprintf(b, sizeof b, "%u,%u,%u", c[0], c[1], c[2]); return b; }

void sega_cd_and_parity() {
  g_widescreen_scd = WidescreenState{};
  g_ram10.clear();
  auto s = std::make_unique<Session>();
  check(s->init(widescreen_scd_provider(nullptr), kExactCaps, 0U, true), "the exact-frame Sega CD provider attaches with the presentation adapter: " + s->rejection);
  ScdMachine *m = s->machine.m.get();
  check(s->sched->exact_frame == 1U && s->sched->features.render != nullptr && s->sched->features.vdp != nullptr && s->sched->features.frame == nullptr, "render API and VDP helpers published; no frame view outside the callback");
  check(scd_mod_render_attached(m) == 0 && m->mod_present_compat != nullptr && m->mod_present_caps == (GENESIS_CAP_FRAME_WORK_RAM | GENESIS_CAP_FRAME_VDP | GENESIS_CAP_SCENERY_WORDS | GENESIS_CAP_OVERLAY_RGBA),
        "the compatibility table and the four grants are published on the machine");
  auto t = std::make_unique<Target>();
  t->attach(m->mod_present_compat, m->mod_present_caps);
  check(scd_vdp_present_enable(m) == 0 && scd_vdp_present_set_extension(m, &t->ext) == 0, "presentation enabled with the target");
  check(s->machine.run_to_barrier(4U), "four frames run");
  uint64_t rendered = 0, skipped = 0, rejected = 0;
  scd_vdp_present_counts(m, &rendered, &skipped, &rejected);
  check(rendered == 3U && g_widescreen_scd.calls == rendered && s->sched->exact_calls == rendered && g_widescreen_scd.views == rendered,
        "exactly one exact-frame callback per presented frame and never the onset's ordinary render (" + std::to_string(g_widescreen_scd.calls) + " calls, " + std::to_string(rendered) + " frames)");
  const GenesisExtensionResult r = t->ext.result;
  // ADR 0358: a frame presented to a mod's target is journaled: no NO_VRAM_JOURNAL caveat (Level 3 stays Partial: SPRITES_BEST_EFFORT), and the scenery can be claimed authored
  check(r.sequence == 4U && r.status == GENESIS_EXT_PARTIAL && (r.flags & GENESIS_EXT_FLAG_NO_VRAM_JOURNAL) == 0U && r.side == kSide && r.native_w == 320U && r.native_h == 224U && r.shift == 0,
        "the frame of onset 4 is produced Partial (Level 3) WITH a VRAM journal, 32 columns per side (flags " + std::to_string(r.flags) + ")");
  check(r.compat_accepted == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY) && std::string(r.scene) == "wide" && r.authored == 1U && r.authored_row_count == 224U,
        "HUD and scenery accepted, the scene token served; authored on every row with a journal");
  uint32_t journal_bytes = 1U;
  check(scd_vdp_present_journal(m, &journal_bytes) == 1 && journal_bytes == 0U, "the frame had a journal and no active-display VRAM write (this synthetic guest writes none)");
  check(g_widescreen_scd.last_side == kSide && g_widescreen_scd.margin_seen == kSide && g_widescreen_scd.last_flags == SEGA_GEN_FRAME_VRAM_FRAME_START &&
            g_widescreen_scd.last_requested == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_SPRITES) && g_widescreen_scd.last_frame == 3U,
        "the view: this frame's side, the frame-start VRAM of a journaled frame, the requested components; host->frame = the frame whose frame-end ran at the onset");
  // side columns: plane A answered by the window (tile 2 left, tile 3 right), the picture is the backdrop
  const auto c2 = rgb_of(kCram2), c3 = rgb_of(kCram3), c0 = rgb_of(kCram0);
  bool left = true, right = true;
  for (unsigned y = 0; y < 224U; y += 37U)
    for (unsigned x = 0; x < kSide; x += 5U) {
      left = left && equal_rgb(t->pixel(t->surface, x, y), c2);
      right = right && equal_rgb(t->pixel(t->surface, kSide + 320U + x, y), c3);
    }
  check(left && right, "every sampled left column is CRAM colour 2 (" + text(c2) + "), every right column colour 3 (" + text(c3) + "); seen " + text(t->pixel(t->surface, 0, 0)) + " / " + text(t->pixel(t->surface, kSide + 320U, 0)));
  check(equal_rgb(t->pixel(t->surface, kSide + 160U, 100U), c0), "the picture is the backdrop");
  // the virtual sprite: authored colour 5 of line 1 ($00E0: green 7) at presentation x -16..-9, y 8..15
  check(r.vsprite.status == GENESIS_VSPRITE_STATUS_COMPOSED && r.vsprite.pixels_left_authored == 64U && r.vsprite.pixels_right_authored == 0U, "the virtual sprite composed 64 pixels into the left columns");
  bool sprite = true;
  for (unsigned y = 8U; y < 16U; ++y)
    for (unsigned x = kSide - 16U; x < kSide - 8U; ++x) sprite = sprite && equal_rgb(t->pixel(t->composed, x, y), rgb_of(0x00E0U));
  check(sprite && equal_rgb(t->pixel(t->composed, kSide - 17U, 8U), c2) && equal_rgb(t->pixel(t->composed, kSide - 16U, 16U), c2), "the sprite's pixels are exactly the authored colour, its neighbours the scenery");
  // the HUD: (FF, work RAM $10 after frame 3's frame-end, 00, FF)
  check(r.overlay_w > 0U && r.overlay_h > 0U && t->overlay[0] == 0xFFU && t->overlay[1] == g_ram10[3] && t->overlay[2] == 0x00U && t->overlay[3] == 0xFFU,
        "the HUD carries the work-RAM byte copied after this onset's frame-end (" + std::to_string(t->overlay[1]) + " vs " + std::to_string(g_ram10[3]) + ")");
  check(g_ram10[3] != g_ram10[2], "the synthetic guest changes that byte every frame (the comparison above is not vacuous)");

  // ---- parity: the same frame through the Genesis host ----
  {
    std::unique_ptr<GenesisRuntime> rt{new GenesisRuntime};
    std::memset(static_cast<void *>(rt.get()), 0, sizeof *rt);
    rt->pc = 0x200U; rt->sr = 0x2700U;
    auto capture = std::make_unique<GenesisRasterCapture>();
    std::memset(static_cast<void *>(capture.get()), 0, sizeof *capture);
    auto g = std::make_unique<Target>();
    void *state = nullptr;
    const GenesisNativeCompat *table = segarecomp_patch_provider(&state);
    g->attach(table, m->mod_present_caps);
    capture->extension = &g->ext;
    rt->live_raster = capture.get();
    g_widescreen_gen = WidescreenState{};
    check(segarecomp_capture_mod_begin(rt.get()) == 0, "the same provider (Genesis build) attaches through the Genesis scheduled-mod host");
    std::memcpy(g->compat_ram.data(), t->work_ram.data(), g->compat_ram.size());
    g->ext.compat_ram_valid = 1U;
    GenesisExtensionResult r2{};
    genesis_frame_extension_run(&g->ext, t->vram.data(), t->raster.get(), t->native.get(), &r2);
    GenesisExtensionResult r1 = t->ext.result;
    r1.sequence = 0U;
    const std::size_t bytes = (320U + 2U * kSide) * 224U * 3U;
    check(g_widescreen_gen.calls == 1U && g_widescreen_gen.last_side == kSide, "one exact-frame callback on the Genesis route too");
    check(std::memcmp(&r1, &r2, sizeof r1) == 0, "identical extension result (status, flags, components, scene, overlay, sprites) through both hosts");
    check(std::memcmp(t->surface.data(), g->surface.data(), bytes) == 0 && std::memcmp(t->composed.data(), g->composed.data(), bytes) == 0, "identical surface and composed sprites through both hosts");
    check(std::memcmp(t->overlay.data(), g->overlay.data(), t->overlay.size()) == 0, "identical HUD through both hosts");
    segarecomp_capture_mod_end(rt.get());
  }
  // rebind the shared adapter to the Sega CD scheduler for the rest of this session (one drawing mod per process: the Genesis attach above took it)
  ScdModConfig again = s->config;
  again.provider = widescreen_scd_provider(nullptr);
  scd_mod_render_prepare(s->sched.get(), &again);

  // ---- Original: nothing of the extension is shown; the provider sees side 0; the HUD (inside the picture) is still served, the scenery is not asked for ----
  t->original();
  check(s->machine.run_to_barrier(5U), "a fifth frame runs");
  check(t->ext.result.sequence == 5U && t->ext.result.compat_accepted == GENESIS_COMPAT_HUD && g_widescreen_scd.last_side == 0U && g_widescreen_scd.margin_seen == 0U && t->ext.result.shift == 0,
        "Original: side 0 in the view, only the HUD served, no placement");
  // ---- a placement made for another margin: the windows go with it (generic scenery, centred); the HUD stays (ADR 0315) ----
  t->wide();
  g_widescreen_scd.mode = 1;
  check(s->machine.run_to_barrier(6U), "a sixth frame runs");
  check(t->ext.result.sequence == 6U && t->ext.result.compat_accepted == GENESIS_COMPAT_HUD && t->ext.result.shift == 0 && t->ext.result.overlay_w > 0U, "a wrong-margin placement withdraws the placement and the windows together");
  check(equal_rgb(t->pixel(t->surface, 0U, 0U), c0), "the left columns are the generic extension again (plane A's own tile 0: the backdrop)");
  g_widescreen_scd.mode = 0;
  check(s->machine.run_to_barrier(7U) && t->ext.result.compat_accepted == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY), "the next frame is served again");
  check(s->sched->fault.faulted == 0U, std::string("no fault in the whole session: ") + s->sched->fault.text);
  scd_vdp_present_set_extension(m, nullptr);
}

void ordinary() {
  g_widescreen_scd = WidescreenState{};
  g_widescreen_scd.mode = 2;
  g_ram10.clear();
  auto s = std::make_unique<Session>();
  check(s->init(widescreen_scd_provider(nullptr), cap(SEGA_MOD_CAP_FRAME_WORK_RAM) | cap(SEGA_MOD_CAP_SCENERY_WORDS) | cap(SEGA_MOD_CAP_OVERLAY_RGBA), 0U, true), "the ordinary provider attaches: " + s->rejection);
  ScdMachine *m = s->machine.m.get();
  check(s->sched->exact_frame == 0U && s->sched->features.vdp == nullptr && scd_mod_render_attached(m) == 0, "not an exact-frame provider; no VDP helpers without frame.vdp");
  auto t = std::make_unique<Target>();
  t->attach(m->mod_present_compat, m->mod_present_caps);
  check(scd_vdp_present_enable(m) == 0 && scd_vdp_present_set_extension(m, &t->ext) == 0, "presentation enabled");
  bool served = true;
  for (uint64_t onset = 3; onset <= 6U; ++onset) {
    check(s->machine.run_to_barrier(onset), "frame " + std::to_string(onset));
    const GenesisExtensionResult &r = t->ext.result;
    served = served && r.sequence == onset && r.compat_accepted == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY) && t->overlay[1] == g_ram10[onset - 1U] && r.vsprite.pixels_left_authored == 64U;
  }
  check(served, "every presented frame serves the output of the render callback of the same onset (its work-RAM byte, its windows, its sprite)");
  check(s->sched->exact_calls == 0U && g_widescreen_scd.views == 0U && g_widescreen_scd.calls == 6U, "the ordinary render runs at every onset (" + std::to_string(g_widescreen_scd.calls) + "), never with a frame view");
  check(g_widescreen_scd.margin_seen == kSide, "view_margin reports the presented margin of the previous publication");
  scd_vdp_present_set_extension(m, nullptr);
}

void capability() {
  {
    auto s = std::make_unique<Session>();
    check(!s->init(widescreen_scd_provider(nullptr), cap(SEGA_MOD_CAP_OVERLAY_RGBA), 0U, false) && s->rejection == "E_CAPABILITY_UNSUPPORTED", "a required overlay.rgba without the presentation adapter is refused: " + s->rejection);
  }
  {
    auto s = std::make_unique<Session>();
    check(!s->init(widescreen_scd_provider(nullptr), cap(SEGA_MOD_CAP_FRAME_VDP), 0U, false) && s->rejection == "E_CAPABILITY_UNSUPPORTED", "a required frame.vdp without the adapter is refused: " + s->rejection);
  }
  {
    auto s = std::make_unique<Session>();
    check(s->init(widescreen_scd_provider(nullptr), 0U, cap(SEGA_MOD_CAP_OVERLAY_RGBA) | cap(SEGA_MOD_CAP_SCENERY_WORDS), false) && s->sched->features.render == nullptr &&
              !sega_mod_is_granted(&s->sched->host, SEGA_MOD_CAP_OVERLAY_RGBA),
          "optional presentation capabilities without the adapter are simply not granted");
  }
  {
    auto s = std::make_unique<Session>();
    check(!s->init(widescreen_scd_provider(nullptr), 0U, cap(SEGA_MOD_CAP_FRAME_VDP), true) && s->rejection == "E_CAPABILITY_INCONSISTENT", "an optional frame.vdp is inconsistent: " + s->rejection);
  }
  {   // scenery.words only: the render table is published, an overlay call is a capability fault of the callback
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.mode = 3;
    auto s = std::make_unique<Session>();
    check(s->init(widescreen_scd_provider(nullptr), cap(SEGA_MOD_CAP_SCENERY_WORDS), 0U, true) && s->sched->features.render != nullptr, "scenery.words alone publishes the render table: " + s->rejection);
    check(s->machine.run_to_barrier(3U), "frames run");
    check(g_widescreen_scd.overlay_status == SEGA_MOD_E_CAPABILITY && s->sched->fault.faulted == 1U && std::string(s->sched->fault.cause) == "capability" && s->sched->disabled == 1U,
          std::string("overlay_rect without overlay.rgba is a capability fault and disables the mod: ") + s->sched->fault.text);
  }
}

void minor6() {
  auto s = std::make_unique<Session>();
  check(s->init(scd_minor6_provider(nullptr), 0U, 0U, false), "a provider built for minor 6 attaches unchanged: " + s->rejection);
  check(s->machine.run_to_barrier(3U) && g_scd_minor6_calls == 3U && g_scd_minor6_audio_null == 1U && g_scd_minor6_placeholders_null == 1U, "and runs, seeing the minor-7 members only as empty placeholders");
}

void vanilla() {
  // the same machine without any mod or target, and with the exact-frame mod and its target: the native frame, the work RAM and the processors are identical
  scd_rig::Machine plain;
  check(plain.init(), "plain machine");
  set_vdp(plain.m.get());
  check(scd_vdp_present_enable(plain.m.get()) == 0 && plain.run_to_barrier(4U), "plain machine runs");
  g_widescreen_scd = WidescreenState{};
  auto s = std::make_unique<Session>();
  check(s->init(widescreen_scd_provider(nullptr), kExactCaps, 0U, true) && scd_mod_render_attached(s->machine.m.get()) == 0, "modded machine");
  auto t = std::make_unique<Target>();
  t->attach(s->machine.m->mod_present_compat, s->machine.m->mod_present_caps);
  check(scd_vdp_present_enable(s->machine.m.get()) == 0 && scd_vdp_present_set_extension(s->machine.m.get(), &t->ext) == 0 && s->machine.run_to_barrier(4U), "modded machine runs");
  uint64_t a = 0, b = 0;
  const GenesisFrameArtifact *fa = scd_vdp_present_take(plain.m.get(), &a);
  const GenesisFrameArtifact *fb = scd_vdp_present_take(s->machine.m.get(), &b);
  check(fa != nullptr && fb != nullptr && a == b && std::memcmp(fa->frame_digest, fb->frame_digest, sizeof fa->frame_digest) == 0, "the native frame of the same onset is byte-identical");
  check(std::memcmp(plain.m->work_ram, s->machine.m->work_ram, sizeof plain.m->work_ram) == 0 && plain.m->cpu[SCD_MAIN].d[2] == s->machine.m->cpu[SCD_MAIN].d[2] && plain.m->now == s->machine.m->now,
        "the guest state is identical: presenting a mod's output never changes the machine");
  check(g_widescreen_scd.calls == 3U, "the mod did draw on those frames");
  scd_vdp_present_set_extension(s->machine.m.get(), nullptr);
}

// ---- SEG-148-T015 (ADR 0358): the VRAM journal ----
constexpr uint64_t kLineTicks = static_cast<uint64_t>(GENESIS_NTSC_MASTER_TICKS_PER_LINE) * 500000U;
constexpr uint64_t kOnsetTicks = static_cast<uint64_t>(GENESIS_NTSC_VBLANK_ONSET_TICK) * 500000U;
// The display line the machine is in (line 0 of the frame that ends at the next onset begins kOnsetTicks before it), or -1 during the vertical blank.
int display_line(const ScdMachine *m) {
  const uint64_t line0 = m->vdp_onset - kOnsetTicks;
  return m->now >= line0 ? static_cast<int>((m->now - line0) / kLineTicks) : -1;
}
uint32_t vdp_write(ScdMachine *m, uint32_t address, uint32_t width, uint32_t value) { return static_cast<uint32_t>(scd_vdp_access(m, address, width, 1, &value, 0x200U)); }
struct JournalPlan {
  bool restore_done = false, restore_back = false, dma_done = false, blank_done = false, overflow_done = false;
  int restore_line = -1, restore_back_line = -1, dma_line = -1;
  uint64_t dma_now = 0, dma_line0 = 0;
  // the effect-time cases (frames 10 to 15)
  bool fill_done = false, burst_done = false, spill_done = false, late_done = false, word_done = false, lone_done = false, copy_armed = false, copy_done = false;
  int fill_line = -1, burst_line = -1, late_line = -1, copy_status = -1;
};
JournalPlan g_plan;
// The synthetic main of the journal case: the usual counter, plus VDP writes at chosen lines of chosen frames (the frame that ends at onset N is "frame N" here).
int journal_main(ScdMachine *m) {
  const uint64_t frame = m->vdp_frames + 1U;
  const int line = display_line(m);
  if (frame == 5U && !g_plan.restore_done && line >= 40) {          // tile 0, row 0: a visible change, then put back in the same frame
    vdp_write(m, 0xC00004U, 4U, 0x40000000U);                         // VRAM write, address 0
    vdp_write(m, 0xC00000U, 2U, 0x2222U);
    g_plan.restore_done = true; g_plan.restore_line = line;
  } else if (frame == 5U && g_plan.restore_done && !g_plan.restore_back && line >= 120) {
    vdp_write(m, 0xC00004U, 4U, 0x40000000U);
    vdp_write(m, 0xC00000U, 2U, 0x0000U);
    g_plan.restore_back = true; g_plan.restore_back_line = line;
  } else if (frame == 6U && !g_plan.dma_done && line >= 60) {      // 40 words work RAM $FF8000 -> VRAM $1000 during the active display
    for (unsigned i = 0; i < 80U; ++i) m->work_ram[0x8000U + i] = static_cast<uint8_t>(0x40U + i);
    vdp_write(m, 0xC00004U, 2U, 0x8154U);   // DMA enable
    vdp_write(m, 0xC00004U, 2U, 0x8F02U);   // auto-increment 2 (set_vdp writes the register file, not the port)
    vdp_write(m, 0xC00004U, 2U, 0x9328U); vdp_write(m, 0xC00004U, 2U, 0x9400U);
    vdp_write(m, 0xC00004U, 2U, 0x9500U); vdp_write(m, 0xC00004U, 2U, 0x96C0U); vdp_write(m, 0xC00004U, 2U, 0x977FU);
    g_plan.dma_now = m->now; g_plan.dma_line0 = m->vdp_onset - kOnsetTicks; g_plan.dma_line = line;
    vdp_write(m, 0xC00004U, 4U, 0x50000080U);   // VRAM $1000 with DMA
    vdp_write(m, 0xC00004U, 2U, 0x8144U);
    g_plan.dma_done = true;
  } else if (frame == 7U && !g_plan.blank_done && line < 0) {      // the vertical blank before frame 7's line 0
    vdp_write(m, 0xC00004U, 4U, 0x42000000U);
    vdp_write(m, 0xC00000U, 2U, 0x1234U);
    g_plan.blank_done = true;
  } else if (frame == 8U && !g_plan.overflow_done && line >= 10) { // 4200 words: more bytes than the journal holds
    vdp_write(m, 0xC00004U, 2U, 0x8154U);
    vdp_write(m, 0xC00004U, 2U, 0x9368U); vdp_write(m, 0xC00004U, 2U, 0x9410U);   // $1068 words
    vdp_write(m, 0xC00004U, 2U, 0x9500U); vdp_write(m, 0xC00004U, 2U, 0x9680U); vdp_write(m, 0xC00004U, 2U, 0x977FU);   // $FF0000
    vdp_write(m, 0xC00004U, 4U, 0x60000080U);   // VRAM $2000 with DMA
    vdp_write(m, 0xC00004U, 2U, 0x8144U);
    g_plan.overflow_done = true;
  } else if (frame == 10U && !g_plan.fill_done && line >= 60) {   // a long VRAM fill (it runs while the processor goes on), then a CPU write elsewhere before it has finished
    vdp_write(m, 0xC00004U, 2U, 0x8154U);
    vdp_write(m, 0xC00004U, 2U, 0x9300U); vdp_write(m, 0xC00004U, 2U, 0x9402U); vdp_write(m, 0xC00004U, 2U, 0x9780U);   // $200 bytes, fill
    vdp_write(m, 0xC00004U, 4U, 0x60000080U);   // VRAM $2000 with DMA
    vdp_write(m, 0xC00000U, 2U, 0x5A00U);       // the fill starts
    vdp_write(m, 0xC00004U, 4U, 0x40000001U);   // VRAM $4000
    vdp_write(m, 0xC00000U, 2U, 0x7777U);
    vdp_write(m, 0xC00004U, 2U, 0x8144U);
    g_plan.fill_done = true; g_plan.fill_line = line;
  } else if (frame == 11U && !g_plan.burst_done && line >= 50) {   // the data port's FIFO: eight words back to back, the same address twice over, then a DMA behind them (all in hardware order)
    vdp_write(m, 0xC00004U, 4U, 0x40000000U);
    for (unsigned i = 0; i < 8U; ++i) {
      if (i == 4U) vdp_write(m, 0xC00004U, 4U, 0x40000000U);
      vdp_write(m, 0xC00000U, 2U, 0x1000U + i);
    }
    vdp_write(m, 0xC00004U, 2U, 0x8154U);
    vdp_write(m, 0xC00004U, 2U, 0x9304U); vdp_write(m, 0xC00004U, 2U, 0x9400U);
    vdp_write(m, 0xC00004U, 2U, 0x9500U); vdp_write(m, 0xC00004U, 2U, 0x96C0U); vdp_write(m, 0xC00004U, 2U, 0x977FU);
    vdp_write(m, 0xC00004U, 4U, 0x50000080U);   // VRAM $1000, 4 words
    vdp_write(m, 0xC00004U, 2U, 0x8144U);
    g_plan.burst_done = true; g_plan.burst_line = line;
  } else if (frame == 12U && !g_plan.spill_done && line < 0 && m->now + 3U * kLineTicks >= m->vdp_onset - kOnsetTicks) {   // a DMA from the last lines of the vertical blank into the active display
    vdp_write(m, 0xC00004U, 2U, 0x8154U);
    vdp_write(m, 0xC00004U, 2U, 0x93F4U); vdp_write(m, 0xC00004U, 2U, 0x9401U);   // 500 words
    vdp_write(m, 0xC00004U, 2U, 0x9500U); vdp_write(m, 0xC00004U, 2U, 0x96C0U); vdp_write(m, 0xC00004U, 2U, 0x977FU);
    vdp_write(m, 0xC00004U, 4U, 0x60000080U);
    vdp_write(m, 0xC00004U, 2U, 0x8144U);
    g_plan.spill_done = true;
  } else if (frame == 13U && !g_plan.late_done && line >= 215) {   // a DMA that runs past the onset: what lands after it is not history of this frame
    vdp_write(m, 0xC00004U, 2U, 0x8154U);
    vdp_write(m, 0xC00004U, 2U, 0x93C8U); vdp_write(m, 0xC00004U, 2U, 0x9400U);   // 200 words
    vdp_write(m, 0xC00004U, 2U, 0x9500U); vdp_write(m, 0xC00004U, 2U, 0x96C0U); vdp_write(m, 0xC00004U, 2U, 0x977FU);
    vdp_write(m, 0xC00004U, 4U, 0x60000080U);
    vdp_write(m, 0xC00004U, 2U, 0x8144U);
    g_plan.late_done = true; g_plan.late_line = line;
  } else if (frame == 14U && !g_plan.word_done && line >= 60) {   // 4 words from main's Word RAM ($200000)
    vdp_write(m, 0xC00004U, 2U, 0x8154U);
    vdp_write(m, 0xC00004U, 2U, 0x9304U); vdp_write(m, 0xC00004U, 2U, 0x9400U);
    vdp_write(m, 0xC00004U, 2U, 0x9500U); vdp_write(m, 0xC00004U, 2U, 0x9600U); vdp_write(m, 0xC00004U, 2U, 0x9710U);
    vdp_write(m, 0xC00004U, 4U, 0x50000080U);
    vdp_write(m, 0xC00004U, 2U, 0x8144U);
    g_plan.word_done = true;
  } else if (frame == 15U && !g_plan.lone_done && line >= 60) {   // a fill with nothing behind it: its bytes are placed on the lines they are written
    vdp_write(m, 0xC00004U, 2U, 0x8154U);
    vdp_write(m, 0xC00004U, 2U, 0x9300U); vdp_write(m, 0xC00004U, 2U, 0x9401U); vdp_write(m, 0xC00004U, 2U, 0x9780U);   // $100 bytes
    vdp_write(m, 0xC00004U, 4U, 0x60000080U);
    vdp_write(m, 0xC00000U, 2U, 0x3300U);
    vdp_write(m, 0xC00004U, 2U, 0x8144U);
    g_plan.lone_done = true;
  } else if (g_plan.copy_armed && !g_plan.copy_done && line >= 60) {   // VRAM copy is not modelled: a typed stop, never a journaled effect
    vdp_write(m, 0xC00004U, 2U, 0x8154U);
    vdp_write(m, 0xC00004U, 2U, 0x9304U); vdp_write(m, 0xC00004U, 2U, 0x9400U); vdp_write(m, 0xC00004U, 2U, 0x97C0U);
    g_plan.copy_status = static_cast<int>(vdp_write(m, 0xC00004U, 4U, 0x500000C0U));
    g_plan.copy_done = true;
  }
  return scd_rig::synthetic_main(m);
}

std::string capture_report(const ScdMachine *m) {
  std::FILE *f = std::tmpfile();
  if (f == nullptr) return "";
  scd_vdp_capture_report(m, f);
  std::rewind(f);
  std::string text;
  char buf[512];
  for (std::size_t n; (n = std::fread(buf, 1U, sizeof buf, f)) != 0U;) text.append(buf, n);
  std::fclose(f);
  return text;
}

void journal() {
  // an unmodded machine with the same guest: its native frames are the reference
  g_plan = JournalPlan{};
  scd_rig::Machine plain;
  check(plain.init(), "plain machine");
  set_vdp(plain.m.get());
  plain.program.processors[SCD_MAIN].dispatch = journal_main;
  check(scd_vdp_present_enable(plain.m.get()) == 0, "plain presentation");
  std::map<uint64_t, std::array<uint8_t, sizeof(GenesisFrameArtifact::frame_digest)>> native;
  for (uint64_t onset = 3; onset <= 15U; ++onset) {
    check(plain.run_to_barrier(onset), "plain frame " + std::to_string(onset));
    uint64_t at = 0;
    const GenesisFrameArtifact *f = scd_vdp_present_take(plain.m.get(), &at);
    if (f != nullptr && at == onset) std::memcpy(native[onset].data(), f->frame_digest, sizeof f->frame_digest);
    uint32_t bytes = 0;
    check(scd_vdp_present_journal(plain.m.get(), &bytes) == 0, "a Vanilla presentation opens no journal (onset " + std::to_string(onset) + ")");
  }
  const JournalPlan plain_plan = g_plan;

  g_plan = JournalPlan{};
  g_widescreen_scd = WidescreenState{};
  auto s = std::make_unique<Session>();
  check(s->init(widescreen_scd_provider(nullptr), kExactCaps, 0U, true), "the exact-frame provider attaches: " + s->rejection);
  ScdMachine *m = s->machine.m.get();
  s->machine.program.processors[SCD_MAIN].dispatch = journal_main;
  check(scd_mod_render_attached(m) == 0, "attached");
  auto t = std::make_unique<Target>();
  t->attach(m->mod_present_compat, m->mod_present_caps);
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / ("segarecomp-journal-" + std::to_string(reinterpret_cast<uintptr_t>(t.get())));
  std::filesystem::create_directories(dir);
  const std::string dir_text = dir.string();   // the capture keeps the pointer for the session
  check(scd_vdp_present_enable(m) == 0 && scd_vdp_present_set_extension(m, &t->ext) == 0 && scd_vdp_capture_request(m, 5U, dir_text.c_str()) == 0, "presentation and a capture of frame 5");
  std::map<uint64_t, uint32_t> bytes;
  std::map<uint64_t, int> journaled;
  std::map<uint64_t, GenesisExtensionResult> results;
  std::unique_ptr<GenesisRasterFrameState> dma_raster = std::make_unique<GenesisRasterFrameState>();
  std::unique_ptr<GenesisRasterFrameState> burst_raster = std::make_unique<GenesisRasterFrameState>(), late_raster = std::make_unique<GenesisRasterFrameState>(), lone_raster = std::make_unique<GenesisRasterFrameState>();
  for (uint64_t onset = 3; onset <= 15U; ++onset) {
    check(s->machine.run_to_barrier(onset), "frame " + std::to_string(onset));
    uint64_t at = 0;
    const GenesisFrameArtifact *f = scd_vdp_present_take(m, &at);
    check(f != nullptr && at == onset && native.count(onset) == 1U && std::memcmp(native[onset].data(), f->frame_digest, sizeof f->frame_digest) == 0,
          "the native frame of onset " + std::to_string(onset) + " is byte-identical to the unmodded machine's (the native render never uses the journal)");
    journaled[onset] = scd_vdp_present_journal(m, &bytes[onset]);
    results[onset] = t->ext.result;
    if (onset == 6U) std::memcpy(dma_raster.get(), t->raster.get(), sizeof *dma_raster);   // the producer's raster input of frame 6 (the compositor ran: the provider submits a sprite)
    if (onset == 11U) std::memcpy(burst_raster.get(), t->raster.get(), sizeof *burst_raster);
    if (onset == 15U) std::memcpy(lone_raster.get(), t->raster.get(), sizeof *lone_raster);
    if (onset == 13U) std::memcpy(late_raster.get(), t->raster.get(), sizeof *late_raster);
  }
  check(plain_plan.restore_line == g_plan.restore_line && plain_plan.dma_line == g_plan.dma_line, "both guests wrote at the same lines");
  // write-then-restore: 2 + 2 bytes journaled, the endpoint comparison sees no change
  const std::string report = capture_report(m);
  check(journaled[5] == 1 && bytes[5] == 4U, "frame 5: a journal with the four bytes written during the active display (" + std::to_string(bytes[5]) + ")");
  check(report.find("\"onset\":5,\"status\":\"written\"") != std::string::npos && report.find("\"vram_display_changes\":0") != std::string::npos,
        "the endpoint comparison of the same frame reports no change (the bytes were put back): " + report.substr(0, 200));
  check((results[5].flags & GENESIS_EXT_FLAG_NO_VRAM_JOURNAL) == 0U, "frame 5 is produced with its journal");
  // the DMA: 80 bytes, each word on the line the slot model completes it (H40 active display: 18 slots per line, a VRAM word per two)
  check(journaled[6] == 1 && bytes[6] == 80U && dma_raster->has_vram_journal == 1U && dma_raster->vram_write_count == 80U, "frame 6: the 40-word DMA is 80 journaled bytes (" + std::to_string(bytes[6]) + ")");
  {
    const uint64_t pos = ((g_plan.dma_now - g_plan.dma_line0) / 500000U) % GENESIS_NTSC_MASTER_TICKS_PER_LINE;   // master clocks into the issue line
    const uint64_t first = ((GENESIS_NTSC_MASTER_TICKS_PER_LINE - pos) * 9U) / GENESIS_NTSC_MASTER_TICKS_PER_LINE;   // words that complete in the issue line
    bool lines_ok = true;
    std::string seen;
    for (uint32_t j = 0; j < 40U; ++j) {
      const uint32_t expect = static_cast<uint32_t>(g_plan.dma_line) + (j < first ? 0U : 1U + static_cast<uint32_t>((j - first) / 9U));
      for (uint32_t b = 0; b < 2U; ++b) {
        const GenesisRasterVramWrite &w = dma_raster->vram_writes[2U * j + b];
        if (!(w.line == expect && w.address == 0x1000U + 2U * j + b && w.value == 0x40U + 2U * j + b) && lines_ok) seen += "[entry " + std::to_string(2U * j + b) + ": line " + std::to_string(w.line) + " address " + std::to_string(w.address) + " value " + std::to_string(w.value) + "] ";
        lines_ok = lines_ok && w.line == expect && w.address == 0x1000U + 2U * j + b && w.value == 0x40U + 2U * j + b;
      }
      if (j % 9U == 0U) seen += std::to_string(dma_raster->vram_writes[2U * j].line) + "/" + std::to_string(expect) + " ";
    }
    check(lines_ok && dma_raster->vram_writes[79].line > dma_raster->vram_writes[0].line, "every DMA word is journaled at the line it completes on (issue line " + std::to_string(g_plan.dma_line) + "): " + seen);
  }
  check(journaled[7] == 1 && bytes[7] == 0U, "frame 7: the vertical-blank write is not journaled (it is in the line-0 image)");
  check(journaled[8] == 0 && (results[8].flags & GENESIS_EXT_FLAG_NO_VRAM_JOURNAL) != 0U && results[8].authored == 0U && scd_vdp_present_journal_overflows(m) == 1U,
        "frame 8: the overflowing journal is abandoned: Partial (no VRAM journal), not authored");
  check(journaled[9] == 1, "frame 9 is journaled again");
  // an effect the line-ordered journal cannot place is never moved to a later line and served as history: the frame has no journal
  check(g_plan.fill_done && journaled[10] == 0 && (results[10].flags & GENESIS_EXT_FLAG_NO_VRAM_JOURNAL) != 0U && results[10].authored == 0U,
        "frame 10: a CPU write before a running fill has finished is misordered: the frame is declined (journal " + std::to_string(journaled[10]) + ")");
  check(journaled[11] == 1 && bytes[11] == 24U && burst_raster->vram_write_count == 24U, "frame 11: eight FIFO words and the DMA behind them, journaled again (" + std::to_string(bytes[11]) + ")");
  {
    bool ordered = true;
    for (uint32_t e = 1; e < burst_raster->vram_write_count; ++e) ordered = ordered && burst_raster->vram_writes[e].line >= burst_raster->vram_writes[e - 1U].line;
    check(ordered && burst_raster->vram_writes[0].line >= g_plan.burst_line && burst_raster->vram_writes[8].address == 0U && burst_raster->vram_writes[8].value == 0x10U && burst_raster->vram_writes[9].value == 0x04U,
          "FIFO effects in order; a second write to the same address is its own entry");
  }
  check(g_plan.spill_done && journaled[12] == 0 && (results[12].flags & GENESIS_EXT_FLAG_NO_VRAM_JOURNAL) != 0U && results[12].authored == 0U,
        "frame 12: a vertical-blank DMA still running at line 0 is already in the line-0 image: declined, not presented as history (journal " + std::to_string(journaled[12]) + ")");
  check(g_plan.late_done && journaled[13] == 1 && bytes[13] > 0U && bytes[13] < 400U && late_raster->vram_writes[0].line >= g_plan.late_line,
        "frame 13: a DMA running past the onset is journaled only up to it (" + std::to_string(bytes[13]) + " of 400 bytes)");
  check(g_plan.word_done && journaled[14] == 1 && bytes[14] == 6U,   // a Word RAM source arrives one bus cycle late: the first of the 4 words is not written
        "frame 14: the next frame is journaled; the Word RAM DMA's three written words are 6 bytes (" + std::to_string(bytes[14]) + ")");
  check(g_plan.lone_done && journaled[15] == 1 && bytes[15] >= 0x100U && lone_raster->vram_writes[lone_raster->vram_write_count - 1U].line > lone_raster->vram_writes[0].line,
        "frame 15: a fill alone is journaled over several lines (" + std::to_string(bytes[15]) + " bytes)");
  check(scd_vdp_present_journal_declines(m) == 2U, "two declined frames are counted (" + std::to_string(scd_vdp_present_journal_declines(m)) + ")");
  {
    const GenesisVdpState &a = static_cast<GenesisRuntime *>(m->vdp_host)->devices.vdp, &b = static_cast<GenesisRuntime *>(plain.m->vdp_host)->devices.vdp;
    check(std::memcmp(a.vram, b.vram, sizeof a.vram) == 0 && m->now == plain.m->now, "guest VRAM and time are the unmodded machine's");
  }
  g_plan.copy_armed = true;
  (void)s->machine.run_to_barrier(m->vdp_frames + 2U);
  check(g_plan.copy_done && g_plan.copy_status != 0, "a VRAM copy stays a typed stop");
  check(g_widescreen_scd.last_flags == SEGA_GEN_FRAME_VRAM_FRAME_START && s->sched->fault.faulted == 0U, "the exact-frame view of a journaled frame is its frame-start VRAM; no fault");
  scd_vdp_present_set_extension(m, nullptr);
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}

// ---- SEG-148-T015: view_bound ----
void bound() {
  g_widescreen_scd = WidescreenState{};
  auto s = std::make_unique<Session>();
  check(s->init(widescreen_scd_provider(nullptr), kExactCaps, 0U, true), "attach: " + s->rejection);
  ScdMachine *m = s->machine.m.get();
  check(scd_mod_render_attached(m) == 0, "attached");
  auto t = std::make_unique<Target>();
  t->attach(m->mod_present_compat, m->mod_present_caps);
  check(scd_vdp_present_enable(m) == 0 && scd_vdp_present_set_extension(m, &t->ext) == 0, "presentation");
  const auto c2 = rgb_of(kCram2), c0 = rgb_of(kCram0), green = rgb_of(0x00E0U);
  const auto sprite_drawn = [&](const std::vector<uint8_t> &rgb) { return equal_rgb(t->pixel(rgb, kSide - 16U, 8U), green) && equal_rgb(t->pixel(rgb, kSide - 9U, 15U), green); };
  // 5: both bound, the view is served: everything is drawn
  g_widescreen_scd.mode = 5;
  check(s->machine.run_to_barrier(4U), "frames run");
  GenesisExtensionResult r = t->ext.result;
  check(r.compat_accepted == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY) && r.overlay_w > 0U && r.vsprite.status == GENESIS_VSPRITE_STATUS_COMPOSED && sprite_drawn(t->composed) &&
            equal_rgb(t->pixel(t->composed, 0U, 0U), c2), "bound output with its view served: HUD, sprite and scenery are drawn");
  // 4: both bound to a placement made for another margin: the placement, the windows, the HUD and the sprite are withdrawn together
  g_widescreen_scd.mode = 4;
  t->composes = 0;
  check(s->machine.run_to_barrier(5U), "frame 5");
  r = t->ext.result;
  check(r.sequence == 5U && r.compat_accepted == 0U && r.overlay_w == 0U && r.vsprite.status == 0U && t->composes == 0U && r.shift == 0 && r.authored == 0U,
        "a withdrawn view withdraws the bound HUD and sprite: no HUD erase, no sprite against the centred geometry (accepted " + std::to_string(r.compat_accepted) + ")");
  check(equal_rgb(t->pixel(t->surface, kSide - 16U, 8U), c0) && equal_rgb(t->pixel(t->surface, 0U, 0U), c0), "the presented columns are the generic extension: no sprite pixel where it would have been");
  // 6: only the HUD bound: it goes; the unbound sprite stays (the documented independent behaviour)
  g_widescreen_scd.mode = 6;
  check(s->machine.run_to_barrier(6U), "frame 6");
  r = t->ext.result;
  check(r.overlay_w == 0U && r.vsprite.status == GENESIS_VSPRITE_STATUS_COMPOSED && sprite_drawn(t->composed) && equal_rgb(t->pixel(t->composed, 0U, 0U), c0),
        "an unbound sprite stays over the generic columns while the bound HUD is withdrawn");
  // 1: nothing bound (the pre-minor-7 behaviour): the HUD and the sprite stay
  g_widescreen_scd.mode = 1;
  check(s->machine.run_to_barrier(7U), "frame 7");
  r = t->ext.result;
  check(r.overlay_w > 0U && r.vsprite.status == GENESIS_VSPRITE_STATUS_COMPOSED && r.compat_accepted == GENESIS_COMPAT_HUD, "a provider that binds nothing behaves exactly as before");
  // Original: a bound view is never shown there, so the bound output is withdrawn; an unbound HUD would stay (frame 5 of sega_cd_and_parity)
  g_widescreen_scd.mode = 5;
  t->original();
  check(s->machine.run_to_barrier(8U), "frame 8");
  r = t->ext.result;
  check(r.overlay_w == 0U && r.compat_accepted == 0U, "Original: the HUD bound to the widescreen view is withdrawn");
  check(s->sched->fault.faulted == 0U, std::string("no fault: ") + s->sched->fault.text);

  // one Genesis frame: the same provider through the Genesis scheduled-mod host, view_bound with a wrong margin
  t->wide();
  check(s->machine.run_to_barrier(9U) && t->composes > 0U, "a Sega CD frame to replay");
  {
    std::unique_ptr<GenesisRuntime> rt{new GenesisRuntime};
    std::memset(static_cast<void *>(rt.get()), 0, sizeof *rt);
    rt->pc = 0x200U; rt->sr = 0x2700U;
    auto capture = std::make_unique<GenesisRasterCapture>();
    std::memset(static_cast<void *>(capture.get()), 0, sizeof *capture);
    auto g = std::make_unique<Target>();
    void *state = nullptr;
    g->attach(segarecomp_patch_provider(&state), m->mod_present_caps);
    capture->extension = &g->ext;
    rt->live_raster = capture.get();
    check(segarecomp_capture_mod_begin(rt.get()) == 0, "Genesis attach");
    std::memcpy(g->compat_ram.data(), t->work_ram.data(), g->compat_ram.size());
    g->ext.compat_ram_valid = 1U;
    for (const int mode : {5, 4}) {
      g_widescreen_gen = WidescreenState{};
      g_widescreen_gen.mode = mode;
      g->composes = 0;
      GenesisExtensionResult r2{};
      genesis_frame_extension_run(&g->ext, t->vram.data(), t->raster.get(), t->native.get(), &r2);
      g->ext.result = r2;   // pixel() reads the surface geometry from the published result
      if (mode == 5)
        check(r2.overlay_w > 0U && r2.vsprite.status == GENESIS_VSPRITE_STATUS_COMPOSED && equal_rgb(g->pixel(g->composed, kSide - 16U, 8U), green), "Genesis: bound output with its view served is drawn (overlay " + std::to_string(r2.overlay_w) + ", vsprite " + std::to_string(r2.vsprite.status) + ", accepted " + std::to_string(r2.compat_accepted) + ", calls " + std::to_string(g_widescreen_gen.calls) + ", status " + std::to_string(r2.status) + ")");
      else
        check(r2.overlay_w == 0U && r2.vsprite.status == 0U && g->composes == 0U && r2.compat_accepted == 0U && equal_rgb(g->pixel(g->surface, kSide - 16U, 8U), c0),
              "Genesis: the same withdrawal (no HUD, no sprite, generic columns)");
    }
    segarecomp_capture_mod_end(rt.get());
  }
  scd_vdp_present_set_extension(m, nullptr);
}

// ---- SEG-148-T015 (ADR 0360): presentation-side suppression of the game's own sprites ----
constexpr uint16_t kCram4 = 0x000EU, kCram5 = 0x0E00U;
// A hand-built sprite table at $F000 (H40). Entries: 0 high priority over 1 (which it overlaps by 4 columns); 2 across the left edge of the picture; 3 low priority over a plane-B cell; 4..24 are 21 sprites on
// one line (the 21st, entry 24, is beyond the H40 limit of 20 and never drawn).
void set_sprites(ScdMachine *m) {
  GenesisVdpState &v = static_cast<GenesisRuntime *>(m->vdp_host)->devices.vdp;
  std::memset(&v.vram[0x80], 0x44, 32U);
  std::memset(&v.vram[0xA0], 0x55, 32U);
  v.cram[8] = static_cast<uint8_t>(kCram4 >> 8); v.cram[9] = static_cast<uint8_t>(kCram4);
  v.cram[10] = static_cast<uint8_t>(kCram5 >> 8); v.cram[11] = static_cast<uint8_t>(kCram5);
  v.vram[0xE000U + (8U * 64U + 8U) * 2U + 1U] = 0x03U;   // plane B cell (8, 8): tile 3
  const auto put = [&](unsigned i, int x, int y, unsigned tile, unsigned priority, unsigned link) {
    uint8_t *e = &v.vram[0xF000U + 8U * i];
    const unsigned yy = static_cast<unsigned>(y + 128), xx = static_cast<unsigned>(x + 128), attr = (priority << 15) | tile;
    e[0] = static_cast<uint8_t>(yy >> 8); e[1] = static_cast<uint8_t>(yy); e[2] = 0U; e[3] = static_cast<uint8_t>(link);
    e[4] = static_cast<uint8_t>(attr >> 8); e[5] = static_cast<uint8_t>(attr); e[6] = static_cast<uint8_t>(xx >> 8); e[7] = static_cast<uint8_t>(xx);
  };
  put(0U, 16, 16, 4U, 1U, 1U);
  put(1U, 20, 16, 5U, 0U, 2U);
  put(2U, -4, 40, 4U, 1U, 3U);
  put(3U, 64, 64, 4U, 0U, 4U);
  for (unsigned k = 0; k < 20U; ++k) put(4U + k, 8 + 8 * static_cast<int>(k), 100, 4U, 1U, 5U + k);
  put(24U, 200, 100, 4U, 1U, 0U);
}
void set_suppress(WidescreenState &w) {
  w.suppress_count = 4U;
  w.suppress[0] = 0U; w.suppress[1] = 2U; w.suppress[2] = 3U; w.suppress[3] = 5U;
}

void suppress() {
  g_widescreen_scd = WidescreenState{};
  auto s = std::make_unique<Session>();
  check(s->init(widescreen_scd_provider(nullptr), kExactCaps, 0U, true), "attach: " + s->rejection);
  ScdMachine *m = s->machine.m.get();
  set_sprites(m);
  check(scd_mod_render_attached(m) == 0, "attached");
  auto t = std::make_unique<Target>();
  t->attach(m->mod_present_compat, m->mod_present_caps);
  check(scd_vdp_present_enable(m) == 0 && scd_vdp_present_set_extension(m, &t->ext) == 0, "presentation");
  const auto c0 = rgb_of(kCram0), c2 = rgb_of(kCram2), c3 = rgb_of(kCram3), c4 = rgb_of(kCram4), c5 = rgb_of(kCram5), green = rgb_of(0x00E0U);
  const auto at = [&](const std::vector<uint8_t> &rgb, int x, unsigned y) { return t->pixel(rgb, static_cast<unsigned>(static_cast<int>(t->ext.result.side) + x), y); };
  // the picture and the margin as the game draws them (also what a frame with no suppression must show)
  const auto untouched = [&](const std::vector<uint8_t> &rgb) {
    return at(rgb, 16, 16) == c4 && at(rgb, 23, 16) == c4 && at(rgb, 24, 16) == c5 && at(rgb, 0, 40) == c4 && at(rgb, -4, 40) == c4 && at(rgb, 64, 64) == c4 && at(rgb, 16, 100) == c4 && at(rgb, 8, 100) == c4 &&
           at(rgb, 200, 100) == c0;
  };
  const auto suppressed = [&](const std::vector<uint8_t> &rgb) {
    return at(rgb, 16, 16) == c0 && at(rgb, 19, 16) == c0 && at(rgb, 20, 16) == c5 && at(rgb, 23, 16) == c5 &&   // the sprite behind the suppressed one shows
           at(rgb, 0, 40) == c0 && at(rgb, -4, 40) == c2 &&                                                      // native area and margin alike: backdrop, the authored scenery
           at(rgb, 64, 64) == c3 &&                                                                              // the plane behind a low sprite
           at(rgb, 16, 100) == c0 && at(rgb, 8, 100) == c4 && at(rgb, 24, 100) == c4 &&                          // only the named entry of the line
           at(rgb, 200, 100) == c0;   // the 21st sprite of the line stays beyond the limit: a suppressed sprite still counts
  };
  uint64_t onset = 3U;
  const auto run = [&](int mode, bool names) {
    g_widescreen_scd.mode = mode;
    g_widescreen_scd.suppress_count = 0U;
    if (names) set_suppress(g_widescreen_scd);
    check(s->machine.run_to_barrier(++onset), "frame " + std::to_string(onset));
    check(t->ext.result.sequence == onset, "published");
    return t->ext.result;
  };
  GenesisExtensionResult r = run(0, false);
  check(r.sprites_suppressed == 0U && untouched(t->surface) && genesis_vdp_sprite_suppressed_native() == nullptr, "unused: the game's sprites are in the picture and the margin");

  uint8_t vram_before[GENESIS_VDP_VRAM_BYTES];
  const GenesisVdpState &vdp = static_cast<GenesisRuntime *>(m->vdp_host)->devices.vdp;
  std::memcpy(vram_before, vdp.vram, sizeof vram_before);
  r = run(0, true);
  check(g_widescreen_scd.suppress_status == SEGA_MOD_OK && r.sprites_suppressed == 4U && r.overlay_w > 0U, "four entries suppressed with the HUD drawn (" + std::to_string(r.sprites_suppressed) + ")");
  check(suppressed(t->surface), "native area and margin without the named sprites; pixels behind composed; limits unchanged; (16,16) " + text(at(t->surface, 16, 16)) + " margin " + text(at(t->surface, -4, 40)));
  check(suppressed(t->composed) && at(t->composed, -16, 8) == green, "the virtual sprites are composed over the same picture");
  check(std::memcmp(vram_before, vdp.vram, sizeof vram_before) == 0, "guest VRAM (the sprite table) is not written");
  {   // the guest's own picture still has the sprites
    uint64_t taken = 0;
    const GenesisFrameArtifact *native = scd_vdp_present_take(m, &taken);
    check(native != nullptr && taken == onset && native->pixels[16U * 320U + 16U] == 4U && native->pixels[64U * 320U + 64U] == 4U, "the native frame artifact is the game's own");
    // independent oracle: the same frame with the named entries moved off the screen (y = 0 -> line -128), rendered by the ordinary renderer: identical indices (no line limit is involved in moving them
    // except on line 100, checked above)
    const GenesisFrameArtifact *presented = genesis_vdp_sprite_suppressed_native();
    auto raster = std::make_unique<GenesisRasterFrameState>(*t->raster);
    std::vector<uint8_t> vram = t->vram;
    for (const unsigned entry : {0U, 2U, 3U}) {
      std::memset(&vram[0xF000U + 8U * entry], 0, 2U);
      std::memset(&raster->vram_start[0xF000U + 8U * entry], 0, 2U);
    }
    auto oracle = std::make_unique<GenesisFrameArtifact>();
    check(presented != nullptr && genesis_vdp_produce_frame_raster(vram.data(), raster.get(), oracle.get()) == 0, "oracle render");
    bool same = presented != nullptr;
    for (unsigned y = 0; same && y < 90U; ++y) same = std::memcmp(&presented->pixels[y * 320U], &oracle->pixels[y * 320U], 320U) == 0;
    check(same, "lines 0-89 of the presented picture equal the frame without those sprites");
  }

  r = run(4, true);
  check(r.sprites_suppressed == 0U && r.overlay_w == 0U && untouched(t->surface) && at(t->surface, 16, 16) == c4 && at(t->surface, -4, 40) == c4,
        "view_bound withdrawal of the HUD withdraws the suppression: the game's HUD sprites stay");
  r = run(10, true);
  check(r.sprites_suppressed == 0U && r.overlay_w == 0U && at(t->surface, 16, 16) == c4, "a declined HUD withdraws the suppression");
  r = run(11, true);
  check(r.sprites_suppressed == 0U && r.overlay_w == 0U && at(t->surface, 16, 16) == c4 && at(t->surface, 64, 64) == c4 && at(t->surface, -4, 40) == c4 && genesis_vdp_sprite_suppressed_native() == nullptr,
        "a scenery cell that fails during production withdraws the bound HUD and, with it, the suppression (" + std::to_string(r.sprites_suppressed) + ")");
  r = run(12, true);
  check(r.vsprite.status == GENESIS_VSPRITE_STATUS_REJECTED && r.sprites_suppressed == 0U && at(t->surface, 16, 16) == c4, "a rejected virtual-sprite set withdraws the suppression");
  // atomic replacement: whenever the game's sprites come back, nothing that replaced them is delivered (the HUD would be shown twice)
  check(r.overlay_w == 0U && r.layer_count == 0U, "a rejected virtual-sprite set withdraws the whole replacement, the overlay included");
  r = run(14, true);
  check(r.sprites_suppressed == 0U && r.overlay_w == 0U && r.vsprite.status == 0U && at(t->surface, 16, 16) == c4, "declined virtual sprites withdraw the whole replacement");
  r = run(15, true);
  check(r.sprites_suppressed == 0U && r.overlay_w == 0U && r.vsprite.status == 0U && at(t->surface, 16, 16) == c4, "sprites withdrawn with their view (during production) withdraw the whole replacement");
  r = run(10, true);
  check(r.vsprite.status == 0U, "a declined HUD with suppression named delivers none of the replacement");
  r = run(12, false);
  check(r.overlay_w > 0U && r.vsprite.status == GENESIS_VSPRITE_STATUS_REJECTED, "without a suppression the components stay independent");
  r = run(13, true);
  check(r.overlay_w == 0U && r.vsprite.status == GENESIS_VSPRITE_STATUS_COMPOSED && r.sprites_suppressed == 4U && at(t->composed, 16, 16) == c0 && at(t->composed, -16, 8) == green,
        "virtual sprites alone are a replacement");
  r = run(9, true);
  check(r.compat_accepted == 0U && r.sprites_suppressed == 0U && at(t->surface, 16, 16) == c4, "naming entries without drawing anything hides nothing");
  t->original();
  r = run(0, true);
  check(r.sprites_suppressed == 4U && r.overlay_w > 0U && at(t->surface, 16, 16) == c0 && at(t->surface, 20, 16) == c5, "Original: the HUD is drawn inside the picture and the sprites it replaces are not");
  t->wide();
  r = run(0, false);
  check(r.sprites_suppressed == 0U && untouched(t->surface), "the request lives for one frame");
  check(s->sched->fault.faulted == 0U, std::string("no fault: ") + s->sched->fault.text);

  // the same frame through the Genesis scheduled-mod host: identical presentation
  r = run(0, true);
  check(t->composes > 0U, "captured");
  {
    uint64_t taken = 0;
    const GenesisFrameArtifact *native = scd_vdp_present_take(m, &taken);
    auto original = std::make_unique<GenesisFrameArtifact>(*native);
    std::unique_ptr<GenesisRuntime> rt{new GenesisRuntime};
    std::memset(static_cast<void *>(rt.get()), 0, sizeof *rt);
    rt->pc = 0x200U; rt->sr = 0x2700U;
    auto capture = std::make_unique<GenesisRasterCapture>();
    std::memset(static_cast<void *>(capture.get()), 0, sizeof *capture);
    auto g = std::make_unique<Target>();
    void *state = nullptr;
    g->attach(segarecomp_patch_provider(&state), m->mod_present_caps);
    capture->extension = &g->ext;
    rt->live_raster = capture.get();
    check(segarecomp_capture_mod_begin(rt.get()) == 0, "Genesis attach");
    std::memcpy(g->compat_ram.data(), t->work_ram.data(), g->compat_ram.size());
    g->ext.compat_ram_valid = 1U;
    g_widescreen_gen = WidescreenState{};
    set_suppress(g_widescreen_gen);
    GenesisExtensionResult r2{};
    genesis_frame_extension_run(&g->ext, t->vram.data(), t->raster.get(), original.get(), &r2);
    g->ext.result = r2;
    const std::size_t bytes = (320U + 2U * kSide) * 224U * 3U;
    check(r2.sprites_suppressed == 4U && std::memcmp(t->surface.data(), g->surface.data(), bytes) == 0 && std::memcmp(t->composed.data(), g->composed.data(), bytes) == 0,
          "Genesis: the identical surface without the named sprites (" + std::to_string(r2.sprites_suppressed) + ")");
    segarecomp_capture_mod_end(rt.get());
  }
  scd_vdp_present_set_extension(m, nullptr);

  // an ordinary (not exact-frame) provider names entries for the frame its callback describes
  {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.mode = 2;
    set_suppress(g_widescreen_scd);
    auto o = std::make_unique<Session>();
    check(o->init(widescreen_scd_provider(nullptr), cap(SEGA_MOD_CAP_FRAME_WORK_RAM) | cap(SEGA_MOD_CAP_SCENERY_WORDS) | cap(SEGA_MOD_CAP_OVERLAY_RGBA), 0U, true), "ordinary attach: " + o->rejection);
    set_sprites(o->machine.m.get());
    auto u = std::make_unique<Target>();
    check(scd_mod_render_attached(o->machine.m.get()) == 0, "attached");
    u->attach(o->machine.m->mod_present_compat, o->machine.m->mod_present_caps);
    check(scd_vdp_present_enable(o->machine.m.get()) == 0 && scd_vdp_present_set_extension(o->machine.m.get(), &u->ext) == 0 && o->machine.run_to_barrier(5U), "frames");
    check(u->ext.result.sprites_suppressed == 4U && u->pixel(u->surface, kSide + 16U, 16U) == c0, "served with the ordinary route");
    scd_vdp_present_set_extension(o->machine.m.get(), nullptr);
  }

  // negative: an entry number beyond the table and an empty list are range faults of the callback; nothing is suppressed
  for (const bool empty : {false, true}) {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.mode = empty ? 9 : 0;
    if (!empty) {
      set_suppress(g_widescreen_scd);
      g_widescreen_scd.suppress[1] = 80U;
    }
    auto o = std::make_unique<Session>();
    check(o->init(widescreen_scd_provider(nullptr), kExactCaps, 0U, true), "attach: " + o->rejection);
    set_sprites(o->machine.m.get());
    auto u = std::make_unique<Target>();
    check(scd_mod_render_attached(o->machine.m.get()) == 0, "attached");
    u->attach(o->machine.m->mod_present_compat, o->machine.m->mod_present_caps);
    check(scd_vdp_present_enable(o->machine.m.get()) == 0 && scd_vdp_present_set_extension(o->machine.m.get(), &u->ext) == 0 && o->machine.run_to_barrier(4U), "frames");
    check(g_widescreen_scd.suppress_status == SEGA_MOD_E_RANGE && o->sched->fault.faulted == 1U && std::string(o->sched->fault.cause) == "range" && u->ext.result.sprites_suppressed == 0U &&
              u->pixel(u->surface, kSide + 16U, 16U) == c4,
          std::string(empty ? "an empty list" : "entry 80") + " is a range fault; the game's sprites stay");
    scd_vdp_present_set_extension(o->machine.m.get(), nullptr);
  }
}

// ---- SEG-148-T015: frame.word_ram ----
std::map<uint64_t, uint32_t> g_word100;
void word_frame_done(void *context, uint64_t frame) {
  ScdMachine *m = static_cast<ScdMachine *>(context);
  scd_mod_render_frame_done(m, frame);
  g_ram10[frame] = m->work_ram[0x10];
  g_word100[frame] = (static_cast<uint32_t>(m->word_ram[0x100]) << 8) | m->word_ram[0x101];
}
int word_main(ScdMachine *m) {   // the "game" changes its Word RAM data every step (a live table): only the frame-end value may reach the provider
  m->word_ram[0x101] = static_cast<uint8_t>(m->word_ram[0x101] + 3U);
  return scd_rig::synthetic_main(m);
}

void word_ram() {
  const ScdModRange ranges[2] = {{SEGA_SCD_SPACE_MAIN_WORD_RAM, 0x100U, 16U, SCD_MOD_ACCESS_READ}, {SEGA_SCD_SPACE_MAIN_WORD_RAM, 0x20000U, 2U, SCD_MOD_ACCESS_READ}};
  const uint64_t caps = kExactCaps | cap(SEGA_MOD_CAP_MEMORY_READ) | cap(SEGA_MOD_CAP_FRAME_WORD_RAM);
  const auto session = [&](const ScdModRange *r, uint32_t n, uint64_t required) {
    auto s = std::make_unique<Session>();
    s->config.ranges = r;
    s->config.range_count = n;
    s->config.memory_spaces_read = 1U << SEGA_SCD_SPACE_MAIN_WORD_RAM;
    s->config.frame_done = word_frame_done;
    (void)s->init(widescreen_scd_provider(nullptr), required, 0U, true);
    return s;
  };
  {   // the declaration limits
    const ScdModRange big[2] = {{SEGA_SCD_SPACE_MAIN_WORD_RAM, 0U, 0x8000U, SCD_MOD_ACCESS_READ}, {SEGA_SCD_SPACE_MAIN_WORD_RAM, 0x10000U, 0x8001U, SCD_MOD_ACCESS_READ}};
    check(session(big, 2U, caps)->rejection == "E_WORD_RAM_SNAPSHOT_RANGE", "more than 64 KiB of declared Word RAM is refused at attach");
    check(session(nullptr, 0U, caps)->rejection == "E_WORD_RAM_SNAPSHOT_RANGE", "frame.word_ram without a Word RAM range is refused at attach");
    const ScdModRange exact[1] = {{SEGA_SCD_SPACE_MAIN_WORD_RAM, 0U, 0x10000U, SCD_MOD_ACCESS_READ}};
    check(session(exact, 1U, caps)->rejection.empty(), "exactly 64 KiB is accepted");
  }
  g_widescreen_scd = WidescreenState{};
  g_widescreen_scd.mode = 7;
  g_ram10.clear();
  g_word100.clear();
  auto s = session(ranges, 2U, caps);
  check(s->rejection.empty(), "the Word RAM provider attaches: " + s->rejection);
  ScdMachine *m = s->machine.m.get();
  s->machine.program.processors[SCD_MAIN].dispatch = word_main;
  m->ga.mode = SCD_MODE_RET;   // 2M, the main processor holds Word RAM (an ordinary stage)
  check(scd_mod_render_attached(m) == 0, "attached");
  auto t = std::make_unique<Target>();
  t->attach(m->mod_present_compat, m->mod_present_caps);
  check(scd_vdp_present_enable(m) == 0 && scd_vdp_present_set_extension(m, &t->ext) == 0, "presentation");
  bool coherent = true;
  for (uint64_t onset = 3; onset <= 5U; ++onset) {
    check(s->machine.run_to_barrier(onset), "frame " + std::to_string(onset));
    coherent = coherent && g_widescreen_scd.word_status == SEGA_MOD_OK && g_widescreen_scd.word_value == g_word100[onset - 1U] && t->overlay[2] == (g_word100[onset - 1U] & 0xFFU);
  }
  check(coherent && g_word100[3] != g_word100[4], "the provider reads the Word RAM of its frame's end (the HUD carries it), never the live value (" + std::to_string(g_widescreen_scd.word_value) + ")");
  check(s->sched->word_snaps == 5U && s->sched->word_snaps_unowned == 0U, "one copy per onset, all owned (" + std::to_string(s->sched->word_snaps) + ")");
  // a stamp scene: the graphics side holds Word RAM (2M, returned to the sub). The read is unavailable (not a fault) and the provider declines: the frame is the native composition, reported truthfully
  m->ga.mode = 0U;
  check(s->machine.run_to_barrier(6U), "frame 6");
  GenesisExtensionResult r = t->ext.result;
  check(g_widescreen_scd.word_status == SEGA_MOD_E_NOT_OWNER && s->sched->fault.faulted == 0U && s->sched->disabled == 0U, "unowned Word RAM is SEGA_MOD_E_NOT_OWNER without a fault");
  check(r.sequence == 6U && r.compat_accepted == 0U && r.compat_reason == GENESIS_COMPAT_UNSUPPORTED_SCENE && r.authored == 0U && r.authored_row_count == 0U && r.overlay_w == 0U && r.vsprite.status == 0U &&
            r.scene[0] == '\0',
        "the declined stamp frame claims nothing authored: no scenery, HUD, sprite or scene; the reason is the provider's UNSUPPORTED_SCENE");
  check(equal_rgb(t->pixel(t->surface, 0U, 0U), rgb_of(kCram0)) && equal_rgb(t->pixel(t->surface, kSide + 160U, 100U), rgb_of(kCram0)), "the presented picture is the native composition with the generic columns");
  check(s->sched->word_snaps_unowned == 1U, "the copy of that onset is counted as not owned");
  // 1M: main's bank is readable (through main's own view), the other is not
  m->ga.mode = SCD_MODE_1M;
  check(s->machine.run_to_barrier(7U) && g_widescreen_scd.word_status == SEGA_MOD_OK, "1M: main's bank is read");
  const uint32_t at = scd_word_ram_main_bank_physical(m, 0x100U);
  check(g_widescreen_scd.word_value == ((static_cast<uint32_t>(m->word_ram[at]) << 8) | m->word_ram[at + 1U]), "through main's view of its bank");
  g_widescreen_scd.mode = 8;
  check(s->machine.run_to_barrier(8U) && g_widescreen_scd.word_status == SEGA_MOD_E_NOT_OWNER && t->ext.result.compat_reason == GENESIS_COMPAT_UNSUPPORTED_SCENE && s->sched->fault.faulted == 0U,
        "1M: an offset outside main's bank is unavailable, not a fault");
  m->ga.mode = SCD_MODE_RET;
  g_widescreen_scd.mode = 7;
  check(s->machine.run_to_barrier(9U) && t->ext.result.compat_accepted == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY), "the next owned frame is drawn again");
  scd_vdp_present_set_extension(m, nullptr);
}

// ---- ADR 0405: frame.sub_ram ----
void sub_ram() {
  const ScdModRange ranges[2] = {{SEGA_SCD_SPACE_SUB_PRG_RAM, 0x20000U, 16U, SCD_MOD_ACCESS_READ}, {SEGA_SCD_SPACE_SUB_WORD_RAM, 0x200U, 16U, SCD_MOD_ACCESS_READ}};
  const uint64_t caps = kExactCaps | cap(SEGA_MOD_CAP_MEMORY_READ) | cap(SEGA_MOD_CAP_FRAME_SUB_RAM);
  const auto session = [&](const ScdModRange *r, uint32_t n, uint64_t required) {
    auto s = std::make_unique<Session>();
    s->config.ranges = r;
    s->config.range_count = n;
    s->config.memory_spaces_read = 1U << SEGA_SCD_SPACE_SUB_PRG_RAM;
    (void)s->init(widescreen_scd_provider(nullptr), required, 0U, true);
    return s;
  };
  {
    check(session(nullptr, 0U, caps)->rejection == "E_SUB_RAM_SNAPSHOT_RANGE", "frame.sub_ram without a sub-memory range is refused at attach");
    const ScdModRange big[2] = {{SEGA_SCD_SPACE_SUB_PRG_RAM, 0U, 0x20001U, SCD_MOD_ACCESS_READ}, {SEGA_SCD_SPACE_SUB_WORD_RAM, 0U, 0x40000U, SCD_MOD_ACCESS_READ}};
    check(session(big, 2U, caps)->rejection == "E_SUB_RAM_SNAPSHOT_RANGE", "more than the sub-memory limit is refused at attach");
  }
  g_widescreen_scd = WidescreenState{};
  g_widescreen_scd.mode = 20;
  auto s = session(ranges, 2U, caps);
  check(s->rejection.empty(), "the sub-memory provider attaches: " + s->rejection);
  ScdMachine *m = s->machine.m.get();
  m->ga.mode = 0U; /* 2M, the sub processor holds Word RAM and main's program window is closed: the copy is taken all the same */
  m->prg_ram[0x20000] = 0x12U;
  m->prg_ram[0x20001] = 0x34U;
  m->word_ram[0x200] = 0x56U;
  m->word_ram[0x201] = 0x78U;
  check(scd_mod_render_attached(m) == 0, "attached");
  auto t = std::make_unique<Target>();
  t->attach(m->mod_present_compat, m->mod_present_caps);
  check(scd_vdp_present_enable(m) == 0 && scd_vdp_present_set_extension(m, &t->ext) == 0, "presentation");
  check(s->machine.run_to_barrier(4U) && g_widescreen_scd.word_status == SEGA_MOD_OK && g_widescreen_scd.word_value == 0x12345678U && s->sched->fault.faulted == 0U,
        "render reads sub PRG RAM and sub Word RAM whichever processor holds them");
  m->ga.mode = SCD_MODE_1M;
  check(s->machine.run_to_barrier(5U) && g_widescreen_scd.word_status == SEGA_MOD_E_NOT_OWNER && s->sched->fault.faulted == 0U, "1M: sub Word RAM is unavailable, not a fault");
  scd_vdp_present_set_extension(m, nullptr);
}

// ---- ADR 0406: memory.write.sub.prg_ram and output.rumble ----
struct SubWriteState { uint32_t read_value = 0U, rumbles = 0U, low = 0U; int write_status = -1, rumble_status = -1; bool bad = false; } g_sub_write;
void sub_write_phase(void *, const SegaModHost *host) {
  if (host->phase != SEGA_MOD_PHASE_POST_INPUT || host->frame != 2U) return;
  const auto *f = static_cast<const SegaCdFeatures *>(host->platform_features);
  g_sub_write.write_status = host->write(SEGA_SCD_SPACE_SUB_PRG_RAM, 0x20000U, 2U, g_sub_write.bad ? 0x10000U : 0xABCDU);
  (void)host->read(SEGA_SCD_SPACE_SUB_PRG_RAM, 0x20000U, 2U, &g_sub_write.read_value);
  if (f->rumble != nullptr) g_sub_write.rumble_status = f->rumble(1U, 100U, 200U, 50U);
}
const SegaModProvider kSubWrite = {sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 8U, SEGA_MOD_PLATFORM, "sub-write", 1U, nullptr, sub_write_phase, nullptr, nullptr, nullptr, {}};
void count_rumble(void *, uint32_t, uint32_t low, uint32_t, uint32_t) { ++g_sub_write.rumbles; g_sub_write.low = low; }
void sub_write() {
  const ScdModRange ranges[1] = {{SEGA_SCD_SPACE_SUB_PRG_RAM, 0x20000U, 16U, SCD_MOD_ACCESS_READ | SCD_MOD_ACCESS_WRITE}};
  const uint64_t caps = cap(SEGA_MOD_CAP_MEMORY_READ) | cap(SEGA_MOD_CAP_MEMORY_WRITE_SUB_PRG_RAM) | cap(SEGA_MOD_CAP_OUTPUT_RUMBLE);
  for (const bool bad : {false, true}) {
    g_sub_write = SubWriteState{};
    g_sub_write.bad = bad;
    auto s = std::make_unique<Session>();
    s->config.ranges = ranges;
    s->config.range_count = 1U;
    s->config.memory_spaces_read = 1U << SEGA_SCD_SPACE_SUB_PRG_RAM;
    s->config.memory_spaces_write = 1U << SEGA_SCD_SPACE_SUB_PRG_RAM;
    check(s->init(&kSubWrite, caps, 0U, false), "the sub-memory writer attaches: " + s->rejection);
    ScdMachine *m = s->machine.m.get();
    m->mod_rumble = count_rumble;
    m->ga.mode = 0U; /* main's program window is closed: the access is direct */
    check(s->machine.run_to_barrier(5U), "frames");
    const uint32_t written = (static_cast<uint32_t>(m->prg_ram[0x20000]) << 8) | m->prg_ram[0x20001];
    if (bad)
      check(s->sched->fault.faulted == 1U && written == 0U && g_sub_write.rumbles == 0U, "a value wider than the write faults: nothing is written and nothing rumbles");
    else
      check(s->sched->fault.faulted == 0U && written == 0xABCDU && g_sub_write.read_value == 0xABCDU && g_sub_write.rumbles == 1U && g_sub_write.low == 100U,
            "the write is committed and read back without the sub bus, and the rumble reaches the host once");
  }
}

// ---- SEG-148-T019 (ADR 0362): scenery_approximate, per plane and per row: the words are presented, the credit is withheld, nothing is a fault ----
using RowSet = std::array<bool, 224>;
RowSet rows_of(const uint8_t *bits) {
  RowSet r{};
  for (unsigned y = 0; y < 224U; ++y) r[y] = ((bits[y >> 3U] >> (y & 7U)) & 1U) != 0U;
  return r;
}
RowSet rows_outside(unsigned from, unsigned to) {
  RowSet r{};
  for (unsigned y = 0; y < 224U; ++y) r[y] = y < from || y >= to;
  return r;
}
RowSet rows_inside(unsigned from, unsigned to) {
  RowSet r{};
  for (unsigned y = 0; y < 224U; ++y) r[y] = y >= from && y < to;
  return r;
}
void mark(WidescreenState &w, unsigned plane, unsigned from, unsigned to) {
  w.approx_planes |= 1U << plane;
  w.approx_from[plane] = from;
  w.approx_to[plane] = to;
}
struct Presented {
  std::unique_ptr<Session> s = std::make_unique<Session>();
  std::unique_ptr<Target> t = std::make_unique<Target>();
  uint64_t onset = 2;
  bool start(uint64_t caps) {
    if (!s->init(widescreen_scd_provider(nullptr), caps, 0U, true) || scd_mod_render_attached(s->machine.m.get()) != 0) return false;
    t->attach(s->machine.m->mod_present_compat, s->machine.m->mod_present_caps);
    return scd_vdp_present_enable(s->machine.m.get()) == 0 && scd_vdp_present_set_extension(s->machine.m.get(), &t->ext) == 0;
  }
  GenesisExtensionResult next() {
    ++onset;
    check(s->machine.run_to_barrier(onset), "frame " + std::to_string(onset));
    return t->ext.result;
  }
  ~Presented() { if (s->machine.m != nullptr) scd_vdp_present_set_extension(s->machine.m.get(), nullptr); }
};

// ---- ADR 0380: scenery_column_scroll (the pictures it gives are tests/genesis_viewer_effects_test.c's) ----
void columns() {
  {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.column_probe = 1U;
    Presented p;
    check(p.start(kExactCaps), "attach");
    (void)p.next();
    const GenesisVdpColumnScroll *c = genesis_vdp_column_scroll();
    check(g_widescreen_scd.column_status == SEGA_MOD_OK && p.s->sched->fault.faulted == 0U && c != nullptr, "the values are accepted and reach the producer");
    bool same = c != nullptr;
    for (int k = 0; same && k < GENESIS_VDP_COLUMN_COUNT; ++k)
      same = c->have[0][k] == 1U && c->value[0][k] == k + 1 && c->have[1][k] == (k >= 30 && k < 33 ? 1U : 0U) && c->value[1][k] == (k >= 30 && k < 33 ? k - 29 : 0);
    check(same, "each value belongs to its group");
    g_widescreen_scd.column_probe = 0U;
    (void)p.next();
    check(genesis_vdp_column_scroll() == nullptr, "they live for one frame");
  }
  for (const uint32_t probe : {2U, 3U, 4U, 7U, 8U, 9U}) {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.column_probe = probe;
    Presented p;
    check(p.start(kExactCaps), "attach");
    (void)p.next();
    check(g_widescreen_scd.column_status == SEGA_MOD_E_RANGE && p.s->sched->fault.faulted == 1U && std::string(p.s->sched->fault.cause) == "range" && genesis_vdp_column_scroll() == nullptr, "column probe " + std::to_string(probe) + " is a range fault");
  }
  {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.column_probe = 5U;
    Presented p;
    check(p.start(cap(SEGA_MOD_CAP_FRAME_VDP) | cap(SEGA_MOD_CAP_OVERLAY_RGBA)), "attach without scenery.words");
    (void)p.next();
    check(g_widescreen_scd.column_status == SEGA_MOD_E_CAPABILITY && std::string(p.s->sched->fault.cause) == "capability", "scenery_column_scroll needs scenery.words");
  }
  {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.column_probe = 6U;
    Presented p;
    check(p.start(kExactCaps), "attach");
    (void)p.next();
    check(g_widescreen_scd.column_status == SEGA_MOD_E_PHASE, "scenery_column_scroll outside render is SEGA_MOD_E_PHASE");
  }
}

void approximate() {
  const auto c2 = rgb_of(kCram2), c3 = rgb_of(kCram3);
  const std::size_t bytes = (320U + 2U * kSide) * 224U * 3U;
  const RowSet all = rows_inside(0U, 224U), none{};
  {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.both_planes = 1U;
    Presented p;
    check(p.start(kExactCaps), "attach");
    GenesisExtensionResult r = p.next();
    check(r.authored == 1U && r.authored_row_count == 224U && r.plane_authored_row_count[0] == 224U && r.plane_authored_row_count[1] == 224U && r.approximate_row_count[0] == 0U && r.approximate_row_count[1] == 0U,
          "unmarked: authored, every row credited to both planes");
    const std::vector<uint8_t> exact(p.t->surface.begin(), p.t->surface.begin() + static_cast<std::ptrdiff_t>(bytes));
    check(equal_rgb(p.t->pixel(p.t->surface, 0U, 60U), c2) && equal_rgb(p.t->pixel(p.t->surface, kSide + 320U, 60U), c3), "the left columns are plane A's word, the right columns plane B's");
    const auto same_picture = [&]() { return std::memcmp(exact.data(), p.t->surface.data(), bytes) == 0; };

    // one plane, some rows
    mark(g_widescreen_scd, 1U, 50U, 100U);
    r = p.next();
    check(g_widescreen_scd.approx_status == SEGA_MOD_OK && same_picture(), "plane B approximate: the same pixels, the words are presented");
    check(r.compat_accepted == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY) && r.compat_reason == 0U && r.authored == 0U && p.s->sched->fault.faulted == 0U, "served, no fault or decline, the frame is not authored");
    check(rows_of(r.plane_authored_rows[0]) == all && rows_of(r.plane_authored_rows[1]) == rows_outside(50U, 100U) && r.plane_authored_row_count[0] == 224U && r.plane_authored_row_count[1] == 174U,
          "credit withheld for exactly plane B's marked rows; plane A keeps all of its own");
    check(rows_of(r.approximate_rows[0]) == none && rows_of(r.approximate_rows[1]) == rows_inside(50U, 100U) && r.approximate_row_count[1] == 50U, "the approximate rows are reported per plane");
    check(rows_of(r.authored_rows) == all && r.authored_row_count == 224U, "a row with exact words of the other plane stays an authored row");

    // both planes on overlapping rows: only there is no exact word left
    mark(g_widescreen_scd, 0U, 60U, 70U);
    r = p.next();
    check(same_picture() && r.authored == 0U && rows_of(r.authored_rows) == rows_outside(60U, 70U) && r.authored_row_count == 214U && rows_of(r.plane_authored_rows[0]) == rows_outside(60U, 70U) &&
              rows_of(r.plane_authored_rows[1]) == rows_outside(50U, 100U),
          "rows marked on both planes are not authored rows");

    // the mark lives for one frame
    g_widescreen_scd.approx_planes = 0U;
    r = p.next();
    check(same_picture() && r.authored == 1U && r.authored_row_count == 224U && r.approximate_row_count[0] == 0U && r.approximate_row_count[1] == 0U, "the next frame without a mark is authored again");

    // the VDP's own word of a generic row is credited as a provider word; a mark withholds that credit too
    g_widescreen_scd.generic_b = 1U;
    r = p.next();
    const std::vector<uint8_t> generic(p.t->surface.begin(), p.t->surface.begin() + static_cast<std::ptrdiff_t>(bytes));
    check(r.authored == 1U && r.plane_authored_row_count[1] == 224U, "generic rows are credited (unchanged)");
    mark(g_widescreen_scd, 1U, 0U, 224U);
    r = p.next();
    check(std::memcmp(generic.data(), p.t->surface.data(), bytes) == 0 && r.authored == 0U && r.plane_authored_row_count[1] == 0U && r.approximate_row_count[1] == 224U && r.authored_row_count == 224U &&
              r.compat_reason == 0U,
          "approximate generic rows: the same pixels, no plane B credit");

    // the host-private flag is honoured only on the trusted attach: without it a flagged answer is an unanswered cell, never a credited one
    p.t->ext.compat_private_words = 0U;
    r = p.next();
    check(r.compat_reason == GENESIS_COMPAT_FAULT && r.authored == 0U, "no private words: the flagged value is not a word");
    p.t->ext.compat_private_words = 1U;
  }
  {   // the other plane left to the generic extension: exactly the marked rows lose the authored row; a mark on a plane without a window changes nothing
    g_widescreen_scd = WidescreenState{};
    Presented p;
    check(p.start(kExactCaps), "attach");
    mark(g_widescreen_scd, 1U, 0U, 224U);
    GenesisExtensionResult r = p.next();
    check(r.authored == 1U && r.authored_row_count == 224U && r.approximate_row_count[1] == 0U, "a mark on a plane without a window has no effect");
    g_widescreen_scd.approx_planes = 0U;
    mark(g_widescreen_scd, 0U, 8U, 24U);
    r = p.next();
    check(r.authored == 0U && rows_of(r.authored_rows) == rows_outside(8U, 24U) && r.authored_row_count == 208U && equal_rgb(p.t->pixel(p.t->surface, 0U, 10U), c2), "one window, marked rows: not authored rows, still presented");
    p.t->original();
    r = p.next();
    check(r.compat_accepted == GENESIS_COMPAT_HUD && r.approximate_row_count[0] == 0U && r.authored == 0U, "Original: no scenery is asked for, nothing is approximate");
    p.t->wide();
    // a mark hides no failure: cells the window does not answer stay a fault
    g_widescreen_scd.mode = 11;
    g_widescreen_scd.approx_planes = 0U;
    mark(g_widescreen_scd, 0U, 0U, 224U);
    r = p.next();
    check(r.compat_reason == GENESIS_COMPAT_FAULT && r.authored == 0U && r.authored_row_count == 0U && p.s->sched->fault.faulted == 0U, "an unanswered cell of a marked row still fails");
  }
  {   // a mark alone serves nothing
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.mode = 1;   // a wrong-margin placement withdraws the windows; the mark must not stand in for them
    Presented p;
    check(p.start(kExactCaps), "attach");
    mark(g_widescreen_scd, 0U, 0U, 224U);
    const GenesisExtensionResult r = p.next();
    check(r.compat_accepted == GENESIS_COMPAT_HUD && r.approximate_row_count[0] == 0U, "withdrawn scenery: nothing approximate is presented");
  }
  // negatives: range, capability and phase violations fault the callback; nothing is served
  struct Range { unsigned probe, rows, bytes, last; const char *what; };
  for (const Range &n : {Range{1U, 0U, 0U, 0U, "NULL mask"}, Range{2U, 0U, 0U, 0U, "plane 2"}, Range{3U, 0U, 0U, 0U, "a second submission for a plane"}, Range{4U, 0U, 0U, 0U, "rows 0"},
                         Range{4U, 449U, 57U, 0U, "rows 449"}, Range{4U, 224U, 27U, 0U, "short mask_bytes"}, Range{4U, 224U, 29U, 0U, "long mask_bytes"}, Range{4U, 4U, 1U, 0x10U, "a padding bit"}}) {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.approx_probe = n.probe;
    g_widescreen_scd.approx_rows = n.rows; g_widescreen_scd.approx_bytes = n.bytes; g_widescreen_scd.approx_last = n.last;
    Presented p;
    check(p.start(kExactCaps), "attach");
    const GenesisExtensionResult r = p.next();
    check(g_widescreen_scd.approx_status == SEGA_MOD_E_RANGE && p.s->sched->fault.faulted == 1U && std::string(p.s->sched->fault.cause) == "range" && r.compat_accepted == 0U, std::string("range fault: ") + n.what);
  }
  {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.approx_probe = 4U;
    g_widescreen_scd.approx_rows = 448U; g_widescreen_scd.approx_bytes = 56U;
    Presented p;
    check(p.start(kExactCaps), "attach");
    const GenesisExtensionResult r = p.next();
    check(g_widescreen_scd.approx_status == SEGA_MOD_OK && p.s->sched->fault.faulted == 0U && r.compat_accepted != 0U, "448 rows / 56 bytes are accepted");
  }
  {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.approx_probe = 5U;
    Presented p;
    check(p.start(cap(SEGA_MOD_CAP_FRAME_VDP) | cap(SEGA_MOD_CAP_OVERLAY_RGBA)), "attach without scenery.words");
    (void)p.next();
    check(g_widescreen_scd.approx_status == SEGA_MOD_E_CAPABILITY && p.s->sched->fault.faulted == 1U && std::string(p.s->sched->fault.cause) == "capability", "scenery_approximate needs scenery.words");
  }
  {
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.approx_probe = 6U;
    Presented p;
    check(p.start(kExactCaps), "attach");
    (void)p.next();
    check(g_widescreen_scd.approx_status == SEGA_MOD_E_PHASE, "scenery_approximate outside render is SEGA_MOD_E_PHASE");
  }
  {   // the same marks through the Genesis scheduled-mod host: identical result and surface
    g_widescreen_scd = WidescreenState{};
    g_widescreen_scd.both_planes = 1U;
    mark(g_widescreen_scd, 1U, 50U, 100U);
    mark(g_widescreen_scd, 0U, 60U, 70U);
    const WidescreenState script = g_widescreen_scd;
    Presented p;
    check(p.start(kExactCaps), "attach");
    GenesisExtensionResult r1 = p.next();
    r1.sequence = 0U;
    check(p.t->composes > 0U && r1.approximate_row_count[1] == 50U, "a Sega CD frame to replay");
    std::unique_ptr<GenesisRuntime> rt{new GenesisRuntime};
    std::memset(static_cast<void *>(rt.get()), 0, sizeof *rt);
    rt->pc = 0x200U; rt->sr = 0x2700U;
    auto capture = std::make_unique<GenesisRasterCapture>();
    std::memset(static_cast<void *>(capture.get()), 0, sizeof *capture);
    auto g = std::make_unique<Target>();
    void *state = nullptr;
    g->attach(segarecomp_patch_provider(&state), p.s->machine.m->mod_present_caps);
    capture->extension = &g->ext;
    rt->live_raster = capture.get();
    g_widescreen_gen = script;
    check(segarecomp_capture_mod_begin(rt.get()) == 0, "Genesis attach");
    std::memcpy(g->compat_ram.data(), p.t->work_ram.data(), g->compat_ram.size());
    g->ext.compat_ram_valid = 1U;
    GenesisExtensionResult r2{};
    genesis_frame_extension_run(&g->ext, p.t->vram.data(), p.t->raster.get(), p.t->native.get(), &r2);
    check(std::memcmp(&r1, &r2, sizeof r1) == 0 && std::memcmp(p.t->surface.data(), g->surface.data(), bytes) == 0, "Genesis: identical per-plane credit, approximate rows and surface");
    segarecomp_capture_mod_end(rt.get());
  }
}

}  // namespace

int main(int argc, char **argv) {
  const std::string only = argc > 1 ? argv[1] : "";
  if (only.empty() || only == "sega_cd") sega_cd_and_parity();
  if (only.empty() || only == "ordinary") ordinary();
  if (only.empty() || only == "capability") capability();
  if (only.empty() || only == "minor6") minor6();
  if (only.empty() || only == "vanilla") vanilla();
  if (only.empty() || only == "journal") journal();
  if (only.empty() || only == "bound") bound();
  if (only.empty() || only == "word_ram") word_ram();
  if (only.empty() || only == "sub_ram") sub_ram();
  if (only.empty() || only == "sub_write") sub_write();
  if (only.empty() || only == "suppress") suppress();
  if (only.empty() || only == "approximate") approximate();
  if (only.empty() || only == "columns") columns();
  if (failures != 0) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("mod render parity: ok\n");
  return 0;
}
