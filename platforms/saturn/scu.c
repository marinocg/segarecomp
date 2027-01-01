#include "cd.h"
#include "internal.h"
#include "video.h"
#include <string.h>

// The memory or device window a transfer may read or write at `at`: its end, or 0.
// SCU transfers reach Work RAM and the B-bus devices, with their registers.
static unsigned window(const sat_machine *m, unsigned at) {
  static const struct {
    unsigned start, end;
    int video;
  } windows[] = {{SAT_LOW, SAT_LOW + SAT_SIZE, 0}, {SAT_HIGH, SAT_HIGH + SAT_HIGH_WINDOW, 0},
                 {0x05a00000, 0x05b00ee4, 0},      {SAT_V1, 0x05cc0000, 1},
                 {0x05d00000, 0x05d00018, 1},      {SAT_V2, SAT_V2 + 524288, 1},
                 {SAT_CRAM, SAT_CRAM + 4096, 1},   {SAT_TVMD, SAT_TVMD + 0x120, 1}};
  for (unsigned i = 0; i < sizeof windows / sizeof *windows; ++i)
    if (at - windows[i].start < windows[i].end - windows[i].start &&
        (!windows[i].video || m->video))
      return windows[i].end;
  if (m->expansion && at - SAT_EXPANSION < SAT_EXPANSION_SIZE)
    return SAT_EXPANSION + SAT_EXPANSION_SIZE;
  return 0;
}

// Whether a transfer of `bytes` bytes that advances `last` bytes between its first and its last
// longword stays inside one window.
static int inside(const sat_machine *m, unsigned at, unsigned bytes, unsigned last) {
  const unsigned end = window(m, at);
  return end && last < end - at && end - at - last >= (bytes < 4 ? bytes : 4);
}

static int bbus(unsigned at) { return at - 0x05a00000u < 0x00600000u; }

// The synthetic bus admits one transfer at a time. Snapshot and validate
// the complete work RAM table before reserving any beats or writing RAM.
static sh2_stop indirect(sat_machine *m, unsigned level) {
  struct sat_span spans[SAT_DMA_SPANS];
  uint32_t table = m->channel[level].dst;
  unsigned beats = 0;
  // ADD=1 writes two consecutive B-bus halfwords per longword, the same
  // four-byte step as ADD=2, so it is admitted for B-bus spans only.
  const unsigned add = m->channel[level].add, step = add & 7 ? 1u << (add & 7) : 0;
  if (m->dma.stopped)
    return SH2_UNSUPPORTED;
  for (unsigned i = 0; i < SAT_DMA_SPANS; ++i, table += 12) {
    const uint8_t *p = sat_ram(m, table, 4);
    if (!p || !sat_ram(m, table + 8, 4))
      return SH2_BAD_INPUT;
    // Table addresses are 27-bit SCU addresses, like the channel registers.
    uint32_t size = sat_read_be(p, 4), dst = sat_read_be(p + 4, 4) & 0x07ffffffu;
    uint32_t raw = sat_read_be(p + 8, 4), src = raw & 0x07ffffffu;
    if (!size || size > SAT_SIZE)
      return SH2_BAD_INPUT;
    const unsigned beats_here = (size + 3) / 4;
    const unsigned advance = bbus(dst) && step == 2 ? 4 : step;
    const int cart = !((size | src | dst) & 3) && size <= sizeof m->cartridge &&
                     src - SAT_ABUS <= sizeof m->cartridge - size;
    if ((!cart && src != SAT_CD_DATA && !inside(m, src, size, add & 256 ? size - 1 : 0)) ||
        !inside(m, dst, size, (beats_here - 1) * advance))
      return SH2_BAD_INPUT;
    spans[i] = (struct sat_span){src, dst, size};
    beats += beats_here;
    if (raw >> 31) {
      if (UINT64_MAX - m->now < 4ull * beats + 1ull + m->scu_ticks)
        return SH2_CYCLE_OVERFLOW;
      if (m->dma_occupancy > 1)
        return SH2_TIMING_UNAVAILABLE;
      m->dma = (struct sat_transfer){.src = spans[0].src,
                                     .dst = spans[0].dst,
                                     .remaining = spans[0].length,
                                     .due = m->now + 1,
                                     .acknowledgements = m->dma.acknowledgements};
      for (unsigned j = 0; j <= i; ++j)
        m->dma.spans[j] = spans[j];
      m->dma.count = i + 1;
      return SH2_OK;
    }
  }
  return SH2_BAD_INPUT;
}

static sh2_stop direct(sat_machine *m, unsigned level, unsigned stride) {
  unsigned src = m->channel[level].src, dst = m->channel[level].dst, size = m->channel[level].bytes;
  if (level)
    size &= 4095;
  if (!size)
    size = level ? 4096 : SAT_SIZE;
  if (size > SAT_SIZE)
    return SH2_BAD_INPUT;
  // The B-bus transfers two consecutive halfwords per source longword.
  // ADD=1 steps two bytes after each halfword, including the second.
  const unsigned end = ((size + 3) / 4 - 1) * (stride == 2 ? 4 : stride);
  if (src - SAT_ABUS < sizeof m->cartridge ||
      (src == SAT_CD_DATA && m->cd && m->cd->buffered && m->cd->buffered != &m->cd->data_port)) {
    if (stride == 2 || dst - SAT_HIGH > SAT_SIZE - 4 || end > SAT_SIZE - 4 - (dst - SAT_HIGH))
      return SH2_BAD_INPUT;
    return sat_dma_start(m, src, dst, size);
  }
  // Every beat uses the device's own grant checks. Reject crossing a
  // window before issuing.
  if ((src != SAT_CD_DATA && !inside(m, src, size, m->channel[level].add & 256 ? size - 1 : 0)) ||
      !inside(m, dst, size, end) || m->dma.stopped)
    return SH2_BAD_INPUT;
  if (m->dma_occupancy > 1)
    return SH2_TIMING_UNAVAILABLE;
  if (UINT64_MAX - m->now < size + 1ull + m->scu_ticks)
    return SH2_CYCLE_OVERFLOW;
  m->dma = (struct sat_transfer){.src = src,
                                 .dst = dst,
                                 .remaining = size,
                                 .due = m->now + 1,
                                 .acknowledgements = m->dma.acknowledgements};
  return SH2_OK;
}

static sh2_stop dsp_port(sat_dsp *d, uint64_t now, unsigned off, int write, uint32_t *x) {
  if (off == 0x80 && !write) {
    *x = d->flags | (d->due ? 0x10000u : 0u) | (d->pc & 255);
    return SH2_OK;
  }
  if (d->due)
    return SH2_BUS_ERROR;
  if (off == 0x80 && write) {
    if (!*x)
      return SH2_OK;
    if (*x == 0x8000) {
      d->pc = d->loaded = 0;
      return SH2_OK;
    }
    if (*x != 0x18000)
      return SH2_UNSUPPORTED;
    const sat_dsp_image *image = d->image;
    if (!image || !image->step || !image->words || !image->count || image->count > 256)
      return SH2_MISSING;
    // Start the compiled program the guest loaded, if any (ADR 0387).
    while (image && (!image->step || !image->words || image->count != d->loaded ||
                     memcmp(image->words, d->program, d->loaded * sizeof(uint32_t))))
      image = image->next;
    if (!image)
      return SH2_CHANGED;
    d->active = image;
    if (now == UINT64_MAX)
      return SH2_CYCLE_OVERFLOW;
    d->pc = 0;
    d->delayed = 0;
    d->flags &= ~0x40000u;
    d->due = now + 1;
    return SH2_OK;
  }
  // Program RAM data port: store at the program counter and advance it
  // modulo the 256-word RAM. loaded is the high-water mark the start
  // check compares against the compiled image.
  if (off == 0x84 && write && d->pc < 256) {
    unsigned at = d->pc;
    d->program[at] = *x;
    if (at + 1 > d->loaded)
      d->loaded = at + 1;
    d->pc = (at + 1) & 255;
    return SH2_OK;
  }
  if (off == 0x88 && write && *x <= 255) {
    d->port = *x;
    return SH2_OK;
  }
  if (off == 0x8c) {
    uint32_t *cell = &d->ram[d->port >> 6][d->port & 63];
    if (write)
      *cell = *x;
    else
      *x = *cell;
    d->port = (d->port & 192) | ((d->port + 1) & 63);
    return SH2_OK;
  }
  return SH2_UNSUPPORTED;
}

sh2_stop sat_scu(sat_machine *m, unsigned offset, unsigned width, int write, uint32_t *x) {
  if (width < 4 && !(offset & (width - 1)) && offset < 0xc8) { // some lanes of the register
    const unsigned at = offset & ~3u, shift = 8 * (4 - width - (offset & 3));
    // The interrupt status clears where zeros are written, so the other lanes are ones.
    uint32_t whole = 0xffffffffu;
    sh2_stop status = write && at == 0xa4 ? SH2_OK : sat_scu(m, at, 4, 0, &whole);
    if (status != SH2_OK || !write) {
      *x = whole >> shift & sh2_mask(width);
      return status;
    }
    whole = (whole & ~(sh2_mask(width) << shift)) | (*x & sh2_mask(width)) << shift;
    return sat_scu(m, at, 4, 1, &whole);
  }
  if (width != 4 || (offset & 3))
    return SH2_BUS_ERROR;
  if (offset == 0xc4) {
    if (!write)
      *x = m->rsel;
    else if (*x <= 1)
      m->rsel = *x;
    else
      return SH2_UNSUPPORTED;
    return SH2_OK;
  }
  int busy = m->dma.remaining || m->dma.finishing;
  if (write && offset == 0x60 && *x <= 1) {
    if (*x) {
      sat_dma_reset(m);
      m->dma.stopped = 1;
    }
    return SH2_OK;
  }
  if (offset >= 0x80 && offset <= 0x8c)
    return dsp_port(&m->dsp, m->now, offset, write, x);
  if (write && offset >= 0xb0 && offset <= 0xb8) {
    m->abus_config[(offset - 0xb0) / 4] = *x;
    return SH2_OK;
  }
  if (write && offset == 0xa8 && *x <= 1) {
    m->abus_ack = *x;
    return SH2_OK;
  }
  if (offset == 0x7c && !write) {
    *x = busy ? (m->dma.armed ? 32u : 16u) << (4 * m->dma.level) : 0u;
    for (unsigned i = 0; i < 3; i++)
      if (m->waiting[i].remaining)
        *x |= (m->waiting[i].armed ? 32u : 16u) << (4 * i);
    return SH2_OK;
  }
  if (offset == 0x94 && write && m->video && *x <= 511) {
    m->video->timer1 = *x;
    return SH2_OK;
  }
  if (offset == 0x98 && write && m->video && !(*x & ~0x101u)) {
    m->video->timer = *x;
    if (!(*x & 1))
      m->video->timer_due = 0;
    return SH2_OK;
  }
  if (offset == 0x90 && write && m->video && *x <= 1023) {
    m->video->compare = *x;
    return SH2_OK;
  }
  if (offset == 0xa0) {
    if (write) {
      m->ims = *x;
      m->dma.masked = (*x & (0x800u >> m->dma.level)) != 0;
      if (m->video)
        m->video->enabled = ~*x & 0x201fu;
    } else
      *x = m->ims;
    return SH2_OK;
  }
  if (offset == 0xa4) {
    if (write) {
      if (!(*x & 64))
        m->sound_pending = 0;
      m->scu_requests &= *x;
      m->completed_dma &= *x;
      if (!(*x & 32))
        m->dsp.pending = 0;
      if (!(*x & 0x80))
        m->smpc.pending = 0;
      if (!(*x & (0x800u >> m->dma.level)))
        m->dma.pending = 0;
      if (m->video)
        m->video->pending &= *x;
    } else
      *x = m->scu_requests | (m->sound_pending ? 64u : 0u) | m->completed_dma |
           (m->cd && (m->cd->hirq & m->cd->mask) ? 0x10000u : 0u) | (m->dsp.pending ? 32u : 0u) |
           (m->smpc.pending ? 0x80u : 0u) | (m->dma.pending ? 0x800u >> m->dma.level : 0u) |
           (m->video ? m->video->pending : 0u);
    return SH2_OK;
  }

  unsigned level = offset / 32;
  if (level > 2)
    return SH2_UNSUPPORTED;
  if (!write) {
    switch (offset % 32) {
    case 0:
      *x = m->channel[level].src;
      break;
    case 4:
      *x = m->channel[level].dst;
      break;
    case 8:
      *x = m->channel[level].bytes;
      break;
    default:
      return SH2_BUS_ERROR;
    }
    return SH2_OK;
  }
  if ((busy && level == m->dma.level) || m->waiting[level].remaining)
    return SH2_BUS_ERROR;
  switch (offset % 32) {
  case 0:
    m->channel[level].src = *x & 0x07ffffffu;
    break;
  case 4:
    m->channel[level].dst = *x & 0x07ffffffu;
    break;
  case 8:
    m->channel[level].bytes = *x;
    break;
  case 12:
    if (*x & ~0x107u)
      return SH2_UNSUPPORTED;
    m->channel[level].add = *x;
    break;
  case 16: {
    if (!*x)
      return SH2_OK;
    unsigned signal = 0;
    if (*x == 0x100 && !m->channel[level].factor)
      return SH2_OK; // enabled, and started by the program: the go bit still has to come
    if (*x == 0x100) {
      signal = m->channel[level].factor;
    } else if (*x != 0x101 || m->channel[level].factor)
      return SH2_UNSUPPORTED;
    // A completion nobody has taken yet, masked or not, is a latched status bit, not channel
    // ownership. sat_arbitrate preserves it when installing the next descriptor.
    unsigned add = m->channel[level].add;
    if (!m->channel[level].src && !add && !m->channel[level].indirect)
      return SH2_UNSUPPORTED;
    unsigned stride = (add & 7) ? 1u << (add & 7) : 0;
    if (busy && m->dma.from_cd)
      return SH2_UNSUPPORTED;
    struct sat_transfer saved = m->dma;
    if (busy || saved.pending)
      m->dma = (struct sat_transfer){0};
    sh2_stop result = m->channel[level].indirect ? indirect(m, level) : direct(m, level, stride);
    if (result != SH2_OK) {
      m->dma = saved;
      return result;
    }
    m->dma.level = level;
    m->dma.armed = signal;
    m->dma.masked = (m->ims & (0x800u >> level)) != 0;
    m->dma.stride = stride == 2 ? 4 : stride;
    m->dma.read_step = (add & 256) ? 4 : 0;
    if (busy || saved.pending) {
      m->waiting[level] = m->dma;
      m->dma = saved;
      sat_arbitrate(m, 0);
    }
    return SH2_OK;
  }
  case 20: {
    unsigned factor = *x & 7;
    if ((*x & ~0x1010107u) || (factor != 7 && !m->video && factor != 5))
      return SH2_UNSUPPORTED;
    m->channel[level].update = *x & 0x10100;
    m->channel[level].factor = factor == 7 ? 0 : 1u << (factor == 6 ? 13 : factor);
    m->channel[level].indirect = (*x & 0x1000000) != 0;
    break;
  }
  default:
    return SH2_UNSUPPORTED;
  }
  return SH2_OK;
}
