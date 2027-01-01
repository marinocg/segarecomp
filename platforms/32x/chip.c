// SH7604 on-chip devices (H sections 5, 8-12): interrupt controller, divider, free-running timer,
// watchdog timer, DMA controller. The serial port, the bus controller and the user break
// controller only keep what is written to them.
#include "machine.h"

// Timer clocks a count, by TCR bits 1-0. An external clock is not wired.
static uint64_t frt_step(const s32x_cpu *c) {
  static const uint16_t step[] = {8, 32, 128, 0};
  return step[c->tcr & 3];
}

static uint64_t wdt_step(const s32x_cpu *c) {
  static const uint16_t step[] = {2, 64, 128, 256, 512, 1024, 4096, 8192};
  return c->wtcsr & 0x20 ? step[c->wtcsr & 7] : 0;
}

// Counts from `from` to the next time the free-running counter equals `to`.
static uint32_t apart(uint16_t from, uint32_t to) {
  const uint32_t d = (to - from) & 0xffffu;
  return d ? d : 0x10000u;
}

uint64_t s32x_chip_timers(s32x_cpu *c, uint64_t time) {
  uint64_t next = UINT64_MAX;
  const uint64_t step = frt_step(c);
  if (!step)
    c->frt_at = time;
  while (step) {
    uint32_t n = apart(c->frc, 0);
    const uint32_t a = apart(c->frc, c->ocra), b = apart(c->frc, c->ocrb);
    n = a < n ? a : n;
    n = b < n ? b : n;
    if (c->frt_at + n * step > time) {
      const uint64_t whole = (time - c->frt_at) / step;
      c->frc = (uint16_t)(c->frc + whole);
      c->frt_at += whole * step;
      if (c->tier & 0x0e)
        next = c->frt_at + (n - whole) * step;
      break;
    }
    c->frt_at += n * step;
    c->frc = (uint16_t)(c->frc + n);
    if (n == a) {
      c->ftcsr |= 8;
      if (c->ftcsr & 1)
        c->frc = 0;
    }
    if (n == b)
      c->ftcsr |= 4;
    if (!c->frc && !(n == a && (c->ftcsr & 1)))
      c->ftcsr |= 2;
  }
  const uint64_t tick = wdt_step(c);
  if (!tick)
    c->wdt_at = time;
  while (tick) {
    const uint32_t n = 256u - c->wtcnt;
    if (c->wdt_at + n * tick > time) {
      const uint64_t whole = (time - c->wdt_at) / tick;
      c->wtcnt = (uint8_t)(c->wtcnt + whole);
      c->wdt_at += whole * tick;
      if (!(c->wtcsr & 0x40) && c->wdt_at + (n - whole) * tick < next)
        next = c->wdt_at + (n - whole) * tick;
      break;
    }
    c->wdt_at += n * tick;
    c->wtcnt = 0;
    if (!(c->wtcsr & 0x40))
      c->wtcsr |= 0x80;
    else
      c->rstcsr |= 0x80;
  }
  return next;
}

static void raise(unsigned *level, unsigned *vector, unsigned l, unsigned v) {
  if (l > *level)
    *level = l, *vector = v & 127u;
}

// The highest request, internal or from the adapter. At one level the adapter's goes first.
unsigned s32x_chip_level(const s32x_cpu *c, unsigned *vector) {
  unsigned level = 0;
  const unsigned outside = c->raised;
  for (unsigned i = 0; i < 4 && !level; ++i)
    if (outside & (8u >> i))
      raise(&level, vector, 12 - 2 * i, 64 + (12 - 2 * i) / 2);
  if ((c->dvcr & 3) == 3)
    raise(&level, vector, c->ipra >> 12, c->vcrdiv);
  for (unsigned i = 0; i < 2; ++i)
    if ((c->dma[i].chcr & 6) == 6)
      raise(&level, vector, (c->ipra >> 8) & 15, c->dma[i].vector);
  if ((c->wtcsr & 0xc0) == 0x80)
    raise(&level, vector, (c->ipra >> 4) & 15, c->vcrwdt >> 8);
  const unsigned frt = c->ftcsr & c->tier;
  const unsigned timer = (c->iprb >> 8) & 15;
  if (frt & 0x80)
    raise(&level, vector, timer, c->vcrc >> 8);
  else if (frt & 0x0c)
    raise(&level, vector, timer, c->vcrc);
  else if (frt & 2)
    raise(&level, vector, timer, c->vcrd >> 8);
  return level;
}

static void divide(s32x_cpu *c, int wide) {
  const int32_t divisor = (int32_t)c->dvsr;
  const int64_t dividend =
      wide ? (int64_t)((uint64_t)c->dvdnth << 32 | c->dvdntl) : (int64_t)(int32_t)c->dvdntl;
  const int negative = (dividend < 0) != (divisor < 0);
  // Divided as magnitudes: the most negative dividend has no positive counterpart.
  const uint64_t n = dividend < 0 ? 0u - (uint64_t)dividend : (uint64_t)dividend;
  const uint64_t d = divisor < 0 ? 0u - (uint64_t)(int64_t)divisor : (uint64_t)divisor;
  const uint64_t q = d ? n / d : 0, r = d ? n % d : 0;
  c->wait += 38;
  if (!d || q > (negative ? UINT64_C(0x80000000) : UINT64_C(0x7fffffff))) {
    c->dvcr |= 1;
    c->wait -= 32;
    // The unit stops after six steps. What it leaves in the remainder is not modelled.
    if (!(c->dvcr & 2))
      c->dvdntl = (dividend < 0) != (divisor < 0) ? 0x80000000u : 0x7fffffffu;
    return;
  }
  c->dvdntl = (uint32_t)(negative ? 0u - q : q);
  c->dvdnth = (uint32_t)(dividend < 0 ? 0u - r : r);
}

// A byte or word register in a bank of bytes, big-endian.
static void merge16(uint16_t *r, uint32_t address, unsigned width, uint32_t v) {
  if (width == 2)
    *r = (uint16_t)v;
  else if (address & 1)
    *r = (uint16_t)((*r & 0xff00u) | (v & 0xffu));
  else
    *r = (uint16_t)((*r & 0xffu) | (v & 0xffu) << 8);
}
static uint32_t part16(uint16_t r, uint32_t address, unsigned width) {
  return width == 2 ? r : address & 1 ? r & 0xffu : (uint32_t)r >> 8;
}

static uint16_t *control(s32x_cpu *c, uint32_t a) {
  switch (a & 0x1feu) {
  case 0x060: return &c->iprb;
  case 0x062: return &c->vcra;
  case 0x064: return &c->vcrb;
  case 0x066: return &c->vcrc;
  case 0x068: return &c->vcrd;
  case 0x0e0: return &c->icr;
  case 0x0e2: return &c->ipra;
  case 0x0e4: return &c->vcrwdt;
  }
  return 0;
}

static int byte_access(s32x_cpu *c, uint32_t a, int write, uint32_t *v) {
  const uint8_t x = (uint8_t)*v;
  uint16_t *r = control(c, a);
  if (r) {
    if (write)
      merge16(r, a, 1, x);
    else
      *v = part16(*r, a, 1);
    return 1;
  }
  const unsigned at = a & 0x1ff;
  if (at < 6) { // the serial port: nothing is connected, and it is always ready to send
    if (write)
      c->sci[at] = x;
    else
      *v = at == 4 ? (c->sci[4] | 0x84u) : c->sci[at];
    return 1;
  }
  if (at >= 0x10 && at <= 0x19) {
    s32x_chip_timers(c, s32x_time(c));
    uint16_t *compare = c->tocr & 0x10 ? &c->ocrb : &c->ocra;
    switch (at) {
    case 0x10: write ? (void)(c->tier = (uint8_t)((x & 0x8e) | 1)) : (void)(*v = c->tier); break;
    case 0x11:
      if (write) { // a flag is cleared by a zero after it was read as one
        c->ftcsr = (uint8_t)((c->ftcsr & ~(c->ftcsr_read & ~x & 0x8e) & 0x8e) | (x & 1));
        c->ftcsr_read = 0;
      } else
        *v = c->ftcsr, c->ftcsr_read = c->ftcsr;
      break;
    // The high byte of a 16-bit register waits in a latch for the low one.
    case 0x12: write ? (void)(c->latch = x) : (void)(*v = c->frc >> 8, c->latch = (uint8_t)c->frc); break;
    case 0x13:
      if (write)
        c->frc = (uint16_t)(c->latch << 8 | x), c->frt_at = s32x_time(c);
      else
        *v = c->latch;
      break;
    case 0x14: write ? (void)(c->latch = x) : (void)(*v = *compare >> 8); break;
    case 0x15: write ? (void)(*compare = (uint16_t)(c->latch << 8 | x)) : (void)(*v = *compare & 0xffu); break;
    case 0x16: write ? (void)(c->tcr = x & 0x83) : (void)(*v = c->tcr); break;
    case 0x17: write ? (void)(c->tocr = (uint8_t)(x | 0xe0)) : (void)(*v = c->tocr | 0xe0u); break;
    case 0x18: if (!write) *v = c->capture >> 8; break;
    default: if (!write) *v = c->capture & 0xffu; break;
    }
    return 1;
  }
  if (at == 0x71 || at == 0x72) {
    write ? (void)(c->drcr[at - 0x71] = x & 3) : (void)(*v = c->drcr[at - 0x71]);
    return 1;
  }
  if (at >= 0x80 && at <= 0x83 && !write) {
    s32x_chip_timers(c, s32x_time(c));
    *v = at == 0x80 ? c->wtcsr | 0x18u : at == 0x81 ? c->wtcnt : at == 0x83 ? c->rstcsr | 0x1fu : 0xffu;
    if (at == 0x80)
      c->wdt_read = c->wtcsr;
    return 1;
  }
  if (at == 0x91) {
    write ? (void)(c->sbycr = x & 0xdf) : (void)(*v = c->sbycr);
    return 1;
  }
  if (at == 0x92) {
    if (write) {
      if (x & 0x10) {
        for (unsigned i = 0; i < 4; ++i)
          for (unsigned k = 0; k < 64; ++k)
            c->cache.tags[i][k] &= ~4u;
        memset(c->cache.lru, 0, sizeof c->cache.lru);
      }
      c->cache.ccr = x & 0xcf;
    } else
      *v = c->cache.ccr;
    return 1;
  }
  return 0;
}

static void watchdog(s32x_cpu *c, uint32_t at, uint16_t v) {
  s32x_chip_timers(c, s32x_time(c));
  if (at == 0x80 && v >> 8 == 0xa5) {
    // The overflow flag falls to a zero after it was read as one (H 12), and with the timer: games
    // stop and restart it in their interrupt without ever reading the register.
    const uint8_t keep = (uint8_t)(c->wtcsr & 0x80 & (((c->wdt_read & 0x80) || !(v & 0x20)) ? v : 0xff));
    c->wtcsr = (uint8_t)((v & 0x67) | keep);
    c->wdt_read = 0;
    if (!(v & 0x20))
      c->wtcnt = 0;
    c->wdt_at = s32x_time(c);
  } else if (at == 0x80 && v >> 8 == 0x5a)
    c->wtcnt = (uint8_t)v, c->wdt_at = s32x_time(c);
  else if (at == 0x82 && v >> 8 == 0x5a)
    c->rstcsr = (uint8_t)((c->rstcsr & 0x80) | (v & 0x60));
  else if (at == 0x82 && v >> 8 == 0xa5)
    c->rstcsr &= (uint8_t)(v | 0x7f);
}

static int long_access(s32x_cpu *c, uint32_t a, int write, uint32_t *v) {
  unsigned at = a & 0x1fc;
  if (at >= 0x100 && at < 0x140) {
    at &= 0x1f;
    if (at >= 0x18) // the last two are seen twice
      at -= 8;
    uint32_t *r[] = {&c->dvsr, &c->dvdntl, &c->dvcr, &c->vcrdiv, &c->dvdnth, &c->dvdntl};
    if (!write) {
      *v = *r[at / 4];
      return 1;
    }
    if (at == 8)
      c->dvcr = *v & 3;
    else if (at == 12)
      c->vcrdiv = *v & 0xffff;
    else
      *r[at / 4] = *v;
    if (at == 4) {
      c->dvdnth = (int32_t)*v < 0 ? UINT32_MAX : 0;
      divide(c, 0);
    } else if (at == 0x14)
      divide(c, 1);
    return 1;
  }
  if (at >= 0x140 && at < 0x180) {
    write ? (void)(c->ubc[(at >> 2) & 15] = *v) : (void)(*v = c->ubc[(at >> 2) & 15]);
    return 1;
  }
  if (at >= 0x180 && at < 0x1a0) {
    s32x_dma *d = &c->dma[(at >> 4) & 1];
    switch (at & 12) {
    case 0: write ? (void)(d->sar = *v) : (void)(*v = d->sar); break;
    case 4: write ? (void)(d->dar = *v) : (void)(*v = d->dar); break;
    case 8: write ? (void)(d->tcr = *v & 0xffffff) : (void)(*v = d->tcr); break;
    default:
      if (write) {
        d->chcr = (*v & 0xfffdu) | (d->chcr & 2 & (d->done_read ? *v : 2));
        d->done_read = 0;
      } else
        *v = d->chcr, d->done_read = (d->chcr & 2) != 0;
    }
    return 1;
  }
  if (at == 0x1a0 || at == 0x1a8) {
    uint8_t *vector = &c->dma[at == 0x1a8].vector;
    write ? (void)(*vector = (uint8_t)*v) : (void)(*v = *vector);
    return 1;
  }
  if (at == 0x1b0) {
    write ? (void)(c->dmaor = *v & 15) : (void)(*v = c->dmaor);
    return 1;
  }
  if (at >= 0x1e0) { // the bus controller, kept but without effect; it is written with a key
    uint32_t *r = &c->bsc[(at >> 2) & 7];
    if (write) {
      if (*v >> 16 == 0xa55a)
        *r = *v & 0xffff;
    } else
      *v = *r | (at == 0x1e0 && c->id == S32X_SLAVE ? 0x8000u : 0u);
    return 1;
  }
  return 0;
}

int s32x_chip_access(s32x_cpu *c, uint32_t a, unsigned width, int write, uint32_t *v) {
  const unsigned at = a & 0x1ff;
  if (at < 0x100) {
    if (width == 1)
      return byte_access(c, a, write, v);
    if (write && width == 2 && (at == 0x80 || at == 0x82)) {
      watchdog(c, at, (uint16_t)*v);
      return 1;
    }
    uint32_t got = 0; // two or four bytes, one after the other
    for (unsigned i = 0; i < width; ++i) {
      uint32_t one = (*v >> (8 * (width - 1 - i))) & 0xffu;
      if (!byte_access(c, a + i, write, &one)) {
        if (write)
          continue;
        one = 0;
      }
      got = got << 8 | (one & 0xffu);
    }
    if (!write)
      *v = got;
    return 1;
  }
  if (width == 4)
    return long_access(c, a, write, v);
  // A 32-bit register reached by part of it.
  uint32_t whole = 0;
  const unsigned shift = (4 - width - (a & 3)) * 8;
  if (!write) {
    if (!long_access(c, a & ~3u, 0, &whole))
      return 0;
    *v = (whole >> shift) & sh2_mask(width);
    return 1;
  }
  if (at >= 0x1e0) {
    whole = 0xa55a0000u | (*v & 0xffffu);
    return long_access(c, a & ~3u, 1, &whole);
  }
  if (at < 0x180 && !long_access(c, a & ~3u, 0, &whole))
    return 0;
  // The divider and the DMA controller take a narrow value extended.
  whole = at < 0x140 && !shift ? sh2_extend(*v, width) : (whole & ~(sh2_mask(width) << shift)) | (*v & sh2_mask(width)) << shift;
  return long_access(c, a & ~3u, 1, &whole);
}
