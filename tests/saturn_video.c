#include "saturn_writer.h"
#include "video.h"
#include <stdio.h>
#include <string.h>

static sat_machine m;
static sat_video v;
static sat_chip *const master = &m.chip[0];

static unsigned read16(unsigned address) {
  uint32_t data;
  assert(sat_bus(master, address, 2, 0, &data) == SH2_OK);
  return data;
}

// The colour a dot shows, five bits a channel.
static unsigned shown(const sat_video *v, unsigned y, unsigned x) {
  const unsigned c = v->frame[y][x];
  return (c >> 3 & 31) | (c >> 6 & 0x3e0) | (c >> 9 & 0x7c00);
}

static void boot(void) {
  const sat_vector vectors[] = {{7, 0xa000, 0x06100000, SAT_LOW, 0, 0, 0},
                                {2, 0x8000, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  assert(sat_init(&m, vectors, SAT_HZ) == SH2_OK);
  sat_video_init(&v, 0);
  m.video = &v;
  master->cpu.sleeping = 1;
}

static void step(void) { assert(sat_run(&m, 1) == SH2_BUDGET); }

static void interrupt(unsigned vector) {
  uint32_t handler = 0xa010;
  assert(sat_bus(master, SAT_LOW + 4 * vector, 4, 1, &handler) == SH2_OK);
  v.enabled = 1u << (vector - SAT_VIN);
  unsigned before = master->cpu.r[9];
  for (unsigned i = 0; i < 600 && master->cpu.pc != handler; ++i)
    step();
  assert(master->cpu.pc == handler && !(v.pending & v.enabled));
  for (unsigned i = 0; i < 8 && !master->cpu.sleeping; ++i)
    step();
  assert(master->cpu.sleeping && master->cpu.r[9] == before + 1);
  assert(master->cpu.r[15] == 0x06100000);
  v.enabled = 0;
}

static void cpu_slots(void) {
  boot();
  uint32_t value = 0x8001;
  assert(sat_bus(master, SAT_TVMD, 2, 1, &value) == SH2_OK);
  value = 0xffff;
  assert(sat_bus(master, SAT_TVMD + 16, 2, 1, &value) == SH2_OK);
  assert(sat_bus(master, SAT_TVMD + 18, 2, 1, &value) == SH2_OK);
  step(); // active display
  assert(!v.hblank && v.line < v.height);
  uint64_t now = m.now, edge = v.edge;
  master->cpu.image = 1;
  master->cpu.pc = 0x8004; // MOV.L R1,@R3
  master->cpu.r[1] = 0x12345678;
  master->cpu.r[3] = SAT_V2;
  master->cpu.sleeping = 0;
  step();
  assert(m.now == now && master->ready == edge && master->data_wait == edge - now);
  assert(master->cpu.pc == 0x8004 && !v.v2[0]);
  step();
  assert(v.hblank && !v.v2[0]);
  step();
  assert(master->cpu.pc == 0x8006 && read16(SAT_V2) == 0x1234 && read16(SAT_V2 + 2) == 0x5678);
}

static void timing(void) {
  boot();
  uint32_t value = 0x8030;
  assert(sat_bus(master, SAT_TVMD, 2, 1, &value) == SH2_UNSUPPORTED);
  // A longword write is two word writes; an invalid TVMD high word is refused.
  value = 0x80300000;
  assert(sat_bus(master, SAT_TVMD, 4, 1, &value) == SH2_UNSUPPORTED);
  value = 0x8030;
  assert(sat_bus(master, SAT_CRAM, 1, 1, &value) == SH2_BUS_ERROR);
  assert(sat_bus(master, SAT_V2 + 1, 2, 1, &value) == SH2_BUS_ERROR);
  for (unsigned off = 4; off <= 10; off += off == 4 ? 4 : 2) {
    uint16_t before = read16(SAT_TVMD + off);
    value = 0xffff;
    assert(sat_bus(master, SAT_TVMD + off, 2, 1, &value) == SH2_OK);
    assert(read16(SAT_TVMD + off) == before);
  }
  assert(read16(SAT_TVMD) == 1 && read16(SAT_TVMD + 4) == 12);
  master->cpu.pc = 0xa00c;
  interrupt(SAT_HIN);
  // ODD alternates every field, here non-interlaced too.
  assert(read16(SAT_TVMD + 4) == 6 && v.edge == 1816);
  interrupt(SAT_VIN);
  assert(read16(SAT_TVMD + 4) == 10 && v.line == 224 && v.frames == 1);
  // The blank ends for the program a line before the picture begins.
  interrupt(SAT_VOUT);
  assert(read16(SAT_TVMD + 4) == 10 && v.line == 262 && v.edge == 262 * 1816 + 1408);
}

static void long_list(void) {
  boot();
  uint32_t trigger = 1;
  for (unsigned i = 0; i < 800; ++i)
    v.v1[32 * i] = 0x40; // skipped command
  v.v1[32 * 800] = 0x50; // cycle back to zero
  v.edge = UINT64_MAX;
  assert(sat_bus(master, SAT_PTMR, 2, 1, &trigger) == SH2_OK);
  // Drawn once, and then never reported as done.
  for (unsigned i = 0; i < 810; ++i)
    assert(sat_video_edge(&v) == SH2_OK);
  assert(v.done && !v.drawn && !(v.pending & (1u << (SAT_DRAW - SAT_VIN))) && v.cursor == 801);
  // Until the program ends the list: the chip reads it anew.
  v.v1[32 * 800] = 0x80;
  while (v.done)
    assert(sat_video_edge(&v) == SH2_OK);
  assert(v.drawn && (v.pending & (1u << (SAT_DRAW - SAT_VIN))) && v.cursor == 800);
  assert(sat_bus(master, SAT_PTMR, 2, 1, &trigger) == SH2_OK);
  assert(v.list[800].address == 3200 && v.list[800].bytes[0] == 128);
  // The change of the field takes the buffer, done with or not: nothing is left to finish.
  const unsigned front = v.front;
  v.line = v.lines - 1, v.hblank = 0, v.edge = v.done + 100;
  while (v.line)
    assert(sat_video_edge(&v) == SH2_OK);
  assert(v.cursor && v.cursor < 800 && !v.done && !v.drawn && !v.before && v.front != front);
  // Done in time, it is the picture's own mark after the change.
  assert(sat_bus(master, SAT_PTMR, 2, 1, &trigger) == SH2_OK);
  while (v.line || v.hblank || !v.before)
    assert(sat_video_edge(&v) == SH2_OK);
  uint32_t ended;
  assert(sat_bus(master, SAT_PTMR + 12, 2, 0, &ended) == SH2_OK && ended == 1 && v.front == front);
}

static void invalid(void) {
  boot();
  uint32_t trigger = 1;
  static uint8_t before[sizeof v.fb];
  memset(v.fb, 0x55, sizeof v.fb);
  memcpy(before, v.fb, sizeof before);
  // The chip draws whatever a command says. Only a command that is none is refused, before
  // anything is erased.
  const unsigned invalid[] = {0x000c, 0x000f};
  for (unsigned i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
    uint32_t cmd = invalid[i];
    assert(sat_bus(master, SAT_V1, 2, 1, &cmd) == SH2_OK);
    uint32_t color = 1; // an all-zero command would read as never written
    assert(sat_bus(master, SAT_V1 + 6, 2, 1, &color) == SH2_OK);
    sh2_stop status = sat_bus(master, SAT_PTMR, 2, 1, &trigger);
    assert(status == SH2_UNSUPPORTED);
    assert(!v.done && !v.drawn && !v.pending);
    assert(!memcmp(before, v.fb, sizeof before));
  }
}

static void save(FILE *f) {
  for (unsigned y = 0; y < SAT_HEIGHT; ++y)
    for (unsigned x = 0; x < SAT_WIDTH; ++x) {
      fputc(shown(&v, y, x) >> 8, f);
      fputc(shown(&v, y, x) & 255, f);
    }
}

static void scene(FILE *f, unsigned budget) {
  boot();
  const guest_write background[] = {
      {SAT_PTMR - 2, 2},          {SAT_TVMD, 0x8001},         {SAT_TVMD + 0x20, 3},
      {SAT_TVMD + 0x28, 0x12},    {SAT_TVMD + 0x32, 0x8005},  {SAT_TVMD + 0x44, 0x1010},
      {SAT_TVMD + 0x46, 0x1010},  {SAT_TVMD + 0x70, 511},     {SAT_TVMD + 0x74, 255},
      {SAT_TVMD + 0x80, 511},     {SAT_TVMD + 0x84, 511},     {SAT_TVMD + 0xf8, 0x0202},
      {SAT_TVMD + 0xe0, 0x20},    {SAT_TVMD + 0xf0, 2},       {SAT_CRAM + 510, 31},
      {SAT_CRAM + 36, 992},       {SAT_CRAM + 2, 31744},      {SAT_V2 + 0x1fffe, 0x00ff},
      {SAT_V2, 0x0100},           {SAT_V2 + 2, 0x0101},       {SAT_V2 + 0x20000, 0x1001},
      {SAT_V2 + 0x28020, 0x2222}, {SAT_V2 + 0x28024, 0x2222}, {SAT_V2 + 0x28028, 0x2222}};
  guest(&m, 7, background, sizeof background / sizeof background[0]);
  assert(read16(SAT_TVMD) == 0x8001 && read16(SAT_V2) == 0x0100);
  while (v.frames < 1)
    step();
  assert(shown(&v, 0, 0) == 31 && shown(&v, 1, 1) == 31744 && shown(&v, 1, 2) == 992);
  save(f);

  // System clip links past an unsupported command. A negative-X sprite
  // and a trapezoid share an edge. Texel zero leaves the earlier color.
  // The distorted sprite's zoom-point bits are ignored.
  const guest_write drawing[] = {
      {SAT_V1, 0x1009},       {SAT_V1 + 2, 8},        {SAT_V1 + 20, 5},
      {SAT_V1 + 22, 3},       {SAT_V1 + 32, 4},       {SAT_V1 + 64, 0},
      {SAT_V1 + 68, 0xa8},    {SAT_V1 + 72, 0x40},    {SAT_V1 + 74, 0x102},
      {SAT_V1 + 76, 65534},   {SAT_V1 + 78, 1},       {SAT_V1 + 96, 0xa02},
      {SAT_V1 + 100, 0xa8},   {SAT_V1 + 104, 0x44},   {SAT_V1 + 106, 0x102},
      {SAT_V1 + 108, 1},      {SAT_V1 + 110, 2},      {SAT_V1 + 112, 8},
      {SAT_V1 + 114, 2},      {SAT_V1 + 116, 6},      {SAT_V1 + 118, 4},
      {SAT_V1 + 120, 3},      {SAT_V1 + 122, 4},      {SAT_V1 + 128, 0x8000},
      {SAT_V1 + 516, 0x8001}, {SAT_V1 + 518, 0x8002}, {SAT_V1 + 522, 0x8004},
      {SAT_V1 + 526, 0x8006}, {SAT_V1 + 534, 0x8007}, {SAT_V1 + 536, 0x8008},
      {SAT_V1 + 544, 0x8010}, {SAT_V1 + 548, 0x8012}, {SAT_V1 + 550, 0x8013},
      {SAT_V1 + 552, 0x8014}, {SAT_V1 + 554, 0x8015}, {SAT_PTMR, 1}};
  const unsigned front = v.front;
  guest(&m, 7, drawing, sizeof drawing / sizeof drawing[0]);
  assert(v.done && v.front == front && !read16(SAT_PTMR + 12));
  interrupt(SAT_DRAW);
  assert(read16(SAT_PTMR + 12) == 2 && v.front == front && read16(SAT_FB + 1024) == 0x8001);
  const guest_write show[] = {{SAT_PTMR - 2, 3}};
  guest(&m, 7, show, 1);
  assert(v.front == front);
  while (v.frames < 2)
    assert(sat_run(&m, budget) == SH2_BUDGET);
  assert(v.front != front && !read16(SAT_FB + 1024));
  assert(shown(&v, 1, 1) == 2 && shown(&v, 1, 2) == 992 && shown(&v, 2, 2) == 8);
  save(f);
  const guest_write lower[] = {{SAT_TVMD + 0xf0, 1}};
  guest(&m, 7, lower, 1);
  while (v.frames < 3)
    step();
  assert(shown(&v, 1, 1) == 31744 && shown(&v, 1, 0) == 1);
  // The buffer on display is cleared on request, over the next field: that one still shows it.
  const guest_write erase[] = {{SAT_PTMR - 2, 2}};
  guest(&m, 7, erase, 1);
  while (v.frames < 4)
    step();
  assert(v.front != front && shown(&v, 1, 0) == 1);
  while (v.frames < 5)
    step();
  assert(v.front != front && !shown(&v, 1, 0) && shown(&v, 1, 1) == 31744);
  const guest_write blank[] = {{SAT_TVMD, 1}};
  guest(&m, 7, blank, 1);
  while (v.frames < 6)
    step();
  assert(!shown(&v, 0, 0) && !shown(&v, 1, 1) && !shown(&v, 2, 3));
}

static void place(uint8_t *at, unsigned value) {
  at[0] = (uint8_t)(value >> 8), at[1] = (uint8_t)value;
}
static void reg(unsigned at, unsigned value) { place(v.reg + at, value); }
// The coefficients of a rotation choose the line colour of each dot, though they turn nothing.
static void haze(void) {
  sat_video_init(&v, 0);
  reg(0, 0x8000), reg(0x0e, 0x1331); // coefficients in bank A0, a bitmap in B0
  reg(0x20, 0x10), reg(0x2a, 0x1200), reg(0x3e, 2), reg(0xbc, 1);
  reg(0xa8, 3), reg(0xe8, 0x10), reg(0xec, 0x110), reg(0xfc, 5);
  place(v.v2 + 0x20000 + 92, 1); // one coefficient a dot; the rest stands still
  place(v.v2 + 0x60000, 0x480);
  v.v2[0x40000] = 1;
  for (unsigned i = 0; i < 128; ++i) {
    for (unsigned k = i; k < 320; k += 128)
      v.v2[4 * k] = (uint8_t)i;
    place(v.cram + 2 * (0x480 + i), i);
  }
  for (unsigned chosen = 0; chosen < 2; ++chosen)
    for (v.reference = 0; v.reference < 2; ++v.reference) {
      reg(0xb4, chosen ? 0x10 : 0);
      v.line = 50;
      sat_video_scan(&v);
      for (unsigned x = 0; x < 320; ++x) {
        const unsigned c = chosen ? x & 127 : 0;
        assert(v.frame[50][x] == ((c & 31) << 3 | (c >> 5) << 11));
      }
    }
}
// With double density each field is every other row of the picture, and both show the same line of the sprites' buffer.
static void density(void) {
  for (unsigned wide = 0; wide < 2; ++wide)
    for (v.reference = 0; v.reference < 2;) {
      const int reference = v.reference;
      sat_video_init(&v, 0);
      v.reference = reference;
      reg(0, 0x80c0), reg(0xf0, 7), reg(0xe0, 0x20); // sprites only, in their own colours
      v.tvmr = (uint8_t)wide;
      if (wide) { // 8 bits a dot: colours of the palette
        reg(0xe0, 8);
        place(v.cram + 2, 31);
        v.fb[v.front][50 * 1024 + 9] = 1;
      } else
        place(v.fb[v.front] + 2 * (50 * 512 + 9), 0x801f);
      for (v.field = 0; v.field < 2; ++v.field)
        for (v.line = 0; v.line < 120; ++v.line)
          sat_video_scan(&v);
      for (unsigned y = 0; y < 240; ++y)
        assert(!v.frame[y][9] == (y >> 1 != 50));
      v.reference = reference + 1;
    }
  v.reference = 0;
}
int main(int argc, char **argv) {
  assert(argc == 2);
  density();
  cpu_slots();
  timing();
  long_list();
  invalid();
  haze();
  FILE *f = fopen(argv[1], "wb");
  assert(f);
  scene(f, 1);
  scene(f, 7);
  scene(f, 64);
  assert(!fclose(f));
}
