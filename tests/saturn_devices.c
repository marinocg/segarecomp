#include "internal.h"
#include "video.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sat_machine m;
static sat_video video;
static const unsigned smpc = 0x20100000;

// The colour a dot shows, five bits a channel.
static unsigned shown(const sat_video *v, unsigned y, unsigned x) {
  const unsigned c = v->frame[y][x];
  return (c >> 3 & 31) | (c >> 6 & 0x3e0) | (c >> 9 & 0x7c00);
}

static void advance_draw(unsigned count) {
  unsigned target = video.cursor + count;
  const uint64_t edge = video.edge;
  video.edge = UINT64_MAX; // no change of the field, which would cut the drawing short
  while (video.cursor < target) {
    assert(video.done);
    assert(sat_video_edge(&video) == SH2_OK);
  }
  video.edge = edge < video.done ? video.done : edge;
}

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
  if (cmd != 0x10) // whose answer the program may prepare for
    assert(put(smpc + 1, 1, 0) == SH2_BUS_ERROR);
  assert(sat_run(&m, 1) == SH2_BUDGET);
  for (unsigned i = 0; (cmd == 14 || cmd == 15) && get(smpc + 99, 1); ++i) // a tenth of a second
    assert(i < SAT_HZ / 10 && sat_run(&m, 1) == SH2_BUDGET);
  assert(!get(smpc + 99, 1));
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
  assert(put(smpc + 1, 1, 1) == SH2_OK && put(smpc + 3, 1, 0) == SH2_OK);
  command(16);
  assert(m.smpc.out[0] == 0x40);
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
  const uint8_t tomorrow[] = {0xc0, 0x20, 0x24, 0x42, 0x29, 0, 0, 0};
  assert(!memcmp(m.smpc.out, tomorrow, 8) && m.smpc.out[12] == 1);
  // The status with the pads still to come: a title may ask anew instead of continuing.
  assert(put(smpc + 3, 1, 8) == SH2_OK);
  for (unsigned i = 0; i < 2; ++i) {
    command(16);
    assert(m.smpc.status == 0x60 && m.smpc.out[9] == m.smpc.region);
    assert(put(smpc + 1, 1, 1) == SH2_OK && !m.command && !get(smpc + 99, 1));
  }
  assert(put(smpc + 1, 1, 0x81) == SH2_OK && m.command == 0x110);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.smpc.status == 0xc0 && m.smpc.out[0] == 0xf0);
}

static void b_bus(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  video.edge = 100;
  assert(put(SAT_HIGH, 4, 0x01234567) == SH2_OK);
  assert(put(SAT_HIGH + 4, 4, 0x89abcdef) == SH2_OK);
  assert(put(SAT_SCU, 4, 0x20000000u + SAT_HIGH) == SH2_OK);
  assert(put(SAT_SCU + 4, 4, 0x20000000u + SAT_V1) == SH2_OK);
  assert(put(SAT_SCU + 8, 4, 8) == SH2_OK && put(SAT_SCU + 12, 4, 0x101) == SH2_OK);
  // Enabling alone starts nothing when the program is what starts a transfer.
  assert(put(SAT_SCU + 16, 4, 0x100) == SH2_OK && !m.dma.remaining);
  for (unsigned i = 0; i < 2; ++i) {
    assert(put(SAT_SCU + 16, 4, 0x101) == SH2_OK);
    assert(sat_run(&m, 3) == SH2_BUDGET && m.dma.pending);
    assert(get(SAT_SCU + 0xa4, 4) & 0x800);
    assert(get(SAT_V1, 4) == 0x01234567 && get(SAT_V1 + 4, 4) == 0x89abcdef);
  }
  assert(put(SAT_SCU + 0xa4, 4, 0) == SH2_OK && !(get(SAT_SCU + 0xa4, 4) & 0x800));
  // The same with the interrupt wanted, while the processor holds it off: one status bit.
  const uint32_t masks = get(SAT_SCU + 0xa0, 4), sr = m.chip[0].cpu.sr;
  m.chip[0].cpu.sr = 0xf0;
  assert(put(SAT_SCU + 0xa0, 4, masks & ~0x800u) == SH2_OK);
  for (unsigned i = 0; i < 3; ++i) {
    assert(put(SAT_SCU + 16, 4, 0x101) == SH2_OK);
    assert(sat_run(&m, 3) == SH2_BUDGET && m.dma.pending && (get(SAT_SCU + 0xa4, 4) & 0x800));
  }
  assert(put(SAT_SCU + 0xa4, 4, 0) == SH2_OK && !m.dma.pending && !m.completed_dma);
  assert(put(SAT_SCU + 0xa0, 4, masks) == SH2_OK);
  m.chip[0].cpu.sr = sr;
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

static void dma_zero(void) {
  start();
  unsigned base = SAT_SCU + 32;
  m.low[4095] = 42;
  assert(put(base, 4, SAT_LOW) == SH2_OK && put(base + 4, 4, 0x05a00000) == SH2_OK);
  assert(put(base + 8, 4, 0) == SH2_OK && put(base + 12, 4, 0x102) == SH2_OK);
  assert(put(base + 20, 4, 7) == SH2_OK && put(base + 16, 4, 0x101) == SH2_OK);
  assert(m.dma.remaining == 4096);
  assert(sat_run(&m, 1025) == SH2_BUDGET && m.sound_ram[4095] == 42 && m.dma.pending);
}

// One RBG0 bitmap line, with rotation parameter B shifted by four pixels.
// `listed`: the edges of window 0 come from a table in VRAM, these in its first line.
static void rotation_list(unsigned mode, unsigned select, unsigned layer, const uint16_t *row,
                          uint32_t listed) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  const unsigned regs[][2] = {{0, 0x8000},   {0x20, 0x10}, {0x2a, 0x1200}, {0xfc, 1},
                              {0xb0, mode},  {0xbc, 0},    {0xbe, 0x8000}, {0xd6, select},
                              {0xd4, layer}, {0xc0, 0},    {0xc4, 2},      {0xc6, 511},
                              {0xc8, 2},     {0xcc, 4},    {0xce, 511}};
  for (unsigned i = 0; i < sizeof regs / sizeof *regs; ++i)
    assert(put(SAT_TVMD + regs[i][0], 2, regs[i][1]) == SH2_OK);
  if (listed) {
    assert(put(SAT_V2 + 0x18000, 4, listed) == SH2_OK);
    assert(put(SAT_TVMD + 0xd8, 4, 0x8000c000) == SH2_OK);
  }
  for (unsigned p = 0; p < 2; ++p) {
    const unsigned one[] = {16, 20, 28, 44, 76, 80};
    for (unsigned i = 0; i < 6; ++i)
      assert(put(SAT_V2 + 0x10000 + 128 * p + one[i], 4, 0x10000) == SH2_OK);
    assert(put(SAT_V2 + 0x10000 + 128 * p + 68, 4, 0x40000 * p) == SH2_OK);
  }
  for (unsigned x = 0; x < 8; ++x) {
    assert(put(SAT_V2 + x, 1, x + 1) == SH2_OK);
    assert(put(SAT_CRAM + 2 * x + 2, 2, x + 1) == SH2_OK);
  }
  assert(put(SAT_TVMD + 14, 2, 3) == SH2_OK); // the first bank holds its characters
  assert(sat_run(&m, 2) == SH2_BUDGET && !video.line);
  for (unsigned x = 0; x < 4; ++x)
    assert(shown(&video, 0, x) == row[x]);
}

static void rotation_line(unsigned mode, unsigned select, unsigned layer, const uint16_t *row) {
  rotation_list(mode, select, layer, row, 0);
}

static void rotation_window(void) {
  rotation_line(0, 0, 0, (const uint16_t[]){1, 2, 3, 4});
  rotation_line(1, 0, 0, (const uint16_t[]){5, 6, 7, 8});
  // Mode 3 takes parameter B only where the rotation window applies.
  rotation_line(3, 0, 0, (const uint16_t[]){1, 2, 3, 4});
  rotation_line(3, 2, 0, (const uint16_t[]){5, 6, 3, 4});
  rotation_line(3, 3, 0, (const uint16_t[]){1, 2, 7, 8});
  // Edges of a line's own: as the registers have them, the whole line, and FFFF for no window.
  rotation_list(3, 2, 0, (const uint16_t[]){5, 6, 3, 4}, 0x00000002);
  rotation_list(3, 2, 0, (const uint16_t[]){5, 6, 7, 8}, 0x000002c0);
  rotation_list(3, 2, 0, (const uint16_t[]){5, 6, 3, 4}, 0xffff0002);
  rotation_list(3, 2, 0, (const uint16_t[]){1, 2, 3, 4}, 0x0000ffff);
  // Windows over pixels 0-1 and 1-2 hide their union with OR, their overlap with AND.
  rotation_line(0, 0, 0x0a, (const uint16_t[]){0, 0, 0, 4});
  rotation_line(0, 0, 0x8a, (const uint16_t[]){1, 0, 3, 4});
}

// The line renderer must draw what the pixel-by-pixel reference draws, whatever the registers say.
static void renderers(void) {
  static uint32_t line[704];
  uint64_t state = 0x9e3779b97f4a7c15u;
#define NEXT()                                                                                     \
  (state ^= state << 13, state ^= state >> 7, state ^= state << 17, (unsigned)(state >> 32))
  for (unsigned round = 0; round < 6000; ++round) {
    if (round % 200 == 0) {
      start();
      sat_video_init(&video, 0);
      for (unsigned i = 0; i < sizeof video.v2; ++i)
        video.v2[i] = (uint8_t)(NEXT() & (round % 400 ? 255 : 15));
      for (unsigned i = 0; i < sizeof video.cram; ++i)
        video.cram[i] = (uint8_t)NEXT();
      for (unsigned f = 0; f < 2; ++f)
        for (unsigned i = 0; i < sizeof video.fb[0]; ++i)
          video.fb[f][i] = NEXT() & 3 ? 0 : (uint8_t)NEXT();
    }
    for (unsigned i = 0; i < sizeof video.reg; ++i)
      video.reg[i] = NEXT() & 1 ? (uint8_t)NEXT() : 0;
    video.reg[0] |= 0x80;
    // Mostly plain setups: shared masks, mosaic and windows would hide everything else.
    if (round & 1)
      memset(video.reg + 0xc0, 0, 0x20);
    if (round & 2)
      video.reg[0x22] = video.reg[0x23] = 0;
    if (round & 4)
      memset(video.reg + 0x9a, 0, 2);
    const unsigned widths[] = {320, 352, 640, 704};
    video.width = widths[NEXT() % 4];
    video.line = NEXT() % 224;
    video.tvmr = NEXT() % 4;
    video.front = NEXT() & 1;
    video.cycles = NEXT() & 15;
    video.field = NEXT() & 1;
    unsigned y = (video.reg[1] & 192) == 192 ? video.line * 2 + video.field : video.line;
    video.reference = 1;
    sat_video_scan(&video);
    memcpy(line, video.frame[y], sizeof line);
    memset(video.frame[y], 0xa5, video.width * sizeof *line);
    video.reference = 0;
    sat_video_scan(&video);
    if (memcmp(line, video.frame[y], video.width * sizeof *line)) {
      unsigned x = 0;
      while (line[x] == video.frame[y][x])
        ++x;
      fprintf(stderr, "round %u line %u x %u: reference %04x, line %04x\n", round, y, x, line[x],
              video.frame[y][x]);
      assert(!"the renderers differ");
    }
  }
  // Pictures drawn later, from noted lines, while the console keeps writing to video memory.
  static sat_video later, picture;
  for (unsigned round = 0; round < 60; ++round) {
    start();
    sat_video_init(&video, 0);
    for (unsigned i = 0; i < sizeof video.v2; ++i)
      video.v2[i] = (uint8_t)(NEXT() & 63);
    for (unsigned i = 0; i < sizeof video.cram; ++i)
      video.cram[i] = (uint8_t)NEXT();
    for (unsigned i = 0; i < sizeof video.fb[0]; ++i)
      video.fb[0][i] = NEXT() & 3 ? 0 : (uint8_t)NEXT();
    later = video;
    later.defer = 1;
    sat_video_init(&picture, 0);
    for (unsigned field = 0; field < 3; ++field) {
      for (unsigned y = 0; y < 224; ++y) {
        if (!(NEXT() & 15))
          for (unsigned i = 0; i < 0x120; ++i)
            video.reg[i] = later.reg[i] = i == 1       ? (uint8_t)(round % 3 ? 0 : 0xc0)
                                          : NEXT() & 1 ? (uint8_t)NEXT()
                                                       : 0;
        video.reg[0] = later.reg[0] = 0x80;
        video.line = later.line = y;
        video.hblank = later.hblank = 1;
        // Now and then more writes in a field than the log holds.
        const unsigned flood = round % 20 == 7 && field == 1 && y == 100 ? SAT_VIDEO_LOG + 500 : 0;
        for (unsigned writes = flood ? flood : NEXT() % 8 ? 0 : NEXT() % 6; writes; --writes) {
          uint32_t value = NEXT(), other = value;
          const unsigned width = 1u << (NEXT() % 3);
          uint32_t at =
              NEXT() & 1 ? SAT_CRAM + (NEXT() & 0xffc) : SAT_V2 + (NEXT() & 0x7ffff & ~(width - 1));
          const unsigned wide = at >= SAT_CRAM ? 4 : width;
          assert(sat_video_bus(&video, 0, at, wide, 1, &value) == SH2_OK &&
                 sat_video_bus(&later, 0, at, wide, 1, &other) == SH2_OK);
        }
        sat_video_scan(&video);
        sat_video_scan(&later);
      }
      video.output_height = later.output_height = round % 3 ? 224 : 448;
      sat_video_take(&later, &picture);
      sat_picture_draw(&picture);
      assert(!memcmp(later.v2, video.v2, sizeof video.v2) &&
             !memcmp(later.cram, video.cram, sizeof video.cram));
      assert(!memcmp(picture.frame, video.frame, video.output_height * sizeof video.frame[0]));
      video.field ^= 1;
      later.field ^= 1;
    }
  }
#undef NEXT
}

static void display(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  assert(put(SAT_SCU + 0x90, 4, 1) == SH2_OK);
  assert(put(SAT_TVMD, 2, 0x8001) == SH2_OK && put(SAT_TVMD + 32, 2, 1) == SH2_OK);
  assert(put(SAT_TVMD + 0xf8, 2, 1) == SH2_OK && put(SAT_TVMD + 0xe4, 2, 1) == SH2_OK);
  assert(put(SAT_TVMD + 0x22, 2, 0x101) == SH2_OK && put(SAT_TVMD + 0x78, 2, 2) == SH2_OK);
  // Bits below the fraction and above the integer part are not there.
  assert(put(SAT_TVMD + 0x7a, 2, 0xc0) == SH2_OK && put(SAT_TVMD + 0x78, 2, 0xfff2) == SH2_OK);
  assert(put(SAT_TVMD + 0xd0, 2, 3) == SH2_OK && put(SAT_TVMD + 0xc0, 2, 2) == SH2_OK);
  assert(put(SAT_TVMD + 0xc4, 2, 4) == SH2_OK);
  assert(put(SAT_V2, 1, 1) == SH2_OK && put(SAT_V2 + 4, 1, 2) == SH2_OK);
  assert(put(SAT_CRAM + 514, 2, 31) == SH2_OK && put(SAT_CRAM + 516, 2, 992) == SH2_OK);
  assert(put(SAT_SCU + 0x94, 4, 3) == SH2_OK && put(SAT_SCU + 0x98, 4, 0x101) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && !(video.pending & 8));
  assert(sat_run(&m, 1) == SH2_BUDGET && (video.pending & 24) == 8 && m.now == 1408);
  assert(sat_run(&m, 1) == SH2_BUDGET && (video.pending & 24) == 24 && m.now == 1420);
  const uint16_t row[] = {0, 31, 992, 0};
  for (unsigned x = 0; x < 4; ++x)
    assert(shown(&video, 0, x) == row[x]);

  // CALL local coordinates, draw a line, RETURN via a skipped command.
  assert(put(SAT_V1, 2, 0x200a) == SH2_OK && put(SAT_V1 + 2, 2, 8) == SH2_OK);
  assert(put(SAT_V1 + 12, 2, 1) == SH2_OK && put(SAT_V1 + 32, 2, 0xffff) == SH2_OK);
  assert(put(SAT_V1 + 64, 2, 6) == SH2_OK && put(SAT_V1 + 70, 2, 0xffff) == SH2_OK);
  assert(put(SAT_V1 + 80, 2, 2) == SH2_OK && put(SAT_V1 + 68, 2, 0xc2) == SH2_OK);
  assert(put(SAT_V1 + 96, 2, 0x7000) == SH2_OK && put(SAT_PTMR, 2, 1) == SH2_OK);
  advance_draw(1);
  assert(get(SAT_PTMR + 16, 2) == 8 && !get(SAT_FB + 2, 2));
  assert(put(SAT_PTMR + 8, 2, 1) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && !get(SAT_FB + 2, 2) && !video.drawn);
  assert(put(SAT_PTMR, 2, 1) == SH2_OK);
  assert(put(SAT_V1 + 70, 2, 0) == SH2_OK);
  advance_draw(2);
  assert(get(SAT_FB, 2) == 0 && get(SAT_FB + 2, 2) == 0xbdef && get(SAT_FB + 6, 2) == 0xbdef);
  assert(get(SAT_FB + 8, 2) == 0);

  // The origin stays for the next list, which does not set it.
  assert(put(SAT_V1, 2, 6) == SH2_OK && put(SAT_V1 + 6, 2, 0xffff) == SH2_OK);
  assert(put(SAT_V1 + 4, 2, 0xc0) == SH2_OK && put(SAT_V1 + 32, 2, 0x8000) == SH2_OK);
  assert(put(SAT_V1 + 12, 4, 5) == SH2_OK && put(SAT_V1 + 16, 4, 5) == SH2_OK);
  assert(put(SAT_PTMR, 2, 1) == SH2_OK);
  advance_draw(1);
  assert(video.list[0].clip.x == 1 && get(SAT_FB + 5 * 1024 + 2, 2) == 0xffff);
  assert(!get(SAT_FB + 5 * 1024, 2));

  // A jump to a never-written command ends the walk without drawing.
  // The two low bits of the link are ignored.
  sat_video_init(&video, m.now);
  assert(put(SAT_V1, 2, 0x100a) == SH2_OK && put(SAT_V1 + 2, 2, 0x23) == SH2_OK);
  assert(put(SAT_PTMR, 2, 1) == SH2_OK);
  advance_draw(1);
  for (unsigned j = 0; j < 8 && !video.drawn; ++j)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  assert(video.drawn && !get(SAT_FB, 2));
}

static void textures(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  assert(put(SAT_PTMR - 2, 2, 2) == SH2_OK); // no change of buffers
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
  assert(put(SAT_V1 + 272, 2, 0x8008) == SH2_OK);
  assert(put(SAT_PTMR, 2, 1) == SH2_OK);
  advance_draw(1);
  for (unsigned i = 0; i < 4; ++i) {
    assert(get(SAT_FB + 2 * i, 2) == 0x8008 - 2 * i);
    assert(get(SAT_FB + 1024 + 2 * i, 2) == 0x8001 + 2 * i);
  }
  assert(sat_run(&m, 1) == SH2_BUDGET && video.drawn);
  // A new start, before or after the end, begins the list again.
  for (unsigned i = 0; i < 2; ++i)
    assert(put(SAT_PTMR, 2, 1) == SH2_OK && video.done && !video.drawn && !video.cursor);
}

static void resources(void) {
  start();
  assert(get(0xffffffe0, 4) == 0x3f0 && get(0xffffffe2, 2) == 0x3f0);
  assert(put(0xffffffe0, 4, 0x3f1) == SH2_OK && get(0xffffffe0, 4) == 0x3f0);
  assert(put(0xffffffe0, 4, 0xa55a03f1) == SH2_OK && get(0xffffffe0, 4) == 0x3f1);
  assert(put(0xffff8888, 2, 0) == SH2_BUS_ERROR);
  assert(put(0xffffffec, 4, 0xa55a0070) == SH2_OK);
  assert(put(0xffff8888, 2, 0) == SH2_OK && m.chip[0].io.sdram_mode == 0x888);
  sat_slave(&m, 1);
  uint32_t value = 0;
  assert(sat_bus(m.chip + 1, 0xffffffe0, 4, 0, &value) == SH2_OK && value == 0x83f0);
}

// The Extended RAM Cartridge: its identification, both processors' way to it, and transfers.
static void expansion_ram(void) {
  start();
  assert(get(0x24ffffff, 1) == 255 && get(0x22400000, 4) == 0xffffffff);
  static uint8_t memory[SAT_EXPANSION_SIZE];
  m.expansion = memory;
  assert(get(0x24ffffff, 1) == 0x5c);
  assert(put(0x22400000, 4, 0x12345678) == SH2_OK && put(0x227ffffe, 2, 0xabcd) == SH2_OK);
  assert(get(SAT_EXPANSION, 4) == 0x12345678 && memory[SAT_EXPANSION_SIZE - 1] == 0xcd);
  assert(get(0x22800000, 4) == 0xffffffff); // behind it is nothing
  assert(put(0xffffff80, 4, 0x22400000) == SH2_OK && put(0xffffff84, 4, SAT_LOW + 64) == SH2_OK);
  assert(put(0xffffff88, 4, 1) == SH2_OK && put(0xffffff8c, 4, 0x5a01) == SH2_OK);
  assert(put(0xffffffb0, 4, 1) == SH2_OK);
  for (unsigned j = 0; j < 64 && get(0xffffff88, 4); ++j)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  assert(get(SAT_LOW + 64, 4) == 0x12345678);
  m.expansion = NULL;
}

// INTBACK answers later than another command, so a program can note that it asked.
static void intback_delay(void) {
  start();
  m.intback_ticks = 100;
  assert(put(smpc + 1, 1, 1) == SH2_OK && put(smpc + 3, 1, 0) == SH2_OK);
  const uint64_t asked = m.now;
  assert(put(SAT_COMREG, 1, 0x10) == SH2_OK && m.command_due == asked + 101);
  // Meanwhile the ports answer, and what is written for the next command does not change this one.
  assert(put(smpc + 0x79, 1, 0) == SH2_OK && put(smpc + 0x7d, 1, 0) == SH2_OK &&
         put(smpc + 1, 1, 0) == SH2_OK);
  assert(put(SAT_COMREG, 1, 0x10) == SH2_BUS_ERROR);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.now == asked + 101 && !m.command && m.smpc.pending);
  assert(get(smpc + 0x61, 1) == 0x40 && !m.smpc.in[0]);
  // A command that needs nothing but its turn waits for it.
  assert(put(smpc + 1, 1, 1) == SH2_OK && put(SAT_COMREG, 1, 0x10) == SH2_OK);
  assert(put(smpc + 0x63, 1, 1) == SH2_OK && put(SAT_COMREG, 1, 0x1a) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.command == 0x1a && get(smpc + 0x63, 1) == 1);
  assert(sat_run(&m, 1) == SH2_BUDGET && !m.command && m.smpc.reset_disabled &&
         get(smpc + 0x5f, 1) == 0x1a && !get(smpc + 0x63, 1));
}

// SH7604 9.2.4: TS=11 copies 16-byte units while TCR counts longwords.
static void dmac_units(void) {
  start();
  for (unsigned i = 0; i < 8; ++i)
    assert(put(SAT_HIGH + i * 4, 4, 0x01020304u * (i + 1)) == SH2_OK);
  assert(put(0xffffff80, 4, SAT_HIGH) == SH2_OK && put(0xffffff84, 4, SAT_LOW + 32) == SH2_OK);
  assert(put(0xffffff88, 4, 8) == SH2_OK && put(0xffffff8c, 4, 0x5e01) == SH2_OK);
  assert(put(0xffffffb0, 4, 1) == SH2_OK);
  for (unsigned j = 0; j < 64 && get(0xffffff88, 4); ++j)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  assert((get(0xffffff8c, 4) & 2) && get(0xffffff80, 4) == SAT_HIGH + 32 &&
         get(0xffffff84, 4) == SAT_LOW + 64);
  assert(!memcmp(m.low + 32, m.high, 32) && !m.low[64] && !m.low[31]);
  // A cache-through address is the same place on the bus, on either side.
  memset(m.low + 32, 0, 32);
  assert(put(0xffffff8c, 4, 0) == SH2_OK && put(0xffffff80, 4, 0x20000000u + SAT_HIGH) == SH2_OK);
  assert(put(0xffffff84, 4, 0x20000000u + SAT_LOW + 32) == SH2_OK &&
         put(0xffffff88, 4, 8) == SH2_OK);
  assert(put(0xffffff8c, 4, 0x5a01) == SH2_OK);
  for (unsigned j = 0; j < 64 && get(0xffffff88, 4); ++j)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  assert(!memcmp(m.low + 32, m.high, 32) && !m.low[64] && !m.low[31]);
  assert((get(0xffffff8c, 4) & 2) && get(0xffffff84, 4) == 0x20000000u + SAT_LOW + 64);
  // Fixed or falling addresses and a requested transfer are refused.
  const uint32_t refused[] = {0x1e01, 0x4e01, 0x9e01, 0x6e01, 0x5c01};
  for (unsigned i = 0; i < 5; ++i)
    assert(put(0xffffff8c, 4, refused[i]) == SH2_UNSUPPORTED);
  assert(put(0xffffff8c, 4, 0) == SH2_OK && put(0xffffff80, 4, SAT_HIGH + 4) == SH2_OK);
  assert(put(0xffffff88, 4, 4) == SH2_OK && put(0xffffff8c, 4, 0x5e01) == SH2_OK);
  // A unit may start at any longword (Mednafen reference; the manual asks for a 16-byte boundary).
  assert(put(0xffffff84, 4, SAT_LOW + 72) == SH2_OK);
  for (unsigned j = 0; j < 64 && get(0xffffff88, 4); ++j)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  assert(!memcmp(m.low + 72, m.high + 4, 16) && !m.low[71] && !m.low[88]);
}

// A slot's playback address runs at its pitch from key on, through each loop mode.
static unsigned slot_address(unsigned mode, unsigned pitch, uint64_t ticks) {
  start();
  assert(put(0x05b00064, 2, 0x1000) == SH2_OK && put(0x05b00066, 2, 0x9000) == SH2_OK);
  assert(put(0x05b00070, 2, pitch) == SH2_OK);
  assert(put(0x05b00060, 2, 0x1800 | mode << 5) == SH2_OK && put(0x05b00408, 2, 3 << 11) == SH2_OK);
  m.now += ticks;
  unsigned value = get(0x05b00408, 2);
  assert((value & 0x7f) == 0x40 && get(0x05b00409, 1) == (value & 255));
  return value >> 7;
}

// SCSP timers count samples: a load of 0xd4 at half rate reaches 0xff after 86
// samples from its next clock, then every 512 while nobody writes it again.
static void sound_timers(void) {
  start();
  const uint64_t sample = SAT_HZ / 44100 + 1;
  assert(put(0x05b0041a, 2, 0x01d4) == SH2_OK && put(0x05b00422, 2, 0x7ff) == SH2_OK);
  m.now += 80 * sample;
  assert(!(get(0x05b00420, 2) & 0x80));
  m.now += 9 * sample;
  assert((get(0x05b00420, 2) & 0x480) == 0x480);
  assert(put(0x05b00422, 2, 0x80) == SH2_OK && !(get(0x05b00420, 2) & 0x80));
  m.now += 500 * sample;
  assert(!(get(0x05b00420, 2) & 0x80));
  m.now += 12 * sample;
  assert(get(0x05b00420, 2) & 0x80);
}

static void slot_monitor(void) {
  const uint64_t half = SAT_HZ / 2; // 22050 samples (0x5622) at 44.1 kHz
  assert(slot_address(1, 0, 0) == 0 && slot_address(1, 0, half) == 5);
  assert(slot_address(1, 0x0800, half) == 2 && slot_address(1, 0x7800, half) == 2);
  assert(slot_address(0, 0, 2 * half) == 2 && slot_address(1, 0, 2 * half) == 2);
  assert(slot_address(2, 0, half) == 4 && slot_address(3, 0, 2 * half) == 7);
  // A new pitch counts from the write. Key off releases, and key on restarts.
  assert(slot_address(1, 0, half) == 5 && put(0x05b00070, 2, 0x7800) == SH2_OK);
  m.now += half;
  assert(get(0x05b00408, 2) >> 7 == 8);
  assert(put(0x05b00060, 2, 0x1020) == SH2_OK && (get(0x05b00408, 2) & 0x7f) == 0x7f);
  assert(put(0x05b00060, 2, 0x1820) == SH2_OK && get(0x05b00408, 2) == 0x40);
  assert(put(0x05b00408, 2, 4 << 11) == SH2_OK && get(0x05b00408, 2) == 0x7f);
}

// Registers a title's startup code clears or polls before taking over.
// The SH-2 DMAC reaches VDP1 and VDP2 through the external bus, including
// through the cache-through alias. Other device addresses stay refused.
static void local_video_dma(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  video.edge = 100;
  assert(put(SAT_HIGH, 4, 0x01234567) == SH2_OK && put(SAT_HIGH + 4, 4, 0x89abcdef) == SH2_OK);
  const uint32_t targets[] = {0x20000000u + SAT_V1, SAT_V2 + 0x100};
  for (unsigned t = 0; t < 2; ++t) {
    assert(put(0xffffff80, 4, SAT_HIGH) == SH2_OK && put(0xffffff84, 4, targets[t]) == SH2_OK);
    assert(put(0xffffff88, 4, 4) == SH2_OK && put(0xffffff8c, 4, 0x5601) == SH2_OK);
    assert(put(0xffffffb0, 4, 9) == SH2_OK);
    for (unsigned j = 0; j < 4096 && get(0xffffff88, 4); ++j)
      assert(sat_run(&m, 1) == SH2_BUDGET);
    assert(!get(0xffffff88, 4) && (get(0xffffff8c, 4) & 2));
    assert(get(targets[t], 4) == 0x01234567 && get(targets[t] + 4, 4) == 0x89abcdef);
    assert(put(0xffffff8c, 4, 0) == SH2_OK && put(0xffffffb0, 4, 0) == SH2_OK);
  }
  // A register-file upload also writes the reserved word after VCNT.
  assert(put(SAT_TVMD + 12, 2, 0x100) == SH2_OK && get(SAT_TVMD + 12, 2) == 0x100);
  // A longword register access is two word accesses, high word first.
  assert(put(SAT_TVMD + 0x10, 4, 0xffffeeee) == SH2_OK && get(SAT_TVMD + 0x10, 2) == 0xffff &&
         get(SAT_TVMD + 0x12, 2) == 0xeeee && get(SAT_TVMD + 0x10, 4) == 0xffffeeee);
  assert(put(0xffffff84, 4, SAT_SCU) == SH2_OK && put(0xffffff88, 4, 1) == SH2_OK);
  assert(put(0xffffff8c, 4, 0x5601) == SH2_OK && put(0xffffffb0, 4, 1) == SH2_OK);
  sh2_stop result = SH2_BUDGET;
  for (unsigned j = 0; j < 64 && result == SH2_BUDGET; ++j)
    result = sat_run(&m, 1);
  assert(result == SH2_BUS_ERROR);
}

static void startup_registers(void) {
  start();
  assert(put(0xfffffe71, 1, 0) == SH2_OK && put(0xfffffe72, 1, 0) == SH2_OK);
  assert(get(0xfffffe71, 1) == 0 && put(0xfffffe72, 1, 1) == SH2_UNSUPPORTED);
  // A place without a register: counted, and nothing else.
  const uint64_t before = m.ignored;
  assert(put(0xffffffb8, 4, 1) == SH2_OK && m.ignored == before + 1);
  assert(!get(0xffffffb8, 4));
  assert(put(0xffffffec, 4, 0xa55a007c) == SH2_OK && get(0xffffffec, 4) == 0x7c);
  assert(put(0xffffffec, 4, 0xa55a007d) == SH2_UNSUPPORTED);
  assert((get(0xfffffee0, 2) & 0x8000) && get(0xfffffee0, 1) == 0x80);
  m.smpc.reset_pressed = 1;
  assert(!(get(0xfffffee0, 2) & 0x8000));
  m.smpc.reset_pressed = 0;
  command(0); // MSHON completes without effect on the running master.
  assert(!m.chip[0].held);
  // The DSP program port stores at the program counter and wraps.
  assert(put(SAT_SCU + 0x80, 4, 0x8000) == SH2_OK);
  for (unsigned i = 0; i < 3; ++i)
    assert(put(SAT_SCU + 0x84, 4, i + 1) == SH2_OK);
  assert(m.dsp.loaded == 3 && m.dsp.pc == 3 && m.dsp.program[2] == 3);
  assert(put(SAT_SCU + 0x80, 4, 0) == SH2_OK);
  for (unsigned i = 0; i < 256; ++i)
    assert(put(SAT_SCU + 0x84, 4, 0xf0000000u) == SH2_OK);
  assert(m.dsp.loaded == 256 && m.dsp.pc == 3 && m.dsp.program[0] == 0xf0000000u);
  // Sound DSP TEMP and MEMS store; MIXS and beyond are refused.
  assert(put(0x05b00c00, 4, 0x12345678) == SH2_OK && get(0x05b00c00, 4) == 0x12345678);
  assert(put(0x05b00e7c, 4, 7) == SH2_OK && get(0x05b00e7c, 4) == 7);
  assert(put(0x05b00e80, 2, 0) == SH2_OK && put(0x05b00ee4, 2, 0) == SH2_BUS_ERROR);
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
  // The buffer on display is cleared over its field, with the registers of the last change.
  memset(video.fb, 0x55, sizeof video.fb);
  assert(put(SAT_PTMR + 2, 2, 0x801f) == SH2_OK && put(SAT_PTMR + 6, 2, 0) == SH2_OK);
  for (unsigned field = 0; field < 3; ++field)
    do
      assert(sat_video_edge(&video) == SH2_OK);
    while (video.line || video.hblank);
  assert(video.fb[video.front ^ 1][0] == 0x80);
  // A title asks for the clearing in the interrupt that begins the blank, takes it back in the one
  // that ends it, and asks for the change there: both happen before the next picture.
  assert(put(SAT_PTMR - 2, 2, 2) == SH2_OK && put(SAT_PTMR - 2, 2, 3) == SH2_OK);
  do
    assert(sat_video_edge(&video) == SH2_OK);
  while (video.line != 224);
  const unsigned shown = video.front;
  assert(video.pending & 1);
  memset(video.fb, 0x55, sizeof video.fb);
  assert(put(SAT_PTMR - 4, 2, 8) == SH2_OK);
  do
    assert(sat_video_edge(&video) == SH2_OK);
  while (video.line != 262);
  assert(video.pending & 2 && video.front == shown && video.fb[shown][0] == 0x55);
  assert(put(SAT_PTMR - 4, 2, 0) == SH2_OK && put(SAT_PTMR - 2, 2, 3) == SH2_OK);
  do
    assert(sat_video_edge(&video) == SH2_OK);
  while (video.line);
  assert(video.front != shown && video.fb[shown][0] == 0x80 && video.fb[video.front][0] == 0x55);
  assert(put(SAT_PTMR - 2, 2, 0) == SH2_OK);
  assert(put(SAT_V1, 2, 8) == SH2_OK && put(SAT_V1 + 12, 2, 2) == SH2_OK);
  assert(put(SAT_V1 + 20, 2, 5) == SH2_OK);
  assert(put(SAT_V1 + 32, 2, 4) == SH2_OK && put(SAT_V1 + 36, 2, 0x5c0) == SH2_OK);
  assert(put(SAT_V1 + 38, 2, 0x83e0) == SH2_OK && put(SAT_V1 + 48, 2, 7) == SH2_OK);
  assert(put(SAT_V1 + 52, 2, 7) == SH2_OK && put(SAT_V1 + 54, 2, 1) == SH2_OK);
  assert(put(SAT_V1 + 58, 2, 1) == SH2_OK && put(SAT_V1 + 64, 2, 0x8000) == SH2_OK);
  assert(put(SAT_PTMR, 2, 1) == SH2_OK);
  advance_draw(2);
  for (unsigned x = 0; x < 8; ++x)
    assert(get(SAT_FB + 2 * x, 2) == (x == 2 || x == 4 ? 0x83e0u : 0x801fu));
  assert(get(SAT_FB + 16, 2) == 0x5555 && get(SAT_FB + 1024, 2) == 0x5555);
}

// Refresh ticks applied at once end where they end one by one, matches included.
static void refresh_ticks(void) {
  start();
  sat_chip *a = &m.chip[0], *b = &m.chip[1];
  for (unsigned i = 0; i < 2000; ++i) {
    a->io.rtcsr = 8, a->io.rtcor = (uint16_t)(i * 37 & 255),
    a->io.rtcnt = (uint16_t)(i * 101 & 255);
    a->io.refresh_due = 100;
    b->io.rtcsr = a->io.rtcsr, b->io.rtcor = a->io.rtcor, b->io.rtcnt = a->io.rtcnt,
    b->io.refresh_due = 100;
    const uint64_t until = 90 + i * 7 % 3000;
    sat_chip_skip(a, until);
    while (b->io.refresh_due <= until)
      assert(sat_chip_edge(b, b->io.refresh_due) == SH2_OK);
    assert(a->io.rtcnt == b->io.rtcnt && a->io.rtcsr == b->io.rtcsr &&
           a->io.refresh_due == b->io.refresh_due);
  }
}

static void clocks(void) {
  start();
  m.chip[0].external_clock = 1;
  assert(put(0xfffffe16, 1, 3) == SH2_OK);
  assert(put(0xfffffe14, 2, 2) == SH2_OK);
  assert(sat_timer_pulse(m.chip) == SH2_OK && get(0xfffffe12, 2) == 1);
  assert(sat_timer_pulse(m.chip) == SH2_OK && (get(0xfffffe11, 1) & 8));
  // An interrupt between a loop's read and its write reads the flags too and writes them back.
  // The loop still clears the flag it saw, once: raised again, it must be read again.
  assert(put(0xfffffe11, 1, 0x8e) == SH2_OK && (m.chip[0].io.flags & 8));
  assert(put(0xfffffe11, 1, 0) == SH2_OK && !(m.chip[0].io.flags & 8));
  assert(put(0xfffffe12, 2, 1) == SH2_OK && sat_timer_pulse(m.chip) == SH2_OK);
  assert(put(0xfffffe11, 1, 0) == SH2_OK && (m.chip[0].io.flags & 8));
  assert(!m.chip[0].io.timer_due);
  assert(get(0x24ffffff, 1) == 255);
  assert(put(0x25b00000, 2, 0x0800) == SH2_OK && put(0x05b003e0, 1, 24) == SH2_OK);
  assert(m.sound_keys == 0x80000001u && get(0x25b003e0, 2) == 0x0800);
  assert(put(0x25b00217, 1, 0x56) == SH2_OK && get(0x05b00216, 2) == 0x56);
  assert(put(0x25b00218, 2, 0) == SH2_BUS_ERROR);
  assert(put(0x25b00000, 1, 0) == SH2_OK && m.sound_keys == 0x80000001u);
  assert(put(0x25b00000, 1, 16) == SH2_OK && m.sound_keys == 0x80000000u);
  command(6);
  assert(!m.sound_held);
  assert(sat_sound_request(&m) == SH2_OK && (get(SAT_SCU + 0xa4, 4) & 64));
  assert(put(SAT_SCU + 0xa4, 4, 0) == SH2_OK && !m.sound_pending);
  assert(put(0x25a00000, 4, 0x12345678) == SH2_OK && get(0x05a00002, 2) == 0x5678);
  command(7);
  assert(m.sound_held);
  m.backup[7] = 19;
  m.smpc.settings[2] = 9;
  command(13);
  assert(m.backup[7] == 19 && m.smpc.settings[2] == 9 && m.chip[1].held);
  start();
  m.now = SAT_HZ / 2 - 1;
  sat_video_init(&video, m.now + 10);
  video.pal = 1;
  m.video = &video;
  command(15);
  assert(video.width == 320 && m.chip[0].cpu.nmi && video.pal && video.lines == 313);
  m.video = NULL;
  m.chip[0].cpu.nmi = 0;
  m.now += m.smpc.hz / 2 - 1;
  assert(put(smpc + 1, 1, 1) == SH2_OK);
  command(16);
  assert(m.smpc.out[7] == 1);
}

static void peripherals(void) {
  start();
  uint8_t device[] = {0x16, 0xff, 0xff, 128, 64, 32, 1};
  for (unsigned i = 0; i < 6; i++)
    assert(sat_device(&m, 0, i, 1, device, 7));
  assert(!sat_device(&m, 1, 0, 0, device, 6));
  assert(put(smpc + 3, 1, 8) == SH2_OK);
  assert(put(SAT_COMREG, 1, 16) == SH2_OK && sat_run(&m, 1) == SH2_BUDGET);
  assert(m.smpc.status == 0xe0 && m.smpc.out[0] == 0x16 && m.smpc.out[31] == 255);
  assert(sat_device(&m, 0, 5, 1, NULL, 0));
  assert(put(smpc + 1, 1, 128) == SH2_OK && sat_run(&m, 1) == SH2_BUDGET);
  assert(m.smpc.status == 128 && m.smpc.out[4] == 0x16 && m.smpc.out[11] == 0xf0);
  assert(put(smpc + 1, 1, 1) == SH2_OK);
  command(16);
  assert(m.smpc.status == 0x60);
  assert(put(smpc + 1, 1, 64) == SH2_OK && !m.smpc.length);
  sat_pad(&m, 0, 1, 0x800);
  sat_pad(&m, 1, 0, 0);
  assert(put(smpc + 1, 1, 0) == SH2_OK);
  command(16);
  assert(m.smpc.status == 0xc0 && m.smpc.out[0] == 0xf1 && m.smpc.out[2] == 0xf7);
}

static void concurrent(void) {
  start();
  for (unsigned i = 0; i < 3; i++) {
    unsigned base = SAT_SCU + 32 * (2 - i);
    m.cartridge[i * 4] = (uint8_t)(i + 10);
    assert(put(base, 4, SAT_ABUS + i * 4) == SH2_OK);
    assert(put(base + 4, 4, SAT_HIGH + 32 * i) == SH2_OK);
    assert(put(base + 8, 4, 8) == SH2_OK && put(base + 12, 4, 3) == SH2_OK);
    assert(put(base + 20, 4, 0x10107) == SH2_OK && put(base + 16, 4, 0x101) == SH2_OK);
  }
  assert(get(SAT_SCU + 0x7c, 4) == 0x1110);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.high[64] == 12 && !m.high[0]);
  assert(sat_run(&m, 8) == SH2_BUDGET);
  assert(get(SAT_SCU + 0xa4, 4) == 0xe00 && get(SAT_SCU + 4, 4) == SAT_HIGH + 80);
  for (unsigned i = 0; i < 3; i++)
    assert(m.high[32 * i] == i + 10 && m.high[32 * i + 8] == i + 10);
  assert(put(SAT_SCU + 0xa4, 4, 0x400) == SH2_OK && get(SAT_SCU + 0xa4, 4) == 0x400);
}

static void firmware_frame(void) {
  static const uint8_t rom[SAT_ROM_SIZE] = {0};
  start();
  sh2_state *cpu = &m.chip[0].cpu;
  cpu->vbr = SAT_HIGH;
  assert(put(SAT_HIGH + 0x100, 4, 0x20000200) == SH2_OK);
  cpu->r[15] = SAT_HIGH + 0x20000;
  assert(sh2_enter(cpu, 64, 0xa000, 15, SH2_FRAME_ERROR, 9) == SH2_FRAME_ERROR);
  m.rom = rom;
  m.firmware_image = cpu->image;
  cpu->r[15] = SAT_HIGH + 4;
  assert(sh2_enter(cpu, 64, 0xa000, 15, SH2_FRAME_ERROR, 9) == SH2_FRAME_ERROR);
  assert(!get(SAT_HIGH, 4) && !cpu->cycles);
  cpu->r[15] = SAT_HIGH + 0x20000;
  assert(sh2_enter(cpu, 64, 0xa000, 15, SH2_FRAME_ERROR, 9) == SH2_EVENT);
  assert(cpu->pc == 0x20000200 && cpu->r[15] == SAT_HIGH + 0x1fff8);
  assert(get(cpu->r[15], 4) == 0xa000);
}

static void scu_pins(void) {
  for (unsigned i = 0; i < 2; ++i) {
    start();
    unsigned vector = i ? 0x4c : 0x48;
    unsigned bit = 1u << (vector - 0x40);
    assert(put(SAT_LOW + 4 * vector, 4, 0xa002) == SH2_OK);
    sat_pad_interrupt(&m);
    sat_dma_illegal(&m);
    assert(get(SAT_SCU + 0xa4, 4) == 0x1100 && sat_run(&m, 1) == SH2_SLEEPING);
    assert(put(SAT_SCU + 0xa4, 4, bit) == SH2_OK && get(SAT_SCU + 0xa4, 4) == bit);
    assert(put(SAT_SCU + 0xa0, 4, 0) == SH2_OK);
    assert(sat_run(&m, 1) == SH2_BUDGET && m.chip[0].cpu.pc == 0xa002);
    assert(((m.chip[0].cpu.sr >> 4) & 15) == (i ? 3u : 8u) && !get(SAT_SCU + 0xa4, 4));
  }
}

static void reset_switch(void) {
  start();
  sat_reset_button(&m, 1);
  assert(!m.chip[0].cpu.nmi);
  command(0x19);
  sat_reset_button(&m, 1);
  assert(!m.chip[0].cpu.nmi);
  sat_reset_button(&m, 0);
  sat_reset_button(&m, 1);
  assert(m.chip[0].cpu.nmi && !m.chip[1].cpu.nmi);
}

// A DMAC beat with no free VDP2 slot waits for the blanking edge and moves just
// after it, although on-chip events of that tick run before the edge.
static void dmac_waits_for_blank(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  assert(put(SAT_TVMD, 2, 0x8000) == SH2_OK && put(SAT_TVMD + 16, 4, 0xffffffff) == SH2_OK);
  while (video.hblank || video.line >= video.height)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  assert(put(SAT_HIGH, 4, 0x12345678) == SH2_OK);
  assert(put(0xffffff80, 4, SAT_HIGH) == SH2_OK && put(0xffffff84, 4, SAT_V2) == SH2_OK);
  assert(put(0xffffff88, 4, 1) == SH2_OK && put(0xffffff8c, 4, 0x5a01) == SH2_OK);
  assert(put(0xffffffb0, 4, 1) == SH2_OK);
  const uint64_t edge = video.edge;
  assert(edge > m.now);
  sh2_stop result = SH2_BUDGET;
  while (result == SH2_BUDGET && !video.v2[3])
    result = sat_run(&m, 1);
  assert(result == SH2_BUDGET && video.hblank && m.now == edge + 1 && video.v2[0] == 0x12);
}

static void indirect_upload(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  assert(put(SAT_TVMD, 2, 0x8001) == SH2_OK && put(SAT_TVMD + 16, 2, 0xfffe) == SH2_OK);
  assert(put(SAT_TVMD + 18, 2, 0xffff) == SH2_OK);
  assert(put(SAT_LOW, 4, 0x12345678) == SH2_OK);
  const unsigned table[] = {8, SAT_V2, SAT_LOW, 4, SAT_CRAM, 0x80000000u | SAT_LOW};
  for (unsigned i = 0; i < 6; ++i)
    assert(put(SAT_HIGH + 4 * i, 4, table[i]) == SH2_OK);
  assert(put(SAT_SCU + 4, 4, SAT_HIGH) == SH2_OK && put(SAT_SCU + 12, 4, 0x102) == SH2_OK);
  assert(put(SAT_SCU + 20, 4, 0x1000107) == SH2_OK && put(SAT_SCU + 16, 4, 0x101) == SH2_OK);
  assert(put(SAT_HIGH + 16, 4, 0) == SH2_OK);
  assert(sat_run(&m, 2) == SH2_BUDGET && !video.v2[0] && m.dma.due == 3);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.now == 3 && video.v2[0] == 0x12);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.dma.due == 11);
  assert(sat_run(&m, 3) == SH2_BUDGET && get(SAT_CRAM, 4) == 0x12345678);
  assert(get(SAT_SCU + 4, 4) == SAT_HIGH + 24 && m.dma.pending);
}

// Level-1 indirect with ADD=1 writes B-bus spans like ADD=2. A work RAM
// destination (cartridge copy) still requires ADD=2.
// An indirect table may run past 32 entries before its end flag.
static void indirect_long_table(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  for (unsigned i = 0; i < 40; ++i) {
    assert(put(SAT_LOW + 4 * i, 4, 0x1000 + i) == SH2_OK);
    assert(put(SAT_HIGH + 12 * i, 4, 4) == SH2_OK);
    assert(put(SAT_HIGH + 12 * i + 4, 4, SAT_V1 + 4 * i) == SH2_OK);
    assert(put(SAT_HIGH + 12 * i + 8, 4, (i == 39 ? 0x80000000u : 0) | (SAT_LOW + 4 * i)) ==
           SH2_OK);
  }
  assert(put(SAT_SCU + 36, 4, SAT_HIGH) == SH2_OK && put(SAT_SCU + 44, 4, 0x102) == SH2_OK);
  assert(put(SAT_SCU + 52, 4, 0x1000107) == SH2_OK && put(SAT_SCU + 48, 4, 0x101) == SH2_OK);
  for (unsigned j = 0; j < 400 && !m.dma.pending; ++j)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  for (unsigned i = 0; i < 40; ++i)
    assert(get(SAT_V1 + 4 * i, 4) == 0x1000 + i);
}

static void indirect_halfwords(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  assert(put(SAT_LOW, 4, 0x12345678) == SH2_OK && put(SAT_LOW + 4, 4, 0x9abcdef0) == SH2_OK);
  const unsigned table[] = {8, SAT_V1 + 64, 0x80000000u | SAT_LOW};
  for (unsigned i = 0; i < 3; ++i)
    assert(put(SAT_HIGH + 4 * i, 4, table[i]) == SH2_OK);
  assert(put(SAT_SCU + 36, 4, SAT_HIGH) == SH2_OK && put(SAT_SCU + 44, 4, 0x101) == SH2_OK);
  assert(put(SAT_SCU + 52, 4, 0x1000107) == SH2_OK && put(SAT_SCU + 48, 4, 0x101) == SH2_OK);
  for (unsigned j = 0; j < 64 && !m.dma.pending; ++j)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  assert(get(SAT_V1 + 64, 4) == 0x12345678 && get(SAT_V1 + 68, 4) == 0x9abcdef0);
  // A halfword-aligned 30-byte span through the cache-through alias.
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  for (unsigned i = 0; i < 32; ++i)
    assert(put(SAT_LOW + i, 1, i + 1) == SH2_OK);
  const unsigned odd[] = {30, 0x20000000u + SAT_V1 + 0x62, 0x80000000u | (SAT_LOW + 2)};
  for (unsigned i = 0; i < 3; ++i)
    assert(put(SAT_HIGH + 4 * i, 4, odd[i]) == SH2_OK);
  assert(put(SAT_SCU + 36, 4, SAT_HIGH) == SH2_OK && put(SAT_SCU + 44, 4, 0x101) == SH2_OK);
  assert(put(SAT_SCU + 52, 4, 0x1000107) == SH2_OK && put(SAT_SCU + 48, 4, 0x101) == SH2_OK);
  for (unsigned j = 0; j < 64 && !m.dma.pending; ++j)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  assert(!get(SAT_V1 + 0x60, 2) && !get(SAT_V1 + 0x80, 2));
  for (unsigned i = 0; i < 30; ++i)
    assert(video.v1[0x62 + i] == i + 3);
  start();
  m.cartridge[0] = 1;
  const unsigned copy[] = {4, SAT_HIGH + 64, 0x80000000u | SAT_ABUS};
  for (unsigned i = 0; i < 3; ++i)
    assert(put(SAT_HIGH + 4 * i, 4, copy[i]) == SH2_OK);
  assert(put(SAT_SCU + 36, 4, SAT_HIGH) == SH2_OK && put(SAT_SCU + 44, 4, 0x101) == SH2_OK);
  assert(put(SAT_SCU + 52, 4, 0x1000107) == SH2_OK);
  assert(put(SAT_SCU + 48, 4, 0x101) == SH2_OK && m.dma.remaining == 4);
}

static void upload(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  assert(put(SAT_LOW, 4, 0x01020304) == SH2_OK && put(SAT_LOW + 4, 4, 0x05060708) == SH2_OK);
  assert(put(SAT_SCU, 4, SAT_LOW) == SH2_OK && put(SAT_SCU + 4, 4, SAT_V2 + 524284) == SH2_OK);
  assert(put(SAT_SCU + 8, 4, 8) == SH2_OK && put(SAT_SCU + 12, 4, 0x102) == SH2_OK);
  assert(put(SAT_SCU + 16, 4, 0x101) == SH2_BAD_INPUT && !m.dma.remaining);
  assert(put(SAT_SCU + 4, 4, SAT_V2) == SH2_OK && put(SAT_SCU + 16, 4, 0x101) == SH2_OK);
  assert(sat_run(&m, 4) == SH2_BUDGET && m.dma.pending);
  assert(get(SAT_V2, 4) == 0x01020304 && get(SAT_V2 + 4, 4) == 0x05060708);
}
static void v1_formats(void) {
  start();
  m.video = &video;
  for (unsigned fmt = 0; fmt < 6; fmt++) {
    sat_video_init(&video, 0);
    assert(put(SAT_V1 + 4, 2, fmt * 8) == SH2_OK);
    assert(put(SAT_V1 + 6, 2, fmt == 1 ? 32 : 256) == SH2_OK);
    assert(put(SAT_V1 + 8, 2, 64) == SH2_OK && put(SAT_V1 + 10, 2, 257) == SH2_OK);
    assert(put(SAT_V1 + 32, 2, 32768) == SH2_OK);
    assert(put(SAT_V1 + 258, 2, 0x8123) == SH2_OK);
    if (fmt < 2)
      assert(put(SAT_V1 + 512, 2, 0x1ff2) == SH2_OK);
    else if (fmt < 5)
      assert(put(SAT_V1 + 512, 4, 0x01ffff02) == SH2_OK);
    else {
      assert(put(SAT_V1 + 512, 4, 0x80017fff) == SH2_OK);
      assert(put(SAT_V1 + 516, 4, 0x7fff8002) == SH2_OK);
    }
    assert(put(SAT_PTMR, 2, 1) == SH2_OK);
    advance_draw(1);
    assert(get(SAT_PTMR + 16, 2) == 4);
    assert(get(SAT_FB, 2) == (fmt == 1 ? 0x8123u : fmt == 5 ? 0x8001u : 257u));
    assert(get(SAT_FB + 6, 2) == 0);
    assert(put(SAT_PTMR + 8, 2, 1) == SH2_OK && !video.done && !video.drawn);
  }
  sat_video_init(&video, 0);
  assert(put(SAT_V1, 2, 0xa01) == SH2_OK && put(SAT_V1 + 4, 2, 0xac) == SH2_OK);
  assert(put(SAT_V1 + 8, 2, 64) == SH2_OK && put(SAT_V1 + 10, 2, 257) == SH2_OK);
  assert(put(SAT_V1 + 12, 2, 3) == SH2_OK && put(SAT_V1 + 16, 2, 4) == SH2_OK);
  assert(put(SAT_V1 + 28, 2, 32) == SH2_OK && put(SAT_V1 + 32, 2, 32768) == SH2_OK);
  for (unsigned i = 0; i < 8; i++)
    assert(put(SAT_V1 + 512 + i * 2, 2, 0x8001) == SH2_OK);
  assert(put(SAT_V1 + 256, 4, 0x4210421e) == SH2_OK && put(SAT_V1 + 260, 4, 0x421e4210) == SH2_OK);
  assert(put(SAT_PTMR, 2, 1) == SH2_OK);
  advance_draw(1);
  // Five places of the change from 16 to 30, each at its middle.
  for (unsigned i = 0; i < 7; ++i)
    assert(get(SAT_FB + 2 * i, 2) == (i % 6 ? 0x8000u + 3 * i - 1 : 0));
  assert(put(SAT_FB, 2, 0xffff) == SH2_OK && get(SAT_FB, 2) == 65535);
}
static void indexed_frame(void) {
  start();
  m.video = &video;
  sat_video_init(&video, 0);
  assert(put(SAT_PTMR - 4, 2, 1) == SH2_OK);
  assert(put(SAT_V1, 2, 6) == SH2_OK && put(SAT_V1 + 6, 2, 0x34) == SH2_OK);
  assert(put(SAT_V1 + 4, 2, 0xc0) == SH2_OK);
  assert(put(SAT_V1 + 12, 2, 700) == SH2_OK && put(SAT_V1 + 16, 2, 703) == SH2_OK);
  assert(put(SAT_V1 + 32, 2, 32768) == SH2_OK && put(SAT_PTMR, 2, 1) == SH2_OK);
  advance_draw(1);
  assert(get(SAT_FB + 700, 4) == 0x34343434);
  assert(put(SAT_PTMR + 8, 2, 1) == SH2_OK);
  assert(put(SAT_PTMR - 4, 2, 3) == SH2_OK);
  assert(put(SAT_V1 + 12, 2, 511) == SH2_OK && put(SAT_V1 + 16, 2, 511) == SH2_OK);
  assert(put(SAT_V1 + 14, 2, 511) == SH2_OK && put(SAT_V1 + 18, 2, 511) == SH2_OK);
  assert(put(SAT_PTMR, 2, 1) == SH2_OK);
  advance_draw(1);
  assert(get(SAT_FB + 262143, 1) == 0x34);
}
static void reg16(unsigned offset, unsigned value) {
  assert(put(SAT_TVMD + offset, 2, value) == SH2_OK);
}
static void row(void) {
  video.hblank = 0;
  video.line = 0;
  assert(sat_video_edge(&video) == SH2_OK);
}
static void v2_formats(void) {
  start();
  m.video = &video;
  sat_video_init(&video, 0);
  reg16(0, 0x8000);
  reg16(32, 4);
  reg16(0xfa, 3);
  assert(put(SAT_V2, 4, 1) == SH2_OK && put(SAT_V2 + 32, 1, 0x12) == SH2_OK);
  assert(put(SAT_CRAM + 2, 2, 31) == SH2_OK && put(SAT_CRAM + 4, 2, 992) == SH2_OK);
  row();
  assert(video.width == 320 && shown(&video, 0, 0) == 31 && shown(&video, 0, 1) == 992);
  video.fb[video.front][0] = 7;
  video.fb[video.front][1] = 254;
  reg16(0xe2, 4);
  reg16(0xf0, 2);
  row();
  assert(shown(&video, 0, 0) == 31);
  reg16(0xf0, 3);
  row();
  assert(shown(&video, 0, 0) == 15);
  reg16(0xe2, 0);
  row();
  assert(shown(&video, 0, 0) == 31);
  reg16(0xe0, 2);
  video.fb[video.front][0] = 0x80;
  video.fb[video.front][1] = 2;
  row();
  assert(shown(&video, 0, 0) == 480); // shadow the green sprite itself
  video.fb[video.front][1] = 0;
  reg16(0xe2, 4);
  row();
  assert(shown(&video, 0, 0) == 31);
  reg16(0xe2, 0x104);
  reg16(0x110, 4);
  reg16(0x114, 0x1f0);
  row();
  assert(shown(&video, 0, 0) == 14); // (31 - 2) / 2
  reg16(0x110, 0);
  reg16(0x114, 0);
  reg16(0xe2, 4);
  video.fb[video.front][0] = 0x87;
  video.fb[video.front][1] = 254;
  row();
  assert(shown(&video, 0, 0) == 15);
  reg16(0xe0, 0);
  reg16(0xe2, 0);
  video.fb[video.front][0] = video.fb[video.front][1] = 0;
  reg16(0xf0, 0);
  reg16(0x90, 1);
  row();
  assert(shown(&video, 0, 0) == 992);
  reg16(0x10, 0xffff);
  reg16(0x12, 0xffff);
  row();
  assert(!shown(&video, 0, 0));
  reg16(0x10, 0x26ff);
  row();
  assert(shown(&video, 0, 0) == 992);
  reg16(0x10, 0x2604);
  reg16(0x12, 0xefff);
  reg16(0x20, 1);
  reg16(0xf8, 1);
  reg16(0x28, 0x32);
  assert(put(SAT_V2, 4, 0x801f83e0) == SH2_OK);
  row();
  assert(shown(&video, 0, 1) == 992);
  reg16(0x110, 1);
  reg16(0x114, 8);
  row();
  assert(shown(&video, 0, 1) == 993);
  reg16(0x110, 0);
  reg16(0x28, 0x42);
  assert(put(SAT_V2, 4, 0x80f80000) == SH2_OK);
  row();
  assert(shown(&video, 0, 0) == 31744);
  reg16(0x20, 16);
  reg16(0xfc, 2);
  reg16(0x2a, 0x3200);
  reg16(14, 3); // the first bank holds its characters
  reg16(0xbe, 4096);
  const unsigned offsets[] = {16, 20, 28, 44, 76, 80};
  for (unsigned i = 0; i < 6; i++)
    assert(put(SAT_V2 + 8192 + offsets[i], 4, 65536) == SH2_OK);
  assert(put(SAT_V2, 4, 0x801f83e0) == SH2_OK);
  row();
  assert(shown(&video, 0, 0) == 31 && shown(&video, 0, 1) == 992);
  // Negative X scale walks backward from the rightmost source dot.
  assert(put(SAT_V2 + 8192 + 76, 4, 0xffff0000) == SH2_OK);
  assert(put(SAT_V2 + 1022, 2, 0xfc00) == SH2_OK);
  row();
  assert(shown(&video, 0, 1) == 31744);
  reg16(0x3a, 0x800);
  row();
  assert(shown(&video, 0, 1) == 0);
  reg16(0x3a, 0);
  assert(put(SAT_V2 + 8192 + 76, 4, 65536) == SH2_OK);
  assert(put(SAT_V2 + 8192 + 28, 4, 0) == SH2_OK && put(SAT_V2 + 8192 + 44, 4, 0) == SH2_OK);
  assert(put(SAT_V2 + 8192 + 32, 4, 0xffff0000) == SH2_OK &&
         put(SAT_V2 + 8192 + 40, 4, 65536) == SH2_OK);
  assert(put(SAT_V2 + 1024, 2, 0xffff) == SH2_OK);
  row();
  assert(shown(&video, 0, 1) == 32767);
}

static void rotated_frame(void) {
  start();
  m.video = &video;
  for (unsigned indexed = 0; indexed < 2; ++indexed) {
    sat_video_init(&video, 0);
    reg16(0, 0x8001);
    reg16(0xe0, indexed ? 8 : 32);
    reg16(0xf0, 1);
    reg16(0xbe, 4096);
    assert(put(SAT_PTMR - 4, 2, 2 + indexed) == SH2_OK);
    // Each output column advances down one source row, starting at
    // the final column via a negative half-pixel origin.
    assert(put(SAT_V2 + 8192, 4, 0xffff8000) == SH2_OK);
    assert(put(SAT_V2 + 8192 + 24, 4, 65536) == SH2_OK);
    for (unsigned i = 0; i < 4; i++) {
      unsigned off = (i * 512 + 511) * (indexed ? 1 : 2);
      if (indexed) {
        video.fb[0][off] = (uint8_t)(i + 1);
        assert(put(SAT_CRAM + 2 * (i + 1), 2, i + 1) == SH2_OK);
      } else {
        video.fb[0][off] = 128;
        video.fb[0][off + 1] = (uint8_t)(i + 1);
      }
    }
    row();
    for (unsigned i = 0; i < 4; i++)
      assert(shown(&video, 0, i) == i + 1);
  }
}

static void fields(void) {
  // Non-interlaced ODD still alternates each field.
  start();
  m.video = &video;
  sat_video_init(&video, 0);
  reg16(0, 0x8000);
  for (unsigned f = 0; f < 2; ++f) {
    unsigned odd = get(SAT_TVMD + 4, 2) & 2, field = video.field;
    for (unsigned guard = 0; video.field == field; ++guard)
      assert(guard < 4 * SAT_LINES && sat_video_edge(&video) == SH2_OK);
    assert((get(SAT_TVMD + 4, 2) & 2) == (odd ^ 2));
  }
  start();
  m.video = &video;
  sat_video_init(&video, 0);
  video.pal = 1;
  reg16(0, 0x80e3);
  reg16(0x20, 1);
  reg16(0xf8, 1);
  reg16(14, 0x2000);
  assert(put(SAT_CRAM + 4, 4, 0x00f800f8) == SH2_OK);
  assert(put(SAT_V2, 2, 0x0100) == SH2_OK && put(SAT_V2 + 512, 2, 0x0100) == SH2_OK);
  assert(sat_video_edge(&video) == SH2_OK && video.lines == 313 && video.field == 1);
  assert(video.width == 704 && video.output_height == 512);
  assert(sat_video_edge(&video) == SH2_OK && shown(&video, 1, 0) == 31775 && !shown(&video, 0, 0));
  for (unsigned i = 0; i < 626; i++)
    assert(sat_video_edge(&video) == SH2_OK);
  assert(video.frames == 1 && !video.field && shown(&video, 0, 0) == 31775);
  reg16(0x10, 0x4444);
  reg16(0x12, 0xffff);
  assert(sat_video_edge(&video) == SH2_OK);
  assert(put(SAT_V2, 1, 2) == SH2_TIMING_UNAVAILABLE && video.v2[0] == 1);
  reg16(0x12, 0xefff);
  assert(put(SAT_V2, 1, 2) == SH2_OK && video.v2[0] == 2);
  sat_video_init(&video, 0);
  reg16(0, 0x8001);
  reg16(32, 1);
  reg16(0xf8, 2);
  assert(put(SAT_CRAM + 2, 2, 31) == SH2_OK && put(SAT_CRAM + 4, 2, 992) == SH2_OK);
  assert(put(SAT_V2, 2, 0x0102) == SH2_OK);
  reg16(0x72, 32768);
  reg16(0x78, 0);
  reg16(0x7a, 32768);
  row();
  assert(shown(&video, 0, 0) == 31 && shown(&video, 0, 1) == 992);
  reg16(0x9a, 2);
  reg16(0xa2, 0x100);
  assert(put(SAT_V2 + 512, 4, 65536) == SH2_OK);
  row();
  assert(shown(&video, 0, 0) == 992);
  reg16(0xe0, 0);
  reg16(0xf0, 0x0301);
  video.fb[0][0] = 0x40;
  video.fb[0][1] = 1;
  row();
  assert(shown(&video, 0, 0) == 31);
  reg16(0xec, 0x140);
  // Sprite priority three over green. Test <=, ==, >= and CRAM MSB.
  const unsigned rules[] = {0x200, 0x300, 0x1200, 0x1300, 0x2400, 0x2300, 0x3000};
  for (unsigned i = 0; i < 7; ++i) {
    reg16(0xe0, rules[i]);
    row();
    assert(shown(&video, 0, 0) == (i % 2 ? 1023 : 31));
  }
  assert(put(SAT_CRAM + 2, 2, 0x801f) == SH2_OK);
  row();
  assert(shown(&video, 0, 0) == 1023);
}

// Vertical cell scroll takes a table entry for every access the cycle pattern has: with two a
// column the second holds, and the next column has the third and fourth.
static void cell_scroll(void) {
  start();
  sat_video_init(&video, 0);
  m.video = &video;
  reg16(0, 0x8000);
  reg16(0x20, 1);
  reg16(0x28, 0x12); // a bitmap of 256 colours, 512 dots wide
  reg16(0xf8, 1);
  reg16(0x9a, 1);
  reg16(0x9e, 0x8000);
  for (unsigned i = 1; i < 6; ++i) {
    assert(put(SAT_CRAM + 2 * i, 2, i) == SH2_OK);
    for (unsigned x = 0; x < 16; ++x)
      video.v2[512 * i + x] = (uint8_t)i;
    assert(put(SAT_V2 + 0x10000 + 4 * (i - 1), 4, i << 16) == SH2_OK);
  }
  row();
  assert(shown(&video, 0, 0) == 1 && shown(&video, 0, 8) == 2);
  reg16(0x10, 0x4cc4);
  row();
  assert(shown(&video, 0, 0) == 2 && shown(&video, 0, 7) == 2 && shown(&video, 0, 8) == 4);
}

int main(void) {
  cell_scroll();
  rotated_frame();
  fields();
  clocks();
  refresh_ticks();
  peripherals();
  concurrent();
  firmware_frame();
  scu_pins();
  reset_switch();
  indirect_upload();
  indirect_halfwords();
  indirect_long_table();
  upload();
  indexed_frame();
  v1_formats();
  v2_formats();
  triggered();
  clipping();
  resources();
  startup_registers();
  local_video_dma();
  intback_delay();
  expansion_ram();
  dmac_units();
  slot_monitor();
  sound_timers();
  dmac_waits_for_blank();
  textures();
  input();
  b_bus();
  dma();
  dma_zero();
  rotation_window();
  renderers();
  display();
}
