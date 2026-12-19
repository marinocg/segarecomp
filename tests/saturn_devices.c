#include "video.h"
#include <assert.h>
#include <string.h>

static sat_machine m;
static sat_video video;
static const unsigned smpc = 0x20100000;

static void start(void) {
  const sat_vector vectors[] = {{7, 0xa000, 0x06100000, SAT_LOW, 0, 0, 0},
                                {2, 0x8000, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  assert(sat_init(&m, vectors, SAT_HZ) == SH2_OK);
  m.chip[0].cpu.sleeping = 1;
}

static sh2_stop put(uint32_t address, unsigned width, uint32_t value) {
  return sat_bus(m.chip, address, width, 1, &value);
}

static uint32_t get(uint32_t address, unsigned width) {
  uint32_t value = 0;
  assert(sat_bus(m.chip, address, width, 0, &value) == SH2_OK);
  return value;
}

static void command(unsigned cmd) {
  assert(put(SAT_COMREG, 1, cmd) == SH2_OK && get(smpc + 99, 1));
  assert(put(SAT_COMREG, 1, cmd) == SH2_BUS_ERROR);
  assert(put(smpc + 1, 1, 0) == SH2_BUS_ERROR);
  assert(sat_run(&m, 1) == SH2_BUDGET && !get(smpc + 99, 1));
  assert(get(smpc + 95, 1) == cmd);
}

static void input(void) {
  start();
  assert(put(smpc + 3, 1, 8) == SH2_OK);
  sat_pad(&m, 0, 1, 0x410);
  for (unsigned i = 0; i < 2; ++i) {
    command(16);
    const uint8_t expected[] = {0xf1, 2, 0xfb, 0xef, 0xf0};
    assert(!memcmp(m.smpc.out, expected, sizeof expected));
    assert(get(SAT_SCU + 0xa4, 4) == 128);
    assert(put(SAT_SCU + 0xa4, 4, 0) == SH2_OK && !m.smpc.pending);
  }
  assert(put(smpc + 0x7d, 1, 1) == SH2_OK && put(smpc + 0x79, 1, 0x60) == SH2_OK);
  const unsigned nibbles[] = {0x1e, 0x1f, 0x1b, 0x1c};
  for (unsigned i = 0; i < 4; ++i) {
    assert(put(smpc + 0x75, 1, i << 5) == SH2_OK);
    assert(get(smpc + 0x75, 1) == nibbles[i]);
  }
  assert(put(smpc + 0x7d, 1, 0) == SH2_OK);
  sat_pad(&m, 0, 0, 0);
  sat_pad(&m, 1, 1, 0);
  command(16);
  assert(m.smpc.out[0] == 0xf0 && m.smpc.out[1] == 0xf1 && m.smpc.out[4] == 255);
  const uint8_t time[] = {0x20, 0x24, 0x32, 0x28, 0x23, 0x59, 0x59};
  for (unsigned i = 0; i < 7; ++i)
    assert(put(smpc + 1 + i * 2, 1, time[i]) == SH2_OK);
  command(0x16);
  assert(put(smpc + 13, 1, 0x5a) == SH2_OK && put(SAT_COMREG, 1, 0x16) == SH2_BAD_INPUT);
  assert(!memcmp(m.smpc.time, time, 7));
  m.now += SAT_HZ;
  assert(put(smpc + 1, 1, 1) == SH2_OK && put(smpc + 3, 1, 0) == SH2_OK);
  command(0x17);
  command(0x1a);
  command(16);
  const uint8_t tomorrow[] = {0x40, 0x20, 0x24, 0x42, 0x29, 0, 0, 0};
  assert(!memcmp(m.smpc.out, tomorrow, 8) && m.smpc.out[12] == 1);
}

static void dma(void) {
  for (unsigned level = 0; level < 3; ++level) {
    start();
    unsigned base = SAT_SCU + level * 32;
    m.cartridge[0] = 45;
    m.cartridge[7] = 22;
    assert(put(base, 4, SAT_ABUS) == SH2_OK && put(base + 4, 4, SAT_HIGH) == SH2_OK);
    assert(put(base + 12, 4, 0x102) == SH2_OK);
    assert(put(base + 16, 4, 0x101) == SH2_BAD_INPUT);
    assert(put(base + 8, 4, 8) == SH2_OK && put(base + 16, 4, 0x101) == SH2_OK);
    assert(get(SAT_SCU + 0x7c, 4) == (16u << (4 * level)));
    assert(sat_run(&m, 3) == SH2_BUDGET && m.high[0] == 45 && m.high[7] == 22);
    assert(get(SAT_SCU + 0xa4, 4) == (0x800u >> level));
    assert(put(SAT_SCU + 0xa4, 4, 0) == SH2_OK && !m.dma.pending);
    assert(put(base + 20, 4, 0x1000007) == SH2_OK && put(base + 4, 4, SAT_LOW) == SH2_OK);
    const unsigned table[] = {4, SAT_HIGH + 32, SAT_ABUS, 4, SAT_HIGH + 16, SAT_ABUS + 4};
    for (unsigned i = 0; i < 6; ++i)
      assert(put(SAT_LOW + 4 * i, 4, table[i]) == SH2_OK);
    assert(put(base + 16, 4, 0x101) == SH2_BAD_INPUT && !m.dma.remaining && !m.high[32]);
    assert(put(SAT_LOW + 20, 4, 0x80000000u | (SAT_ABUS + 4)) == SH2_OK);
    assert(put(base + 16, 4, 0x101) == SH2_OK);
    assert(sat_run(&m, 1) == SH2_BUDGET && m.high[32] == 45 && !m.high[19]);
    sat_dma_reset(&m);
    assert(!m.dma.pending && !m.dma.remaining && !m.dma.count);
    assert(put(base + 20, 4, 0x1000007) == SH2_OK && put(base + 4, 4, SAT_LOW) == SH2_OK);
    assert(put(base + 12, 4, 0x102) == SH2_OK && put(base + 16, 4, 0x101) == SH2_OK);
    assert(sat_run(&m, 3) == SH2_BUDGET && m.high[19] == 22 && m.dma.pending);
  }
}

static void display(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  assert(put(SAT_SCU + 0x90, 4, 1) == SH2_OK);
  assert(put(SAT_TVMD, 2, 0x8001) == SH2_OK && put(SAT_TVMD + 32, 2, 1) == SH2_OK);
  assert(put(SAT_TVMD + 0xf8, 2, 1) == SH2_OK && put(SAT_TVMD + 0xe4, 2, 1) == SH2_OK);
  assert(put(SAT_TVMD + 0x22, 2, 0x101) == SH2_OK && put(SAT_TVMD + 0x78, 2, 2) == SH2_OK);
  assert(put(SAT_TVMD + 0xd0, 2, 3) == SH2_OK && put(SAT_TVMD + 0xc0, 2, 2) == SH2_OK);
  assert(put(SAT_TVMD + 0xc4, 2, 4) == SH2_OK);
  assert(put(SAT_V2, 1, 1) == SH2_OK && put(SAT_V2 + 4, 1, 2) == SH2_OK);
  assert(put(SAT_CRAM + 514, 2, 31) == SH2_OK && put(SAT_CRAM + 516, 2, 992) == SH2_OK);
  assert(put(SAT_SCU + 0x94, 4, 3) == SH2_OK && put(SAT_SCU + 0x98, 4, 0x101) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && !(video.pending & 8));
  assert(sat_run(&m, 1) == SH2_BUDGET && (video.pending & 24) == 8 && m.now == 1408);
  assert(sat_run(&m, 1) == SH2_BUDGET && (video.pending & 24) == 24 && m.now == 1420);
  const uint16_t row[] = {0, 31, 992, 0};
  assert(!memcmp(row, video.frame[0], sizeof row));

  // CALL local coordinates, draw a line, RETURN via a skipped command.
  assert(put(SAT_V1, 2, 0x200a) == SH2_OK && put(SAT_V1 + 2, 2, 8) == SH2_OK);
  assert(put(SAT_V1 + 12, 2, 1) == SH2_OK && put(SAT_V1 + 32, 2, 0x8000) == SH2_OK);
  assert(put(SAT_V1 + 64, 2, 6) == SH2_OK && put(SAT_V1 + 70, 2, 0xffff) == SH2_OK);
  assert(put(SAT_V1 + 80, 2, 2) == SH2_OK && put(SAT_V1 + 68, 2, 2) == SH2_OK);
  assert(put(SAT_V1 + 96, 2, 0x7000) == SH2_OK && put(SAT_PTMR, 2, 1) == SH2_OK);
  assert(get(SAT_FB, 2) == 0 && get(SAT_FB + 2, 2) == 0xbdef && get(SAT_FB + 6, 2) == 0xbdef);
  assert(get(SAT_FB + 8, 2) == 0);
}

static void textures(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  // Scale eight 4-bit indices to four pixels, horizontally reversed.
  assert(put(SAT_V1, 2, 0x11) == SH2_OK);
  assert(put(SAT_V1 + 4, 2, 0x88) == SH2_OK);
  assert(put(SAT_V1 + 6, 2, 32) == SH2_OK);
  assert(put(SAT_V1 + 8, 2, 65535) == SH2_OK);
  assert(put(SAT_V1 + 10, 2, 0x102) == SH2_OK);
  assert(put(SAT_V1 + 20, 2, 3) == SH2_OK);
  assert(put(SAT_V1 + 22, 2, 1) == SH2_OK);
  assert(put(SAT_V1 + 32, 2, 0x8000) == SH2_OK);
  assert(put(SAT_V1 + 524280, 4, 0x12345678) == SH2_OK);
  assert(put(SAT_V1 + 524284, 4, 0x87654321) == SH2_OK);
  for (unsigned i = 1; i < 8; ++i)
    assert(put(SAT_V1 + 256 + 2 * i, 2, 0x8000 + i) == SH2_OK);
  video.fb[1][0] = 0xff;
  assert(put(SAT_PTMR, 2, 1) == SH2_UNSUPPORTED && !video.done && video.fb[1][0] == 255);
  assert(put(SAT_V1 + 272, 2, 0x8008) == SH2_OK);
  assert(put(SAT_PTMR, 2, 1) == SH2_OK);
  for (unsigned i = 0; i < 4; ++i) {
    assert(get(SAT_FB + 2 * i, 2) == 0x8008 - 2 * i);
    assert(get(SAT_FB + 1024 + 2 * i, 2) == 0x8001 + 2 * i);
  }
  assert(sat_run(&m, 2) == SH2_BUDGET && video.drawn);
  assert(put(SAT_PTMR, 2, 1) == SH2_BUS_ERROR);
}

static void resources(void) {
  start();
  assert(get(0xffffffe0, 4) == 0x3f0);
  assert(put(0xffffffe0, 4, 0x3f1) == SH2_OK && get(0xffffffe0, 4) == 0x3f0);
  assert(put(0xffffffe0, 4, 0xa55a03f1) == SH2_OK && get(0xffffffe0, 4) == 0x3f1);
  assert(put(0xffff8888, 2, 0) == SH2_BUS_ERROR);
  assert(put(0xffffffec, 4, 0xa55a0070) == SH2_OK);
  assert(put(0xffff8888, 2, 0) == SH2_OK && m.chip[0].io.sdram_mode == 0x888);
  sat_slave(&m, 1);
  uint32_t value = 0;
  assert(sat_bus(m.chip + 1, 0xffffffe0, 4, 0, &value) == SH2_OK && value == 0x83f0);
}

static void triggered(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  m.cartridge[0] = 123;
  assert(put(SAT_SCU, 4, SAT_ABUS) == SH2_OK && put(SAT_SCU + 4, 4, SAT_HIGH) == SH2_OK);
  assert(put(SAT_SCU + 8, 4, 4) == SH2_OK && put(SAT_SCU + 12, 4, 0x102) == SH2_OK);
  assert(put(SAT_SCU + 20, 4, 2) == SH2_OK && put(SAT_SCU + 16, 4, 0x100) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.dma.armed && !m.high[0]);
  assert(sat_run(&m, 1) == SH2_BUDGET && !m.dma.armed && !m.high[0] && m.now == 1408);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.high[0] == 123 && !m.dma.pending);
  assert(put(SAT_SCU + 0x60, 4, 1) == SH2_OK && !m.dma.finishing && !m.dma.pending);
  assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH, 4) == SH2_BAD_INPUT);
  sat_dma_reset(&m);
  assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH, 4) == SH2_OK);
}

static void clipping(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  memset(video.fb[1], 0x55, sizeof video.fb[1]);
  assert(put(SAT_PTMR + 2, 2, 0x801f) == SH2_OK && put(SAT_PTMR + 6, 2, 0) == SH2_OK);
  assert(put(SAT_V1, 2, 8) == SH2_OK && put(SAT_V1 + 12, 2, 2) == SH2_OK);
  assert(put(SAT_V1 + 20, 2, 5) == SH2_OK);
  assert(put(SAT_V1 + 32, 2, 4) == SH2_OK && put(SAT_V1 + 36, 2, 0x500) == SH2_OK);
  assert(put(SAT_V1 + 38, 2, 0x83e0) == SH2_OK && put(SAT_V1 + 48, 2, 7) == SH2_OK);
  assert(put(SAT_V1 + 52, 2, 7) == SH2_OK && put(SAT_V1 + 54, 2, 1) == SH2_OK);
  assert(put(SAT_V1 + 58, 2, 1) == SH2_OK && put(SAT_V1 + 64, 2, 0x8000) == SH2_OK);
  assert(put(SAT_PTMR, 2, 1) == SH2_OK);
  for (unsigned x = 0; x < 8; ++x)
    assert(get(SAT_FB + 2 * x, 2) == (x == 2 || x == 4 ? 0x83e0u : 0x801fu));
  assert(get(SAT_FB + 16, 2) == 0x5555 && get(SAT_FB + 1024, 2) == 0x5555);
}

int main(void) {
  triggered();
  clipping();
  resources();
  textures();
  input();
  dma();
  display();
}
