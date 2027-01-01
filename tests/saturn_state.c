// Save states (ADR 0393): exact, bound to one program, free of host addresses, and safe to load
// when they are not.
#include "cd.h"
#include "state.h"
#include "synth.h"
#include "video.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  sat_machine board;
  sat_cd cd;
  sat_video video;
  sat_synth synth;
} console;

static uint8_t disc[40 * 2048], rom[SAT_ROM_SIZE];
static uint32_t seed = 1;
static uint32_t next(void) { return seed = seed * 1664525u + 1013904223u, seed >> 8; }

static sh2_stop bus(void *ctx, uint32_t a, unsigned w, int write, uint32_t *x) {
  return sat_bus(ctx, a, w, write, x);
}

static console *made(void) {
  static const sat_vector v[] = {{1, 0x20000000, 0x06100000, SAT_LOW, 0, 0, 0},
                                 {1, 0x20000000, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  console *c = calloc(1, sizeof *c);
  assert(c && sat_init(&c->board, v, SAT_HZ) == SH2_OK);
  sat_cd_power(&c->cd);
  c->cd.disc = disc;
  c->cd.sectors = 40;
  c->cd.fad = 150;
  sat_video_init(&c->video, 0);
  sat_synth_init(&c->synth);
  c->board.cd = &c->cd;
  c->board.video = &c->video;
  c->board.synth = &c->synth;
  c->board.rom = rom;
  c->board.chip[0].cpu.bus = bus;
  return c;
}

static void played(console *c) {
  for (unsigned i = 0; i < SAT_SIZE; ++i)
    c->board.low[i] = (uint8_t)(i & 4096 ? next() : i >> 9),
    c->board.high[i] = (uint8_t)(next() & 3);
  for (unsigned i = 0; i < sizeof c->board.sound_ram; ++i)
    c->board.sound_ram[i] = (uint8_t)next();
  for (unsigned i = 0; i < sizeof c->video.v2; ++i)
    c->video.v1[i] = (uint8_t)next(), c->video.v2[i] = (uint8_t)(next() & 1);
  c->board.now = 123456789;
  c->board.chip[1].cpu.r[5] = 77;
  c->cd.partitions[2].count = 3;
  c->cd.partitions[2].slot[1] = 9;
  c->cd.data_port.length = 512;
  c->cd.buffered = &c->cd.data_port;
  c->cd.consumed = 6;
  c->synth.fx.echo[5] = 0x1234;
  c->synth.voice[7].level = 99;
  c->synth.count = 12;
}

// The checksum as the format defines it, so that damage gets past it.
static uint64_t mix(const uint8_t *p, size_t n) {
  uint64_t h = 0x9e3779b97f4a7c15u ^ n;
  for (; n >= 8; p += 8, n -= 8) {
    uint64_t w;
    memcpy(&w, p, 8);
    h = (h ^ w) * 0xff51afd7ed558ccdu;
    h ^= h >> 32;
  }
  for (; n; ++p, --n)
    h = (h ^ *p) * 0xff51afd7ed558ccdu;
  return h ^ h >> 29;
}
static void sign(uint8_t *data, size_t size) {
  const uint64_t sum = mix(data, 88) ^ mix(data + 96, size - 96);
  for (unsigned i = 0; i < 8; ++i)
    data[88 + i] = (uint8_t)(sum >> (8 * i));
}

int main(void) {
  static const uint8_t program[32] = {1, 2, 3}, other[32] = {1, 2, 4};
  console *one = made(), *two = made();
  played(one);
  one->video.frame[3][3] = 42;
  uint8_t picture[8 * 4 * 2];
  memset(picture, 0x5a, sizeof picture);

  uint8_t *a, *b, *c;
  uint32_t size_a, size_b, size_c;
  assert(!sat_state_save(&one->board, program, 8, 4, picture, &a, &size_a));
  sat_state_info info;
  assert(!sat_state_read(a, size_a, &info) && info.tick == 123456789 && info.width == 8 &&
         info.height == 4 && !memcmp(info.picture, picture, sizeof picture));

  // Another console, elsewhere in memory, becomes the same one and keeps its own links and screen.
  two->video.frame[3][3] = 7;
  two->video.defer = 1;
  two->video.noted = 5;
  assert(!sat_state_load(&two->board, program, a, size_a, 0) && two->board.now == 0);
  assert(!sat_state_load(&two->board, program, a, size_a, 1));
  assert(two->board.cd == &two->cd && two->board.video == &two->video &&
         two->board.synth == &two->synth && two->board.rom == rom &&
         two->board.chip[1].board == &two->board &&
         two->board.chip[0].cpu.ctx == &two->board.chip[0] && two->board.chip[0].cpu.bus == bus &&
         two->cd.disc == disc);
  assert(two->cd.buffered == &two->cd.data_port && two->video.frame[3][3] == 7 &&
         two->video.defer && !two->video.noted && !two->synth.count);
  assert(!memcmp(two->board.low, one->board.low, SAT_SIZE) &&
         !memcmp(two->video.v1, one->video.v1, sizeof one->video.v1) &&
         two->board.chip[1].cpu.r[5] == 77 && two->synth.fx.echo[5] == 0x1234);
  // Two consoles at different addresses in the same state give the same bytes: no address is in
  // them.
  one->synth.count = 0;
  assert(!sat_state_save(&one->board, program, 0, 0, NULL, &b, &size_b));
  assert(!sat_state_save(&two->board, program, 0, 0, NULL, &c, &size_c));
  assert(size_b == size_c && !memcmp(b, c, size_b));
  free(c);

  // With the Extended RAM Cartridge its memory belongs to the state.
  static uint8_t memory[2][SAT_EXPANSION_SIZE];
  one->board.expansion = memory[0];
  memory[0][5] = 1, memory[0][SAT_EXPANSION_SIZE - 1] = 2;
  assert(!sat_state_save(&one->board, program, 0, 0, NULL, &c, &size_c));
  assert(sat_state_load(&two->board, program, c, size_c, 1));
  two->board.expansion = memory[1];
  assert(!sat_state_load(&two->board, program, c, size_c, 1));
  assert(two->board.expansion == memory[1] && !memcmp(memory[0], memory[1], SAT_EXPANSION_SIZE));
  assert(sat_state_load(&two->board, program, b, size_b, 1));
  one->board.expansion = two->board.expansion = NULL;
  free(c);

  // Refusals leave the machine alone.
  assert(sat_state_load(&two->board, other, b, size_b, 1));
  for (unsigned i = 0; i < 300; ++i) {
    const uint32_t at = i < 96 ? i : next() % size_b;
    const uint8_t was = b[at];
    b[at] ^= (uint8_t)(1u << (next() & 7));
    assert(sat_state_load(&two->board, program, b, size_b, 1));
    // The same damage under a valid checksum either is refused or loads something in range.
    uint8_t *forged = malloc(size_b);
    assert(forged);
    memcpy(forged, b, size_b);
    sign(forged, size_b);
    console *third = made();
    const char *why = sat_state_load(&third->board, program, forged, size_b, 1);
    if (why)
      assert(third->board.now == 0);
    else {
      assert(third->board.chip[0].board == &third->board && third->cd.disc == disc);
      sat_synth_run(&third->synth, &third->board, third->synth.sample + 50);
    }
    free(third);
    free(forged);
    b[at] = was;
  }
  for (uint32_t cut = 0; cut < size_b; cut += 1 + size_b / 97)
    assert(sat_state_load(&two->board, program, b, cut, 1));

  // Values out of range are refused though everything else is in order.
  one->cd.partitions[1].slot[0] = SAT_DEPTH;
  free(b);
  assert(!sat_state_save(&one->board, program, 0, 0, NULL, &b, &size_b));
  assert(sat_state_load(&two->board, program, b, size_b, 1));
  free(a), free(b), free(one), free(two);
  return 0;
}
