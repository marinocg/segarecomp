#pragma once
#include <stdint.h>

// Inputs shared by the independent generator and native replay. Each case
// starts afresh. Only R0..3, PC, PR and SR may change on these sequences.
enum { oracle_trials = 8, oracle_base = 0x06010000 };
typedef struct {
  uint32_t r[16], pc, sr, pr, gbr, vbr, mach, macl, payload;
} oracle_input;

static oracle_input oracle_seed(unsigned row, unsigned trial) {
  static const uint32_t edges[] = {0, 0x7fffffffu, 0x80000000u, 0xffffffffu};
  uint32_t state = 0x7604u + 17u * row + trial;
  oracle_input v;
  for (unsigned i = 0; i < 16; ++i) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    v.r[i] = state;
  }
  if (trial < 4) {
    v.r[1] = edges[trial];
    v.r[2] = trial == 1 ? 1u : edges[3 - trial];
  }
  if (trial == 2 || trial == 5)
    v.r[2] = v.r[1];
  v.pc = oracle_base + row * 4;
  v.r[3] = 0x00200000u | (state & 0xfffcu);
  v.sr = (v.r[4] & 0x3f2u) | (trial & 1u);
  v.pr = 0x06000000u | (v.r[5] & 0xfffeu);
  v.gbr = v.r[6];
  v.vbr = v.r[7];
  v.mach = v.r[8];
  v.macl = v.r[9];
  v.payload = trial < 4 ? edges[trial] : v.r[10];
  // Keep the original S01 seeds unchanged. Subsequent memory cases include
  // aligned wrap boundaries and still randomize the register data.
  if (row >= 31 && row < 81) {
    v.r[0] &= ~3u;
    v.gbr &= ~3u;
    if (trial < 2) {
      v.r[3] = trial ? 0xfffffffcu : 0;
      v.gbr = v.r[3];
      v.r[0] = trial ? 4u : 0;
    }
  }
  return v;
}
