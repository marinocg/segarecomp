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

/* What the search for patterns must find, and what it must leave alone. */
static uint8_t scene[W * H * 3];
static void set(int x, int y, uint8_t v) { memset(scene + (y * W + x) * 3, v, 3); }
static void shapes(SvHost *h, SvSettings *s) {
  SDL_Surface *now;
  int x, y, dots = 0, kept = 1;
  memset(scene, 40, sizeof scene);
  for (y = 0; y < H; ++y) {
    for (x = 8; x < 72; ++x) if ((x + (y & 1) * 2) % 4 == 0) set(x, y, 200);   /* one dot in four, staggered */
    for (x = 80; x < 144; ++x) if (x % 4 == 0) set(x, y, 200);                 /* a fence */
    set(160, y, 200);                                                         /* a line */
    set(170 + y % 40, y, 200);                                                /* a slanted line */
    for (x = 224; x < 288; ++x) if (x % 8 < 4) set(x, y, 200);                 /* wide stripes */
  }
  s->video.tv_dots = 100;
  sv_host_apply_settings(h, s);
  sv_host_present(h, scene, W, H, W * 3);
  now = shot(h, "shapes");
  if (now == NULL) return;
  for (y = 4; y < H - 4; ++y) {
    for (x = 16; x < 64; ++x) { const int d = abs((int)at(now, x * 4 + 1, y * 4 + 1)[1] - 80); if (d > dots) dots = d; }
    for (x = 80; x < W; ++x) if (memcmp(at(now, x * 4 + 1, y * 4 + 1), scene + (y * W + x) * 3, 3) != 0) kept = 0;
  }
  CHECK(dots <= 2, "one dot in four becomes its shade");
  CHECK(kept, "a fence, lines, slanted lines and wide stripes stay as they are");
  SDL_DestroySurface(now);
}

/* Letters alternate as patterns do, but over few pixels; and patterns that need more than their own line. */
static void letters(SvHost *h, SvSettings *s) {
  static const char *const m[7] = {"#...#", "##.##", "#.#.#", "#.#.#", "#.#.#", "#...#", "#...#"};
  SDL_Surface *now;
  int x, y, kept = 1, spaced = 0, single = 0, large = 0, tail = 0;
  memset(scene, 40, sizeof scene);
  for (y = 0; y < 7; ++y) for (x = 0; x < 5; ++x) if (m[y][x] == '#') { set(20 + x, 20 + y, 250); set(28 + x, 60 + y, 250); }
  for (y = 40; y < 47; ++y) for (x = 20; x < 27; x += 2) set(x, y, 250);                         /* four strokes */
  for (y = 0; y < H; y += 2) for (x = 80; x < 144; x += 2) set(x, y, 200);                       /* every second pixel of every second line */
  for (x = 160; x < 224; x += 8) set(x, 100, 80);                                                /* a faint dot in eight */
  for (y = 20; y < 60; ++y) for (x = 240; x < 280; x += 2) set(x, y, 250);                       /* large and strong */
  for (x = 0; x < 20; x += 2) for (y = 0; y < 3; ++y) set(170 + x, 140 + x / 3 + y, 250);        /* a thin slanted tail of ten strokes */
  s->video.tv_dots = 100;
  sv_host_apply_settings(h, s);
  sv_host_present(h, scene, W, H, W * 3);
  now = shot(h, "letters");
  if (now == NULL) return;
  for (y = 16; y < 72; ++y) for (x = 12; x < 40; ++x) if (memcmp(at(now, x * 4 + 1, y * 4 + 1), scene + (y * W + x) * 3, 3) != 0) kept = 0;
  for (y = 8; y < H - 8; ++y) for (x = 90; x < 134; ++x) { const int d = abs((int)at(now, x * 4 + 1, y * 4 + 1)[1] - 80); if (d > spaced) spaced = d; }
  for (x = 170; x < 214; ++x) { const int d = abs((int)at(now, x * 4 + 1, 100 * 4 + 1)[1] - 40); if (d > single) single = d; }
  for (y = 24; y < 56; ++y) for (x = 246; x < 274; ++x) { const int d = abs((int)at(now, x * 4 + 1, y * 4 + 1)[1] - 145); if (d > large) large = d; }
  for (x = 4; x < 16; ++x) { const int d = abs((int)at(now, (170 + x) * 4 + 1, (141 + x / 3) * 4 + 1)[1] - 145); if (d > tail) tail = d; }
  CHECK(tail <= 30, "a thin slanted tail blends");
  CHECK(kept, "small letters stay as they are");
  CHECK(spaced <= 2, "dots on every second pixel of every second line become their shade");
  CHECK(single <= 12, "a faint dot in eight nearly vanishes");
  CHECK(large <= 2, "strong stripes over a large area blend");
  SDL_DestroySurface(now);
}

/* ADR 0420: the inspector, driven by the events of a mouse and a keyboard. */
typedef struct Script { int step, x, y; SvInspected seen[8]; int opened[8]; } Script;
static void key(SDL_Scancode sc, SDL_Keymod mod) {
  SDL_Event e;
  SDL_zero(e);
  e.type = SDL_EVENT_KEY_DOWN; e.key.scancode = sc; e.key.mod = mod; e.key.down = true;
  SDL_PushEvent(&e);
  e.type = SDL_EVENT_KEY_UP; e.key.down = false;
  SDL_PushEvent(&e);
}
static void mouse(SvHost *h, int x, int y) {   /* to the middle of a console pixel */
  SDL_Event e;
  SDL_zero(e);
  e.type = SDL_EVENT_MOUSE_MOTION; e.motion.windowID = SDL_GetWindowID(h->window); e.motion.x = (float)x * 4.0f + 1.5f; e.motion.y = (float)y * 4.0f + 1.5f;
  SDL_PushEvent(&e);
}
static int look_around(void *ctx, SvHost *h, int iteration) {
  static const int at_x[6] = {24, 112, 176, 21, 244, 300}, at_y[6] = {100, 100, 143, 23, 40, 200};
  Script *s = (Script *)ctx;
  if (iteration > 0 && s->step < 7) s->seen[s->step - 1] = h->inspect.last;
  if (s->step < 6) mouse(h, at_x[s->step], at_y[s->step]);
  else key(SDL_SCANCODE_F10, SDL_KMOD_NONE);
  ++s->step;
  return s->step > 20;
}
static int one_step(void *ctx, SvHost *h, int iteration) {
  (void)h; (void)iteration;
  ++*(int *)ctx;
  key(SDL_SCANCODE_N, SDL_KMOD_NONE);
  return *(int *)ctx > 20;
}
static int leave(void *ctx, SvHost *h, int iteration) {
  (void)h; (void)iteration;
  ++*(int *)ctx;
  key(SDL_SCANCODE_ESCAPE, SDL_KMOD_NONE);
  return *(int *)ctx > 20;
}
static void inspector(SvHost *h, int television) {   /* `scene` as letters() left it, with the staggered dots beside it */
  SvSample sample;
  Script s;
  int k, x, y, held = 0;
  const uint8_t *px;
  memset(&s, 0, sizeof s);
  if (television) for (y = 80; y < 140; ++y) for (x = 8; x < 60; ++x) set(x, y, (x + (y & 1) * 2) % 4 == 0 ? 200 : 40);
  sv_host_present(h, scene, W, H, W * 3);
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  sv_host_set_loop_hook(h, look_around, &s);
  key(SDL_SCANCODE_F10, SDL_KMOD_NONE);
  sv_host_service(h, &sample);
  CHECK(s.step == 7 && !h->inspect.open && !h->menu_open && sample.menu_was_open && !sample.quit, "F10 holds the game and lets it go again");
  for (k = 0; k < 6; ++k) {
    static const int want[6] = {SV_INSPECT_DOTS, SV_INSPECT_STRIPES, SV_INSPECT_STRIPES, SV_INSPECT_SMALL, SV_INSPECT_STRIPES, SV_INSPECT_NONE};
    px = scene + (s.seen[k].y * W + s.seen[k].x) * 3;
    CHECK(memcmp(s.seen[k].raw, px, 3) == 0 && s.seen[k].x + s.seen[k].y > 0, "the pixel under the mouse is the console's");
    if (television && s.seen[k].what != want[k]) { ++failures; printf("FAIL: pixel %d is judged %d, not %d\n", k, s.seen[k].what, want[k]); }
  }
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);   /* also SDL's mark of an unfinished round, which would put the next key off to the service after */
  if (television) {
    CHECK(abs(s.seen[4].shown[1] - 145) <= 2 && memcmp(s.seen[3].shown, s.seen[3].raw, 3) == 0, "and what the television makes of it is said too");
    sv_host_set_loop_hook(h, NULL, NULL);
    key(SDL_SCANCODE_F10, SDL_KMOD_LSHIFT);
    sv_host_service(h, &sample);
    quiet(h);
    CHECK(h->tv_marks && !h->inspect.open, "Shift+F10 shows the patterns while the game runs");
    { SDL_Surface *now = shot(h, "marks");
      SDL_Surface *whole = sv_host_capture_output(h);
      Uint8 c[4] = {0, 0, 0, 0};
      CHECK(whole != NULL && SDL_ReadSurfacePixel(whole, 260 * 4 + 1, 40 * 4 + 1, &c[0], &c[1], &c[2], &c[3]) && c[3] >= 251, "a screenshot of it is not see-through");
      SDL_DestroySurface(whole);
      if (now != NULL) {
        const uint8_t *green = at(now, 260 * 4 + 1, 40 * 4 + 1), *red = at(now, 21 * 4 + 1, 23 * 4 + 1), *plain = at(now, 300 * 4 + 1, 200 * 4 + 1);
        CHECK(green[1] > green[0] + 60 && red[0] > red[1] + 60 && plain[0] == plain[1], "green blends, red stays, the rest is grey");
        SDL_DestroySurface(now);
      } }
    key(SDL_SCANCODE_F10, SDL_KMOD_LSHIFT);
    sv_host_service(h, &sample);
    CHECK(!h->tv_marks, "and again: off");
  }
  sv_host_set_loop_hook(h, one_step, &held);
  h->settings.bind[SV_SYSTEM_GENESIS].key[0][SV_ACT_BUTTON1] = SDL_SCANCODE_N;
  h->key_held[SDL_SCANCODE_RIGHT] = 1;
  key(SDL_SCANCODE_F10, SDL_KMOD_NONE);
  sv_host_service(h, &sample);
  CHECK(held == 1 && h->inspect.open && (sample.pad[0] & SV_ACTION_BIT(SV_ACT_BUTTON1)) == 0, "N lets the game go on, and is no button of it");
  CHECK((sample.pad[0] & SV_ACTION_BIT(SV_ACT_RIGHT)) != 0, "with the buttons that are held down");
  sv_host_service(h, &sample);
  CHECK(held == 1, "a program that asks several times in one picture is not held in the middle of it");
  sv_host_present(h, scene, W, H, W * 3);
  sv_host_service(h, &sample);
  CHECK(held == 2 && h->inspect.open, "after one picture it is held again");
  sv_host_present(h, scene, W, H, W * 3);
  held = 0;
  sv_host_set_loop_hook(h, leave, &held);
  sv_host_service(h, &sample);
  CHECK(held == 1 && !h->inspect.open && !h->menu_open, "Escape goes on playing and opens no menu");
  sv_host_present(h, scene, W, H, W * 3);
  sv_host_service(h, &sample);
  CHECK(held == 1, "and then nothing holds it");
  h->key_held[SDL_SCANCODE_RIGHT] = 0;
  sv_host_set_loop_hook(h, NULL, NULL);
  quiet(h);
}

/* The page, the looks and F9. */
static void menu(SvHost *h) {
  SvVideoSettings *v = &h->settings.video;
  const SvVideoSettings before = *v;
  const SvPage *p;
  int k, found = 0;
  sv_pages_open_main(h);
  sv_pages_apply(h, (SvMenuEvent){SV_EVENT_ACTIVATE, I_GO_TV, 0});
  p = sv_menu_top(&h->menu);
  CHECK(p != NULL && p->page_id == PAGE_TV && sv_pages_wants_preview(h), "the options have a page with the picture beside it");
  for (k = 0; p != NULL && k < p->count; ++k) found += p->items[k].id == I_TV_PRESET || p->items[k].id == I_TV_WARMTH || p->items[k].id == I_TV_GLOW;
  CHECK(found == 3 && p->count < SV_MENU_MAX_ITEMS, "and all of them fit");
  for (k = 0; k < SV_TV_CUSTOM; ++k) {
    sv_pages_apply(h, (SvMenuEvent){SV_EVENT_CHANGED, I_TV_PRESET, k});
    CHECK((int)sv_tv_preset(v) == k, "every look is recognised as itself");
  }
  sv_pages_apply(h, (SvMenuEvent){SV_EVENT_CHANGED, I_TV_GLOW, 5});
  CHECK(sv_tv_preset(v) == SV_TV_CUSTOM && v->tv_glow == 5, "one change makes it the player's own");
  sv_host_tv_next(h);
  CHECK(!v->tv && v->tv_glow == 5, "F9 after an own mix switches off and keeps it");
  sv_host_tv_next(h);
  CHECK(v->tv && v->tv_glow == 5, "and brings it back");
  sv_tv_preset_apply(v, SV_TV_SHARP);
  for (k = 1; k < SV_TV_CUSTOM; ++k) { sv_host_tv_next(h); CHECK(v->tv && (int)sv_tv_preset(v) == k, "F9 goes through the looks"); }
  sv_host_tv_next(h);
  CHECK(!v->tv, "and then switches off");
  sv_pages_close(h);
  *v = before;
  quiet(h);
}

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
  for (k = 0; k <= 100; k += 50) {
    s.video.tv_softness = s.video.tv_bleed = k;
    sv_host_apply_settings(h, &s);
    now = shot(h, k == 0 ? "sharpest" : k == 50 ? "between" : "softest");
    if (now == NULL) continue;
    CHECK(off(now, 0, 76, 0, H, MIXED_DOTS) <= 2 && off(now, 84, 156, 0, H, MIXED_COLUMNS) <= 2, "the patterns blend at every softness");
    CHECK(darkest(now, 228, 252, 9) > 0.299 * 0x60 + 0.587 * 0x90 + 0.114 * 0xB0 - 1.5, "and no softness makes a halo");
    SDL_DestroySurface(now);
  }
  s.video.tv_softness = s.video.tv_bleed = 0;
  shapes(h, &s);
  letters(h, &s);
  inspector(h, 1);
  sv_host_present(h, picture, W, H, W * 3);
  s.video.tv_dots = 0;
  sv_host_apply_settings(h, &s);
  now = shot(h, "untouched");
  if (now != NULL && plain != NULL) CHECK(same(now, plain), "with nothing to blend and nothing softened the pixels are the console's");
  if (now != NULL) SDL_DestroySurface(now);
  s.video.tv_dots = 100; s.video.tv_colour = 0;
  sv_host_apply_settings(h, &s);
  now = shot(h, "grey");
  if (now != NULL) { const uint8_t *c = at(now, 200 * 4, 9); CHECK(abs(c[0] - c[1]) <= 1 && abs(c[1] - c[2]) <= 1, "without colour the picture is grey"); SDL_DestroySurface(now); }
  s.video.tv_colour = 100; s.video.tv_warmth = 100; s.video.tv_brightness = 80;
  sv_host_apply_settings(h, &s);
  now = shot(h, "warm");
  if (now != NULL) { const uint8_t *c = at(now, 280 * 4, 9); CHECK(c[0] > c[1] && c[1] > c[2] && c[1] == 204, "warmer and darker white"); SDL_DestroySurface(now); }
  s.video.tv_warmth = 0; s.video.tv_brightness = 100;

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
  for (k = SV_TV_SLOTS; k < SV_TV_PHOSPHORS; ++k) {
    int c;
    s.video.tv_phosphors = k; s.video.tv_glow = 100;
    sv_host_apply_settings(h, &s);
    now = shot(h, k == SV_TV_SLOTS ? "slots" : "dots");
    if (now == NULL) continue;
    for (c = 0; c < 3; ++c) CHECK(fabs(light(now, 170, 230, 24, 200, 0x6090B0u, c) - 1.0) < 0.08, "every phosphor pattern and the glow keep the light of an even area");
    SDL_DestroySurface(now);
  }
  s.video.tv_phosphors = SV_TV_STRIPES; s.video.tv_glow = 0;

  s.video.tv_curvature = 0;
  h->tv_split = 1;
  sv_host_apply_settings(h, &s);
  now = shot(h, "split");
  if (now != NULL && plain != NULL) {
    int y, equal = 1;
    for (y = 0; y < H * 4; ++y) equal &= memcmp(at(now, 0, y), at(plain, 0, y), (size_t)(W * 2 - 1) * 3u) == 0;
    CHECK(equal && at(now, W * 2, 9)[0] == 255, "split view: the console's own pixels at the left, then a line");
    CHECK(off(now, 164, 236, 16, 208, 0x6090B0u) > 40, "and the television at the right");
  }
  if (now != NULL) SDL_DestroySurface(now);
  h->tv_split = 0;
  menu(h);
  s.video.tv_softness = 35;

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
  CHECK(h != NULL && sv_host_tv_active(h) && sv_host_settings(h)->video.tv_curvature == 100 && sv_host_settings(h)->video.tv_softness == 35, "kept for the next start");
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
  memset(scene, 70, sizeof scene);
  inspector(h, 0);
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
