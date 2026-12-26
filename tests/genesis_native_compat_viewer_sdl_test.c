/* SEG-124 (ADR 0267): a verified native compatibility provider attached to the real SDL3 Genesis viewer adapter: the provider's frame verdict (and only that) decides
 * the provenance the host sees (authored scenery bypasses Comfort; a declined frame keeps Comfort), its scenery words fill the side columns, its HUD is drawn as an
 * overlay in visible side space only, and the end-of-run counters add up. A real GenesisRuntime publishes frames through the real live-frame/raster path; the adapter's
 * request sampling, present callback and the shared SvHost presenter run unmodified (dummy video driver, software renderer). Mock provider; no ROM, no clock. Strict C11. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "native_compat.h"
#include "runtime.h"
#include "sv_host.h"
#include "sv_layout.h"
#include "vdp_render.h"
#include "viewer_sdl3.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

typedef struct Rig {
  GenesisRuntime *r;
  GenesisFrameArtifact *frame;
  GenesisLiveFrameObserver observer;
  GenesisRasterCapture *capture;
  GenesisSdl3Viewer *viewer;
  GenesisViewerHost host;
  GenesisFrameExtension *ext;
  uint32_t pc;
  uint64_t presented;
} Rig;

static void put_be16(uint8_t *vram, unsigned addr, unsigned v) { vram[addr] = (uint8_t)(v >> 8); vram[addr + 1] = (uint8_t)v; }

/* Plane B: solid tile 1 (colour index 1 = dark red) everywhere; Plane A empty. The provider's scenery word is solid tile 2 (colour index 2 = green): clearly distinguishable. */
static void build_scene(GenesisRuntime *r) {
  uint16_t *regs = r->devices.vdp.registers;
  unsigned row, c;
  memset(r->devices.vdp.vram, 0, GENESIS_VDP_VRAM_BYTES);
  memset(&r->devices.vdp.vram[1 * 32], 0x11, 32);
  memset(&r->devices.vdp.vram[2 * 32], 0x22, 32);
  for (row = 0; row < 32; ++row)
    for (c = 0; c < 64; ++c) put_be16(r->devices.vdp.vram, 0xE000 + (row * 64 + c) * 2, 1);
  put_be16(r->devices.vdp.cram, 1 * 2, 7 << 1);              /* index 1: red */
  put_be16(r->devices.vdp.cram, 2 * 2, 7 << 5);              /* index 2: green */
  memset(regs, 0, sizeof(uint16_t) * GENESIS_VDP_REGISTER_COUNT);
  regs[1] = 0x44; regs[2] = 0x30; regs[3] = 0x34; regs[4] = 0x07; regs[5] = 0x7C; regs[12] = 0x81; regs[13] = 0x3F; regs[16] = 0x01;
}

static int rig_open(Rig *g) {
  memset(g, 0, sizeof *g);
  g->r = (GenesisRuntime *)calloc(1, sizeof *g->r);
  g->frame = (GenesisFrameArtifact *)calloc(1, sizeof *g->frame);
  g->capture = (GenesisRasterCapture *)calloc(1, sizeof *g->capture);
  g->viewer = genesis_sdl3_viewer_open("native compat test", 3);
  if (g->r == NULL || g->frame == NULL || g->capture == NULL || g->viewer == NULL) return -1;
  g->r->pc = 0x200u; g->r->sr = 0x2000u; g->r->a[7] = 0x00FF0000u + 0x8000u;
  build_scene(g->r);
  g->observer.producer = genesis_vdp_produce_frame;
  g->observer.latest = g->frame;
  g->capture->producer = genesis_vdp_produce_frame_raster;
  g->ext = genesis_sdl3_viewer_extension(g->viewer, &g->observer.sequence);
  g->capture->extension = g->ext;
  g->r->live_frame_observer = &g->observer;
  g->r->live_raster = g->capture;
  genesis_sdl3_viewer_host(g->viewer, &g->host);
  g->pc = 0x200u;
  return g->ext != NULL ? 0 : -1;
}
static void rig_close(Rig *g) {
  if (g->viewer != NULL) genesis_sdl3_viewer_close(g->viewer);
  free(g->r); free(g->frame); free(g->capture);
}
static int run_frame(Rig *g) {
  const uint64_t vf = g->r->virtual_frame_count;
  if (g->host.window_closed(g->host.ctx)) return -1;
  while (g->r->virtual_frame_count == vf) g->pc = genesis_runtime_retire_m68k_instruction(g->r, 4u, g->pc).next_pc;
  if (g->observer.sequence != g->presented && genesis_frame_artifact_is_populated(g->frame)) {
    if (g->host.present(g->host.ctx, g->frame) != 0) return -2;
    g->presented = g->observer.sequence;
  }
  return 0;
}
static void set_mode(Rig *g, SvWidescreenMode m, SvSideStyle style, int width) {
  SvHost *h = genesis_sdl3_viewer_sv_host(g->viewer);
  SvSettings s = *sv_host_settings(h);
  s.video.widescreen = m; s.video.widescreen_side_style = style; s.video.widescreen_width = width; s.video.aspect = SV_ASPECT_ORIGINAL; s.video.scale = SV_SCALE_INTEGER;
  sv_host_apply_settings(h, &s);
}

/* ---- the mock provider ---- */
typedef struct Mock { unsigned accept; uint8_t reason; unsigned prepared; int layer_mode; int no_fixed; int suppress; } Mock;
/* layer modes (SEG-140-T004): 0 none; 1 valid A, bad offset, valid C; 2 nine submitted (four descriptors, all valid); 3 every descriptor has a bad offset */
enum { LAYER_A_RGB_R = 200, LAYER_C_RGB_B = 200 };
static void mock_prepare(void *state, const GenesisCompatFrame *f, GenesisCompatDecision *out) {
  Mock *m = (Mock *)state;
  ++m->prepared;
  out->accepted = m->accept & f->requested;
  out->reason = m->reason;
  if (m->suppress != 0) {   /* SEG-148-T015: the scheduled adapter's host-private channel, named from prepare: sprite-table entry 0 */
    static const uint8_t mask[GENESIS_SPRITE_SUPPRESS_BYTES] = {1U};
    genesis_vdp_sprite_suppress_set(mask);
  }
}
static int mock_word(void *state, unsigned plane, unsigned row, int x, int hscroll, int vscroll, uint16_t *word) {
  (void)state; (void)row; (void)x; (void)hscroll; (void)vscroll;
  *word = plane == 0U ? 0U : 2U;   /* Plane A blank, Plane B: solid tile 2 */
  return 1;
}
static void put_layer(GenesisCompatOverlay *o, unsigned i, unsigned anchor, int dy, unsigned offset, int valid_pixels, uint8_t r, uint8_t g, uint8_t b) {
  GenesisCompatLayer *l = &o->layers[i];
  unsigned p;
  memset(l, 0, sizeof *l);
  l->width = 8; l->height = 8; l->anchor = (uint8_t)anchor; l->reference = 1; l->z = (uint8_t)i; l->dy = (int16_t)dy; l->offset = offset;
  if (valid_pixels) for (p = 0; p < 64U; ++p) { uint8_t *px = o->layer_rgba + offset + p * 4U; px[0] = r; px[1] = g; px[2] = b; px[3] = 255; }
}
static int mock_hud(void *state, GenesisCompatOverlay *o) {
  Mock *m = (Mock *)state;
  unsigned i;
  const unsigned bad = GENESIS_COMPAT_LAYER_BYTES - 8U;   /* an 8 x 8 image here would run 248 bytes past the host buffer */
  if (!m->no_fixed) {
    o->width = 12; o->height = 9;
    for (i = 0; i < 12U * 9U; ++i) { o->rgba[i * 4] = 10; o->rgba[i * 4 + 1] = 200; o->rgba[i * 4 + 2] = 233; o->rgba[i * 4 + 3] = 255; }
  }
  if (m->layer_mode != 0 && o->layer_rgba != NULL) {
    /* a trap just past the authorised images: if a rejected layer's pixels were ever read they would show as magenta */
    for (i = 0; i < 2U; ++i) { uint8_t *px = o->layer_rgba + bad + i * 4U; px[0] = 255; px[1] = 0; px[2] = 255; px[3] = 255; }
    if (m->layer_mode == 1) {
      put_layer(o, 0, 0, 60, 0, 1, LAYER_A_RGB_R, 10, 10);            /* top-left of the presentation */
      put_layer(o, 1, 4, 0, bad, 0, 0, 0, 0);                         /* centre, image leaves the buffer */
      put_layer(o, 2, 8, 0, 256, 1, 10, 10, LAYER_C_RGB_B);           /* bottom-right of the presentation */
      o->layer_count = 3;
    } else if (m->layer_mode == 2) {
      put_layer(o, 0, 0, 60, 0, 1, LAYER_A_RGB_R, 10, 10);
      put_layer(o, 1, 8, 0, 256, 1, 10, 10, LAYER_C_RGB_B);
      put_layer(o, 2, 2, 100, 512, 1, 30, 30, 30);
      put_layer(o, 3, 6, -20, 768, 1, 30, 30, 30);
      o->layer_count = 9;   /* more than the four the host holds: only four descriptors exist */
    } else {
      put_layer(o, 0, 0, 60, bad, 0, 0, 0, 0);
      put_layer(o, 1, 8, 0, bad - 4U, 0, 0, 0, 0);
      o->layer_count = 2;
    }
  }
  return 1;
}
static const GenesisNativeCompat k_mock = {GENESIS_NATIVE_COMPAT_ABI, "synthetic.mock", 1, GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD, mock_prepare, mock_word, mock_hud};

static int rgb_at(SDL_Surface *a, int x, int y, int *r, int *g, int *b) {
  Uint8 rr = 0, gg = 0, bb = 0, aa = 0;
  if (!SDL_ReadSurfacePixel(a, x, y, &rr, &gg, &bb, &aa)) return 0;
  *r = rr; *g = gg; *b = bb;
  return 1;
}
static int count_colour(SDL_Surface *a, int x0, int y0, int w, int h, int cr, int cg, int cb) {
  int x, y, r, g, b, n = 0;
  for (y = y0; y < y0 + h; ++y)
    for (x = x0; x < x0 + w; ++x) { rgb_at(a, x, y, &r, &g, &b); if (r == cr && g == cg && b == cb) ++n; }
  return n;
}

int main(void) {
  Rig g;
  SvHost *host;
  SvExtendedLayout lay;
  SDL_Surface *a;
  GenesisNativeCompatStats stats;
  Mock mock;
  int i, k;
  char file[600];
  const char *tmp = SDL_getenv("TMPDIR") ? SDL_getenv("TMPDIR") : "/tmp";
  snprintf(file, sizeof file, "%s/genesis_native_compat_sdl_%d.cfg", tmp, (int)SDL_GetTicks());
  remove(file);
  SDL_setenv_unsafe("SDL_VIDEODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_AUDIODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_RENDER_DRIVER", "software", 1);
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_SETTINGS", file, 1);
  if (rig_open(&g) != 0) { printf("FAIL: the viewer and its extension open\n"); return 1; }
  host = genesis_sdl3_viewer_sv_host(g.viewer);
  memset(&mock, 0, sizeof mock);
  mock.accept = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD;

  /* attachment is validated: nothing but the viewer's own extension target, an ABI-1 provider and a subset of its components */
  CHECK(genesis_sdl3_viewer_attach_native_compat(NULL, g.ext, &k_mock, &mock, 15U) != 0 && genesis_sdl3_viewer_attach_native_compat(g.viewer, NULL, &k_mock, &mock, 15U) != 0 &&
            genesis_sdl3_viewer_attach_native_compat(g.viewer, g.ext, NULL, &mock, 15U) != 0 && genesis_sdl3_viewer_attach_native_compat(g.viewer, g.ext, &k_mock, &mock, 0) != 0 &&
            genesis_sdl3_viewer_attach_native_compat(g.viewer, g.ext, &k_mock, &mock, 16U) != 0,
        "attachment refuses missing arguments, no component and an unknown component");
  { GenesisFrameExtension other; GenesisNativeCompat bad = k_mock; memset(&other, 0, sizeof other);
    CHECK(genesis_sdl3_viewer_attach_native_compat(g.viewer, &other, &k_mock, &mock, 15U) != 0, "a foreign extension target is refused");
    bad.abi_version = 7;
    CHECK(genesis_sdl3_viewer_attach_native_compat(g.viewer, g.ext, &bad, &mock, 15U) != 0 && g.ext->compat == NULL, "another ABI version is refused and nothing is attached"); }
  CHECK(genesis_sdl3_viewer_attach_native_compat(g.viewer, g.ext, &k_mock, &mock, 15U) == 0 && g.ext->compat == &k_mock && g.ext->compat_ram != NULL && g.ext->overlay_rgba != NULL, "a valid provider attaches");
  /* SEG-152-T007: the host-private answer code is enabled ONLY by the trusted attach function. An ordinary attach leaves it 0; a refused trusted attach leaves it 0 and attaches nothing; the table's name
   * and every other provider-controlled value cannot enable it (the table carries no such field). */
  CHECK(g.ext->compat_private_words == 0U, "an ordinary attach leaves compat_private_words 0");
  { GenesisNativeCompat named = k_mock, bad = k_mock; named.name = "scheduled-mod-host"; bad.abi_version = 7;
    CHECK(genesis_sdl3_viewer_attach_native_compat(g.viewer, g.ext, &named, &mock, 15U) == 0 && g.ext->compat_private_words == 0U, "a provider named like the adapter does not enable it");
    CHECK(genesis_sdl3_viewer_attach_scheduled_mod_compat(g.viewer, g.ext, &bad, &mock, 15U) != 0 && g.ext->compat_private_words == 0U, "an unsuccessful trusted attach leaves the flag 0");
    CHECK(genesis_sdl3_viewer_attach_scheduled_mod_compat(g.viewer, NULL, &k_mock, &mock, 15U) != 0 && g.ext->compat_private_words == 0U, "a trusted attach with a missing extension leaves the flag 0");
    CHECK(genesis_sdl3_viewer_attach_scheduled_mod_compat(g.viewer, g.ext, &k_mock, &mock, 15U) == 0 && g.ext->compat_private_words == 1U, "the trusted attach of the scheduled-mod adapter enables it");
    CHECK(genesis_sdl3_viewer_attach_native_compat(g.viewer, g.ext, &k_mock, &mock, 15U) == 0 && g.ext->compat_private_words == 0U, "re-attaching ordinarily clears it again"); }

  /* Level 3 + Comfort (the default style): frame 1 has no snapshot (declined: generic + Comfort); from frame 2 the provider serves the frame: authored, Comfort bypassed */
  set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_SIDE_COMFORT, 100);
  CHECK(run_frame(&g) == 0, "frame 1");
  CHECK(g.ext->result.compat_accepted == 0 && g.ext->result.compat_reason == GENESIS_COMPAT_STALE_STATE && sv_host_extension_source(host) == SV_EXTSRC_GENERIC && sv_host_side_treatment(host) == SV_TREAT_COMFORT,
        "first frame: no snapshot, generic provenance, Comfort treats the sides");
  CHECK(run_frame(&g) == 0, "frame 2");
  CHECK(g.ext->result.compat_accepted == 3 && g.ext->result.authored == 1 && sv_host_extension_source(host) == SV_EXTSRC_AUTHORED && sv_host_side_treatment(host) == SV_TREAT_PASSTHROUGH,
        "a served frame is authored: Comfort is bypassed");
  CHECK(sv_host_extension_side(host) == 39, "the extension is 39 pixels per side at 16:9");
  sv_host_toast(host, "");
  a = sv_host_capture_output(host);
  CHECK(a != NULL && sv_layout_extended_dest(a->w, a->h, 320, 224, 39, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER, &lay) == 0, "capture and layout");
  if (a == NULL) { rig_close(&g); return 1; }
  k = lay.native.w / 320;
  {
    const int ly = lay.native.y + 20 * k, lw = lay.native.x - lay.surface.x, rx = lay.native.x + lay.native.w, rw = lay.surface.x + lay.surface.w - rx;
    int r, gg, b;
    /* the provider's solid green tile is on both sides (a row away from the HUD); the native centre is the scene's own red */
    CHECK(count_colour(a, lay.surface.x, ly, lw, 1, 0, 255, 0) == lw && count_colour(a, rx, ly, rw, 1, 0, 255, 0) == rw, "the side columns are the provider's cells (solid green), not the VDP's wrapped red");
    rgb_at(a, lay.native.x + lay.native.w / 2, ly, &r, &gg, &b);
    CHECK(r == 255 && gg == 0 && b == 0, "the native centre is the game's own picture");
    /* the HUD overlay replaces the game's own: left edge at the left edge of the visible side, picture rows 1:1 (row 0 here) */
    {
      const int ox = lay.surface.x, oy = lay.native.y;
      CHECK(count_colour(a, ox, oy, 12 * k, 9 * k, 10, 200, 233) == 12 * k * 9 * k, "the HUD overlay is at the left edge of the visible side");
      CHECK(count_colour(a, rx, lay.native.y, rw, lay.native.h, 10, 200, 233) == 0 && count_colour(a, lay.native.x, lay.native.y, lay.native.w, lay.native.h, 10, 200, 233) == 0,
            "no overlay pixel on the right side or over the native picture (it is narrower than the side)");
    }
    SDL_DestroySurface(a);
  }
  /* the same frame retained: Borders replaces the sides (explicit user request) but the overlay stays; Raw shows the provider's cells */
  set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_SIDE_BORDERS, 100);
  sv_host_toast(host, ""); a = sv_host_capture_output(host);
  CHECK(a != NULL && sv_host_side_treatment(host) == SV_TREAT_BORDERS && count_colour(a, lay.surface.x, lay.native.y, lay.native.x - lay.surface.x, 9 * k, 10, 200, 233) > 0,
        "Borders keeps the HUD overlay");
  if (a != NULL) SDL_DestroySurface(a);

  /* the width slider: at 4:3 there is no visible side, so no extra scenery; the HUD that replaces the game's own is drawn inside the picture (at the place of the one it replaces, 0,0 here) */
  set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_SIDE_RAW, 0);
  sv_host_toast(host, ""); a = sv_host_capture_output(host);
  { const SvRect pic = sv_layout_dest(a != NULL ? a->w : 1, a != NULL ? a->h : 1, 320, 224, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER); const int kk = pic.w / 320;
    CHECK(a != NULL && sv_host_visible_side(host) == 0 && count_colour(a, pic.x, pic.y, pic.w, pic.h, 10, 200, 233) == 12 * kk * 9 * kk && count_colour(a, 0, 0, a->w, a->h, 0, 255, 0) == 0,
          "at 4:3 the HUD is drawn inside the picture and no extra scenery is shown"); }
  if (a != NULL) SDL_DestroySurface(a);
  set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_SIDE_RAW, 100);

  /* Level 2 keeps the provider (scenery authored) and the HUD; Original shows no extra scenery but keeps the HUD */
  set_mode(&g, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_COMFORT, 100);
  CHECK(run_frame(&g) == 0 && g.ext->result.authored == 1 && sv_host_extension_source(host) == SV_EXTSRC_AUTHORED, "Level 2 frame served by the provider");
  set_mode(&g, SV_WIDESCREEN_ORIGINAL, SV_SIDE_COMFORT, 100);
  { const unsigned before = mock.prepared;
    CHECK(run_frame(&g) == 0 && mock.prepared == before + 1 && g.ext->result.compat_accepted == GENESIS_COMPAT_HUD, "Original: the provider is asked for the HUD only");
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    CHECK(g.ext->request == 1 && g.ext->compat_components == GENESIS_COMPAT_HUD, "Original with a native HUD: the producer still runs, for the HUD only");
    CHECK(a != NULL && sv_host_extension_side(host) == 0 && count_colour(a, 0, 0, a->w, a->h, 10, 200, 233) > 0 && count_colour(a, 0, 0, a->w, a->h, 0, 255, 0) == 0, "Original shows no extra scenery but keeps the HUD");
    if (a != NULL) SDL_DestroySurface(a); }

  /* SEG-140-T004 (ADR 0303): positioned layers through the real runtime -> viewer path, rejected one by one */
  {
    uint32_t rej0 = 0, rej1 = 0;
    int last_index = -9, last_reason = -9;
    SvExtendedLayout lt;
    set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_SIDE_RAW, 100);
    mock.accept = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD; mock.reason = 0; mock.layer_mode = 0;
    CHECK(run_frame(&g) == 0 && run_frame(&g) == 0 && g.ext->layer_rgba != NULL && g.ext->result.layer_count == 0, "no layers: the frame is served as before");
    mock.layer_mode = 1;
    CHECK(run_frame(&g) == 0, "layer frame");
    sv_host_overlay_diag(host, &rej0, NULL, NULL);
    CHECK(run_frame(&g) == 0, "layer frame 2");
    sv_host_overlay_diag(host, &rej1, &last_index, &last_reason);
    CHECK(g.ext->result.layer_count == 3 && g.ext->result.layer_bad == 2U, "runtime: three submitted, only the descriptor whose image leaves the buffer is flagged");
    CHECK(rej1 == rej0 + 1 && last_index == 1 && last_reason == SV_OVR_NO_IMAGE && strcmp(sv_ovl_reject_name((SvOvReject)last_reason), "no_image") == 0, "viewer: exactly the invalid layer is rejected, with a stable diagnostic");
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    if (a != NULL && sv_layout_extended_dest(a->w, a->h, 320, 224, 39, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER, &lt) == 0) {
      const int kk = lt.native.w / 320;
      CHECK(count_colour(a, lt.surface.x, lt.native.y + 60 * kk, 8 * kk, 8 * kk, LAYER_A_RGB_R, 10, 10) == 64 * kk * kk, "valid layer before the bad one is drawn at its anchor");
      CHECK(count_colour(a, lt.surface.x + lt.surface.w - 8 * kk, lt.native.y + lt.native.h - 8 * kk, 8 * kk, 8 * kk, 10, 10, LAYER_C_RGB_B) == 64 * kk * kk, "valid layer after the bad one is drawn at its anchor");
      CHECK(count_colour(a, 0, 0, a->w, a->h, 255, 0, 255) == 0, "the rejected layer exposed no pixel outside its authorised buffer (no trap colour anywhere)");
      CHECK(count_colour(a, lt.surface.x, lt.native.y, 12 * kk, 9 * kk, 10, 200, 233) == 12 * kk * 9 * kk, "the fixed HUD is still drawn");
    } else CHECK(0, "layer capture");
    if (a != NULL) SDL_DestroySurface(a);
    mock.layer_mode = 2;
    CHECK(run_frame(&g) == 0, "overflow frame");
    sv_host_overlay_diag(host, &rej0, NULL, NULL);
    CHECK(run_frame(&g) == 0, "overflow frame 2");
    sv_host_overlay_diag(host, &rej1, &last_index, &last_reason);
    CHECK(g.ext->result.layer_count == 9 && g.ext->result.layer_bad == 0U && rej1 == rej0 + 5 && last_reason == SV_OVR_COUNT, "nine submitted: the five beyond the host's four are rejected by count, safely (no descriptor beyond the array is read)");
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    CHECK(a != NULL && count_colour(a, 0, 0, a->w, a->h, LAYER_A_RGB_R, 10, 10) == 64 * k * k && count_colour(a, 0, 0, a->w, a->h, 10, 10, LAYER_C_RGB_B) == 64 * k * k, "the four kept layers are drawn");
    if (a != NULL) SDL_DestroySurface(a);
    mock.layer_mode = 3;
    CHECK(run_frame(&g) == 0, "all-bad frame");
    sv_host_overlay_diag(host, &rej0, NULL, NULL);
    CHECK(run_frame(&g) == 0, "all-bad frame 2");
    sv_host_overlay_diag(host, &rej1, NULL, NULL);
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    CHECK(g.ext->result.layer_bad == 3U && rej1 == rej0 + 2 && a != NULL && count_colour(a, 0, 0, a->w, a->h, 255, 0, 255) == 0 && count_colour(a, 0, 0, a->w, a->h, 10, 200, 233) > 0,
          "every layer rejected: both reported, the fixed HUD is still drawn, no trap pixel");
    if (a != NULL) SDL_DestroySurface(a);
    mock.layer_mode = 1; mock.no_fixed = 1;
    CHECK(run_frame(&g) == 0 && run_frame(&g) == 0, "layers-only frames");
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    CHECK(a != NULL && count_colour(a, 0, 0, a->w, a->h, 10, 200, 233) == 0 && count_colour(a, 0, 0, a->w, a->h, LAYER_A_RGB_R, 10, 10) == 64 * k * k, "a layers-only provider draws its layers and no fixed HUD");
    if (a != NULL) SDL_DestroySurface(a);
    mock.layer_mode = 0; mock.no_fixed = 0;
  }

  /* a provider that declines: the generic frame with Comfort, no HUD, and the verdict reason is counted */
  set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_SIDE_COMFORT, 100);
  mock.accept = 0; mock.reason = GENESIS_COMPAT_UNSUPPORTED_SCENE;
  for (i = 0; i < 3; ++i) CHECK(run_frame(&g) == 0, "declined frame");
  CHECK(g.ext->result.compat_accepted == 0 && g.ext->result.authored == 0 && sv_host_extension_source(host) == SV_EXTSRC_GENERIC && sv_host_side_treatment(host) == SV_TREAT_COMFORT,
        "a declined frame is generic and keeps Comfort");
  sv_host_toast(host, ""); a = sv_host_capture_output(host);
  CHECK(a != NULL && count_colour(a, 0, 0, a->w, a->h, 10, 200, 233) == 0, "a declined frame draws no HUD");
  if (a != NULL) SDL_DestroySurface(a);
  /* HUD only: authored is not claimed, Comfort still treats the (generic) scenery, the overlay is drawn */
  mock.accept = GENESIS_COMPAT_HUD; mock.reason = 0;
  for (i = 0; i < 2; ++i) CHECK(run_frame(&g) == 0, "HUD-only frame");
  CHECK(g.ext->result.compat_accepted == GENESIS_COMPAT_HUD && g.ext->result.authored == 0 && sv_host_extension_source(host) == SV_EXTSRC_GENERIC && sv_host_side_treatment(host) == SV_TREAT_COMFORT,
        "HUD only: generic scenery still gets Comfort");
  sv_host_toast(host, ""); a = sv_host_capture_output(host);
  CHECK(a != NULL && count_colour(a, 0, 0, a->w, a->h, 10, 200, 233) > 0, "HUD only: the overlay is drawn");
  if (a != NULL) SDL_DestroySurface(a);

  /* SEG-148-T015 (ADR 0360): a suppressed game sprite leaves the PRESENTED native area (the guest's frame keeps it), only together with the HUD */
  {
    uint8_t *vram = g.r->devices.vdp.vram;
    memset(&vram[3 * 32], 0x33, 32);
    put_be16(g.r->devices.vdp.cram, 3 * 2, 7 << 9);                       /* index 3: blue */
    put_be16(vram, 0xF800, 128 + 100); put_be16(vram, 0xF802, 0); put_be16(vram, 0xF804, 0x8003U); put_be16(vram, 0xF806, 128 + 100);   /* entry 0: one high-priority cell at (100, 100) */
    set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_SIDE_RAW, 100);
    mock.accept = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD;
    for (i = 0; i < 2; ++i) CHECK(run_frame(&g) == 0, "sprite frame");
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    CHECK(a != NULL && g.ext->result.sprites_suppressed == 0 && count_colour(a, 0, 0, a->w, a->h, 0, 0, 255) == 64 * k * k, "the game's sprite is in the presented picture");
    if (a != NULL) SDL_DestroySurface(a);
    mock.suppress = 1;
    CHECK(run_frame(&g) == 0, "suppressed frame");
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    CHECK(a != NULL && g.ext->result.sprites_suppressed == 1 && count_colour(a, 0, 0, a->w, a->h, 0, 0, 255) == 0 && count_colour(a, 0, 0, a->w, a->h, 10, 200, 233) > 0,
          "suppressed: no pixel of the sprite in the window, the HUD overlay drawn");
    if (a != NULL) SDL_DestroySurface(a);
    CHECK(g.frame->pixels[100 * 320 + 100] == 3U, "the guest's own frame artifact keeps the sprite");
    set_mode(&g, SV_WIDESCREEN_ORIGINAL, SV_SIDE_COMFORT, 100);
    CHECK(run_frame(&g) == 0, "suppressed frame in Original");
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    CHECK(a != NULL && g.ext->result.sprites_suppressed == 1 && count_colour(a, 0, 0, a->w, a->h, 0, 0, 255) == 0 && count_colour(a, 0, 0, a->w, a->h, 10, 200, 233) > 0, "Original: the same");
    if (a != NULL) SDL_DestroySurface(a);
    set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_SIDE_RAW, 100);
    mock.accept = GENESIS_COMPAT_SCENERY;   /* no HUD component: nothing is suppressed */
    for (i = 0; i < 2; ++i) CHECK(run_frame(&g) == 0, "frame without a HUD");
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    CHECK(a != NULL && g.ext->result.sprites_suppressed == 0 && count_colour(a, 0, 0, a->w, a->h, 0, 0, 255) == 64 * k * k, "without an accepted HUD the sprite stays");
    if (a != NULL) SDL_DestroySurface(a);
    /* the replacement is atomic: one layer the producer cannot transport brings the game's sprite back AND takes the HUD overlay and the good layers away (never the HUD twice) */
    mock.accept = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD;
    mock.layer_mode = 1;
    for (i = 0; i < 2; ++i) CHECK(run_frame(&g) == 0, "frame with a bad layer");
    sv_host_toast(host, ""); a = sv_host_capture_output(host);
    CHECK(a != NULL && g.ext->result.sprites_suppressed == 0 && count_colour(a, 0, 0, a->w, a->h, 0, 0, 255) == 64 * k * k, "a bad layer: the game's sprite is in the window");
    CHECK(a != NULL && count_colour(a, 0, 0, a->w, a->h, 10, 200, 233) == 0 && count_colour(a, 0, 0, a->w, a->h, LAYER_A_RGB_R, 10, 10) == 0 && count_colour(a, 0, 0, a->w, a->h, 10, 10, LAYER_C_RGB_B) == 0,
          "a bad layer: nothing of the replacement is drawn");
    if (a != NULL) SDL_DestroySurface(a);
    mock.layer_mode = 0;
    mock.suppress = 0;
  }

  genesis_sdl3_viewer_native_compat_stats(g.viewer, &stats);
  CHECK(stats.frames >= 8 && stats.authored >= 2 && stats.hud_frames >= 4 && stats.declined[GENESIS_COMPAT_STALE_STATE] >= 1 && stats.declined[GENESIS_COMPAT_UNSUPPORTED_SCENE] >= 3,
        "the end-of-run counters add up");
  rig_close(&g);
  if (failures != 0) { printf("genesis_native_compat_viewer_sdl_test: %d failure(s)\n", failures); return 1; }
  printf("genesis_native_compat_viewer_sdl_test: OK\n");
  return 0;
}
