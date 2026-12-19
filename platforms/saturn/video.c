#include "video.h"
#include <string.h>

// Fixed NBG0 bitmap and NBG1 single-word pattern names. All addresses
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

static int visible(const sat_video *v, unsigned layer, unsigned x, unsigned y) {
  unsigned control = word(v->reg + 0xd0) >> (layer * 8);
  int result = -1;
  for (unsigned i = 0; i < 2; ++i) {
    unsigned field = (control >> (2 * i)) & 3;
    if (!(field & 2))
      continue;
    const uint8_t *rect = v->reg + 0xc0 + i * 8;
    int inside = x >= word(rect) / 2 && x <= word(rect + 4) / 2 && y >= word(rect + 2) &&
                 y <= word(rect + 6);
    int pass = inside == (int)(field & 1);
    result = result < 0 ? pass : (control & 128) ? result && pass : result || pass;
  }
  return result != 0;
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

static unsigned sample(const sat_video *v, unsigned layer, unsigned x, unsigned y) {
  if (!visible(v, layer, x, y))
    return 0;
  unsigned mosaic = word(v->reg + 0x22);
  if (mosaic & (1u << layer)) {
    x -= x % (1 + ((mosaic >> 8) & 15));
    y -= y % (1 + (mosaic >> 12));
  }
  // 3.8 fixed point. Scroll and wrap happen after the display-space grouping.
  unsigned base = 0x78 + 16 * layer;
  unsigned dx = word(v->reg + base) * 256 + (word(v->reg + base + 2) >> 8);
  unsigned dy = word(v->reg + base + 4) * 256 + (word(v->reg + base + 6) >> 8);
  x = x * dx >> 8;
  y = y * dy >> 8;
  unsigned index = layer ? cell(v, x, y) : bitmap(v, x, y);
  unsigned bank = (word(v->reg + 0xe4) >> (4 * layer)) & 3;
  return index ? index + 256 * bank : 0;
}

static void scan(sat_video *v) {
  unsigned y = v->line;
  unsigned layers = word(v->reg + 0x20);
  unsigned priorities = word(v->reg + 0xf8);
  unsigned sprite = word(v->reg + 0xf0);
  for (unsigned x = 0; x < SAT_WIDTH; ++x) {
    unsigned color = 0, priority = 0;
    if (word(v->reg) & 0x8000) {
      unsigned b = layers & 2 ? sample(v, 1, x, y) : 0;
      unsigned a = layers & 1 ? sample(v, 0, x, y) : 0;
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

typedef struct {
  int right, bottom, x, y, left, top, end_x, end_y;
} drawing;

static void plot(sat_video *v, const drawing *d, int x, int y, unsigned rgb, unsigned mode) {
  if (x < 0 || y < 0 || x > d->right || y > d->bottom || !(rgb & 0x8000))
    return;
  if ((mode & 0x100) && ((x ^ y) & 1))
    return;
  if (mode & 0x400) {
    int inside = x >= d->left && x <= d->end_x && y >= d->top && y <= d->end_y;
    if (inside == !!(mode & 0x200))
      return;
  }
  uint8_t *p = v->fb[v->front ^ 1] + 2 * (y * 512 + x);
  unsigned old = word(p);
  switch (mode & 7) {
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

static sh2_stop primitive(sat_video *v, const uint8_t *c, const drawing *d, int render) {
  unsigned op = word(c) & 15, mode = word(c + 4), color = word(c + 6);
  if (!(color & 0x8000) || (mode & ~0x7c3u))
    return SH2_UNSUPPORTED;
  int x[4], y[4];
  for (unsigned i = 0; i < (op == 6 ? 2u : 4u); ++i) {
    x[i] = coord(c + 12 + 4 * i) + d->x;
    y[i] = coord(c + 14 + 4 * i) + d->y;
    if (x[i] < -1024 || x[i] > 1023 || y[i] < -1024 || y[i] > 1023)
      return SH2_BAD_INPUT;
  }
  if (op == 4) {
    // Convex trapezoid with horizontal top and bottom, inclusive.
    if (y[0] != y[1] || y[2] != y[3] || y[0] >= y[2] || x[0] > x[1] || x[3] > x[2])
      return SH2_UNSUPPORTED;
    int height = y[2] - y[0];
    for (int j = 0; render && j <= height; ++j) {
      int l = x[0] + (x[3] - x[0]) * j / height;
      int r = x[1] + (x[2] - x[1]) * j / height;
      for (int i = l; i <= r; ++i)
        plot(v, d, i, y[0] + j, color, mode);
    }
    return SH2_OK;
  }
  for (unsigned i = 0; render && i < (op == 6 ? 1u : 4u); ++i) {
    unsigned next = (i + 1) % 4;
    int dx = x[next] - x[i], dy = y[next] - y[i];
    int w = dx < 0 ? -dx : dx, h = dy < 0 ? -dy : dy;
    int steps = w > h ? w : h;
    if (!steps && op == 6)
      plot(v, d, x[i], y[i], color, mode);
    // Each shared corner of a closed polyline belongs to one segment.
    for (int j = 0; j < steps || (steps && op == 6 && j == steps); ++j)
      plot(v, d, x[i] + dx * j / steps, y[i] + dy * j / steps, color, mode);
  }
  return SH2_OK;
}

static sh2_stop sprite(sat_video *v, const uint8_t *c, const drawing *d, int render) {
  unsigned ctrl = word(c), mode = word(c + 4), lut = word(c + 6) * 8;
  unsigned w = (c[10] & 63) * 8u, h = c[11], src = word(c + 8) * 8;
  int direct = (mode & 56) == 40;
  if ((mode & ~0x7fbu) || !(mode & 128) || (direct ? lut != 0 : (mode & 56) != 8) || (c[10] & 192))
    return SH2_UNSUPPORTED;
  if (!w || !h || src > sizeof v->v1 - (direct ? 2 * w * h : w * h / 2) || lut > sizeof v->v1 - 32)
    return SH2_BAD_INPUT;
  int ax = coord(c + 12) + d->x, ay = coord(c + 14) + d->y;
  int bx = ax + (int)w - 1, cx = bx, dx = ax, cy = ay + (int)h - 1;
  if ((ctrl & 15) == 1) {
    bx = cx = coord(c + 20) + d->x;
    cy = coord(c + 22) + d->y;
    if (cx < ax || cy < ay)
      return SH2_UNSUPPORTED;
  } else if ((ctrl & 15) == 2) {
    bx = coord(c + 16) + d->x;
    cx = coord(c + 20) + d->x;
    cy = coord(c + 22) + d->y;
    dx = coord(c + 24) + d->x;
    if (coord(c + 18) + d->y != ay || coord(c + 26) + d->y != cy || cy <= ay || ax > bx || dx > cx)
      return SH2_UNSUPPORTED;
  }
  if (ax < -1024 || dx < -1024 || ay < -1024 || bx > 1023 || cx > 1023 || cy > 1023)
    return SH2_BAD_INPUT;
  int span = cy == ay ? 1 : cy - ay;
  for (int y = ay < 0 ? 0 : ay; y <= cy && y <= d->bottom; ++y) {
    int l = ax + (dx - ax) * (y - ay) / span;
    int r = bx + (cx - bx) * (y - ay) / span;
    unsigned row = (unsigned)(y - ay) * h / (unsigned)(cy - ay + 1);
    if (ctrl & 32)
      row = h - 1 - row;
    for (int x = l < 0 ? 0 : l; x <= r && x <= d->right; ++x) {
      unsigned col = (unsigned)(x - l) * w / (unsigned)(r - l + 1);
      unsigned i = row * w + (ctrl & 16 ? w - 1 - col : col);
      unsigned color;
      if (direct)
        color = word(v->v1 + src + 2 * i);
      else {
        unsigned packed = v->v1[src + i / 2];
        unsigned index = i & 1 ? packed & 15 : packed >> 4;
        if (!index && !(mode & 64))
          continue;
        color = word(v->v1 + lut + 2 * index);
        if (!(color & 0x8000))
          return SH2_UNSUPPORTED;
      }
      if (render)
        plot(v, d, x, y, color, mode);
    }
  }
  return SH2_OK;
}

static sh2_stop walk(sat_video *v, uint64_t now, int render) {
  if (v->done || v->drawn)
    return SH2_BUS_ERROR;
  if (now > UINT64_MAX - 64)
    return SH2_CYCLE_OVERFLOW;
  drawing d = {511, 255, 0, 0, 0, 0, 511, 255};
  unsigned pc = 0, ret = 0;
  unsigned left = v->upper >> 9, right = v->lower >> 9;
  unsigned top = v->upper & 511, bottom = v->lower & 511;
  if (left > right || right >= 64 || top > bottom || bottom >= 256)
    return SH2_BAD_INPUT;
  if (render) {
    for (unsigned y = top; y <= bottom; ++y)
      for (unsigned x = left * 8; x < (right + 1) * 8; ++x) {
        uint8_t *pixel = v->fb[v->front ^ 1] + 2 * (y * 512 + x);
        pixel[0] = (uint8_t)(v->erase >> 8);
        pixel[1] = (uint8_t)v->erase;
      }
  }
  for (unsigned i = 1; i <= 64; ++i) {
    if (pc % 32 || pc > sizeof v->v1 - 32)
      return SH2_BAD_INPUT;
    const uint8_t *c = v->v1 + pc;
    unsigned ctrl = word(c);
    if (ctrl == 0x8000) {
      if (ret)
        return SH2_BAD_INPUT;
      if (render)
        v->done = now + i;
      return SH2_OK;
    }
    if ((ctrl & ~0x703fu) || ((ctrl & 48) && (ctrl & 15) > 2))
      return SH2_UNSUPPORTED;
    if (!(ctrl & 0x4000)) {
      sh2_stop result = SH2_OK;
      switch (ctrl & 15) {
      case 8:
        d.left = coord(c + 12);
        d.top = coord(c + 14);
        d.end_x = coord(c + 20);
        d.end_y = coord(c + 22);
        if (d.left < 0 || d.end_x > 511 || d.top < 0 || d.end_y > 255 || d.left > d.end_x ||
            d.top > d.end_y)
          return SH2_BAD_INPUT;
        break;
      case 9:
        d.right = coord(c + 20);
        d.bottom = coord(c + 22);
        if (d.right < 0 || d.right > 511 || d.bottom < 0 || d.bottom > 255)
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
        result = sprite(v, c, &d, render);
        break;
      case 4:
      case 5:
      case 6:
        result = primitive(v, c, &d, render);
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

void sat_video_init(sat_video *v, uint64_t now) {
  memset(v, 0, sizeof *v);
  v->lower = (63 << 9) | 255;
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

static int allowed(unsigned offset, unsigned value) {
  switch (offset) {
  case 0:
    return value == 1 || value == 0x8001;
  case 0x20:
    return value <= 3;
  case 0x22:
    return !(value & 0xfc);
  case 0x78:
  case 0x7c:
  case 0x88:
  case 0x8c:
    return value <= 7;
  case 0x7a:
  case 0x7e:
  case 0x8a:
  case 0x8e:
    return !(value & 255);
  case 0xc0:
  case 0xc4:
  case 0xc8:
  case 0xcc:
    return value < 1024;
  case 0xc2:
  case 0xc6:
  case 0xca:
  case 0xce:
    return value < 512;
  case 0xd0:
    return !(value & ~0x8f8fu);
  case 0xe4:
    return !(value & ~0x33u);
  case 0x28:
    return value == 0x12;
  case 0x32:
    return value == 0x8005;
  case 0x44:
  case 0x46:
    return value == 0x1010;
  case 0x70:
  case 0x74:
  case 0x80:
  case 0x84:
    return value < 1024;
  case 0xe0:
    return value == 0x20;
  case 0xf0:
    return value <= 7;
  case 0xf8:
    return !(value & ~0x707u);
  default:
    return 0;
  }
}

sh2_stop sat_video_bus(sat_video *v, uint64_t now, uint32_t a, unsigned w, int write,
                       uint32_t *value) {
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
  if (write && a >= SAT_PTMR + 2 && a <= SAT_PTMR + 6) {
    uint16_t *reg = a == SAT_PTMR + 2 ? &v->erase : a == SAT_PTMR + 4 ? &v->upper : &v->lower;
    *reg = (uint16_t)*value;
    return SH2_OK;
  }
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
    if (!v->line && (v->timer & 1) && !v->compare)
      latch(v, SAT_TIMER0);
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
      scan(v);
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
