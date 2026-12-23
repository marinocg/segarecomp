#include "headless.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sat_headless runtime;
static uint8_t disc[22 * 2048];
static uint32_t expected[512][704];

int main(int argc, char **argv) {
  assert(argc == 2);
  FILE *input = fopen(argv[1], "rb");
  assert(input && fread(disc, 1, sizeof disc, input) == sizeof disc);
  fclose(input);
  const unsigned budgets[] = {1, 7, 128};
  // Same process, executable and board address. Compare every byte
  // after each field, including device queues and both chip contexts.
  static unsigned char snapshot[2][sizeof runtime];
  uint64_t end = 0;
  for (unsigned i = 0; i < 3; ++i) {
    assert(sat_start(&runtime, &sat_compiled, disc, sizeof disc) == SH2_OK);
    for (unsigned frame = 0; frame < 2; ++frame) {
      sh2_stop status = SH2_BUDGET;
      for (unsigned n = 0; status == SH2_BUDGET && n < 10000; ++n)
        status = sat_frame(&runtime, budgets[i]);
      assert(status == SH2_OK);
      if (i)
        assert(!memcmp(snapshot[frame], &runtime, sizeof runtime));
      else
        memcpy(snapshot[frame], &runtime, sizeof runtime);
      expected[0][0] = 15 << 3;
      expected[0][1] = frame ? 31 << 3 : 0;
      assert(!memcmp(expected, runtime.video.frame, sizeof expected));
      const sat_machine *m = &runtime.machine;
      assert(m->dma.acknowledgements == 1 && !m->dma.pending);
      assert(m->chip[0].cpu.image == 2 && m->chip[0].cpu.sleeping);
      assert(m->chip[0].cpu.r[15] == 0x06100000 && !runtime.cd.hirq);
    }
    if (!i)
      end = runtime.machine.now;
    assert(runtime.machine.now == end);
  }
  // The runner verifies the whole disc. Even a direct caller cannot
  // activate a changed second payload after a valid first transfer.
  disc[20 * 2048] ^= 1;
  assert(sat_start(&runtime, &sat_compiled, disc, sizeof disc) == SH2_OK);
  assert(sat_frame(&runtime, 10000) == SH2_BUS_ERROR);
  assert(runtime.cd.index == 3 && !runtime.cd.buffered);
  uint32_t pc = runtime.machine.chip[0].cpu.pc;
  disc[20 * 2048] ^= 1;
  assert(sat_frame(&runtime, 1) == SH2_BUDGET && !runtime.cd.index);
  assert(runtime.machine.chip[0].cpu.pc == pc + 2);
  assert(sat_frame(&runtime, 10000) == SH2_OK && runtime.machine.chip[0].cpu.image == 2);
}
