#ifndef SEGARECOMP_STATE_PACK_H
#define SEGARECOMP_STATE_PACK_H
// What the save states of a machine kept as its own structures share (ADR 0393, 0425): a checksum,
// a quick packing, and little-endian numbers.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline uint64_t state_mix(const uint8_t *p, size_t n) {
  uint64_t h = 0x9e3779b97f4a7c15u ^ n;
  for (; n >= 8; p += 8, n -= 8) {
    uint64_t w;
    memcpy(&w, p, 8);
    h = (h ^ w) * 0xff51afd7ed558ccdu;
    h ^= h >> 32;
  }
  for (; n; ++p, --n)
    h = (h ^ *p) * 0xff51afd7ed558ccdu;
  return h ^ h >> 29;
}

// Packing: a byte with the number of literals (high half) and of repeated bytes less four (low
// half), 15 continuing in further bytes, then the literals and a 16-bit distance back. The last run
// has no repeat. Quick rather than small: it runs twice a second during play.
static inline uint8_t *state_length(uint8_t *out, size_t n) {
  for (; n >= 255; n -= 255)
    *out++ = 255;
  *out++ = (uint8_t)n;
  return out;
}

static inline uint32_t state_four(const uint8_t *p) {
  uint32_t w;
  memcpy(&w, p, 4);
  return w;
}

static inline size_t state_bound(size_t n) { return n + n / 255 + 32; }

static inline uint8_t *state_pack(const uint8_t *in, size_t size, uint8_t *out, uint32_t table[4096]) {
  const uint8_t *p = in, *from = in, *end = in + size, *last = size > 16 ? end - 16 : in;
  memset(table, 0, 4096 * sizeof *table);
  unsigned misses = 0;
  while (p < last) {
    const uint32_t slot = state_four(p) * 2654435761u >> 20;
    const uint8_t *seen = in + table[slot];
    table[slot] = (uint32_t)(p - in);
    if (seen >= p || p - seen > 65535 || state_four(seen) != state_four(p)) {
      p += 1 + (misses++ >> 5); // give up quickly on what does not repeat
      continue;
    }
    misses = 0;
    const uint8_t *q = p + 4, *s = seen + 4;
    while (q < last) {
      uint64_t a, b;
      memcpy(&a, q, 8), memcpy(&b, s, 8);
      if (a != b)
        break;
      q += 8, s += 8;
    }
    while (q < end && *q == *s)
      ++q, ++s;
    const size_t literals = (size_t)(p - from), repeat = (size_t)(q - p) - 4;
    uint8_t *token = out++;
    *token = (uint8_t)((literals < 15 ? literals : 15) << 4 | (repeat < 15 ? repeat : 15));
    if (literals >= 15)
      out = state_length(out, literals - 15);
    memcpy(out, from, literals);
    out += literals;
    *out++ = (uint8_t)(p - seen);
    *out++ = (uint8_t)((p - seen) >> 8);
    if (repeat >= 15)
      out = state_length(out, repeat - 15);
    p = from = q;
  }
  const size_t literals = (size_t)(end - from);
  *out++ = (uint8_t)((literals < 15 ? literals : 15) << 4);
  if (literals >= 15)
    out = state_length(out, literals - 15);
  memcpy(out, from, literals);
  return out + literals;
}

static inline int state_more(const uint8_t **in, const uint8_t *end, size_t *n) {
  uint8_t byte;
  do {
    if (*in == end)
      return 0;
    *n += byte = *(*in)++;
  } while (byte == 255);
  return 1;
}

// Exactly `size` bytes, or 0. Moves `*in` past what it used.
static inline int state_unpack(const uint8_t **in, const uint8_t *end, uint8_t *out, size_t size) {
  size_t at = 0;
  for (;;) {
    if (*in == end)
      return 0;
    const uint8_t token = *(*in)++;
    size_t n = token >> 4;
    if ((n == 15 && !state_more(in, end, &n)) || n > (size_t)(end - *in) || n > size - at)
      return 0;
    memcpy(out + at, *in, n);
    *in += n;
    at += n;
    if (at == size)
      return 1;
    if (end - *in < 2)
      return 0;
    const size_t back = (*in)[0] | (size_t)(*in)[1] << 8;
    *in += 2;
    n = token & 15;
    if ((n == 15 && !state_more(in, end, &n)) || (n += 4) > size - at || !back || back > at)
      return 0;
    for (; n; --n, ++at)
      out[at] = out[at - back];
  }
}

static inline void state_put(uint8_t *p, uint64_t value, unsigned bytes) {
  for (unsigned i = 0; i < bytes; ++i)
    p[i] = (uint8_t)(value >> (8 * i));
}
static inline uint64_t state_get(const uint8_t *p, unsigned bytes) {
  uint64_t value = 0;
  for (unsigned i = 0; i < bytes; ++i)
    value |= (uint64_t)p[i] << (8 * i);
  return value;
}
#endif
