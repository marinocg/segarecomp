#include "cd.h"
#include "internal.h"
#include <string.h>

// One sector, selector zero. CR4 commits the request. CMOK, CSCT,
// DRDY and EHST are latched until a guest writes zero to their bits.
static sh2_stop command(sat_cd *cd, uint16_t last) {
  if ((cd->cr[0] & 0xff00) == 0x1000 && cd->cr[2] == 0x8000 && last == 1) {
    uint32_t fad = ((cd->cr[0] & 127u) << 16) | cd->cr[1];
    if (!(cd->cr[0] & 128) || fad < 150 || fad - 150 >= cd->sectors || cd->buffered)
      return SH2_BUS_ERROR;
    const sat_module *found = NULL;
    for (unsigned i = 0; i < cd->count; ++i) {
      const sat_module *p = &cd->modules[i];
      if (p->block != fad - 150)
        continue;
      if (found || !p->image || !p->length || p->length > sizeof cd->sector ||
          (p->length | p->address) % 4 || p->address - SAT_HIGH > SAT_SIZE - p->length)
        return SH2_BAD_INPUT;
      found = p;
    }
    if (!found || !cd->disc || cd->sectors > SIZE_MAX / 2048u)
      return SH2_MISSING;
    const uint8_t *src = cd->disc + (size_t)found->block * 2048;
    if (memcmp(src, found->bytes, found->length))
      return SH2_CHANGED;
    memcpy(cd->sector, src, sizeof cd->sector);
    cd->buffered = found;
    cd->hirq = SAT_CMOK | SAT_CSCT;
    cd->cr[0] = 0x0300;
  } else if (cd->cr[0] == 0x6300 && !cd->cr[1] && !cd->cr[2] && last == 1 && cd->buffered) {
    cd->hirq = SAT_CMOK | SAT_DRDY;
    cd->cr[0] = 0x4300;
  } else
    return SH2_UNSUPPORTED;
  cd->index = 0;
  cd->cr[3] = last;
  return SH2_OK;
}

sh2_stop sat_cd_bus(sat_cd *cd, uint32_t a, unsigned width, int write, uint32_t *v) {
  if (width != 2 || (a & 3))
    return SH2_BUS_ERROR;
  if (a == SAT_HIRQ) {
    if (write)
      cd->hirq &= (uint16_t)*v;
    else
      *v = cd->hirq;
    return SH2_OK;
  }
  unsigned n = (a - SAT_CR1) / 4;
  if (n >= 4)
    return SH2_BUS_ERROR;
  if (!write)
    *v = cd->cr[n];
  else if (n != cd->index || cd->hirq)
    return SH2_BUS_ERROR;
  else if (n == 3) {
    return command(cd, (uint16_t)*v);
  } else {
    cd->cr[n] = (uint16_t)*v;
    ++cd->index;
  }
  return SH2_OK;
}

sh2_stop sat_cd_transfer(sat_machine *m) {
  sat_cd *cd = m->cd;
  if (!cd || !cd->buffered || cd->hirq != SAT_DRDY)
    return SH2_BAD_INPUT;
  return sat_dma_start(m, SAT_CD_DATA, cd->buffered->address, cd->buffered->length);
}

int sat_visible(const sat_chip *c, const sat_module *p) {
  if (!p || c->unknown_visibility || (c->line_valid && p->address < SAT_HIGH + 16))
    return 0;
  if (!p->length || p->length > sizeof p->bytes || p->address - SAT_HIGH > SAT_SIZE - p->length ||
      memcmp(c->board->high + (p->address - SAT_HIGH), p->bytes, p->length))
    return 0;
  // Check all overlapping lines before selecting a replacement. A stale
  // second line must refuse activation even if the entry word matches.
  if (c->io.cache.ccr & 1) {
    for (unsigned off = 0; off < p->length;) {
      uint32_t a = p->address + off;
      unsigned n = 16 - (a & 15);
      if (n > p->length - off)
        n = p->length - off;
      const uint8_t *hit = sat_peek(c, a);
      if (hit && memcmp(hit, p->bytes + off, n))
        return 0;
      off += n;
    }
  }
  return 1;
}

sh2_stop sat_activate(sat_chip *c) {
  sat_cd *cd = c->board->cd;
  const sat_module *p = cd ? cd->complete : NULL;
  if (c->held || c->cpu.pending || c->request.occupancy || !sat_visible(c, p))
    return SH2_CHANGED;
  cd->active[c->id] = p;
  c->cpu.image = p->image;
  c->cpu.pc = p->address;
  c->cpu.sleeping = 0;
  return SH2_OK;
}
