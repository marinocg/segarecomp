/* ADR 0378: the optional faster M68K clock. Only the ticks a CPU cycle takes change; the vertical blank stays where it is and more instructions fit before it. Synthetic, no ROM. Strict C11. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runtime.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

/* Retires 10-cycle instructions until the first vertical blank; returns how many it took. */
static unsigned run(GenesisRuntime *r, uint32_t setting, uint64_t *ticks_per_instruction, uint64_t *late) {
  unsigned n = 0U;
  memset(r, 0, sizeof *r);
  r->m68k_cycle_ticks = setting;
  (void)genesis_runtime_retire_m68k_instruction(r, 10U, 0x200U);
  *ticks_per_instruction = r->scheduler.master_ticks;
  for (n = 1U; r->virtual_frame_count == 0U && n < 100000U; ++n) (void)genesis_runtime_retire_m68k_instruction(r, 10U, 0x200U);
  *late = r->scheduler.master_ticks - GENESIS_NTSC_VBLANK_ONSET_TICK;
  return n;
}

int main(void) {
  GenesisRuntime *r = (GenesisRuntime *)calloc(1, sizeof *r);
  uint64_t per, late, base;
  uint32_t t;
  unsigned hardware, last;
  if (r == NULL) return 2;
  hardware = run(r, 0U, &per, &late);
  CHECK(per == 70U && late < 70U, "0 is the hardware's seven ticks per cycle");
  CHECK(run(r, 7U, &base, &late) == hardware && base == 70U, "7 is the same");
  CHECK(run(r, 1U, &base, &late) == hardware && base == 70U && run(r, 2U, &base, &late) == hardware && run(r, 8U, &base, &late) == hardware && run(r, 0xFFFFFFFFU, &base, &late) == hardware, "a value out of range is the hardware's speed");
  for (last = hardware, t = 6U; t >= GENESIS_M68K_FAST_TICKS_MIN; --t) {
    const unsigned n = run(r, t, &per, &late);
    CHECK(per == 10U * t, "ten cycles take ten times the ticks");
    CHECK(late < 10U * t, "the vertical blank comes at the same guest time");
    CHECK(n > last && n == (unsigned)((GENESIS_NTSC_VBLANK_ONSET_TICK + 10U * t - 1U) / (10U * t)), "and more work fits in the frame");
    last = n;
  }
  free(r);
  if (failures == 0) puts("genesis_m68k_clock_test: ok");
  return failures != 0;
}
