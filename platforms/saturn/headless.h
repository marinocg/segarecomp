#ifndef SEGARECOMP_SATURN_HEADLESS_H
#define SEGARECOMP_SATURN_HEADLESS_H
#include "cd.h"
#include "video.h"

enum { SAT_IP_BASE = SAT_HIGH + 8192, SAT_ENTRY = SAT_LOW + 4096, SAT_MAX_SECTORS = 360000 };

typedef struct {
  unsigned frames;
  const char *sha256;
} sat_disc_file;

// All pointer targets stay alive for the lifetime of the board.
typedef struct {
  const uint8_t *resident;
  uint32_t size, code_size;
  const sat_module *modules;
  unsigned count;
  size_t sectors;
  const sat_disc_file *files;
  unsigned file_count, sector_bytes, leadout, track_count;
  const sat_track *tracks;
  const unsigned *file_frames;
  unsigned ip_offset, preload;
} sat_program;

typedef struct {
  sat_machine machine;
  sat_video video;
  sat_cd cd;
} sat_headless;

extern const sat_program sat_compiled;
sh2_stop sat_start(sat_headless *, const sat_program *, const uint8_t *, size_t);
sh2_stop sat_frame(sat_headless *, uint64_t);
#endif
