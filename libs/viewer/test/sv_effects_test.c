/* ADR 0377: the presentation-effect arithmetic of sv_effects.h (pure, no window, no clock). Strict C11. */
#include <stdio.h>
#include <string.h>

#include "sv_effects.h"
#include "../src/sv_volume.h"
#include "sv_settings.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)
#define W 32
#define H 24

static uint8_t in[W * H * 3], out[W * H * 3];
static void px(int x, int y, unsigned v) { memset(&in[(y * W + x) * 3], (int)v, 3); }
static unsigned at(int x, int y) { return out[(y * W + x) * 3]; }
static void fill(unsigned v) { memset(in, (int)v, sizeof in); }
static size_t blend(SvBlendMode m) { return sv_fx_blend(in, out, W, H, W * 3u, m); }

static void test_blend(void) {
  int x, y;
  fill(100);
  CHECK(blend(SV_BLEND_CHECKER_LINES) == 0 && memcmp(in, out, sizeof in) == 0, "a flat picture is untouched");
  px(10, 10, 200);
  CHECK(blend(SV_BLEND_CHECKER_LINES) == 0, "a single dot is untouched");
  fill(0);
  for (x = 4; x < 20; ++x) px(x, 5, 255);                               /* a thin line, a one-pixel letter stem and a diagonal */
  for (y = 8; y < 18; ++y) { px(6, y, 255); px(8 + y - 8, y, 255); }
  CHECK(blend(SV_BLEND_CHECKER_LINES) == 0, "lines, stems and diagonals are untouched");
  fill(40);
  for (y = 6; y < 18; ++y) for (x = 6; x < 26; ++x) if (((x + y) & 1) != 0) px(x, y, 240);   /* a checkerboard over a flat field */
  CHECK(blend(SV_BLEND_OFF) == 0 && memcmp(in, out, sizeof in) == 0, "off copies");
  CHECK(blend(SV_BLEND_CHECKER) > 150, "a checkerboard is blended");
  for (y = 9; y < 15; ++y) for (x = 9; x < 23; ++x) CHECK(at(x, y) == 140, "into the exact average of its two colours");
  CHECK(at(2, 2) == 40 && at(29, 20) == 40, "and nothing around it changes");
  for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) px(x, y, ((x + y) & 1) != 0 ? 240u : (unsigned)(x * 4));   /* a cloud over a gradient: what shows through differs from pixel to pixel */
  CHECK(blend(SV_BLEND_CHECKER) > 400, "a dithered cloud over a changing background is blended");
  CHECK(at(10, 11) == (4u * 240u + 36u + 44u + 40u + 40u + 4u) >> 3, "and the background stays visible through it");
  for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) px(x, y, (x & 1) != 0 ? 200u : 0u);
  CHECK(blend(SV_BLEND_CHECKER) == 0, "columns are left alone by the checkerboard mode");
  CHECK(blend(SV_BLEND_CHECKER_LINES) > 400 && at(12, 12) == 100 && at(13, 12) == 100, "and blended by the lines mode");
  for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) px(x, y, (unsigned)((x * 7 + y * 5) % 90));   /* a striped ghost over scenery that differs from pixel to pixel; one of its columns goes on alone, below it */
  for (y = 6; y < 14; ++y) for (x = 9; x < 20; x += 2) px(x, y, 240);
  for (y = 14; y < 20; ++y) px(13, y, 236);
  CHECK(blend(SV_BLEND_CHECKER) == 0, "a striped ghost is left alone by the checkerboard mode");
  CHECK(blend(SV_BLEND_CHECKER_LINES) >= 6 * 8 + 5 * 8 + 5, "and blended by the lines mode, whatever shows between its lines");
  for (y = 6; y < 14; ++y) for (x = 9; x < 20; ++x) CHECK(at(x, y) == (in[(y * W + x) * 3] + in[(y * W + x + 1) * 3] + 1u) >> 1, "every pixel of it, its edge columns and the scenery between them, two pixels wide");
  CHECK(at(13, 17) < 180, "to the end of the column that goes on alone");
  CHECK(at(7, 10) == in[(10 * W + 7) * 3] && at(22, 10) == in[(10 * W + 22) * 3], "and nothing beside it");
  fill(40);
  for (y = 4; y < 20; y += 2) for (x = 4; x < 28; x += 2) px(x, y, 90);
  CHECK(blend(SV_BLEND_CHECKER_LINES) == 0, "separate dots, and the flat columns between them, are no lines");
  fill(0);
  for (y = 6; y < 16; ++y) { px(8, y, 255); px(10, y, 255); px(20, y, 255); }
  CHECK(blend(SV_BLEND_CHECKER_LINES) == 0, "two close stems, as in a letter, are no pattern");
}

/* A light beam: a checkerboard with slanted sides over a flat field, then over scenery with a thin line through it. */
static void test_blend_shapes(void) {
  int x, y, ragged = 0;
  fill(40);
  for (y = 4; y < 20; ++y) for (x = 12 - y / 2; x < 20 + y / 2; ++x) if (((x + y) & 1) != 0) px(x, y, 240);
  (void)blend(SV_BLEND_CHECKER);
  for (y = 4; y < 20; ++y) for (x = 0; x < W; ++x) if (at(x, y) == 240) ++ragged;
  CHECK(ragged <= 2, "no dot is left along its slanted sides (its two bottom corners may stay)");
  for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) px(x, y, ((x + y) & 1) != 0 ? 240u : y == 12 ? 200u : (unsigned)(x * 3 + y * 2));
  (void)blend(SV_BLEND_CHECKER);
  for (x = 4; x < W - 4; ++x) CHECK(at(x, 12) == 220, "a line behind the pattern stays one even line");
  CHECK(at(10, 11) < 160 && at(10, 13) < 160, "and does not spread into the rows beside it");
  for (y = 3; y < 9; ++y) for (x = 3; x < W - 3; ++x) CHECK(at(x, y) > 110 && at(x, y) < 180, "both colours of the pattern are blended where the background differs from pixel to pixel");
}

/* A picture cut out of a wider one is blended up to its outermost columns as the wider one is there: no line shows where the two meet. */
static void test_blend_edges(void) {
  enum { CUT = 5, PART = W - 2 * CUT };
  static uint8_t part[PART * H * 3], got[PART * H * 3];
  int kind, x, y;
  for (kind = 0; kind < 4; ++kind) {   /* stripes and a checkerboard, each beginning with either colour */
    for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) px(x, y, (((kind < 2 ? x : x + y) + kind) & 1) != 0 ? 200u : 40u);
    for (y = 0; y < H; ++y) memcpy(part + y * PART * 3, in + (y * W + CUT) * 3, PART * 3u);
    (void)blend(SV_BLEND_CHECKER_LINES);
    (void)sv_fx_blend(part, got, PART, H, PART * 3u, SV_BLEND_CHECKER_LINES);
    for (y = 2; y < H - 2; ++y) CHECK(memcmp(got + y * PART * 3, out + (y * W + CUT) * 3, PART * 3u) == 0, "the cut picture matches the wide one");
  }
  CHECK(sv_fx_blend(part, got, PART, H, PART * 3u, SV_BLEND_CHECKER) > 0 && got[10 * PART * 3] == 120 && got[(11 * PART - 1) * 3] == 120, "a checkerboard also in its own mode");
  fill(0);
  for (y = 4; y < 16; ++y) { px(0, y, 255); px(2, y, 255); px(W - 1, y, 255); }
  px(0, 20, 255);
  CHECK(blend(SV_BLEND_CHECKER_LINES) == 0, "stems and dots at the edge are untouched");
}

static void test_anaglyph(void) {
  uint8_t l[6] = {255, 0, 0, 10, 20, 30}, r[6] = {1, 2, 3, 40, 50, 60}, keep[6];
  memcpy(keep, l, 6);
  sv_fx_anaglyph(l, r, 2, SV_STEREO_OFF);
  CHECK(memcmp(keep, l, 6) == 0, "off changes nothing");
  sv_fx_anaglyph(l, r, 2, SV_STEREO_RED_CYAN);
  CHECK(l[0] == 77 && l[1] == 2 && l[2] == 3 && l[4] == 50 && l[5] == 60, "red sees the left eye's luminance, green and blue are the right eye's");
  memcpy(l, keep, 6);
  sv_fx_anaglyph(l, r, 2, SV_STEREO_GREEN_MAGENTA);
  CHECK(l[1] == 77 && l[0] == 1 && l[2] == 3, "green / magenta");
}

static void test_plan(void) {
  SvFxPlan p;
  uint32_t next = 0;
  int i, f, total = 0;
  sv_fx_plan(0, 59920, &next, &p);
  CHECK(p.count == 1 && p.phase[0] == 65536u && p.offset[0] == 0, "console rate: the finished frame");
  sv_fx_plan(60000, 59920, &next, &p);
  CHECK(p.count == 1 && p.phase[0] == 65536u, "a 60 Hz display is the console's rate");
  sv_fx_plan(240000, 59920, &next, &p);
  CHECK(p.count == 4 && p.phase[0] == 16384u && p.phase[3] == 65536u && p.offset[1] == 16384u, "a 240 Hz display shows four equal steps");
  sv_fx_plan(100000000, 59920, &next, &p);
  CHECK(p.count == SV_FX_VIEWS_MAX - 1, "the pictures per frame are bounded");
  next = 0;
  {   /* 144 Hz: over ten seconds the number of pictures is the rate's, and every step is the same length in guest time and in real time */
    int64_t last = -1, step_min = INT64_MAX, step_max = 0;
    for (f = 0; f < 5992; ++f) {
      sv_fx_plan(144000, 59920, &next, &p);
      for (i = 0; i < p.count; ++i) {
        const int64_t t = (int64_t)f * 65536 + p.phase[i];
        CHECK(p.phase[i] == p.offset[i] && p.phase[i] < 65536u, "phase and time advance together");
        if (last >= 0) { const int64_t d = t - last; if (d < step_min) step_min = d; if (d > step_max) step_max = d; }
        last = t; ++total;
      }
    }
    CHECK(total >= 14395 && total <= 14405, "144 pictures a second");
    CHECK(step_max - step_min <= 1, "even steps");
  }
  CHECK(sv_fx_target_mhz(SV_FPS_CONSOLE, 144000, 1) == 0 && sv_fx_target_mhz(SV_FPS_DISPLAY, 144000, 1) == 144000 && sv_fx_target_mhz(240, 144000, 1) == 144000 && sv_fx_target_mhz(240, 144000, 0) == 240000 && sv_fx_target_mhz(90, 0, 1) == 90000,
        "the display bounds a synchronised rate only");
}

static void test_settings(void) {
  SvSettings s, t;
  static char text[16384];
  size_t n;
  sv_settings_defaults(&s);
  CHECK(s.video.stereo == SV_STEREO_OFF && s.video.fps_target == SV_FPS_CONSOLE && s.video.blend == SV_BLEND_OFF && s.video.stereo_depth == SV_STEREO_DEPTH_DEFAULT, "everything is off by default");
  n = sv_settings_format(&s, text, sizeof text);
  CHECK(n > 0 && strstr(text, "hardware") == NULL && strstr(text, "resolution") == NULL && strstr(text, "antialias") == NULL && strstr(text, "mesh_blend") == NULL && strstr(text, "smooth_") == NULL && strstr(text, "stereo") == NULL && strstr(text, "fps_target") == NULL && strstr(text, "blend") == NULL && strstr(text, "volume3d") == NULL && strstr(text, "cpu_speed") == NULL, "a default file names none of them");
  s.video.hardware = 1; s.video.resolution = 4; s.video.antialias = SV_AA_OFF; s.video.smooth_layers = SV_SMOOTH_FULL; s.video.mesh_blend = 0; s.video.stereo = SV_STEREO_GREEN_MAGENTA; s.video.stereo_depth = 6; s.video.fps_target = 144; s.video.blend = SV_BLEND_CHECKER; s.video.volume = SV_VOLUME_EXTREME; s.cpu_speed = 2;
  n = sv_settings_format(&s, text, sizeof text);
  sv_settings_defaults(&t);
  (void)sv_settings_parse(&t, text, n);
  CHECK(t.video.hardware == 1 && t.video.resolution == 4 && t.video.antialias == SV_AA_OFF && t.video.smooth_layers == SV_SMOOTH_FULL && t.video.smooth_sprites == SV_SMOOTH_OFF && t.video.mesh_blend == 0, "the renderer and its options are saved (ADR 0398, 0399)");
  CHECK(t.video.stereo == SV_STEREO_GREEN_MAGENTA && t.video.stereo_depth == 6 && t.video.fps_target == 144 && t.video.blend == SV_BLEND_CHECKER && t.video.volume == SV_VOLUME_EXTREME && t.cpu_speed == 2, "they are saved and read back");
  n = (size_t)snprintf(text, sizeof text, "video.hardware=7\nvideo.resolution=99\nvideo.antialias=7\nvideo.smooth_sprites=-3\nvideo.stereo=9\nvideo.stereo_depth=99\nvideo.fps_target=30\nvideo.blend=-1\nvideo.volume3d=4\nsystem.cpu_speed=9\n");
  (void)sv_settings_parse(&t, text, n);
  CHECK(t.video.hardware == 1 && t.video.resolution == SV_RESOLUTION_MAX && t.video.antialias == SV_AA_16X && t.video.smooth_sprites == SV_SMOOTH_OFF, "a resolution out of range is the nearest one");
  CHECK(t.video.stereo == SV_STEREO_OFF && t.video.stereo_depth == SV_STEREO_DEPTH_MAX && t.video.fps_target == SV_FPS_CONSOLE && t.video.blend == SV_BLEND_OFF && t.video.volume == SV_VOLUME_OFF && t.cpu_speed == SV_CPU_SPEED_MAX, "nonsense falls back");
}

static void volume_test(void) {   /* ADR 0379: the pure half of the 3D Volume effect */
  enum { VW = 24, VH = 20 };
  static uint8_t images[SV_RANK_COUNT][VW * VH * 4], lights[SV_RANK_COUNT][VW * VH * 4];
  static const uint8_t radius[SV_RANK_COUNT] = {0, 0, 3, 5, 3, 3, 5, 0};
  uint8_t in[VW * VH], out[VW * VH], dist[VW * VH], rgb[VW * VH * 3], *layer[SV_RANK_COUNT], *light[SV_RANK_COUNT], *rgba;
  SvVolumeRows rows;
  int x, y, k, n = 0, holes = 0, lone = 0;
  for (k = 0; k < SV_RANK_COUNT; ++k) { layer[k] = images[k]; light[k] = lights[k]; }
  for (y = 0; y < VH; ++y) for (x = 0; x < VW; ++x) in[y * VW + x] = (uint8_t)(x >= 6 && x < 18 && y >= 4 && y < 16 && ((x + y) & 1) ? 6 : 1);
  in[2 * VW + 2] = 3;
  sv_volume_close(in, out, VW, VH);
  for (y = 5; y < 15; ++y) for (x = 7; x < 17; ++x) holes += out[y * VW + x] != 6;
  for (y = 0; y < VH; ++y) for (x = 0; x < VW; ++x) lone += (x < 6 || x >= 18 || y < 4 || y >= 16) && out[y * VW + x] != in[y * VW + x];
  CHECK(holes == 0 && lone == 0 && out[2 * VW + 2] == 3, "a dithered body is closed, nothing beside it changes");
  for (y = 0; y < VH; ++y) for (x = 0; x < VW; ++x) in[y * VW + x] = (uint8_t)(x < 16 && y >= 4 && y < 16 ? 2 : 1);   /* a slab that leaves the picture on the left */
  memset(rgb, 0x55, sizeof rgb);
  in[2] = 7;
  sv_volume_split(rgb, in, VW, VH, layer, &rows);
  rgba = layer[2];
  for (x = 0; x < VW * VH; ++x) n += rgba[x * 4 + 3] == 255;
  CHECK(rows.y0[2] == 4 && rows.y1[2] == 16 && rows.y0[7] == 0 && rows.y1[7] == 1 && rows.y1[3] <= rows.y0[3] && layer[7][2 * 4 + 3] == 255, "the rows of every layer");
  CHECK(n == 16 * 12 && rgba[(4 * VW) * 4 + 3] == 255 && rgba[(4 * VW + 16) * 4 + 3] == 0 && rgba[(4 * VW) * 4] == 0x55, "a layer texture holds the layer's own pixels only");
  sv_volume_light(in, VW, VH, radius, 100, dist, light);
  rgba = light[2];
#define A(x, y) rgba[((y) * VW + (x)) * 4 + 3]
#define C(x, y) rgba[((y) * VW + (x)) * 4]
  CHECK(A(8, 4) > 0 && C(8, 4) == 255 && A(8, 15) > 0 && C(8, 15) == 0 && A(15, 9) > 0 && C(15, 9) == 0, "the upper edge is lit, the lower and right ones are shaded");
  CHECK(A(8, 9) == 0 && A(0, 9) == 0 && A(20, 9) == 0 && A(8, 3) == 0, "flat inside, at the picture's border and outside the layer");
#undef A
#undef C
  CHECK(sv_volume_steps(0.0f, 300.0f) == 2 && sv_volume_steps(0.036f, 200.0f) == 8 && sv_volume_steps(0.5f, 300.0f) == 14, "wall copies are bounded");
  CHECK(sv_volume_look((SvVolumeMode)77).recede == 0.0f && sv_volume_look(SV_VOLUME_SUBTLE).recede < sv_volume_look(SV_VOLUME_EXTREME).recede, "the looks");
}

int main(void) {
  volume_test();
  test_blend();
  test_blend_edges();
  test_blend_shapes();
  test_anaglyph();
  test_plan();
  test_settings();
  if (failures == 0) puts("sv_effects_test: ok");
  return failures != 0;
}
