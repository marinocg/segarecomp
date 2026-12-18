#include "video.h"
#include <string.h>

// Fixed NBG0 bitmap and NBG1 single-word pattern names. All addresses
// below are byte offsets. Bus storage is big endian, output is RGB555.
static unsigned word(const uint8_t *p) {
  return ((unsigned)p[0] << 8) | p[1];
}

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

static unsigned bitmap(const sat_video *v, unsigned x, unsigned y) {
  x = (x + word(v->reg + 0x70)) & 511;
  y = (y + word(v->reg + 0x74)) & 255;
  return v->v2[y * 512 + x];
}

static unsigned cell(const sat_video *v, unsigned x, unsigned y) {
  x = (x + word(v->reg + 0x80)) & 511;
  y = (y + word(v->reg + 0x84)) & 511;
  unsigned name = word(v->v2 + 0x20000 + 2 * ((y / 8) * 64 + x / 8));
  if (name & 1024)
    x ^= 7;
  if (name & 2048)
    y ^= 7;
  unsigned tile = 0x28000 + (name & 1023) * 32;
  unsigned packed = v->v2[tile + (y & 7) * 4 + (x & 7) / 2];
  unsigned index = (x & 1) ? packed & 15 : packed >> 4;
  return index ? (name >> 12) * 16 + index : 0;
}

static void scan(sat_video *v) {
  unsigned y = v->line;
  unsigned layers = word(v->reg + 0x20);
  unsigned priorities = word(v->reg + 0xf8);
  unsigned sprite = word(v->reg + 0xf0);
  for (unsigned x = 0; x < SAT_WIDTH; ++x) {
    unsigned color = 0, priority = 0;
    if (word(v->reg) & 0x8000) {
      unsigned b = layers & 2 ? cell(v, x, y) : 0;
      unsigned a = layers & 1 ? bitmap(v, x, y) : 0;
      if (b && (priorities >> 8)) {
        priority = priorities >> 8;
        color = word(v->cram + b * 2);
      }
      if (a && (priorities & 7) && (priorities & 7) >= priority) {
        priority = priorities & 7;
        color = word(v->cram + a * 2);
      }
      unsigned pixel = word(v->fb[v->front] + (y * 512 + x) * 2);
      if ((pixel & 0x8000) && sprite && sprite >= priority)
        color = pixel;
    }
    v->frame[y][x] = (uint16_t)(color & 0x7fff);
  }
}

// Normal sprites and horizontal-top/bottom distorted sprites. Coordinates
// are inclusive. Interpolate the two edges, then sample along the span.
static int coord(const uint8_t *p) {
  unsigned u = word(p);
  return u < 32768 ? (int)u : (int)u - 65536;
}

static sh2_stop sprite(sat_video *v, const uint8_t *c, int distorted, int right, int bottom,
                       int render) {
  unsigned w = (c[10] & 63) * 8u, h = c[11], src = word(c + 8) * 8;
  // Direct RGB, end-code disabled, transparent zero.
  if (word(c + 4) != 0xa8 || word(c + 6) || (c[10] & 192))
    return SH2_UNSUPPORTED;
  if (!w || !h || src > sizeof v->v1 - 2 * w * h)
    return SH2_BAD_INPUT;
  int ax = coord(c + 12), ay = coord(c + 14);
  int bx = ax + (int)w - 1, cx = bx, dx = ax, cy = ay + (int)h - 1;
  if (distorted) {
    bx = coord(c + 16);
    cx = coord(c + 20);
    cy = coord(c + 22);
    dx = coord(c + 24);
    if (coord(c + 18) != ay || coord(c + 26) != cy || cy <= ay || ax > bx || dx > cx)
      return SH2_UNSUPPORTED;
  }
  if (ax < -1024 || dx < -1024 || ay < -1024 || bx > 1023 || cx > 1023 || cy > 1023)
    return SH2_BAD_INPUT;
  if (!render)
    return SH2_OK;
  int span = cy == ay ? 1 : cy - ay;
  for (int y = ay < 0 ? 0 : ay; y <= cy && y <= bottom; ++y) {
    int l = ax + (dx - ax) * (y - ay) / span;
    int r = bx + (cx - bx) * (y - ay) / span;
    unsigned row = (unsigned)(y - ay) * h / (unsigned)(cy - ay + 1);
    for (int x = l < 0 ? 0 : l; x <= r && x <= right; ++x) {
      unsigned col = (unsigned)(x - l) * w / (unsigned)(r - l + 1);
      const uint8_t *texel = v->v1 + src + 2 * (row * w + col);
      if (word(texel) & 0x8000)
        memcpy(v->fb[v->front ^ 1] + 2 * (y * 512 + x), texel, 2);
    }
  }
  return SH2_OK;
}

static sh2_stop walk(sat_video *v, uint64_t now, int render) {
  if (v->done || v->drawn)
    return SH2_BUS_ERROR;
  if (now > UINT64_MAX - 64)
    return SH2_CYCLE_OVERFLOW;
  int right = 511, bottom = 255;
  unsigned pc = 0;
  if (render)
    memset(v->fb[v->front ^ 1], 0, sizeof v->fb[0]);
  for (unsigned i = 1; i <= 64; ++i) {
    if (pc % 32 || pc > sizeof v->v1 - 32)
      return SH2_BAD_INPUT;
    const uint8_t *c = v->v1 + pc;
    unsigned ctrl = word(c);
    if (ctrl == 0x8000) {
      if (render)
        v->done = now + i;
      return SH2_OK;
    }
    if (ctrl & ~0x100fu)
      return SH2_UNSUPPORTED;
    switch (ctrl & 15) {
    case 9:
      right = coord(c + 20);
      bottom = coord(c + 22);
      if (right < 0 || right > 511 || bottom < 0 || bottom > 255)
        return SH2_BAD_INPUT;
      break;
    case 0:
    case 2: {
      sh2_stop result = sprite(v, c, ctrl & 2, right, bottom, render);
      if (result != SH2_OK)
        return result;
      break;
    }
    default:
      return SH2_UNSUPPORTED;
    }
    pc = (ctrl & 0x1000) ? word(c + 2) * 8 : pc + 32;
  }
  return SH2_BAD_INPUT;
}

void sat_video_init(sat_video *v, uint64_t now) {
  memset(v, 0, sizeof *v);
  v->line = SAT_LINES - 1;
  v->hblank = 1;
  v->edge = now;
  const unsigned defaults[][2] = {{0, 1}, {0x28, 0x12}, {0x32, 0x8005},
                                  {0x44, 0x1010}, {0x46, 0x1010}, {0xe0, 0x20}};
  for (unsigned i = 0; i < sizeof defaults / sizeof defaults[0]; ++i) {
    v->reg[defaults[i][0]] = (uint8_t)(defaults[i][1] >> 8);
    v->reg[defaults[i][0] + 1] = (uint8_t)defaults[i][1];
  }
}

static int allowed(unsigned offset, unsigned value) {
  switch (offset) {
  case 0: return value == 1 || value == 0x8001;
  case 0x20: return value <= 3;
  case 0x28: return value == 0x12;
  case 0x32: return value == 0x8005;
  case 0x44: case 0x46: return value == 0x1010;
  case 0x70: case 0x74: case 0x80: case 0x84: return value < 1024;
  case 0xe0: return value == 0x20;
  case 0xf0: return value <= 7;
  case 0xf8: return !(value & ~0x707u);
  default: return 0;
  }
}

sh2_stop sat_video_bus(sat_video *v, uint64_t now, uint32_t a, unsigned w,
                       int write, uint32_t *value) {
  if ((w != 1 && w != 2 && w != 4) || a % w)
    return SH2_BUS_ERROR;
  if (a - SAT_V1 <= sizeof v->v1 - w)
    return memory(v->v1 + (a - SAT_V1), w, write, value);
  if (a - SAT_FB <= sizeof v->fb[0] - w && !write)
    return memory(v->fb[v->front ^ 1] + (a - SAT_FB), w, 0, value);
  if (a - SAT_V2 <= sizeof v->v2 - w)
    return memory(v->v2 + (a - SAT_V2), w, write, value);
  if (w == 1)
    return SH2_BUS_ERROR;
  if (a - SAT_CRAM <= sizeof v->cram - w)
    return memory(v->cram + (a - SAT_CRAM), w, write, value);
  if (w != 2)
    return SH2_BUS_ERROR;
  if (a == SAT_PTMR - 2 && write) {
    unsigned mode = *value & 65535;
    if (mode != 0 && mode != 3)
      return SH2_UNSUPPORTED;
    v->manual = v->exchange = mode == 3;
    return SH2_OK;
  }
  if (a == SAT_PTMR && write && (*value & 65535) == 1) {
    // VRAM is stable for the whole callback. Validate before clearing
    // either buffer, without keeping a second copy of the framebuffer.
    sh2_stop status = walk(v, now, 0);
    return status == SH2_OK ? walk(v, now, 1) : status;
  }
  if (a == SAT_PTMR + 12 && !write) {
    *value = v->drawn ? 2 : 0;
    return SH2_OK;
  }
  unsigned off = a - SAT_TVMD;
  if (off == 4 && !write) {
    *value = (v->hblank ? 4u : 0u) | (v->line >= SAT_HEIGHT ? 8u : 0u);
    return SH2_OK;
  }
  if (off >= sizeof v->reg || !allowed(off, write ? *value & 65535 : word(v->reg + off)))
    return SH2_UNSUPPORTED;
  return memory(v->reg + off, w, write, value);
}

uint64_t sat_video_due(const sat_video *v) {
  return v->done && v->done < v->edge ? v->done : v->edge;
}

static void latch(sat_video *v, unsigned vector) {
  v->pending |= 1u << (vector - SAT_VIN);
}

sh2_stop sat_video_edge(sat_video *v) {
  if (v->done && v->done <= v->edge) {
    v->done = 0;
    v->drawn = 1;
    latch(v, SAT_DRAW);
    return SH2_OK;
  }
  unsigned ticks = v->hblank ? 1408 : 408;
  if (UINT64_MAX - v->edge < ticks)
    return SH2_CYCLE_OVERFLOW;
  if (v->hblank) {
    v->line = (v->line + 1) % SAT_LINES;
    if (!v->line) {
      if (v->drawn && (!v->manual || v->exchange)) {
        v->front ^= 1;
        v->drawn = 0;
      }
      v->exchange = 0;
      latch(v, SAT_VOUT);
    } else if (v->line == SAT_HEIGHT) {
      ++v->frames;
      latch(v, SAT_VIN);
    }
  } else {
    if (v->line < SAT_HEIGHT) {
      scan(v);
      latch(v, SAT_HIN);
    }
  }
  v->edge += ticks;
  v->hblank ^= 1;
  return SH2_OK;
}

unsigned sat_video_irq(const sat_video *v, unsigned *vector) {
  static const unsigned sources[] = {SAT_VIN, SAT_VOUT, SAT_HIN, SAT_DRAW};
  static const unsigned levels[] = {15, 14, 13, 2};
  for (unsigned i = 0; v && i < 4; ++i)
    if (v->enabled & v->pending & (1u << (sources[i] - SAT_VIN))) {
      *vector = sources[i];
      return levels[i];
    }
  return 0;
}
