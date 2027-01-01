// The authored program of dreamcast_native_test.py on the machine: what it counted, what a display list draws, and how it stops.
#include "machine.h"
#include <stdio.h>
#include <stdlib.h>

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

static uint8_t program[65536], header[0x8000];
static uint32_t picture[640 * 480];

int main(int argc, char **argv) {
  FILE *f = argc == 2 ? fopen(argv[1], "rb") : NULL;
  CHECK(f);
  const size_t size = fread(program, 1, sizeof program, f);
  fclose(f);
  static dc_disc disc;
  disc.read = no_disc;
  CHECK(!dc_start(program, size - 4, header, &disc));
  CHECK(dc_start(program, size, header, &disc));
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
  // The stand-in for the usual sound driver, and only for that one.
  CHECK(!sh4_bus_read(0x808000f8u, 4));
  memcpy(dc_sound_ram + 0x82, "manatee.drv", 11);
  sh4_bus_write(0x808000c8u, 0x12400, 4);
  CHECK(dc_run_field().why == SH4_OK && sh4_bus_read(0x808000f8u, 4) == 0x43455845u && sh4_bus_read(0x80812418u, 4) > 0);

  // A call of an address without code stops, and says where.
  sh4_bus_write(0x8c02000cu, 0, 4);
  dc_stop stop = dc_run_field();
  CHECK(stop.why == SH4_MISSING && stop.detail == 0x8c030000u);
  // So does a program that changed itself.
  CHECK(dc_start(program, size, header, &disc));
  sh4_bus_write(0x8c02000cu, 1, 4);
  CHECK(dc_run_field().why == SH4_OK);
  sh4_bus_write(0x8c010000u, 0x0009, 2);
  stop = dc_run_field();
  CHECK(stop.why == SH4_CHANGED);
  return 0;
}
