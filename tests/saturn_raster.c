// Draws pseudorandom VDP1 command lists: every part, texture format, transparency and end code
// rule, colour operation, clipping mode and flip, on both kinds of frame buffer, with corners far
// outside the screen. The digests are of our own output for lists on which it was compared, pixel
// by pixel, with a separate emulator process (Mednafen 1.29.0, neither shipped nor linked). With a
// folder as argument each list is written there, for such a comparison: the memory, the buffer
// before, TVMR in two of 16 bytes, and the buffer after.
#include "video.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sat_video v;
static uint8_t memory[sizeof v.v1], before[sizeof v.fb[0]];
static uint32_t seed;

static uint32_t next(uint32_t below) {
  seed = seed * 1664525u + 1013904223u;
  return (seed >> 8) % below;
}
static int between(int low, int high) { return low + (int)next((uint32_t)(high - low + 1)); }

static unsigned at;
static void put(unsigned offset, unsigned value) {
  memory[at + offset] = (uint8_t)(value >> 8);
  memory[at + offset + 1] = (uint8_t)value;
}
static void command(unsigned control, const int corners[8]) {
  memset(memory + at, 0, 32);
  put(0, control);
  for (unsigned i = 0; i < 8 && corners; ++i)
    put(12 + 2 * i, (unsigned)corners[i] & 65535);
}

static void list(unsigned number) {
  seed = number * 7919u + 17u;
  for (unsigned i = 0; i < sizeof memory; ++i)
    memory[i] = (uint8_t)next(256);
  for (unsigned i = 0; i < sizeof before; ++i)
    before[i] = number % 3 ? 0 : (uint8_t)next(256);
  at = 0;
  command(9, (int[8]){0, 0, 0, 0, number & 1 ? 351 : 319, number & 2 ? 223 : 150, 0, 0});
  at += 32;
  command(8, (int[8]){between(0, 100), between(0, 80), 0, 0, between(100, 350), between(80, 223), 0, 0});
  at += 32;
  command(10, (int[8]){between(-40, 170), between(-30, 120), 0, 0, 0, 0, 0, 0});
  at += 32;
  for (unsigned i = 0; i < 60; ++i) {
    static const unsigned zooms[] = {0, 5, 6, 7, 9, 10, 11, 13, 14, 15};
    const unsigned part = next(8), wide = !(number & 1) && next(2);
    int corners[8];
    for (unsigned k = 0; k < 8; ++k)
      corners[k] = wide ? between(-900, 900) : between(-60, number & 1 ? 120 : 300);
    command(part | (part == 1 ? zooms[next(10)] << 8 : 0) | (part < 4 ? next(4) << 4 : 0), corners);
    unsigned mode = next(8) | next(6) << 3 | next(4) << 6 | next(2) << 11 | next(2) << 12;
    mode |= next(3) ? 0 : 0x100;
    mode |= next(2) ? 0 : 0x400 | next(2) << 9;
    if (!next(9))
      mode = (mode & ~7u) | 0x8000;
    put(4, mode);
    put(6, next(65536));
    put(8, 0x400 + 2 * next(0x7000));
    put(10, (1 + next(8)) << 8 | (1 + next(60)));
    put(28, 0x400 + next(0xf000));
    at += 32;
  }
  command(0x8000, NULL);
}

int main(int argc, char **argv) {
  static const uint64_t digests[] = {
      UINT64_C(0x0933efa31f95db47), UINT64_C(0x6f6218b0009c9bc0),
      UINT64_C(0x66c989b1d123e9a2), UINT64_C(0x0bcc1a0ed94c7a34),
      UINT64_C(0xdc0a932b0bfdf845), UINT64_C(0x69ab040f7fd38d54),
      UINT64_C(0xa0d246819240469a), UINT64_C(0xe5b81fadb2c3ea20),
      UINT64_C(0xaf23d56b298a7a81), UINT64_C(0xe79f9721a65b2ed8),
      UINT64_C(0x851dffb1dc3fd808), UINT64_C(0xa3a6820b7503d560),
      UINT64_C(0xc6df8c26ea33f493), UINT64_C(0x715439685a5bc3eb),
      UINT64_C(0xd1728fb0f3cce8ee), UINT64_C(0x567971b6f4759771),
      UINT64_C(0xbf8c4c0232acf50e), UINT64_C(0xa014e60b5a271d02),
      UINT64_C(0x00ef58202dfded23), UINT64_C(0xb547281b70f81cae),
      UINT64_C(0x506ec1dbe5906272), UINT64_C(0x8f2ca76ac7c342bb),
      UINT64_C(0x8e024b06bf550f84), UINT64_C(0x48cfcfa108c20f50),
  };
  for (unsigned n = 0; n < sizeof digests / sizeof *digests; ++n) {
    list(n);
    sat_video_init(&v, 0);
    v.edge = UINT64_MAX;
    memcpy(v.v1, memory, sizeof memory);
    v.tvmr = n % 4 == 3;
    uint32_t start = 1;
    assert(sat_video_bus(&v, 0, SAT_PTMR, 2, 1, &start) == SH2_OK);
    memcpy(v.fb[1], before, sizeof before);
    while (v.done)
      assert(sat_video_edge(&v) == SH2_OK);
    assert(v.drawn);
    uint64_t digest = 14695981039346656037u;
    for (unsigned i = 0; i < sizeof v.fb[1]; ++i)
      digest = (digest ^ v.fb[1][i]) * 1099511628211u;
    if (argc > 1) {
      char name[512];
      snprintf(name, sizeof name, "%s/list%u", argv[1], n);
      FILE *f = fopen(name, "wb");
      const uint8_t mode[16] = {0, (uint8_t)v.tvmr};
      assert(f && fwrite(memory, 1, sizeof memory, f) && fwrite(before, 1, sizeof before, f));
      assert(fwrite(mode, 1, 16, f) && fwrite(v.fb[1], 1, sizeof v.fb[1], f) && !fclose(f));
      printf("UINT64_C(0x%016llx),\n", (unsigned long long)digest);
    } else
      assert(digest == digests[n]);
  }
  return 0;
}
