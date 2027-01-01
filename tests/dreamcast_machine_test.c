// The authored program of dreamcast_native_test.py on the machine: what it counted, what a display list draws, and how it stops.
#include "machine.h"
#include "scene.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

static int no_disc(void *context, uint32_t at, uint32_t count, uint8_t *out) {
  (void)context, (void)at, (void)count, (void)out;
  return 0;
}
static uint32_t word(uint32_t at) { return sh4_bus_read(0x8c020000u + at, 4); }
static void pvr(uint32_t offset, uint32_t v) { sh4_bus_write(0xa05f8000u + offset, v, 4); }
static void send(const uint32_t *w) { for (unsigned k = 0; k < 8; ++k) sh4_bus_write(0x10000000u + 4 * k, w[k], 4); }
static void corner(float x, float y, uint32_t colour, int last) {
  const uint32_t w[8] = {last ? 0xf0000000u : 0xe0000000u, sh4_u(x), sh4_u(y), sh4_u(1.0f), 0, 0, colour, 0};
  send(w);
}
static void rectangle(uint32_t list, uint32_t tsp, float x0, float y0, float x1, float y1, uint32_t colour) {
  const uint32_t head[8] = {0x80000000u | list << 24, 0xe0000000u, tsp, 0, 0, 0, 0, 0};  // always passes the depth test
  send(head);
  corner(x0, y0, colour, 0), corner(x1, y0, colour, 0), corner(x0, y1, colour, 0), corner(x1, y1, colour, 1);
}

static void sound(uint32_t offset, uint32_t v) { sh4_bus_write(0xa0700000u + offset, v, 4); }
static void sound_word(uint32_t at, uint32_t v) { sh4_bus_write(0xa0800000u + at, v, 4); }
static uint32_t driver_word(uint32_t at) { return sh4_bus_read(0xa0800000u + at, 4); }
// A voice without an effect, filter or envelope: samples from `start` up to `end`, at `pitch`.
static void voice(unsigned n, uint32_t mode, uint32_t start, uint32_t end, uint32_t pitch, uint32_t pan, uint32_t tone) {
  const uint32_t at = 0x80u * n;
  sound(at + 4, start & 0xffffu), sound(at + 8, 0), sound(at + 12, end), sound(at + 16, 31), sound(at + 20, 15u << 10 | 31), sound(at + 24, pitch), sound(at + 28, 0), sound(at + 32, 0);
  sound(at + 36, 0xf00u | pan), sound(at + 40, tone | 0x20u), sound(at, 0xc000u | mode | start >> 16);
}
static int close_to(int a, int b, int by) { return a - b <= by && b - a <= by; }

static uint8_t program[65536], header[0x8000], driver[65536];
static uint32_t picture[640 * 480];

int main(int argc, char **argv) {
  FILE *f = argc == 3 ? fopen(argv[1], "rb") : NULL;
  CHECK(f);
  const size_t size = fread(program, 1, sizeof program, f);
  fclose(f);
  CHECK((f = fopen(argv[2], "rb")) != NULL);
  CHECK(fread(driver, 1, sizeof driver, f) == arm7_image.offset + arm7_image.size);
  fclose(f);
  const uint8_t *code = driver + arm7_image.offset;
  static dc_disc disc;
  disc.read = no_disc;
  CHECK(!dc_start(program, size - 4, header, code, &disc) && !dc_start(program, size, header, NULL, &disc));
  CHECK(dc_start(program, size, header, code, &disc));
  sh4_bus_write(0x8c02000cu, 1, 4);

  CHECK(dc_run_field().why == SH4_OK);
  CHECK(word(4) == 9);   // the third case of the switch
  CHECK(word(8) == 42);  // the copied routine
  CHECK(word(16) == 0x37);  // the changed constant
  const uint32_t once = word(0);
  CHECK(once > 1000);
  CHECK(dc_run_field().why == SH4_OK && word(0) > once);

  unsigned wide = 0, high = 0;
  CHECK(!dc_picture(picture, sizeof picture / sizeof *picture, &wide, &high));  // off until it is switched on
  // A green background, a red rectangle, and half-transparent blue over its right part.
  pvr(0x20, 0x100000u), pvr(0x8c, 1u << 24), pvr(0x128, 0x100000u), pvr(0x13c, 14u << 16 | 19u);
  const uint32_t plain[3] = {0xe0000000u, 0x20000000u, 0};
  for (unsigned k = 0; k < 3; ++k) sh4_bus_write(0xa5100000u + 4 * k, plain[k], 4);
  for (unsigned k = 0; k < 3; ++k) sh4_bus_write(0xa5100000u + 12 + 16 * k + 12, 0xff00ff00u, 4);
  pvr(0x48, 1), pvr(0x4c, 160), pvr(0x60, 0x200000u), pvr(0x68, 639u << 16), pvr(0x6c, 479u << 16), pvr(0xf4, 0x400u);
  pvr(0x144, 0x80000000u);
  const uint32_t end[8] = {0};
  rectangle(0, 0x20000000u, 100, 100, 300, 200, 0xffff0000u), send(end);
  rectangle(2, 0x94000000u | 1u << 20, 200, 100, 400, 200, 0x800000ffu), send(end);
  pvr(0x14, 1);
  pvr(0x50, 0x200000u), pvr(0x5c, 1u << 20 | 479u << 10 | 319u), pvr(0xe8, 0), pvr(0x44, 5);
  CHECK(dc_run_field().why == SH4_OK);
  CHECK(dc_picture(picture, sizeof picture / sizeof *picture, &wide, &high) && wide == 640 && high == 480);
  CHECK(dc_statistics.renders == 1 && dc_statistics.polygons == 2);
  const uint32_t ground = picture[50 * 640 + 50], red = picture[150 * 640 + 150], mixed = picture[150 * 640 + 250], blue = picture[150 * 640 + 350];
  CHECK((ground >> 8 & 255u) > 240 && !(ground & 0xf800f8u));
  CHECK((red >> 16 & 255u) > 240 && !(red & 0xfcf8u));
  CHECK((mixed >> 16 & 255u) > 110 && (mixed >> 16 & 255u) < 140 && (mixed & 255u) > 110 && (mixed & 255u) < 140);
  CHECK((blue >> 8 & 255u) > 110 && (blue & 255u) > 110 && !(blue >> 19 & 31u));
  CHECK(sh4_bus_read(0xa05f6900u, 4) & 1u << DC_LIST_OPAQUE);
  // The render is there as data too, until something else is written over its picture.
  dc_part part;
  const dc_scene *scene = dc_scene_shown(&part);
  CHECK(scene && part.width == 640 && part.height == 480 && part.step == 1 && !part.line && scene->polygon_count == 2);
  sh4_bus_write(0xa5200000u, 0, 2);
  CHECK(!dc_scene_shown(&part));

  // A list that ends before it began is reported all the same.
  CHECK(!(sh4_bus_read(0xa05f6900u, 4) & 1u << DC_LIST_TRANSLUCENT_MODIFIER));
  const uint32_t nothing[8] = {3u << 24};
  send(nothing);
  CHECK(dc_run_field().why == SH4_OK && sh4_bus_read(0xa05f6900u, 4) & 1u << DC_LIST_TRANSLUCENT_MODIFIER);
  // A store queue goes where the register says, or where the translation table says once that is on.
  sh4_bus_write(0xff000038u, 0x0c, 4);
  sh4_bus_write(0xe0040000u, 0x1234, 4);
  sh4_prefetch(0xe0040000u);
  CHECK(sh4_bus_read(0x8c040000u, 4) == 0x1234);
  sh4_bus_write(0xff000010u, 1, 4);
  sh4_bus_write(0xf6000300u, 0xe0000100u, 4);
  sh4_bus_write(0xf7000300u, 0x0c1001beu, 4);  // a megabyte
  CHECK(sh4_bus_read(0xf6000300u, 4) == 0xe0000300u);
  sh4_bus_write(0xe0040000u, 0x5678, 4);
  sh4_prefetch(0xe0040000u);
  CHECK(sh4_bus_read(0x8c140000u, 4) == 0x5678 && sh4_bus_read(0x8c040000u, 4) == 0x1234);

  // --- Sound: the chip alone first, its processor held.
  for (unsigned k = 0; k < 16; ++k) sound_word(0x10000u + 4 * k, k < 8 ? 0x20002000u : 0xe000e000u);  // 16 samples up, 16 down
  sound(0x2800, 15);
  dc_audio_count = 0;
  voice(0, 0x200, 0x10000, 32, 0, 0, 0);
  CHECK(dc_run_field().why == SH4_OK && dc_audio_count >= 734 && dc_audio_count <= 736);
  for (unsigned k = 0; k < 700; ++k) CHECK(close_to(dc_audio[k][0], k % 32 < 16 ? 8128 : -8128, 2) && dc_audio[k][1] == dc_audio[k][0]);
  voice(1, 0, 0x10000, 32, 0xf << 11, 0x1f, 0);  // once, an octave lower, only to the left
  dc_audio_count = 0;
  CHECK(dc_run_field().why == SH4_OK);
  CHECK(close_to(dc_audio[4][0] - dc_audio[4][1], 8128, 2) && close_to(dc_audio[40][0] - dc_audio[40][1], -8128, 2) && dc_audio[640][0] == dc_audio[640][1]);
  sound(0x280c, 1u << 8);
  CHECK(sh4_bus_read(0xa0702810u, 4) >> 15 == 1 && !(sh4_bus_read(0xa0702810u, 4) >> 15));  // its end was passed; said once
  sound(0x80, 1);
  sound(0, 0x8200u | 1u);  // the key is released at the fastest rate: silence
  dc_audio_count = 0;
  CHECK(dc_run_field().why == SH4_OK && !dc_audio[600][0] && !dc_audio[600][1]);

  // Compressed samples: 7 and -7 from a step of 127, then the larger step.
  sound_word(0x11000, 0x000000f7u);
  voice(2, 0x100, 0x11000, 2000, 0, 0, 0);
  dc_audio_count = 0;
  CHECK(dc_run_field().why == SH4_OK && close_to(dc_audio[0][0], 238, 3) && close_to(dc_audio[1][0], 238 - 570, 4));
  sound(0x100, 0x8100u | 1u);
  // 6 dB down by the level, and as much again for the far side.
  voice(3, 0x200, 0x10000, 32, 0, 2, 16 << 8);
  dc_audio_count = 0;
  CHECK(dc_run_field().why == SH4_OK && close_to(abs(dc_audio[700][0]), 2032, 40) && close_to(abs(dc_audio[700][1]), 4064, 40));
  sound(0x180, 0x8200u | 1u);

  // The effect processor: the input goes to output 0, and through the delay memory, four samples later, to output 1.
  static const uint16_t steps[8][4] = {{0, 0xb000, 2, 0}, {0, 0, 0x5002, 0}, {0, 0, 2, 0}, {0, 0, 0x2002, 1 << 9}, {0, 0xa040, 2, 0}, {0, 0, 0x1102, 0}};
  for (unsigned k = 0; k < 8; ++k) {
    sound(0x3000u + 4 * k, 0x7ff8);
    for (unsigned w = 0; w < 4; ++w) sound(0x3400u + 16 * k + 4 * w, steps[k][w]);
  }
  sound(0x2804, 0x100), sound(0x3200, 0), sound(0x3204, 4);
  sound(0x2000, 0xf1f), sound(0x2004, 0xf0f);
  for (unsigned k = 0; k < 1000; ++k) {  // a slope, so that the delay shows
    const uint32_t at = 0x12000u + 4 * k;
    sound_word(at, (uint32_t)(8 * k) | (uint32_t)(8 * k + 4) << 16);
  }
  voice(4, 0, 0x12000, 2000, 0, 0, 0);
  sound(0x224, 0), sound(0x220, 0xf0);
  dc_audio_count = 0;
  CHECK(dc_run_field().why == SH4_OK);
  for (unsigned k = 220; k < 700; k += 40) CHECK(close_to(dc_audio[k][0], (int)(4 * k), 40) && close_to(dc_audio[k][0] - dc_audio[k][1], 16, 3));
  sound(0x200, 0x8000u | 1u), sound(0x220, 0);

  // Its processor: the authored driver keys the first voice and counts; a timer interrupts it, and it interrupts the SH-4.
  voice(0, 0x200, 0x10000, 32, 0, 0, 0), sound(0, 0x8201);
  CHECK(!driver_word(0x20000) && !(sh4_bus_read(0xa05f6904u, 4) & 2u));
  CHECK(dc_run_field().why == SH4_OK && !driver_word(0x20000));
  for (uint32_t k = 0; k < arm7_image.size; k += 4) {
    uint32_t w;
    memcpy(&w, code + k, 4);
    sound_word(k, w);
  }
  sound(0x2c00, 0);
  dc_audio_count = 0;
  CHECK(dc_run_field().why == SH4_OK);
  CHECK(driver_word(0x20000) > 5000 && driver_word(0x20004) == 3 && driver_word(0x20008) == 4);  // at once, for the timer had run over before, and after 64, 320 and 576 samples
  CHECK(close_to(abs(dc_audio[700][0]), 8128, 2));
  CHECK(sh4_bus_read(0xa05f6904u, 4) & 2u);
  sound(0x28bc, 0x20);
  CHECK(!(sh4_bus_read(0xa05f6904u, 4) & 2u));
  sound_word(0xa4, 0xe2844002u);  // its loop is changed
  dc_stop broken = dc_run_field();
  CHECK(broken.why == SH4_CHANGED && broken.sound && broken.detail == 0xa4);
  CHECK(dc_start(program, size, header, code, &disc));
  sh4_bus_write(0x8c02000cu, 1, 4);
  sound(0x2c00, 0);  // nothing was loaded
  broken = dc_run_field();
  CHECK(broken.why == SH4_CHANGED && broken.sound && !broken.detail);
  CHECK(dc_start(program, size, header, code, &disc));
  sh4_bus_write(0x8c02000cu, 1, 4);
  CHECK(dc_run_field().why == SH4_OK);

  // Switched on again, the machine is as it was the first time: nothing of what it did is left.
  static uint8_t first[DC_VRAM_BYTES];
  uint32_t counted = 0;
  for (unsigned again = 0; again < 2; ++again) {
    CHECK(dc_start(program, size, header, code, &disc) && !dc_scene_shown(&part));
    sh4_bus_write(0x8c02000cu, 1, 4);
    sound_word(0x10000, 0x20002000u), sound(0x2800, 15), voice(1, 0x200, 0x10000, 2, 0, 0, 0);
    dc_audio_count = 0;
    CHECK(dc_run_field().why == SH4_OK && dc_run_field().why == SH4_OK);
    if (again) CHECK(word(0) == counted && !memcmp(first, dc_vram, sizeof first) && !dc_pvr[0x44 / 4]);
    counted = word(0);
    memcpy(first, dc_vram, sizeof first);
    sh4_bus_write(0xa5100000u, 0x1234, 4), pvr(0x44, 5), sound(0x2804, 0x100);  // must not last
  }
  CHECK(dc_start(program, size, header, code, &disc));
  sh4_bus_write(0x8c02000cu, 1, 4);
  CHECK(dc_run_field().why == SH4_OK);

  // A call of an address without code stops, and says where.
  sh4_bus_write(0x8c02000cu, 0, 4);
  dc_stop stop = dc_run_field();
  CHECK(stop.why == SH4_MISSING && stop.detail == 0x8c030000u);
  // So does a program that changed itself.
  CHECK(dc_start(program, size, header, code, &disc));
  sh4_bus_write(0x8c02000cu, 1, 4);
  CHECK(dc_run_field().why == SH4_OK);
  sh4_bus_write(0x8c010000u, 0x0009, 2);
  stop = dc_run_field();
  CHECK(stop.why == SH4_CHANGED);
  return 0;
}
