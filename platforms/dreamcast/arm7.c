// The parts of the ARM7DI that generated code calls: modes with their own registers, exceptions, and transfers of several registers.
#include "segarecomp/codegen/c11/runtime/arm7_runtime.h"

static unsigned bank(uint32_t mode) {
  switch (mode & 31u) {
    case 0x11: return 1;
    case 0x12: return 2;
    case 0x13: return 3;
    case 0x17: case 0x1b: return 4;  // nothing here raises an abort or leaves an undefined instruction to the program
    default: return 0;
  }
}

uint32_t arm7_status(const arm7_cpu *c) { return (c->n & 0x80000000u) | (c->z ? 0 : 0x40000000u) | c->c << 29 | c->v << 28 | c->status; }

void arm7_set_status(arm7_cpu *c, uint32_t value) {
  const unsigned from = bank(c->status), to = bank(value);
  c->n = value;
  c->z = ~value & 0x40000000u;
  c->c = value >> 29 & 1u;
  c->v = value >> 28 & 1u;
  c->status = value & 0xffu;
  if (from == to) return;
  if ((from == 1) != (to == 1)) {
    memcpy(c->high[from == 1], c->r + 8, sizeof c->high[0]);
    memcpy(c->r + 8, c->high[to == 1], sizeof c->high[0]);
  }
  c->bank[from][0] = c->r[13], c->bank[from][1] = c->r[14], c->bank[from][2] = c->saved;
  c->r[13] = c->bank[to][0], c->r[14] = c->bank[to][1], c->saved = c->bank[to][2];
}

void arm7_exception(arm7_cpu *c, uint32_t vector, uint32_t mode, uint32_t from) {
  const uint32_t status = arm7_status(c);
  arm7_set_status(c, (status & ~0x3fu) | mode | 0x80u | (mode == 0x11u ? 0x40u : 0));
  c->saved = status;
  c->r[14] = from;
  c->r[15] = vector;
}

// The user's registers, whatever the mode.
static uint32_t *user_register(arm7_cpu *c, unsigned n) {
  const unsigned present = bank(c->status);
  if (n >= 8 && n < 13 && present == 1) return c->high[0] + n - 8;
  return (n == 13 || n == 14) && present ? c->bank[0] + n - 13 : c->r + n;
}

void arm7_load_block(arm7_cpu *c, uint32_t at, uint32_t list, int user) {
  for (unsigned n = 0; n < 16; ++n)
    if (list >> n & 1u) *(user ? user_register(c, n) : c->r + n) = arm7_r32(at & ~3u), at += 4;
  if (list >> 15 & 1u) c->r[15] &= ~3u;
}

void arm7_store_block(arm7_cpu *c, uint32_t at, uint32_t list, int user) {
  for (unsigned n = 0; n < 16; ++n)
    if (list >> n & 1u) arm7_w32(at & ~3u, *(user ? user_register(c, n) : c->r + n)), at += 4;
}
