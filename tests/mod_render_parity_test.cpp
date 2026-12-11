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
//   vanilla        the native frame and the guest state are those of the same machine without a mod.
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
} WidescreenState;
extern WidescreenState g_widescreen_scd, g_widescreen_gen;
extern unsigned g_scd_minor6_calls, g_scd_minor6_audio_null, g_scd_minor6_placeholders_null;
}

#include <array>
#include <cstdio>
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
    if (genesis_vdp_produce_frame_raster_aux(vram_in, raster_in, t->scratch.get(), t->aux.get()) != 0) return -1;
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
    config.frame_done = frame_done;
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
  check(r.sequence == 4U && r.status == GENESIS_EXT_PARTIAL && (r.flags & GENESIS_EXT_FLAG_NO_VRAM_JOURNAL) != 0U && r.side == kSide && r.native_w == 320U && r.native_h == 224U && r.shift == 0,
        "the frame of onset 4 is produced Partial (no VRAM journal), 32 columns per side");
  check(r.compat_accepted == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY) && std::string(r.scene) == "wide" && r.authored == 0U, "HUD and scenery accepted, the scene token served; not authored without a journal");
  check(g_widescreen_scd.last_side == kSide && g_widescreen_scd.margin_seen == kSide && g_widescreen_scd.last_flags == 0U && g_widescreen_scd.last_requested == (GENESIS_COMPAT_HUD | GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_SPRITES) &&
            g_widescreen_scd.last_frame == 3U,
        "the view: this frame's side, no frame-start VRAM, the requested components; host->frame = the frame whose frame-end ran at the onset");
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

}  // namespace

int main(int argc, char **argv) {
  const std::string only = argc > 1 ? argv[1] : "";
  if (only.empty() || only == "sega_cd") sega_cd_and_parity();
  if (only.empty() || only == "ordinary") ordinary();
  if (only.empty() || only == "capability") capability();
  if (only.empty() || only == "minor6") minor6();
  if (only.empty() || only == "vanilla") vanilla();
  if (failures != 0) {
    std::printf("%d failure(s)\n", failures);
    return 1;
  }
  std::printf("mod render parity: ok\n");
  return 0;
}
