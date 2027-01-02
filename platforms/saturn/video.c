#include "scene.h"
#include <string.h>

// All addresses
// below are byte offsets. Bus storage is big endian, output is RGB555.
static unsigned word(const uint8_t *p) { return ((unsigned)p[0] << 8) | p[1]; }

static sh2_stop memory(uint8_t *p, unsigned width, int write, uint32_t *value) {
  if (write) {
    for (unsigned i = 0; i < width; ++i)
      p[i] = (uint8_t)(*value >> (8 * (width - i - 1)));
  } else {
    *value = 0;
    for (unsigned i = 0; i < width; ++i)
      *value = (*value << 8) | p[i];
  }
  return SH2_OK;
}

// VDP2 uses word addresses for tables and 32-byte character numbers.
// All VRAM fetches wrap inside the installed 4 Mbit memory.
static unsigned reg(const sat_video *v, unsigned off) { return word(v->reg + off); }
static unsigned vr(const sat_video *v, unsigned off) { return word(v->v2 + (off & 0x7fffe)); }
static unsigned table(const sat_video *v, unsigned off) {
  return ((reg(v, off) << 16) | reg(v, off + 2)) * 2;
}
// Bits a register does not have are ignored: titles write whole 16.16 values.
// Scroll has 11 integer and 8 fraction bits, a coordinate increment 3 and 8.
static unsigned offset(const sat_video *v, unsigned off) { return table(v, off) >> 1 & 0x7ffff00; }
static unsigned increment(const sat_video *v, unsigned off) { return table(v, off) >> 1 & 0x7ff00; }
static int signbits(unsigned x, unsigned bits) {
  unsigned high = 1u << (bits - 1);
  return (int)((int64_t)(x & (high - 1)) - (x & high));
}
static int fixed(const sat_video *v, unsigned off, unsigned bits) {
  return signbits((vr(v, off) << 16) | vr(v, off + 2), bits);
}
// Colours are 0xBBGGRR from here on; five-bit channels become the upper bits of eight.
static unsigned rgb(unsigned high, unsigned low) { return low | (high & 255) << 16; }
static inline unsigned expand(unsigned color) {
  return (color & 31) << 3 | (color & 0x3e0) << 6 | (color & 0x7c00) << 9;
}
// A colour of the palette, with its colour calculation bit on top.
static inline unsigned palette_word(const sat_video *v, unsigned index) {
  unsigned mode = reg(v, 14) >> 12 & 3, color;
  if (mode >= 2) {
    const uint8_t *p = v->cram + (index & 1023) * 4;
    color = word(p);
    return rgb(color, word(p + 2)) | (color & 0x8000) << 16;
  }
  color = word(v->cram + 2 * (index & (mode ? 2047u : 1023u)));
  return expand(color) | (color & 0x8000) << 16;
}
static inline unsigned palette(const sat_video *v, unsigned index) {
  return palette_word(v, index) & 0xffffff;
}
// The line renderer keeps the whole palette converted. A write to colour RAM converts what it
// changed; another colour mode, or anything that replaced the memory, all of it.
static void recolor(sat_video *v, unsigned at, unsigned width) {
  if (!v->colored)
    return;
  const unsigned mode = v->colored - 1, size = mode >= 2 ? 4 : 2;
  if (mode != (reg(v, 14) >> 12 & 3)) {
    v->colored = 0;
    return;
  }
  for (unsigned i = at / size; i <= (at + width - 1) / size; ++i)
    if (mode == 1)
      v->colors[i] = palette_word(v, i);
    else
      v->colors[i & 1023] = v->colors[(i & 1023) + 1024] = palette_word(v, i & 1023);
}
static void color_all(sat_video *v) {
  const unsigned mode = reg(v, 14) >> 12 & 3;
  if (v->colored == mode + 1)
    return;
  for (unsigned i = 0; i < 2048; ++i)
    v->colors[i] = palette_word(v, i);
  v->colored = mode + 1;
}
static inline unsigned color_of(const sat_video *v, unsigned index) {
  return v->colors[index & 2047] & 0xffffff;
}
// The access pattern registers a VRAM address belongs to. The two halves of a
// bank share the first one's unless RAMCTL divides that bank.
static unsigned pattern_of(const sat_video *v, unsigned addr) {
  const unsigned bank = (addr >> 17) & 3;
  return reg(v, 14) & (256u << (bank >> 1)) ? bank : bank & 2;
}
// What a bank serves a rotating layer with, instead of the access patterns, while there is one.
enum { ROT_COEFFICIENTS = 1, ROT_NAMES, ROT_CHARACTERS };
static unsigned rotation_use(const sat_video *v, unsigned addr) {
  const unsigned second = reg(v, 32) & 32, bank = (addr >> 17) & 3;
  if (second && bank >= 2) // the second rotating layer has the other half to itself
    return 0;
  return reg(v, 32) & 48 ? reg(v, 14) >> (2 * pattern_of(v, addr)) & 3 : 0;
}
static unsigned rotation_banks(const sat_video *v, unsigned n, unsigned use) {
  if (n == 0)
    return use == ROT_NAMES ? 8 : 4;
  unsigned mask = 0;
  for (unsigned b = 0; b < 4; ++b)
    mask |= (unsigned)(rotation_use(v, b << 17) == use) << b;
  return mask;
}
static int grant(const sat_video *v, unsigned addr, unsigned code) {
  unsigned bank = pattern_of(v, addr);
  if (code < 14 && rotation_use(v, addr)) // 14 is the processors, which it does not lock out
    return 0;
  if (!(v->cycles & (1u << bank)))
    return 1;
  unsigned off = 16 + 4 * bank;
  unsigned slots = reg(v, off) << 16 | reg(v, off + 2);
  for (unsigned i = 0; i < 8; i++, slots >>= 4)
    if ((slots & 15) == code)
      return 1;
  return 0;
}
// Synthetic one-tick slots. Reschedule a denied DMA beat without
// committing its data or advancing the descriptor. Blank releases the bus.
uint64_t sat_video_grant(const sat_video *v, uint32_t address, uint64_t now) {
  if (address - SAT_V2 >= sizeof v->v2 || !(reg(v, 0) & 32768) || v->hblank ||
      v->line >= v->height || now >= v->edge)
    return now;
  unsigned bank = pattern_of(v, address - SAT_V2);
  if (!(v->cycles & (1u << bank)))
    return now;
  unsigned off = 16 + 4 * bank;
  unsigned slots = reg(v, off) << 16 | reg(v, off + 2);
  for (unsigned i = 0; i < 8 && i < v->edge - now; ++i) {
    unsigned slot = (unsigned)(now + i - v->edge) & 7;
    if (((slots >> (28 - 4 * slot)) & 15) == 14)
      return now + i;
  }
  return v->edge;
}

// Where window `i` begins and ends on a line, from its registers or its table. An end far beyond
// the picture means no window there, which titles write as FFFF; such a start is the left edge
// (Mednafen reference, not hardware-qualified).
static void window_edges(const sat_video *v, unsigned i, unsigned y, unsigned *left,
                         unsigned *right) {
  const unsigned at = 0xc0 + i * 8, ctl = 0xd8 + i * 4;
  const unsigned listed = reg(v, ctl) >> 15;
  const unsigned line = listed ? table(v, ctl) + y * 4 : 0;
  *left = (listed ? vr(v, line) : reg(v, at)) & 0x3ff;
  *right = (listed ? vr(v, line + 2) : reg(v, at + 4)) & 0x3ff;
  if (*left >= 0x380)
    *left = 0;
  if (*right >= 0x380)
    *left = 2, *right = 0;
}
// A window hides what it covers, or selects rotation parameter B as layer 6.
// With two windows, OR hides where either applies and AND where both do
// (Mednafen reference, not hardware-qualified).
static int visible(const sat_video *v, unsigned layer, unsigned x, unsigned y, int sprite) {
  unsigned control = reg(v, 0xd0 + (layer & ~1u)) >> ((layer & 1) * 8);
  int result = -1;
  for (unsigned i = 0; i < 3; i++) {
    unsigned field = (control >> (2 * i)) & 3;
    if (!(field & 2))
      continue;
    int inside = sprite;
    if (i < 2) {
      unsigned off = 0xc0 + i * 8, shift = v->width > 352 ? 0 : 1;
      unsigned l, r;
      window_edges(v, i, y, &l, &r);
      inside =
          x >= (l >> shift) && x <= (r >> shift) && y >= reg(v, off + 2) && y <= reg(v, off + 6);
    }
    int pass = inside == (int)(field & 1);
    result = result < 0 ? pass : (control & 128) ? result || pass : result && pass;
  }
  return result != 0;
}
// Vertical cell scroll: where the table of layer `n` (0 or 1) begins, and how many entries later
// the next column of eight dots has its own. The chip reads an entry whenever the VRAM cycle
// pattern has such an access, those of layer 0 first, and the last one a layer gets holds. Titles
// that ask for two a column fill every other entry. (Mednafen reference, not hardware-qualified.)
static unsigned cells(const sat_video *v, unsigned n, unsigned *stride) {
  unsigned reads[2] = {0, 0};
  for (unsigned bank = 0; bank < 4; ++bank) {
    if (pattern_of(v, bank << 17) != bank || !(v->cycles & (1u << bank)))
      continue;
    const unsigned pattern = reg(v, 16 + 4 * bank) << 16 | reg(v, 18 + 4 * bank);
    for (unsigned t = 0; t < (reg(v, 0) & 2 ? 4u : 8u); ++t) {
      const unsigned access = pattern >> (28 - 4 * t) & 15;
      if (access == 12 || access == 13)
        ++reads[access - 12];
    }
  }
  for (unsigned i = 0; i < 2; ++i)
    reads[i] = reg(v, 0x9a) >> (8 * i) & 1 ? reads[i] + !reads[i] : 0;
  *stride = reads[0] + reads[1];
  return table(v, 0x9c) + 4 * (n * reads[0] + reads[n] - 1);
}
static void scroll(const sat_video *v, unsigned n, unsigned *x, unsigned *y) {
  if (n >= 2) {
    *x += reg(v, 0x90 + (n - 2) * 4);
    *y += reg(v, 0x92 + (n - 2) * 4);
    return;
  }
  unsigned off = 0x70 + n * 16;
  unsigned sx = offset(v, off), sy = offset(v, off + 4);
  unsigned dx = increment(v, off + 8), dy = increment(v, off + 12);
  unsigned flags = reg(v, 0x9a) >> (8 * n);
  unsigned stride = ((flags >> 1) & 1) + ((flags >> 2) & 1) + ((flags >> 3) & 1);
  unsigned pos = table(v, 0xa0 + n * 4) + 4 * stride * (*y >> ((flags >> 4) & 3));
  if (flags & 2) {
    sx += (unsigned)fixed(v, pos, 27);
    pos += 4;
  }
  if (flags & 4) { // the row the table names, and on from it to the next entry
    sy += (unsigned)fixed(v, pos, 27);
    *y &= (1u << ((flags >> 4) & 3)) - 1;
    pos += 4;
  }
  if (flags & 8)
    dx = (unsigned)fixed(v, pos, 19);
  if (flags & 1) {
    unsigned entries, first = cells(v, n, &entries);
    sy += (unsigned)fixed(v, first + 4 * (*x / 8) * entries, 27);
  }
  *x = (sx + *x * dx) >> 16;
  *y = (sy + *y * dy) >> 16;
}

// The rotation of a line: a position on the screen turned into the layer's, in steps of 1/1024.
// Precision, wrapping and the banks coefficients come from follow the Mednafen reference (not
// hardware-qualified).
typedef struct {
  uint32_t at[2], step[2], origin[2], index, index_step;
  int k[2];
  unsigned ctl, banks;
} turning;

static turning turning_of(const sat_video *v, unsigned param, unsigned y) {
  turning t = {.ctl = reg(v, 0xb4) >> (param * 8)};
  const unsigned p = (table(v, 0xbc) & 0xfff7c) + 128 * param;
  const uint32_t from[] = {
      (uint32_t)(fixed(v, p, 29) >> 6) + y * (uint32_t)(fixed(v, p + 12, 19) >> 6),
      (uint32_t)(fixed(v, p + 4, 29) >> 6) + y * (uint32_t)(fixed(v, p + 16, 19) >> 6),
      (uint32_t)(fixed(v, p + 8, 29) >> 6)};
  const int along[] = {fixed(v, p + 20, 19) >> 6, fixed(v, p + 24, 19) >> 6};
  for (unsigned i = 0; i < 2; i++) {
    int64_t start = 0, step = 0, moved = 0;
    for (unsigned j = 0; j < 3; j++) {
      const int pivot = signbits(vr(v, p + 52 + 2 * j), 14),
                center = signbits(vr(v, p + 60 + 2 * j), 14);
      const int64_t coeff = fixed(v, p + 28 + i * 12 + j * 4, 20) >> 6;
      start += coeff * (int32_t)(from[j] - (uint32_t)(pivot * 1024));
      moved += coeff * (pivot - center);
      if (j < 2)
        step += coeff * along[j];
    }
    t.at[i] = (uint32_t)(start >> 10);
    t.step[i] = (uint32_t)(step >> 10);
    t.origin[i] = (uint32_t)moved + (uint32_t)(signbits(vr(v, p + 60 + 2 * i), 14) * 1024) +
                  (uint32_t)(fixed(v, p + 68 + 4 * i, 30) >> 6);
    t.k[i] = fixed(v, p + 76 + 4 * i, 24);
  }
  t.index = ((reg(v, 0xb6) >> (param * 8) & 7) << 26) + ((uint32_t)fixed(v, p + 84, 32) >> 6) +
            y * (uint32_t)(fixed(v, p + 88, 26) >> 6);
  t.index_step = (uint32_t)(fixed(v, p + 92, 26) >> 6);
  for (unsigned b = 0; b < 4; ++b)
    t.banks |= (unsigned)(rotation_use(v, b << 17) == ROT_COEFFICIENTS) << b;
  return t;
}

// A coefficient, its transparency in the sign.
static uint32_t coefficient(const sat_video *v, const turning *t, unsigned x) {
  const unsigned inside = reg(v, 14) >> 15, brief = t->ctl >> 1 & 1; // colour RAM; one word each
  uint32_t a = ((t->index + x * t->index_step) >> 10 << !brief) & (inside ? 0x3ffu : 0x3ffffu);
  // Each dot reads its own only from a bank set aside for that; else the line's first serves.
  if (!inside && !(t->banks >> (a >> 16) & 1))
    a = (t->index >> 10 << !brief) & 0x3ffff;
  const unsigned high = inside ? word(v->cram + 2048 + 2 * a) : vr(v, 2 * a);
  if (brief)
    return ((uint32_t)(signbits(high, 15) * 64) & 0xffffff) | (high & 0x8000) << 16;
  return high << 16 | (inside ? word(v->cram + 2048 + 2 * ((a + 1) & 0x3ff)) : vr(v, 2 * a + 2));
}

static inline int turned(const sat_video *v, const turning *t, unsigned *x, unsigned *y) {
  int k[] = {t->k[0], t->k[1]};
  uint32_t origin = t->origin[0];
  const unsigned column = *x;
  if (t->ctl & 1) {
    const uint32_t factor = coefficient(v, t, column);
    if (factor >> 31)
      return 0;
    const int k_of = signbits(factor, 24), use = t->ctl >> 2 & 3;
    if (use == 3)
      origin = (uint32_t)k_of * 4;
    else {
      if (use != 2)
        k[0] = k_of;
      if (use != 1)
        k[1] = k_of;
    }
  }
  unsigned *out[] = {x, y};
  for (unsigned i = 0; i < 2; ++i)
    *out[i] = ((i ? t->origin[1] : origin) +
               (uint32_t)((int64_t)k[i] * (int32_t)(t->at[i] + column * t->step[i]) >> 16)) >>
              10;
  return 1;
}

// VDP2 manual 6.4: the coefficients of a rotation may replace the lower seven bits of the line
// colour's place, dot by dot, which titles use for haze at a horizon. 0 if none does; else one
// more than twice the rotation parameter mode that says whose coefficients. They do so whether or
// not they also turn the layer (Mednafen reference, not hardware-qualified).
static unsigned hazed(const sat_video *v) {
  const unsigned layers = reg(v, 32), ctl = reg(v, 0xb4);
  return layers & 48 && ctl & 0x1010 ? 1 + 2 * (layers & 32 ? 0 : reg(v, 0xb0) & 3) : 0;
}

static int rotate(const sat_video *v, unsigned param, unsigned *x, unsigned *y) {
  const turning t = turning_of(v, param, *y);
  return turned(v, &t, x, y);
}

enum { CLEAR = 1 << 24 };
// Past the edge of a rotating layer; the last of the overrun modes puts it at 512 by 512 dots.
static inline int outside(const sat_video *v, unsigned param, unsigned x, unsigned y,
                          unsigned width, unsigned height) {
  const int small = (reg(v, 0x3a) >> (10 + 4 * param) & 3) == 3;
  return x >= (small ? 512 : width) || y >= (small ? 512 : height);
}
static unsigned background(const sat_video *v, unsigned n, unsigned x, unsigned y,
                           unsigned *priority) {
  unsigned second = (reg(v, 0xb0) & 3) == 3 ? !visible(v, 6, x, y, 0) : reg(v, 0xb0) & 1;
  unsigned mosaic = reg(v, 0x22);
  if (mosaic & (1u << n)) {
    x -= x % (1 + ((mosaic >> 8) & 15));
    y -= y % (1 + (mosaic >> 12));
  }
  unsigned rot = n == 4 || (n == 0 && (reg(v, 32) & 32)), param = 0;
  if (rot) {
    param = n == 0 ? 1 : second;
    if (!rotate(v, param, &x, &y)) {
      if (n != 4 || (reg(v, 0xb0) & 3) != 2 || !rotate(v, 1, &x, &y))
        return CLEAR;
      param = 1;
    }
  } else
    scroll(v, n, &x, &y);
  unsigned attr = n < 2    ? reg(v, 0x28) >> (8 * n)
                  : n == 4 ? reg(v, 0x2a) >> 8
                           : reg(v, 0x2a) >> (4 * (n - 2));
  unsigned fmt = n == 2 || n == 3 ? (attr >> 1) & 1 : (attr >> 4) & (n == 1 ? 3u : 7u);
  unsigned bank = rot ? (reg(v, 0x3e) >> (param * 4)) & 7 : (reg(v, 0x3c) >> (4 * n)) & 7;
  unsigned addr, pixel, pal, special = 0;
  if ((n < 2 || n == 4) && (attr & 2)) {
    unsigned width = (attr & 8) ? 1024 : 512, height = (attr & 4) ? 512 : 256;
    if (rot && (reg(v, 0x3a) >> (10 + 4 * param) & 2) && outside(v, param, x, y, width, height))
      return CLEAR;
    addr = bank * 131072;
    pixel = (y % height) * width + x % width;
    unsigned bmp = reg(v, n == 4 ? 0x2e : 0x2c) >> (n == 1 ? 8 : 0);
    pal = (bmp & 7) * 256;
    special = bmp >> 5 & 1;
  } else {
    unsigned ctl = reg(v, 0x30 + n * 2), size = (attr & 1) ? 16 : 8, bytes = (ctl & 32768) ? 2 : 4;
    unsigned plane = reg(v, 0x3a) >> (rot ? 8 + 4 * param : 2 * n);
    unsigned wide = 1 + (plane & 1), tall = 1 + ((plane >> 1) & 1), planes = rot ? 4 : 2;
    unsigned px = x / 512, py = y / 512;
    const int out = rot && (plane & 12) && outside(v, param, x, y, wide * 2048, tall * 2048);
    if (out && (plane & 8))
      return CLEAR;
    unsigned map = (py / tall % planes) * planes + px / wide % planes;
    unsigned base = rot ? 0x50 + param * 16 : 0x40 + n * 4;
    unsigned page = (reg(v, base + (map & ~1u)) >> (8 * (map & 1))) & 63;
    unsigned side = 512 / size;
    page = ((bank * 64 + page) & ~(wide * tall - 1)) + py % tall * wide + px % wide;
    unsigned name = (page * side * side + y % 512 / size * side + x % 512 / size) * bytes;
    if (!out &&
        !(rot ? (int)(rotation_banks(v, n, ROT_NAMES) >> (name >> 17 & 3) & 1) : grant(v, name, n)))
      return CLEAR;
    unsigned data = out ? reg(v, 0xb8 + 2 * param) : vr(v, name), flip, tile;
    if (bytes == 4 && !out) {
      tile = vr(v, name + 2) & 32767;
      flip = data >> 14;
      pal = (data & 127) * 16;
      special = data >> 13 & 1;
    } else {
      unsigned extended = ctl & 16384;
      flip = extended ? 0 : data >> 10 & 3;
      tile = data & (extended ? 4095u : 1023u);
      if (size == 16)
        tile = tile * 4 + (ctl & 3) + ((ctl & (extended ? 16u : 28u)) << 10);
      else
        tile |= (ctl & (extended ? 28u : 31u)) << 10;
      pal = fmt ? (data >> 12) * 256 : ((data >> 12) | ((ctl >> 1) & 112)) * 16;
      special = ctl >> 9 & 1;
    }
    if (flip & 1)
      x ^= size - 1;
    if (flip & 2)
      y ^= size - 1;
    pixel = ((y % size / 8) * (size / 8) + x % size / 8) * 64 + (y & 7) * 8 + (x & 7);
    addr = tile * 32;
  }
  if ((reg(v, 0xea) >> (2 * n) & 3) == 1)
    *priority = (*priority & 6) | special;
  if (!fmt)
    addr += pixel / 2;
  else
    addr += pixel * (fmt == 1 ? 1u : fmt == 4 ? 4u : 2u);
  if (!(rot ? (int)(rotation_banks(v, n, ROT_CHARACTERS) >> (addr >> 17 & 3) & 1)
            : grant(v, addr, 4 + n)))
    return CLEAR;
  unsigned data = fmt < 2 ? v->v2[addr & 0x7ffff] : vr(v, addr);
  if (!fmt)
    data = (data >> (pixel & 1 ? 0 : 4)) & 15;
  if (fmt == 2)
    data &= 2047;
  if (!(reg(v, 32) & (256u << n)) && (fmt >= 3 ? !(data & 32768) : !data))
    return CLEAR;
  if (fmt == 4)
    return rgb(data, vr(v, addr + 2));
  if (fmt == 3)
    return expand(data);
  unsigned offset = (reg(v, n == 4 ? 0xe6 : 0xe4) >> (n == 4 ? 0 : 4 * n)) & 7;
  return palette(v, offset * 256 + (fmt == 2 ? 0 : pal) + data);
}
// What a dot may consist of, the uppermost first. An empty place is black and takes no part.
typedef struct {
  unsigned color, priority, layer, ratio; // layer 5 is the backdrop, 6 the sprites
  int mixes;                              // is mixed with what lies below
  int direct;                             // its colour did not come from the palette
} dot;
enum { DOTS = 4 };

// Layers come in order from the lowest: one goes above its equals.
static inline void pile(dot *d, unsigned color, unsigned priority, unsigned layer, unsigned ratio,
                        int mixes, int direct) {
  unsigned at = 0;
  while (at < DOTS && d[at].priority > priority)
    ++at;
  if (at == DOTS)
    return;
  for (unsigned i = DOTS - 1; i > at; --i)
    d[i] = d[i - 1];
  d[at] = (dot){color, priority, layer, ratio, mixes, direct};
}

static inline unsigned halfway(unsigned a, unsigned b) {
  return (a & b) + (((a ^ b) & 0xfefefe) >> 1);
}

// VDP2 manual 12 and 13: the uppermost dot mixed with the next, or that one with those below it
// first (extended calculation), then the colour offset. Rounding, and what takes part in the
// extended calculation, follow the Mednafen reference (not hardware-qualified). Mixing with a
// blurred neighbourhood ("gradation") is not modelled.
typedef struct {
  unsigned control, lined, shifting, line_color, line_ratio;
  unsigned line_code; // the place of line_color in colour RAM
  int extended, small;
  unsigned up[2], down[2]; // the two colour offsets, what they add and take
} mixer;

static mixer mixer_of(const sat_video *v, unsigned y) {
  mixer m = {.control = reg(v, 0xec), .lined = reg(v, 0xe8), .shifting = reg(v, 0x110)};
  m.lined = (m.lined & 31) | (m.lined & 32) << 1; // sprites are one bit lower there
  m.extended = (m.control & 0x8400) == 0x400 && v->width <= 352;
  m.small = !(reg(v, 14) & 0x3000);
  m.line_code = vr(v, table(v, 0xa8) + ((reg(v, 0xa8) & 32768) ? y * 2 : 0)) & 2047;
  m.line_color = palette(v, m.line_code);
  m.line_ratio = reg(v, 0x10c) & 31;
  for (unsigned i = 0; i < 6; ++i) {
    const int by = signbits(reg(v, 0x114 + 2 * i), 9);
    if (by > 0)
      m.up[i / 3] |= (unsigned)by << 8 * (i % 3);
    else // -256 takes everything, as -255 does
      m.down[i / 3] |= (unsigned)(by < -255 ? 255 : -by) << 8 * (i % 3);
  }
  m.shifting |= reg(v, 0x112) << 8;
  return m;
}

// The line colour at a dot of a line whose rotation chooses it.
static unsigned hazy(const sat_video *v, const mixer *m, const turning *t, unsigned x) {
  return t->ctl & 16 ? palette(v, (m->line_code & 0x780) | (coefficient(v, t, x) >> 24 & 127))
                     : m->line_color;
}

// Bytes added with saturation, all three channels at once.
static inline unsigned add_bytes(unsigned a, unsigned b) {
  const unsigned sum = (a & 0x7f7f7f) + (b & 0x7f7f7f), s = sum ^ ((a ^ b) & 0x808080);
  const unsigned over = ((a & b) | ((a | b) & ~s)) & 0x808080;
  return s | ((over >> 7) * 255);
}
static inline unsigned shifted(const mixer *m, unsigned color, unsigned layer) {
  if (!(m->shifting >> layer & 1))
    return color;
  const unsigned set = m->shifting >> (8 + layer) & 1;
  if (m->up[set])
    color = add_bytes(color, m->up[set]);
  return m->down[set] ? add_bytes(color ^ 0xffffff, m->down[set]) ^ 0xffffff : color;
}

static unsigned mix(const mixer *m, const dot *d) {
  unsigned top = d->color;
  if (d->mixes) {
    const int takes = d[1].layer != 5 && (m->control >> d[1].layer & 1);
    unsigned second = d[1].color, ratio = d[1].ratio;
    if (m->lined >> d->layer & 1) {
      ratio = m->line_ratio;
      second = m->line_color;
      if (m->extended && (m->control & 32)) {
        unsigned third = d[1].color;
        if (m->small) {
          if (takes)
            third = third >> 1 & 0x7f7f7f;
          second = halfway(second, third);
        } else if (d[1].direct) {
          if (takes && d[2].direct)
            third = halfway(third, d[2].color);
          second = halfway(second, third);
        }
      }
    } else if (m->extended && takes && (m->small || d[2].direct))
      second = halfway(second, d[2].color);
    const unsigned mine = 31 - (m->control & 0x200 ? ratio : d->ratio);
    unsigned result = 0;
    for (unsigned b = 0; b < 24; b += 8) {
      const unsigned a = top >> b & 255, c = second >> b & 255;
      const unsigned sum = m->control & 0x100 ? a + c : (a * mine + c * (32 - mine)) >> 5;
      result |= (sum > 255 ? 255 : sum) << b;
    }
    top = result;
  }
  return shifted(m, top, d->layer);
}
static unsigned darkened(unsigned color) { return color >> 1 & 0x7f7f7f; }

// The colour format of a layer, and whether that is a colour itself.
static int direct_layer(const sat_video *v, unsigned n) {
  return n != 2 && n != 3 &&
         (n == 4 ? reg(v, 0x2a) >> 12 & 7 : reg(v, 0x28) >> (4 + 8 * n) & (n ? 3u : 7u)) >= 3;
}
// VDP2 manual 6.3. Framebuffer readout uses just the start coordinates
// and increments of parameter A. Keep nine fractional bits at each step.
static unsigned frame_axis(const sat_video *v, unsigned axis, unsigned x, unsigned y) {
  unsigned p = (table(v, 0xbc) & 0xfff7c) + axis * 4;
  int64_t left = fixed(v, p, 29) + (int64_t)y * fixed(v, p + 12, 19);
  int step = signbits((unsigned)fixed(v, p + 20, 19) >> 7, 12);
  int origin = signbits((unsigned)(left >> 7), 20);
  return (unsigned)(origin + (int)x * step) >> 9;
}

typedef struct {
  unsigned color, priority, calculation, normal_shadow, msb_shadow;
} sprite_info;

static sprite_info sprite_attributes(unsigned type, unsigned pixel) {
  static const unsigned bits[] = {11, 11, 11, 11, 10, 11, 10, 9, 7, 6, 6, 6, 8, 8, 8, 8};
  static const unsigned shift[] = {14, 13, 14, 13, 13, 12, 12, 12, 7, 7, 6, 8, 7, 7, 6, 8};
  unsigned mask = (1u << bits[type]) - 1;
  unsigned end = type < 2 ? 16 : type < 8 ? 15 : 8;
  unsigned id = pixel >> shift[type] & ((1u << (end - shift[type])) - 1);
  unsigned calc = pixel >> (type >= 12 ? 6 : bits[type]) & 7;
  if (type < 8)
    calc &= (1u << (shift[type] - bits[type])) - 1;
  else {
    static const unsigned masks[] = {0, 1, 0, 3, 0, 1, 0, 3};
    calc &= masks[type - 8];
  }
  return (sprite_info){pixel & mask, id, calc, (pixel & mask) == mask - 1,
                       type >= 2 && type < 8 && (pixel & 32768)};
}

// VDP1 puts one line of its buffer out per line of a field. With double density both fields show
// it, each on its own row of the picture.
static unsigned buffer_line(const sat_video *v, unsigned y) {
  return (reg(v, 0) & 192) == 192 ? y >> 1 : y;
}

static unsigned composite(const sat_video *v, unsigned x, unsigned y) {
  unsigned layers = reg(v, 32), sp = reg(v, 0xe0), type = sp & 15;
  const uint8_t *front = v->fb[v->front];
  const unsigned out = buffer_line(v, y);
  unsigned sx = x / (v->width > 352 ? 2u : 1u), sy = out & 255;
  unsigned pixel;
  if (v->tvmr & 2) {
    unsigned column = frame_axis(v, 0, sx, out) & 511;
    unsigned line = frame_axis(v, 1, sx, out);
    pixel = (v->tvmr & 1) ? front[(line & 511) * 512 + column]
                          : word(front + 2 * ((line & 255) * 512 + column));
  } else if (v->tvmr & 1)
    pixel = front[sy * 1024 + x];
  else
    pixel = word(front + 2 * (sy * 512 + sx));
  sprite_info sprite = sprite_attributes(type, pixel);
  int window = (sp & 16) && sprite.msb_shadow;
  unsigned back = table(v, 0xac);
  unsigned bottom = back ? expand(vr(v, back + ((reg(v, 0xac) & 32768) ? 2 * y : 0))) : 0;
  dot d[DOTS] = {{.color = bottom, .layer = 5, .ratio = reg(v, 0x10c) >> 8 & 31, .direct = 1},
                 {.layer = 5},
                 {.layer = 5},
                 {.layer = 5}};
  int shadow = 0;
  const unsigned order[] = {3, 2, 1, 0, 4, 6};
  for (unsigned i = 0; i < 6; i++) {
    unsigned n = order[i], p, color, weight;
    int calculate = n < 6 && (reg(v, 0xec) >> n & 1), direct = n < 6 && direct_layer(v, n);
    if (n == 6) {
      if (!pixel || window || !visible(v, 5, x, y, 0))
        continue;
      unsigned id = sprite.priority, calc = sprite.calculation;
      unsigned msb = 1;
      direct = (sp & 32) && (pixel & 32768);
      if (direct)
        id = calc = 0;
      p = reg(v, 0xf0 + (id & ~1u)) >> (8 * (id & 1)) & 7;
      if (direct) {
        color = expand(pixel);
      } else {
        // VDP2 14.1. Normal shadows take precedence over MSB shadows.
        // Transparent shadows also require TPSDSL. Keep the receiver's
        // colour processing intact until the final brightness reduction.
        if (sprite.normal_shadow || (sprite.msb_shadow && pixel == 32768)) {
          unsigned control = reg(v, 0xe2);
          shadow = p && p >= d->priority && (control & (1u << d->layer)) &&
                   (sprite.normal_shadow || (control & 256));
          continue;
        }
        shadow = sprite.msb_shadow && p && p >= d->priority;
        unsigned raw = palette_word(v, sprite.color + ((reg(v, 0xe6) >> 4) & 7) * 256);
        msb = raw >> 31;
        color = raw & 0xffffff;
      }
      unsigned threshold = (sp >> 8) & 7, condition = (sp >> 12) & 3;
      calculate = (reg(v, 0xec) & 64) && (condition == 0   ? p <= threshold
                                          : condition == 1 ? p == threshold
                                          : condition == 2 ? p >= threshold
                                                           : msb != 0);
      weight = reg(v, 0x100 + (calc & ~1u)) >> (8 * (calc & 1)) & 31;
    } else {
      if (!(layers & (n ? 1u << n : 33u)) || !visible(v, n, x, y, window))
        continue;
      p = reg(v, 0xf8 + (n & ~1u)) >> (8 * (n & 1)) & 7;
      color = background(v, n, x, y, &p);
      weight = reg(v, 0x108 + (n & ~1u)) >> (8 * (n & 1)) & 31;
    }
    if (p && color != CLEAR)
      pile(d, color, p, n, weight, calculate, direct);
  }
  mixer m = mixer_of(v, y);
  const unsigned haze = hazed(v);
  if (haze) {
    const unsigned mode = haze >> 1, rows = reg(v, 0x22) & (layers & 32 ? 1u : 16u);
    const turning t = turning_of(v, mode == 3 ? !visible(v, 6, x, y, 0) : mode & 1,
                                 rows ? y - y % (1 + (reg(v, 0x22) >> 12)) : y);
    m.line_color = hazy(v, &m, &t, x);
  }
  unsigned result = mix(&m, d);
  return shadow ? darkened(result) : result;
}
// ---- One line at a time (ADR 0391) ----
// `composite` above is the reference: every pixel decided from the registers.
// Within a line no register changes, so this decides each layer once, keeps
// the last character of a layer, and visits only the layers that are on. The
// two must agree on every pixel; the tests compare them on random state.

typedef struct {
  int always; // no window is enabled for the layer
  unsigned control, left[2], right[2];
  int row[2]; // the line is inside the window vertically
} window_line;

static window_line window_of(const sat_video *v, unsigned layer, unsigned y) {
  window_line w = {.control = reg(v, 0xd0 + (layer & ~1u)) >> ((layer & 1) * 8)};
  w.always = !(w.control & 0x2a);
  for (unsigned i = 0; i < 2 && !w.always; ++i) {
    unsigned off = 0xc0 + i * 8, shift = v->width > 352 ? 0 : 1;
    unsigned l, r;
    window_edges(v, i, y, &l, &r);
    w.left[i] = l >> shift;
    w.right[i] = r >> shift;
    w.row[i] = y >= reg(v, off + 2) && y <= reg(v, off + 6);
  }
  return w;
}

static inline int shows(const window_line *w, unsigned x, int sprite) {
  if (w->always)
    return 1;
  int result = -1;
  for (unsigned i = 0; i < 3; i++) {
    unsigned field = (w->control >> (2 * i)) & 3;
    if (!(field & 2))
      continue;
    int inside = i < 2 ? w->row[i] && x >= w->left[i] && x <= w->right[i] : sprite;
    int pass = inside == (int)(field & 1);
    result = result < 0 ? pass : (w->control & 128) ? result || pass : result && pass;
  }
  return result != 0;
}

typedef struct {
  unsigned fmt, bitmap, width, height, base, pal, special; // bitmap
  unsigned ctl, shift, bytes, plane, wide, tall, planes, bank, map[16];
  unsigned opaque, offset, names, pixels; // banks a fetch may use, as a mask
  int rot, over, by_character;
  unsigned edge_x, edge_y, beyond; // where the layer ends, and the pattern name repeated there
  unsigned cell_x, cell_y, tile, flip, cell_pal, cell_special;
  int granted;
} surface;

static unsigned granted_banks(const sat_video *v, unsigned code) {
  unsigned mask = 0;
  for (unsigned b = 0; b < 4; ++b)
    mask |= (unsigned)grant(v, b << 17, code) << b;
  return mask;
}

static surface surface_of(const sat_video *v, unsigned n, int rot, unsigned param) {
  surface s = {.rot = rot, .cell_x = UINT32_MAX, .cell_y = UINT32_MAX};
  unsigned attr = n < 2    ? reg(v, 0x28) >> (8 * n)
                  : n == 4 ? reg(v, 0x2a) >> 8
                           : reg(v, 0x2a) >> (4 * (n - 2));
  s.fmt = n == 2 || n == 3 ? (attr >> 1) & 1 : (attr >> 4) & (n == 1 ? 3u : 7u);
  s.bank = rot ? (reg(v, 0x3e) >> (param * 4)) & 7 : (reg(v, 0x3c) >> (4 * n)) & 7;
  s.opaque = reg(v, 32) & (256u << n);
  s.offset = ((reg(v, n == 4 ? 0xe6 : 0xe4) >> (n == 4 ? 0 : 4 * n)) & 7) * 256;
  s.by_character = (reg(v, 0xea) >> (2 * n) & 3) == 1;
  s.names = rot ? rotation_banks(v, n, ROT_NAMES) : granted_banks(v, n);
  s.pixels = rot ? rotation_banks(v, n, ROT_CHARACTERS) : granted_banks(v, 4 + n);
  s.over = rot ? reg(v, 0x3a) >> (10 + 4 * param) & 3 : 0;
  s.beyond = reg(v, 0xb8 + 2 * param);
  s.bitmap = (n < 2 || n == 4) && (attr & 2);
  if (s.bitmap) {
    s.width = (attr & 8) ? 1024 : 512;
    s.height = (attr & 4) ? 512 : 256;
    s.edge_x = s.over == 3 ? 512 : s.width, s.edge_y = s.over == 3 ? 512 : s.height;
    s.base = s.bank * 131072;
    unsigned bmp = reg(v, n == 4 ? 0x2e : 0x2c) >> (n == 1 ? 8 : 0);
    s.pal = (bmp & 7) * 256;
    s.special = bmp >> 5 & 1;
    return s;
  }
  s.ctl = reg(v, 0x30 + n * 2);
  s.shift = (attr & 1) ? 4 : 3;
  s.bytes = (s.ctl & 32768) ? 2 : 4;
  s.plane = reg(v, 0x3a) >> (rot ? 8 + 4 * param : 2 * n);
  s.wide = 1 + (s.plane & 1);
  s.tall = 1 + ((s.plane >> 1) & 1);
  s.planes = rot ? 4 : 2;
  s.edge_x = s.over == 3 ? 512 : s.wide * 2048, s.edge_y = s.over == 3 ? 512 : s.tall * 2048;
  unsigned base = rot ? 0x50 + param * 16 : 0x40 + n * 4;
  for (unsigned map = 0; map < s.planes * s.planes; ++map)
    s.map[map] = (s.bank * 64 + ((reg(v, base + (map & ~1u)) >> (8 * (map & 1))) & 63)) &
                 ~(s.wide * s.tall - 1);
  return s;
}

static inline unsigned pixel_of(const sat_video *v, surface *s, unsigned x, unsigned y,
                                unsigned *priority) {
  unsigned addr, pixel, pal, special;
  if (s->bitmap) {
    if (s->over >= 2 && (x >= s->edge_x || y >= s->edge_y))
      return CLEAR;
    addr = s->base;
    pixel = (y & (s->height - 1)) * s->width + (x & (s->width - 1));
    pal = s->pal;
    special = s->special;
  } else {
    unsigned cx = x >> s->shift, cy = y >> s->shift, size = 1u << s->shift;
    if (cx != s->cell_x || cy != s->cell_y) {
      s->cell_x = cx, s->cell_y = cy;
      unsigned px = x / 512, py = y / 512;
      const int out = s->over && (x >= s->edge_x || y >= s->edge_y);
      s->granted = !(out && s->over >= 2);
      if (s->granted) {
        unsigned map = (py / s->tall % s->planes) * s->planes + px / s->wide % s->planes;
        unsigned page = s->map[map] + py % s->tall * s->wide + px % s->wide,
                 side = 512u >> s->shift;
        unsigned name =
            (page * side * side + (y % 512 >> s->shift) * side + (x % 512 >> s->shift)) * s->bytes;
        s->granted = out || (s->names >> ((name >> 17) & 3) & 1);
        unsigned data = out ? s->beyond : vr(v, name);
        if (s->bytes == 4 && !out) {
          s->tile = vr(v, name + 2) & 32767;
          s->flip = data >> 14;
          s->cell_pal = (data & 127) * 16;
          s->cell_special = data >> 13 & 1;
        } else {
          unsigned extended = s->ctl & 16384;
          s->flip = extended ? 0 : data >> 10 & 3;
          s->tile = data & (extended ? 4095u : 1023u);
          if (size == 16)
            s->tile = s->tile * 4 + (s->ctl & 3) + ((s->ctl & (extended ? 16u : 28u)) << 10);
          else
            s->tile |= (s->ctl & (extended ? 28u : 31u)) << 10;
          s->cell_pal = s->fmt ? (data >> 12) * 256 : ((data >> 12) | ((s->ctl >> 1) & 112)) * 16;
          s->cell_special = s->ctl >> 9 & 1;
        }
      }
    }
    if (!s->granted)
      return CLEAR;
    if (s->flip & 1)
      x ^= size - 1;
    if (s->flip & 2)
      y ^= size - 1;
    pixel = (((y & (size - 1)) >> 3) * (size >> 3) + ((x & (size - 1)) >> 3)) * 64 + (y & 7) * 8 +
            (x & 7);
    addr = s->tile * 32;
    pal = s->cell_pal;
    special = s->cell_special;
  }
  if (s->by_character)
    *priority = (*priority & 6) | special;
  unsigned fmt = s->fmt, data;
  if (!fmt) {
    addr += pixel / 2;
    data = v->v2[addr & 0x7ffff];
    data = (data >> (pixel & 1 ? 0 : 4)) & 15;
  } else if (fmt == 1) {
    addr += pixel;
    data = v->v2[addr & 0x7ffff];
  } else {
    addr += pixel * (fmt == 4 ? 4u : 2u);
    data = vr(v, addr);
  }
  if (!(s->pixels >> ((addr >> 17) & 3) & 1))
    return CLEAR;
  if (fmt == 2)
    data &= 2047;
  if (!s->opaque && (fmt >= 3 ? !(data & 32768) : !data))
    return CLEAR;
  if (fmt == 4)
    return rgb(data, vr(v, addr + 2));
  if (fmt == 3)
    return expand(data);
  return color_of(v, s->offset + (fmt == 2 ? 0 : pal) + data);
}

// The dots after the one `pixel_of` has just looked at, in the same row of a character, of 4 or 8
// bits.
static inline void row_of(const sat_video *v, const surface *s, unsigned x, unsigned y,
                          unsigned count, uint32_t *out) {
  const unsigned size = (1u << s->shift) - 1, turned = s->flip & 1 ? size : 0;
  const unsigned row = (s->flip & 2 ? ~y : y) & size;
  const unsigned first =
      (((row >> 3) * ((size + 1) >> 3) + (((x ^ turned) & size) >> 3)) * 64) + (row & 7) * 8;
  const unsigned addr = s->tile * 32 + (s->fmt ? first : first / 2);
  if (!s->granted || !(s->pixels >> ((addr >> 17) & 3) & 1)) {
    for (unsigned i = 0; i < count; ++i)
      out[i] = CLEAR;
    return;
  }
  const uint8_t *p = v->v2 + (addr & 0x7ffff);
  const unsigned base = s->offset + s->cell_pal, back = turned ? 7 : 0;
  static const uint8_t nothing[8];
  if (!s->opaque && !memcmp(p, nothing, s->fmt ? 8 : 4)) { // most of a sparse layer
    for (unsigned i = 0; i < count; ++i)
      out[i] = CLEAR;
    return;
  }
  x &= 7;
  if (s->fmt)
    for (unsigned i = 0; i < count; ++i) {
      const unsigned data = p[(x + i) ^ back];
      out[i] = data || s->opaque ? color_of(v, base + data) : (unsigned)CLEAR;
    }
  else {
    const uint32_t eight = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    for (unsigned i = 0; i < count; ++i) {
      const unsigned data = eight >> 4 * (7 - ((x + i) ^ back)) & 15;
      out[i] = data || s->opaque ? color_of(v, base + data) : (unsigned)CLEAR;
    }
  }
}

typedef struct {
  uint32_t color[704]; // CLEAR where the layer shows nothing
  uint8_t priority[704];
} layer_line;

// A bitmap's row, dot by dot as it is stored; movies are drawn like this.
static void bitmap_row(const sat_video *v, const surface *s, unsigned x, unsigned y, unsigned width,
                       uint32_t *out) {
  const unsigned bytes = s->fmt == 1 ? 1 : s->fmt == 4 ? 4 : 2;
  const unsigned row = s->base + (y & (s->height - 1)) * s->width * bytes;
  for (unsigned i = 0; i < width; ++i) {
    const unsigned addr = row + ((x + i) & (s->width - 1)) * bytes;
    const uint8_t *p = v->v2 + (addr & 0x7ffff);
    const unsigned data = s->fmt == 1 ? p[0] : s->fmt == 2 ? word(p) & 2047 : word(p);
    if (!(s->pixels >> ((addr >> 17) & 3) & 1) ||
        (!s->opaque && (s->fmt >= 3 ? !(data & 32768) : !data)))
      out[i] = CLEAR;
    else
      out[i] = s->fmt == 4   ? rgb(data, word(p + 2))
               : s->fmt == 3 ? expand(data)
                             : color_of(v, s->offset + (s->fmt == 2 ? 0 : s->pal) + data);
  }
}

// Where a layer that does not rotate begins on a line, and how it goes on, in 16.16. A row stays
// a row, but for vertical cell scroll, and columns advance evenly. Layers 2 and 3 have whole dots.
typedef struct {
  unsigned sx, sy, dx, dy;
} travel;
static travel travel_of(const sat_video *v, unsigned n, unsigned row) {
  travel t = {.sy = row, .dx = 65536, .dy = 65536};
  if (n >= 2) {
    scroll(v, n, &t.sx, &t.sy);
    return t;
  }
  unsigned off = 0x70 + n * 16, flags = reg(v, 0x9a) >> (8 * n);
  unsigned stride = ((flags >> 1) & 1) + ((flags >> 2) & 1) + ((flags >> 3) & 1);
  unsigned pos = table(v, 0xa0 + n * 4) + 4 * stride * (row >> ((flags >> 4) & 3));
  unsigned since = row;
  t.sx = offset(v, off);
  t.sy = offset(v, off + 4);
  t.dx = increment(v, off + 8);
  t.dy = increment(v, off + 12);
  if (flags & 2)
    t.sx += (unsigned)fixed(v, pos, 27), pos += 4;
  if (flags & 4)
    t.sy += (unsigned)fixed(v, pos, 27), since &= (1u << ((flags >> 4) & 3)) - 1, pos += 4;
  if (flags & 8)
    t.dx = (unsigned)fixed(v, pos, 19);
  t.sy += since * t.dy;
  return t;
}

static void draw_layer(const sat_video *v, unsigned n, unsigned y, layer_line *out) {
  const unsigned width = v->width, mosaic = reg(v, 0x22), blocks = mosaic & (1u << n);
  const unsigned block_x = 1 + ((mosaic >> 8) & 15);
  unsigned base = reg(v, 0xf8 + (n & ~1u)) >> (8 * (n & 1)) & 7;
  const unsigned row = blocks ? y - y % (1 + (mosaic >> 12)) : y;
  if (n == 4 || (n == 0 && (reg(v, 32) & 32))) {
    const unsigned mode = reg(v, 0xb0) & 3;
    window_line choose = window_of(v, 6, y);
    surface s[] = {surface_of(v, n, 1, 0), surface_of(v, n, 1, 1)};
    turning t[] = {turning_of(v, 0, row), turning_of(v, 1, row)};
    for (unsigned x = 0; x < width; ++x) {
      unsigned px = blocks ? x - x % block_x : x, py = row, p = base;
      unsigned param = n == 0 ? 1 : mode == 3 ? !shows(&choose, x, 0) : mode & 1;
      out->color[x] = CLEAR;
      if (!turned(v, &t[param], &px, &py)) {
        if (n != 4 || mode != 2 || !turned(v, &t[1], &px, &py))
          continue;
        param = 1;
      }
      out->color[x] = pixel_of(v, &s[param], px, py, &p);
      out->priority[x] = (uint8_t)p;
    }
    return;
  }
  surface s = surface_of(v, n, 0, 0);
  const int by_cell = n < 2 && (reg(v, 0x9a) >> (8 * n) & 1);
  const travel way = travel_of(v, n, row);
  const unsigned sx = way.sx, sy = way.sy, dx = way.dx;
  unsigned entries = 0;
  const unsigned columns = by_cell ? cells(v, n, &entries) : 0;
  unsigned column = ~0u, shift = 0;
  // Dots of a character's row lie next to each other, unless something stretches or shifts them.
  const int rows = !blocks && !by_cell && !s.bitmap && s.fmt < 2 && (n >= 2 || dx == 65536);
  if (s.bitmap && !blocks && !by_cell && s.fmt && s.fmt <= 4 && n < 2 && dx == 65536) {
    unsigned p = base;
    (void)pixel_of(v, &s, sx >> 16, sy >> 16, &p); // for the priority
    bitmap_row(v, &s, sx >> 16, sy >> 16, width, out->color);
    memset(out->priority, (int)p, width);
    return;
  }
  for (unsigned x = 0; x < width; ++x) {
    unsigned px = blocks ? x - x % block_x : x, py = sy, p = base;
    if (n >= 2)
      px += sx;
    else {
      if (by_cell && px / 8 != column) {
        column = px / 8;
        shift = (unsigned)fixed(v, columns + 4 * column * entries, 27);
      }
      px = (sx + px * dx) >> 16, py = (sy + shift) >> 16;
    }
    out->color[x] = pixel_of(v, &s, px, py, &p);
    out->priority[x] = (uint8_t)p;
    if (rows) {
      unsigned left = 7 - (px & 7);
      if (left > width - 1 - x)
        left = width - 1 - x;
      row_of(v, &s, px + 1, py, left, out->color + x + 1);
      memset(out->priority + x + 1, (int)p, left);
      x += left;
    }
  }
}

// Where a window lets something be seen along the line; 0 if everywhere.
static int seen_of(const window_line *w, const uint8_t *sprite, unsigned width, uint8_t *seen) {
  if (w->always)
    return 0;
  if (w->control & 0x20) {
    for (unsigned x = 0; x < width; ++x)
      seen[x] = (uint8_t)shows(w, x, sprite && sprite[x]);
    return 1;
  }
  for (unsigned x = 0, end; x < width; x = end) { // nothing changes but at an edge
    end = width;
    for (unsigned i = 0; i < 2; ++i) {
      if (w->left[i] > x && w->left[i] < end)
        end = w->left[i];
      if (w->right[i] + 1 > x && w->right[i] + 1 < end)
        end = w->right[i] + 1;
    }
    memset(seen + x, shows(w, x, 0), end - x);
  }
  return 1;
}

static void draw_line(sat_video *v, unsigned y) {
  static const unsigned order[] = {3, 2, 1, 0, 4};
  layer_line lines[5];
  uint32_t top[704];
  uint16_t dots[704];
  uint8_t first[704], layer[704], inside[704], seen[704];
  color_all(v);
  const unsigned layers = reg(v, 32), sp = reg(v, 0xe0), type = sp & 15, width = v->width;
  const uint8_t *front = v->fb[v->front];
  const unsigned wide = width > 352, out = buffer_line(v, y);
  if (v->tvmr & 2)
    for (unsigned x = 0; x < width; ++x) {
      const unsigned column = frame_axis(v, 0, x >> wide, out) & 511,
                     line = frame_axis(v, 1, x >> wide, out);
      dots[x] = (uint16_t)((v->tvmr & 1) ? front[(line & 511) * 512 + column]
                                         : word(front + 2 * ((line & 255) * 512 + column)));
    }
  else if (v->tvmr & 1)
    for (unsigned x = 0; x < width; ++x)
      dots[x] = front[(out & 255) * 1024 + x];
  else
    for (unsigned x = 0; x < width; ++x)
      dots[x] = (uint16_t)word(front + 2 * ((out & 255) * 512 + (x >> wide)));
  const unsigned masked = sp & 16 && type >= 2 && type < 8 ? 0x8000 : 0; // the sprite window
  if (masked)
    for (unsigned x = 0; x < width; ++x)
      inside[x] = (uint8_t)(dots[x] >> 15);

  const unsigned back = table(v, 0xac);
  const unsigned backdrop = back ? expand(vr(v, back + ((reg(v, 0xac) & 32768) ? 2 * y : 0))) : 0;
  for (unsigned x = 0; x < width; ++x)
    top[x] = backdrop;
  memset(first, 0, width);
  memset(layer, 5, width);
  unsigned on[5], count = 0, weight[5];
  int direct[5];
  for (unsigned i = 0; i < 5; ++i) {
    unsigned n = order[i];
    // A layer is off without its bit, and shows nothing at priority 0 unless characters raise it.
    if (!(layers & (n ? 1u << n : 33u)))
      continue;
    if (!(reg(v, 0xf8 + (n & ~1u)) >> (8 * (n & 1)) & 7) && (reg(v, 0xea) >> (2 * n) & 3) != 1)
      continue;
    weight[n] = reg(v, 0x108 + (n & ~1u)) >> (8 * (n & 1)) & 31;
    direct[n] = direct_layer(v, n);
    layer_line *line = &lines[n];
    draw_layer(v, n, y, line);
    const window_line window = window_of(v, n, y);
    if (seen_of(&window, masked ? inside : NULL, width, seen))
      for (unsigned x = 0; x < width; ++x)
        line->color[x] |= seen[x] ? 0 : (uint32_t)CLEAR;
    for (unsigned x = 0; x < width; ++x) {
      const unsigned color = line->color[x], p = line->priority[x];
      if (!(color & CLEAR) && p >= first[x] && p)
        top[x] = color, first[x] = (uint8_t)p, layer[x] = (uint8_t)n;
    }
    on[count++] = n;
  }
  mixer m = mixer_of(v, y);
  const unsigned haze = hazed(v);
  turning turns[2];
  window_line choose = {0};
  if (haze) {
    const unsigned mosaic = reg(v, 0x22),
                   row = mosaic & (layers & 32 ? 1u : 16u) ? y - y % (1 + (mosaic >> 12)) : y;
    turns[0] = turning_of(v, 0, row), turns[1] = turning_of(v, 1, row);
    choose = window_of(v, 6, y);
  }
  const unsigned back_ratio = reg(v, 0x10c) >> 8 & 31, mixing = m.control, shadows = reg(v, 0xe2);
  const unsigned threshold = (sp >> 8) & 7, condition = (sp >> 12) & 3, direct_on = sp & 32;
  const unsigned sprite_base = ((reg(v, 0xe6) >> 4) & 7) * 256;
  // What the sprite registers say for each of their eight entries.
  uint8_t priorities[8], ratios[8], mixed[8];
  for (unsigned i = 0; i < 8; ++i) {
    const unsigned p = reg(v, 0xf0 + (i & ~1u)) >> (8 * (i & 1)) & 7;
    priorities[i] = (uint8_t)p;
    ratios[i] = reg(v, 0x100 + (i & ~1u)) >> (8 * (i & 1)) & 31;
    mixed[i] = (mixing & 64) && (condition == 0   ? p <= threshold
                                 : condition == 1 ? p == threshold
                                                  : p >= threshold); // or by the colour's own bit
  }
  const window_line shown = window_of(v, 5, y);
  const int partly = seen_of(&shown, NULL, width, seen);
  for (unsigned x = 0; x < width; ++x) {
    const unsigned pixel = dots[x];
    unsigned color = top[x], n = layer[x];
    // Only if the uppermost dot is mixed does the order of those below matter.
    dot sprite_dot = {.priority = 0};
    int shadow = 0, mixes = (int)(mixing & 31) >> n & 1;
    if (pixel && !(pixel & masked) && (!partly || seen[x])) {
      const sprite_info sprite = sprite_attributes(type, pixel);
      const int own = direct_on && (pixel & 32768);
      const unsigned id = own ? 0 : sprite.priority & 7, calc = own ? 0 : sprite.calculation;
      const unsigned p = priorities[id];
      if (!own && (sprite.normal_shadow || (sprite.msb_shadow && pixel == 32768)))
        shadow = p && p >= first[x] && (shadows & (1u << n)) &&
                 (sprite.normal_shadow || (shadows & 256));
      else if (p) {
        const unsigned raw =
            own ? 0x80000000u | expand(pixel) : v->colors[(sprite.color + sprite_base) & 2047];
        shadow = !own && sprite.msb_shadow && p >= first[x];
        sprite_dot = (dot){raw & 0xffffff,
                           p,
                           6,
                           ratios[calc],
                           condition == 3 ? (mixing & 64) && raw >> 31 : mixed[id],
                           own};
        if (p >= first[x])
          color = sprite_dot.color, n = 6, mixes = sprite_dot.mixes;
      }
    }
    if (mixes) {
      dot d[DOTS] = {{.color = backdrop, .layer = 5, .ratio = back_ratio, .direct = 1},
                     {.layer = 5},
                     {.layer = 5},
                     {.layer = 5}};
      for (unsigned i = 0; i < count; ++i) {
        const unsigned k = on[i], p = lines[k].priority[x];
        if (!(lines[k].color[x] & CLEAR) && p)
          pile(d, lines[k].color[x], p, k, weight[k], (int)(mixing >> k & 1), direct[k]);
      }
      if (sprite_dot.priority)
        pile(d, sprite_dot.color, sprite_dot.priority, 6, sprite_dot.ratio, sprite_dot.mixes,
             sprite_dot.direct);
      if (haze)
        m.line_color =
            hazy(v, &m, &turns[haze >> 1 == 3 ? !shows(&choose, x, 0) : haze >> 1 & 1], x);
      color = mix(&m, d);
    } else
      color = shifted(&m, color, n);
    v->frame[y][x] = shadow ? darkened(color) : color;
  }
}

static void draw(sat_video *v) {
  unsigned y = (reg(v, 0) & 192) == 192 ? v->line * 2 + v->field : v->line;
  if (!(reg(v, 0) & 32768))
    memset(v->frame[y], 0, v->width * sizeof v->frame[0][0]);
  else if (!v->reference)
    draw_line(v, y);
  else
    for (unsigned x = 0; x < v->width; x++)
      v->frame[y][x] = composite(v, x, y);
}
void sat_video_scan(sat_video *v) {
  if (!v->defer || v->noted == sizeof v->note / sizeof *v->note) {
    draw(v);
    return;
  }
  sat_line *n = &v->note[v->noted++];
  memcpy(n->reg, v->reg, sizeof n->reg);
  n->line = v->line, n->width = v->width, n->field = v->field;
  n->cycles = v->cycles, n->tvmr = v->tvmr;
  n->writes = v->logged;
}

static void draw_early(sat_video *v);
static void put_logged(sat_video *v, uint32_t at, uint32_t value) {
  uint8_t *p = at >> 19 & 1 ? v->cram + (at & 0xfff) : v->v2 + (at & 0x7ffff);
  (void)memory(p, at >> 24, 1, &value);
  if (at >> 19 & 1)
    recolor(v, at & 0xfff, at >> 24);
}
// Notes a write to come, if a noted line or the picture does not have it.
static void log_write(sat_video *v, uint32_t at, const uint8_t *p, unsigned width, uint32_t value) {
  if (!v->noted && !v->followed)
    return;
  uint32_t before = 0;
  (void)memory((uint8_t *)(uintptr_t)p, width, 0, &before);
  value &= sh2_mask(width);
  if (before == value)
    return;
  if (v->logged == SAT_VIDEO_LOG) {
    draw_early(v);
    return;
  }
  v->log[v->logged++] = (sat_video_write){at | width << 24, value, before};
}

// ---- The same line as data (ADR 0398) ----
// Reads what draw_line reads, in the same order, and leaves the dots to another renderer.
static uint32_t describe_surface(const sat_video *v, sat_scene *o, unsigned n, int rot,
                                 unsigned param) {
  const surface s = surface_of(v, n, rot, param);
  sat_scene_surface d = {.fmt = s.fmt,
                         .bitmap = s.bitmap,
                         .width = s.width,
                         .height = s.height,
                         .base = s.base,
                         .pal = s.pal,
                         .special = s.special,
                         .shift = s.shift,
                         .bytes = s.bytes,
                         .wide = s.wide,
                         .tall = s.tall,
                         .planes = s.planes,
                         .opaque = s.opaque,
                         .offset = s.offset,
                         .names = s.names,
                         .pixels = s.pixels,
                         .over = (unsigned)s.over,
                         .edge_x = s.edge_x,
                         .edge_y = s.edge_y,
                         .beyond = s.beyond,
                         .ctl = s.ctl,
                         .by_character = (unsigned)s.by_character};
  memcpy(d.map, s.map, sizeof d.map);
  for (unsigned i = o->surfaces; i-- > 0;)
    if (!memcmp(&o->surface[i], &d, sizeof d))
      return i;
  if (o->surfaces == SAT_SCENE_SURFACES) // a different one every few lines: the last will do
    return SAT_SCENE_SURFACES - 1;
  o->surface[o->surfaces] = d;
  return o->surfaces++;
}
static sat_scene_window describe_window(const sat_video *v, unsigned layer, unsigned y) {
  const window_line w = window_of(v, layer, y);
  return (sat_scene_window){.control = w.control,
                            .always = (unsigned)w.always,
                            .left = {w.left[0], w.left[1]},
                            .right = {w.right[0], w.right[1]},
                            .row = (unsigned)(w.row[0] | w.row[1] << 1)};
}
static void describe(sat_video *v) {
  sat_scene *o = v->scene;
  const int dense = (reg(v, 0) & 192) == 192;
  const unsigned y = dense ? v->line * 2 + v->field : v->line;
  o->width = v->width;
  o->height = v->output_height;
  o->odd = dense ? 2 + v->field : 0;
  o->native = v->tvmr & 3;
  if (!o->lines++) {
    memcpy(o->v2, v->v2, sizeof v->v2);
    memcpy(o->cram, v->cram, sizeof v->cram);
    memcpy(o->fb, v->fb[v->front], sizeof o->fb);
  }
  sat_scene_line *l = &o->line[y];
  memset(l, 0, sizeof *l);
  l->shown = reg(v, 0) >> 15;
  if (!l->shown)
    return;
  color_all(v);
  if (!o->palettes || (memcmp(o->palette[o->palettes - 1], v->colors, sizeof v->colors) &&
                       o->palettes < SAT_SCENE_PALETTES))
    memcpy(o->palette[o->palettes++], v->colors, sizeof v->colors);
  l->palette = o->palettes - 1;
  const mixer m = mixer_of(v, y);
  const unsigned back = table(v, 0xac), mosaic = reg(v, 0x22);
  l->backdrop = back ? expand(vr(v, back + ((reg(v, 0xac) & 32768) ? 2 * y : 0))) : 0;
  l->line_color = m.line_color, l->line_ratio = m.line_ratio;
  l->haze = hazed(v) ? hazed(v) | (m.line_code & 0x780) : 0;
  l->back_ratio = reg(v, 0x10c) >> 8 & 31;
  l->control = m.control, l->lined = m.lined, l->shifting = m.shifting;
  l->small = (unsigned)m.small, l->extended = (unsigned)m.extended;
  memcpy(l->up, m.up, sizeof m.up);
  memcpy(l->down, m.down, sizeof m.down);
  l->shadows = reg(v, 0xe2);
  l->sprites = reg(v, 0xe0);
  l->sprite_base = ((reg(v, 0xe6) >> 4) & 7) * 256;
  for (unsigned i = 0; i < 8; ++i) {
    l->priorities |= (reg(v, 0xf0 + (i & ~1u)) >> (8 * (i & 1)) & 7) << 4 * i;
    l->ratios[i / 4] |= (reg(v, 0x100 + (i & ~1u)) >> (8 * (i & 1)) & 31) << 8 * (i % 4);
  }
  l->rotation_mode = reg(v, 0xb0) & 3;
  l->coefficients = reg(v, 14) >> 15;
  l->sprite_window = describe_window(v, 5, y);
  l->rotation_window = describe_window(v, 6, y);
  const unsigned layers = reg(v, 32);
  if (layers & 48)
    for (unsigned i = 0; i < 2; ++i) {
      const turning t =
          turning_of(v, i, mosaic & (i ? 1u : 16u) ? y - y % (1 + (mosaic >> 12)) : y);
      sat_scene_turn *d = &l->turn[i];
      for (unsigned k = 0; k < 2; ++k) {
        d->at[k] = (int32_t)t.at[k], d->step[k] = (int32_t)t.step[k];
        d->origin[k] = (int32_t)t.origin[k], d->k[k] = t.k[k];
      }
      d->index = t.index, d->index_step = t.index_step, d->ctl = t.ctl, d->banks = t.banks;
    }
  for (unsigned n = 0; n < 5; ++n) {
    sat_scene_layer *d = &l->layer[n];
    d->priority = reg(v, 0xf8 + (n & ~1u)) >> (8 * (n & 1)) & 7;
    d->on = (layers & (n ? 1u << n : 33u)) && (d->priority || (reg(v, 0xea) >> (2 * n) & 3) == 1);
    if (!d->on)
      continue;
    d->weight = reg(v, 0x108 + (n & ~1u)) >> (8 * (n & 1)) & 31;
    d->direct = (unsigned)direct_layer(v, n);
    d->rotates = n == 4 || (n == 0 && (layers & 32));
    d->mosaic = mosaic & (1u << n) ? 1 + ((mosaic >> 8) & 15) : 0;
    d->window = describe_window(v, n, y);
    d->surface[0] = describe_surface(v, o, n, d->rotates != 0, 0);
    d->surface[1] = d->rotates ? describe_surface(v, o, n, 1, 1) : d->surface[0];
    if (d->rotates)
      continue;
    const travel t = travel_of(v, n, d->mosaic ? y - y % (1 + (mosaic >> 12)) : y);
    const unsigned whole = n >= 2 ? 16 : 0;
    d->sx = t.sx << whole, d->sy = t.sy << whole, d->dx = t.dx, d->dy = t.dy;
    if (n < 2 && (reg(v, 0x9a) >> (8 * n) & 1)) {
      unsigned entries;
      d->columns = (cells(v, n, &entries) & 0x7ffff) + 1;
      d->between = entries - 1;
    }
  }
}

// Draws noted lines, each from the memories as they were then: those of `v` are at the start of
// the log, and end up at its end.
static void catch_up(sat_video *v) {
  const sat_line now = {
      .line = v->line, .width = v->width, .field = v->field, .cycles = v->cycles, .tvmr = v->tvmr};
  uint8_t reg_now[sizeof v->reg];
  memcpy(reg_now, v->reg, sizeof reg_now);
  unsigned done = 0;
  if (v->scene) {
    v->scene->lines = v->scene->surfaces = v->scene->palettes = 0;
  }
  for (unsigned i = 0; i < v->noted; ++i) {
    const sat_line *n = &v->note[i];
    for (; done < n->writes; ++done)
      put_logged(v, v->log[done].at, v->log[done].now);
    memcpy(v->reg, n->reg, sizeof v->reg);
    v->line = n->line, v->width = n->width, v->field = n->field;
    v->cycles = n->cycles, v->tvmr = n->tvmr;
    draw(v);
    if (v->scene)
      describe(v);
  }
  memcpy(v->reg, reg_now, sizeof reg_now);
  v->line = now.line, v->width = now.width, v->field = now.field;
  v->cycles = now.cycles, v->tvmr = now.tvmr;
  for (; done < v->logged; ++done)
    put_logged(v, v->log[done].at, v->log[done].now);
  v->noted = v->logged = 0;
}

static void rewind_log(sat_video *v) {
  for (unsigned i = v->logged; i-- > 0;)
    put_logged(v, v->log[i].at, v->log[i].before);
}

static void draw_early(sat_video *v) {
  for (unsigned i = 0; i < v->noted; ++i) {
    const sat_line *n = &v->note[i];
    v->early[(n->reg[1] & 192) == 192 ? n->line * 2 + n->field : n->line] = 1;
  }
  rewind_log(v);
  catch_up(v);
  v->followed = 0;
}

void sat_video_take(sat_video *v, sat_video *picture) {
  // Lines drawn early, because something they use was about to change.
  for (unsigned y = 0; y < v->output_height; ++y)
    if (v->early[y]) {
      memcpy(picture->frame[y], v->frame[y], sizeof v->frame[y]);
      v->early[y] = 0;
    }
  if (!v->followed) { // the memories as they were before the logged writes
    rewind_log(v);
    memcpy(picture->v2, v->v2, sizeof v->v2);
    memcpy(picture->cram, v->cram, sizeof v->cram);
    picture->colored = 0;
    for (unsigned i = 0; i < v->logged; ++i)
      put_logged(v, v->log[i].at, v->log[i].now);
  }
  memcpy(picture->log, v->log, v->logged * sizeof *v->log);
  picture->logged = v->logged;
  v->logged = 0;
  v->followed = v->defer;
  memcpy(picture->fb[0], v->fb[v->front], sizeof v->fb[0]);
  picture->front = 0;
  memcpy(picture->note, v->note, v->noted * sizeof *v->note);
  picture->noted = v->noted;
  picture->reference = v->reference;
  picture->width = v->width;
  picture->output_height = v->output_height;
  v->noted = 0;
}

void sat_picture_draw(sat_video *picture) { catch_up(picture); }

// ---- VDP1 drawing ----
// The chip draws every part as a run of lines. A sprite or polygon steps along its two outer edges
// together and joins them with one line a step; a line walks its longer axis, and where the shorter
// one advances it fills the corner with one more pixel, so neighbouring lines leave no holes.
// Edges, texels and Gouraud shades all advance by integer error terms, never by division: which
// texel and shade a pixel gets follows from these terms alone (Mednafen reference, compared pixel
// by pixel on one title's drawings, not hardware-qualified).

// Spreads the change from `from` to `to` over `length` places.
typedef struct {
  int value, step, error, gain, drop;
} ramp;

static ramp ramp_of(int length, int from, int to, int step) {
  const int change = to - from, size = change < 0 ? -change : change, down = change < 0;
  ramp r = {.value = from * step, .step = down ? -step : step};
  if (length <= size) {
    r.gain = 2 * (size + 1);
    r.drop = 2 * length;
    r.error = size + 1 - 2 * length - down;
  } else {
    r.gain = 2 * size;
    r.drop = 2 * (length - 1);
    r.error = down - length;
  }
  return r;
}

// The value at the next place.
static inline int ramp_next(ramp *r) {
  while (r->error >= 0) {
    r->value += r->step;
    r->error -= r->drop;
  }
  r->error += r->gain;
  return r->value;
}

typedef struct {
  ramp part[3];
} shade_ramp;

static shade_ramp shades_of(int length, unsigned from, unsigned to) {
  shade_ramp s;
  for (unsigned i = 0; i < 3; ++i)
    s.part[i] = ramp_of(length, (int)(from >> 5 * i & 31), (int)(to >> 5 * i & 31), 1);
  return s;
}

static inline unsigned shades_next(shade_ramp *s) {
  const int r = ramp_next(&s->part[0]), g = ramp_next(&s->part[1]), b = ramp_next(&s->part[2]);
  return (unsigned)r | (unsigned)g << 5 | (unsigned)b << 10;
}

// A shade of 16 leaves a colour as it is.
static inline unsigned shaded(unsigned color, unsigned shade) {
  unsigned result = color & 0x8000;
  for (unsigned bit = 0; bit < 15; bit += 5) {
    const int c = (int)(color >> bit & 31) + (int)(shade >> bit & 31) - 16;
    result |= (unsigned)(c < 0 ? 0 : c > 31 ? 31 : c) << bit;
  }
  return result;
}

// Coordinates and error terms are 13-bit signed numbers.
static inline int s13(int x) { return (int)((unsigned)(x + 4096) & 8191) - 4096; }

typedef struct {
  int x, y, texel;
  unsigned shade;
} corner;

// One error term: reaching `limit` takes one step and gives `drop` back.
typedef struct {
  int error, gain, drop, limit;
} pace;

static pace pace_of(int distance, int along, int down) {
  return (pace){s13(-along - 1), 2 * distance, 2 * along, down ? -1 : 0};
}
static inline int pace_step(pace *p) {
  p->error = s13(p->error + p->gain);
  if (p->error < p->limit)
    return 0;
  p->error = s13(p->error - p->drop);
  return 1;
}

// An outer edge, walked in `steps` steps although it may be shorter.
typedef struct {
  int x, y, dx, dy;
  unsigned shade;
  pace advance, along_x, along_y;
  shade_ramp shades;
} edge;

static int size_of(int x) { return x < 0 ? -x : x; }

static edge edge_of(const corner *a, const corner *b, int steps, int gouraud) {
  const int dx = s13(b->x - a->x), dy = s13(b->y - a->y), w = size_of(dx), h = size_of(dy);
  const int longest = w > h ? w : h;
  edge e = {.x = a->x, .y = a->y, .dx = dx < 0 ? -1 : 1, .dy = dy < 0 ? -1 : 1};
  e.along_x = pace_of(w, longest, dy < 0);
  e.along_y = pace_of(h, longest, dx < 0);
  e.advance = pace_of(longest, steps, (h > w ? dy : dx) < 0);
  if (gouraud) {
    e.shades = shades_of(longest + 1, a->shade, b->shade);
    e.shade = shades_next(&e.shades);
  }
  return e;
}

static void edge_step(edge *e, int gouraud) {
  if (!pace_step(&e->advance))
    return;
  if (pace_step(&e->along_x))
    e->x += e->dx;
  if (pace_step(&e->along_y))
    e->y += e->dy;
  if (gouraud)
    e->shade = shades_next(&e->shades);
}

enum { UNSEEN = 65536 };

// What the lines of one command have in common.
typedef struct {
  sat_video *v;
  const sat_drawing *d;
  uint8_t *fb;
  unsigned mode, color, solid;
  // Texture: the row's first byte, the format, the colour bank or the 16 table colours.
  unsigned row, format, bank, table[16];
  int ends;
  int gouraud, inside, outside; // user clipping: draw inside or outside its window
} brush;

static unsigned texel_of(brush *b, int x) {
  static const unsigned masks[] = {15, 15, 63, 127, 255};
  const uint8_t *v1 = b->v->v1;
  const unsigned fmt = b->format, ends = !(b->mode & 128), blank = !(b->mode & 64);
  if (fmt >= 5) {
    const unsigned at = fmt > 5 ? 0 : (b->row + 2 * (unsigned)x) & (sizeof b->v->v1 - 2);
    const unsigned raw = word(v1 + at);
    if (ends && (raw & 0xc000) == 0x4000) {
      --b->ends;
      return UNSEEN;
    }
    return blank && raw < 0x4000 ? raw | UNSEEN : raw;
  }
  unsigned raw;
  if (fmt < 2) {
    const uint8_t two = v1[(b->row + ((unsigned)x >> 1)) & (sizeof b->v->v1 - 1)];
    raw = x & 1 ? two & 15u : two >> 4;
  } else
    raw = v1[(b->row + (unsigned)x) & (sizeof b->v->v1 - 1)];
  if (ends && raw == (fmt < 2 ? 15u : 255u)) {
    --b->ends;
    return UNSEEN;
  }
  const unsigned color = fmt == 1 ? b->table[raw] : b->bank | (raw & masks[fmt]);
  return blank && !raw ? UNSEEN : color;
}

static inline int put(const brush *b, int x, int y, unsigned pix, unsigned shade, int seen) {
  const sat_video *v = b->v;
  const unsigned mode = b->mode;
  if (v->interlaced) { // each field holds every other line
    seen &= (unsigned)(y & 1) == v->odd_lines;
    y >>= 1;
  }
  if ((mode & 0x100) && ((x ^ y) & 1))
    seen = 0;
  if (v->tvmr & 1) {
    uint8_t *p = b->fb + ((v->tvmr & 7) == 3 ? (unsigned)(y & 511) * 512 + (unsigned)(x & 511)
                                             : (unsigned)(y & 255) * 1024 + (unsigned)(x & 1023));
    if (seen)
      *p = (uint8_t)(mode & 0x8000 ? (x & 1 ? *p : *p | 128) : pix);
    return mode & 0x8001 ? 6 : 1;
  }
  uint8_t *p = b->fb + 2 * ((unsigned)(y & 255) * 512 + (unsigned)(x & 511));
  if (mode & 0x8000) {
    if (seen)
      p[0] |= 128;
    return 6;
  }
  if (seen) {
    const unsigned old = word(p);
    if (mode & 4)
      pix = shaded(pix, shade);
    switch (mode & 7) {
    case 1: // shadow
      if (!(old & 0x8000))
        return 6;
      pix = 0x8000 | (old & 0x7bde) >> 1;
      break;
    case 5: // a shaded shadow is black
      pix = 0;
      break;
    case 2:
    case 6: // half luminance
      pix = (pix & 0x8000) | (pix & 0x7bde) >> 1;
      break;
    case 3:
    case 7: // half transparent
      if (old & 0x8000)
        pix = (pix + old - ((pix ^ old) & 0x8421)) >> 1;
      break;
    default:
      break;
    }
    p[0] = (uint8_t)(pix >> 8);
    p[1] = (uint8_t)pix;
  }
  return mode & 1 ? 6 : 1;
}

// Draws one line and returns the cycles it takes. `joins` marks a line between two edges, which
// fills its corners and may be left out when it lies outside the clipping window.
static int line(brush *b, corner p, corner q, int textured, int joins, int last) {
  const sat_drawing *d = b->d;
  int cycles = 8;
  p.x &= 8191, p.y &= 8191, q.x &= 8191, q.y &= 8191;
  if (!(b->mode & 0x800)) { // pre-clipping
    const int left = b->inside ? d->left : 0, top = b->inside ? d->top : 0;
    const int right = b->inside ? d->end_x : d->right, bottom = b->inside ? d->end_y : d->bottom;
    cycles += 4;
    // Both ends beyond one side. Bit 12 is the sign of a 13-bit coordinate.
    const int beyond = (((right - p.x) & (right - q.x)) | ((p.x - left) & (q.x - left)) |
                        ((bottom - p.y) & (bottom - q.y)) | ((p.y - top) & (q.y - top))) &
                       4096;
    if (beyond) {
      if (joins && !last)
        return cycles;
      q = p; // a point is left of it
    } else if (p.y == q.y && (p.x > right || (b->inside && p.x < left))) {
      const corner swap = p; // a flat line that starts outside is drawn from its other end
      p = q;
      q = swap;
    }
  }
  const int dx = s13(q.x - p.x), dy = s13(q.y - p.y), w = size_of(dx), h = size_of(dy);
  const int longest = w > h ? w : h, sx = dx < 0 ? -1 : 1, sy = dy < 0 ? -1 : 1, tall = h > w;
  const int limit = joins ? 1 : (tall ? dy : dx) < 0 ? -1 : 0;
  const int gain = 2 * (tall ? w : h), drop = 2 * longest;
  int error = s13(-longest - 1 + (joins != 0));
  // Where the corner pixel lies from the longer axis's step.
  int cx = 0, cy = 0;
  if (tall ? sx == sy : sx != sy)
    cx = tall ? sx : -sx, cy = tall ? -sy : sy;
  shade_ramp shades = {0};
  if (b->gouraud)
    shades = shades_of(longest + 1, p.shade, q.shade);
  ramp along = {0};
  unsigned pix = b->color;
  int seen = b->solid != 0;
  if (textured) {
    b->ends = 2;
    if ((b->mode & 0x1000) && longest < size_of(q.texel - p.texel)) { // every other texel
      b->ends = INT32_MAX;
      along = ramp_of(longest + 1, p.texel >> 1, q.texel >> 1, 2);
      along.value |= (int)b->v->odd_texels;
    } else
      along = ramp_of(longest + 1, p.texel, q.texel, 1);
    pix = texel_of(b, along.value);
  }
  int x = p.x & 2047, y = p.y & 2047, entered = 0;
  const int right = d->right & 1023, bottom = d->bottom & 1023, left = d->left & 1023;
  const int top = d->top & 1023, end_x = d->end_x & 1023, end_y = d->end_y & 1023;
  for (int i = 0; i <= longest; ++i) {
    if (textured) {
      while (along.error >= 0) {
        along.value += along.step;
        along.error -= along.drop;
        pix = texel_of(b, along.value);
        if (!(b->mode & 128) && b->ends <= 0)
          return cycles;
      }
      along.error += along.gain;
      seen = pix < UNSEEN;
    }
    const unsigned shade = b->gouraud ? shades_next(&shades) : 0;
    int corners = 0, px[2], py[2];
    if (i) {
      if (tall)
        y = (y + sy) & 2047;
      else
        x = (x + sx) & 2047;
      error = s13(error + gain);
      if (error >= limit) {
        error = s13(error - drop);
        if (joins) {
          px[0] = (x + cx) & 2047;
          py[0] = (y + cy) & 2047;
          corners = 1;
        }
        if (tall)
          x = (x + sx) & 2047;
        else
          y = (y + sy) & 2047;
      }
    }
    px[corners] = x;
    py[corners] = y;
    for (int k = 0; k <= corners; ++k) {
      const int on_screen = px[k] <= right && py[k] <= bottom;
      const int in_window = px[k] >= left && px[k] <= end_x && py[k] >= top && py[k] <= end_y;
      // Once it has been inside, the line ends where it leaves.
      if (b->inside ? in_window : on_screen)
        entered = 1;
      else if (entered)
        return cycles;
      const int visible = on_screen && (!b->inside || in_window) && !(b->outside && in_window);
      cycles += put(b, px[k], py[k], pix & 0xffff, shade, seen && visible);
    }
  }
  return cycles;
}

static int coordinate(const uint8_t *p) { return s13((int)word(p)); }

// Whether polygons and lines show at all: the chip takes the transparency rules from the texture
// format bits, and tests the last word of its memory with them.
static unsigned opaque(const sat_video *v, unsigned mode) {
  brush b = {.v = (sat_video *)(uintptr_t)v, .mode = mode, .format = mode >> 3 & 7};
  if (b.format > 5)
    return 1;
  return texel_of(&b, -1) < UNSEEN;
}

// The four corners of a command, moved to where it is drawn, with their shades.
static void corners_of(const sat_video *v, const uint8_t *c, const sat_drawing *d, corner p[4]) {
  const unsigned ctrl = word(c), op = ctrl & 7, mode = word(c + 4);
  const int w = (c[10] & 63) * 8, h = c[11];
  for (unsigned i = 0; i < 4; ++i) {
    p[i].x = coordinate(c + 12 + i * 4);
    p[i].y = coordinate(c + 14 + i * 4);
  }
  if (op == 0) {
    p[1].x = p[2].x = p[0].x + (w ? w - 1 : 0);
    p[3].x = p[0].x;
    p[1].y = p[0].y;
    p[2].y = p[3].y = p[0].y + (h ? h - 1 : 0);
  } else if (op == 1) {
    // A zoom point and a size, or two opposite corners.
    const unsigned zoom = ctrl >> 8 & 15;
    const corner at = p[0], size = p[1], far = p[2];
    int left = at.x, right = at.x, top = at.y, bottom = at.y;
    switch (zoom & 3) {
    case 0:
      right = far.x;
      break;
    case 1:
      right += size.x;
      break;
    case 2:
      left -= size.x >> 1, right += (size.x + 1) >> 1;
      break;
    default:
      left -= size.x;
    }
    switch (zoom >> 2) {
    case 0:
      bottom = far.y;
      break;
    case 1:
      bottom += size.y;
      break;
    case 2:
      top -= size.y >> 1, bottom += (size.y + 1) >> 1;
      break;
    default:
      top -= size.y;
    }
    p[0].x = p[3].x = left, p[1].x = p[2].x = right;
    p[0].y = p[1].y = top, p[2].y = p[3].y = bottom;
  }
  for (unsigned i = 0; i < 4; ++i) {
    p[i].x += d->x;
    p[i].y += d->y;
    if (mode & 4)
      p[i].shade = word(v->v1 + ((word(c + 28) * 8 + 2 * i) & (sizeof v->v1 - 2)));
  }
}

// Executes one drawing command. Returns its cycles.
static int primitive(sat_video *v, const uint8_t *c, const sat_drawing *d) {
  const unsigned ctrl = word(c), op = ctrl & 7, mode = word(c + 4), color = word(c + 6);
  const int w = (c[10] & 63) * 8, h = c[11], gouraud = (mode & 0x8004) == 4;
  corner p[4] = {{0}};
  int cycles = 0;
  corners_of(v, c, d, p);
  brush b = {.v = v, .d = d, .fb = v->fb[v->front ^ 1], .mode = mode, .color = color};
  b.gouraud = gouraud;
  b.inside = (mode & 0x600) == 0x400;
  b.outside = (mode & 0x600) == 0x600;
  if (op >= 4) {
    b.solid = opaque(v, mode);
    if (op > 4) {
      for (unsigned i = 0; i < (op & 1 ? 4u : 1u); ++i)
        cycles += line(&b, p[i], p[(i + 1) & 3], 0, 0, 1);
      return cycles;
    }
  } else {
    static const unsigned masks[] = {15, 15, 63, 127, 255, 0, 0, 0};
    b.format = mode >> 3 & 7;
    b.bank = color & ~masks[b.format];
    if (b.format == 1)
      for (unsigned i = 0; i < 16; ++i)
        b.table[i] = word(v->v1 + (((color & ~3u) * 8 + 2 * i) & (sizeof v->v1 - 2)));
    cycles += b.format == 1 ? 16 : 0;
  }
  // The longest side of either edge decides how many lines join them.
  int steps = 0;
  const int spans[] = {p[3].x - p[0].x, p[3].y - p[0].y, p[2].x - p[1].x, p[2].y - p[1].y};
  for (unsigned i = 0; i < 4; ++i)
    if (size_of(s13(spans[i])) > steps)
      steps = size_of(s13(spans[i]));
  steps &= 4095;
  edge l = edge_of(&p[0], &p[3], steps, gouraud), r = edge_of(&p[1], &p[2], steps, gouraud);
  const int textured = op < 4, last = h ? h - 1 : 0;
  const unsigned stride = (unsigned)w >> (b.format < 2 ? 1 : 0) << (b.format == 5 ? 1 : 0);
  const unsigned base = word(c + 8) * 8 & (b.format == 5 ? ~15u : ~0u);
  ramp rows = ctrl & 32 ? ramp_of(steps + 1, last, 0, 1) : ramp_of(steps + 1, 0, last, 1);
  const int texels[] = {ctrl & 16 ? (w ? w - 1 : 0) : 0, ctrl & 16 ? 0 : (w ? w - 1 : 0)};
  for (int i = steps; i >= 0; --i) {
    if (textured)
      b.row = base + (unsigned)ramp_next(&rows) * stride;
    const corner a = {l.x, l.y, texels[0], l.shade}, z = {r.x, r.y, texels[1], r.shade};
    cycles += line(&b, a, z, textured, 1, !i);
    edge_step(&l, gouraud);
    edge_step(&r, gouraud);
  }
  return cycles;
}

// Does any row of the character hold the two end codes that cut it short?
static int cut_by_ends(const sat_video *v, unsigned base, unsigned fmt, unsigned w, unsigned h) {
  const unsigned stride = w >> (fmt < 2) << (fmt == 5);
  for (unsigned y = 0; y < h; ++y) {
    unsigned ends = 0;
    for (unsigned x = 0; x < w; ++x) {
      const unsigned at = base + y * stride;
      if (fmt == 5)
        ends += (word(v->v1 + ((at + 2 * x) & 0x7fffe)) & 0xc000) == 0x4000;
      else if (fmt < 2)
        ends += (v->v1[(at + x / 2) & 0x7ffff] >> (x & 1 ? 0 : 4) & 15) == 15;
      else
        ends += v->v1[(at + x) & 0x7ffff] == 255;
    }
    if (ends >= 2)
      return 1;
  }
  return 0;
}
int sat_scene_sprites(const sat_video *v, sat_scene_sprite *out, unsigned max) {
  unsigned count = 0;
  if ((v->tvmr & 3) || v->interlaced)
    return -1;
  for (unsigned i = 0; i < SAT_DRAW_LIMIT && !(v->list[i].bytes[0] & 128); ++i) {
    const uint8_t *c = v->list[i].bytes;
    const sat_drawing *d = &v->list[i].clip;
    const unsigned ctrl = word(c), op = ctrl & 15, mode = word(c + 4), color = word(c + 6);
    if ((ctrl & 0x4000) || op > 7)
      continue;
    if (mode & 0x8000) // sets one bit of what is there
      return -1;
    corner p[4] = {{0}};
    corners_of(v, c, d, p);
    const unsigned w = (c[10] & 63u) * 8, h = c[11], fmt = mode >> 3 & 7;
    if (op < 4 && (!w || !h))
      continue;
    if (op >= 4 && !opaque(v, mode))
      continue;
    static const unsigned masks[] = {15, 15, 63, 127, 255, 0, 0, 0};
    sat_scene_sprite s = {.mode = mode, .color = color, .width = w, .height = h};
    s.source = word(c + 8) * 8 & (fmt == 5 ? ~15u : ~0u);
    s.address = v->list[i].address;
    s.bank = color & ~masks[fmt];
    for (unsigned k = 0; k < 4; ++k)
      s.x[k] = p[k].x, s.y[k] = p[k].y, s.shade[k] = p[k].shade;
    const int32_t clip[] = {d->right, d->bottom, d->left, d->top, d->end_x, d->end_y, 0, 0};
    memcpy(s.clip, clip, sizeof clip);
    if (mode & 4)
      s.flags |= SAT_SPRITE_GOURAUD;
    if (op >= 2 && op <= 4)
      s.flags |= SAT_SPRITE_MESH;
    if (op < 4) {
      s.flags |= SAT_SPRITE_TEXTURED | (ctrl & 16 ? SAT_SPRITE_FLIP_X : 0) |
                 (ctrl & 32 ? SAT_SPRITE_FLIP_Y : 0);
      if (!(mode & 128) && cut_by_ends(v, s.source, fmt, w, h))
        s.flags |= SAT_SPRITE_ENDS;
      for (unsigned k = 0; fmt == 1 && k < 16; ++k)
        s.table[k / 2] |= word(v->v1 + (((color & ~3u) * 8 + 2 * k) & 0x7fffe)) << 16 * (k % 2);
    }
    // A polyline is four lines.
    const unsigned pieces = op > 4 ? (op & 1 ? 4 : 1) : 1;
    for (unsigned k = 0; k < pieces; ++k) {
      if (count == max)
        return -1;
      sat_scene_sprite piece = s;
      if (op > 4) {
        const unsigned to = (k + 1) & 3;
        piece.flags |= SAT_SPRITE_LINE;
        piece.x[0] = piece.x[3] = s.x[k], piece.y[0] = piece.y[3] = s.y[k];
        piece.x[1] = piece.x[2] = s.x[to], piece.y[1] = piece.y[2] = s.y[to];
        piece.shade[0] = piece.shade[3] = s.shade[k], piece.shade[1] = piece.shade[2] = s.shade[to];
      }
      out[count++] = piece;
    }
  }
  return (int)count;
}

// Snapshot command words and the effective clip at issue. Texture, lookup
// and Gouraud data are sampled when the corresponding primitive executes.
// `endless` hears of a list that leads back to itself.
static sh2_stop prepare(const sat_video *v, uint64_t now, sat_draw_command *list, int *endless) {
  // The clipping areas and the local origin are registers: they stay from list to list, as the
  // command where the last drawing ended or was cut short found them. Titles set them once.
  sat_drawing d = v->list[v->cursor].clip;
  unsigned pc = 0, ret = 0;
  uint32_t seen[SAT_DRAW_LIMIT] = {0}; // where each command returns to, and one more
  for (unsigned i = 1; i <= SAT_DRAW_LIMIT; ++i) {
    if (now > UINT64_MAX - i)
      return SH2_CYCLE_OVERFLOW;
    if (pc % 32 || pc > sizeof v->v1 - 32)
      return SH2_BAD_INPUT;
    const uint8_t *c = v->v1 + pc;
    unsigned ctrl = word(c);
    const int again = seen[pc / 32] == ret + 1;
    seen[pc / 32] = ret + 1;
    if (list) {
      list[i - 1].clip = d;
      list[i - 1].address = pc / 8;
      memcpy(list[i - 1].bytes, c, 32);
    }
    // A never-written (all-zero) command ends this frame's walk. A title can
    // start automatic drawing before its list is complete; the hardware then
    // chains zero-size sprites through cleared VRAM and draws nothing more.
    // This approximation is not hardware-qualified.
    // A list that leads back to itself has no end: the chip draws it over and over until the
    // frame change stops it, and never reports that it is done. Once is enough here, as long as
    // the program does not change the list.
    if (again) {
      if (endless)
        *endless = 1;
      if (list)
        list[i - 1].bytes[0] = 0xff;
      return SH2_OK;
    }
    static const uint8_t unwritten[32];
    if (!memcmp(c, unwritten, 32)) {
      if (list)
        list[i - 1].bytes[0] = 0x80;
      return SH2_OK;
    }
    if (ctrl & 0x8000)
      return SH2_OK;
    if (!(ctrl & 0x4000))
      switch (ctrl & 15) {
      case 8:
      case 11:
        d.left = (int)(word(c + 12) & 8191);
        d.top = (int)(word(c + 14) & 8191);
        d.end_x = (int)(word(c + 20) & 8191);
        d.end_y = (int)(word(c + 22) & 8191);
        break;
      case 9:
        d.right = (int)(word(c + 20) & 8191);
        d.bottom = (int)(word(c + 22) & 8191);
        break;
      case 10: // 11-bit signed numbers
        d.x = (int)((word(c + 12) + 1024) & 2047) - 1024;
        d.y = (int)((word(c + 14) + 1024) & 2047) - 1024;
        break;
      case 12:
      case 13:
      case 14:
      case 15:
        return SH2_UNSUPPORTED;
      default:
        break;
      }
    switch ((ctrl >> 12) & 3) {
    case 0:
      pc += 32;
      break;
    case 1:
      pc = word(c + 2) * 8 & ~31u; // the two low bits of a link are no address
      break;
    case 2: // one level: a call inside a call keeps the first return address
      ret = ret ? ret : pc + 32;
      pc = word(c + 2) * 8 & ~31u;
      break;
    case 3:
      pc = ret ? ret : pc + 32;
      ret = 0;
      break;
    }
  }
  return SH2_BAD_INPUT;
}

static void tell(const sat_video *v, sat_buffer_event event) {
  if (v->buffers)
    v->buffers(v->buffers_context, v, event);
}

// Rewalk the validated, unchanged VRAM. This keeps invalid lists atomic
// without putting a full VRAM-sized snapshot on the C stack.
static void issue(sat_video *v, uint64_t now) {
  (void)prepare(v, now, v->list, NULL);
  v->drawn = 0;
  v->cursor = 0;
  v->copr = 0;
  v->done = now + 1;
  tell(v, SAT_BUFFER_DRAW);
}

// Clears the buffer on display, once its picture is out.
static void clear(sat_video *v) {
  const unsigned left = v->clear_from >> 9, right = v->clear_to >> 9;
  const unsigned top = v->clear_from & 511, bottom = v->clear_to & 511;
  for (unsigned y = top; y <= bottom; ++y)
    for (unsigned x = left * 8; x < (right + 1) * 8; ++x) {
      // The registers reach past the buffer; its address wraps.
      uint8_t *pixel =
          v->fb[v->front] + (2 * (y * (v->clear_wide ? 256u : 512u) + x) & (sizeof v->fb[0] - 1));
      pixel[0] = (uint8_t)(v->clear_fill >> 8);
      pixel[1] = (uint8_t)v->clear_fill;
    }
}

// The start of a field. The buffers change places, every field or when it was asked for; a
// drawing that is not done then is cut short. The new picture's buffer is cleared while it is
// shown, by the registers as they are now, or only when that was asked for.
// (Mednafen reference, not hardware-qualified.)
static sh2_stop change(sat_video *v) {
  const int swap = !v->manual || (v->asked && v->exchange);
  if (swap && v->automatic) {
    sh2_stop status = prepare(v, v->edge, NULL, NULL);
    if (status != SH2_OK)
      return status;
  }
  if (v->noted && (v->clearing || swap)) // they show the buffer that is about to go
    draw_early(v);
  if (v->clearing) {
    clear(v);
    tell(v, SAT_BUFFER_CLEAR);
  }
  if (swap) {
    v->lopr = v->copr;
    v->front ^= 1;
    v->before = v->drawn;
    v->drawn = 0;
    v->done = 0;
    v->clear_from = v->upper;
    v->clear_to = v->lower;
    v->clear_fill = v->erase;
    v->clear_wide = (v->tvmr & 7) == 3;
    if (v->automatic)
      issue(v, v->edge);
  }
  v->clearing = !v->manual || (v->asked && !v->exchange);
  v->asked = 0;
  return SH2_OK;
}

void sat_video_init(sat_video *v, uint64_t now) {
  memset(v, 0, sizeof *v);
  v->list[0].clip = (sat_drawing){.right = 1023, .bottom = 511, .end_x = 1023, .end_y = 511};
  v->lower = (63 << 9) | 255;
  v->width = SAT_WIDTH;
  v->output_height = v->height = SAT_HEIGHT;
  v->lines = SAT_LINES;
  v->line = SAT_LINES - 1;
  v->hblank = 1;
  v->edge = now;
  const unsigned defaults[][2] = {{0, 1},         {0x78, 1},    {0x7c, 1},      {0x88, 1},
                                  {0x8c, 1},      {0x28, 0x12}, {0x32, 0x8005}, {0x44, 0x1010},
                                  {0x46, 0x1010}, {0xe0, 0x20}};
  for (unsigned i = 0; i < sizeof defaults / sizeof defaults[0]; ++i) {
    v->reg[defaults[i][0]] = (uint8_t)(defaults[i][1] >> 8);
    v->reg[defaults[i][0] + 1] = (uint8_t)defaults[i][1];
  }
}

void sat_video_reset(sat_video *v, uint64_t now) {
  const unsigned pal = v->pal, frames = v->frames; // a host counts on
  // How to draw is the host's choice; the console's reset does not undo it.
  const int reference = v->reference, defer = v->defer;
  void (*buffers)(void *, const sat_video *, sat_buffer_event) = v->buffers;
  void *context = v->buffers_context;
  sat_video_init(v, now);
  v->frames = frames;
  v->reference = reference;
  v->defer = defer;
  v->buffers = buffers;
  v->buffers_context = context;
  tell(v, SAT_BUFFER_LOST);
  memset(v->early, defer != 0, sizeof v->early); // the reset cleared every row
  if (pal) {
    v->pal = 1;
    v->lines = 313;
    v->line = 312;
  }
}

static int allowed(unsigned off, unsigned val) {
  if (off == 0)
    return !(val & ~0x81f3u) && (val & 48) != 48 && (val & 192) != 64;
  // Reserved between VCNT and RAMCTL. Titles upload whole register images
  // that carry a nonzero word here. It is stored and nothing reads it.
  if (off == 12)
    return 1;
  if (off == 14)
    return (val & 0x3000) != 0x3000;
  if (off == 0x28)
    return ((val >> 4) & 7) <= 4;
  if (off == 0x2a)
    return ((val >> 12) & 7) <= 4;
  return off == 2 || off == 6 || off == 0xa || (off >= 0x10 && off <= 0x11e);
}

sh2_stop sat_video_bus(sat_video *v, uint64_t now, uint32_t a, unsigned w, int write,
                       uint32_t *value) {
  if ((w != 1 && w != 2 && w != 4) || a % w)
    return SH2_BUS_ERROR;
  if (a - SAT_V1 <= sizeof v->v1 - w)
    return memory(v->v1 + (a - SAT_V1), w, write, value);
  if (write && a - SAT_FB <= sizeof v->fb[0] - w)
    tell(v, SAT_BUFFER_TOUCHED);
  if (a - SAT_FB <= sizeof v->fb[0] - w)
    return memory(v->fb[v->front ^ 1] + (a - SAT_FB), w, write, value);
  if (a - SAT_V2 <= sizeof v->v2 - w) {
    if ((reg(v, 0) & 32768) && !v->hblank && v->line < v->height && !grant(v, a - SAT_V2, 14))
      return SH2_TIMING_UNAVAILABLE;
    if (write)
      log_write(v, a - SAT_V2, v->v2 + (a - SAT_V2), w, *value);
    return memory(v->v2 + (a - SAT_V2), w, write, value);
  }
  if (w == 1)
    return SH2_BUS_ERROR;
  if (a - SAT_CRAM <= sizeof v->cram - w) {
    for (uint32_t half = 0; write && half <= 2048; half += 2048)
      if (!half || !(reg(v, 14) & 0x3000)) { // 1024 colours: both halves hold the same
        const uint32_t at = (a - SAT_CRAM) ^ half;
        log_write(v, 1u << 19 | at, v->cram + at, w, *value);
        (void)memory(v->cram + at, w, write, value);
        recolor(v, at, w);
      }
    return memory(v->cram + (a - SAT_CRAM), w, write, value);
  }
  // A longword access to the 16-bit VDP2 register block is two word
  // accesses, high word first (not hardware-qualified).
  if (w == 4 && a - SAT_TVMD <= 0x11c) {
    uint32_t high = *value >> 16, low = *value & 65535;
    sh2_stop status = sat_video_bus(v, now, a, 2, write, &high);
    if (status == SH2_OK)
      status = sat_video_bus(v, now, a + 2, 2, write, &low);
    if (status == SH2_OK && !write)
      *value = (high & 65535) << 16 | (low & 65535);
    return status;
  }
  if (w != 2)
    return SH2_BUS_ERROR;
  if (a == SAT_PTMR - 4 && write) {
    if (*value & ~11u)
      return SH2_UNSUPPORTED;
    if ((v->tvmr & 7) != (*value & 7)) {
      v->lower = (*value & 7) == 3 ? (31 << 9) | 511 : (63 << 9) | 255;
    }
    v->tvmr = *value;
    return SH2_OK;
  }
  if (a == SAT_PTMR + 8 && write) {
    v->done = 0;
    return SH2_OK;
  }
  if ((a == SAT_PTMR + 14 || a == SAT_PTMR + 16) && !write) {
    *value = a == SAT_PTMR + 14 ? v->lopr : v->copr;
    return SH2_OK;
  }
  if (a == SAT_PTMR && write && (*value == 0 || *value == 2)) {
    v->automatic = *value == 2;
    return SH2_OK;
  }
  if (write && a >= SAT_PTMR + 2 && a <= SAT_PTMR + 6) {
    uint16_t *reg = a == SAT_PTMR + 2 ? &v->erase : a == SAT_PTMR + 4 ? &v->upper : &v->lower;
    *reg = (uint16_t)*value;
    return SH2_OK;
  }
  if (a == SAT_PTMR - 2 && write) {
    // Frame change control, and double interlace: draw only the odd or even lines, and which
    // texels a high-speed-shrunk sprite takes.
    v->manual = *value >> 1 & 1;
    v->exchange = *value & 1;
    v->asked |= v->manual;
    v->interlaced = (*value & 8) != 0;
    v->odd_lines = (*value & 4) != 0;
    v->odd_texels = (*value & 16) != 0;
    return SH2_OK;
  }
  if (a == SAT_PTMR && write && (*value & 65535) == 1) {
    sh2_stop status = prepare(v, now, NULL, NULL);
    if (status == SH2_OK) {
      v->automatic = 0;
      issue(v, now);
    }
    return status;
  }
  if (a == SAT_PTMR + 12 && !write) {
    *value = (v->drawn ? 2u : 0u) | v->before;
    return SH2_OK;
  }
  unsigned off = a - SAT_TVMD;
  // TVSTAT, HCNT and VCNT are read-only during register block initialization.
  if (write && (off == 4 || off == 8 || off == 10))
    return SH2_OK;
  if (!write && (off == 8 || off == 10)) {
    *value = off == 8 ? (v->hblank ? v->width * 2 : 0) : v->line;
    return SH2_OK;
  }
  if (off == 4 && !write) {
    *value = (v->hblank ? 4u : 0u) | (v->line >= v->height ? 8u : 0u) | v->pal | (v->field << 1);
    return SH2_OK;
  }
  if (off >= sizeof v->reg || !allowed(off, write ? *value & 65535 : word(v->reg + off)))
    return SH2_UNSUPPORTED;
  if (write && off >= 0x10 && off < 0x20)
    v->cycles |= 1u << ((off - 16) / 4);
  if (write && !off) {
    v->width = (*value & 1 ? 352u : 320u) * (*value & 2 ? 2u : 1u);
    v->height = 224 + (*value & 48);
    v->output_height = v->height * ((*value & 192) == 192 ? 2u : 1u);
  }
  return memory(v->reg + off, w, write, value);
}

uint64_t sat_video_due(const sat_video *v) {
  uint64_t edge = v->done && v->done < v->edge ? v->done : v->edge;
  return v->timer_due && v->timer_due < edge ? v->timer_due : edge;
}

static void latch(sat_video *v, unsigned vector) {
  v->signals |= 1u << (vector - SAT_VIN);
  v->pending |= 1u << (vector - SAT_VIN);
}

sh2_stop sat_video_edge(sat_video *v) {
  v->signals = 0;
  if (v->timer_due && v->timer_due == sat_video_due(v)) {
    v->timer_due = 0;
    latch(v, SAT_TIMER1);
    return SH2_OK;
  }
  if (v->done && v->done <= v->edge) {
    const sat_draw_command *cmd = &v->list[v->cursor];
    unsigned ctrl = word(cmd->bytes);
    if (!(ctrl & 0x8000)) {
      int cycles = 16; // the fetch
      if (!(ctrl & 0x4000) && (ctrl & 15) < 8)
        cycles += primitive(v, cmd->bytes, &cmd->clip);
      // Refresh and the display take their share of the chip's memory (Mednafen reference).
      cycles += cycles * (v->tvmr & 1 ? 24 : 48) / 256;
      v->copr = v->list[++v->cursor].address;
      v->done += (unsigned)cycles;
      return SH2_OK;
    }
    if (cmd->bytes[0] == 0xff) {
      // The chip is still going round, reading the list anew each time. A program that started it
      // on an old list writes the new one meanwhile, and waits for the end of that.
      int endless = 0;
      if (prepare(v, v->done, NULL, &endless) != SH2_OK || endless)
        v->done += SAT_HZ / 1000;
      else
        issue(v, v->done);
      return SH2_OK;
    }
    v->done = 0;
    v->drawn = 1;
    latch(v, SAT_DRAW);
    return SH2_OK;
  }
  unsigned active = (word(v->reg) & 1) ? 1408u : 1280u;
  unsigned ticks = v->hblank ? active : (active == 1408 ? 408u : 428u);
  if (UINT64_MAX - v->edge < ticks)
    return SH2_CYCLE_OVERFLOW;
  // The blank of the picture begins and ends with an interrupt, at the start of a line. What the
  // title asks for there still counts: the clearing in the blank is decided, and the buffers
  // change places, when that line is over (Mednafen reference, not hardware-qualified).
  if (!v->hblank && v->line == v->height)
    v->clearing |= (v->tvmr & 8) != 0;
  if (!v->hblank && v->line + 1 == v->lines) {
    sh2_stop status = change(v);
    if (status != SH2_OK)
      return status;
  }
  if (v->hblank) {
    v->line = (v->line + 1) % v->lines;
    if (!v->line) {
      // TVSTAT ODD alternates every field in every scan mode, following the
      // Yabause reference (not hardware-qualified). Titles wait on it even
      // when non-interlaced. Only double-density output uses it for rows.
      v->field ^= 1;
      v->lines = v->pal ? 313 : 263;
    }
    if (!v->line && (v->timer & 1) && !v->compare)
      latch(v, SAT_TIMER0);
    if (v->line + 1 == v->lines) {
      latch(v, SAT_VOUT);
    } else if (v->line == v->height) {
      ++v->frames;
      latch(v, SAT_VIN);
    }
  } else {
    if (v->line < v->height) {
      int compare = v->line + 1 == v->compare;
      if (v->timer & 1) {
        unsigned delay = v->timer1 * 4;
        if (delay > UINT64_MAX - v->edge)
          return SH2_CYCLE_OVERFLOW;
        if (compare)
          latch(v, SAT_TIMER0);
        if (!(v->timer & 256) || compare) {
          if (delay)
            v->timer_due = v->edge + delay;
          else
            latch(v, SAT_TIMER1);
        }
      }
      sat_video_scan(v);
      latch(v, SAT_HIN);
    }
  }
  v->edge += ticks;
  v->hblank ^= 1;
  return SH2_OK;
}

unsigned sat_video_irq(const sat_video *v, unsigned *vector) {
  static const unsigned sources[] = {SAT_VIN, SAT_VOUT, SAT_HIN, SAT_TIMER0, SAT_TIMER1, SAT_DRAW};
  static const unsigned levels[] = {15, 14, 13, 12, 11, 2};
  for (unsigned i = 0; v && i < sizeof sources / sizeof sources[0]; ++i)
    if (v->enabled & v->pending & (1u << (sources[i] - SAT_VIN))) {
      *vector = sources[i];
      return levels[i];
    }
  return 0;
}
