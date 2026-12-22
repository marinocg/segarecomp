/* ADR 0377: the presentation-effect arithmetic of sv_effects.h (pure, no window, no clock). Strict C11. */
#include <stdio.h>
#include <string.h>

#include "sv_effects.h"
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
  CHECK(n > 0 && strstr(text, "stereo") == NULL && strstr(text, "fps_target") == NULL && strstr(text, "blend") == NULL && strstr(text, "cpu_speed") == NULL, "a default file names none of them");
  s.video.stereo = SV_STEREO_GREEN_MAGENTA; s.video.stereo_depth = 6; s.video.fps_target = 144; s.video.blend = SV_BLEND_CHECKER; s.cpu_speed = 2;
  n = sv_settings_format(&s, text, sizeof text);
  sv_settings_defaults(&t);
  (void)sv_settings_parse(&t, text, n);
  CHECK(t.video.stereo == SV_STEREO_GREEN_MAGENTA && t.video.stereo_depth == 6 && t.video.fps_target == 144 && t.video.blend == SV_BLEND_CHECKER && t.cpu_speed == 2, "they are saved and read back");
  n = (size_t)snprintf(text, sizeof text, "video.stereo=9\nvideo.stereo_depth=99\nvideo.fps_target=30\nvideo.blend=-1\nsystem.cpu_speed=9\n");
  (void)sv_settings_parse(&t, text, n);
  CHECK(t.video.stereo == SV_STEREO_OFF && t.video.stereo_depth == SV_STEREO_DEPTH_MAX && t.video.fps_target == SV_FPS_CONSOLE && t.video.blend == SV_BLEND_OFF && t.cpu_speed == SV_CPU_SPEED_MAX, "nonsense falls back");
}

int main(void) {
  test_blend();
  test_anaglyph();
  test_plan();
  test_settings();
  if (failures == 0) puts("sv_effects_test: ok");
  return failures != 0;
}
