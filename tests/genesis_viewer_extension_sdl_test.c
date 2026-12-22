/* SEG-118 (ADR 0262) / SEG-121 (ADR 0264): the real SDL3 Genesis viewer adapter showing Level 2 extended backgrounds and Level 3 sprites, read back from the rendered output.
 *
 * Project-authored synthetic VDP scene (Plane B columns of solid colour tiles; no ROM, no clock). A real GenesisRuntime publishes frames through
 * the real live-frame/raster path with the adapter's extension target attached; the adapter's own request sampling, present callback, capability
 * report and the shared SvHost presenter run unmodified (dummy video driver, software renderer). The expected colour of every probed pixel is derived
 * from the tile/cell arithmetic of the scene, not from the renderer. Strict C11. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runtime.h"
#include "sv_style_probe.h"
#include "sv_host.h"
#include "sv_layout.h"
#include "vdp_render.h"
#include "viewer_sdl3.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

static const unsigned kColors[5][3] = {{0, 0, 0}, {7, 0, 0}, {0, 7, 0}, {0, 0, 7}, {7, 7, 0}};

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

/* Plane B (0xE000, 64x32): cell column c shows solid tile 1 + (c % 4) (colour index 1..4); Plane A and the window are empty (transparent). */
static void build_scene(GenesisRuntime *r, int h40, int window_left) {
  uint16_t *regs = r->devices.vdp.registers;
  unsigned i, row, c;
  memset(r->devices.vdp.vram, 0, GENESIS_VDP_VRAM_BYTES);
  for (i = 1; i <= 4; ++i) memset(&r->devices.vdp.vram[i * 32], (int)((i << 4) | i), 32);
  for (row = 0; row < 32; ++row)
    for (c = 0; c < 64; ++c) put_be16(r->devices.vdp.vram, 0xE000 + (row * 64 + c) * 2, 1 + (c % 4));
  for (i = 1; i <= 4; ++i) put_be16(r->devices.vdp.cram, i * 2, (kColors[i][2] << 9) | (kColors[i][1] << 5) | (kColors[i][0] << 1));
  memset(regs, 0, sizeof(uint16_t) * GENESIS_VDP_REGISTER_COUNT);
  regs[1] = 0x04; regs[2] = 0x30; regs[3] = 0x34; regs[4] = 0x07; regs[5] = 0x7C; regs[11] = 0x00;
  regs[12] = (uint16_t)(h40 ? 0x81 : 0x00); regs[13] = 0x3F; regs[16] = 0x01;
  if (window_left) regs[17] = 2; /* the window plane owns the left columns */
  /* SEG-121: two solid magenta sprites (colour index 5, high priority) on rows 108..115: one crosses the left edge (x = -12..3), one lies wholly in the
   * right extension (x = 324..339). The table sits at 0xF800 (register 5 = 0x7C), clear of Plane B (0xE000..0xEFFF). */
  memset(&r->devices.vdp.vram[5 * 32], 0x55, 64);
  put_be16(r->devices.vdp.cram, 5 * 2, (7 << 9) | (0 << 5) | (7 << 1));
  { static const unsigned sat[2][4] = {{236, 0x0401, 0x8005, 116}, {236, 0x0400, 0x8005, 452}}; /* y+128 | size,link | attr | x+128 */
    for (i = 0; i < 2; ++i) { put_be16(r->devices.vdp.vram, 0xF800 + i * 8, sat[i][0]); put_be16(r->devices.vdp.vram, 0xF802 + i * 8, sat[i][1]);
      put_be16(r->devices.vdp.vram, 0xF804 + i * 8, sat[i][2]); put_be16(r->devices.vdp.vram, 0xF806 + i * 8, sat[i][3]); } }
}

/* screen column x (any integer) on the sprite rows -> colour of the scene, hscroll 0, 64 cells wide. The sprites are part of the native picture where
 * they overlap it; beside it they exist only for a Level 3 frame (`level3`). */
static void expected_rgb(int x, int native_w, int level3, uint8_t out[3]) {
  int px = x % 512; if (px < 0) px += 512;
  { const int in_native = x >= 0 && x < native_w;
    if (((x >= -12 && x < 4) || (x >= 324 && x < 340)) && (in_native || level3)) { out[0] = 255; out[1] = 0; out[2] = 255; return; } }
  { const unsigned t = 1 + (unsigned)(px / 8) % 4;
    out[0] = (uint8_t)(kColors[t][0] * 255 / 7); out[1] = (uint8_t)(kColors[t][1] * 255 / 7); out[2] = (uint8_t)(kColors[t][2] * 255 / 7); }
}

static int rig_open(Rig *g, int h40, int window_left) {
  memset(g, 0, sizeof *g);
  g->r = (GenesisRuntime *)calloc(1, sizeof *g->r);
  g->frame = (GenesisFrameArtifact *)calloc(1, sizeof *g->frame);
  g->capture = (GenesisRasterCapture *)calloc(1, sizeof *g->capture);
  g->viewer = genesis_sdl3_viewer_open("extension test", 3);
  if (g->r == NULL || g->frame == NULL || g->capture == NULL || g->viewer == NULL) return -1;
  g->r->pc = 0x200u; g->r->sr = 0x2000u; g->r->a[7] = 0x00FF0000u + 0x8000u;
  build_scene(g->r, h40, window_left);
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

/* One host slice as genesis_viewer_run does it: poll/sample (requested mode read here), run the guest to the next virtual frame boundary, then present. */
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

static void set_mode(Rig *g, SvWidescreenMode m, SvAspect aspect, SvScaleMode scale) {
  SvHost *h = genesis_sdl3_viewer_sv_host(g->viewer);
  SvSettings s = *sv_host_settings(h);
  s.video.widescreen = m; s.video.widescreen_side_style = SV_SIDE_RAW; /* SEG-123: these suites verify the raw extension pixels */ s.video.aspect = aspect; s.video.scale = scale;
  sv_host_apply_settings(h, &s);
}

static int pixel(SDL_Surface *a, int x, int y, uint8_t out[3]) {
  Uint8 r = 0, g = 0, b = 0, al = 0;
  if (!SDL_ReadSurfacePixel(a, x, y, &r, &g, &b, &al)) return 0;
  out[0] = r; out[1] = g; out[2] = b;
  return 1;
}
static uint64_t surface_hash(SDL_Surface *s) {
  uint64_t h = UINT64_C(1469598103934665603);
  int x, y;
  uint8_t p[3];
  for (y = 0; y < s->h; ++y) for (x = 0; x < s->w; ++x) { pixel(s, x, y, p); h = (h ^ (uint64_t)((unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16))) * UINT64_C(1099511628211); }
  return h;
}

/* Checks the rendered output: the native picture exactly centred at whole-number scale, and the scenery on both sides. */
static int check_extended_output(Rig *g, const char *name, int native_w, int side, int level3) {
  SvHost *h = genesis_sdl3_viewer_sv_host(g->viewer);
  SvExtendedLayout lay;
  SDL_Surface *a;
  int k, x, ok = 1, scenery_ok = 1;
  char what[128];
  sv_host_toast(h, "");
  a = sv_host_capture_output(h);
  snprintf(what, sizeof what, "%s: output captured", name);
  CHECK(a != NULL, what);
  if (a == NULL) return 0;
  snprintf(what, sizeof what, "%s: layout", name);
  CHECK(sv_layout_extended_dest(a->w, a->h, native_w, 224, side, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER, &lay) == 0, what);
  k = lay.native.w / native_w;
  snprintf(what, sizeof what, "%s: whole-number scale and exact centre", name);
  CHECK(k >= 1 && lay.native.w == native_w * k && lay.native.x == lay.surface.x + side * k && lay.surface.w == (native_w + 2 * side) * k, what);
  for (x = -side; x < native_w + side; x += 3) {
    uint8_t got[3], want[3];
    const int sx = lay.native.x + x * k + k / 2;
    const int sy = lay.surface.y + lay.surface.h / 2;
    expected_rgb(x, native_w, level3, want);
    if (!pixel(a, sx, sy, got) || memcmp(got, want, 3) != 0) { if (x < 0 || x >= native_w) scenery_ok = 0; else ok = 0; }
  }
  snprintf(what, sizeof what, "%s: real scenery on both sides of the picture", name);
  CHECK(scenery_ok, what);
  snprintf(what, sizeof what, "%s: native centre columns match the scene", name);
  CHECK(ok, what);
  SDL_DestroySurface(a);
  return scenery_ok && ok;
}

/* ADR 0377: how far the picture on screen is scrolled (0..31, the scene's period) on a row without sprites; -1 = no whole position fits. The probe covers the picture and both extensions. */
static int shown_scroll(Rig *g, int side) {
  SDL_Surface *a = sv_host_capture_output(genesis_sdl3_viewer_sv_host(g->viewer));
  SvExtendedLayout lay;
  int s, x, found = -1;
  if (a == NULL || sv_layout_extended_dest(a->w, a->h, 320, 224, side, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER, &lay) != 0) { SDL_DestroySurface(a); return -1; }
  for (s = 0; s < 32 && found < 0; ++s) {
    int ok = 1;
    for (x = -side; x < 320 + side && ok; ++x) {
      uint8_t got[3], want[3];
      const int k = lay.native.w / 320;
      expected_rgb(x - s + 512, 320, 0, want);
      if (x - s < 4 && x - s >= -12) continue;   /* expected_rgb describes a sprite row there */
      ok = pixel(a, lay.native.x + x * k + k / 2, lay.surface.y + 50 * k, got) && memcmp(got, want, 3) == 0;
    }
    if (ok) found = s;
  }
  SDL_DestroySurface(a);
  return found;
}

/* The effects on the real adapter: Plane B scrolls 8 pixels per frame, at 90 pictures a second. The last picture shown for a frame is on the uniform clock between the two frames, never outside them. */
static void effects_test(void) {
  Rig g;
  SvHost *host;
  SvSettings s;
  int i, between = 0, whole = 0, inside = 1;
  uint32_t acc, rej, tex, acc2, rej2, tex2;
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_EFFECTS_IMMEDIATE", "1", 1);
  if (rig_open(&g, 1, 0) != 0) { CHECK(0, "effects rig"); return; }
  genesis_sdl3_viewer_attach_effects(g.viewer);
  host = genesis_sdl3_viewer_sv_host(g.viewer);
  set_mode(&g, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  sv_host_toast(host, "");
  for (i = 0; i < 2; ++i) CHECK(run_frame(&g) == 0, "a frame without effects");
  CHECK(shown_scroll(&g, 39) == 0, "effects attached but off: the finished frame");
  s = *sv_host_settings(host); s.video.vsync = 0; s.video.fps_target = 90; sv_host_apply_settings(host, &s);
  CHECK(run_frame(&g) == 0, "the first frame with Smooth Motion");
  sv_host_extension_stats(host, &acc, &rej, &tex);
  for (i = 1; i <= 12; ++i) {
    int from = (i - 1) * 8 % 32, at;
    put_be16(g.r->devices.vdp.vram, 0xFC02, (unsigned)(i * 8));
    CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39, "a scrolling frame, widescreen kept");
    at = shown_scroll(&g, 39);
    if (at < 0) { inside = 0; continue; }
    at = (at - from + 32) % 32;
    if (at > 8) inside = 0;
    if (at > 0 && at < 8) ++between;
    if (at == 0 || at == 8) ++whole;
  }
  CHECK(inside, "every picture is the scene at one whole position between the two frames, in the picture and in the margins");
  CHECK(between >= 4, "pictures between the frames are really shown");
  sv_host_extension_stats(host, &acc2, &rej2, &tex2);
  CHECK(acc2 - acc == 12U && rej2 == rej, "extra pictures of a frame are not counted as frames");
  s.video.fps_target = SV_FPS_CONSOLE; sv_host_apply_settings(host, &s);
  put_be16(g.r->devices.vdp.vram, 0xFC02, 5U);
  CHECK(run_frame(&g) == 0 && shown_scroll(&g, 39) == 5, "off again: the finished frame at once");
  (void)whole;
  rig_close(&g);
  SDL_unsetenv_unsafe("SEGARECOMP_VIEWER_EFFECTS_IMMEDIATE");
}

int main(void) {
  Rig g;
  SvHost *host;
  SDL_Surface *a;
  uint64_t original_hash = 0;
  SvWidescreenCaps caps;
  const char *tmp = SDL_getenv("TMPDIR") ? SDL_getenv("TMPDIR") : "/tmp";
  char file[600];
  uint32_t acc, rej, tex;
  int i;
  snprintf(file, sizeof file, "%s/genesis_ext_sdl_%d.cfg", tmp, (int)SDL_GetTicks());
  remove(file);
  SDL_setenv_unsafe("SDL_VIDEODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_AUDIODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_RENDER_DRIVER", "software", 1);
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_SETTINGS", file, 1);

  /* SEG-122: a Patched program carries the digest of the image it was built from in SEGARECOMP_ROM_SHA256 and the ORIGINAL library game in SEGARECOMP_PROFILE_ID:
   * the per-game widescreen profile must follow the library game (shared by Vanilla and Patched), not the patched image. */
  SDL_setenv_unsafe("SEGARECOMP_ROM_SHA256", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", 1);
  SDL_setenv_unsafe("SEGARECOMP_PROFILE_ID", "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1);
  if (rig_open(&g, 1, 0) != 0) { printf("FAIL: the viewer and its extension open\n"); return 1; }
  host = genesis_sdl3_viewer_sv_host(g.viewer);
  CHECK(sv_host_profile_path(host) != NULL && strstr(sv_host_profile_path(host), "genesis-aaaaaaaa") != NULL && strstr(sv_host_profile_path(host), "bbbbbbbb") == NULL,
        "SEG-122: the per-game profile follows SEGARECOMP_PROFILE_ID (the library game), not the digest of the patched image");
  SDL_unsetenv_unsafe("SEGARECOMP_ROM_SHA256");
  SDL_unsetenv_unsafe("SEGARECOMP_PROFILE_ID");

  /* a viewer that attached an extension reports Level 2 capable and Level 3 at best Partial (a game may place no object beside the picture) */
  sv_host_widescreen_caps(host, &caps);
  CHECK(caps.extended == SV_WS_AVAILABLE && caps.enhanced == SV_WS_PARTIAL, "caps: Level 2 capable, Level 3 Partial");

  /* ---- Original: nothing is produced, the output is the plain picture ---- */
  set_mode(&g, SV_WIDESCREEN_ORIGINAL, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  for (i = 0; i < 3; ++i) CHECK(run_frame(&g) == 0, "Original frame");
  CHECK(g.ext->request == 0 && g.ext->produced == 0 && sv_host_extension_side(host) == 0 && g.ext->result.status == GENESIS_EXT_NONE, "Original: no extension work, no extension shown");
  sv_host_toast(host, "");
  a = sv_host_capture_output(host);
  CHECK(a != NULL, "Original capture");
  if (a != NULL) { original_hash = surface_hash(a); SDL_DestroySurface(a); }

  /* ---- Level 2 (requested live): real scenery on both sides, exactly centred ---- */
  set_mode(&g, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39, "Level 2: H40 gets 39 source pixels on each side");
  CHECK(g.ext->result.status == GENESIS_EXT_AVAILABLE && g.ext->result.sequence == g.observer.sequence, "Level 2: Available, stamped with the presented frame");
  check_extended_output(&g, "Level 2 H40", 320, 39, 0);
  sv_host_widescreen_caps(host, &caps);
  CHECK(caps.extended == SV_WS_AVAILABLE, "caps: Available after a clean frame");
  CHECK(sv_host_widescreen_effective(host) == SV_WIDESCREEN_EXTENDED_BACKGROUNDS, "effective mode is Level 2");

  /* ---- Level 3: the sprites beside the picture appear, wholly under one produced mode ---- */
  set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39 && sv_host_widescreen_effective(host) == SV_WIDESCREEN_ENHANCED_GAMEPLAY, "Level 3: effective Level 3, scenery extended");
  CHECK(g.ext->result.mode == GENESIS_EXT_MODE_SPRITES && g.ext->result.status == GENESIS_EXT_PARTIAL && g.ext->result.sprite_pixels > 0, "Level 3: a Partial frame carrying sprite pixels");
  check_extended_output(&g, "Level 3 H40", 320, 39, 1);
  sv_host_widescreen_caps(host, &caps);
  CHECK(caps.enhanced == SV_WS_PARTIAL && strstr(sv_widescreen_status(SV_WIDESCREEN_ENHANCED_GAMEPLAY, &caps), "Sprites appear beside the picture only where the game places them") != NULL, "Level 3: Partial with the explanatory note");
  CHECK(sv_host_settings(host)->video.widescreen == SV_WIDESCREEN_ENHANCED_GAMEPLAY, "the Level 3 preference is kept");
  /* a Level 3 surface left over while the user steps down to Level 2 is never shown: the host refuses content above the requested level */
  set_mode(&g, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  CHECK(g.host.present(g.host.ctx, g.frame) == 0 && sv_host_extension_side(host) == 0, "a pending Level 3 frame is refused once Level 2 is requested");
  CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39 && g.ext->result.mode == GENESIS_EXT_MODE_BACKGROUNDS && g.ext->result.sprite_pixels == 0, "Level 2 again: the next frame is background only");
  check_extended_output(&g, "Level 2 after Level 3 (no stale sprite pixels)", 320, 39, 0);
  set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  CHECK(run_frame(&g) == 0 && g.ext->result.mode == GENESIS_EXT_MODE_SPRITES, "Level 3 again");

  /* ---- SEG-123: the side styles on this real adapter frame (Level 3 on screen), H40 and H32, then Level 2 ---- */
  CHECK(sv_style_probe(host, "Genesis Level 3 H40 styles", 320, 224, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER) == 0, "Genesis Level 3 H40: the side styles behave");
  /* SEG-123 amendment: a width change touches neither the guest nor the producer */
  { const uint64_t vf = g.r->virtual_frame_count, ob = g.observer.sequence;
    const uint64_t pc0 = (uint64_t)g.pc;
    SvSettings s = *sv_host_settings(host);
    s.video.widescreen_width = 40; sv_host_apply_settings(host, &s);
    CHECK(sv_host_visible_side(host) < 39 && sv_host_extension_side(host) == 39, "the width narrows the visible side, the produced side stays");
    s.video.widescreen_width = 100; sv_host_apply_settings(host, &s);
    CHECK(vf == g.r->virtual_frame_count && ob == g.observer.sequence && pc0 == (uint64_t)g.pc && sv_host_visible_side(host) == 39, "a width change executes nothing and produces nothing"); }
  set_mode(&g, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39, "Level 2 frame for the style probe");
  CHECK(sv_style_probe(host, "Genesis Level 2 H40 styles", 320, 224, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER) == 0, "Genesis Level 2 H40: the side styles behave");
  set_mode(&g, SV_WIDESCREEN_ENHANCED_GAMEPLAY, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  CHECK(run_frame(&g) == 0, "Level 3 frame");

  /* ---- 4:3 pixel shape: more extension, native stays 4:3 ---- */
  set_mode(&g, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_ASPECT_4_3, SV_SCALE_FIT);
  CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 53, "4:3 aspect: 53 source pixels per side");
  set_mode(&g, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);

  /* ---- back to Original: the output equals the first Original capture byte for byte ---- */
  set_mode(&g, SV_WIDESCREEN_ORIGINAL, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 0, "back to Original on the next frame");
  sv_host_toast(host, "");
  a = sv_host_capture_output(host);
  CHECK(a != NULL && surface_hash(a) == original_hash, "Original after Level 2 is byte-identical to Original before");
  if (a != NULL) SDL_DestroySurface(a);

  /* ---- H32 <-> H40 transition re-lays out without a crash ---- */
  set_mode(&g, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39, "extended H40 again");
  g.r->devices.vdp.registers[12] = 0x00; /* the guest switches to H32 */
  for (i = 0; i < 2; ++i) CHECK(run_frame(&g) == 0, "frame after the H32 switch");
  CHECK(sv_host_extension_side(host) == 71, "H32 gets its own, larger extension (71)");
  check_extended_output(&g, "Level 2 H32", 256, 71, 0);
  CHECK(sv_style_probe(host, "Genesis Level 2 H32 styles", 256, 224, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER) == 0, "Genesis Level 2 H32: the side styles behave");
  g.r->devices.vdp.registers[12] = 0x81;
  for (i = 0; i < 2; ++i) CHECK(run_frame(&g) == 0, "frame after returning to H40");
  CHECK(sv_host_extension_side(host) == 39, "and back to H40");

  /* ---- CRT preset on the extended picture ---- */
  { SvSettings s = *sv_host_settings(host); sv_apply_crt_preset(&s.video, SV_CRT_CLASSIC); s.video.scale = SV_SCALE_FIT; sv_host_apply_settings(host, &s);
    CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39, "CRT preset: extended frame presented");
    a = sv_host_capture_output(host);
    CHECK(a != NULL, "CRT capture");
    if (a != NULL) { uint8_t p[3]; SvExtendedLayout l; sv_layout_extended_dest(a->w, a->h, 320, 224, 39, s.video.aspect, s.video.scale, &l);
      CHECK(pixel(a, l.surface.x + 2, l.surface.y + l.surface.h / 2, p) && (p[0] + p[1] + p[2]) > 0, "CRT preset: scenery visible on the left");
      SDL_DestroySurface(a); }
    sv_apply_crt_preset(&s.video, SV_CRT_PIXEL_PERFECT); s.video.scale = SV_SCALE_INTEGER; sv_host_apply_settings(host, &s); }

  /* ---- failure injection: each failure shows the Original picture for that frame only and recovers on the next ---- */
  { const size_t good_capacity = g.ext->capacity;
    run_frame(&g);
    sv_host_extension_stats(host, &acc, &rej, &tex);
    /* 1. an undersized surface: the producer reports Unavailable for that frame */
    g.ext->capacity = 100;
    CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 0 && g.ext->result.status == GENESIS_EXT_UNAVAILABLE && g.ext->result.reason == GENESIS_EXT_REASON_TARGET_TOO_SMALL, "undersized surface: Original for that frame");
    sv_host_widescreen_caps(host, &caps);
    CHECK(caps.extended == SV_WS_UNAVAILABLE && sv_host_widescreen_effective(host) == SV_WIDESCREEN_ORIGINAL, "caps: Unavailable while it fails");
    CHECK(caps.enhanced == SV_WS_UNAVAILABLE, "caps: Level 3 is Unavailable too when no surface can be produced");
    sv_host_toast(host, "");
    a = sv_host_capture_output(host);
    CHECK(a != NULL && surface_hash(a) == original_hash, "the failed frame is the exact Original picture");
    if (a != NULL) SDL_DestroySurface(a);
    g.ext->capacity = good_capacity;
    CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39, "recovers on the next frame");
    sv_host_widescreen_caps(host, &caps);
    CHECK(caps.extended == SV_WS_AVAILABLE, "caps: Available again after recovery");
    CHECK(run_frame(&g) == 0, "frame");
    sv_host_widescreen_caps(host, &caps);
    CHECK(caps.enhanced == SV_WS_UNAVAILABLE || caps.enhanced == SV_WS_PARTIAL, "caps: Level 3 reflects the next produced frame");
    /* 2. a stale result (sequence mismatch): rejected by the host, the frame is Original */
    { const uint64_t vf = g.r->virtual_frame_count;
      g.host.window_closed(g.host.ctx);
      while (g.r->virtual_frame_count == vf) g.pc = genesis_runtime_retire_m68k_instruction(g.r, 4u, g.pc).next_pc;
      g.ext->result.sequence -= 1; /* the result no longer belongs to the frame being presented */
      CHECK(g.host.present(g.host.ctx, g.frame) == 0 && sv_host_extension_side(host) == 0, "stale sequence: Original for that frame");
      g.presented = g.observer.sequence; }
    CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39, "next frame is extended again");
    /* 3. corrupt geometry in the result */
    { const uint64_t vf = g.r->virtual_frame_count;
      g.host.window_closed(g.host.ctx);
      while (g.r->virtual_frame_count == vf) g.pc = genesis_runtime_retire_m68k_instruction(g.r, 4u, g.pc).next_pc;
      g.ext->result.pitch = 12;
      CHECK(g.host.present(g.host.ctx, g.frame) == 0 && sv_host_extension_side(host) == 0, "bad pitch in the result: Original for that frame");
      g.presented = g.observer.sequence; }
    CHECK(run_frame(&g) == 0 && sv_host_extension_side(host) == 39, "and recovers");
    sv_host_extension_stats(host, &acc, &rej, &tex);
    CHECK(rej >= 2u, "rejections are counted (bounded)");
  }

  /* ---- Partial: the window plane owns the left columns ---- */
  rig_close(&g);
  if (rig_open(&g, 1, 1) != 0) { printf("FAIL: second rig\n"); return 1; }
  host = genesis_sdl3_viewer_sv_host(g.viewer);
  set_mode(&g, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
  CHECK(run_frame(&g) == 0 && g.ext->result.status == GENESIS_EXT_PARTIAL && (g.ext->result.flags & GENESIS_EXT_FLAG_WINDOW_EDGE) != 0 && sv_host_extension_side(host) == 39, "window over an edge: Partial, still extended");
  sv_host_widescreen_caps(host, &caps);
  CHECK(caps.extended == SV_WS_PARTIAL, "caps: Partial");
  CHECK(strcmp(sv_widescreen_status(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, &caps), "") != 0, "status text exists for Partial");

  /* ---- guest invariance: toggling the mode never changes guest time, frames, VDP state or the native frame ---- */
  rig_close(&g);
  if (rig_open(&g, 1, 0) != 0) { printf("FAIL: invariance rig\n"); return 1; }
  { /* the reference is a headless runtime with no extension target at all (only one SDL host can exist at a time) */
    GenesisRuntime *plain = (GenesisRuntime *)calloc(1, sizeof *plain);
    GenesisFrameArtifact *plain_frame = (GenesisFrameArtifact *)calloc(1, sizeof *plain_frame);
    GenesisRasterCapture *plain_capture = (GenesisRasterCapture *)calloc(1, sizeof *plain_capture);
    GenesisLiveFrameObserver plain_obs;
    uint32_t plain_pc = 0x200u;
    int frame_no;
    memset(&plain_obs, 0, sizeof plain_obs);
    plain->pc = 0x200u; plain->sr = 0x2000u; plain->a[7] = 0x00FF0000u + 0x8000u;
    build_scene(plain, 1, 0);
    plain_obs.producer = genesis_vdp_produce_frame; plain_obs.latest = plain_frame;
    plain_capture->producer = genesis_vdp_produce_frame_raster;
    plain->live_frame_observer = &plain_obs; plain->live_raster = plain_capture;
    for (frame_no = 0; frame_no < 12; ++frame_no) {
      const uint64_t vf = plain->virtual_frame_count;
      set_mode(&g, (SvWidescreenMode)((frame_no / 2) % 3), SV_ASPECT_ORIGINAL, SV_SCALE_INTEGER);
      CHECK(run_frame(&g) == 0, "toggled frame");
      while (plain->virtual_frame_count == vf) plain_pc = genesis_runtime_retire_m68k_instruction(plain, 4u, plain_pc).next_pc;
      CHECK(memcmp(g.frame, plain_frame, sizeof *plain_frame) == 0, "native artifact (incl. digest) identical to the extension-less run");
    }
    CHECK(g.r->virtual_frame_count == plain->virtual_frame_count && g.r->scheduler.master_ticks == plain->scheduler.master_ticks && g.pc == plain_pc &&
              g.observer.sequence == plain_obs.sequence, "guest frame count, time and pc unchanged by mode switches");
    CHECK(memcmp(&g.r->devices.vdp, &plain->devices.vdp, sizeof plain->devices.vdp) == 0, "VDP hardware state unchanged by mode switches");
    free(plain); free(plain_frame); free(plain_capture);
  }
  rig_close(&g);
  effects_test();
  remove(file);
  if (failures != 0) { printf("genesis_viewer_extension_sdl_test: %d failure(s)\n", failures); return 1; }
  printf("genesis_viewer_extension_sdl_test: ok\n");
  return 0;
}
