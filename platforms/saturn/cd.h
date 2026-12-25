#ifndef SEGARECOMP_SATURN_CD_H
#define SEGARECOMP_SATURN_CD_H
#include "machine.h"
#include <stddef.h>

enum {
  SAT_CD_DATA = 0x05818000,
  // The halfword data transfer register shares the same sector port.
  SAT_CD_PIO = 0x05898000,
  SAT_HIRQ = 0x05890008,
  SAT_HMASK = 0x0589000c,
  SAT_CR1 = 0x05890018,
  SAT_CMOK = 1,
  SAT_DRDY = 2,
  SAT_CSCT = 4,
  SAT_EHST = 128,
  SAT_PEND = 16,
  SAT_BFUL = 8,
  SAT_ESEL = 64,
  SAT_ECPY = 256,
  SAT_EFLS = 512,
  SAT_SCDQ = 1024,
  SAT_FILTERS = 24,
  SAT_DEPTH = 200,  // sector buffers, shared by every partition
  SAT_SECTOR = 2352 // a raw sector: sync, header, subheader and data
};

typedef struct {
  uint32_t image, block, address, length;
  const uint8_t *bytes;
} sat_module;

// `partition` and `next` are one more than the selector they name. No partition
// means the filter's own, SAT_FILTERS + 1 drops what matches.
typedef struct {
  unsigned fad, length, range, partition, next, mode;
  uint8_t expected[4], mask[4];
} sat_filter;

typedef struct {
  unsigned front, count;
  uint8_t slot[SAT_DEPTH]; // buffers of this partition, a ring from `front`
} sat_partition;

// Absolute frame addresses. The first track uses the borrowed cooked
// sectors. Subsequent tracks use verified 2352-byte frames: audio, or raw
// sectors with their own header where `data` is set.
typedef struct {
  unsigned index0, index1, data;
} sat_track;
typedef struct sat_cd {
  sat_track tracks[99];
  unsigned track_count, leadout;
  // Frames of the later tracks, either all in memory or fetched one at a time (1 on success).
  const uint8_t *raw;
  int (*frame)(void *, unsigned, uint8_t *);
  void *frame_context;
  const unsigned *file_frames;
  unsigned raw_frames;
  uint64_t sector_due, report_due;
  unsigned report_period, reply_pending;
  unsigned step; // ticks a sector takes, when set, in place of the drive's own rate
  unsigned period, next_fad, stop_fad, file_partition;
  // The range of the play command, which may repeat (15: until stopped) and
  // which a play without an address resumes.
  unsigned play_from, play_to, repeat;
  unsigned actual;                 // Calculate Actual Size result in words
  unsigned get_length, put_length; // user data, 2336, 2340 or 2352 bytes a sector
  unsigned last_buffer;            // one more than the partition the last sector went to
  unsigned dir_first;              // first file the directory window shows, 0 for the default
  unsigned found, found_partition, found_fad; // FAD search result
  void (*audio)(void *, unsigned, const uint8_t *);
  void *audio_context;
  const uint8_t (*subheaders)[4];
  sat_filter filters[SAT_FILTERS];
  sat_partition partitions[SAT_FILTERS];
  uint8_t pool[SAT_DEPTH][SAT_SECTOR];
  unsigned first, connected, disconnected;
  sat_module data_port;
  const sat_module *modules;
  unsigned count;
  const uint8_t *disc;
  size_t sectors;
  uint16_t cr[4], hirq, mask;
  uint64_t due;
  unsigned latency;
  uint16_t response;
  unsigned index, consumed, fad, playing, words, put, directory, dir_size, auth;
  uint8_t sector[SAT_SECTOR * SAT_DEPTH];
  const sat_module *buffered, *complete, *active[2];
} sat_cd;

sh2_stop sat_cd_report(sat_cd *);
unsigned sat_cd_rate(const sat_cd *);
sh2_stop sat_cd_edge(sat_cd *);
int sat_cd_tracks(sat_cd *, const sat_track *, unsigned, unsigned);
void sat_cd_power(sat_cd *);
sh2_stop sat_cd_bus(sat_cd *, uint32_t, unsigned, int, uint32_t *);
sh2_stop sat_cd_transfer(sat_machine *);
sh2_stop sat_activate(sat_chip *);
int sat_visible(const sat_chip *, const sat_module *);
#endif
