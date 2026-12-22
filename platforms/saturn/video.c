#include "video.h"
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
static unsigned rgb(unsigned high, unsigned low) {
  return ((low >> 3) & 31) | ((low >> 6) & 992) | ((high & 248) << 7);
}
static unsigned palette_word(const sat_video *v, unsigned index) {
  unsigned mode = reg(v, 14) >> 12 & 3;
  if (mode == 2) {
    const uint8_t *p = v->cram + (index & 1023) * 4;
    return rgb(word(p), word(p + 2)) | (word(p) & 32768);
  }
  return word(v->cram + 2 * (index & (mode ? 2047u : 1023u)));
}
static unsigned palette(const sat_video *v, unsigned index) {
  return palette_word(v, index) & 32767;
}
static int grant(const sat_video *v, unsigned addr, unsigned code) {
  unsigned bank = (addr >> 17) & 3;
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
  unsigned bank = (address - SAT_V2) >> 17;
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
      unsigned l = reg(v, off), r = reg(v, off + 4);
      if (reg(v, 0xd8 + i * 4) & 32768) {
        unsigned line = table(v, 0xd8 + i * 4) + y * 4;
        l = vr(v, line);
        r = vr(v, line + 2);
      }
      inside =
          x >= (l >> shift) && x <= (r >> shift) && y >= reg(v, off + 2) && y <= reg(v, off + 6);
    }
    int pass = inside == (int)(field & 1);
    result = result < 0 ? pass : (control & 128) ? result || pass : result && pass;
  }
  return result != 0;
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
  if (flags & 4) {
    sy += (unsigned)fixed(v, pos, 27);
    dy = 0;
    pos += 4;
  }
  if (flags & 8)
    dx = (unsigned)fixed(v, pos, 19);
  if (flags & 1) {
    unsigned both = (reg(v, 0x9a) & 257) == 257;
    sy += (unsigned)fixed(v, table(v, 0x9c) + 4 * ((*x / 8) * (1 + both) + n * both), 27);
  }
  *x = (sx + *x * dx) >> 16;
  *y = (sy + *y * dy) >> 16;
}

// Signed 16.16 rotation parameters. Matrix products stay wide until
// the final sample so negative fractional coordinates round down.
static int rotate(const sat_video *v, unsigned param, unsigned *x, unsigned *y) {
  unsigned p = (table(v, 0xbc) & ~255u) + 128 * param;
  int64_t u =
      fixed(v, p, 29) + (int64_t)*y * fixed(v, p + 12, 19) + (int64_t)*x * fixed(v, p + 20, 19);
  int64_t t =
      fixed(v, p + 4, 29) + (int64_t)*y * fixed(v, p + 16, 19) + (int64_t)*x * fixed(v, p + 24, 19);
  int64_t z = fixed(v, p + 8, 29);
  int k[] = {fixed(v, p + 76, 24), fixed(v, p + 80, 24)};
  unsigned ctl = reg(v, 0xb4) >> (param * 8);
  if (ctl & 1) {
    int64_t idx = (uint32_t)fixed(v, p + 84, 32) + (int64_t)*y * fixed(v, p + 88, 26) +
                  (int64_t)*x * fixed(v, p + 92, 26);
    unsigned a = ((reg(v, 0xb6) >> (param * 8) & 7) << 16) + (unsigned)(idx >> 16);
    unsigned addr = a * (ctl & 2 ? 2u : 4u);
    if (vr(v, addr) & 32768)
      return 0;
    int factor = (ctl & 2) ? signbits(vr(v, addr), 15) * 64 : fixed(v, addr, 24);
    if ((ctl & 12) != 8)
      k[0] = factor;
    if ((ctl & 12) != 4)
      k[1] = factor;
  }
  unsigned *out[] = {x, y};
  for (unsigned i = 0; i < 2; i++) {
    unsigned m = p + 28 + i * 12;
    int64_t origin = signbits(vr(v, p + 60 + 2 * i), 14) * 65536LL + fixed(v, p + 68 + 4 * i, 30);
    int64_t vector[] = {u, t, z}, start = 0, delta = 0;
    for (unsigned j = 0; j < 3; j++) {
      int64_t pivot = signbits(vr(v, p + 52 + 2 * j), 14) * 65536LL;
      int64_t center = signbits(vr(v, p + 60 + 2 * j), 14) * 65536LL;
      int64_t coeff = fixed(v, m + j * 4, 20);
      start += coeff * (pivot - center);
      delta += coeff * (vector[j] - pivot);
    }
    *out[i] = (unsigned)((origin + (start >> 16) + (((delta >> 16) * k[i]) >> 16)) >> 16);
  }
  return 1;
}

enum { CLEAR = 65536 };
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
    if (rot && (reg(v, 0x3a) >> (10 + 4 * param) & 2) && (x >= width || y >= height))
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
    if (rot && (plane & 8) && (px >= wide * planes || py >= tall * planes))
      return CLEAR;
    unsigned map = (py / tall % planes) * planes + px / wide % planes;
    unsigned base = rot ? 0x50 + param * 16 : 0x40 + n * 4;
    unsigned page = (reg(v, base + (map & ~1u)) >> (8 * (map & 1))) & 63;
    unsigned side = 512 / size;
    page = ((bank * 64 + page) & ~(wide * tall - 1)) + py % tall * wide + px % wide;
    unsigned name = (page * side * side + y % 512 / size * side + x % 512 / size) * bytes;
    if (!rot && !grant(v, name, n))
      return CLEAR;
    unsigned data = vr(v, name), flip, tile;
    if (bytes == 4) {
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
  if (!rot && !grant(v, addr, 4 + n))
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
    return data & 32767;
  unsigned offset = (reg(v, n == 4 ? 0xe6 : 0xe4) >> (n == 4 ? 0 : 4 * n)) & 7;
  return palette(v, offset * 256 + (fmt == 2 ? 0 : pal) + data);
}
static unsigned compose(const sat_video *v, unsigned top, unsigned under, unsigned layer,
                        unsigned ratio, int calculate) {
  unsigned result = 0;
  unsigned flag = 1u << layer;
  for (unsigned b = 0; b < 15; b += 5) {
    int a = (int)(top >> b & 31), c = (int)(under >> b & 31);
    if (calculate && (reg(v, 0xec) & flag))
      a = reg(v, 0xec) & 256 ? a + c : (a * (31 - (int)ratio) + c * (int)ratio) / 31;
    if (reg(v, 0x110) & flag) {
      unsigned set = (reg(v, 0x112) & flag) ? 0x11a : 0x114;
      a += signbits(reg(v, set + 2 * (b / 5)), 9) / 8;
    }
    result |= (unsigned)(a < 0 ? 0 : a > 31 ? 31 : a) << b;
  }
  return result;
}
// VDP2 manual 6.3. Framebuffer readout uses just the start coordinates
// and increments of parameter A. Keep nine fractional bits at each step.
static unsigned frame_axis(const sat_video *v, unsigned axis, unsigned x, unsigned y) {
  unsigned p = (table(v, 0xbc) & ~255u) + axis * 4;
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

static unsigned composite(const sat_video *v, unsigned x, unsigned y) {
  unsigned layers = reg(v, 32), sp = reg(v, 0xe0), type = sp & 15;
  const uint8_t *front = v->fb[v->front];
  unsigned sx = x / (v->width > 352 ? 2u : 1u), sy = y & 255;
  unsigned pixel;
  if (v->tvmr & 2) {
    unsigned column = frame_axis(v, 0, sx, y) & 511;
    unsigned line = frame_axis(v, 1, sx, y);
    pixel = (v->tvmr & 1) ? front[(line & 511) * 512 + column]
                          : word(front + 2 * ((line & 255) * 512 + column));
  } else if (v->tvmr & 1)
    pixel = front[sy * 1024 + x];
  else
    pixel = word(front + 2 * (sy * 512 + sx));
  sprite_info sprite = sprite_attributes(type, pixel);
  int window = (sp & 16) && sprite.msb_shadow;
  unsigned back = table(v, 0xac);
  unsigned top = back ? vr(v, back + ((reg(v, 0xac) & 32768) ? 2 * y : 0)) & 32767 : 0;
  unsigned first = 0, second = 0, under = 0, layer = 5, ratio = 0;
  int calculate = 1, shadow = 0;
  const unsigned order[] = {3, 2, 1, 0, 4, 6};
  for (unsigned i = 0; i < 6; i++) {
    unsigned n = order[i], p, color, weight;
    if (n == 6) {
      if (!pixel || window || !visible(v, 5, x, y, 0))
        continue;
      unsigned id = sprite.priority, calc = sprite.calculation;
      unsigned msb = 1;
      int direct = (sp & 32) && (pixel & 32768);
      if (direct)
        id = calc = 0;
      p = reg(v, 0xf0 + (id & ~1u)) >> (8 * (id & 1)) & 7;
      if (direct) {
        color = pixel & 32767;
      } else {
        // VDP2 14.1. Normal shadows take precedence over MSB shadows.
        // Transparent shadows also require TPSDSL. Keep the receiver's
        // colour processing intact until the final brightness reduction.
        if (sprite.normal_shadow || (sprite.msb_shadow && pixel == 32768)) {
          unsigned control = reg(v, 0xe2);
          shadow = p && p >= first && (control & (1u << layer)) &&
                   (sprite.normal_shadow || (control & 256));
          continue;
        }
        shadow = sprite.msb_shadow && p && p >= first;
        unsigned raw = palette_word(v, sprite.color + ((reg(v, 0xe6) >> 4) & 7) * 256);
        msb = raw >> 15;
        color = raw & 32767;
      }
      unsigned threshold = (sp >> 8) & 7, condition = (sp >> 12) & 3;
      calculate = condition == 0   ? p <= threshold
                  : condition == 1 ? p == threshold
                  : condition == 2 ? p >= threshold
                                   : msb != 0;
      weight = reg(v, 0x100 + (calc & ~1u)) >> (8 * (calc & 1)) & 31;
    } else {
      if (!(layers & (n ? 1u << n : 33u)) || !visible(v, n, x, y, window))
        continue;
      p = reg(v, 0xf8 + (n & ~1u)) >> (8 * (n & 1)) & 7;
      color = background(v, n, x, y, &p);
      weight = reg(v, 0x108 + (n & ~1u)) >> (8 * (n & 1)) & 31;
    }
    if (!p || color == CLEAR)
      continue;
    if (p >= first) {
      under = top;
      second = first;
      top = color;
      first = p;
      layer = n;
      ratio = weight;
    } else if (p >= second) {
      second = p;
      under = color;
    }
  }
  if (reg(v, 0xe8) & (1u << layer)) {
    unsigned a = table(v, 0xa8) + ((reg(v, 0xa8) & 32768) ? y * 2 : 0);
    under = palette(v, vr(v, a) & 2047);
  }
  unsigned result = compose(v, top, under, layer, ratio, layer != 6 || calculate);
  return shadow ? (result & 0x7bde) >> 1 : result;
}
// ---- One line at a time (ADR 0383) ----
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
    unsigned l = reg(v, off), r = reg(v, off + 4);
    if (reg(v, 0xd8 + i * 4) & 32768) {
      unsigned line = table(v, 0xd8 + i * 4) + y * 4;
      l = vr(v, line);
      r = vr(v, line + 2);
    }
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
  s.names = rot ? 15 : granted_banks(v, n);
  s.pixels = rot ? 15 : granted_banks(v, 4 + n);
  s.bitmap = (n < 2 || n == 4) && (attr & 2);
  if (s.bitmap) {
    s.width = (attr & 8) ? 1024 : 512;
    s.height = (attr & 4) ? 512 : 256;
    s.over = rot && (reg(v, 0x3a) >> (10 + 4 * param) & 2);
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
  s.over = rot && (s.plane & 8);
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
    if (s->over && (x >= s->width || y >= s->height))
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
      s->granted = !(s->over && (px >= s->wide * s->planes || py >= s->tall * s->planes));
      if (s->granted) {
        unsigned map = (py / s->tall % s->planes) * s->planes + px / s->wide % s->planes;
        unsigned page = s->map[map] + py % s->tall * s->wide + px % s->wide,
                 side = 512u >> s->shift;
        unsigned name =
            (page * side * side + (y % 512 >> s->shift) * side + (x % 512 >> s->shift)) * s->bytes;
        s->granted = s->names >> ((name >> 17) & 3) & 1;
        unsigned data = vr(v, name);
        if (s->bytes == 4) {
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
    return data & 32767;
  return palette(v, s->offset + (fmt == 2 ? 0 : pal) + data);
}

// Rotation parameters of a line: positions advance linearly along it.
typedef struct {
  int64_t at[2], step[2], origin[2], index, index_step;
  int k[2];
  unsigned ctl, bank;
} turning;

static turning turning_of(const sat_video *v, unsigned param, unsigned y) {
  turning t = {.ctl = reg(v, 0xb4) >> (param * 8)};
  unsigned p = (table(v, 0xbc) & ~255u) + 128 * param;
  const int64_t from[] = {fixed(v, p, 29) + (int64_t)y * fixed(v, p + 12, 19),
                          fixed(v, p + 4, 29) + (int64_t)y * fixed(v, p + 16, 19),
                          fixed(v, p + 8, 29)};
  const int64_t along[] = {fixed(v, p + 20, 19), fixed(v, p + 24, 19), 0};
  t.k[0] = fixed(v, p + 76, 24);
  t.k[1] = fixed(v, p + 80, 24);
  t.index = (uint32_t)fixed(v, p + 84, 32) + (int64_t)y * fixed(v, p + 88, 26);
  t.index_step = fixed(v, p + 92, 26);
  t.bank = (reg(v, 0xb6) >> (param * 8) & 7) << 16;
  for (unsigned i = 0; i < 2; i++) {
    unsigned m = p + 28 + i * 12;
    int64_t start = 0;
    for (unsigned j = 0; j < 3; j++) {
      int64_t pivot = signbits(vr(v, p + 52 + 2 * j), 14) * 65536LL;
      int64_t center = signbits(vr(v, p + 60 + 2 * j), 14) * 65536LL;
      int64_t coeff = fixed(v, m + j * 4, 20);
      start += coeff * (pivot - center);
      t.at[i] += coeff * (from[j] - pivot);
      t.step[i] += coeff * along[j];
    }
    t.origin[i] = signbits(vr(v, p + 60 + 2 * i), 14) * 65536LL + fixed(v, p + 68 + 4 * i, 30) +
                  (start >> 16);
  }
  return t;
}

static inline int turned(const sat_video *v, const turning *t, unsigned *x, unsigned *y) {
  int k0 = t->k[0], k1 = t->k[1];
  const int64_t column = *x;
  if (t->ctl & 1) {
    unsigned a = t->bank + (unsigned)((t->index + column * t->index_step) >> 16);
    unsigned addr = a * (t->ctl & 2 ? 2u : 4u);
    if (vr(v, addr) & 32768)
      return 0;
    int factor = (t->ctl & 2) ? signbits(vr(v, addr), 15) * 64 : fixed(v, addr, 24);
    if ((t->ctl & 12) != 8)
      k0 = factor;
    if ((t->ctl & 12) != 4)
      k1 = factor;
  }
  *x = (unsigned)((t->origin[0] + ((((t->at[0] + column * t->step[0]) >> 16) * k0) >> 16)) >> 16);
  *y = (unsigned)((t->origin[1] + ((((t->at[1] + column * t->step[1]) >> 16) * k1) >> 16)) >> 16);
  return 1;
}

typedef struct {
  uint32_t color[704]; // CLEAR where the layer shows nothing
  uint8_t priority[704];
} layer_line;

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
  // Without vertical cell scroll a row stays a row, and columns advance evenly.
  unsigned sx = 0, sy = row, dx = 0;
  if (!by_cell) {
    if (n >= 2)
      scroll(v, n, &sx, &sy);
    else {
      unsigned off = 0x70 + n * 16, flags = reg(v, 0x9a) >> (8 * n);
      unsigned stride = ((flags >> 1) & 1) + ((flags >> 2) & 1) + ((flags >> 3) & 1);
      unsigned pos = table(v, 0xa0 + n * 4) + 4 * stride * (row >> ((flags >> 4) & 3));
      sx = offset(v, off);
      sy = offset(v, off + 4);
      dx = increment(v, off + 8);
      unsigned dy = increment(v, off + 12);
      if (flags & 2)
        sx += (unsigned)fixed(v, pos, 27), pos += 4;
      if (flags & 4)
        sy += (unsigned)fixed(v, pos, 27), dy = 0, pos += 4;
      if (flags & 8)
        dx = (unsigned)fixed(v, pos, 19);
      sy = (sy + row * dy) >> 16;
    }
  }
  for (unsigned x = 0; x < width; ++x) {
    unsigned px = blocks ? x - x % block_x : x, py = row, p = base;
    if (by_cell)
      scroll(v, n, &px, &py);
    else if (n >= 2)
      px += sx, py = sy;
    else
      px = (sx + px * dx) >> 16, py = sy;
    out->color[x] = pixel_of(v, &s, px, py, &p);
    out->priority[x] = (uint8_t)p;
  }
}

static void draw_line(sat_video *v, unsigned y) {
  static const unsigned order[] = {3, 2, 1, 0, 4};
  layer_line lines[5];
  window_line windows[7];
  const unsigned layers = reg(v, 32), sp = reg(v, 0xe0), type = sp & 15, width = v->width;
  unsigned on[5], count = 0, weight[5];
  for (unsigned i = 0; i < 5; ++i) {
    unsigned n = order[i];
    // A layer is off without its bit, and shows nothing at priority 0 unless characters raise it.
    if (!(layers & (n ? 1u << n : 33u)))
      continue;
    if (!(reg(v, 0xf8 + (n & ~1u)) >> (8 * (n & 1)) & 7) && (reg(v, 0xea) >> (2 * n) & 3) != 1)
      continue;
    weight[n] = reg(v, 0x108 + (n & ~1u)) >> (8 * (n & 1)) & 31;
    windows[n] = window_of(v, n, y);
    draw_layer(v, n, y, &lines[n]);
    on[count++] = n;
  }
  windows[5] = window_of(v, 5, y);
  const unsigned back = table(v, 0xac);
  const unsigned backdrop = back ? vr(v, back + ((reg(v, 0xac) & 32768) ? 2 * y : 0)) & 32767 : 0;
  const unsigned lined = reg(v, 0xe8),
                 line_at = table(v, 0xa8) + ((reg(v, 0xa8) & 32768) ? y * 2 : 0);
  const unsigned line_color = palette(v, vr(v, line_at) & 2047);
  const unsigned mixing = reg(v, 0xec), shifting = reg(v, 0x110), shadows = reg(v, 0xe2);
  const unsigned threshold = (sp >> 8) & 7, condition = (sp >> 12) & 3, direct_on = sp & 32;
  const unsigned sprite_base = ((reg(v, 0xe6) >> 4) & 7) * 256;
  const uint8_t *front = v->fb[v->front];
  for (unsigned x = 0; x < width; ++x) {
    unsigned sx = x / (width > 352 ? 2u : 1u), pixel;
    if (v->tvmr & 2) {
      unsigned column = frame_axis(v, 0, sx, y) & 511, line = frame_axis(v, 1, sx, y);
      pixel = (v->tvmr & 1) ? front[(line & 511) * 512 + column]
                            : word(front + 2 * ((line & 255) * 512 + column));
    } else if (v->tvmr & 1)
      pixel = front[(y & 255) * 1024 + x];
    else
      pixel = word(front + 2 * ((y & 255) * 512 + sx));
    sprite_info sprite = {0};
    if (pixel)
      sprite = sprite_attributes(type, pixel);
    const int window = (sp & 16) && sprite.msb_shadow;
    unsigned top = backdrop, first = 0, second = 0, under = 0, layer = 5, ratio = 0;
    int calculate = 1, shadow = 0;
    for (unsigned i = 0; i < count; ++i) {
      unsigned n = on[i], color = lines[n].color[x], p = lines[n].priority[x];
      if (color == CLEAR || !p || !shows(&windows[n], x, window))
        continue;
      if (p >= first) {
        under = top;
        second = first;
        top = color;
        first = p;
        layer = n;
        ratio = weight[n];
      } else if (p >= second) {
        second = p;
        under = color;
      }
    }
    if (pixel && !window && shows(&windows[5], x, 0)) {
      unsigned id = sprite.priority, calc = sprite.calculation, msb = 1, color;
      const int direct = direct_on && (pixel & 32768);
      if (direct)
        id = calc = 0;
      unsigned p = reg(v, 0xf0 + (id & ~1u)) >> (8 * (id & 1)) & 7;
      int drawn = 1;
      if (direct)
        color = pixel & 32767;
      else if (sprite.normal_shadow || (sprite.msb_shadow && pixel == 32768)) {
        shadow = p && p >= first && (shadows & (1u << layer)) &&
                 (sprite.normal_shadow || (shadows & 256));
        drawn = 0;
        color = 0;
      } else {
        shadow = sprite.msb_shadow && p && p >= first;
        unsigned raw = palette_word(v, sprite.color + sprite_base);
        msb = raw >> 15;
        color = raw & 32767;
      }
      if (drawn) {
        calculate = condition == 0   ? p <= threshold
                    : condition == 1 ? p == threshold
                    : condition == 2 ? p >= threshold
                                     : msb != 0;
        if (p >= first && p) {
          under = top;
          top = color;
          layer = 6;
          ratio = reg(v, 0x100 + (calc & ~1u)) >> (8 * (calc & 1)) & 31;
        } else if (p && p >= second)
          under = color;
      }
    }
    const unsigned flag = 1u << layer;
    if (lined & flag)
      under = line_color;
    if ((mixing | shifting) & flag)
      top = compose(v, top, under, layer, ratio, layer != 6 || calculate);
    v->frame[y][x] = (uint16_t)(shadow ? (top & 0x7bde) >> 1 : top);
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
      v->frame[y][x] = (uint16_t)composite(v, x, y);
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
}

// Draws noted lines from the memories as they are now.
static void catch_up(sat_video *v) {
  const sat_line now = {
      .line = v->line, .width = v->width, .field = v->field, .cycles = v->cycles, .tvmr = v->tvmr};
  uint8_t reg_now[sizeof v->reg];
  memcpy(reg_now, v->reg, sizeof reg_now);
  for (unsigned i = 0; i < v->noted; ++i) {
    const sat_line *n = &v->note[i];
    memcpy(v->reg, n->reg, sizeof v->reg);
    v->line = n->line, v->width = n->width, v->field = n->field;
    v->cycles = n->cycles, v->tvmr = n->tvmr;
    draw(v);
  }
  memcpy(v->reg, reg_now, sizeof reg_now);
  v->line = now.line, v->width = now.width, v->field = now.field;
  v->cycles = now.cycles, v->tvmr = now.tvmr;
  v->noted = 0;
}

static void draw_early(sat_video *v) {
  for (unsigned i = 0; i < v->noted; ++i) {
    const sat_line *n = &v->note[i];
    v->early[(n->reg[1] & 192) == 192 ? n->line * 2 + n->field : n->line] = 1;
  }
  catch_up(v);
}

void sat_video_take(sat_video *v, sat_video *picture) {
  // Lines drawn early, because something they use was about to change.
  for (unsigned y = 0; y < v->output_height; ++y)
    if (v->early[y]) {
      memcpy(picture->frame[y], v->frame[y], sizeof v->frame[y]);
      v->early[y] = 0;
    }
  memcpy(picture->v2, v->v2, sizeof v->v2);
  memcpy(picture->cram, v->cram, sizeof v->cram);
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

static int coord(const uint8_t *p) {
  unsigned u = word(p);
  return u < 32768 ? (int)u : (int)u - 65536;
}

static void plot(sat_video *v, const sat_drawing *d, int x, int y, unsigned rgb, unsigned mode) {
  if (x < 0 || y < 0 || x > d->right || y > d->bottom)
    return;
  if ((mode & 0x100) && ((x ^ y) & 1))
    return;
  if (mode & 0x400) {
    int inside = x >= d->left && x <= d->end_x && y >= d->top && y <= d->end_y;
    if (inside == !!(mode & 0x200))
      return;
  }
  if (v->tvmr & 1) {
    v->fb[v->front ^ 1][y * ((v->tvmr & 7) == 3 ? 512 : 1024) + x] = (uint8_t)rgb;
    return;
  }
  uint8_t *p = v->fb[v->front ^ 1] + 2 * (y * 512 + x);
  unsigned old = word(p);
  if (mode & 0x8000)
    rgb = old | 32768;
  else
    switch (mode & 3) {
    case 1:
      if (!(old & 0x8000))
        return;
      rgb = 0x8000 | ((old & 0x7bde) >> 1);
      break;
    case 2:
      rgb = 0x8000 | ((rgb & 0x7bde) >> 1);
      break;
    case 3:
      if (old & 0x8000)
        rgb = 0x8000 | ((old & rgb & 0x7fff) + (((old ^ rgb) & 0x7bde) >> 1));
      break;
    }
  p[0] = (uint8_t)(rgb >> 8);
  p[1] = (uint8_t)rgb;
}

static int lerp(int a, int b, int n, int count) { return count ? a + (b - a) * n / count : a; }
static int distance(int x, int y) {
  if (x < 0)
    x = -x;
  if (y < 0)
    y = -y;
  return x > y ? x : y;
}
static unsigned shade(unsigned color, const unsigned g[4], int row, int rows, int col, int cols) {
  unsigned result = color & 32768;
  for (unsigned bit = 0; bit < 15; bit += 5) {
    int l = lerp((int)(g[0] >> bit & 31), (int)(g[3] >> bit & 31), row, rows);
    int r = lerp((int)(g[1] >> bit & 31), (int)(g[2] >> bit & 31), row, rows);
    int value = (int)(color >> bit & 31) + lerp(l, r, col, cols) - 16;
    result |= (unsigned)(value < 0 ? 0 : value > 31 ? 31 : value) << bit;
  }
  return result;
}

// Decode one source row before clipping or scaling. End codes count
// source fetches, including skipped texels in a reduced sprite.
static void texture(const sat_video *v, const uint8_t *c, unsigned row, unsigned w,
                    unsigned *pixels) {
  unsigned mode = word(c + 4), fmt = mode >> 3 & 7, bank = word(c + 6), ends = 0;
  const uint8_t *p = v->v1 + word(c + 8) * 8;
  const unsigned mask[] = {15, 15, 63, 127, 255, 65535};
  for (unsigned k = 0; k < w; k++) {
    unsigned i = row * w + ((word(c) & 16) ? w - 1 - k : k);
    unsigned raw = fmt < 2    ? (unsigned)p[i / 2] >> (i & 1 ? 0 : 4) & 15
                   : fmt == 5 ? word(p + 2 * i)
                              : p[i];
    pixels[k] = 65536;
    if (ends == 2)
      continue;
    if (!(mode & 128) && raw == (fmt < 2 ? 15u : fmt == 5 ? 32767u : 255u)) {
      ++ends;
      continue;
    }
    raw &= mask[fmt];
    if (!(mode & 64) && (fmt == 5 ? !(raw & 32768) : !raw))
      continue;
    pixels[k] = fmt == 1 ? word(v->v1 + bank * 8 + 2 * raw) : (bank & ~mask[fmt]) | raw;
  }
}

static int wrap(int x) { return (int)((unsigned)(x + 1024) & 2047) - 1024; }
static sh2_stop primitive(sat_video *v, const uint8_t *c, const sat_drawing *d, int render) {
  unsigned ctrl = word(c), op = ctrl & 15, anchor = ctrl >> 8 & 15, mode = word(c + 4),
           fmt = mode >> 3 & 7;
  unsigned w = (c[10] & 63) * 8u, h = c[11], g[4] = {0};
  int x[4], y[4];
  if ((mode & 0x6000) || (mode & 7) == 5)
    return SH2_UNSUPPORTED;
  for (unsigned i = 0; i < 4; i++) {
    x[i] = wrap(coord(c + 12 + i * 4) + d->x);
    y[i] = wrap(coord(c + 14 + i * 4) + d->y);
    if (mode & 4)
      g[i] = word(v->v1 + word(c + 28) * 8 + 2 * i);
  }
  if (op <= 2) {
    if (fmt > 5 || (c[10] & 192) || !w || !h)
      return SH2_UNSUPPORTED;
    unsigned bytes = fmt < 2 ? w * h / 2 : fmt == 5 ? w * h * 2 : w * h;
    if (word(c + 8) * 8 > sizeof v->v1 - bytes || (fmt == 1 && word(c + 6) * 8 > sizeof v->v1 - 32))
      return SH2_BAD_INPUT;
    if (op < 2) {
      int dx = op ? x[2] - x[0] : (int)w - 1, dy = op ? y[2] - y[0] : (int)h - 1;
      if (op == 1 && anchor) {
        if (!(anchor & 3) || anchor < 4)
          return SH2_UNSUPPORTED;
        dx = coord(c + 16);
        dy = coord(c + 18);
        if (dx < -1024 || dx > 1023 || dy < -1024 || dy > 1023)
          return SH2_BAD_INPUT;
        x[0] -= dx * ((int)(anchor & 3) - 1) / 2;
        y[0] -= dy * ((int)(anchor >> 2) - 1) / 2;
      }
      x[3] = x[0];
      x[1] = x[2] = x[0] + dx;
      y[1] = y[0];
      y[2] = y[3] = y[0] + dy;
    }
  }
  if (!render)
    return SH2_OK;
  if (op >= 5) {
    for (unsigned i = 0; i < (op == 6 ? 1u : 4u); ++i) {
      unsigned b = (i + 1) % 4;
      int n = distance(x[b] - x[i], y[b] - y[i]);
      unsigned pair[] = {g[i], g[b], 0, 0};
      for (int j = 0; j < n || (op == 6 && j == n); ++j) {
        unsigned color = word(c + 6);
        if (mode & 4)
          color = shade(color, pair, 0, 0, j, n);
        plot(v, d, lerp(x[i], x[b], j, n), lerp(y[i], y[b], j, n), color, mode);
      }
    }
    return SH2_OK;
  }
  // Walk the two opposing edges together, even for inverted or
  // collapsed spans. Each span has its own major axis.
  int a = distance(x[3] - x[0], y[3] - y[0]), b = distance(x[2] - x[1], y[2] - y[1]);
  int rows = a > b ? a : b;
  unsigned pixels[504], previous = UINT32_MAX;
  for (int j = 0; j <= rows; j++) {
    int l = lerp(x[0], x[3], j, rows), t = lerp(y[0], y[3], j, rows);
    int r = lerp(x[1], x[2], j, rows), u = lerp(y[1], y[2], j, rows);
    int cols = distance(r - l, u - t);
    if (op <= 2) {
      unsigned row = (unsigned)j * h / (unsigned)(rows + 1);
      if (ctrl & 32)
        row = h - 1 - row;
      if (previous != row)
        texture(v, c, row, w, pixels);
      previous = row;
    }
    for (int i = 0; i <= cols; i++) {
      unsigned color = op <= 2 ? pixels[(unsigned)i * w / (unsigned)(cols + 1)] : word(c + 6);
      if (color == 65536)
        continue;
      if (mode & 4)
        color = shade(color, g, j, rows, i, cols);
      plot(v, d, lerp(l, r, i, cols), lerp(t, u, i, cols), color, mode);
    }
  }
  return SH2_OK;
}
// Snapshot command words and the effective clip at issue. Texture, lookup
// and Gouraud data are sampled when the corresponding primitive executes.
static sh2_stop prepare(sat_video *v, uint64_t now, sat_draw_command *list) {
  int max_x = (v->tvmr & 7) == 1 ? 1023 : 511, max_y = (v->tvmr & 7) == 3 ? 511 : 255;
  sat_drawing d = {max_x, max_y, 0, 0, 0, 0, max_x, max_y};
  unsigned pc = 0, ret = 0;
  unsigned left = v->upper >> 9, right = v->lower >> 9;
  unsigned top = v->upper & 511, bottom = v->lower & 511;
  if (left > right || right >= ((v->tvmr & 7) == 3 ? 32u : 64u) || top > bottom ||
      bottom > (unsigned)max_y)
    return SH2_BAD_INPUT;
  for (unsigned i = 1; i <= SAT_DRAW_LIMIT; ++i) {
    if (now > UINT64_MAX - i)
      return SH2_CYCLE_OVERFLOW;
    if (pc % 32 || pc > sizeof v->v1 - 32)
      return SH2_BAD_INPUT;
    const uint8_t *c = v->v1 + pc;
    unsigned ctrl = word(c);
    if (list) {
      list[i - 1].clip = d;
      list[i - 1].address = pc / 8;
      memcpy(list[i - 1].bytes, c, 32);
    }
    // A never-written (all-zero) command ends this frame's walk. A title can
    // start automatic drawing before its list is complete; the hardware then
    // chains zero-size sprites through cleared VRAM and draws nothing more.
    // This approximation is not hardware-qualified.
    static const uint8_t unwritten[32];
    if (!memcmp(c, unwritten, 32)) {
      if (list)
        list[i - 1].bytes[0] = 0x80;
      return SH2_OK;
    }
    if (ctrl & 0x8000)
      return ret ? SH2_BAD_INPUT : SH2_OK;
    // The zoom point (bits 8-11) only applies to scaled sprites and is
    // ignored by the other commands (not hardware-qualified).
    if ((ctrl & ~0x7f3fu) || ((ctrl & 48) && (ctrl & 15) > 2))
      return SH2_UNSUPPORTED;
    if (!(ctrl & 0x4000)) {
      sh2_stop result = SH2_OK;
      switch (ctrl & 15) {
      case 8:
        d.left = coord(c + 12);
        d.top = coord(c + 14);
        d.end_x = coord(c + 20);
        d.end_y = coord(c + 22);
        if (d.left < 0 || d.end_x > max_x || d.top < 0 || d.end_y > max_y || d.left > d.end_x ||
            d.top > d.end_y)
          return SH2_BAD_INPUT;
        break;
      case 9:
        d.right = coord(c + 20);
        d.bottom = coord(c + 22);
        if (d.right < 0 || d.right > max_x || d.bottom < 0 || d.bottom > max_y)
          return SH2_BAD_INPUT;
        break;
      case 10:
        d.x = coord(c + 12);
        d.y = coord(c + 14);
        if (d.x < -1024 || d.x > 1023 || d.y < -1024 || d.y > 1023)
          return SH2_BAD_INPUT;
        break;
      case 0:
      case 1:
      case 2:
      case 4:
      case 5:
      case 6:
        result = primitive(v, c, &d, 0);
        break;
      default:
        return SH2_UNSUPPORTED;
      }
      if (result != SH2_OK)
        return result;
    }
    switch ((ctrl >> 12) & 3) {
    case 0:
      pc += 32;
      break;
    case 1:
      pc = word(c + 2) * 8;
      break;
    case 2:
      if (ret)
        return SH2_BAD_INPUT;
      ret = pc + 32;
      pc = word(c + 2) * 8;
      break;
    case 3:
      if (!ret)
        return SH2_BAD_INPUT;
      pc = ret;
      ret = 0;
      break;
    }
  }
  return SH2_BAD_INPUT;
}

// Rewalk the validated, unchanged VRAM before erasing. This keeps invalid
// lists atomic without putting a full VRAM-sized snapshot on the C stack.
static void issue(sat_video *v, uint64_t now) {
  (void)prepare(v, now, v->list);
  unsigned left = v->upper >> 9, right = v->lower >> 9;
  unsigned top = v->upper & 511, bottom = v->lower & 511;

  for (unsigned y = top; y <= bottom; ++y)
    for (unsigned x = left * 8; x < (right + 1) * 8; ++x) {
      uint8_t *pixel = v->fb[v->front ^ 1] + 2 * (y * ((v->tvmr & 7) == 3 ? 256u : 512u) + x);
      pixel[0] = (uint8_t)(v->erase >> 8);
      pixel[1] = (uint8_t)v->erase;
    }

  v->cursor = 0;
  v->copr = 0;
  v->done = now + 1;
}

void sat_video_init(sat_video *v, uint64_t now) {
  memset(v, 0, sizeof *v);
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
  unsigned pal = v->pal;
  // How to draw is the host's choice; the console's reset does not undo it.
  const int reference = v->reference, defer = v->defer;
  sat_video_init(v, now);
  v->reference = reference;
  v->defer = defer;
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
  if (a - SAT_FB <= sizeof v->fb[0] - w)
    return memory(v->fb[v->front ^ 1] + (a - SAT_FB), w, write, value);
  if (write && v->noted && (a - SAT_V2 < sizeof v->v2 || a - SAT_CRAM < sizeof v->cram))
    draw_early(v);
  if (a - SAT_V2 <= sizeof v->v2 - w) {
    if ((reg(v, 0) & 32768) && !v->hblank && v->line < v->height && !grant(v, a - SAT_V2, 14))
      return SH2_TIMING_UNAVAILABLE;
    return memory(v->v2 + (a - SAT_V2), w, write, value);
  }
  if (w == 1)
    return SH2_BUS_ERROR;
  if (a - SAT_CRAM <= sizeof v->cram - w)
    return memory(v->cram + (a - SAT_CRAM), w, write, value);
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
    if ((*value & ~11u) || v->done)
      return SH2_UNSUPPORTED;
    if ((v->tvmr & 7) != (*value & 7)) {
      v->lower = (*value & 7) == 3 ? (31 << 9) | 511 : (63 << 9) | 255;
    }
    v->tvmr = *value;
    return SH2_OK;
  }
  if (a == SAT_PTMR + 8 && write) {
    v->done = 0;
    v->automatic = 0;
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
    unsigned mode = *value & 65535;
    if (mode != 0 && mode != 2 && mode != 3)
      return SH2_UNSUPPORTED;
    v->manual = mode != 0;
    v->exchange = mode == 3;
    return SH2_OK;
  }
  if (a == SAT_PTMR && write && (*value & 65535) == 1) {
    if (v->done || v->drawn)
      return SH2_BUS_ERROR;
    sh2_stop status = prepare(v, now, NULL);
    if (status == SH2_OK)
      issue(v, now);
    return status;
  }
  if (a == SAT_PTMR + 12 && !write) {
    *value = v->drawn ? 2 : 0;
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
      if (!(ctrl & 0x4000) && (ctrl & 15) < 8) {
        sh2_stop status = primitive(v, cmd->bytes, &cmd->clip, 1);
        if (status != SH2_OK)
          return status;
      }
      v->copr = v->list[++v->cursor].address;
      ++v->done;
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
  int restart = v->hblank && v->line + 1 == v->lines && v->automatic && !v->done &&
                (!v->drawn || !v->manual || v->exchange);
  if (restart) {
    sh2_stop status = prepare(v, v->edge, NULL);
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
    if (!v->line) {
      if (!v->done && ((v->drawn && !v->manual) || v->exchange)) {
        v->lopr = v->copr;
        if (v->noted) // they show the buffer that is about to go
          draw_early(v);
        v->front ^= 1;
        v->drawn = 0;
      }
      v->exchange = 0;
      if (restart)
        issue(v, v->edge);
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
