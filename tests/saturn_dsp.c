#include "video.h"
#include <assert.h>

static sat_machine m;

static sh2_stop put(unsigned off, uint32_t x) {
  return sat_bus(&m.chip[0], SAT_SCU + off, 4, 1, &x);
}

static uint32_t get(unsigned off) {
  uint32_t x;
  assert(sat_bus(&m.chip[0], SAT_SCU + off, 4, 0, &x) == SH2_OK);
  return x;
}

static void upload(unsigned change) {
  assert(put(0x80, 0x8000) == SH2_OK);
  for (unsigned i = 0; i < sat_compiled_dsp.count; ++i)
    assert(put(0x84, sat_compiled_dsp.words[i] ^ (i == change)) == SH2_OK);
}

int main(void) {
  const sat_vector vectors[] = {{1, SAT_LOW, 0x06100000, SAT_LOW, 0, 0, 0},
                                {1, SAT_LOW, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  assert(sat_init(&m, vectors, SAT_HZ) == SH2_OK);
  m.chip[0].cpu.sleeping = 1;
#ifdef TEST_SELECT
  // Two compiled programs: the start picks the one the guest loaded, and the
  // first stays selectable after the second ran (ADR 0387).
  m.dsp.image = &sat_compiled_dsp;
  for (unsigned round = 0; round < 3; ++round) {
    const sat_dsp_image *want = round == 1 ? sat_compiled_dsp.next : &sat_compiled_dsp;
    assert(want && put(0x80, 0x8000) == SH2_OK);
    for (unsigned i = 0; i < want->count; ++i)
      assert(put(0x84, want->words[i]) == SH2_OK);
    assert(put(0x80, 0x18000) == SH2_OK && m.dsp.active == want);
    assert(sat_run(&m, want->count) == SH2_BUDGET && !m.dsp.due && m.dsp.pc == want->count);
  }
  assert(put(0x80, 0x8000) == SH2_OK && put(0x84, 1) == SH2_OK && put(0x80, 0x18000) == SH2_CHANGED);
  return 0;
#endif
  upload(255);
  assert(put(0x80, 0x18000) == SH2_MISSING);
  m.dsp.image = &sat_compiled_dsp;
  for (unsigned i = 0; i < sat_compiled_dsp.count; ++i) {
    upload(i);
    assert(put(0x80, 0x18000) == SH2_CHANGED && !m.dsp.due && !m.dsp.pending);
  }
  upload(255);
  assert(put(0x88, 0) == SH2_OK && put(0x8c, 7) == SH2_OK);
#ifdef TEST_COUNTER
  assert(put(0x88, 64) == SH2_OK && put(0x8c, 2) == SH2_OK && put(0x8c, 2) == SH2_OK);
#endif
  assert(put(0x80, 0x18000) == SH2_OK);
  assert(put(0x84, 0) == SH2_BUS_ERROR && put(0x8c, 1) == SH2_BUS_ERROR);
#ifdef TEST_BBUS
  static sat_video video;
  sat_video_init(&video, 0);
  video.edge = 100;
  m.video = &video;
  video.v1[0] = 12;
  video.v1[27] = 23;
  m.dsp.p = 123;
  assert(sat_run(&m, 21) == SH2_BUDGET);
  assert(!m.dsp.due && m.dsp.p == 123 && m.sound_ram[0] == 12 && m.sound_ram[27] == 23);
  return 0;
#endif
#ifdef TEST_PROGRAM
  m.low[3] = 9;
  m.low[7] = 8;
  assert(sat_run(&m, 2) == SH2_BUDGET && m.dsp.pc == 2 && m.dsp.dma_count == 3);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.dsp.program[0] == 9);
  assert(m.dsp.program[1] == sat_compiled_dsp.words[1] && m.dsp.dma_position == 1);
  assert(sat_run(&m, 2) == SH2_BUDGET && m.dsp.program[1] == 8 && !m.dsp.program[2]);
  assert(!m.dsp.dma_count && m.dsp.read_address == 0x80003 && !m.dsp.ct[0]);
  assert(sat_run(&m, 1) == SH2_CHANGED && m.dsp.pc == 2 && !m.dsp.pending);
  return 0;
#endif
#ifdef TEST_PARALLEL
  assert(sat_run(&m, 4) == SH2_BUDGET && !m.dsp.due && get(0x80) == 4);
  assert(m.dsp.ct[0] == 1 && m.dsp.ct[1] == 1 && m.dsp.a == 49 && m.dsp.ram[1][0] == 49);
  return 0;
#endif
#ifdef TEST_TRANSFER
  m.low[0] = 1;
  m.low[7] = 3;
  assert(sat_run(&m, 3) == SH2_BUDGET && m.dsp.dma_count == 2);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.dsp.ram[0][0] == 0x1000000 && m.dsp.dma_count == 1);
  assert(sat_run(&m, 6) == SH2_BUDGET && !m.dsp.due && get(0x80) == 6);
#ifdef TEST_COUNTER
  assert(m.high[0] == 1 && m.high[7] == 3 && m.dsp.read_address == SAT_LOW / 4 &&
         m.dsp.write_address == SAT_HIGH / 4 && m.dsp.ct[1] == 1);
#else
  assert(m.high[0] == 1 && m.high[7] == 3 && m.dsp.read_address == SAT_LOW / 4 + 2 &&
         m.dsp.write_address == SAT_HIGH / 4 + 2);
#endif
  return 0;
#endif
  // P=5, A=M0, LOP=2, LPS with ADD/ALL->MC1 as its slot, ENDI.
  const unsigned pcs[] = {1, 2, 3, 4, 3, 4, 3, 4, 5, 6};
  const unsigned a[] = {0, 7, 7, 7, 12, 12, 17, 17, 22, 22};
  for (unsigned i = 0; i < 10; ++i) {
    assert(sat_run(&m, 1) == SH2_BUDGET);
    assert(m.dsp.pc == pcs[i] && m.dsp.a == a[i] && m.dsp.p == 5);
    assert((get(0xa4) & 32) == (i == 9 ? 32u : 0u));
  }
  assert(!m.dsp.due && get(0x80) == 0x40006);
  assert(put(0x88, 64) == SH2_OK && get(0x8c) == 12 && get(0x8c) == 17 && get(0x8c) == 22);
  assert(put(0xa4, 0) == SH2_OK && !m.dsp.pending);
}
