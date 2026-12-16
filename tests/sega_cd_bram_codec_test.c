/* SEG-154 slice 4 (ADR 0366 section 2.10): the backup RAM on-media format codec (platforms/sega-cd/runtime/scd_native_bram.c).
 *
 * The five test vectors are the public-format research vectors (computed from the documented format math and cross-checked byte-for-byte against
 * the MIT `buram` tool): a formatted-empty 8 KiB footer, two protected data blocks, a directory block with one protected entry and one with two
 * plain entries. Then: encode/decode round trips, correction of any single corrupted symbol (one raw byte) in every position, detection of an
 * uncorrectable block, the repeat-code majority, and the image operations (append, find, delete with compaction, counters, admission). */
#include <stdio.h>
#include <string.h>

#include "scd_native_bram.h"

static int failures;

static void check(int ok, const char *label) {
  printf("%s %s\n", ok ? "ok   " : "FAIL ", label);
  if (!ok) ++failures;
}

static void hex(const char *s, uint8_t *out, size_t n) {
  size_t i;
  for (i = 0; i < n; ++i) {
    unsigned v = 0U;
    (void)sscanf(s + 2U * i, "%2x", &v);
    out[i] = (uint8_t)v;
  }
}

static const char tv1_footer[] =
    "5f5f5f5f5f5f5f5f5f5f5f0000000040007d007d007d007d0000000000000000534547415f43445f524f4d000100000052414d5f4341525452494447455f5f5f";
static const char tv2_raw[] =
    "d2bef0030041210f0603531b05c381270a82b1330c41e13f1205114b12c54255178472601847a36f1d06d17b1dc9d20066d111ca952d711d9c8b90a67ed25309";
static const char tv3_raw[] =
    "0000000000000000030303000003030300000000000000000303030000030000000303000000030300030300003cffff440909000000000078f6f60000000303";
static const char tv4_raw[] =
    "f69f900000000003030003030300000000030000030303035511554d551265274d11557e5cd4ffff030312030341991b87c96ae8d26f60e7224e0c72f6744ba3";
static const char tv5_raw[] =
    "116c174d4753363c4e93477e5fd4f57e5cc30000008203095512554d561166274d11567d5fd7f303030312000378e73ab488f924b15a4de15fc64b9cc6ee2dc5";

static void entry_bytes(uint8_t *at, const char *name, uint8_t mode, uint16_t start, uint16_t size) {
  memcpy(at, name, 11);
  at[11] = mode;
  at[12] = (uint8_t)(start >> 8);
  at[13] = (uint8_t)start;
  at[14] = (uint8_t)(size >> 8);
  at[15] = (uint8_t)size;
}

static int block_vector(const uint8_t payload[32], const char *want_hex, const char *label) {
  uint8_t raw[64], want[64], back[32];
  int ok;
  scd_bram_encode(payload, raw);
  hex(want_hex, want, 64);
  ok = memcmp(raw, want, 64) == 0;
  check(ok, label);
  check(scd_bram_decode(want, back) == SCD_BRAM_CLEAN && memcmp(back, payload, 32) == 0, "  ... and the vector decodes clean to its payload");
  return ok;
}

/* One raw byte corrupted with any of the 255 non-zero patterns (a single-bit error is one RS8 symbol; a whole-byte error is one RS6 symbol plus
 * the parity bits) must decode to the payload and report the correction. */
static void single_errors(const uint8_t payload[32], const char *label) {
  uint8_t raw[64], bad[64], back[32];
  uint32_t i, ok = 1U, corrected = 1U;
  uint32_t p;
  scd_bram_encode(payload, raw);
  for (i = 0; i < 64U; ++i)
    for (p = 1; p < 256U; ++p) {
      int r;
      memcpy(bad, raw, 64);
      bad[i] ^= (uint8_t)p;
      r = scd_bram_decode(bad, back);
      if (r == SCD_BRAM_BAD || memcmp(back, payload, 32) != 0) ok = 0U;
      if (r != SCD_BRAM_CORRECTED) corrected = 0U;
    }
  check(ok != 0U, label);
  check(corrected != 0U, "  ... each reported as corrected");
}

int main(void) {
  uint8_t payload[32], raw[64], back[32], footer[64], want[64];
  uint32_t i;

  /* CRC check values */
  for (i = 0; i < 32U; ++i) payload[i] = (uint8_t)i;
  check(scd_bram_crc16(payload, 32) == 0xD2FFU, "CRC-16/XMODEM of 00..1F is $D2FF");
  memset(payload, 0, 32);
  check(scd_bram_crc16(payload, 32) == 0x0000U, "CRC-16/XMODEM of 32 zero bytes is 0");

  /* TV1: the formatted-empty footer of the 8 KiB medium */
  scd_bram_format_footer(footer, 128U);
  hex(tv1_footer, want, 64);
  check(memcmp(footer, want, 64) == 0, "TV1: BRMFORMAT footer of 8 KiB (free 125, no file) is byte-exact");
  check(scd_bram_classify(footer) == SCD_BRAM_FORMATTED, "TV1 footer is classified formatted");

  /* TV2/TV3: protected data blocks */
  for (i = 0; i < 32U; ++i) payload[i] = (uint8_t)i;
  (void)block_vector(payload, tv2_raw, "TV2: protected block 00..1F is byte-exact");
  memset(payload, 0, 32);
  (void)block_vector(payload, tv3_raw, "TV3: protected zero block is byte-exact");

  /* TV4: a directory block with entry 0 only (decoded bytes 16..31) */
  memset(payload, 0, 32);
  entry_bytes(payload + 16, "TESTFILE___", 0xFF, 1, 1);
  (void)block_vector(payload, tv4_raw, "TV4: directory block with one protected entry is byte-exact");
  /* TV5: entries 0 and 1 (entry 1 in decoded bytes 0..15) */
  entry_bytes(payload, "SECOND_____", 0x00, 2, 2);
  entry_bytes(payload + 16, "TESTFILE___", 0x00, 1, 1);
  (void)block_vector(payload, tv5_raw, "TV5: directory block with two plain entries is byte-exact");

  /* round trips over varied payloads */
  {
    uint32_t seed = 12345U, t, ok = 1U;
    for (t = 0; t < 200U; ++t) {
      for (i = 0; i < 32U; ++i) {
        seed = seed * 1103515245U + 12345U;
        payload[i] = (uint8_t)(seed >> 16);
      }
      scd_bram_encode(payload, raw);
      if (scd_bram_decode(raw, back) != SCD_BRAM_CLEAN || memcmp(back, payload, 32) != 0) ok = 0U;
    }
    check(ok != 0U, "encode/decode round trip of 200 pseudo-random payloads");
  }

  /* single-error correction in every raw byte */
  for (i = 0; i < 32U; ++i) payload[i] = (uint8_t)i;
  single_errors(payload, "single corrupted raw byte at every position (all 255 patterns) is corrected (TV2 payload)");
  memset(payload, 0, 32);
  entry_bytes(payload + 16, "TESTFILE___", 0xFF, 1, 1);
  single_errors(payload, "single corrupted raw byte at every position (all 255 patterns) is corrected (TV4 directory payload)");

  /* whole-byte errors in three bytes of the same RS6 codeword (raw bytes 0, 9, 18 = codeword 0's c0..c2) exceed the code: the CRC rejects it */
  {
    uint8_t bad[64];
    for (i = 0; i < 32U; ++i) payload[i] = (uint8_t)i;
    scd_bram_encode(payload, raw);
    memcpy(bad, raw, 64);
    bad[0] ^= 0xFC;
    bad[9] ^= 0xA8;
    bad[18] ^= 0x54;
    check(scd_bram_decode(bad, back) == SCD_BRAM_BAD, "a three-symbol error in one RS6 codeword is reported uncorrectable");
    memset(bad, 0xA5, 64);
    check(scd_bram_decode(bad, back) == SCD_BRAM_BAD, "a garbage block is uncorrectable");
  }

  /* repeat code: >= 3 of 4 */
  {
    uint8_t s[8] = {0, 5, 0, 5, 0, 5, 0, 5};
    check(scd_bram_repeat_get(s) == 5, "repeat code 4/4");
    s[0] = 1;
    check(scd_bram_repeat_get(s) == 5, "repeat code 3/4 (slot 0 differs)");
    s[0] = 0;
    s[7] = 9;
    check(scd_bram_repeat_get(s) == 5, "repeat code 3/4 (slot 3 differs)");
    s[5] = 7;
    check(scd_bram_repeat_get(s) == -1, "repeat code 2/4 is invalid (-1)");
  }

  /* image operations on the 8 KiB medium */
  {
    static uint8_t media[8192], dirty[128];
    ScdBramImage img = {media, dirty, 128U};
    ScdBramEntry e;
    uint32_t fr = 0U, fi = 0U, k = 0U;
    int32_t replace = 0;
    uint8_t plain[64];
    static const uint8_t first[11] = {'T', 'E', 'S', 'T', 'F', 'I', 'L', 'E', '_', '_', '_'};
    static const uint8_t second[11] = {'S', 'E', 'C', 'O', 'N', 'D', '_', '_', '_', '_', '_'};
    memset(media, 0, sizeof media);
    check(scd_bram_counters(&img, &fr, &fi) == SCD_BRAM_CORRUPT, "zero image: not formatted");
    scd_bram_format_footer(media + 8192 - 64, 128U);
    check(scd_bram_counters(&img, &fr, &fi) == SCD_BRAM_OK && fr == 125U && fi == 0U, "formatted: free 125, 0 files");
    /* TV5 placement: plain file of 1 block at block 1, then a 2-block file at blocks 2..3 */
    check(scd_bram_admit(&img, first, 1U, &replace) == SCD_BRAM_OK && replace == -1 && scd_bram_append_start(&img) == 1U, "admit 1 block at block 1");
    memset(plain, 0x11, 64);
    scd_bram_store(&img, 1U, SCD_BRAM_MODE_PLAIN, plain);
    check(scd_bram_append(&img, first, SCD_BRAM_MODE_PLAIN, 1U) == SCD_BRAM_OK, "append TESTFILE___");
    check(scd_bram_counters(&img, &fr, &fi) == SCD_BRAM_OK && fr == 124U && fi == 1U, "free 124 after one 1-block file");
    check(scd_bram_append_start(&img) == 2U, "next file at block 2");
    memset(plain, 0x22, 64);
    scd_bram_store(&img, 2U, SCD_BRAM_MODE_PLAIN, plain);
    scd_bram_store(&img, 3U, SCD_BRAM_MODE_PLAIN, plain);
    check(scd_bram_append(&img, second, SCD_BRAM_MODE_PLAIN, 2U) == SCD_BRAM_OK, "append SECOND_____");
    check(scd_bram_counters(&img, &fr, &fi) == SCD_BRAM_OK && fr == 121U && fi == 2U, "free 121 = 125 - 1 (odd count) - 3");
    hex(tv5_raw, want, 64);
    check(memcmp(media + 0x1F80, want, 64) == 0, "the directory block equals TV5 byte-exact");
    check(dirty[126] && dirty[127] && dirty[1] && dirty[2] && dirty[3], "changed blocks are marked dirty");
    check(scd_bram_find(&img, second, &k, &e) == SCD_BRAM_OK && k == 1U && e.start == 2U && e.size == 2U && e.mode == 0U, "find SECOND_____");
    memset(dirty, 0, sizeof dirty);
    check(scd_bram_delete(&img, 0U) == SCD_BRAM_OK, "delete TESTFILE___");
    check(scd_bram_counters(&img, &fr, &fi) == SCD_BRAM_OK && fr == 123U && fi == 1U, "free 123 after the delete");
    check(scd_bram_find(&img, second, &k, &e) == SCD_BRAM_OK && k == 0U && e.start == 1U && e.size == 2U, "compaction: SECOND_____ moved to slot 0, block 1");
    check(media[64] == 0x22 && media[64 * 3 - 1] == 0x22, "compaction: its data moved down to blocks 1..2");
    check(scd_bram_find(&img, first, &k, &e) == SCD_BRAM_NOT_FOUND, "TESTFILE___ is gone");
    /* overwrite credit and admission limits */
    check(scd_bram_admit(&img, second, 123U, &replace) == SCD_BRAM_OK && replace == 0, "same name: the old size is credited (123 + 2 - ... fits)");
    check(scd_bram_admit(&img, first, 123U, &replace) == SCD_BRAM_NO_ROOM, "a new 123-block file with 1 file present needs the next directory block: no room");
    check(scd_bram_admit(&img, first, 122U, &replace) == SCD_BRAM_OK, "a new 122-block file fits exactly (free reaches 0)");
    check(scd_bram_admit(&img, first, 0U, &replace) == SCD_BRAM_NO_ROOM, "a zero-block file is never admitted");
    /* correctly encoded metadata that contradicts itself: readable, never written to */
    {
      static uint8_t saved[8192], before[8192];
      static const uint32_t wrong_free[] = {0U, 1U, 122U, 124U, 125U}; /* one 2-block file: 123 is right */
      uint8_t dir[32];
      memcpy(saved, media, sizeof saved);
      check(scd_bram_reconcile(&img) == SCD_BRAM_OK, "a medium this codec wrote reconciles");
      for (i = 0; i < sizeof wrong_free / sizeof wrong_free[0]; ++i) {
        scd_bram_repeat_put(media + 8192 - 64 + 0x10, wrong_free[i]);
        memcpy(before, media, sizeof before);
        memset(dirty, 0, sizeof dirty);
        check(scd_bram_counters(&img, &fr, &fi) == SCD_BRAM_OK && fr == wrong_free[i] && scd_bram_check(&img) == SCD_BRAM_OK && scd_bram_find(&img, second, &k, &e) == SCD_BRAM_OK,
              "a wrong but valid free counter: the file can still be found and read");
        check(scd_bram_reconcile(&img) == SCD_BRAM_CORRUPT && scd_bram_admit(&img, first, 1U, &replace) == SCD_BRAM_CORRUPT && scd_bram_admit(&img, second, 1U, &replace) == SCD_BRAM_CORRUPT &&
                  scd_bram_append(&img, first, SCD_BRAM_MODE_PLAIN, 1U) == SCD_BRAM_CORRUPT && scd_bram_delete(&img, 0U) == SCD_BRAM_CORRUPT && memcmp(before, media, sizeof before) == 0 && dirty[127] == 0U,
              "  ... and no write, overwrite or delete is made on it");
      }
      /* a file count that skips a file, with the matching free counter for neither */
      memcpy(media, saved, sizeof saved);
      scd_bram_repeat_put(media + 8192 - 64 + 0x18, 0U);
      check(scd_bram_counters(&img, &fr, &fi) == SCD_BRAM_OK && fi == 0U && scd_bram_reconcile(&img) == SCD_BRAM_CORRUPT && scd_bram_append(&img, first, SCD_BRAM_MODE_PLAIN, 1U) == SCD_BRAM_CORRUPT,
            "a file count below the directory's files contradicts the free counter: no append over the hidden file");
      /* two files of one name, a gap, an overlap, a file into the directory - each with the free counter its sizes imply */
      for (i = 0; i < 4U; ++i) {
        static const char *const names[4] = {"two files of one name", "a gap between two files", "two overlapping files", "a file that reaches the directory"};
        const uint32_t start[4] = {3U, 4U, 2U, 3U}, size[4] = {1U, 1U, 1U, 124U};
        memcpy(media, saved, sizeof saved);
        memset(dir, 0, sizeof dir);
        entry_bytes(dir + 16, "SECOND_____", 0x00, 1, 2);
        entry_bytes(dir, i == 0U ? "SECOND_____" : "THIRD______", 0x00, (uint16_t)start[i], (uint16_t)size[i]);
        scd_bram_encode(dir, media + 0x1F80);
        scd_bram_repeat_put(media + 8192 - 64 + 0x18, 2U);
        scd_bram_repeat_put(media + 8192 - 64 + 0x10, size[i] > 121U ? 0U : 128U - 2U - 2U - 2U - size[i]);
        check(scd_bram_reconcile(&img) == SCD_BRAM_CORRUPT && scd_bram_admit(&img, first, 1U, &replace) == SCD_BRAM_CORRUPT && scd_bram_delete(&img, 0U) == SCD_BRAM_CORRUPT, names[i]);
      }
      memcpy(media, saved, sizeof saved);
      memset(dirty, 0, sizeof dirty);
    }
    /* corrupt counters / directory are reported */
    media[8192 - 64 + 0x18] = 0x12;
    media[8192 - 64 + 0x1A] = 0x34;
    check(scd_bram_counters(&img, &fr, &fi) == SCD_BRAM_CORRUPT, "a 2-of-4 file count is invalid");
    media[8192 - 64 + 0x18] = 0x00;
    media[8192 - 64 + 0x1A] = 0x00;
    memset(media + 0x1F80, 0xA5, 64);
    check(scd_bram_find(&img, second, &k, &e) == SCD_BRAM_CORRUPT, "an uncorrectable directory block is reported corrupt");
  }

  printf("%d failure(s)\n", failures);
  return failures != 0;
}
