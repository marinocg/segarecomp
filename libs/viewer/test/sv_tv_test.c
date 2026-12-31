/* ADR 0418: the CRT television through the shared host, read back from the rendered output: dots and stripes blend evenly, even areas keep their colour, the tube keeps the light, dither blending rests, and without a
 * graphics processor nothing changes. The drawing part needs a Vulkan driver (a software one will do) and is skipped, saying so, without one. `sv_tv_test <folder>` also saves what it draws. Strict C11. */
#include <SDL3/SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sv_host.h"
#include "../src/sv_internal.h"

static int failures = 0;
static const char *folder;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

enum { W = 320, H = 224 };
static uint8_t picture[W * H * 3];

static void put(int x, int y, uint32_t c) { uint8_t *p = picture + (y * W + x) * 3; p[0] = (uint8_t)(c >> 16); p[1] = (uint8_t)(c >> 8); p[2] = (uint8_t)c; }
/* Left to right: a checkerboard, columns of every second pixel, an even area, a white area; dots up to the outermost columns. */
static void draw(void) {
  int x, y;
  for (y = 0; y < H; ++y)
    for (x = 0; x < W; ++x)
      put(x, y, x < 80 ? ((x ^ y) & 1 ? 0x2040C0u : 0xE0A040u) : x < 160 ? (x & 1 ? 0x000000u : 0x60C0FFu) : x < 240 ? 0x6090B0u : 0xFFFFFFu);
}

static SvHost *open_host(void) {
  SvHostConfig cfg;
  memset(&cfg, 0, sizeof cfg);
  cfg.system = SV_SYSTEM_GENESIS;
  cfg.title = "television test";
  cfg.picture_w = cfg.max_w = W; cfg.picture_h = H; cfg.max_h = 240;
  cfg.default_scale = 4;
  return sv_host_open(&cfg);
}

static SDL_Surface *shot(SvHost *h, const char *name) {
  SDL_Surface *got = sv_host_capture_output(h), *s = got != NULL ? SDL_ConvertSurface(got, SDL_PIXELFORMAT_RGB24) : NULL;
  if (got != NULL) SDL_DestroySurface(got);
  if (s != NULL && folder != NULL) { char path[600]; snprintf(path, sizeof path, "%s/%s.bmp", folder, name); SDL_SaveBMP(s, path); }
  CHECK(s != NULL && s->w == W * 4 && s->h == H * 4, "the output is read back");
  return s;
}
static const uint8_t *at(const SDL_Surface *s, int x, int y) { return (const uint8_t *)s->pixels + (size_t)y * (size_t)s->pitch + (size_t)x * 3u; }

/* The greatest difference from `c` within console pixels x0..x1, y0..y1. */
static int off(const SDL_Surface *s, int x0, int x1, int y0, int y1, uint32_t c) {
  int x, y, k, most = 0;
  for (y = y0 * 4; y < y1 * 4; ++y)
    for (x = x0 * 4; x < x1 * 4; ++x)
      for (k = 0; k < 3; ++k) { const int d = abs((int)at(s, x, y)[k] - (int)(c >> (16 - 8 * k) & 255u)); if (d > most) most = d; }
  return most;
}
/* The mean light of a channel there, against the light of an even area of `c`. */
static double light(const SDL_Surface *s, int x0, int x1, int y0, int y1, uint32_t c, int k) {
  double sum = 0.0;
  int x, y;
  for (y = y0 * 4; y < y1 * 4; ++y) for (x = x0 * 4; x < x1 * 4; ++x) sum += pow(at(s, x, y)[k] / 255.0, 2.2);
  return sum / (16.0 * (x1 - x0) * (y1 - y0)) / pow((double)(c >> (16 - 8 * k) & 255u) / 255.0, 2.2);
}
/* The least brightness (encoded, 0..255) of console pixels x0..x1 in line y. */
static double darkest(const SDL_Surface *s, int x0, int x1, int y) {
  double least = 255.0;
  int x;
  for (x = x0 * 4; x < x1 * 4; ++x) { const uint8_t *p = at(s, x, y * 4 + 1); least = fmin(least, 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2]); }
  return least;
}
static int same(const SDL_Surface *a, const SDL_Surface *b) {
  int y;
  for (y = 0; y < a->h; ++y) if (memcmp(at(a, 0, y), at(b, 0, y), (size_t)a->w * 3u) != 0) return 0;
  return 1;
}

static void quiet(SvHost *h) { sv_host_toast(h, ""); }

/* The means of the two colours of each pattern (encoded values, as the signal had them). */
#define MIXED_DOTS 0x807080u
#define MIXED_COLUMNS 0x306080u

static void drawing(const char *settings) {
  SvHost *h = open_host();
  SvSettings s;
  SDL_Surface *plain, *now;
  SDL_Window *first;
  int k;
  CHECK(h != NULL, "open");
  if (h == NULL) return;
  sv_host_present(h, picture, W, H, W * 3);
  quiet(h);
  plain = shot(h, "plain");
  CHECK(!sv_host_tv_active(h) && sv_host_blend(h) == SV_BLEND_OFF, "off by default");
  s = *sv_host_settings(h);
  s.video.blend = SV_BLEND_CHECKER_LINES;
  sv_host_apply_settings(h, &s);
  CHECK(sv_host_blend(h) == SV_BLEND_CHECKER_LINES, "dither blending is the player's choice without the television");
  first = h->window;
  s.video.tv = 1; s.video.tv_scaling = 0;
  sv_host_apply_settings(h, &s);
  CHECK(sv_host_tv_active(h) && h->window != first, "switched on in the running game: a window on the graphics processor takes the place of the first");
  CHECK(sv_host_blend(h) == SV_BLEND_OFF && sv_host_settings(h)->video.blend == SV_BLEND_CHECKER_LINES, "dither blending rests, and the choice is kept");

  now = shot(h, "colours");
  if (now != NULL && plain != NULL) {
    CHECK(off(now, 0, 76, 0, H, MIXED_DOTS) <= 2, "a checkerboard becomes one colour, up to the edge of the picture");
    CHECK(off(now, 84, 156, 0, H, MIXED_COLUMNS) <= 2, "so do columns");
    CHECK(off(now, 164, 236, 0, H, 0x6090B0u) <= 1 && off(now, 244, 320, 0, H, 0xFFFFFFu) <= 1, "even areas keep their colour");
    for (k = 0; k < W; ++k) CHECK(memcmp(at(now, k * 4, 9), at(now, k * 4 + 3, 9), 3) == 0, "without scaling the pixels stay square");
    CHECK(darkest(now, 228, 252, 9) > 0.299 * 0x60 + 0.587 * 0x90 + 0.114 * 0xB0 - 1.5, "an edge has no halo");
    SDL_DestroySurface(now);
  }
  for (k = 0; k <= 100; k += 100) {
    s.video.tv_sharpness = k;
    sv_host_apply_settings(h, &s);
    now = shot(h, k ? "sharpest" : "softest");
    if (now == NULL) continue;
    CHECK(off(now, 0, 76, 0, H, MIXED_DOTS) <= 2 && off(now, 84, 156, 0, H, MIXED_COLUMNS) <= 2, "the patterns blend at every sharpness");
    CHECK(darkest(now, 228, 252, 9) > 0.299 * 0x60 + 0.587 * 0x90 + 0.114 * 0xB0 - 1.5, "and no sharpness makes a halo");
    SDL_DestroySurface(now);
  }

  s.video.tv_scaling = 1; s.video.tv_scanlines = s.video.tv_mask = s.video.tv_curvature = 0;
  sv_host_apply_settings(h, &s);
  now = shot(h, "even");
  if (now != NULL) {
    CHECK(off(now, 0, 76, 0, H, MIXED_DOTS) <= 3 && off(now, 84, 156, 0, H, MIXED_COLUMNS) <= 3, "the patterns are even at the size of the window too");
    CHECK(off(now, 164, 236, 0, H, 0x6090B0u) <= 3, "and an even area keeps its colour");
    SDL_DestroySurface(now);
  }

  s.video.tv_scanlines = 100; s.video.tv_mask = 100;
  sv_host_apply_settings(h, &s);
  now = shot(h, "tube");
  if (now != NULL) {
    CHECK(off(now, 164, 236, 16, 208, 0x6090B0u) > 40, "lines and stripes are visible");
    for (k = 0; k < 3; ++k) {   /* 72 and 192 pixels: whole numbers of stripes and lines */
      CHECK(fabs(light(now, 164, 236, 16, 208, 0x6090B0u, k) - 1.0) < 0.04, "they move light about and keep all of it");
      CHECK(light(now, 246, 318, 16, 208, 0xFFFFFFu, k) > 0.93, "white stays white");
    }
    SDL_DestroySurface(now);
  }

  s.video.tv_curvature = 100;
  sv_host_apply_settings(h, &s);
  now = shot(h, "curved");
  if (now != NULL) {
    const uint8_t *c = at(now, W * 4 - 3, 2), *m = at(now, W * 4 - 3, H * 2);
    CHECK(c[0] + c[1] + c[2] == 0 && m[0] > 128, "the corners go in, the middle of an edge stays");
    SDL_DestroySurface(now);
  }

  s.video.tv = 0;
  sv_host_apply_settings(h, &s);
  now = shot(h, "off_again");
  if (now != NULL && plain != NULL) CHECK(same(now, plain), "switched off: the picture is what it was");
  if (now != NULL) SDL_DestroySurface(now);
  s.video.tv = 1;
  sv_host_apply_settings(h, &s);
  first = h->window;
  sv_host_present(h, picture, W, H, W * 3);
  CHECK(h->window == first, "switching on again opens no other window");
  sv_host_close(h);

  h = open_host();   /* the choice is kept, and the window is on the graphics processor from the start */
  CHECK(h != NULL && sv_host_tv_active(h) && sv_host_settings(h)->video.tv_curvature == 100 && sv_host_settings(h)->video.tv_sharpness == 100, "kept for the next start");
  if (h != NULL) sv_host_close(h);
  if (plain != NULL) SDL_DestroySurface(plain);
  remove(settings);
}

/* A computer without one: the filter does not draw, says so, and leaves dither blending to do its work. */
static void without(const char *settings) {
  SvHost *h;
  SvSettings s;
  SDL_Surface *plain, *now;
  SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_RENDER_DRIVER", "software", 1);
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_GPU", "off", 1);
  h = open_host();
  CHECK(h != NULL, "open without a graphics processor");
  if (h == NULL) return;
  sv_host_present(h, picture, W, H, W * 3);
  quiet(h);
  plain = shot(h, "without_plain");
  s = *sv_host_settings(h);
  s.video.blend = SV_BLEND_CHECKER;
  s.video.tv = 1;
  sv_host_apply_settings(h, &s);
  CHECK(!sv_host_tv_active(h) && sv_host_blend(h) == SV_BLEND_CHECKER, "not drawn, and dither blending goes on");
  now = shot(h, "without");
  if (plain != NULL && now != NULL) CHECK(same(plain, now), "the picture is the untouched one");
  if (plain != NULL) SDL_DestroySurface(plain);
  if (now != NULL) SDL_DestroySurface(now);
  h->settings.video.tv = 0;
  sv_pages_open_main(h);
  sv_pages_apply(h, (SvMenuEvent){SV_EVENT_CHANGED, I_TV, 1});
  CHECK(h->settings.video.tv == 0, "the menu does not pretend it is on");
  sv_host_close(h);
  remove(settings);
}

int main(int argc, char **argv) {
  static const char settings[] = "sv_tv_test.cfg";
  SDL_GPUDevice *device;
  int can;
  folder = argc > 1 ? argv[1] : NULL;
  draw();
  remove(settings);
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_SETTINGS", settings, 1);
  without(settings);
  SDL_unsetenv_unsafe("SDL_RENDER_DRIVER");
  SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_GPU", "any", 1);
  device = SDL_Init(SDL_INIT_VIDEO) ? SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, false, NULL) : NULL;
  can = device != NULL;
  if (device != NULL) SDL_DestroyGPUDevice(device);
  SDL_Quit();
  if (can) { SDL_setenv_unsafe("SDL_RENDER_DRIVER", "software", 1); drawing(settings); }
  if (failures != 0) { printf("sv_tv_test: %d failure(s)\n", failures); return 1; }
  printf(can ? "sv_tv_test: ok\n" : "sv_tv_test: ok, but nothing was drawn: no Vulkan or Metal driver for a window without a screen\n");
  return 0;
}
