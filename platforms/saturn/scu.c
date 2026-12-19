#include "cd.h"
#include "internal.h"
#include "video.h"
#include <string.h>

// The synthetic bus admits one transfer at a time. Snapshot and validate
// the complete low-RAM table before reserving any beats or writing RAM.
static sh2_stop indirect(sat_machine *m, unsigned level) {
  struct sat_span spans[32];
  uint32_t table = m->channel[level].dst;
  unsigned beats = 0;
  if (m->channel[level].add != 0x102)
    return SH2_UNSUPPORTED;
  for (unsigned i = 0; i < 32; ++i, table += 12) {
    if ((table & 3) || table - SAT_LOW > SAT_SIZE - 12)
      return SH2_BAD_INPUT;
    const uint8_t *p = m->low + (table - SAT_LOW);
    uint32_t size = sat_read_be(p, 4), dst = sat_read_be(p + 4, 4);
    uint32_t raw = sat_read_be(p + 8, 4), src = raw & 0x7fffffffu;
    if (!size || size > sizeof m->cartridge || ((size | src | dst) & 3) ||
        src - SAT_ABUS > sizeof m->cartridge - size || dst - SAT_HIGH > SAT_SIZE - size)
      return SH2_BAD_INPUT;
    spans[i] = (struct sat_span){src, dst, size};
    beats += size / 4;
    if (raw >> 31) {
      if (UINT64_MAX - m->now < beats + 1ull + m->scu_ticks)
        return SH2_CYCLE_OVERFLOW;
      sh2_stop result = sat_dma_start(m, spans[0].src, spans[0].dst, spans[0].length);
      if (result != SH2_OK)
        return result;
      for (unsigned j = 0; j <= i; ++j)
        m->dma.spans[j] = spans[j];
      m->dma.count = i + 1;
      return SH2_OK;
    }
  }
  return SH2_BAD_INPUT;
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
    if (image->count != d->loaded || memcmp(image->words, d->program, d->loaded * sizeof(uint32_t)))
      return SH2_CHANGED;
    if (now == UINT64_MAX)
      return SH2_CYCLE_OVERFLOW;
    d->pc = 0;
    d->delayed = 0;
    d->flags &= ~0x40000u;
    d->due = now + 1;
    return SH2_OK;
  }
  if (off == 0x84 && write && d->pc == d->loaded && d->pc < 256) {
    d->program[d->pc++] = *x;
    ++d->loaded;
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
      if ((~*x & 0xbfffu & ~0x2ebfu) != 0)
        return SH2_UNSUPPORTED;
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
      if (!(*x & 32))
        m->dsp.pending = 0;
      if (!(*x & 0x80))
        m->smpc.pending = 0;
      if (!(*x & (0x800u >> m->dma.level)))
        m->dma.pending = 0;
      if (m->video)
        m->video->pending &= *x;
    } else
      *x = (m->dsp.pending ? 32u : 0u) | (m->smpc.pending ? 0x80u : 0u) |
           (m->dma.pending ? 0x800u >> m->dma.level : 0u) | (m->video ? m->video->pending : 0u);
    return SH2_OK;
  }
  if (!write || busy)
    return SH2_BUS_ERROR;
  unsigned level = offset / 32;
  if (level > 2)
    return SH2_UNSUPPORTED;
  switch (offset % 32) {
  case 0:
    m->channel[level].src = *x;
    break;
  case 4:
    m->channel[level].dst = *x;
    break;
  case 8:
    m->channel[level].bytes = *x;
    break;
  case 12:
    if (*x && *x != 2 && *x != 0x102)
      return SH2_UNSUPPORTED;
    m->channel[level].add = *x;
    break;
  case 16: {
    if (!*x)
      return SH2_OK;
    unsigned signal = 0;
    if (*x == 0x100 && m->video && m->channel[level].factor) {
      if (m->channel[level].src == SAT_CD_DATA || m->channel[level].indirect)
        return SH2_UNSUPPORTED;
      signal = m->channel[level].factor;
    } else if (*x != 0x101 || m->channel[level].factor)
      return SH2_UNSUPPORTED;
    sh2_stop result;
    if (m->channel[level].indirect)
      result = indirect(m, level);
    else {
      uint32_t src = m->channel[level].src;
      if (m->channel[level].add != (src == SAT_CD_DATA ? 2u : 0x102u))
        return SH2_UNSUPPORTED;
      result = sat_dma_start(m, src, m->channel[level].dst, m->channel[level].bytes);
    }
    if (result == SH2_OK) {
      m->dma.level = level;
      m->dma.armed = signal;
      m->dma.masked = (m->ims & (0x800u >> level)) != 0;
    }
    return result;
  }
  case 20:
    if (*x == 7 || *x == 0x01000007) {
      m->channel[level].factor = 0;
      m->channel[level].indirect = *x != 7;
    } else if (m->video && (*x <= 4 || *x == 6)) {
      m->channel[level].factor = *x == 6 ? 1u << 13 : 1u << *x;
      m->channel[level].indirect = 0;
    } else
      return SH2_UNSUPPORTED;
    break;
  default:
    return SH2_UNSUPPORTED;
  }
  return SH2_OK;
}
