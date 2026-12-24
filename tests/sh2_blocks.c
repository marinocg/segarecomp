// MPL-2.0. Blocks against single instructions (ADR 0396): the same random program, state, memory
// and cache in two machines that differ only in whether a burst may run blocks. After every
// burst everything must be equal: registers, cycles, waits, memory, tags, lines and their order.
#include "segarecomp/codegen/c11/runtime/sh2_runtime.h"
#include <assert.h>
#include <stdio.h>

extern const unsigned char program[8192];
int32_t sh2_side = 40; // comparisons the program marks read a register that much further out
enum { CODE = 0x06004000, SIZE = 65536 };
typedef struct {
  sh2_state s;
  sh2_cache cache;
  uint8_t ram[SIZE];
  unsigned wait;
  unsigned long fetches;
} machine;
static machine one, many;
static const uint8_t waits[4] = {1, 0, 2, 3};

static uint64_t seed = 0x2545f4914f6cdd1du;
static uint32_t next(void) {
  seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17;
  return (uint32_t)(seed >> 32);
}

// Every address below 0x40000000 is memory, but for one megabyte in sixteen that refuses.
static uint8_t *at(machine *m, uint32_t a, unsigned width) {
  return a >= 0x40000000u || (a & (width - 1)) || (a >> 20 & 15) == 5 ? NULL : m->ram + (a & (SIZE - 1));
}
static uint8_t *line_of(machine *m, uint32_t a, int fill) {
  sh2_cache *k = &m->cache;
  int way = sh2_way(k, a);
  if (way < 0) {
    if (!fill)
      return NULL;
    const unsigned set = a >> 4 & 63, lru = k->lru[set];
    way = k->ccr & 8              ? (lru & 1 ? 2 : 3)
          : (lru & 0x38) == 0x38  ? 0
          : (lru & 0x26) == 6     ? 1
          : (lru & 0x15) == 1     ? 2
                                  : 3;
    k->tags[way][set] = (a & 0x1ffffc00u) | 4;
    memcpy(k->bytes + way * 1024 + set * 16, m->ram + (a & (SIZE - 16)), 16);
  }
  sh2_touch(k, a, way);
  return k->bytes + way * 1024 + (a & 1023);
}
static uint32_t get(const uint8_t *p, unsigned width) {
  uint32_t v = 0;
  for (unsigned i = 0; i < width; ++i)
    v = v << 8 | p[i];
  return v;
}
static sh2_stop bus(void *ctx, uint32_t a, unsigned width, int write, uint32_t *v) {
  machine *m = ctx;
  uint8_t *p = at(m, a, width);
  if (!p)
    return SH2_BUS_ERROR;
  uint8_t *line = a < 0x20000000u ? line_of(m, a, !write) : NULL;
  for (unsigned i = 0; write && i < width; ++i) {
    p[i] = (uint8_t)(*v >> 8 * (width - 1 - i));
    if (line)
      line[i] = p[i];
  }
  if (!write)
    *v = get(line ? line : p, width);
  m->wait = waits[a >> 25 & 3];
  return SH2_OK;
}
static int matches(void *ctx, uint32_t image, uint32_t pc, uint16_t word) {
  machine *m = ctx;
  (void)image;
  ++m->fetches;
  uint8_t *p = at(m, pc, 2);
  return p && get(pc < 0x20000000u ? line_of(m, pc, 1) : p, 2) == word;
}
static sh2_stop pair(void *ctx, uint32_t a, uint32_t b, unsigned width, uint32_t *x, uint32_t *y) {
  if (!at(ctx, a, width) || !at(ctx, b, width))
    return SH2_PAIR_UNAVAILABLE;
  (void)bus(ctx, a, width, 0, x);
  return bus(ctx, b, width, 0, y);
}
static sh2_stop update(void *ctx, uint32_t a, uint8_t keep, uint8_t flip, int locked, uint8_t *old) {
  uint32_t v = 0;
  (void)locked;
  if (bus(ctx, a, 1, 0, &v) != SH2_OK)
    return SH2_UPDATE_UNAVAILABLE;
  *old = (uint8_t)v;
  v = (v & keep) ^ flip;
  return bus(ctx, a, 1, 1, &v);
}

static uint32_t number(void) {
  const uint32_t r = next();
  switch (r & 7) {
  case 0:
    return next() >> (next() & 31);
  case 1: // in the program
    return CODE + (next() & 0x1ffe);
  case 2:
    return 0x26000000u + (next() & 0xfffc);
  case 3: // refused
    return 0x05500000u + (next() & 0xffc);
  default:
    return (r & 8 ? 0x06000000u : 0x00200000u) + (next() & 0xfffc);
  }
}
static void again(int fresh) {
  if (fresh) {
    memset(&one.cache, 0, sizeof one.cache);
    one.cache.ccr = next() & 1 ? 9 : 1;
    for (unsigned i = 0; i < SIZE; ++i)
      one.ram[i] = (uint8_t)(next() & (i & 4 ? 255 : 15));
    memcpy(one.ram + (CODE & (SIZE - 1)), program, sizeof program);
  }
  sh2_state s = {0};
  for (unsigned i = 0; i < 16; ++i)
    s.r[i] = number();
  s.gbr = number() & ~3u, s.pr = CODE + (next() & 0x1ffe), s.mach = next(), s.macl = next();
  s.sr = next() & 0x3f3;
  s.pc = CODE + (next() & 0x1ffe);
  s.image = 2, s.dynamic_base = CODE;
  s.cycles = one.s.cycles;
  s.bus = bus, s.matches = matches, s.read_pair = pair, s.update_byte = update;
  one.s = s;
  const unsigned long fetches = many.fetches;
  many = one;
  many.fetches = fetches;
  one.s.ctx = &one, many.s.ctx = &many;
}

int main(void) {
  unsigned long done = 0;
  for (unsigned round = 0; round < 400000; ++round) {
    if (!(round % 2000) || !(next() % 12))
      again(!(round % 2000));
    const uint64_t start = one.s.cycles;
    sh2_span a = {.until = start + 1 + next() % (next() & 1 ? 12 : 300),
                  .last = UINT64_MAX,
                  .stop = {next() & 3 ? 1 : CODE + (next() & 0x1ffe), 1},
                  .wait = &one.wait,
                  .line_wait = {1, 0, 2, 3},
                  .single = !(next() & 15),
                  .turns = next() & 1 ? 100000 : 0};
    a.hard = a.until;
    if (a.stop[0] == one.s.pc)
      a.stop[0] = 1;
    sh2_span b = a;
    b.wait = &many.wait;
    b.cache = &many.cache;
    one.wait = many.wait = 0;
    sh2_stop x = sh2_burst(&one.s, &a);
    // A run of blocks does not end after one instruction where a masked level waits; go there singly.
    const sh2_stop y = sh2_burst(&many.s, &b);
    if (a.single && x == SH2_BUDGET) {
      while (x == SH2_BUDGET && one.s.cycles < many.s.cycles)
        x = sh2_burst(&one.s, &a);
      if (x == SH2_BUDGET && y != SH2_BUDGET)
        x = sh2_burst(&one.s, &a);
    }
    one.s.ctx = many.s.ctx = NULL;
    one.wait = many.wait = 0;
    if (x != y || (!a.single && (a.last != b.last)) || a.waited != b.waited ||
        (a.last != UINT64_MAX && !a.single && a.from != b.from) || memcmp(&one.s, &many.s, sizeof one.s) ||
        memcmp(&one.cache, &many.cache, sizeof one.cache) || memcmp(one.ram, many.ram, SIZE)) {
      fprintf(stderr, "round %u: %d %d pc %x %x cycles %llu %llu waited %llu %llu last %llu %llu single %d\n", round, x, y,
              one.s.pc, many.s.pc, (unsigned long long)(one.s.cycles - start), (unsigned long long)(many.s.cycles - start),
              (unsigned long long)a.waited, (unsigned long long)b.waited, (unsigned long long)a.last, (unsigned long long)b.last,
              a.single);
      return 1;
    }
    one.s.ctx = &one, many.s.ctx = &many;
    done += one.s.cycles - start;
    if (x != SH2_BUDGET)
      again(0);
  }
  // The blocks did run: they look at a line, not at each of its words.
  assert(done > 1000000 && many.fetches * 2 < one.fetches);
  return 0;
}
