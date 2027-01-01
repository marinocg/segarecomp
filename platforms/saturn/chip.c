// SH7604 peripheral registers. Offsets relative to FFFFFE00.
// Timing here is the documented logical clock ratio on a synthetic board.
#include "cd.h"
#include "internal.h"
#include "video.h"

enum { MAX_SERIAL_TICKS = 384 * 256 * 64 }; // 8 parity 2 stop bits with maximum BRR and prescale
static const unsigned watchdog_period[] = {2, 64, 128, 256, 512, 1024, 4096, 8192};
static const unsigned refresh_period[] = {0, 4, 16, 64, 256, 1024, 2048, 4096};

// A write of zero clears a flag that was read as one since it was last raised. Another write in
// between changes nothing: an interrupt may come between a loop's read and its write, and write all
// the flags back (Mednafen reference, not hardware-qualified).
static void raise_timer(sat_onchip *r, uint8_t bits) {
  r->flags |= bits;
  r->seen &= (uint8_t)~bits;
}
static void raise_serial(sat_onchip *r, uint8_t bits) {
  r->ssr |= bits;
  r->serial_seen &= (uint8_t)~bits;
}

void sat_chip_reset(sat_chip *c) {
  c->io = (sat_onchip){.tier = 1,
                       .ocra = 65535,
                       .ocrb = 65535,
                       .tocr = 0xe0,
                       .wtcsr = 0x18,
                       .rstcsr = 0x1f,
                       .ssr = 0x84,
                       .tdr = 255,
                       .brr = 255,
                       .bcr1 = (uint16_t)(0x03f0u | (c->id << 15)),
                       .bcr2 = 0xfc,
                       .wcr = 0xaaff};
  c->io.timer_due = c->board->now; // epoch until first FRT access
  c->internal_irq = 0;
}

// Standby initializes the free-running timer and the serial interface, flags included (SH7604
// manual, chapters 11 and 13). A capture noted before it must not interrupt the program after it.
void sat_chip_standby(sat_chip *c) {
  sat_onchip *r = &c->io;
  r->tier = 1, r->tocr = 0xe0, r->ocra = r->ocrb = 65535;
  r->flags = r->seen = r->tcr = r->configured = 0;
  r->frc = r->capture = 0;
  r->smr = r->scr = r->rdr = r->serial_seen = r->shift = r->transmitting = 0;
  r->rx_byte = r->rx_error = r->rx_bits = r->tx_bits = 0;
  r->ssr = 0x84, r->tdr = r->brr = 255;
  r->serial_due = r->rx_due = 0;
  c->capture = 0, c->standby = 1;
}

// §5 table 5.4. Earlier sources win equal levels. A level survives entry
// until guest software clears the device status, even on a failed frame.
static void offer(unsigned level, unsigned v, unsigned *best, unsigned *vector) {
  if ((level & 15) > *best) {
    *best = level & 15;
    *vector = v & 127;
  }
}
unsigned sat_priority(const sat_chip *c, unsigned *v) {
  const sat_onchip *r = &c->io;
  unsigned best = 0;
  if (r->breakpoint)
    offer(15, 12, &best, v);
  if ((r->dvcr & 3) == 3)
    offer(r->ipra >> 12, r->div_vector, &best, v);
  for (unsigned i = 0; i < 2; ++i)
    if ((r->channel[i].control & 6) == 6)
      offer(r->ipra >> 8, r->channel[i].vector, &best, v);
  if (r->wtcsr & 128)
    offer(r->ipra >> 4, r->vcrwdt >> 8, &best, v);
  if ((r->rtcsr & 0xc0) == 0xc0)
    offer(r->ipra >> 4, r->vcrwdt, &best, v);
  if ((r->scr & 64) && (r->ssr & 0x38))
    offer(r->iprb >> 12, r->vcra >> 8, &best, v);
  if ((r->scr & r->ssr) & 64)
    offer(r->iprb >> 12, r->vcra, &best, v);
  if ((r->scr & r->ssr) & 128)
    offer(r->iprb >> 12, r->vcrb >> 8, &best, v);
  if ((r->scr & r->ssr) & 4)
    offer(r->iprb >> 12, r->vcrb, &best, v);
  unsigned pending = r->flags & r->tier;
  if (pending & 128)
    offer(r->iprb >> 8, r->vcrc >> 8, &best, v);
  if (pending & 12)
    offer(r->iprb >> 8, r->vcrc, &best, v);
  if (pending & 2)
    offer(r->iprb >> 8, r->vcrd >> 8, &best, v);
  return best;
}

// §10. Use unsigned magnitudes so INT64_MIN / -1 never reaches signed division.
static void divide(sat_onchip *r, uint64_t bits) {
  int negative = (int)(bits >> 63);
  int minus = negative != (int)(r->divisor >> 31);
  uint64_t n = negative ? 0 - bits : bits;
  uint32_t d = (r->divisor >> 31) ? 0u - r->divisor : r->divisor;
  uint64_t q = d ? n / d : UINT64_MAX;
  if (q > 0x7fffffffu + (unsigned)minus || (negative && !minus && q == 0x7fffffff && n % d)) {
    r->dvcr |= 1;
    r->overflow_result = (r->dvcr & 2) ? 2 : 1;
    r->low = minus ? 0x80000000u : 0x7fffffffu;
    return;
  }
  r->overflow_result = 0;
  r->low = (uint32_t)(minus ? 0 - q : q);
  r->high = (uint32_t)(negative ? 0 - (n % d) : n % d);
}

static sh2_stop div_register(sat_onchip *r, unsigned off, int write, uint32_t *v) {
  switch (off & 31) {
  case 0:
    if (write)
      r->divisor = *v;
    else
      *v = r->divisor;
    break;
  case 8:
    if (write)
      r->dvcr = (*v & 2) | (r->dvcr & *v & 1);
    else
      *v = r->dvcr;
    break;
  case 12:
    if (write)
      r->div_vector = *v & 127;
    else
      *v = r->div_vector;
    break;
  case 16:
  case 24:
    if (write) {
      if ((off & 31) == 24)
        return SH2_UNSUPPORTED;
      r->high = *v;
      if (r->overflow_result == 1)
        r->overflow_result = 0;
    } else if (r->overflow_result)
      return SH2_UNSUPPORTED;
    else
      *v = r->high;
    break;
  case 4:
  case 20:
  case 28:
    if (!write) {
      if (r->overflow_result == 2)
        return SH2_UNSUPPORTED;
      *v = r->low;
    } else if ((off & 31) == 4)
      divide(r, (uint64_t)sh2_signed(*v, 4));
    else if ((off & 31) == 20)
      divide(r, ((uint64_t)r->high << 32) | *v);
    else
      return SH2_UNSUPPORTED;
    break;
  default:
    return SH2_BUS_ERROR;
  }
  return SH2_OK;
}

static int active(const sat_channel *d) {
  return (d->control & 3) == 1 && ((d->control & 512) || d->request);
}
static void arm_dma(sat_chip *c) {
  sat_onchip *r = &c->io;
  if ((r->dmaor & 7) != 1 || (!active(r->channel) && !active(r->channel + 1)))
    r->dma_due = 0;
  else if (!r->dma_due)
    r->dma_due = c->board->now + 1;
}

sh2_stop sat_request_dma(sat_chip *c, unsigned i) {
  if (i >= 2 || c->held || c->board->now >= UINT64_MAX - 1)
    return SH2_BAD_INPUT;
  c->io.channel[i].request = 1;
  arm_dma(c);
  return SH2_OK;
}

static sh2_stop dma_register(sat_chip *c, unsigned off, int write, uint32_t *v) {
  sat_onchip *r = &c->io;
  if (off == 0x1b0) {
    if (write) {
      r->dmaor = (*v & 9) | (r->dmaor & 6 & (*v | ~r->dma_seen));
    } else {
      *v = r->dmaor;
      r->dma_seen = *v;
    }
  } else if (off == 0x1a0 || off == 0x1a8) {
    sat_channel *d = &r->channel[(off >> 3) & 1];
    if (write)
      d->vector = *v & 127;
    else
      *v = d->vector;
  } else if (off < 0x1a0) {
    sat_channel *d = &r->channel[(off >> 4) & 1];
    switch (off & 15) {
    case 0:
      if (write)
        d->src = *v;
      else
        *v = d->src;
      break;
    case 4:
      if (write)
        d->dst = *v;
      else
        *v = d->dst;
      break;
    case 8:
      if (write)
        d->count = *v & 0xffffff;
      else
        *v = d->count;
      break;
    case 12:
      if (write) {
        if ((*v & 0xc000) == 0xc000 || (*v & 0x3000) == 0x3000)
          return SH2_UNSUPPORTED;
        // SH7604 9.2.4: TS=11 moves 16-byte units and TCR still counts longwords.
        // Only the block copy shape is admitted: auto request, both addresses
        // counting up. A fixed or falling address inside a unit is not.
        if ((*v & 0xc00) == 0xc00 && (*v & 0xf200) != 0x5200)
          return SH2_UNSUPPORTED;
        d->control = (*v & 0xfffd) | (d->control & 2 & (*v | ~d->seen));
      } else {
        *v = d->control;
        d->seen = *v;
      }
      break;
    default:
      return SH2_BUS_ERROR;
    }
  } else
    return SH2_BUS_ERROR;
  arm_dma(c);
  return SH2_OK;
}

static uint32_t advance(uint32_t a, unsigned mode, unsigned w) {
  return mode == 1 ? a + w : mode == 2 ? a - w : a;
}

// The physical VDP1/VDP2 address for a cache-through or direct DMAC
// address, or zero when it is not a video address or no video is attached.
static uint32_t video_address(const sat_machine *m, uint32_t a) {
  uint32_t p = sat_physical(a);
  return m->video && p >= SAT_V1 && p < SAT_TVMD + 0x120 ? p : 0;
}

// §9. One complete physical beat per synthetic grant, on the bus: the cache is
// not looked at, and a cache-through address is the same place. Validate source and destination
// before consuming a request.
static sh2_stop transfer(sat_chip *c, uint64_t now) {
  sat_onchip *r = &c->io;
  unsigned i = (r->dmaor & 8) ? r->last ^ 1 : 0;
  if (!active(r->channel + i))
    i ^= 1;
  sat_channel *d = r->channel + i;
  // A 16-byte unit moves as its four longwords, one grant each, so the bus and
  // the other chip can come between them (the unit's bus hold is not modeled).
  const int unit = ((d->control >> 10) & 3) == 3;
  unsigned w = unit ? 4u : 1u << ((d->control >> 10) & 3);
  if ((d->src | d->dst) & (w - 1)) {
    r->dmaor |= 4;
    r->dma_seen &= ~4u;
    c->cpu.dma_error = 1;
    r->dma_due = 0;
    return SH2_OK;
  }
  sat_machine *m = c->board;
  const uint8_t *src = sat_source(m, sat_physical(d->src), w);
  uint8_t *dst = sat_ram(m, sat_physical(d->dst), w);
  // VDP1 and VDP2 are external-bus devices. A beat waits for the same VDP2
  // access grant a CPU access waits for, and nothing else is reachable.
  uint32_t ps = video_address(m, d->src), pd = video_address(m, d->dst);
  // The CD block's data port gives the words of a sector in order (one title's sound loader).
  const int port = m->cd && d->src >> 29 <= 1 && (d->src & 0x1fffffffu) == SAT_CD_DATA;
  const uint32_t as = d->src >> 29 <= 1 ? d->src & 0x1fffffffu : d->src;
  const uint32_t ad = d->dst >> 29 <= 1 ? d->dst & 0x1fffffffu : d->dst;
  const int ss = as - 0x05a00000u < 0x00200000u, sd = ad - 0x05a00000u < 0x00200000u;
  if ((!src && !ps && !port && !ss) || (!dst && !pd && !sd))
    return SH2_BUS_ERROR;
  uint64_t due = now;
  if (ps && ps - SAT_V2 < sizeof m->video->v2)
    due = sat_video_grant(m->video, ps, now);
  if (pd && pd - SAT_V2 < sizeof m->video->v2) {
    uint64_t at = sat_video_grant(m->video, pd, now);
    due = at > due ? at : due;
  }
  // On-chip events of a tick run before its raster edge. A beat that the edge
  // grants must follow it, or it still meets the active display.
  if (((ps && ps - SAT_V2 < sizeof m->video->v2) || (pd && pd - SAT_V2 < sizeof m->video->v2)) &&
      due >= m->video->edge)
    due = m->video->edge + 1;
  if (due > now) {
    r->dma_due = due;
    return SH2_OK;
  }
  uint32_t x = 0;
  if (src)
    x = sat_read_be(src, w);
  else if (port || ss) {
    sh2_stop result = port ? sat_cd_bus(m->cd, SAT_CD_DATA, w, 0, &x) : sat_sound(m, as, w, 0, &x);
    if (result != SH2_OK)
      return result;
  } else {
    sh2_stop result = sat_video_bus(m->video, now, ps, w, 0, &x);
    if (result != SH2_OK)
      return result;
  }
  if (dst) {
    sat_write_be(dst, w, x);
    sat_changed(m, dst, w);
  } else if (sd) {
    sh2_stop result = sat_sound(m, ad, w, 1, &x);
    if (result != SH2_OK)
      return result;
  } else {
    sh2_stop result = sat_video_bus(m->video, now, pd, w, 1, &x);
    if (result != SH2_OK)
      return result;
  }
  d->src = advance(d->src, (d->control >> 12) & 3, w);
  d->dst = advance(d->dst, d->control >> 14, w);
  d->count = (d->count - 1) & 0xffffff;
  if (!d->count) {
    d->control |= 2;
    d->seen &= ~2u;
  }
  d->request = 0;
  r->last = i;
  r->dma_due = now + 1;
  arm_dma(c);
  return SH2_OK;
}

// §13 asynchronous 8N1 with a clocked transmit shift register. The host
// supplies completed receive characters at their external stop-bit edge.
static void receive(sat_onchip *r, uint8_t byte, uint8_t error) {
  if (r->ssr & 64)
    raise_serial(r, 32);
  else if (error)
    raise_serial(r, error);
  else if (!(r->ssr & 56)) {
    r->rdr = byte;
    raise_serial(r, 64);
  }
}
sh2_stop sat_receive(sat_chip *c, uint8_t byte, int framing_error) {
  sat_onchip *r = &c->io;
  if (c->held || (r->scr & 2) || !(r->scr & 16) || r->rx_due)
    return SH2_BAD_INPUT;
  receive(r, (uint8_t)(byte & (r->smr & 64 ? 127 : 255)), framing_error ? 16 : 0);
  return SH2_OK;
}
static unsigned frame_ticks(const sat_onchip *r) {
  // Internal synchronous SCK uses four peripheral clocks per bit before
  // the BRR and CKS divisors. Each character has eight unframed bits.
  if (r->smr & 128)
    return 8u * 4u * (r->brr + 1u) * (1u << (2 * (r->smr & 3)));
  unsigned bits = 10u - ((r->smr >> 6) & 1) + ((r->smr >> 5) & 1) + ((r->smr >> 3) & 1);
  return bits * 32u * (r->brr + 1u) * (1u << (2 * (r->smr & 3)));
}
sh2_stop sat_receive_frame(sat_chip *c, unsigned frame, unsigned bits) {
  sat_onchip *r = &c->io;
  if (r->smr & 128) {
    if (c->held || (r->scr & 2) || !(r->scr & 16) || r->rx_due || bits != 8 || frame > 255)
      return SH2_BAD_INPUT;
    if (UINT64_MAX - c->board->now < frame_ticks(r))
      return SH2_CYCLE_OVERFLOW;
    r->rx_byte = (uint8_t)frame;
    r->rx_error = 0;
    r->rx_due = c->board->now + frame_ticks(r);
    return SH2_OK;
  }
  unsigned data = (r->smr & 64) ? 7 : 8, parity = (r->smr >> 5) & 1,
           stops = 1u + ((r->smr >> 3) & 1);
  if (c->held || (r->scr & 2) || !(r->scr & 16) || r->rx_due || bits != 1 + data + parity + stops ||
      (frame & 1) || (frame >> bits))
    return SH2_BAD_INPUT;
  if (UINT64_MAX - c->board->now < frame_ticks(r))
    return SH2_CYCLE_OVERFLOW;
  r->rx_byte = (uint8_t)((frame >> 1) & ((1u << data) - 1));
  r->rx_error = (frame >> (1 + data + parity)) == ((1u << stops) - 1) ? 0 : 16;
  if (parity) {
    unsigned odd = (r->smr >> 4) & 1;
    for (unsigned b = r->rx_byte; b; b >>= 1)
      odd ^= b & 1;
    if (odd != ((frame >> (1 + data)) & 1))
      r->rx_error |= 8;
  }
  r->rx_due = c->board->now + frame_ticks(r);
  return SH2_OK;
}
static void serial_start(sat_onchip *r, uint64_t now) {
  if ((r->scr & 32) && !(r->ssr & 128) && !r->transmitting) {
    r->transmitting = 1;
    r->shift = (uint8_t)(r->tdr & (r->smr & 64 ? 127 : 255));
    raise_serial(r, 128);
    r->ssr &= 0xfbu;
    r->tx_bits = 0;
    r->serial_due = (r->scr & 2) ? 0 : now + frame_ticks(r);
  }
}

static void serial_finish(sat_chip *c, uint64_t now) {
  sat_onchip *r = &c->io;
  r->transmitting = 0;
  r->serial_due = 0;
  if (c->board->serial_tx)
    c->board->serial_tx(c->board->observer, c->id, r->shift);
  serial_start(r, now);
  if (!r->transmitting)
    raise_serial(r, 4);
}

sh2_stop sat_serial_clock(sat_chip *c, unsigned input) {
  sat_onchip *r = &c->io;
  if (c->held || input > 1 || !(r->smr & 128) || !(r->scr & 2))
    return SH2_BAD_INPUT;
  if (r->scr & 16) {
    r->rx_byte = (uint8_t)((r->rx_byte >> 1) | (input << 7));
    if (++r->rx_bits == 8) {
      r->rx_bits = 0;
      receive(r, r->rx_byte, 0);
    }
  }
  if (r->transmitting && ++r->tx_bits == 8)
    serial_finish(c, c->board->now);
  return SH2_OK;
}

static sh2_stop serial(sat_onchip *r, unsigned off, int write, uint32_t *v, uint64_t now) {
  if (!write) {
    const uint8_t regs[] = {r->smr, r->brr, r->scr, r->tdr, r->ssr, r->rdr};
    *v = regs[off];
    if (off == 4)
      r->serial_seen = r->ssr;
    return SH2_OK;
  }
  switch (off) {
  case 0:
    if ((*v & 128) ? (*v & ~0x83u) : ((*v & ~0x7bu) || (r->scr & 2)))
      return SH2_UNSUPPORTED;
    r->smr = (uint8_t)*v;
    break;
  case 1:
    r->brr = (uint8_t)*v;
    break;
  case 2:
    if (*v & (r->smr & 128 ? 8u : 11u))
      return SH2_UNSUPPORTED;
    if (((*v ^ r->scr) & 2) && (r->transmitting || r->rx_due || r->rx_bits) && (*v & 48))
      return SH2_TIMING_UNAVAILABLE;
    r->scr = (uint8_t)*v;
    if (!(r->scr & 16)) {
      r->rx_due = 0;
      r->rx_bits = 0;
    }
    if (!(r->scr & 32)) {
      r->transmitting = 0;
      r->serial_due = 0;
      raise_serial(r, 132);
    }
    break;
  case 3:
    r->tdr = (uint8_t)*v;
    break;
  case 4:
    r->ssr &= (uint8_t)(*v | ~(r->serial_seen & 0xf8u));
    serial_start(r, now);
    break;
  default:
    return SH2_BUS_ERROR;
  }
  return SH2_OK;
}

static sh2_stop word(uint16_t *reg, unsigned off, unsigned w, int write, uint32_t *v,
                     uint16_t mask) {
  if (w > 2)
    return SH2_BUS_ERROR;
  unsigned shift = (w == 1 && !(off & 1)) ? 8 : 0;
  if (write)
    *reg = (uint16_t)(((*reg & ~(sh2_mask(w) << shift)) | ((*v & sh2_mask(w)) << shift)) & mask);
  else
    *v = (*reg >> shift) & sh2_mask(w);
  return SH2_OK;
}

static sh2_stop timer(sat_chip *c, unsigned off, unsigned w, int write, uint32_t *v) {
  sat_onchip *r = &c->io;
  if (w > 2 || (w == 2 && (off == 16 || off == 22)) || (off >= 24 && write))
    return SH2_BUS_ERROR;
  if (off == 22 && write && (*v & 3) == 3 && !c->external_clock)
    return SH2_TIMING_UNAVAILABLE;
  if (!r->configured || (off == 22 && write)) {
    if (!r->configured)
      r->frc = (uint16_t)((c->board->now - r->timer_due) / 8);
    if (off == 22 && write)
      r->tcr = *v & 0x83;
    r->timer_due = (r->tcr & 3) == 3 ? 0 : c->board->now + (8u << (2 * (r->tcr & 3)));
    r->configured = 1;
  }
  switch (off) {
  case 16:
    if (write)
      r->tier = (*v & 0x8e) | 1;
    else
      *v = r->tier;
    break;
  case 17:
    if (write) {
      r->flags = (r->flags & 0x8e & (*v | ~(uint32_t)r->seen)) | (*v & 1);
    } else {
      *v = r->flags;
      r->seen = r->flags;
    }
    break;
  case 18:
  case 19:
    return word(&r->frc, off, w, write, v, 65535);
  case 20:
  case 21:
    return word((r->tocr & 16) ? &r->ocrb : &r->ocra, off, w, write, v, 65535);
  case 22:
    if (!write)
      *v = r->tcr;
    break;
  case 23:
    if (write)
      r->tocr = 0xe0 | (*v & 19);
    else
      *v = r->tocr;
    break;
  default:
    return word(&r->capture, off, w, write, v, 65535);
  }
  return SH2_OK;
}

static sh2_stop watchdog(sat_onchip *r, unsigned off, unsigned w, int write, uint32_t *v,
                         uint64_t now) {
  if (!write && w == 1) {
    switch (off) {
    case 0x80:
      *v = r->wtcsr;
      r->wt_seen = r->wtcsr & 128;
      break;
    case 0x81:
      *v = r->wtcnt;
      break;
    case 0x83:
      *v = r->rstcsr;
      break;
    default:
      return SH2_BUS_ERROR;
    }
  } else if (write && w == 2) {
    unsigned key = *v >> 8;
    if (off == 0x80) {
      if (key == 0x5a)
        r->wtcnt = (uint8_t)*v;
      if (key == 0xa5) {
        r->wtcsr = 0x18 | (*v & 0x67) | (r->wtcsr & 128 & (*v | ~(uint32_t)r->wt_seen));
        r->watchdog_due = (r->wtcsr & 32) ? now + watchdog_period[r->wtcsr & 7] : 0;
        if (!r->watchdog_due)
          r->wtcnt = 0;
      }
    } else if (*v == 0xa500)
      r->rstcsr &= 127;
    else if (key == 0x5a)
      r->rstcsr = (*v & 0x60) | (r->rstcsr & 0x9f);
  } else
    return SH2_BUS_ERROR;
  return SH2_OK;
}

static sh2_stop bsc(sat_onchip *r, unsigned off, unsigned w, int write, uint32_t *v, uint64_t now) {
  if (w == 2 && !write && (off & 3) == 2)
    off -= 2; // the registers are 16 bits wide, in the low half of their longword
  if ((w != 4 && w != 2) || (off & 3))
    return SH2_BUS_ERROR;
  if (write && w == 4 && (*v >> 16) != 0xa55a)
    return SH2_OK;
  switch (off) {
  // H 7.2.1–4. Preserve pin-strapped arbitration and the 32-bit bus.
  // Limit dynamic memory configuration to the synchronous area-3 profile.
  case 0x1e0:
    if (!write)
      *v = r->bcr1;
    else if ((*v & 0x7ffe) != 0x03f0)
      return SH2_UNSUPPORTED;
    else
      r->bcr1 = (uint16_t)((r->bcr1 & 0x8000) | (*v & 0x7fff));
    break;
  case 0x1e4:
    if (!write)
      *v = r->bcr2;
    else if ((*v & 0xffff) != 0xfc)
      return SH2_UNSUPPORTED;
    break;
  case 0x1ec:
    if (!write)
      *v = r->mcr;
    else if (*v & 0xff03)
      return SH2_UNSUPPORTED;
    else
      r->mcr = (uint16_t)*v; // RMD (bit 2, self-refresh) is stored state only.
    break;
  case 0x1e8:
    if (write) {
      // Only the basic-cycle profiles with no external wait assertion.
      for (unsigned shift = 0; shift < 8; shift += 2)
        if (((*v >> shift) & 3) == 3)
          return SH2_TIMING_UNAVAILABLE;
      r->wcr = (uint16_t)*v;
      r->waits_enabled = 1;
    } else
      *v = r->wcr;
    break;
  case 0x1f0:
    if (write) {
      r->rtcsr = (*v & 0x78) | (r->rtcsr & *v & 128);
      unsigned step = refresh_period[(r->rtcsr >> 3) & 7];
      r->refresh_due = step ? now + step : 0;
    } else
      *v = r->rtcsr;
    break;
  case 0x1f4:
    if (write)
      r->rtcnt = *v & 255;
    else
      *v = r->rtcnt;
    break;
  case 0x1f8:
    if (write)
      r->rtcor = *v & 255;
    else
      *v = r->rtcor;
    break;
  default:
    return SH2_UNSUPPORTED;
  }
  return SH2_OK;
}

static sh2_stop ubc(sat_onchip *r, unsigned off, unsigned w, int write, uint32_t *v) {
  uint32_t *reg;
  // The address, mask and data registers are also written by halves: the firmware clears them so on
  // a soft reset (SH7604 hardware manual, access sizes 16 and 32 bits).
  const unsigned half = w == 2 && (off & 2);
  switch (off - (half ? 2 : 0)) {
  case 0x140:
    reg = &r->bara;
    break;
  case 0x144:
    reg = &r->bamra;
    break;
  case 0x160:
    reg = &r->barb;
    break;
  case 0x164:
    reg = &r->bamrb;
    break;
  case 0x170:
    reg = &r->bdrb;
    break;
  case 0x174:
    reg = &r->bdmrb;
    break;
  case 0x148:
  case 0x168:
    if (w != 2 || half)
      return SH2_BUS_ERROR;
    reg = off == 0x148 ? &r->bbr : &r->bbrb;
    if (write && *v && ((*v & 0xfff0) != 0x60 || !(*v & 12)))
      return SH2_UNSUPPORTED;
    break;
  case 0x178:
    if (w != 2 || half)
      return SH2_BUS_ERROR;
    if (write) {
      if (*v & ~0x9088u)
        return SH2_UNSUPPORTED;
      r->brcr = (*v & 0x1008) | (r->brcr & *v & 0x8080);
    } else
      *v = r->brcr;
    return SH2_OK;
  default:
    return SH2_BUS_ERROR;
  }
  if (w == 2 && off != 0x148 && off != 0x168) {
    const unsigned shift = half ? 0 : 16;
    if (write)
      *reg = (*reg & ~(0xffffu << shift)) | (*v & 0xffff) << shift;
    else
      *v = *reg >> shift & 0xffff;
    return SH2_OK;
  }
  if (w == 1)
    return SH2_BUS_ERROR;
  if (write)
    *reg = *v & sh2_mask(w);
  else
    *v = *reg & sh2_mask(w);
  return SH2_OK;
}

void sat_data_cycle(sat_chip *c, uint32_t a, unsigned w, int write, uint32_t value) {
  sat_onchip *r = &c->io;
  if (r->waits_enabled)
    r->wait = (r->wcr >> (2 * ((a >> 25) & 3))) & 3;
  unsigned size = w == 4 ? 3 : w;
  for (unsigned i = 0; i < 2; ++i) {
    uint32_t cond = i ? r->bbrb : r->bbr;
    if (!(cond & (write ? 8 : 4)) || ((cond & 3) && (cond & 3) != size))
      continue;
    if ((a ^ (i ? r->barb : r->bara)) & ~(i ? r->bamrb : r->bamra))
      continue;
    if (i && (r->brcr & 8) && ((value ^ r->bdrb) & ~r->bdmrb & sh2_mask(w)))
      continue;
    r->breakpoint = 1;
    r->brcr |= i ? 128 : 0x8000;
  }
}

sh2_stop sat_register(sat_chip *c, unsigned off, unsigned w, int write, uint32_t *v) {
  sat_onchip *r = &c->io;
  uint64_t now = c->board->now;
  if (UINT64_MAX - now <= MAX_SERIAL_TICKS)
    return SH2_CYCLE_OVERFLOW;
  if (off < 6 && w == 1)
    return serial(r, off, write, v, now);
  if (off >= 16 && off < 26)
    return timer(c, off, w, write, v);
  if (off >= 0x80 && off <= 0x83)
    return watchdog(r, off, w, write, v, now);
  if (off == 0x91 && w == 1) {
    if (write) {
      if (*v & 127)
        return SH2_UNSUPPORTED;
      r->sbycr = *v & 128;
    } else
      *v = r->sbycr;
    return SH2_OK;
  }
  // DMA request/response selection. Only the reset value (DREQ) is
  // modeled; the on-chip serial request sources are refused.
  if ((off == 0x71 || off == 0x72) && w == 1) {
    if (write) {
      if (*v & 255)
        return SH2_UNSUPPORTED;
      r->drcr[off - 0x71] = 0;
    } else
      *v = r->drcr[off - 0x71];
    return SH2_OK;
  }
  if (off >= 0x100 && off < 0x140 && (w == 4 || (w == 2 && ((off & 31) == 8 || (off & 31) == 12))))
    return div_register(r, off, write, v);
  if (off >= 0x140 && off < 0x180)
    return ubc(r, off, w, write, v);
  if (off >= 0x180 && off <= 0x1b0 && w == 4)
    return dma_register(c, off, write, v);
  if (off >= 0x1e0)
    return bsc(r, off, w, write, v, now);
  switch (off & ~1u) {
  case 0x60:
    return word(&r->iprb, off, w, write, v, 0xff00);
  case 0x62:
    return word(&r->vcra, off, w, write, v, 0x7f7f);
  case 0x64:
    return word(&r->vcrb, off, w, write, v, 0x7f7f);
  case 0x66:
    return word(&r->vcrc, off, w, write, v, 0x7f7f);
  case 0x68:
    return word(&r->vcrd, off, w, write, v, 0x7f00);
  case 0xe0:
    // NMIL (bit 15) reads the NMI pin, which idles high and is driven low
    // only while the reset button holds it.
    if (!write) {
      uint16_t level = (uint16_t)(r->icr | (c->board->smpc.reset_pressed ? 0 : 0x8000));
      return word(&level, off, w, 0, v, 0xffff);
    }
    return word(&r->icr, off, w, write, v, 0x0101);
  case 0xe2:
    return word(&r->ipra, off, w, write, v, 0xfff0);
  case 0xe4:
    return word(&r->vcrwdt, off, w, write, v, 0x7f7f);
  default:
    return sat_ignore(c->board, 0xfffffe00u | off, write, v);
  }
}

uint64_t sat_chip_due(const sat_chip *c) {
  const sat_onchip *r = &c->io;
  uint64_t t = c->capture && r->configured ? c->capture_due : UINT64_MAX;
  const uint64_t events[] = {r->configured ? r->timer_due : 0,
                             r->dma_due,
                             r->watchdog_due,
                             r->serial_due,
                             r->rx_due,
                             r->refresh_due};
  for (unsigned i = 0; i < sizeof events / sizeof *events; ++i)
    if (events[i] && events[i] < t)
      t = events[i];
  return t;
}

uint64_t sat_chip_quiet(const sat_chip *c) {
  const sat_onchip *r = &c->io;
  uint64_t t = c->capture ? c->capture_due : UINT64_MAX;
  const uint64_t events[] = {r->watchdog_due, r->serial_due, r->rx_due};
  for (unsigned i = 0; i < 3; ++i)
    if (events[i] && events[i] < t)
      t = events[i];
  if (r->configured && r->timer_due) {
    // Overflow and both compare values set flags; the last also may clear.
    unsigned n = 0x10000u - r->frc, a = (r->ocra - r->frc) & 0xffffu,
             b = (r->ocrb - r->frc) & 0xffffu;
    if (a && a < n)
      n = a;
    if (b && b < n)
      n = b;
    uint64_t at = r->timer_due + (uint64_t)(n - 1) * (8u << (2 * (r->tcr & 3)));
    if (at < t)
      t = at;
  }
  if (r->refresh_due && (r->rtcsr & 0x40)) { // else a match only sets a flag: `skip` does
    unsigned n = (r->rtcor - r->rtcnt) & 255u;
    uint64_t at =
        r->refresh_due + (uint64_t)((n ? n : 256u) - 1) * refresh_period[(r->rtcsr >> 3) & 7];
    if (at < t)
      t = at;
  }
  return t;
}

void sat_chip_skip(sat_chip *c, uint64_t now) {
  sat_onchip *r = &c->io;
  if (r->configured && r->timer_due && r->timer_due <= now) {
    unsigned period = 8u << (2 * (r->tcr & 3));
    uint64_t n = (now - r->timer_due) / period + 1;
    r->frc = (uint16_t)(r->frc + n);
    r->timer_due += n * period;
  }
  if (r->refresh_due && r->refresh_due <= now) {
    unsigned period = refresh_period[(r->rtcsr >> 3) & 7];
    uint64_t n = (now - r->refresh_due) / period + 1;
    r->refresh_due += n * period;
    const unsigned first = (r->rtcor - r->rtcnt) & 255u, turn = r->rtcor ? r->rtcor : 256u;
    if (n < (first ? first : 256u))
      r->rtcnt = (uint16_t)((r->rtcnt + n) & 255);
    else { // matched, and started again from zero
      r->rtcnt = (uint16_t)((n - (first ? first : 256u)) % turn);
      r->rtcsr |= 128;
    }
  }
}

static void timer_count(sat_onchip *r) {
  ++r->frc;
  if (!r->frc)
    raise_timer(r, 2);
  if (r->frc == r->ocrb)
    raise_timer(r, 4);
  if (r->frc == r->ocra) {
    raise_timer(r, 8);
    if (r->flags & 1)
      r->frc = 0;
  }
}

sh2_stop sat_timer_pulse(sat_chip *c) {
  if (!c->external_clock || c->held || !c->io.configured || (c->io.tcr & 3) != 3)
    return SH2_BAD_INPUT;
  timer_count(&c->io);
  return SH2_OK;
}

sh2_stop sat_chip_edge(sat_chip *c, uint64_t now) {
  sat_onchip *r = &c->io;
  if (UINT64_MAX - now <= MAX_SERIAL_TICKS)
    return SH2_CYCLE_OVERFLOW;
  if (r->dma_due && r->dma_due <= now) {
    sh2_stop result = transfer(c, now);
    if (result != SH2_OK)
      return result;
  }
  if (r->configured && r->timer_due && r->timer_due <= now) {
    timer_count(r);
    r->timer_due += 8u << (2 * (r->tcr & 3));
  }
  if (c->capture && r->configured && c->capture_due <= now) {
    r->capture = r->frc;
    raise_timer(r, 128);
    c->capture = 0;
  }
  if (r->watchdog_due && r->watchdog_due <= now) {
    r->watchdog_due += watchdog_period[r->wtcsr & 7];
    if (!++r->wtcnt) {
      if (r->wtcsr & 64) {
        r->rstcsr |= 128;
        r->watchdog_due = 0;
        r->wtcsr = 0x18;
        if (r->rstcsr & 64)
          c->cpu.reset = (r->rstcsr & 32) ? SH2_MANUAL : SH2_POWER_ON;
      } else {
        r->wtcsr |= 128;
        r->wt_seen = 0;
      }
    }
  }
  if (r->rx_due && r->rx_due <= now) {
    r->rx_due = 0;
    receive(r, r->rx_byte, r->rx_error);
  }
  if (r->serial_due && r->serial_due <= now) {
    serial_finish(c, now);
  }
  if (r->refresh_due && r->refresh_due <= now) {
    r->refresh_due += refresh_period[(r->rtcsr >> 3) & 7];
    r->rtcnt = (r->rtcnt + 1) & 255;
    if (r->rtcnt == r->rtcor) {
      r->rtcnt = 0;
      r->rtcsr |= 128;
    }
  }
  return SH2_OK;
}
