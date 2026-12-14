/* SEG-062 (ADR 0129): the strict-C11 runtime sector reader. It consumes only the build-time track table emitted with the generated
 * program (no CUE parsing), opens each file inside the given directory, verifies its size and SHA-256 before any guest instruction
 * runs, and reads Mode-1 user blocks by LBA with bounds checks; raw sectors are checked for sync and header. */
#include "scd_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runtime.h" /* genesis_sha256_*: the runtime's one C SHA-256 */

const char *scd_disc_error_name(ScdDiscError error) {
  switch (error) {
  case SCD_DISC_OK: return "ok";
  case SCD_DISC_TABLE_INVALID: return "disc_table_invalid";
  case SCD_DISC_FILE_MISSING: return "disc_file_missing";
  case SCD_DISC_SIZE_MISMATCH: return "disc_size_mismatch";
  case SCD_DISC_IDENTITY_MISMATCH: return "disc_identity_mismatch";
  case SCD_DISC_LBA_OUT_OF_RANGE: return "disc_lba_out_of_range";
  case SCD_DISC_LBA_AUDIO: return "disc_lba_audio";
  case SCD_DISC_RAW_SECTOR_INVALID: return "disc_raw_sector_invalid";
  case SCD_DISC_IO: return "disc_io";
  case SCD_DISC_CDDA_FORMAT: return "disc_cdda_format";
  case SCD_DISC_OVERLAY_INVALID: return "disc_overlay_invalid";
  case SCD_DISC_OVERLAY_MISMATCH: return "disc_overlay_mismatch";
  }
  return "unknown";
}

/* ADR 0363: the overlay of a patched program (written by `segarecomp mod disc-build`, libs/media write_disc_overlay). All integers are
 * little-endian: "SCDOVL1\0", u32 files, u32 ranges; per file u64 size, original SHA-256, patched SHA-256; per range u32 file, u32 0,
 * u64 offset, u64 length (ordered, disjoint); the ranges' bytes in that order; the SHA-256 of everything before it. */
#define SCD_OVERLAY_MAX_RANGES 65536U

typedef struct ScdOverlayRange {
  uint32_t file;
  uint64_t offset, length, at; /* `at`: position of the bytes in the overlay file */
} ScdOverlayRange;

typedef struct ScdDiscOverlay {
  FILE *file;
  ScdOverlayRange *ranges;
  uint32_t range_count;
  uint8_t original[8][32];
  uint8_t patched[8][32];
} ScdDiscOverlay;

static uint32_t scd_le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint64_t scd_le64(const uint8_t *p) { return (uint64_t)scd_le32(p) | ((uint64_t)scd_le32(p + 4) << 32); }

static void scd_overlay_free(ScdDiscOverlay *overlay) {
  if (overlay == NULL) return;
  if (overlay->file != NULL) fclose(overlay->file);
  free(overlay->ranges);
  free(overlay);
}

/* The header and range table, strictly: the size of the whole file follows from them; then the trailing digest. */
static int scd_overlay_parse(ScdDiscOverlay *overlay, const ScdDisc *disc) {
  static uint8_t chunk[65536];
  uint8_t head[16], entry[72];
  GenesisSha256 sha;
  uint8_t digest[32];
  uint64_t at, data = 0U, left;
  long size;
  uint32_t i, files;
  if (fseek(overlay->file, 0L, SEEK_END) != 0) return 0;
  size = ftell(overlay->file);
  if (size < 16 + 32 || fseek(overlay->file, 0L, SEEK_SET) != 0 || fread(head, 1U, sizeof head, overlay->file) != sizeof head) return 0;
  files = scd_le32(head + 8);
  overlay->range_count = scd_le32(head + 12);
  if (memcmp(head, "SCDOVL1", 8U) != 0 || files != disc->file_count || overlay->range_count > SCD_OVERLAY_MAX_RANGES) return 0;
  for (i = 0; i < files; ++i) {
    if (fread(entry, 1U, 72U, overlay->file) != 72U || scd_le64(entry) != disc->files[i].size) return 0;
    memcpy(overlay->original[i], entry + 8, 32U);
    memcpy(overlay->patched[i], entry + 40, 32U);
  }
  if (overlay->range_count != 0U) {
    overlay->ranges = (ScdOverlayRange *)calloc(overlay->range_count, sizeof *overlay->ranges);
    if (overlay->ranges == NULL) return 0;
  }
  at = 16U + 72U * (uint64_t)files + 24U * (uint64_t)overlay->range_count;
  for (i = 0; i < overlay->range_count; ++i) {
    ScdOverlayRange *r = &overlay->ranges[i];
    if (fread(entry, 1U, 24U, overlay->file) != 24U) return 0;
    r->file = scd_le32(entry);
    r->offset = scd_le64(entry + 8);
    r->length = scd_le64(entry + 16);
    r->at = at + data;
    if (r->file >= files || scd_le32(entry + 4) != 0U || r->length == 0U || r->offset > disc->files[r->file].size ||
        r->length > disc->files[r->file].size - r->offset)
      return 0;
    if (i != 0U && (r->file < overlay->ranges[i - 1U].file ||
                    (r->file == overlay->ranges[i - 1U].file && r->offset < overlay->ranges[i - 1U].offset + overlay->ranges[i - 1U].length)))
      return 0;
    if (r->length > (uint64_t)0x7FFFFFFF - data) return 0;
    data += r->length;
  }
  if (at + data + 32U != (uint64_t)size || fseek(overlay->file, 0L, SEEK_SET) != 0) return 0;
  genesis_sha256_init(&sha);
  for (left = (uint64_t)size - 32U; left != 0U;) {
    const size_t want = left < sizeof chunk ? (size_t)left : sizeof chunk;
    if (fread(chunk, 1U, want, overlay->file) != want) return 0;
    genesis_sha256_update(&sha, chunk, (uint32_t)want);
    left -= want;
  }
  genesis_sha256_final(&sha, digest);
  return fread(chunk, 1U, 32U, overlay->file) == 32U && memcmp(chunk, digest, 32U) == 0;
}

/* Lays the overlay's ranges over `length` bytes of file `file_index` that were read at `offset`. */
static int scd_overlay_apply(const ScdDiscOverlay *overlay, uint32_t file_index, uint64_t offset, uint8_t *bytes, size_t length) {
  uint32_t low = 0U, high = overlay->range_count;
  while (low < high) { /* the first range that ends after `offset` of this file */
    const uint32_t mid = low + (high - low) / 2U;
    const ScdOverlayRange *r = &overlay->ranges[mid];
    if (r->file < file_index || (r->file == file_index && r->offset + r->length <= offset)) low = mid + 1U;
    else high = mid;
  }
  for (; low < overlay->range_count; ++low) {
    const ScdOverlayRange *r = &overlay->ranges[low];
    uint64_t from, to;
    if (r->file != file_index || r->offset >= offset + length) break;
    from = r->offset > offset ? r->offset : offset;
    to = r->offset + r->length < offset + length ? r->offset + r->length : offset + length;
    if (fseek(overlay->file, (long)(r->at + (from - r->offset)), SEEK_SET) != 0 ||
        fread(bytes + (size_t)(from - offset), 1U, (size_t)(to - from), overlay->file) != (size_t)(to - from))
      return 0;
  }
  return 1;
}

/* `length` bytes of one disc file at `offset`, as the program's disc has them. */
static int scd_disc_read_at(ScdDisc *disc, uint32_t file_index, uint64_t offset, uint8_t *bytes, size_t length) {
  FILE *file = (FILE *)disc->handles[file_index];
  if (file == NULL || offset > (uint64_t)0x7FFFFFFF - length || fseek(file, (long)offset, SEEK_SET) != 0 ||
      fread(bytes, 1U, length, file) != length)
    return 0;
  return disc->overlay == NULL || scd_overlay_apply((const ScdDiscOverlay *)disc->overlay, file_index, offset, bytes, length);
}

void scd_disc_close(ScdDisc *disc) {
  uint32_t i;
  for (i = 0; i < 8U; ++i) {
    if (disc->handles[i] != NULL) fclose((FILE *)disc->handles[i]);
    disc->handles[i] = NULL;
  }
  scd_overlay_free((ScdDiscOverlay *)disc->overlay);
  disc->overlay = NULL;
}

static int scd_plain_name(const char *name) {
  size_t i, n = strlen(name);
  if (n == 0U || n > 255U || strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return 0;
  for (i = 0; i < n; ++i)
    if (name[i] == '/' || name[i] == '\\' || name[i] == ':' || (unsigned char)name[i] < 0x20U) return 0;
  return 1;
}

ScdDiscError scd_disc_open(ScdDisc *disc, const char *directory) { return scd_disc_open_overlay(disc, directory, NULL); }

ScdDiscError scd_disc_open_overlay(ScdDisc *disc, const char *directory, const char *overlay_path) {
  uint32_t f, t;
  ScdDiscOverlay *overlay = NULL;
  static uint8_t chunk[65536];
  if (disc->file_count == 0U || disc->file_count > 8U || disc->track_count == 0U) return SCD_DISC_TABLE_INVALID;
  for (t = 0; t < disc->track_count; ++t)
    if (disc->tracks[t].file_index >= disc->file_count || disc->tracks[t].type > 2U ||
        (disc->tracks[t].sector_size != 2048U && disc->tracks[t].sector_size != 2352U))
      return SCD_DISC_TABLE_INVALID;
  disc->overlay = NULL;
  if (overlay_path != NULL) {
    overlay = (ScdDiscOverlay *)calloc(1U, sizeof *overlay);
    if (overlay == NULL) return SCD_DISC_IO;
    overlay->file = fopen(overlay_path, "rb");
    if (overlay->file == NULL || !scd_overlay_parse(overlay, disc)) {
      scd_overlay_free(overlay);
      return SCD_DISC_OVERLAY_INVALID;
    }
    disc->overlay = overlay;
  }
  for (f = 0; f < disc->file_count; ++f) {
    char path[4096];
    FILE *file;
    GenesisSha256 sha, stored;
    uint8_t digest[32];
    char hex[65];
    uint64_t total = 0U;
    size_t got;
    unsigned i;
    if (!scd_plain_name(disc->files[f].name) || strlen(directory) + strlen(disc->files[f].name) + 2U > sizeof path) {
      scd_disc_close(disc);
      return SCD_DISC_TABLE_INVALID;
    }
    snprintf(path, sizeof path, "%s/%s", directory, disc->files[f].name);
    file = fopen(path, "rb");
    if (file == NULL) {
      scd_disc_close(disc);
      return SCD_DISC_FILE_MISSING;
    }
    disc->handles[f] = file;
    genesis_sha256_init(&sha);
    genesis_sha256_init(&stored);
    while ((got = fread(chunk, 1U, sizeof chunk, file)) != 0U) {
      if (overlay != NULL) {
        genesis_sha256_update(&stored, chunk, (uint32_t)got);
        if (!scd_overlay_apply(overlay, f, total, chunk, got)) {
          scd_disc_close(disc);
          return SCD_DISC_IO;
        }
      }
      genesis_sha256_update(&sha, chunk, (uint32_t)got);
      total += got;
    }
    if (ferror(file)) {
      scd_disc_close(disc);
      return SCD_DISC_IO;
    }
    if (total != disc->files[f].size) {
      scd_disc_close(disc);
      return SCD_DISC_SIZE_MISMATCH;
    }
    if (overlay != NULL) { /* the user's file is the one the overlay was made from */
      genesis_sha256_final(&stored, digest);
      if (memcmp(digest, overlay->original[f], 32U) != 0) {
        scd_disc_close(disc);
        return SCD_DISC_IDENTITY_MISMATCH;
      }
    }
    genesis_sha256_final(&sha, digest);
    if (overlay != NULL && memcmp(digest, overlay->patched[f], 32U) != 0) {
      scd_disc_close(disc);
      return SCD_DISC_OVERLAY_MISMATCH;
    }
    for (i = 0; i < 32U; ++i) snprintf(hex + 2U * i, 3U, "%02x", digest[i]);
    if (strcmp(hex, disc->files[f].sha256) != 0) {
      scd_disc_close(disc);
      return overlay != NULL ? SCD_DISC_OVERLAY_MISMATCH : SCD_DISC_IDENTITY_MISMATCH;
    }
  }
  return SCD_DISC_OK;
}

const ScdDiscTrack *scd_disc_track_of(const ScdDisc *disc, uint32_t lba) {
  uint32_t t;
  for (t = 0; t < disc->track_count; ++t)
    if (lba >= disc->tracks[t].first_lba && lba - disc->tracks[t].first_lba < disc->tracks[t].sector_count) return &disc->tracks[t];
  return NULL;
}

static uint8_t scd_bcd(uint32_t v) { return (uint8_t)(((v / 10U) << 4) | (v % 10U)); }

ScdDiscError scd_disc_read_user_data(ScdDisc *disc, uint32_t lba, uint8_t out[2048]) {
  const ScdDiscTrack *track = scd_disc_track_of(disc, lba);
  uint64_t offset;
  if (track == NULL) return SCD_DISC_LBA_OUT_OF_RANGE;
  if (track->type == 2U) return SCD_DISC_LBA_AUDIO;
  offset = track->file_offset + (uint64_t)(lba - track->first_lba) * track->sector_size;
  if (track->type == 1U) {
    static const uint8_t sync[12] = {0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    uint8_t header[16];
    const uint32_t msf = lba + 150U;
    if (!scd_disc_read_at(disc, track->file_index, offset, header, sizeof header)) return SCD_DISC_IO;
    if (memcmp(header, sync, sizeof sync) != 0 || header[12] != scd_bcd(msf / 75U / 60U) || header[13] != scd_bcd(msf / 75U % 60U) ||
        header[14] != scd_bcd(msf % 75U) || header[15] != 1U)
      return SCD_DISC_RAW_SECTOR_INVALID;
    offset += sizeof header;
  }
  return scd_disc_read_at(disc, track->file_index, offset, out, 2048U) ? SCD_DISC_OK : SCD_DISC_IO;
}

/* SEG-104: the CD-DA sector reader. It reuses the verified handles of scd_disc_open and reads exactly one 2,352-byte sector into a stack
 * buffer: no track is ever cached whole. */
ScdDiscError scd_disc_read_cdda(ScdDisc *disc, uint32_t lba, int16_t out[1176]) {
  const ScdDiscTrack *track = scd_disc_track_of(disc, lba);
  uint8_t raw[SCD_CDDA_SECTOR_BYTES];
  uint64_t offset;
  uint32_t i;
  if (track == NULL) return SCD_DISC_LBA_OUT_OF_RANGE;
  if (track->type != 2U || track->sector_size != SCD_CDDA_SECTOR_BYTES) return SCD_DISC_CDDA_FORMAT;
  offset = track->file_offset + (uint64_t)(lba - track->first_lba) * SCD_CDDA_SECTOR_BYTES;
  if (offset + SCD_CDDA_SECTOR_BYTES > disc->files[track->file_index].size) return SCD_DISC_IO;
  if (!scd_disc_read_at(disc, track->file_index, offset, raw, sizeof raw)) return SCD_DISC_IO;
  for (i = 0; i < 2U * SCD_CDDA_SECTOR_FRAMES; ++i) /* sample order L,R; each sample least-significant byte first (Red Book / BIN audio) */
    out[i] = (int16_t)(uint16_t)((uint16_t)raw[2U * i] | (uint16_t)((uint16_t)raw[2U * i + 1U] << 8));
  return SCD_DISC_OK;
}
