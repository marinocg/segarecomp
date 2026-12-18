#ifndef SEGARECOMP_RUNTIME_SEGA_CD_SCD_NATIVE_BRAM_H
#define SEGARECOMP_RUNTIME_SEGA_CD_SCD_NATIVE_BRAM_H

/* SEG-154 slice 4 (ADR 0366 section 2.10): the Sega CD backup RAM (BRAM) on-media format - pure C11 functions over byte arrays, no machine state.
 * The native backup RAM services (scd_native.c: _BURAM, the internal memory; _mburam, the cartridge) load the medium through the bus into a byte image, run these functions on it and write the
 * changed blocks back through the bus.
 *
 * Format (public sources only: the BIOS manual's backup RAM chapter, the technical bulletins, the MIT `buram` tool's format math):
 *   - 64-byte raw blocks; block 0 is reserved, the last block is the PLAIN footer (volume, free-block and file-count repeat codes, format id);
 *   - 16-byte directory entries {name[11], mode ($00 plain / $FF protected), start_block.w, size_blocks.w}, ALWAYS ECC-encoded, two per raw block,
 *     growing down from the footer: entry k lives in raw block (blocks - 2 - k / 2), decoded bytes 16..31 for an even k, 0..15 for an odd k;
 *   - file data contiguous from block 1 upward (plain: 64 bytes per block verbatim; protected: 32 payload bytes per block, ECC-encoded);
 *   - ECC: 36-byte frame {CRC-16/XMODEM of the 32 bytes, the 32 bytes, NOT CRC} -> 48 six-bit symbols -> 8 interleaved RS codewords over
 *     GF(2^6) (x^6+x+1) -> 8 bit-plane RS codewords over GF(2^8) (0x11D); single-symbol correction per codeword.
 * Every function is bounds-safe for any input bytes: a corrupt image is reported (SCD_BRAM_CORRUPT), never trusted. */

#include <stddef.h>
#include <stdint.h>

#define SCD_BRAM_BLOCK 64U                 /* raw bytes per block */
#define SCD_BRAM_PROTECTED_PAYLOAD 32U     /* payload bytes of an ECC-encoded block */
#define SCD_BRAM_ENTRY 16U                 /* decoded directory entry */
#define SCD_BRAM_NAME 11U
#define SCD_BRAM_MODE_PLAIN 0x00U
#define SCD_BRAM_MODE_PROTECTED 0xFFU
#define SCD_BRAM_MAX_BLOCKS 128U           /* the internal 8 KiB backup RAM */
#define SCD_BRAM_CART_BLOCKS 8192U         /* the largest medium: a 512 KiB cartridge (ADR 0372) */
#define SCD_BRAM_MAX_FILES ((2U * (SCD_BRAM_CART_BLOCKS - 2U)) / 3U) /* at least one data block each, and half a directory block */
#define SCD_BRAM_FORMAT_NAME 0x20U         /* the footer's format name: 11 characters and a 0 */

/* scd_bram_decode results */
#define SCD_BRAM_CLEAN 0
#define SCD_BRAM_CORRECTED 1
#define SCD_BRAM_BAD (-1)                  /* uncorrectable symbol error or CRC mismatch */

/* scd_bram_classify results: BRMINIT's D1.W when the medium is not usable */
#define SCD_BRAM_FORMATTED 0
#define SCD_BRAM_UNFORMATTED 1
#define SCD_BRAM_OTHER_FORMAT 2

/* image operation results */
#define SCD_BRAM_OK 0
#define SCD_BRAM_CORRUPT (-1)              /* unformatted, invalid counters, an uncorrectable directory block, or an entry outside the medium */
#define SCD_BRAM_NOT_FOUND (-2)
#define SCD_BRAM_NO_ROOM (-3)

uint16_t scd_bram_crc16(const uint8_t *data, size_t length);
void scd_bram_encode(const uint8_t payload[SCD_BRAM_PROTECTED_PAYLOAD], uint8_t raw[SCD_BRAM_BLOCK]);
int scd_bram_decode(const uint8_t raw[SCD_BRAM_BLOCK], uint8_t payload[SCD_BRAM_PROTECTED_PAYLOAD]);

/* Repeat code: one 16-bit big-endian value stored in 4 word slots. Reading accepts a value present in at least 3 of the 4 slots, else -1. */
int32_t scd_bram_repeat_get(const uint8_t slots[8]);
void scd_bram_repeat_put(uint8_t slots[8], uint32_t value);

/* The footer BRMFORMAT writes for a medium of `blocks` raw blocks (free = blocks - 3, no file). */
void scd_bram_format_footer(uint8_t footer[SCD_BRAM_BLOCK], uint32_t blocks);
int scd_bram_classify(const uint8_t footer[SCD_BRAM_BLOCK]);

typedef struct ScdBramEntry {
  uint8_t name[SCD_BRAM_NAME];
  uint8_t mode;
  uint32_t start, size;
} ScdBramEntry;

/* A medium image: `blocks` x 64 bytes, and one dirty flag per block that mutating operations set for every block they change. */
typedef struct ScdBramImage {
  uint8_t *bytes;
  uint8_t *dirty;
  uint32_t blocks;
} ScdBramImage;

/* What BRMSTAT answers from the footer alone, whatever the format name says: SCD_BRAM_CORRUPT when a repeat code has no majority; a negative free counter is 0 free blocks. */
int scd_bram_stat(const uint8_t footer[SCD_BRAM_BLOCK], uint32_t *free_blocks, uint32_t *files);
/* The footer's counters when the medium is formatted and both repeat codes are valid and in range; SCD_BRAM_CORRUPT otherwise. A full medium with an even
 * file count holds -1, which is 0 free blocks here. Only the footer block of the image is read. */
int scd_bram_counters(const ScdBramImage *img, uint32_t *free_blocks, uint32_t *files);
/* The raw blocks of the directory, from the footer alone. The functions below read the footer, these, and the data blocks their work moves or returns: nothing else of the image needs to be there. */
int scd_bram_directory(const ScdBramImage *img, uint32_t *first, uint32_t *count);
/* Entry k of the checked directory. */
int scd_bram_entry(const ScdBramImage *img, uint32_t k, ScdBramEntry *e);
/* The whole directory, checked (entries: room for SCD_BRAM_MAX_FILES); free_blocks as stored, -1 included. */
int scd_bram_list(const ScdBramImage *img, ScdBramEntry *entries, int32_t *free_blocks, uint32_t *files);
/* The whole directory checked: counters valid, every directory block decodable, every entry inside the data area. */
int scd_bram_check(const ScdBramImage *img);
/* The condition of every mutation (admit, delete, append): the checked directory has no two files of one name, and the footer's free counter is exactly what
 * the directory and the data leave (blocks - 2 - (files / 2 + 1) - the files' sizes). A medium that fails it can still be read; nothing is written to it,
 * because any new counter would be derived from a wrong one. */
int scd_bram_reconcile(const ScdBramImage *img);
/* The first entry named `name` (11 bytes, compared byte-exact): its index and entry. */
int scd_bram_find(const ScdBramImage *img, const uint8_t name[SCD_BRAM_NAME], uint32_t *k, ScdBramEntry *e);
/* Delete entry k: later entries move down one slot, their data blocks move down (raw copy), counters updated. */
int scd_bram_delete(ScdBramImage *img, uint32_t k);
/* Admission of a write of `size` blocks named `name`: SCD_BRAM_OK (with *replace = the same-name entry to delete first, or -1) or NO_ROOM. A
 * same-name file is credited before the check (it is deleted, then the new file appended); the size must not exceed the free counter. */
int scd_bram_admit(const ScdBramImage *img, const uint8_t name[SCD_BRAM_NAME], uint32_t size, int32_t *replace);
/* First data block of the next appended file. */
uint32_t scd_bram_append_start(const ScdBramImage *img);
/* Append the directory entry of a file whose data blocks are already stored at scd_bram_append_start(); counters updated. */
int scd_bram_append(ScdBramImage *img, const uint8_t name[SCD_BRAM_NAME], uint32_t mode, uint32_t size);
/* Payload of data block `block` of a file of `mode`: 64 raw bytes (plain) or 32 decoded bytes (protected). Returns the payload length, or
 * SCD_BRAM_BAD for an uncorrectable protected block. */
int scd_bram_payload(const ScdBramImage *img, uint32_t block, uint32_t mode, uint8_t out[SCD_BRAM_BLOCK]);
/* Store a payload (64 bytes plain / 32 bytes protected) into data block `block`. */
void scd_bram_store(ScdBramImage *img, uint32_t block, uint32_t mode, const uint8_t *payload);

#endif
