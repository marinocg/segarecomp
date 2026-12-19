#include "cd.h"
#include "internal.h"
#include <string.h>

void sat_cd_power(sat_cd *cd) {
  *cd = (sat_cd){.cr = {0x43, 0x4442, 0x4c4f, 0x434b}, .hirq = 0xffff, .mask = 0xffff};
}

// Explicit device connection selects data-only routing. A matched
// partition can never become an executable overlay, even for the same LBA.
static sh2_stop selector(sat_cd *cd, unsigned last) {
  unsigned n = cd->cr[2] >> 8, op = cd->cr[0] >> 8;
  unsigned arg = cd->cr[0] & 255, value = cd->cr[1];
  if (!cd->disc || cd->buffered || (cd->cr[2] & 255 && op != 0x40))
    return SH2_BUS_ERROR;
  if (op == 0x30 && n == 255 && !arg && !value && !last) {
    cd->connected = 0;
    cd->disconnected = 1;
  } else {
    if (n >= SAT_FILTERS)
      return SH2_BAD_INPUT;
    sat_filter *f = &cd->filters[n];
    if (op == 0x30 && !arg && !value && !last) {
      cd->connected = 1;
      cd->disconnected = 0;
      cd->first = n;
    } else if (op == 0x40) {
      f->fad = arg * 65536 + value;
      f->length = (cd->cr[2] & 255u) * 65536 + last;
    } else if (op == 0x44 && (arg == 0 || arg == 64) && !value && !last)
      f->range = arg != 0;
    else if (op == 0x46 && arg && arg <= 3 && !last) {
      unsigned yes = value >> 8, no = value & 255;
      if ((arg & 1) && yes >= SAT_FILTERS)
        return SH2_BAD_INPUT;
      if ((arg & 2) && no != 255) {
        if (no >= SAT_FILTERS)
          return SH2_BAD_INPUT;
        unsigned next = no;
        for (unsigned hops = 0; next < SAT_FILTERS; ++hops) {
          if (next == n || hops == SAT_FILTERS)
            return SH2_BAD_INPUT;
          if (!cd->filters[next].next)
            break;
          next = cd->filters[next].next - 1;
        }
      }
      if (arg & 1)
        f->partition = yes + 1;
      if (arg & 2)
        f->next = no == 255 ? 0 : no + 1;
    } else if (op == 0x51 && !arg && !last && !value) {
      cd->cr[0] = 0x0200;
      cd->cr[1] = cd->cr[2] = 0;
      cd->cr[3] = (uint16_t)cd->partitions[n].count;
      cd->hirq = SAT_CMOK | SAT_DRDY;
      cd->index = 0;
      return SH2_OK;
    } else
      return SH2_UNSUPPORTED;
  }
  cd->cr[0] = 0x0200;
  cd->cr[1] = 0x4101;
  cd->cr[2] = 0x0100;
  cd->cr[3] = 150;
  cd->hirq = SAT_CMOK | SAT_ESEL;
  cd->index = 0;
  return SH2_OK;
}

static sh2_stop route(sat_cd *cd, unsigned fad) {
  unsigned n = cd->first;
  for (unsigned hops = 0; hops < SAT_FILTERS; ++hops) {
    if (n >= SAT_FILTERS)
      return SH2_BAD_INPUT;
    const sat_filter *f = &cd->filters[n];
    if (!f->range || fad - f->fad < f->length) {
      sat_partition *p = &cd->partitions[f->partition ? f->partition - 1 : n];
      if (p->count == SAT_DEPTH)
        return SH2_BUS_ERROR;
      memcpy(p->data[(p->front + p->count) % SAT_DEPTH], cd->disc + (size_t)(fad - 150) * 2048,
             2048);
      ++p->count;
      cd->hirq = SAT_CMOK | SAT_CSCT;
      return SH2_OK;
    }
    if (!f->next) {
      cd->hirq = SAT_CMOK;
      return SH2_OK;
    }
    n = f->next - 1;
  }
  return SH2_BAD_INPUT;
}

// One sector per request. CR4 commits the request. CMOK, CSCT,
// DRDY and EHST are latched until a guest writes zero to their bits.
static sh2_stop command(sat_cd *cd, uint16_t last) {
  unsigned op = cd->cr[0] >> 8;
  if (op == 0x30 || op == 0x40 || op == 0x44 || op == 0x46 || op == 0x51)
    return selector(cd, last);
  if (!cd->disc && !cd->cr[0] && !cd->cr[1] && !cd->cr[2] && !last && !cd->buffered) {
    cd->cr[0] = 0x07ff;
    cd->cr[1] = 0xffff;
    cd->cr[2] = 0xffff;
    last = 0xffff;
    cd->hirq |= SAT_CMOK;
  } else if ((cd->cr[0] & 0xff00) == 0x1000 && cd->cr[2] == 0x8000 && last == 1) {
    uint32_t fad = ((cd->cr[0] & 127u) << 16) | cd->cr[1];
    if (!(cd->cr[0] & 128) || fad < 150 || fad - 150 >= cd->sectors || cd->buffered)
      return SH2_BUS_ERROR;
    if (cd->disconnected || !cd->disc || cd->sectors > SIZE_MAX / 2048u)
      return SH2_MISSING;
    if (cd->connected) {
      sh2_stop result = route(cd, fad);
      if (result != SH2_OK)
        return result;
      cd->cr[0] = 0x0300;
      cd->cr[3] = last;
      cd->index = 0;
      return SH2_OK;
    }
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
    if (!found)
      return SH2_MISSING;
    const uint8_t *src = cd->disc + (size_t)found->block * 2048;
    if (memcmp(src, found->bytes, found->length))
      return SH2_CHANGED;
    memcpy(cd->sector, src, sizeof cd->sector);
    cd->consumed = 0;
    cd->buffered = found;
    cd->hirq = SAT_CMOK | SAT_CSCT;
    cd->cr[0] = 0x0300;
  } else if (cd->cr[0] == 0x6300 && !cd->cr[1] && !(cd->cr[2] & 255) && last == 1 &&
             !cd->buffered && (cd->cr[2] >> 8) < SAT_FILTERS) {
    sat_partition *p = &cd->partitions[cd->cr[2] >> 8];
    if (!p->count)
      return SH2_MISSING;
    memcpy(cd->sector, p->data[p->front], sizeof cd->sector);
    p->front = (p->front + 1) % SAT_DEPTH;
    --p->count;
    cd->data_port.length = sizeof cd->sector;
    cd->consumed = 0;
    cd->buffered = &cd->data_port;
    cd->hirq = SAT_CMOK | SAT_DRDY;
    cd->cr[0] = 0x4300;
  } else if (cd->cr[0] == 0x6300 && !cd->cr[1] && !cd->cr[2] && last == 1 && cd->buffered &&
             !cd->consumed) {
    cd->hirq = SAT_CMOK | SAT_DRDY;
    cd->cr[0] = 0x4300;
  } else
    return SH2_UNSUPPORTED;
  cd->index = 0;
  cd->cr[3] = last;
  return SH2_OK;
}

sh2_stop sat_cd_bus(sat_cd *cd, uint32_t a, unsigned width, int write, uint32_t *v) {
  if (a == SAT_CD_DATA) {
    const sat_module *p = cd->buffered;
    if (write || (width != 2 && width != 4) || cd->hirq != SAT_DRDY || !p ||
        p->length > sizeof cd->sector || cd->consumed > p->length ||
        p->length - cd->consumed < width)
      return SH2_BUS_ERROR;
    *v = sat_read_be(cd->sector + cd->consumed, width);
    cd->consumed += width;
    if (cd->consumed == p->length) {
      // The port delivers bytes, never executable authority.
      cd->buffered = NULL;
      cd->consumed = 0;
      cd->hirq = SAT_EHST;
    }
    return SH2_OK;
  }
  if (width != 2 || (a & 3))
    return SH2_BUS_ERROR;
  if (a == SAT_HMASK) {
    if (write)
      cd->mask = (uint16_t)*v;
    else
      *v = cd->mask;
    return SH2_OK;
  }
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
  if (cd->due)
    return SH2_BUS_ERROR;
  if (!write)
    *v = cd->cr[n];
  else if (n != cd->index || (cd->disc ? cd->hirq : cd->hirq & SAT_CMOK))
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
  if (!p || !p->image || c->held || c->cpu.pending || c->request.occupancy || !sat_visible(c, p))
    return SH2_CHANGED;
  cd->active[c->id] = p;
  c->cpu.image = p->image;
  c->cpu.pc = p->address;
  c->cpu.sleeping = 0;
  return SH2_OK;
}
