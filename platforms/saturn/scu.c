#include "machine.h"
#include "cd.h"
#include "video.h"

// SCU ch. 3. Software start, direct transfer, fixed CD port or
// incrementing cartridge, incrementing high work RAM. Longwords only.
sh2_stop sat_scu(sat_machine *m, unsigned offset, unsigned width, int write, uint32_t *x) {
  if (width != 4 || (offset & 3))
    return SH2_BUS_ERROR;
  int busy = m->dma.remaining || m->dma.finishing;
  if (offset == 0x7c && !write) {
    *x = busy ? 16u : 0u;
    return SH2_OK;
  }
  if (offset == 0xa0) {
    if (write) {
      if ((~*x & 0xbfffu & ~0x2807u) != 0)
        return SH2_UNSUPPORTED;
      m->ims = *x;
      m->dma.masked = (*x & 0x800) != 0;
      if (m->video)
        m->video->enabled = ~*x & 0x2007u;
    } else
      *x = m->ims;
    return SH2_OK;
  }
  if (offset == 0xa4) {
    if (write) {
      if (!(*x & 0x800))
        m->dma.pending = 0;
      if (m->video)
        m->video->pending &= *x;
    } else
      *x = (m->dma.pending ? 0x800u : 0u) | (m->video ? m->video->pending : 0u);
    return SH2_OK;
  }
  if (!write || busy)
    return SH2_BUS_ERROR;
  switch (offset) {
  case 0: m->d0.src = *x; break;
  case 4: m->d0.dst = *x; break;
  case 8: m->d0.bytes = *x; break;
  case 12:
    if (*x != 2 && *x != 0x102)
      return SH2_UNSUPPORTED;
    m->d0.add = *x;
    break;
  case 16:
    if (*x != 0x101 || m->d0.add != (m->d0.src == SAT_CD_DATA ? 2u : 0x102u))
      return SH2_UNSUPPORTED;
    return sat_dma_start(m, m->d0.src, m->d0.dst, m->d0.bytes);
  case 20:
    if (*x != 7)
      return SH2_UNSUPPORTED;
    break;
  default: return SH2_UNSUPPORTED;
  }
  return SH2_OK;
}
