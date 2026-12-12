/* SEG-147-T013 (ADR 0356, fallback contract): the real SDL3 Master System viewer with an AUTHORED widescreen composer attached, read back from the rendered output.
 *
 * A project-authored synthetic scene runs in a real SmsViewerRig whose CPU only retires cycles; the real scanline hook, renderer, generic extension adapter, margin planner hook, present callback,
 * capability report and shared SvHost presenter run unmodified (dummy video driver, software renderer). The composer is a test double with the contract of sms_mod_host_wide_surface: 1 = an authored
 * surface (margins in a colour no Master System palette can produce), 2 = the native picture with the layers the host kept, 0 = nothing. Proved: an authored frame shows its own margins under Comfort and
 * Raw and Borders replaces them; a declined frame, a frame the shared host rejects and a non-gameplay frame show the NATIVE picture (Original), never the viewer's generic wrapped extension, under every
 * side style; an independent layer is drawn over served and declined frames alike and a layer is never carried into a frame that did not submit it; served <-> declined transitions and live aspect
 * changes follow the frame; the capability wording is the authored one; without an authored composer the generic extension is unchanged. Strict C11. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sms_viewer_sdl3.h"
#include "sv_host.h"
#include "sv_layout.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

Z80Outcome z80_run(Z80Runtime *rt, uint64_t deadline) {
  rt->state.deadline = deadline;
  while (rt->state.cycles < rt->state.deadline && rt->outcome == Z80_OUTCOME_NONE) rt->state.cycles += 4;
  return rt->outcome;
}

static SmsViewerRig rig;
static uint8_t rom[32768];
static SmsSdl3Viewer *viewer;
static SmsViewerHost host;
static SmsPacer pacer;

/* colours no Master System palette entry produces (its channels are multiples of 85) */
static const uint8_t kAuth[3] = {250, 3, 250};
static const uint8_t kLayer[3] = {3, 200, 7};

/* ---- the composer double ---- */
enum { FAKE_NOTHING = 0, FAKE_SERVE = 1, FAKE_DECLINE = 2, FAKE_STALE = 3 };
static int fake_mode;
static int fake_layer;          /* 1: submit one independent 8 x 8 layer at the picture's top-left */
static uint32_t plan_192, plan_224, plans;
static uint32_t calls;
static uint8_t wide_rgb[(256u + 2u * 512u) * 224u * 3u];
static uint8_t layer_rgba[8 * 8 * 4];
static SvOverlayLayer layer;

static void fake_plan(uint32_t side_192, uint32_t side_224) { plan_192 = side_192; plan_224 = side_224; ++plans; }

static int fake_wide(const uint8_t *framebuffer, uint32_t height, uint64_t sequence, uint8_t *native_rgb, SvExtendedSurface *out) {
  const uint32_t side = height == 192u ? plan_192 : plan_224;
  uint32_t x, y;
  (void)framebuffer;
  ++calls;
  memset(out, 0, sizeof *out);
  if (fake_mode == FAKE_NOTHING) return 0;
  out->sequence = sequence;
  if (fake_layer) { out->layers = &layer; out->layer_count = 1; }
  if ((fake_mode == FAKE_SERVE || fake_mode == FAKE_STALE) && side != 0u && side <= 512u) {
    const uint32_t w = 256u + 2u * side;
    for (y = 0; y < height; ++y)
      for (x = 0; x < w; ++x) {
        uint8_t *px = &wide_rgb[((size_t)y * w + x) * 3u];
        if (x >= side && x < side + 256u) memcpy(px, &native_rgb[((size_t)y * 256u + (x - side)) * 3u], 3u);
        else memcpy(px, kAuth, 3u);
      }
    out->rgb24 = wide_rgb;
    out->size = (size_t)w * height * 3u;
    out->width = (int)w;
    out->height = (int)height;
    out->pitch = (int)w * 3;
    out->side = (int)side;
    out->mode = SV_WIDESCREEN_EXTENDED_BACKGROUNDS;
    out->status = SV_WS_AVAILABLE;
    out->source = SV_EXTSRC_AUTHORED;
    if (fake_mode == FAKE_STALE) out->sequence = sequence - 1u; /* about another frame: the shared host must refuse it */
    return 1;
  }
  out->rgb24 = native_rgb; /* the host's kind-2 surface: the picture and its independent layers, Original */
  out->size = (size_t)256u * height * 3u;
  out->width = 256;
  out->height = (int)height;
  out->pitch = 256 * 3;
  out->mode = SV_WIDESCREEN_ORIGINAL;
  out->status = SV_WS_PARTIAL;
  return 2;
}

/* column c shows a solid colour 1 + c % 15 of palette (c / 15) & 1, so a wrapped repetition of the table is visible in any margin */
static void build_scene(void) {
  SmsVdp *v = &rig.vdp;
  unsigned k, row, c, i;
  memset(v->vram, 0, SMS_VDP_VRAM_SIZE);
  for (k = 1; k <= 15; ++k)
    for (row = 0; row < 8; ++row)
      for (i = 0; i < 4; ++i) v->vram[k * 32 + row * 4 + i] = (uint8_t)(((k >> i) & 1u) ? 0xFF : 0x00);
  for (row = 0; row < 24u; ++row)
    for (c = 0; c < 32; ++c) {
      const unsigned entry = (1u + c % 15u) | (((c / 15u) & 1u) << 11);
      v->vram[0x3800u + row * 64 + c * 2] = (uint8_t)entry;
      v->vram[0x3800u + row * 64 + c * 2 + 1] = (uint8_t)(entry >> 8);
    }
  for (i = 0; i < 64; ++i) v->vram[0x3F00 + i] = 0xD0;
  for (i = 0; i < 32; ++i) v->cram[i] = (uint8_t)((i * 7u + 5u) & 63u);
  v->reg[0] = 0x04; v->reg[1] = 0x40; v->reg[2] = 0xFF; v->reg[5] = 0xFF; v->reg[7] = 0; v->reg[8] = 0; v->reg[9] = 0;
}

static void step(unsigned n) {
  unsigned i;
  for (i = 0; i < n; ++i) {
    const SmsViewerResult r = sms_viewer_run(&rig, &host, &pacer, 1);
    CHECK(r.outcome == SMS_VIEWER_FRAME_LIMIT, "one guest frame");
  }
}

static void set_video(SvWidescreenMode m, SvSideStyle style, int num, int den) {
  SvHost *h = sms_sdl3_viewer_sv_host(viewer);
  SvSettings s = *sv_host_settings(h);
  s.video.widescreen = m;
  s.video.widescreen_side_style = style;
  s.video.aspect = SV_ASPECT_ORIGINAL;
  s.video.scale = SV_SCALE_FIT;
  s.video.widescreen_ratio.num = num;
  s.video.widescreen_ratio.den = den;
  sv_host_apply_settings(h, &s);
}

typedef struct Shot { int ok; uint32_t auth, layer, total; } Shot;

static Shot shoot(void) {
  SvHost *h = sms_sdl3_viewer_sv_host(viewer);
  Shot r;
  SDL_Surface *a;
  int x, y;
  memset(&r, 0, sizeof r);
  sv_host_toast(h, "");
  a = sv_host_capture_output(h);
  if (a == NULL) return r;
  r.ok = 1;
  for (y = 0; y < a->h; ++y)
    for (x = 0; x < a->w; ++x) {
      Uint8 cr = 0, cg = 0, cb = 0, ca = 0;
      if (!SDL_ReadSurfacePixel(a, x, y, &cr, &cg, &cb, &ca)) continue;
      ++r.total;
      if (cr == kAuth[0] && cg == kAuth[1] && cb == kAuth[2]) ++r.auth;
      if (cr == kLayer[0] && cg == kLayer[1] && cb == kLayer[2]) ++r.layer;
    }
  SDL_DestroySurface(a);
  return r;
}

static void expect(const char *name, int side_shown, int auth_shown, int layer_shown) {
  SvHost *h = sms_sdl3_viewer_sv_host(viewer);
  const Shot s = shoot();
  char what[200];
  snprintf(what, sizeof what, "%s: output captured", name);
  CHECK(s.ok, what);
  snprintf(what, sizeof what, "%s: %s", name, side_shown ? "an extension is shown" : "no extension is shown (the native picture, Original)");
  CHECK(side_shown ? sv_host_extension_side(h) > 0 : sv_host_extension_side(h) == 0, what);
  snprintf(what, sizeof what, "%s: authored margins %s", name, auth_shown ? "visible" : "absent");
  CHECK(auth_shown ? s.auth > 0u : s.auth == 0u, what);
  snprintf(what, sizeof what, "%s: independent layer %s", name, layer_shown ? "drawn" : "absent");
  CHECK(layer_shown ? s.layer > 0u : s.layer == 0u, what);
}

int main(void) {
  SvHost *h;
  SvWidescreenCaps caps;
  char tmp[400], file[600];
  uint32_t acc0, rej0, acc1, rej1, tex, side_169, i;
  static const SvSideStyle styles[3] = {SV_SIDE_COMFORT, SV_SIDE_BORDERS, SV_SIDE_RAW};
  static const char *const style_names[3] = {"Comfort", "Borders", "Raw"};
  SmsError e;
  snprintf(tmp, sizeof tmp, "%s", SDL_getenv("TMPDIR") != NULL ? SDL_getenv("TMPDIR") : "/tmp"); /* copied: later setenv calls may move the environment */
  snprintf(file, sizeof file, "%s/sms_authored_sdl_%d.cfg", tmp, (int)SDL_GetTicks());
  remove(file);
  SDL_setenv_unsafe("SDL_VIDEODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_AUDIODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_RENDER_DRIVER", "software", 1);
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_SETTINGS", file, 1);
  for (i = 0; i < 8u * 8u; ++i) { layer_rgba[i * 4] = kLayer[0]; layer_rgba[i * 4 + 1] = kLayer[1]; layer_rgba[i * 4 + 2] = kLayer[2]; layer_rgba[i * 4 + 3] = 255; }
  layer.rgba = layer_rgba; layer.w = 8; layer.h = 8; layer.anchor = SV_OVA_TOP_LEFT; layer.reference = SV_OVREF_PICTURE; layer.dx = 16; layer.dy = 16;

  CHECK(sms_viewer_rig_init(&rig, rom, sizeof rom, SMS_MAPPER_ROM_ONLY, &e), "rig init");
  viewer = sms_sdl3_viewer_open("sms authored test", 2, 0);
  if (viewer == NULL) { printf("FAIL: the viewer opens\n"); return 1; }
  h = sms_sdl3_viewer_sv_host(viewer);
  CHECK(sms_sdl3_viewer_attach_extension(viewer, &rig) == 0, "extension attaches");
  sms_sdl3_viewer_host(viewer, &host);
  sms_pacer_init(&pacer, 1);
  build_scene();

  /* ---- control: no authored composer, the generic (wrapped) extension is unchanged ---- */
  set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 16, 9);
  step(3);
  expect("generic control (unmodded)", 1, 0, 0);
  sv_host_widescreen_caps(h, &caps);
  CHECK(caps.extended == SV_WS_PARTIAL && caps.partial_note != NULL && strstr(caps.partial_note, "repeats existing scenery") != NULL, "generic control: the repetition wording");

  /* ---- the authored composer attached ---- */
  sms_sdl3_viewer_set_wide(viewer, fake_wide, fake_plan);
  fake_mode = FAKE_SERVE; fake_layer = 1;
  set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_COMFORT, 16, 9);
  step(3);
  side_169 = plan_192;
  CHECK(plans >= 3u && side_169 > 0u && calls >= 3u, "the planner hook plans a margin and every frame is offered to the composer");
  sv_host_widescreen_caps(h, &caps);
  CHECK(caps.extended == SV_WS_PARTIAL && caps.enhanced == SV_WS_UNAVAILABLE, "authored caps: Level 2 Partial, no Level 3");
  CHECK(caps.partial_note != NULL && strstr(caps.partial_note, "repeats") == NULL && strstr(caps.partial_note, "original picture") != NULL, "authored caps: the authored wording, never the repetition one");

  /* authored success under every side style */
  for (i = 0; i < 3u; ++i) {
    char name[80];
    set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, styles[i], 16, 9);
    step(2);
    snprintf(name, sizeof name, "served, %s", style_names[i]);
    expect(name, 1, styles[i] != SV_SIDE_BORDERS, 1);
  }

  /* provider decline, non-gameplay frame (nothing composed) and a surface the host refuses: the native picture under every side style, never the generic extension */
  for (i = 0; i < 3u; ++i) {
    char name[80];
    set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, styles[i], 16, 9);
    fake_mode = FAKE_DECLINE; fake_layer = 1;
    step(2);
    snprintf(name, sizeof name, "declined, %s", style_names[i]);
    expect(name, 0, 0, 1);
    sv_host_widescreen_caps(h, &caps);
    CHECK(caps.partial_note != NULL && strstr(caps.partial_note, "does not describe this scene") != NULL, "declined: the status says the original picture is shown");
    fake_mode = FAKE_NOTHING; fake_layer = 0;
    step(2);
    snprintf(name, sizeof name, "non-gameplay (nothing composed), %s", style_names[i]);
    expect(name, 0, 0, 0);
    sv_host_extension_stats(h, &acc0, &rej0, &tex);
    fake_mode = FAKE_STALE; fake_layer = 0;
    step(2);
    sv_host_extension_stats(h, &acc1, &rej1, &tex);
    snprintf(name, sizeof name, "host-rejected (stale surface), %s", style_names[i]);
    expect(name, 0, 0, 0);
    CHECK(acc1 == acc0 && rej1 > rej0, "host-rejected: refused and counted, never accepted");
  }

  /* served <-> declined transitions frame by frame: the presentation follows each frame, nothing persists into the next */
  set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_COMFORT, 16, 9);
  for (i = 0; i < 6u; ++i) {
    char name[80];
    const int serve = (i & 1u) == 0u;
    fake_mode = serve ? FAKE_SERVE : FAKE_DECLINE;
    fake_layer = (int)(i % 3u != 2u);
    step(1);
    snprintf(name, sizeof name, "transition %u (%s)", (unsigned)i, serve ? "served" : "declined");
    expect(name, serve, serve, fake_layer);
  }

  /* live aspect changes: the plan follows the saved ratio and the authored surface is the new frame's */
  fake_mode = FAKE_SERVE; fake_layer = 0;
  set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 21, 9);
  step(2);
  CHECK(plan_192 > side_169, "21:9 plans a wider margin than 16:9");
  expect("served at 21:9", 1, 1, 0);
  CHECK(sv_host_extension_side(h) == (int)plan_192, "21:9: the shown side is the authored surface's");
  set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 16, 9);
  step(2);
  CHECK(plan_192 == side_169 && sv_host_extension_side(h) == (int)side_169, "back to 16:9: the plan and the shown side follow");
  expect("served after the aspect change", 1, 1, 0);

  /* return to Original: nothing is planned, nothing authored is shown; an independent layer still draws over the native picture */
  fake_mode = FAKE_SERVE; fake_layer = 1;
  set_video(SV_WIDESCREEN_ORIGINAL, SV_SIDE_COMFORT, 16, 9);
  step(2);
  CHECK(plan_192 == 0u, "Original plans no margin");
  expect("Original with an authored package", 0, 0, 1);

  sms_sdl3_viewer_close(viewer);

  /* the real pause menu, driven by queued key presses through the pad-script seam: each line's keys follow Escape into the menu
     (none may be dropped by the host's own event service), and the menu's choices reach the next guest frame */
  {
    char script[600];
    FILE *f;
    SmsViewerResult r;
    uint32_t resets = 0u;
    snprintf(script, sizeof script, "%s/sms_authored_sdl_%d.pad", tmp, (int)SDL_GetTicks());
    f = fopen(script, "w");
    CHECK(f != NULL, "the pad script is written");
    if (f != NULL) {
      /* Esc, up x6 (Resume wraps to Quit, then System .. Quick Settings), Return; down x5 to Widescreen Aspect, Right (16:9 -> 21:9); Esc Esc */
      fputs("2 - euuuuuuadddddree\n", f);
      /* Quick Settings again; down x3 to Widescreen Mode, Left (Extended -> Original) */
      fputs("5 - euuuuuuadddlee\n", f);
      /* System; down to Reset Game, Return; the confirmation starts on No: up to Yes, Return */
      fputs("8 - euuadaua\n", f);
      fclose(f);
    }
    SDL_setenv_unsafe("SEGARECOMP_VIEWER_PAD_SCRIPT", script, 1);
    viewer = sms_sdl3_viewer_open("sms authored menu test", 2, 0);
    SDL_unsetenv_unsafe("SEGARECOMP_VIEWER_PAD_SCRIPT");
    if (viewer == NULL) { printf("FAIL: the scripted viewer opens\n"); return 1; }
    h = sms_sdl3_viewer_sv_host(viewer);
    CHECK(sms_sdl3_viewer_attach_extension(viewer, &rig) == 0, "scripted: extension attaches");
    sms_sdl3_viewer_host(viewer, &host);
    sms_pacer_init(&pacer, 1); /* this viewer's clock starts afresh */
    sms_sdl3_viewer_set_wide(viewer, fake_wide, fake_plan);
    fake_mode = FAKE_SERVE; fake_layer = 0;
    set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 16, 9);
    for (i = 0; i < 4u; ++i) { r = sms_viewer_run(&rig, &host, &pacer, 1); CHECK(r.outcome == SMS_VIEWER_FRAME_LIMIT, "scripted: one guest frame"); resets += r.resets; }
    CHECK(sv_host_settings(h)->video.widescreen_ratio.num == 21 && sv_host_settings(h)->video.widescreen_ratio.den == 9, "menu: Widescreen Aspect moved from 16:9 to 21:9");
    CHECK(sv_host_settings(h)->video.widescreen == SV_WIDESCREEN_EXTENDED_BACKGROUNDS && plan_192 > side_169, "menu: still Extended, the 21:9 margin is planned");
    for (i = 0; i < 3u; ++i) { r = sms_viewer_run(&rig, &host, &pacer, 1); CHECK(r.outcome == SMS_VIEWER_FRAME_LIMIT, "scripted: one guest frame"); resets += r.resets; }
    CHECK(sv_host_settings(h)->video.widescreen == SV_WIDESCREEN_ORIGINAL && plan_192 == 0u, "menu: Widescreen Mode back to Original, nothing planned");
    CHECK(resets == 0u, "no reset before it is confirmed");
    for (i = 0; i < 3u; ++i) { r = sms_viewer_run(&rig, &host, &pacer, 1); CHECK(r.outcome == SMS_VIEWER_FRAME_LIMIT, "scripted: one guest frame"); resets += r.resets; }
    CHECK(resets == 1u, "menu: System > Reset Game > Yes resets the machine once");
    sms_sdl3_viewer_close(viewer);
    remove(script);
  }

  /* SEG-147-T016: the package's [geometry] declaration is enforced by the shared host on the Master System as on the Genesis. This test program is built without a compiled-in declaration, so the
     development override supplies it (a played SMS mod build compiles the verified package's declaration in, and the environment cannot loosen it). Inside the declared range the authored surface is
     shown; outside it only the native picture is presented (no authored margins, no layer) with the status saying so; back inside, the authored surface returns. */
  {
    SDL_setenv_unsafe("SEGARECOMP_PATCH_GEOMETRY", "max=16:9", 1);
    viewer = sms_sdl3_viewer_open("sms authored geometry test", 2, 0);
    SDL_unsetenv_unsafe("SEGARECOMP_PATCH_GEOMETRY");
    if (viewer == NULL) { printf("FAIL: the declared-geometry viewer opens\n"); return 1; }
    h = sms_sdl3_viewer_sv_host(viewer);
    CHECK(sms_sdl3_viewer_attach_extension(viewer, &rig) == 0, "geometry: extension attaches");
    sms_sdl3_viewer_host(viewer, &host);
    sms_pacer_init(&pacer, 1);
    sms_sdl3_viewer_set_wide(viewer, fake_wide, fake_plan);
    fake_mode = FAKE_SERVE; fake_layer = 1;
    set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 16, 9);
    step(3);
    expect("declared max 16:9, requested 16:9", 1, 1, 1);
    set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 21, 9);
    step(3);
    expect("declared max 16:9, requested 21:9 (outside: native picture only)", 0, 0, 0);
    {
      char note[512];
      sv_host_geometry_note(h, note, sizeof note);
      CHECK(sv_host_geometry_fallback(h) == 1, "geometry: the host reports the declared-range fallback");
      CHECK(strstr(note, "to 16:9") != NULL && strstr(note, "only the native picture is shown") != NULL, "geometry: the status names the declared range and the native-picture fallback");
    }
    set_video(SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 16, 9);
    step(3);
    expect("declared max 16:9, back to 16:9", 1, 1, 1);
    CHECK(sv_host_geometry_fallback(h) == 0, "geometry: back inside the range, no fallback");
    sms_sdl3_viewer_close(viewer);
  }
  remove(file);
  if (failures != 0) { printf("sms_viewer_authored_sdl_test: %d failure(s)\n", failures); return 1; }
  printf("sms_viewer_authored_sdl_test: ok\n");
  return 0;
}
