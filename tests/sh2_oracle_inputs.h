#pragma once
#include <stdint.h>

// Inputs shared by the independent generator and native replay. Each case
// starts afresh. Only R0..3 may change among the general registers.
enum { oracle_trials = 8, oracle_base = 0x06010000 };
typedef struct {
  uint32_t r[16], pc, sr, pr, gbr, vbr, mach, macl, payload, second;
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
  v.second = v.r[11];
  // Rows 192..195 use disjoint and aliased MAC bases. Compare long S=1
  // separately against manual limits (the pinned oracle disagrees there).
  if (row >= 192 && row < 196) {
    v.r[1] = 0x1000;
    v.r[2] = 0x2000;
    v.sr = (v.sr & ~2u) | (row >= 194 && (trial & 1u) ? 2u : 0u);
  }
  // Matched one-step and two-step DIV1 programs. Each group crosses all
  // incoming Q/M/T states, including zero and same-register divisors.
  if (row >= 196 && row < 210) {
    unsigned group = (row - 196) / 2;
    v.sr = 0xf2u | ((trial & 6u) << 7) | (trial & 1u);
    v.r[1] = group & 1u ? 0x92345678u : 0x71234567u;
    v.r[2] = group == 4 ? 0 : (group & 2u ? 0x87654321u : 0x23456789u);
  }
  if (row >= 213 && row <= 216) {
    v.r[15] = 0x00801000;
    v.vbr &= ~3u;
    v.payload &= ~1u;
  }
  return v;
}
