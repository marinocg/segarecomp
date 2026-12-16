/* SEG-154 slice 4 (ADR 0366 section 2.10): the backup RAM on-media format - pure functions over byte arrays (see scd_native_bram.h). */
#include "scd_native_bram.h"

#include <string.h>

/* ---- Galois fields ------------------------------------------------------------------------------------------------------ */

typedef struct ScdGf {
  uint8_t exp[512];
  uint8_t log[256];
  uint32_t n; /* 2^bits - 1 */
} ScdGf;

static void scd_gf_init(ScdGf *f, uint32_t poly, uint32_t bits) {
  uint32_t i, x = 1U;
  f->n = (1U << bits) - 1U;
  memset(f->log, 0, sizeof f->log);
  for (i = 0; i < f->n; ++i) {
    f->exp[i] = (uint8_t)x;
    f->log[x] = (uint8_t)i;
    x <<= 1;
    if ((x >> bits) != 0U) x ^= poly;
  }
  for (i = f->n; i < 2U * f->n; ++i) f->exp[i] = f->exp[i - f->n];
}

/* c * alpha^g */
static uint32_t scd_gf_mul(const ScdGf *f, uint32_t c, uint32_t g) { return c == 0U ? 0U : f->exp[(f->log[c] + g % f->n) % f->n]; }

/* Two parity symbols of a shortened RS codeword: c6 = XOR c_i alpha^g[i], c7 = XOR c_i alpha^g[i+6] (i = 0..5). */
static void scd_rs_parity(const ScdGf *f, const uint8_t g[12], uint8_t c[8]) {
  uint32_t i, p6 = 0U, p7 = 0U;
  for (i = 0; i < 6U; ++i) {
    p6 ^= scd_gf_mul(f, c[i], g[i]);
    p7 ^= scd_gf_mul(f, c[i], g[i + 6U]);
  }
  c[6] = (uint8_t)p6;
  c[7] = (uint8_t)p7;
}

/* Single-symbol correction: S0 = XOR c_i, S1 = XOR c_i alpha^(7-i). Returns 0 clean, 1 corrected, -1 uncorrectable. */
static int scd_rs_correct(const ScdGf *f, uint8_t c[8]) {
  uint32_t i, s0 = 0U, s1 = 0U, p;
  for (i = 0; i < 8U; ++i) {
    s0 ^= c[i];
    s1 ^= scd_gf_mul(f, c[i], 7U - i);
  }
  if (s0 == 0U && s1 == 0U) return 0;
  if (s0 == 0U || s1 == 0U) return -1;
  p = (f->log[s1] + f->n - f->log[s0]) % f->n;
  if (p >= 8U) return -1;
  c[7U - p] ^= (uint8_t)s0;
  return 1;
}

static const uint8_t scd_g6[12] = {20, 58, 56, 18, 26, 6, 59, 57, 19, 27, 7, 1};
static const uint8_t scd_g8[12] = {87, 166, 113, 75, 198, 25, 167, 114, 76, 199, 26, 1};
static const uint8_t scd_l6[8] = {0x2D, 0x2E, 0x2F, 0x08, 0x11, 0x1A, 0x23, 0x2C};

/* raw positions of the 8 symbols of RS6 codeword b */
static void scd_rs6_positions(uint32_t b, uint32_t pos[8]) {
  uint32_t i;
  for (i = 0; i < 5U; ++i) pos[i] = b + 9U * i;
  pos[5] = scd_l6[b];
  pos[6] = 0x30U + b;
  pos[7] = 0x38U + b;
}

/* RS8 column b: symbol j holds bit plane (7 - j) of rows raw[b + 8r], row 0 as the most significant bit. */
static void scd_rs8_get(const uint8_t raw[64], uint32_t b, uint8_t c[8]) {
  uint32_t j, r;
  for (j = 0; j < 8U; ++j) {
    uint32_t s = 0U;
    for (r = 0; r < 8U; ++r) s |= (uint32_t)((raw[b + 8U * r] >> (7U - j)) & 1U) << (7U - r);
    c[j] = (uint8_t)s;
  }
}

static void scd_rs8_put(uint8_t raw[64], uint32_t b, const uint8_t c[8], uint32_t first_symbol) {
  uint32_t j, r;
  for (j = first_symbol; j < 8U; ++j)
    for (r = 0; r < 8U; ++r) {
      const uint32_t bit = (uint32_t)((c[j] >> (7U - r)) & 1U);
      raw[b + 8U * r] = (uint8_t)((raw[b + 8U * r] & ~(1U << (7U - j))) | (bit << (7U - j)));
    }
}

uint16_t scd_bram_crc16(const uint8_t *data, size_t length) {
  uint32_t c = 0U;
  size_t i;
  int k;
  for (i = 0; i < length; ++i) {
    c ^= (uint32_t)data[i] << 8;
    for (k = 0; k < 8; ++k) c = (c & 0x8000U) != 0U ? ((c << 1) ^ 0x1021U) & 0xFFFFU : (c << 1) & 0xFFFFU;
  }
  return (uint16_t)c;
}

void scd_bram_encode(const uint8_t payload[SCD_BRAM_PROTECTED_PAYLOAD], uint8_t raw[SCD_BRAM_BLOCK]) {
  ScdGf f6, f8;
  uint8_t frame[36], c[8];
  uint32_t k, b, i, pos[8];
  const uint16_t crc = scd_bram_crc16(payload, SCD_BRAM_PROTECTED_PAYLOAD);
  scd_gf_init(&f6, 0x43U, 6U);
  scd_gf_init(&f8, 0x11DU, 8U);
  frame[0] = (uint8_t)(crc >> 8);
  frame[1] = (uint8_t)crc;
  memcpy(frame + 2, payload, SCD_BRAM_PROTECTED_PAYLOAD);
  frame[34] = (uint8_t)~frame[0];
  frame[35] = (uint8_t)~frame[1];
  memset(raw, 0, SCD_BRAM_BLOCK);
  for (k = 0; k < 48U; ++k) { /* 288 bits MSB first -> 48 six-bit symbols, each in the top 6 bits of a raw byte */
    uint32_t s = 0U;
    for (i = 0; i < 6U; ++i) {
      const uint32_t bit = 6U * k + i;
      s = (s << 1) | ((frame[bit / 8U] >> (7U - bit % 8U)) & 1U);
    }
    raw[k] = (uint8_t)(s << 2);
  }
  for (b = 0; b < 8U; ++b) {
    scd_rs6_positions(b, pos);
    for (i = 0; i < 8U; ++i) c[i] = (uint8_t)(raw[pos[i]] >> 2);
    scd_rs_parity(&f6, scd_g6, c);
    raw[pos[6]] = (uint8_t)(c[6] << 2);
    raw[pos[7]] = (uint8_t)(c[7] << 2);
  }
  for (b = 0; b < 8U; ++b) {
    scd_rs8_get(raw, b, c);
    scd_rs_parity(&f8, scd_g8, c);
    scd_rs8_put(raw, b, c, 6U);
  }
}

/* Product-code decoding: RS8 per bit-plane column corrects bit errors, RS6 per interleaved codeword corrects a whole-byte (symbol) error; a
 * codeword that is not correctable at one stage is left for the other, and the frame's CRC (either copy) is the final verdict. Any single corrupted
 * raw byte is corrected. */
int scd_bram_decode(const uint8_t raw_in[SCD_BRAM_BLOCK], uint8_t payload[SCD_BRAM_PROTECTED_PAYLOAD]) {
  ScdGf f6, f8;
  uint8_t raw[SCD_BRAM_BLOCK], frame[36], c[8];
  uint32_t b, i, k, pos[8];
  uint16_t crc;
  int corrected = 0, r;
  scd_gf_init(&f6, 0x43U, 6U);
  scd_gf_init(&f8, 0x11DU, 8U);
  memcpy(raw, raw_in, SCD_BRAM_BLOCK);
  for (b = 0; b < 8U; ++b) {
    scd_rs8_get(raw, b, c);
    r = scd_rs_correct(&f8, c);
    if (r != 0) corrected = 1;
    if (r > 0) scd_rs8_put(raw, b, c, 0U); /* an uncorrectable column (a whole-byte error) is left to the RS6 stage */
  }
  for (b = 0; b < 8U; ++b) {
    scd_rs6_positions(b, pos);
    for (i = 0; i < 8U; ++i) c[i] = (uint8_t)(raw[pos[i]] >> 2);
    r = scd_rs_correct(&f6, c);
    if (r != 0) corrected = 1;
    if (r > 0)
      for (i = 0; i < 8U; ++i) raw[pos[i]] = (uint8_t)(c[i] << 2);
  }
  memset(frame, 0, sizeof frame);
  for (k = 0; k < 48U; ++k)
    for (i = 0; i < 6U; ++i) {
      const uint32_t bit = 6U * k + i;
      if (((raw[k] >> (7U - i)) & 1U) != 0U) frame[bit / 8U] = (uint8_t)(frame[bit / 8U] | (0x80U >> (bit % 8U)));
    }
  memcpy(payload, frame + 2, SCD_BRAM_PROTECTED_PAYLOAD);
  crc = scd_bram_crc16(payload, SCD_BRAM_PROTECTED_PAYLOAD);
  if (crc != (uint16_t)((frame[0] << 8) | frame[1]) && crc != (uint16_t)~((frame[34] << 8) | frame[35])) return SCD_BRAM_BAD;
  return corrected ? SCD_BRAM_CORRECTED : SCD_BRAM_CLEAN;
}

/* ---- footer --------------------------------------------------------------------------------------------------------------- */

#define SCD_BRAM_FREE_SLOTS 0x10U
#define SCD_BRAM_FILE_SLOTS 0x18U

static const uint8_t scd_bram_footer_id[32] = {'S', 'E', 'G', 'A', '_', 'C', 'D', '_', 'R', 'O', 'M', 0x00, 0x01, 0x00, 0x00, 0x00,
                                               'R', 'A', 'M', '_', 'C', 'A', 'R', 'T', 'R', 'I', 'D', 'G', 'E', '_', '_', '_'};

int32_t scd_bram_repeat_get(const uint8_t slots[8]) {
  uint32_t i, j;
  for (i = 0; i < 2U; ++i) { /* a value in >= 3 of 4 slots is in slot 0 or slot 1 */
    const uint32_t v = ((uint32_t)slots[2U * i] << 8) | slots[2U * i + 1U];
    uint32_t same = 0U;
    for (j = 0; j < 4U; ++j) same += (((uint32_t)slots[2U * j] << 8) | slots[2U * j + 1U]) == v;
    if (same >= 3U) return (int32_t)v;
  }
  return -1;
}

void scd_bram_repeat_put(uint8_t slots[8], uint32_t value) {
  uint32_t j;
  for (j = 0; j < 4U; ++j) {
    slots[2U * j] = (uint8_t)(value >> 8);
    slots[2U * j + 1U] = (uint8_t)value;
  }
}

void scd_bram_format_footer(uint8_t footer[SCD_BRAM_BLOCK], uint32_t blocks) {
  static const uint8_t unknown_a[5] = {0x00, 0x00, 0x00, 0x00, 0x40};
  memset(footer, 0, SCD_BRAM_BLOCK);
  memset(footer, '_', SCD_BRAM_NAME);
  memcpy(footer + 0x0BU, unknown_a, sizeof unknown_a);
  scd_bram_repeat_put(footer + SCD_BRAM_FREE_SLOTS, blocks >= 3U ? blocks - 3U : 0U);
  scd_bram_repeat_put(footer + SCD_BRAM_FILE_SLOTS, 0U);
  memcpy(footer + 0x20U, scd_bram_footer_id, sizeof scd_bram_footer_id);
}

int scd_bram_classify(const uint8_t footer[SCD_BRAM_BLOCK]) {
  if (memcmp(footer + 0x20U, scd_bram_footer_id, sizeof scd_bram_footer_id) == 0) return SCD_BRAM_FORMATTED;
  if (memcmp(footer + 0x20U, scd_bram_footer_id, SCD_BRAM_NAME) == 0) return SCD_BRAM_OTHER_FORMAT;
  return SCD_BRAM_UNFORMATTED;
}

/* ---- image ---------------------------------------------------------------------------------------------------------------- */

static uint8_t *scd_bram_footer(const ScdBramImage *img) { return img->bytes + SCD_BRAM_BLOCK * (img->blocks - 1U); }

/* raw block of directory slot k, and the decoded offset of its 16 bytes */
static uint32_t scd_bram_dir_block(const ScdBramImage *img, uint32_t k) { return img->blocks - 2U - k / 2U; }
static uint32_t scd_bram_dir_offset(uint32_t k) { return (k & 1U) != 0U ? 0U : SCD_BRAM_ENTRY; }

static int scd_bram_image_ok(const ScdBramImage *img) {
  return img != NULL && img->bytes != NULL && img->dirty != NULL && img->blocks >= 4U && img->blocks <= SCD_BRAM_MAX_BLOCKS;
}

int scd_bram_counters(const ScdBramImage *img, uint32_t *free_blocks, uint32_t *files) {
  const uint8_t *footer;
  int32_t fr, fi;
  if (!scd_bram_image_ok(img)) return SCD_BRAM_CORRUPT;
  footer = scd_bram_footer(img);
  if (scd_bram_classify(footer) != SCD_BRAM_FORMATTED) return SCD_BRAM_CORRUPT;
  fr = scd_bram_repeat_get(footer + SCD_BRAM_FREE_SLOTS);
  fi = scd_bram_repeat_get(footer + SCD_BRAM_FILE_SLOTS);
  if (fr < 0 || fi < 0 || (uint32_t)fr > img->blocks - 3U) return SCD_BRAM_CORRUPT;
  /* the directory blocks of `fi` entries must stay above block 0 */
  if (fi > 0 && (uint32_t)(fi - 1) / 2U > img->blocks - 3U) return SCD_BRAM_CORRUPT;
  *free_blocks = (uint32_t)fr;
  *files = (uint32_t)fi;
  return SCD_BRAM_OK;
}

/* Lowest raw block the directory of `files` entries occupies (or reserves, for files == 0). */
static uint32_t scd_bram_dir_low(const ScdBramImage *img, uint32_t files) { return img->blocks - 2U - (files == 0U ? 0U : (files - 1U) / 2U); }

static int scd_bram_entry_raw(const ScdBramImage *img, uint32_t files, uint32_t k, ScdBramEntry *e) {
  uint8_t payload[SCD_BRAM_PROTECTED_PAYLOAD];
  const uint8_t *at;
  if (k >= files) return SCD_BRAM_CORRUPT;
  if (scd_bram_decode(img->bytes + SCD_BRAM_BLOCK * scd_bram_dir_block(img, k), payload) == SCD_BRAM_BAD) return SCD_BRAM_CORRUPT;
  at = payload + scd_bram_dir_offset(k);
  memcpy(e->name, at, SCD_BRAM_NAME);
  e->mode = at[11];
  e->start = ((uint32_t)at[12] << 8) | at[13];
  e->size = ((uint32_t)at[14] << 8) | at[15];
  /* the data area is [1, lowest directory block) */
  if ((e->mode != SCD_BRAM_MODE_PLAIN && e->mode != SCD_BRAM_MODE_PROTECTED) || e->start < 1U || e->size == 0U ||
      e->start + e->size > scd_bram_dir_low(img, files))
    return SCD_BRAM_CORRUPT;
  return SCD_BRAM_OK;
}

int scd_bram_entry(const ScdBramImage *img, uint32_t k, ScdBramEntry *e) {
  uint32_t fr = 0U, fi = 0U;
  if (scd_bram_counters(img, &fr, &fi) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
  return scd_bram_entry_raw(img, fi, k, e);
}

/* Every entry valid and the data contiguous from block 1 in directory order (the allocation rule every writer of the format follows; compaction
 * on delete relies on it). */
int scd_bram_check(const ScdBramImage *img) {
  uint32_t fr = 0U, fi = 0U, k, next = 1U;
  ScdBramEntry e;
  if (scd_bram_counters(img, &fr, &fi) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
  for (k = 0; k < fi; ++k) {
    if (scd_bram_entry_raw(img, fi, k, &e) != SCD_BRAM_OK || e.start != next) return SCD_BRAM_CORRUPT;
    next = e.start + e.size;
  }
  return SCD_BRAM_OK;
}

int scd_bram_reconcile(const ScdBramImage *img) {
  uint32_t fr = 0U, fi = 0U, k, j, used = 0U;
  ScdBramEntry e, other;
  if (scd_bram_check(img) != SCD_BRAM_OK || scd_bram_counters(img, &fr, &fi) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
  for (k = 0; k < fi; ++k) {
    if (scd_bram_entry_raw(img, fi, k, &e) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
    used += e.size;
    for (j = 0; j < k; ++j)
      if (scd_bram_entry_raw(img, fi, j, &other) != SCD_BRAM_OK || memcmp(e.name, other.name, SCD_BRAM_NAME) == 0) return SCD_BRAM_CORRUPT;
  }
  /* 2 = the reserved block 0 and the footer; files / 2 + 1 = the directory blocks, the one the next file needs included */
  if ((uint64_t)fr + used + 2U + fi / 2U + 1U != img->blocks) return SCD_BRAM_CORRUPT;
  return SCD_BRAM_OK;
}

int scd_bram_find(const ScdBramImage *img, const uint8_t name[SCD_BRAM_NAME], uint32_t *k, ScdBramEntry *e) {
  uint32_t fr = 0U, fi = 0U, i;
  if (scd_bram_check(img) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
  (void)scd_bram_counters(img, &fr, &fi);
  for (i = 0; i < fi; ++i) {
    if (scd_bram_entry_raw(img, fi, i, e) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
    if (memcmp(e->name, name, SCD_BRAM_NAME) == 0) {
      *k = i;
      return SCD_BRAM_OK;
    }
  }
  return SCD_BRAM_NOT_FOUND;
}

static void scd_bram_mark(ScdBramImage *img, uint32_t block) { img->dirty[block] = 1U; }

static void scd_bram_put_counters(ScdBramImage *img, uint32_t free_blocks, uint32_t files) {
  scd_bram_repeat_put(scd_bram_footer(img) + SCD_BRAM_FREE_SLOTS, free_blocks);
  scd_bram_repeat_put(scd_bram_footer(img) + SCD_BRAM_FILE_SLOTS, files);
  scd_bram_mark(img, img->blocks - 1U);
}

static void scd_bram_entry_bytes(const ScdBramEntry *e, uint8_t out[SCD_BRAM_ENTRY]) {
  memcpy(out, e->name, SCD_BRAM_NAME);
  out[11] = e->mode;
  out[12] = (uint8_t)(e->start >> 8);
  out[13] = (uint8_t)e->start;
  out[14] = (uint8_t)(e->size >> 8);
  out[15] = (uint8_t)e->size;
}

/* Rewrite directory block `block` from scratch with entries[] (the directory of `files` entries): a slot at or beyond `files` is 16 zero bytes. */
static void scd_bram_dir_rewrite(ScdBramImage *img, uint32_t block, const ScdBramEntry *entries, uint32_t files) {
  uint8_t payload[SCD_BRAM_PROTECTED_PAYLOAD];
  const uint32_t even = 2U * (img->blocks - 2U - block);
  memset(payload, 0, sizeof payload);
  if (even < files) scd_bram_entry_bytes(&entries[even], payload + SCD_BRAM_ENTRY);
  if (even + 1U < files) scd_bram_entry_bytes(&entries[even + 1U], payload);
  scd_bram_encode(payload, img->bytes + SCD_BRAM_BLOCK * block);
  scd_bram_mark(img, block);
}

#define SCD_BRAM_MAX_FILES (2U * (SCD_BRAM_MAX_BLOCKS - 2U))

static int scd_bram_load_dir(const ScdBramImage *img, ScdBramEntry *entries, uint32_t *free_blocks, uint32_t *files) {
  uint32_t k;
  if (scd_bram_reconcile(img) != SCD_BRAM_OK || scd_bram_counters(img, free_blocks, files) != SCD_BRAM_OK || *files > SCD_BRAM_MAX_FILES)
    return SCD_BRAM_CORRUPT;
  for (k = 0; k < *files; ++k)
    if (scd_bram_entry_raw(img, *files, k, &entries[k]) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
  return SCD_BRAM_OK;
}

int scd_bram_delete(ScdBramImage *img, uint32_t k) {
  ScdBramEntry entries[SCD_BRAM_MAX_FILES];
  uint32_t fr = 0U, fi = 0U, i, b, gone;
  if (!scd_bram_image_ok(img) || scd_bram_load_dir(img, entries, &fr, &fi) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
  if (k >= fi) return SCD_BRAM_NOT_FOUND;
  gone = entries[k].size;
  for (i = k + 1U; i < fi; ++i) { /* later files' data moves down by the deleted size (raw block copy: valid for both modes) */
    for (b = 0; b < entries[i].size; ++b) {
      const uint32_t from = entries[i].start + b, to = from - gone;
      memmove(img->bytes + SCD_BRAM_BLOCK * to, img->bytes + SCD_BRAM_BLOCK * from, SCD_BRAM_BLOCK);
      scd_bram_mark(img, to);
    }
    entries[i].start -= gone;
    entries[i - 1U] = entries[i];
  }
  for (b = scd_bram_dir_block(img, k); b >= scd_bram_dir_low(img, fi); --b) {
    scd_bram_dir_rewrite(img, b, entries, fi - 1U);
    if (b == 0U) break;
  }
  fi -= 1U;
  if ((fi & 1U) != 0U) fr += 1U; /* the next pair's block is no longer needed */
  fr += gone;
  scd_bram_put_counters(img, fr > img->blocks - 3U ? img->blocks - 3U : fr, fi);
  return SCD_BRAM_OK;
}

int scd_bram_admit(const ScdBramImage *img, const uint8_t name[SCD_BRAM_NAME], uint32_t size, int32_t *replace) {
  ScdBramEntry e;
  uint32_t fr = 0U, fi = 0U, k = 0U, end;
  int found;
  *replace = -1;
  if (scd_bram_reconcile(img) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
  (void)scd_bram_counters(img, &fr, &fi);
  found = scd_bram_find(img, name, &k, &e);
  if (found == SCD_BRAM_CORRUPT) return SCD_BRAM_CORRUPT;
  if (found == SCD_BRAM_OK) { /* credited: deleted first */
    fi -= 1U;
    if ((fi & 1U) != 0U) fr += 1U;
    fr += e.size;
    *replace = (int32_t)k;
  }
  /* after the append: free - size - (an extra directory block when the count was odd) must stay >= 0 */
  if (size == 0U || (uint64_t)size + ((fi & 1U) != 0U ? 1U : 0U) > fr) return SCD_BRAM_NO_ROOM;
  /* and physically: the data end stays below the directory of fi + 1 entries */
  end = scd_bram_append_start(img);
  if (found == SCD_BRAM_OK) end -= e.size;
  if ((uint64_t)end + size > scd_bram_dir_low(img, fi + 1U)) return SCD_BRAM_NO_ROOM;
  return SCD_BRAM_OK;
}

uint32_t scd_bram_append_start(const ScdBramImage *img) {
  ScdBramEntry e;
  uint32_t fr = 0U, fi = 0U;
  if (scd_bram_counters(img, &fr, &fi) != SCD_BRAM_OK || fi == 0U || scd_bram_entry_raw(img, fi, fi - 1U, &e) != SCD_BRAM_OK) return 1U;
  return e.start + e.size;
}

int scd_bram_append(ScdBramImage *img, const uint8_t name[SCD_BRAM_NAME], uint32_t mode, uint32_t size) {
  ScdBramEntry entries[SCD_BRAM_MAX_FILES];
  uint32_t fr = 0U, fi = 0U;
  if (!scd_bram_image_ok(img) || scd_bram_load_dir(img, entries, &fr, &fi) != SCD_BRAM_OK) return SCD_BRAM_CORRUPT;
  if (fi >= SCD_BRAM_MAX_FILES || size == 0U || (uint64_t)size + ((fi & 1U) != 0U ? 1U : 0U) > fr) return SCD_BRAM_NO_ROOM;
  memcpy(entries[fi].name, name, SCD_BRAM_NAME);
  entries[fi].mode = (uint8_t)mode;
  entries[fi].start = fi == 0U ? 1U : entries[fi - 1U].start + entries[fi - 1U].size;
  entries[fi].size = size;
  if ((uint64_t)entries[fi].start + size > scd_bram_dir_low(img, fi + 1U)) return SCD_BRAM_NO_ROOM;
  scd_bram_dir_rewrite(img, scd_bram_dir_block(img, fi), entries, fi + 1U);
  if ((fi & 1U) != 0U) fr -= 1U;
  scd_bram_put_counters(img, fr - size, fi + 1U);
  return SCD_BRAM_OK;
}

int scd_bram_payload(const ScdBramImage *img, uint32_t block, uint32_t mode, uint8_t out[SCD_BRAM_BLOCK]) {
  if (!scd_bram_image_ok(img) || block >= img->blocks) return SCD_BRAM_BAD;
  if (mode == SCD_BRAM_MODE_PLAIN) {
    memcpy(out, img->bytes + SCD_BRAM_BLOCK * block, SCD_BRAM_BLOCK);
    return (int)SCD_BRAM_BLOCK;
  }
  if (scd_bram_decode(img->bytes + SCD_BRAM_BLOCK * block, out) == SCD_BRAM_BAD) return SCD_BRAM_BAD;
  return (int)SCD_BRAM_PROTECTED_PAYLOAD;
}

void scd_bram_store(ScdBramImage *img, uint32_t block, uint32_t mode, const uint8_t *payload) {
  if (!scd_bram_image_ok(img) || block >= img->blocks) return;
  if (mode == SCD_BRAM_MODE_PLAIN) memcpy(img->bytes + SCD_BRAM_BLOCK * block, payload, SCD_BRAM_BLOCK);
  else scd_bram_encode(payload, img->bytes + SCD_BRAM_BLOCK * block);
  scd_bram_mark(img, block);
}
