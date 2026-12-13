/* SEG-140-T008 (review of F28): a picture-region virtual-sprite contribution rides on the extension's SINGLE admission verdict (ADR 0304 decision 3b, ADR 0306): a surface the host refuses (bad pitch, bad
 * geometry, produced above the requested level, another frame's) presents the native picture alone and credits nothing, while Original / native-only frames, admitted 32:9 margins and the declared-range
 * fallback keep their behaviour. Every case presents a synthetic positive-pixel signal through the real host and compares the FINAL pixels with references presented through the same host, and the
 * coverage JSON (offered/accepted/presented/covered and the virtual_sprites counters) with hand-derived values. Dummy video driver, software renderer, no ROM. Strict C11. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sv_host.h"
#include "sv_layout.h"
#include "../src/sv_internal.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

#define W 320
#define H 224
#define SIDE_MAX 238
static char g_settings[700];
static uint8_t g_native[W * H * 3], g_comp[W * H * 3], g_ext[(W + 2 * SIDE_MAX) * H * 3];

typedef struct Case {
  const char *name;
  int level, num, den;          /* requested widescreen level and ratio */
  int surf_level;               /* the level the surface was produced as */
  int stale, bad_pitch, bad_geom;
  const char *decl;
  int left, right;              /* drawn pixels in each margin (of 64 authored in total) */
  int expect_composed;          /* the composed picture must be the one presented */
} Case;

static SvHost *open_host(const char *decl) {
  SvHostConfig cfg;
  memset(&cfg, 0, sizeof cfg);
  cfg.system = SV_SYSTEM_GENESIS; cfg.title = "vsprite admission"; cfg.picture_w = W; cfg.picture_h = H; cfg.max_w = 320; cfg.max_h = 448; cfg.default_scale = 3;
  cfg.geometry_declaration = decl;
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_SETTINGS", g_settings, 1);
  return sv_host_open(&cfg);
}
static void apply(SvHost *h, const Case *c) {
  SvSettings s = *sv_host_settings(h);
  s.video.widescreen = (SvWidescreenMode)c->level; s.video.widescreen_side_style = SV_SIDE_RAW; s.video.widescreen_width = 100;
  s.video.widescreen_ratio.num = c->num; s.video.widescreen_ratio.den = c->den;
  s.video.aspect = SV_ASPECT_ORIGINAL; s.video.scale = SV_SCALE_INTEGER;
  sv_host_apply_settings(h, &s);
}
static int side_for(int num, int den) { SvGeomPlan p; SvDisplayRatio r; r.num = num; r.den = den; return sv_geom_plan(W, H, SV_ASPECT_ORIGINAL, r, &p) == SV_GEOM_OK ? p.side : 0; }

static uint64_t out_hash(SvHost *h) {
  SDL_Surface *s = sv_host_capture_output(h);
  uint64_t x = 14695981039346656037ull;
  int y;
  if (s == NULL) return 0;   /* a missing capture is 0: the callers refuse it, it can never equal a native reference */
  for (y = s->h / 2; y < s->h; ++y) { const uint8_t *row = (const uint8_t *)s->pixels + (size_t)y * (size_t)s->pitch; int i; for (i = 0; i < s->w * 2; ++i) x = (x ^ row[i]) * 1099511628211ull; }   /* the lower-left quadrant: the host's once-per-change notice sits at the top right and is not what is compared */
  SDL_DestroySurface(s);
  return x;
}
static char *json_of(const SvHost *h) { static char buf[16384]; (void)sv_host_coverage_json(h, buf, sizeof buf); return buf; }
static long jnum(const char *json, const char *from, const char *key) {
  char pat[64];
  const char *p = from != NULL ? strstr(json, from) : json;
  if (p == NULL) return -1;
  snprintf(pat, sizeof pat, "\"%s\":", key);
  p = strstr(p, pat);
  return p == NULL ? -1 : strtol(p + strlen(pat), NULL, 10);
}
static long actors(const char *json, const char *key) { const char *a = strstr(json, "\"actors\":{"); return a == NULL ? -1 : jnum(a, NULL, key); }
static long vsn(const char *json, const char *key) { const char *v = strstr(json, "\"virtual_sprites\":{"); return v == NULL ? -1 : jnum(v, NULL, key); }

/* presents the frame twice in a fresh host: once with a positive-pixel actor signal (returns its hash and JSON), once without (the native reference) */
static uint64_t run(const Case *c, int with_signal, char *json_out, size_t cap) {
  SvHost *h = open_host(c->decl);
  SvExtendedSurface e;
  const int side = side_for(c->num, c->den);
  const uint64_t seq = 7;
  uint64_t hash;
  apply(h, c);
  sv_host_set_scene(h, "a");
  memset(&e, 0, sizeof e);
  e.rgb24 = g_ext; e.size = sizeof g_ext; e.width = W + 2 * side + (c->bad_geom ? 2 : 0); e.height = H; e.pitch = (W + 2 * side) * 3 - (c->bad_pitch ? 1 : 0); e.side = side;
  e.sequence = c->stale ? seq - 1u : seq; e.mode = (SvWidescreenMode)c->surf_level; e.status = SV_WS_PARTIAL; e.source = SV_EXTSRC_GENERIC;
  if (with_signal) {
    e.actor_stage = SV_ACT_COMPOSED; e.actor_provenance = 2; e.actor_pixels_authored = 64; e.actor_left_authored = (uint32_t)c->left; e.actor_right_authored = (uint32_t)c->right; e.actor_picture = g_comp;
  }
  CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, seq, &e) == 0, "the host presents the frame (a refused extension still presents the native picture)");
  hash = out_hash(h);
  CHECK(hash != 0u, "the final output was captured");
  if (json_out != NULL) snprintf(json_out, cap, "%s", json_of(h));
  sv_host_close(h);
  return hash;
}

/* W04: the side treatment decides what survives. Under Comfort a GENERIC surface keeps the provider's pixels only on its authored rows, and the compositor reports margin pixels per frame, not per row; the host therefore never credits
 * margin pixels under Comfort (it under-claims rather than assert a pixel survived), while Raw credits them and the picture region is credited either way. */
static void partial_rows_counters(void) {
  static const SvSideStyle styles[3] = {SV_SIDE_RAW, SV_SIDE_COMFORT, SV_SIDE_BORDERS};
  size_t k;
  for (k = 0; k < 3; ++k) {
    SvHost *h = open_host("max=32:9;scene=a:actors+hud");
    SvSettings st;
    SvExtendedSurface e;
    uint8_t rows[(H + 7) / 8];
    const int side = side_for(32, 9);
    char what[160];
    size_t y;
    memset(rows, 0, sizeof rows);
    for (y = 0; y < 192; ++y) rows[y >> 3] |= (uint8_t)(1u << (y & 7));
    st = *sv_host_settings(h);
    st.video.widescreen = SV_WIDESCREEN_ENHANCED_GAMEPLAY; st.video.widescreen_side_style = styles[k]; st.video.widescreen_width = 100;
    st.video.widescreen_ratio.num = 32; st.video.widescreen_ratio.den = 9; st.video.aspect = SV_ASPECT_ORIGINAL; st.video.scale = SV_SCALE_INTEGER;
    sv_host_apply_settings(h, &st);
    sv_host_set_scene(h, "a");
    memset(&e, 0, sizeof e);
    e.rgb24 = g_ext; e.size = sizeof g_ext; e.width = W + 2 * side; e.height = H; e.pitch = (W + 2 * side) * 3; e.side = side; e.sequence = 9; e.mode = SV_WIDESCREEN_ENHANCED_GAMEPLAY; e.status = SV_WS_PARTIAL;
    e.source = SV_EXTSRC_GENERIC; e.authored_rows = rows; e.authored_row_count = 192;
    e.actor_stage = SV_ACT_COMPOSED; e.actor_provenance = 1; e.actor_state_verified = 1; e.actor_pixels_verified = 64; e.actor_left_verified = 16; e.actor_right_verified = 16; e.actor_picture = g_comp;
    CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, 9, &e) == 0, "partial rows: presented");
    snprintf(what, sizeof what, "style %d: margin pixels are credited only where the whole margin is shown (Raw), the picture part always", (int)k);
    CHECK(vsn(json_of(h), "pixels_left") == (k == 0 ? 16 : 0) && vsn(json_of(h), "pixels_right") == (k == 0 ? 16 : 0) && vsn(json_of(h), "pixels_picture") == 32, what);
    sv_host_close(h);
  }
}


/* ADR 0318 (review of #247): the presenter blacks out the side columns of a window-plane HUD band, and the compositor reports side pixels per frame, not per row, so with a band the host credits NO side pixel
 * (a conservative under-claim: side actors above the HUD are shown but not counted), keeps crediting the picture's pixels, and never credits what the band removed. Every style, with and without a band, centred and
 * asymmetric (the picture placed at 100 of 476 columns). */
static int toast_has(const SvHost *h, const char *needle) { int i; for (i = 0; i < h->toast_count; ++i) if (strstr(h->toasts[i].text, needle) != NULL) return 1; return 0; }

static SvHost *band_host(SvSideStyle style) {
  SvHost *h = open_host("max=32:9;scene=a:actors+hud");
  SvSettings st = *sv_host_settings(h);
  st.video.widescreen = SV_WIDESCREEN_ENHANCED_GAMEPLAY; st.video.widescreen_side_style = style; st.video.widescreen_width = 100;
  st.video.widescreen_ratio.num = 32; st.video.widescreen_ratio.den = 9; st.video.aspect = SV_ASPECT_ORIGINAL; st.video.scale = SV_SCALE_INTEGER;
  sv_host_apply_settings(h, &st);
  sv_host_set_scene(h, "a");
  return h;
}
static int band_present(SvHost *h, uint64_t seq, int shift, int hud_rows, uint32_t picture, uint32_t left, uint32_t right) {
  SvExtendedSurface e;
  const int side = side_for(32, 9);
  memset(&e, 0, sizeof e);
  e.rgb24 = g_ext; e.size = sizeof g_ext; e.width = W + 2 * side; e.height = H; e.pitch = (W + 2 * side) * 3; e.side = side; e.shift = shift; e.sequence = seq;
  e.mode = SV_WIDESCREEN_ENHANCED_GAMEPLAY; e.status = SV_WS_PARTIAL; e.source = SV_EXTSRC_GENERIC; e.hud_rows = hud_rows;
  e.actor_stage = SV_ACT_COMPOSED; e.actor_provenance = 2; e.actor_pixels_authored = picture + left + right; e.actor_left_authored = left; e.actor_right_authored = right; e.actor_picture = g_comp;
  return sv_host_present_extended(h, g_native, W, H, W * 3, seq, &e);
}

static void hud_band_credit(void) {
  static const SvSideStyle styles[3] = {SV_SIDE_RAW, SV_SIDE_COMFORT, SV_SIDE_BORDERS};
  static const char *names[3] = {"Raw", "Comfort", "Borders"};
  const int side = side_for(32, 9);
  size_t k;
  int placed;
  for (k = 0; k < 3; ++k)
    for (placed = 0; placed < 2; ++placed) {
      const int shift = placed ? 100 - side : 0;   /* the picture at 100 of 476 columns, or centred */
      char what[200];
      SvHost *h;
      /* no band: the previous accounting, exactly (Raw credits the margins, Comfort and Borders under-claim them) */
      h = band_host(styles[k]);
      CHECK(band_present(h, 20 + (uint64_t)k, shift, 0, 32, 16, 16) == 0, "no band: presented");
      snprintf(what, sizeof what, "%s, %s, no band: picture 32 always, margins 16/16 only under Raw", names[k], placed ? "asymmetric" : "centred");
      CHECK(vsn(json_of(h), "pixels_picture") == 32 && vsn(json_of(h), "pixels_left") == (k == 0 ? 16 : 0) && vsn(json_of(h), "pixels_right") == (k == 0 ? 16 : 0), what);
      sv_host_close(h);
      /* a band: the picture's pixels are credited, no side pixel is (shown above the band or removed inside it: not distinguishable) */
      h = band_host(styles[k]);
      CHECK(band_present(h, 30 + (uint64_t)k, shift, 32, 32, 16, 16) == 0, "band: presented");
      snprintf(what, sizeof what, "%s, %s, HUD band: picture 32 credited, side pixels never credited", names[k], placed ? "asymmetric" : "centred");
      CHECK(vsn(json_of(h), "pixels_picture") == 32 && vsn(json_of(h), "pixels_left") == 0 && vsn(json_of(h), "pixels_right") == 0, what);
      sv_host_close(h);
      /* an actor drawn only in the side columns (inside the masked margin or above it): nothing is credited, nothing is presented as composed */
      h = band_host(styles[k]);
      CHECK(band_present(h, 40 + (uint64_t)k, shift, 32, 0, 16, 16) == 0, "side-only actor with a band: presented");
      snprintf(what, sizeof what, "%s, %s, side-only actor with a band: no pixel, no presentation credit, diagnosed as unpresented", names[k], placed ? "asymmetric" : "centred");
      CHECK(vsn(json_of(h), "pixels_left") == 0 && vsn(json_of(h), "pixels_right") == 0 && vsn(json_of(h), "presented") == 0 && actors(json_of(h), "presented") == 0 &&
                strstr(json_of(h), "\"last_reason\":\"virtual_sprite_unpresented\"") != NULL, what);
      sv_host_close(h);
    }
  /* a band as tall as the picture behaves the same */
  {
    SvHost *h = band_host(SV_SIDE_RAW);
    CHECK(band_present(h, 50, 100 - side, H, 32, 16, 16) == 0, "full-height band: presented");
    CHECK(vsn(json_of(h), "pixels_picture") == 32 && vsn(json_of(h), "pixels_left") == 0 && vsn(json_of(h), "pixels_right") == 0, "full-height band: side pixels never credited");
    sv_host_close(h);
  }
}

/* the "virtual sprites not presented" diagnostic never raises a notice, but stays fully diagnosed; every other presentation failure still does, also right after it */
static void unpresented_is_silent(void) {
  SvHost *h = band_host(SV_SIDE_RAW);
  SvExtendedSurface e;
  int i;
  const int side = side_for(32, 9);
  for (i = 0; i < 60; ++i) {
    CHECK(band_present(h, 100 + (uint64_t)i, 0, 32, 0, 16, 16) == 0, "an unpresented set is presented");
    if (i == 0) sv_host_toast(h, "");   /* the host's one-time "Pause menu" hint on the very first picture is not what is under test */
  }
  CHECK(h->toast_count == 0 && !toast_has(h, "virtual sprites"), "virtual sprites not presented: no notice, however often it repeats");
  CHECK(strstr(json_of(h), "\"last_reason\":\"virtual_sprite_unpresented\"") != NULL && strstr(json_of(h), "\"virtual_sprite_unpresented\":60") != NULL, "the diagnostic is intact: last_reason and 60 reason frames");
  /* a genuine failure right after it is reported on its own transition */
  memset(&e, 0, sizeof e);
  e.rgb24 = g_ext; e.size = sizeof g_ext; e.width = W + 2 * side; e.height = H; e.pitch = (W + 2 * side) * 3 - 1; e.side = side; e.sequence = 200; e.mode = SV_WIDESCREEN_ENHANCED_GAMEPLAY; e.status = SV_WS_PARTIAL;
  CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, 200, &e) == 0 && toast_has(h, "extension surface invalid"), "a transition from the suppressed reason to a genuine one is reported");
  /* and the suppressed reason after a genuine one stays silent while the genuine one is not repeated */
  sv_host_toast(h, "");
  CHECK(band_present(h, 201, 0, 32, 0, 16, 16) == 0 && h->toast_count == 0, "back to the unpresented set: still no notice");
  /* a refused (virtual-sprite REJECTED) set is a genuine compositor rejection and is still announced */
  memset(&e, 0, sizeof e);
  e.rgb24 = g_ext; e.size = sizeof g_ext; e.width = W + 2 * side; e.height = H; e.pitch = (W + 2 * side) * 3; e.side = side; e.sequence = 202; e.mode = SV_WIDESCREEN_ENHANCED_GAMEPLAY; e.status = SV_WS_PARTIAL;
  e.actor_stage = SV_ACT_REJECTED; e.actor_reject = 1;
  CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, 202, &e) == 0 && toast_has(h, "virtual sprites rejected"), "a compositor rejection is still announced");
  sv_host_close(h);
}

/* SEG-148-T015 (ADR 0360): a picture without the game's sprites (g_supp) is shown only while the whole replacement is visible; otherwise the game's own picture (g_native). Read at the picture's centre. */
static uint8_t g_supp[W * H * 3], g_rgba[64 * 64 * 4], g_layer[8 * 8 * 4];
static int red_at(SvHost *h, int top) {   /* top: a pixel in the picture's first rows (the top band) instead of its centre */
  SDL_Surface *s;
  uint8_t r = 0, gg = 0, b = 0, a = 0;
  sv_host_toast(h, "");
  s = sv_host_capture_output(h);
  if (s == NULL) return -1;
  (void)SDL_ReadSurfacePixel(s, s->w / 2, top ? s->h / 2 - H + 3 : s->h / 2, &r, &gg, &b, &a);
  SDL_DestroySurface(s);
  return r;
}
static SvExtendedSurface supp_surface(uint64_t seq) {
  SvExtendedSurface e;
  const int side = side_for(16, 9);
  memset(&e, 0, sizeof e);
  e.rgb24 = g_ext; e.size = sizeof g_ext; e.width = W + 2 * side; e.height = H; e.pitch = (W + 2 * side) * 3; e.side = side; e.sequence = seq;
  e.mode = SV_WIDESCREEN_EXTENDED_BACKGROUNDS; e.status = SV_WS_PARTIAL; e.source = SV_EXTSRC_GENERIC; e.native_picture = g_supp;
  return e;
}
static SvHost *supp_host(SvSideStyle style) {
  SvHost *h = open_host("max=32:9;scene=a:actors+hud");
  SvSettings s = *sv_host_settings(h);
  s.video.widescreen = SV_WIDESCREEN_EXTENDED_BACKGROUNDS; s.video.widescreen_side_style = style; s.video.widescreen_width = 100;
  s.video.widescreen_ratio.num = 16; s.video.widescreen_ratio.den = 9; s.video.aspect = SV_ASPECT_ORIGINAL; s.video.scale = SV_SCALE_INTEGER;
  sv_host_apply_settings(h, &s);
  sv_host_set_scene(h, "a");
  return h;
}
static int shown(SvSideStyle style, const SvExtendedSurface *proto) {
  SvHost *h = supp_host(style);
  SvExtendedSurface e = *proto;
  int red;
  CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, e.sequence, &e) == 0, "replacement frame presented");
  red = red_at(h, 0);
  sv_host_close(h);
  return red;
}
static void side_sprites(SvExtendedSurface *e, uint32_t picture, uint32_t side) {
  e->actor_stage = SV_ACT_COMPOSED; e->actor_provenance = 2; e->actor_pixels_authored = picture + 2u * side; e->actor_left_authored = side; e->actor_right_authored = side; e->actor_picture = g_supp;
}
static void replacement_must_be_visible(void) {
  SvExtendedSurface e;
  SvHost *h;
  size_t i;
  memset(g_supp, 120, sizeof g_supp);
  /* virtual sprites in the side columns only */
  e = supp_surface(300); side_sprites(&e, 0, 16);
  CHECK(shown(SV_SIDE_RAW, &e) == 120, "side replacement, Raw: the columns are shown, so the game's sprites are left out");
  CHECK(shown(SV_SIDE_COMFORT, &e) == 70, "side replacement, Comfort: the columns are replaced, so the game's sprites stay");
  CHECK(shown(SV_SIDE_BORDERS, &e) == 70, "side replacement, Borders: the game's sprites stay");
  e.hud_rows = 32;
  CHECK(shown(SV_SIDE_RAW, &e) == 70, "side replacement under a HUD band: not provably visible");
  /* a style change while paused re-judges the retained frame */
  e = supp_surface(301); side_sprites(&e, 8, 16);
  h = supp_host(SV_SIDE_RAW);
  CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, 301, &e) == 0 && red_at(h, 0) == 120, "restyle: shown under Raw");
  for (i = 0; i < 2; ++i) {
    SvSettings s = *sv_host_settings(h);
    s.video.widescreen_side_style = i == 0 ? SV_SIDE_COMFORT : SV_SIDE_RAW;
    sv_host_apply_settings(h, &s);
    sv_host_restyle(h);
    CHECK(red_at(h, 0) == (i == 0 ? 70 : 120), i == 0 ? "restyle to Comfort: the game's sprites come back" : "restyle back to Raw: left out again");
  }
  sv_host_close(h);
  /* a picture virtual sprite the host refuses to present */
  e = supp_surface(302); side_sprites(&e, 16, 0); e.actor_provenance = 1; e.actor_state_verified = 0;
  CHECK(shown(SV_SIDE_RAW, &e) == 70, "an uncredited set: the game's picture");
  /* fixed overlay: an opaque pixel inside the view keeps the replacement, nothing opaque (or nothing inside) does not */
  memset(g_rgba, 0, sizeof g_rgba);
  e = supp_surface(303); e.overlay_rgba = g_rgba; e.overlay_w = 64; e.overlay_h = 64;
  CHECK(shown(SV_SIDE_COMFORT, &e) == 70, "a fully transparent overlay replaces nothing");
  g_rgba[3] = 255;
  CHECK(shown(SV_SIDE_COMFORT, &e) == 120, "a drawn overlay at the edge of the visible surface");
  e.side = 0; e.width = W; e.pitch = W * 3; e.overlay_fx = W - 8; g_rgba[(32 * 4) + 3] = 255;
  CHECK(shown(SV_SIDE_COMFORT, &e) == 70, "an overlay partly outside the presented picture");
  /* a layer the window presenter cannot place */
  memset(g_layer, 255, sizeof g_layer);
  {
    SvOverlayLayer layer[2];
    memset(layer, 0, sizeof layer);
    layer[0].rgba = g_layer; layer[0].w = 8; layer[0].h = 8;
    layer[1] = layer[0];
    e = supp_surface(304); e.layers = layer; e.layer_count = 1;
    CHECK(shown(SV_SIDE_COMFORT, &e) == 120, "a placed layer");
    e.layer_count = 2; layer[1].dx = -4000;
    CHECK(shown(SV_SIDE_COMFORT, &e) == 70, "one layer of two rejected by the presenter");
    /* the recomposed top band comes from the surface without the sprites: while withheld, the game's own rows are shown */
    e.top_rows = 8;
    h = supp_host(SV_SIDE_RAW);
    CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, 304, &e) == 0 && red_at(h, 1) == 70, "withheld: the top band is the game's own rows");
    sv_host_close(h);
  }
}

/* SEG-148-T015 (ADR 0360): the replacement is atomic in the final pixels. Whenever the window shows the game's own picture (sprites included), nothing that replaces them is drawn: not the fixed
 * overlay (magenta), not a positioned layer (green), not the virtual sprites in a side column (cyan), so no HUD appears twice and no partial replacement is credited as served. */
#define SIDE_169 ((398 - W) / 2)
static uint8_t g_mag[16 * 8 * 4], g_grn[8 * 8 * 4], g_bare[(W + 2 * SIDE_MAX) * H * 3], g_vsp[(W + 2 * SIDE_MAX) * H * 3];
typedef struct Seen { long overlay, layer, side, supp, native; } Seen;
static Seen seen(SvHost *h) {
  Seen n = {0, 0, 0, 0, 0};
  SDL_Surface *s;
  int x, y;
  sv_host_toast(h, "");
  s = sv_host_capture_output(h);
  if (s == NULL) { n.overlay = n.layer = n.side = n.supp = n.native = -1; return n; }
  for (y = 0; y < s->h; ++y)
    for (x = 0; x < s->w; ++x) {
      uint8_t r = 0, gg = 0, b = 0, a = 0;
      (void)SDL_ReadSurfacePixel(s, x, y, &r, &gg, &b, &a);
      if (r == 255 && gg == 0 && b == 255) ++n.overlay;
      else if (r == 0 && gg == 255 && b == 0) ++n.layer;
      else if (r == 0 && gg == 255 && b == 255) ++n.side;
    }
  { uint8_t r = 0, gg = 0, b = 0, a = 0;
    (void)SDL_ReadSurfacePixel(s, s->w / 2, s->h / 2, &r, &gg, &b, &a);
    n.supp = r == 120 && gg == 120; n.native = r == 70 && gg == 70; }
  SDL_DestroySurface(s);
  return n;
}
static SvOverlayLayer g_two[2];
static SvExtendedSurface atomic_surface(uint64_t seq, int layers) {
  SvExtendedSurface e = supp_surface(seq);
  e.overlay_rgba = g_mag; e.overlay_w = 16; e.overlay_h = 8; e.overlay_fx = 4; e.overlay_fy = 4;
  if (layers > 0) { e.layers = g_two; e.layer_count = layers; }
  return e;
}
#define SERVED(n) ((n).overlay > 0 && (n).supp)
#define RESTORED(n) ((n).overlay == 0 && (n).layer == 0 && (n).side == 0 && (n).native)
static Seen present_one(SvHost *h, const SvExtendedSurface *e) {
  CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, e->sequence, e) == 0, "atomic frame presented");
  return seen(h);
}
static void apply_mode(SvHost *h, SvWidescreenMode mode, SvSideStyle style, int num, int den) {
  SvSettings s = *sv_host_settings(h);
  s.video.widescreen = mode; s.video.widescreen_side_style = style; s.video.widescreen_ratio.num = num; s.video.widescreen_ratio.den = den;
  sv_host_apply_settings(h, &s);
  sv_host_restyle(h);
}
static void replacement_is_atomic(void) {
  SvExtendedSurface e;
  SvHost *h;
  Seen n;
  size_t i;
  int x, y;
  uint64_t seq = 400;
  for (i = 0; i < 16u * 8u; ++i) { g_mag[i * 4] = 255; g_mag[i * 4 + 1] = 0; g_mag[i * 4 + 2] = 255; g_mag[i * 4 + 3] = 255; }
  for (i = 0; i < 8u * 8u; ++i) { g_grn[i * 4] = 0; g_grn[i * 4 + 1] = 255; g_grn[i * 4 + 2] = 0; g_grn[i * 4 + 3] = 255; }
  memset(g_two, 0, sizeof g_two);
  g_two[0].rgba = g_grn; g_two[0].w = 8; g_two[0].h = 8; g_two[0].anchor = 0; g_two[0].dy = 40;
  g_two[1] = g_two[0]; g_two[1].dx = -4000;

  /* served: every part placed */
  e = atomic_surface(++seq, 1);
  for (i = 0; i < 2; ++i) {
    h = supp_host(i == 0 ? SV_SIDE_COMFORT : SV_SIDE_BORDERS);
    n = present_one(h, &e);
    CHECK(SERVED(n) && n.layer > 0, "Comfort / Borders: the whole replacement is shown");
    sv_host_close(h);
  }
  /* partial layer rejection: the fixed overlay and the good layer are withdrawn with the sprites restored */
  e = atomic_surface(++seq, 2);
  h = supp_host(SV_SIDE_COMFORT);
  n = present_one(h, &e);
  CHECK(RESTORED(n), "one rejected layer of two: no overlay, no layer, the game's picture");
  CHECK(jnum(json_of(h), "\"hud\":{", "presented") == 0, "a withdrawn HUD is not counted as presented");
  { uint32_t rejected = 0; int index = -1, reason = 0; sv_host_overlay_diag(h, &rejected, &index, &reason); CHECK(rejected == 1u && index == 1, "the rejected layer is still reported"); }
  sv_host_close(h);
  /* clipped fixed overlay (inside the picture, no side) */
  e = atomic_surface(++seq, 1); e.side = 0; e.width = W; e.pitch = W * 3; e.overlay_fx = W - 8;
  h = supp_host(SV_SIDE_COMFORT);
  n = present_one(h, &e);
  CHECK(RESTORED(n), "a clipped overlay: nothing of the replacement, the game's picture");
  sv_host_close(h);

  /* virtual sprites in the side columns: g_vsp is the surface with them (cyan), g_bare the same surface without */
  for (y = 0; y < H; ++y)
    for (x = 0; x < W + 2 * SIDE_169; ++x) {
      uint8_t *bare = g_bare + ((size_t)y * (W + 2 * SIDE_169) + (size_t)x) * 3u, *v = g_vsp + ((size_t)y * (W + 2 * SIDE_169) + (size_t)x) * 3u;
      memcpy(bare, g_ext, 3u); memcpy(v, g_ext, 3u);
      if (y < 8 && (x < 8 || x >= W + 2 * SIDE_169 - 8)) { v[0] = 0; v[1] = 255; v[2] = 255; }
    }
  e = atomic_surface(++seq, 0); side_sprites(&e, 0, 16); e.rgb24 = g_vsp; e.size = sizeof g_vsp; e.unreplaced_rgb24 = g_bare;
  h = supp_host(SV_SIDE_RAW);
  n = present_one(h, &e);
  CHECK(SERVED(n) && n.side > 0, "Raw: overlay, side sprites and the picture without the game's sprites");
  /* paused restyle and aspect change re-judge the retained frame, both ways */
  apply_mode(h, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_COMFORT, 16, 9); n = seen(h); CHECK(RESTORED(n), "restyle to Comfort: the whole replacement is withdrawn");
  apply_mode(h, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_BORDERS, 16, 9); n = seen(h); CHECK(RESTORED(n), "restyle to Borders: withdrawn");
  apply_mode(h, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 16, 9); n = seen(h); CHECK(SERVED(n) && n.side > 0, "back to Raw: served again");
  apply_mode(h, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 3, 2); n = seen(h); CHECK(RESTORED(n), "a narrower aspect cuts the side sprites: nothing of the replacement, no half sprite");
  apply_mode(h, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 4, 3); n = seen(h); CHECK(RESTORED(n), "4:3: nothing of the replacement");
  apply_mode(h, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 16, 9); n = seen(h); CHECK(SERVED(n) && n.side > 0, "16:9 again");
  /* reset / rewind: the next frame carries no surface; nothing of the retained replacement survives, also after a restyle */
  CHECK(sv_host_present(h, g_native, W, H, W * 3) == 0, "plain frame");
  n = seen(h); CHECK(RESTORED(n), "a plain frame after reset or rewind shows nothing of the replacement");
  apply_mode(h, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_COMFORT, 16, 9); n = seen(h); CHECK(RESTORED(n), "nor after a restyle");
  sv_host_close(h);
  /* HUD band, uncredited set, rejected set, unplaced layer: the side sprites go with the rest */
  for (i = 0; i < 4; ++i) {
    e = atomic_surface(++seq, i == 3 ? 2 : 0); side_sprites(&e, i == 1 ? 16u : 0u, i == 1 ? 0u : 16u); e.rgb24 = g_vsp; e.size = sizeof g_vsp; e.unreplaced_rgb24 = g_bare;
    if (i == 0) e.hud_rows = 32;
    if (i == 1) { e.actor_provenance = 1; e.actor_state_verified = 0; }
    if (i == 2) { side_sprites(&e, 0, 0); e.actor_stage = SV_ACT_REJECTED; }
    h = supp_host(SV_SIDE_RAW);
    n = present_one(h, &e);
    CHECK(RESTORED(n), i == 0 ? "HUD band: withdrawn" : i == 1 ? "uncredited set: withdrawn" : i == 2 ? "rejected set: withdrawn" : "unplaced layer: side sprites withdrawn too");
    CHECK(vsn(json_of(h), "presented") <= 0 && jnum(json_of(h), "\"hud\":{", "presented") == 0, "a withdrawn replacement is not credited");
    sv_host_close(h);
  }
  /* asymmetric placement (view_left): the surface is shown whole or not at all */
  e = atomic_surface(++seq, 0); e.shift = -8; side_sprites(&e, 0, 16); e.rgb24 = g_vsp; e.size = sizeof g_vsp; e.unreplaced_rgb24 = g_bare;
  h = supp_host(SV_SIDE_RAW);
  CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, e.sequence, &e) == 0, "asymmetric frame");
  n = seen(h); CHECK(n.overlay > 0 && n.side > 0, "asymmetric, shown whole: served");
  apply_mode(h, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 3, 2); n = seen(h); CHECK(RESTORED(n), "asymmetric under a narrower aspect: withdrawn");
  sv_host_close(h);
  /* Original: the overlay is drawn inside the picture; side sprites cannot be shown, so then nothing of the replacement is */
  e = atomic_surface(++seq, 1);
  h = supp_host(SV_SIDE_COMFORT); apply_mode(h, SV_WIDESCREEN_ORIGINAL, SV_SIDE_COMFORT, 16, 9);
  n = present_one(h, &e); CHECK(SERVED(n) && n.layer > 0, "Original: the replacement inside the picture");
  e = atomic_surface(++seq, 0); side_sprites(&e, 0, 16); e.rgb24 = g_vsp; e.size = sizeof g_vsp; e.unreplaced_rgb24 = g_bare;
  n = present_one(h, &e); CHECK(RESTORED(n), "Original with side sprites: withdrawn");
  /* geometry rejection and a stale surface: the game's picture alone */
  apply_mode(h, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 16, 9);
  e = atomic_surface(++seq, 1); e.width += 2;
  n = present_one(h, &e); CHECK(SERVED(n) || RESTORED(n), "a structurally refused surface: the replacement whole or not at all");
  e = atomic_surface(++seq, 1);
  CHECK(sv_host_present_extended(h, g_native, W, H, W * 3, seq + 1u, &e) == 0, "stale frame"); n = seen(h); CHECK(RESTORED(n), "a stale surface: nothing of the replacement");
  sv_host_close(h);
  /* outside the package's declared range */
  {
    SvHost *narrow = open_host("max=16:9;scene=a:actors+hud");
    sv_host_set_scene(narrow, "a");
    apply_mode(narrow, SV_WIDESCREEN_EXTENDED_BACKGROUNDS, SV_SIDE_RAW, 21, 9);
    e = atomic_surface(++seq, 1);
    n = present_one(narrow, &e); CHECK(RESTORED(n), "outside the declared range: nothing of the replacement");
    sv_host_close(narrow);
  }
  /* a surface that replaces nothing keeps its overlay rules (clipped is still drawn) */
  e = atomic_surface(++seq, 1); e.native_picture = NULL; e.side = 0; e.width = W; e.pitch = W * 3; e.overlay_fx = W - 8;
  h = supp_host(SV_SIDE_COMFORT);
  n = present_one(h, &e); CHECK(n.overlay > 0, "no suppression: the clipped overlay is drawn as before");
  sv_host_close(h);
}

int main(void) {
  static const Case cases[] = {
    /* name                         level num den surf stale pitch geom decl                          L  R  composed */
    {"1 valid surface",              1, 16, 9, 1, 0, 0, 0, "max=32:9;scene=a:actors+hud",           0, 0, 1},
    {"2 invalid pitch",              1, 16, 9, 1, 0, 1, 0, "max=32:9;scene=a:actors+hud",           0, 0, 0},
    {"3 invalid geometry",           1, 16, 9, 1, 0, 0, 1, "max=32:9;scene=a:actors+hud",           0, 0, 0},
    {"4 produced above requested",   1, 16, 9, 2, 0, 0, 0, "max=32:9;scene=a:actors+hud",           0, 0, 0},
    {"5 stale sequence",             1, 16, 9, 1, 1, 0, 0, "max=32:9;scene=a:actors+hud",           0, 0, 0},
    {"6 Original native-only",       0, 16, 9, 1, 0, 0, 0, "max=32:9;scene=a:actors+hud",           0, 0, 1},
    {"7 32:9 admitted margins",      1, 32, 9, 1, 0, 0, 0, "max=32:9;scene=a:actors+hud",          16, 16, 1},
    {"8 outside declared range",     1, 32, 9, 1, 0, 0, 0, "max=16:9;scene=a:actors+hud",           0, 0, 0},
  };
  size_t i;
  SDL_setenv_unsafe("SDL_VIDEODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_RENDER_DRIVER", "software", 1);
  snprintf(g_settings, sizeof g_settings, "%s/sv_vsprite_admission_settings.cfg", SDL_GetBasePath() != NULL ? SDL_GetBasePath() : ".");
  memset(g_native, 70, sizeof g_native);
  memset(g_comp, 200, sizeof g_comp);
  memset(g_ext, 30, sizeof g_ext);
  for (i = 0; i < sizeof cases / sizeof cases[0]; ++i) {
    const Case *c = &cases[i];
    char with[16384], without[16384];
    const uint64_t signal_hash = run(c, 1, with, sizeof with), native_hash = run(c, 0, without, sizeof without);
    char what[160];
    CHECK(signal_hash != 0u && native_hash != 0u, "both captures exist before any comparison");
    snprintf(what, sizeof what, "%s: the final pixels are the %s picture", c->name, c->expect_composed ? "COMPOSED" : "NATIVE");
    CHECK(c->expect_composed ? signal_hash != native_hash : signal_hash == native_hash, what);
    if (c->expect_composed) {
      /* credited: offered, accepted, presented and covered for the declared actors component; the counters carry the region split (total 64 = picture + margins) */
      snprintf(what, sizeof what, "%s: actors offered/accepted/presented/covered all 1", c->name);
      CHECK(actors(with, "offered") == 1 && actors(with, "accepted") == 1 && actors(with, "presented") == 1 && actors(with, "covered") == 1, what);
      snprintf(what, sizeof what, "%s: virtual_sprites presented 1 with the hand-derived regions", c->name);
      CHECK(vsn(with, "sets") == 1 && vsn(with, "composed") == 1 && vsn(with, "presented") == 1 && vsn(with, "pixels_authored") == 64 && vsn(with, "pixels_left") == c->left &&
                vsn(with, "pixels_right") == c->right && vsn(with, "pixels_picture") == 64 - c->left - c->right,
            what);
    } else if (c->stale) {
      snprintf(what, sizeof what, "%s: a stale surface is neither shown nor counted", c->name);
      CHECK(vsn(with, "sets") == -1 && actors(with, "offered") == 0 && strstr(with, "\"unverified_state\":1") != NULL, what);
    } else if (c->decl != NULL && c->den == 9 && c->num == 32 && strstr(c->decl, "max=16:9") != NULL) {
      snprintf(what, sizeof what, "%s: native-only fallback, nothing presented or covered", c->name);
      CHECK(vsn(with, "presented") == 0 && vsn(with, "pixels_authored") == 0 && actors(with, "presented") == 0 && actors(with, "covered") == 0 && jnum(with, NULL, "outside_range_frames") == 1, what);
    } else {
      snprintf(what, sizeof what, "%s: the refused surface credits no actor presentation and no pixel", c->name);
      CHECK(actors(with, "presented") == 0 && actors(with, "covered") == 0 && vsn(with, "presented") == 0 && vsn(with, "pixels_authored") == 0 && vsn(with, "pixels_picture") == 0, what);
    }
  }
  partial_rows_counters();
  hud_band_credit();
  unpresented_is_silent();
  replacement_must_be_visible();
  replacement_is_atomic();
  if (failures != 0) { printf("%d failure(s)\n", failures); return 1; }
  printf("sv_vsprite_admission_test: ok\n");
  return 0;
}
