#include "internal.h"
#include <string.h>

// Hitachi ADE-602-085C §8.4, tables 8.3–4. A tag contains V in bit 2.
static void touch(sat_cache *cache, unsigned set, unsigned way) {
  static const uint8_t keep[] = {7, 0x19, 0x2a, 0x34};
  static const uint8_t put[] = {0, 0x20, 0x14, 0xb};
  cache->lru[set] = (cache->lru[set] & keep[way]) | put[way];
}

static int lookup(const sat_cache *cache, uint32_t address) {
  if (!(cache->ccr & 1) || address >= 0x20000000)
    return -1;
  unsigned set = (address >> 4) & 63;
  for (unsigned way = (cache->ccr & 8) ? 2 : 0; way < 4; ++way) {
    if (cache->tags[way][set] == ((address & 0x1ffffc00u) | 4)) {
      return (int)way;
    }
  }
  return -1;
}

const uint8_t *sat_peek(const sat_chip *c, uint32_t address) {
  int way = lookup(&c->io.cache, address);
  return way < 0 ? NULL : c->io.cache.bytes + way * 1024 + (address & 1023);
}

uint8_t *sat_hit(sat_chip *c, uint32_t address, int update) {
  int way = lookup(&c->io.cache, address);
  if (way < 0)
    return NULL;
  if (update)
    touch(&c->io.cache, (address >> 4) & 63, (unsigned)way);
  return c->io.cache.bytes + way * 1024 + (address & 1023);
}

void sat_undo_fetch(const sat_attempt *a) {
  if (a->lru)
    *a->lru = a->old_lru;
  if (a->line) {
    memcpy(a->line, a->old_line, sizeof a->old_line);
    *a->tag = a->old_tag;
  }
}

// Only called with a complete cacheable line in ordinary memory.
const uint8_t *sat_cached(sat_chip *c, uint32_t a, const uint8_t *p, int fetch) {
  sat_cache *cache = &c->io.cache;
  sat_attempt *attempt = fetch ? c->attempt : NULL;
  unsigned set = (a >> 4) & 63, lru = cache->lru[set];
  if (attempt) {
    attempt->lru = &cache->lru[set];
    attempt->old_lru = cache->lru[set];
  }
  uint8_t *hit = sat_hit(c, a, 1);
  if (hit)
    return hit;
  if (a >= 0x20000000 || !(cache->ccr & 1) || (cache->ccr & (fetch ? 2 : 4)))
    return p;
  unsigned way = (lru & 1) ? 2 : 3;
  if (!(cache->ccr & 8)) {
    if ((lru & 0x38) == 0x38)
      way = 0;
    else if ((lru & 0x26) == 6)
      way = 1;
    else if ((lru & 0x15) == 1)
      way = 2;
    else
      way = 3;
  }
  uint8_t *line = cache->bytes + way * 1024 + set * 16;
  if (attempt) {
    attempt->line = line;
    memcpy(attempt->old_line, line, sizeof attempt->old_line);
    attempt->tag = &cache->tags[way][set];
    attempt->old_tag = *attempt->tag;
  }
  memcpy(line, p - (a & 15), 16);
  cache->tags[way][set] = (a & 0x1ffffc00u) | 4;
  touch(cache, set, way);
  return line + (a & 15);
}

sh2_stop sat_array(sat_chip *c, uint32_t a, unsigned w, int write, uint32_t *v) {
  sat_cache *cache = &c->io.cache;
  unsigned set = (a >> 4) & 63;
  if (a == 0xfffffe92u && w == 1) {
    if (write) {
      if (*v & 0x20)
        return SH2_UNSUPPORTED;
      if (*v & 16)
        sat_purge(c);
      if (*v & 1)
        c->line_enabled = c->line_valid = 0;
      cache->ccr = *v & 0xcf;
    } else
      *v = cache->ccr;
  } else if (a >> 29 == 2) {
    // Any access drops the line. A load finds nothing there, and the bus floats (Mednafen
    // reference, not hardware-qualified): a title reads past the end of a table of pointers.
    for (unsigned i = 0; i < 4; i++)
      if ((cache->tags[i][set] & ~4u) == (a & 0x1ffffc00u))
        cache->tags[i][set] &= ~4u;
    if (!write)
      *v = sh2_mask(w);
  } else if (a >> 29 == 3 && w == 4) {
    uint32_t *tag = &cache->tags[cache->ccr >> 6][set];
    if (write) {
      if (*v & 0x3f0)
        return SH2_UNSUPPORTED;
      *tag = a & 0x1ffffc04u;
      cache->lru[set] = 0;
    } else
      *v = *tag | ((unsigned)cache->lru[set] << 4);
  } else if (a >> 29 == 4) {
    // Area 100 is reserved. An access there reaches the data array like area 110
    // (Mednafen reference, not hardware-qualified). A title indexes a table with
    // the divider's saturated quotient of a zero vector and discards the value;
    // another clears a flag of a table with a left-over pointer as its index.
    if (write)
      sat_write_be(cache->bytes + (a & 4095), w, *v);
    else
      *v = sat_read_be(cache->bytes + (a & 4095), w);
  } else if (a - 0xc0000000u < 4096) {
    uint8_t *p = cache->bytes + (a & 4095);
    if (write)
      sat_write_be(p, w, *v);
    else
      *v = sat_read_be(p, w);
  } else
    return SH2_BUS_ERROR;
  return SH2_OK;
}
