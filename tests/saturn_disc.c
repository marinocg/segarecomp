#include "cd.h"
#include "modules.h"
#include "saturn_writer.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sat_machine board;
static sat_chip *const cpu = &board.chip[0];
static uint8_t bytes[22 * 2048];

static void put(unsigned a, uint32_t x) { assert(sat_bus(cpu, a, 2, 1, &x) == SH2_OK); }

static unsigned get(unsigned a) {
  uint32_t x;
  assert(sat_bus(cpu, a, 2, 0, &x) == SH2_OK);
  return x;
}

static sh2_stop play(unsigned block) {
  put(SAT_CR1, 0x1080);
  put(SAT_CR1 + 4, block + 150);
  put(SAT_CR1 + 8, 0x8000);
  uint32_t length = 1;
  sat_cd *cd = board.cd;
  if (!cd->connected)
    return sat_bus(cpu, SAT_CR1 + 12, 2, 1, &length);
  // One sector is timed like any other read, and the drive then rests one past it.
  cd->step = 1;
  sh2_stop result = sat_bus(cpu, SAT_CR1 + 12, 2, 1, &length);
  if (result != SH2_OK)
    return result;
  assert(cd->playing && cd->fad == block + 150);
  assert(sat_run(&board, 1) == SH2_BUDGET && !cd->playing && cd->fad == block + 151);
  return SH2_OK;
}

static void transfer(unsigned block) {
  const guest_write request[] = {
      {SAT_CR1, 0x1080}, {SAT_CR1 + 4, block + 150}, {SAT_CR1 + 8, 0x8000}, {SAT_CR1 + 12, 1}};
  guest(&board, 3, request, 4);
  assert(get(SAT_CR1) == 0x300 && get(SAT_HIRQ) == (SAT_CMOK | SAT_CSCT));
  assert(sat_cd_transfer(&board) == SH2_BAD_INPUT);
  const guest_write fetch[] = {
      {SAT_HIRQ, 0}, {SAT_CR1, 0x6300}, {SAT_CR1 + 4, 0}, {SAT_CR1 + 8, 0}, {SAT_CR1 + 12, 1}};
  guest(&board, 3, fetch, 5);
  assert(get(SAT_CR1) == 0x4300 && get(SAT_HIRQ) == (SAT_CMOK | SAT_DRDY));
  put(SAT_HIRQ, SAT_DRDY);
  assert(sat_dma_start(&board, SAT_CD_DATA, SAT_HIGH, 4) == SH2_BAD_INPUT);
  assert(sat_cd_transfer(&board) == SH2_OK);
  assert(sat_run(&board, 1) == SH2_BUDGET && board.dma.remaining == 4);
  assert(sat_activate(cpu) == SH2_CHANGED);
}

static void request(unsigned op, unsigned arg, unsigned selector, unsigned last) {
  put(SAT_HIRQ, 0);
  put(SAT_CR1, op);
  put(SAT_CR1 + 4, arg);
  put(SAT_CR1 + 8, selector);
  put(SAT_CR1 + 12, last);
}

// Leaves 16 free buffers by giving the rest of the pool to an unused partition.
enum { ROOM = 16 };
static void reserve(sat_cd *cd, int on) {
  sat_partition *p = &cd->partitions[SAT_FILTERS - 1];
  p->front = 0;
  p->count = on ? SAT_DEPTH - ROOM : 0;
  for (unsigned i = 0; i < p->count; ++i)
    p->slot[i] = (uint8_t)(SAT_DEPTH - 1 - i);
}

static void partitions(sat_cd *cd) {
  memset(cd, 0, sizeof *cd);
  cd->modules = modules;
  cd->count = 2;
  cd->disc = bytes;
  cd->sectors = 22;
  request(0x4000, 169, 0, 1);
  request(0x4400 | 64, 0, 0, 0);
  request(0x4603, 0x0201, 0, 0);
  request(0x3000, 0, 0, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_ESEL));
  const unsigned blocks[] = {20, 19, 21};
  for (unsigned i = 0; i < 3; ++i) {
    put(SAT_HIRQ, 0);
    assert(play(blocks[i]) == SH2_OK && (cd->hirq & SAT_CSCT));
  }
  request(0x5100, 0, 0x0100, 0);
  assert(get(SAT_CR1 + 12) == 2);
  request(0x5100, 0, 0x0200, 0);
  assert(get(SAT_CR1 + 12) == 1);
  request(0x6300, 0, 0x0100, 1);
  put(SAT_HIRQ, SAT_DRDY);
  // Get Status during the transfer keeps DRDY and the data stream.
  put(SAT_CR1, 0);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0);
  put(SAT_CR1 + 12, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_DRDY) && cd->buffered && (get(SAT_CR1) >> 8) == 2);
  put(SAT_HIRQ, SAT_DRDY);
  // So does Get Buffer Size, which a title asks between a read and its transfer.
  put(SAT_CR1, 0x5000);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0);
  put(SAT_CR1 + 12, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_DRDY) && cd->buffered && get(SAT_CR1 + 4) == SAT_DEPTH - 2);
  put(SAT_HIRQ, SAT_DRDY);
  for (unsigned i = 0; i < 2048; i += 2)
    assert(get(SAT_CD_DATA) == ((unsigned)bytes[20 * 2048 + i] << 8 | bytes[20 * 2048 + i + 1]));
  assert(cd->hirq == SAT_EHST && !cd->complete);
  // A processor's own DMA takes a sector from the port to the sound memory.
  request(0x6100, 0, 0x0100, 1);
  put(SAT_HIRQ, SAT_DRDY);
  static const uint32_t moves[][2] = {{0xffffff80, 0x20000000 | SAT_CD_DATA}, {0xffffff84, 0x25a00100},
                                      {0xffffff88, 512}, {0xffffffb0, 1}, {0xffffff8c, 0x4a01}};
  for (unsigned i = 0; i < sizeof moves / sizeof moves[0]; ++i) {
    uint32_t value = moves[i][1];
    assert(sat_bus(cpu, moves[i][0], 4, 1, &value) == SH2_OK);
  }
  for (unsigned i = 0; i < 2000 && cd->buffered; ++i)
    assert(sat_run(&board, 1) == SH2_BUDGET);
  assert(!cd->buffered && !memcmp(board.sound_ram + 0x100, bytes + 21 * 2048, 2048));
  request(0x6300, 0, 0x0100, 1);
  put(SAT_HIRQ, SAT_DRDY);
  assert(sat_dma_start(&board, SAT_CD_DATA, SAT_HIGH, 2048) == SH2_OK);
  assert(sat_run(&board, 513) == SH2_BUDGET);
  assert(!memcmp(board.high, bytes + 21 * 2048, 2048) && !cd->complete);
  assert(sat_activate(cpu) == SH2_CHANGED);
  sat_dma_reset(&board);
  put(SAT_HIRQ, 0);
  put(SAT_CR1, 0x4602);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0x0100);
  uint32_t last = 0;
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &last) == SH2_BAD_INPUT);
  assert(!cd->filters[1].next && cd->index == 3 && !cd->hirq);
}

// A Mode 1 disc has no subheaders, so its file number compares as zero.
static void mode1_filter(sat_cd *cd) {
  memset(cd, 0, sizeof *cd);
  cd->modules = modules;
  cd->count = 2;
  cd->disc = bytes;
  cd->sectors = 22;
  request(0x4200, 0, 0, 0);
  request(0x4400 | 1, 0, 0, 0);
  request(0x3000, 0, 0, 0);
  put(SAT_HIRQ, 0);
  assert(play(19) == SH2_OK && (cd->hirq & SAT_CSCT) && cd->partitions[0].count == 1);
  // Calculate and get the actual size of the buffered sector in words.
  request(0x5200, 0, 0, 1);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_ESEL));
  request(0x5300, 0, 0, 0);
  assert(get(SAT_CR1) == 0x0200 && get(SAT_CR1 + 4) == 1024 && get(SAT_HIRQ) == SAT_CMOK);
  put(SAT_HIRQ, 0);
  put(SAT_CR1, 0x5200);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0);
  put(SAT_CR1 + 12, 2); // more than there are: ask again
  assert(get(SAT_CR1) >> 8 == 0x82 && cd->actual == 1024);
  request(0x4200, 0, 1, 0);
  put(SAT_HIRQ, 0);
  assert(play(20) == SH2_OK && !(cd->hirq & SAT_CSCT) && cd->partitions[0].count == 1);
}

// Reset Selector clears partitions, filters and connection; Get Copy Error reports none.
static void selector_reset(sat_cd *cd) {
  uint32_t last = 0;
  memset(cd, 0, sizeof *cd);
  cd->modules = modules;
  cd->count = 2;
  cd->disc = bytes;
  cd->sectors = 22;
  request(0x3000, 0, 0, 0);
  request(0x4400 | 64, 0, 0, 0);
  assert(cd->connected);
  cd->partitions[2].count = 1;
  request(0x4800, 0, 0x0200, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_ESEL) && !cd->partitions[2].count && cd->connected);
  cd->partitions[1].count = 3;
  cd->filters[0].mode = 5;
  request(0x48fc, 0, 0, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_ESEL) && !cd->partitions[1].count);
  assert(!cd->filters[0].mode && !cd->connected && !cd->disconnected);
  cd->partitions[0].count = 2;
  request(0x48fc, 0, 0xff00, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_ESEL) && !cd->partitions[0].count);
  request(0x5000, 0, 0, 0);
  assert(get(SAT_CR1) == 0x200 && get(SAT_CR1 + 4) == 200 && get(SAT_CR1 + 8) == 0x1800 &&
         get(SAT_CR1 + 12) == 200 && get(SAT_HIRQ) == SAT_CMOK);
  request(0x6700, 0, 0, 0);
  assert(get(SAT_CR1) == 0x200 && get(SAT_CR1 + 4) == 0 && get(SAT_CR1 + 8) == 0 &&
         get(SAT_CR1 + 12) == 0 && get(SAT_HIRQ) == SAT_CMOK);
  put(SAT_HIRQ, 0);
  put(SAT_CR1, 0x6700);
  put(SAT_CR1 + 4, 1);
  put(SAT_CR1 + 8, 0);
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &last) == SH2_BAD_INPUT);
  cd->index = 0;
  put(SAT_HIRQ, 0);
  put(SAT_CR1, 0x4801);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0);
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &last) == SH2_UNSUPPORTED);
}

static void session_and_auth(sat_cd *cd) {
  memset(cd, 0, sizeof *cd);
  cd->modules = modules;
  cd->count = 2;
  cd->disc = bytes;
  cd->sectors = 22;
  // One session: session 0 reports count and lead-out, session 1 first track and start.
  request(0x0300, 0, 0, 0);
  assert(get(SAT_CR1) == 0x200 && get(SAT_CR1 + 4) == 0 && get(SAT_CR1 + 8) == 0x100 &&
         get(SAT_CR1 + 12) == 150 + 22 && get(SAT_HIRQ) == SAT_CMOK);
  request(0x0301, 0, 0, 0);
  assert(get(SAT_CR1 + 8) == 0x100 && get(SAT_CR1 + 12) == 0);
  uint32_t last = 0;
  put(SAT_HIRQ, 0);
  put(SAT_CR1, 0x0302);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0);
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &last) == SH2_BAD_INPUT);
  cd->index = 0;
  // Authentication latches 2 for a data disc without the system signature.
  uint8_t header[16];
  memcpy(header, bytes, 16);
  memset(bytes, 0, 16);
  request(0xe100, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 0 && !cd->auth);
  request(0xe000, 0, 0, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_EFLS));
  request(0xe100, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 2);
  memcpy(bytes, "SEGA SEGASATURN ", 16);
  request(0xe000, 0, 0, 0);
  request(0xe100, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 4);
  memcpy(bytes, header, 16);
  // The halfword transfer register is the same port. Acknowledging the ready
  // flag before the first read does not close it.
  request(0x0200, 0, 0, 0);
  put(SAT_HIRQ, 0xfffd);
  assert(get(SAT_CD_PIO) == 0x4100 && get(SAT_CD_PIO) == 150);
  assert(cd->buffered);
  uint32_t word = 0;
  assert(sat_bus(cpu, SAT_CD_PIO, 4, 0, &word) == SH2_BUS_ERROR);
  request(0x0600, 0, 0, 0);
  // Initialize never reports a disc change, with or without soft reset,
  // and always ends the selector operation (ESEL).
  request(0x0400, 0, 0, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | 0x40));
  request(0x0401, 0, 0, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | 0x40));
  // Set Sector Length: a code each for reading and writing.
  request(0x6000, 0, 0, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_ESEL));
  put(SAT_HIRQ, 0);
  // 0xff leaves a side unchanged.
  request(0x60ff, 0xff00, 0, 0);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_ESEL));
  put(SAT_HIRQ, 0);
  put(SAT_CR1, 0x6004);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0);
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &last) == SH2_UNSUPPORTED);
  cd->index = 0;
  // Play Disc with the end position's count flag in CR3's low byte (play
  // mode in its high byte) is the same request as the 0x8000 form.
  request(0x3000, 0, 0, 0);
  request(0x1080, 150, 0x0080, 2);
  assert(cd->playing && cd->next_fad == 150 && cd->stop_fad == 152);
  request(0x0400, 0, 0, 0);
}

static void audio(void *ctx, unsigned fad, const uint8_t *frame) {
  unsigned *n = ctx;
  assert(fad == 172 + *n);
  assert(frame[0] == (*n == 0 ? 0 : 42));
  ++*n;
}
typedef struct {
  unsigned count, fetched, last, first;
} heard;
static int fetch(void *ctx, unsigned index, uint8_t *out) {
  assert(index == 23);
  memset(out, 0, 2352);
  out[0] = 42;
  return ++((heard *)ctx)->fetched, 1;
}
static void hear(void *ctx, unsigned fad, const uint8_t *frame) {
  heard *h = ctx;
  ++h->count;
  h->last = fad;
  h->first = frame[0];
}
static void streaming(sat_cd *cd) {
  static uint8_t raw[2352 * 24];
  static const unsigned offsets[] = {0, 23};
  unsigned packets = 0;
  memset(cd, 0, sizeof *cd);
  cd->disc = bytes;
  cd->sectors = 22;
  cd->step = 11;
  cd->raw = raw;
  cd->raw_frames = 24;
  cd->file_frames = offsets;
  cd->audio = audio;
  cd->audio_context = &packets;
  const sat_track tracks[] = {{150, 150, 1}, {172, 173, 0}};
  assert(sat_cd_tracks(cd, tracks, 2, 174));
  raw[23 * 2352] = 42;
  request(0x3000, 0, 0, 0);
  request(0x1080, 170, 0x8000, 4);
  uint64_t start = board.now;
  assert(cd->playing && cd->sector_due == start + 11);
  assert(sat_run(&board, 2) == SH2_BUDGET && cd->partitions[0].count == 2 && !packets);
  assert(sat_run(&board, 2) == SH2_BUDGET && packets == 2 && board.now == start + 44);
  assert((cd->hirq & SAT_PEND) && !cd->playing && !cd->sector_due);
  request(0x6300, 0, 0, 2);
  put(SAT_HIRQ, SAT_DRDY);
  assert(sat_dma_start(&board, SAT_CD_DATA, SAT_HIGH, 4096) == SH2_OK);
  assert(sat_run(&board, 1025) == SH2_BUDGET && !memcmp(board.high, bytes + 20 * 2048, 4096));
  assert(!cd->complete && cd->words == 2048);
  sat_dma_reset(&board);
  // Without a fixed step a data sector takes half the time of an audio one.
  cd->step = 0;
  cd->audio = NULL;
  for (unsigned fad = 150; fad <= 172; fad += 22) {
    request(0x1080, fad, 0x8000, 2);
    assert(cd->playing && cd->period == SAT_HZ / (fad == 150 ? 150 : 75));
    assert(sat_run(&board, 2) == SH2_BUDGET && !cd->playing);
  }
  request(0x4800, 0, 0, 0);
  cd->step = 11;
  // Track 2 by number, from a source of single frames, once and two times more.
  heard h = {0};
  cd->raw = NULL;
  cd->frame = fetch;
  cd->frame_context = &h;
  cd->audio = hear;
  cd->audio_context = &h;
  request(0x1000, 0x0201, 0x0200, 0x0263);
  assert(cd->playing && cd->next_fad == 173 && cd->stop_fad == 174);
  assert(sat_run(&board, 2) == SH2_BUDGET && cd->playing && h.count == 2 && !(cd->hirq & SAT_PEND));
  assert(sat_run(&board, 1) == SH2_BUDGET && !cd->playing && h.count == 3 && (cd->hirq & SAT_PEND));
  assert(h.fetched == 3 && h.last == 173 && h.first == 42);
  // Without end: until a pause, and then on from there.
  request(0x1000, 0x0101, 0x0f00, 0x0263);
  assert(cd->next_fad == 150 && cd->stop_fad == 174 && cd->repeat == 15);
  request(0x10ff, 0xffff, 0x7fff, 0xffff); // same place, same range, same mode
  assert(cd->next_fad == 150 && cd->stop_fad == 174 && cd->repeat == 15);
  request(0x4800, 0, 0, 0);
  request(0x1000, 0x0201, 0x0f00, 0x0200);
  assert(sat_run(&board, 50) == SH2_BUDGET && cd->playing && h.count == 53);
  request(0x11ff, 0xffff, 0, 0);
  assert(!cd->playing && cd->fad == 173);
  request(0x1100, 0x0101, 0, 0); // a seek by track
  assert(cd->fad == 150);
  request(0x4800, 0, 0, 0);
  h.count = 0;
  cd->raw = raw;
  cd->audio = audio;
  cd->audio_context = &packets;
  // One partition may take any part of the pool: a stream of the whole disc
  // completes without backpressure while nothing reads it.
  request(0x1080, 150, 0x8000, ROOM + 4);
  assert(sat_run(&board, ROOM + 4) == SH2_BUDGET && cd->partitions[0].count == ROOM + 4);
  assert(!(cd->hirq & SAT_BFUL) && !cd->playing);
  // The paused drive reports the end address, one past the last sector.
  request(0, 0, 0, 0);
  assert(get(SAT_CR1) >> 8 == 2 && get(SAT_CR1 + 12) == 150 + ROOM + 4);
  // Played on from there with nothing changed, it is at the end again and reads nothing twice.
  cd->hirq = 0;
  request(0x10ff, 0xffff, 0xffff, 0xffff);
  assert((cd->hirq & SAT_PEND) && !cd->playing && cd->fad == 150 + ROOM + 4);
  assert(cd->partitions[0].count == ROOM + 4);
  request(0x5000, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == SAT_DEPTH - ROOM - 4 && get(SAT_CR1 + 12) == SAT_DEPTH);
  request(0x6200, 0, 0, ROOM + 4);
  assert(!cd->partitions[0].count);
  // One sector more than the pool has left: the last waits on backpressure.
  reserve(cd, 1);
  request(0x1080, 150, 0x8000, ROOM + 1);
  assert(sat_run(&board, ROOM + 1) == SH2_BUDGET && cd->next_fad == 150 + ROOM &&
         (cd->hirq & SAT_BFUL));
  request(0x6200, 1, 0, 2);
  assert(sat_run(&board, 1) == SH2_BUDGET && cd->partitions[0].count == ROOM - 1 &&
         !cd->sector_due);
  reserve(cd, 0);
  request(0x6400, 0, 0x100, 2);
  put(SAT_HIRQ, SAT_DRDY);
  for (unsigned i = 0; i < 2048; i++)
    put(SAT_CD_DATA, i);
  request(0x6100, 1, 0x100, 1);
  put(SAT_HIRQ, SAT_DRDY);
  assert(get(SAT_CD_DATA) == 1024);
  request(0x600, 0, 0, 0);
  assert(cd->cr[1] == 1);
}
// A second data track of raw Mode 2 sectors: its subheaders choose the partition, and a transfer
// takes the user data of either form, or more of the sector.
static void raw_track(sat_cd *cd) {
  static uint8_t raw[2352 * 4];
  static const unsigned offsets[] = {0, 0};
  memset(cd, 0, sizeof *cd);
  cd->disc = bytes;
  cd->sectors = 22;
  cd->step = 11;
  cd->raw = raw;
  cd->raw_frames = 4;
  cd->file_frames = offsets;
  for (unsigned i = 0; i < 4; ++i) { // channels 1 and 2 in turn, the last sector of form 2
    uint8_t *p = raw + 2352 * i;
    const uint8_t head[] = {0, 2, (uint8_t)(0x24 + i), 2, 9, (uint8_t)(1 + (i & 1)),
                            i == 3 ? 0x28 : 8, 0};
    memcpy(p + 12, head, sizeof head);
    memset(p + 24, (int)(0x40 + i), 2324);
  }
  const sat_track tracks[] = {{150, 150, 1}, {172, 174, 1}};
  assert(sat_cd_tracks(cd, tracks, 2, 178));
  request(0x0200, 0, 0, 0); // the table of contents calls both data
  put(SAT_HIRQ, SAT_DRDY);
  (void)get(SAT_CD_DATA), (void)get(SAT_CD_DATA);
  assert(get(SAT_CD_DATA) == 0x4100 && get(SAT_CD_DATA) == 174);
  request(0x0600, 0, 0, 0);
  // Selector 20 takes file 9, channel 1; what it refuses goes on to 21.
  request(0x4201, 0, 0x1409, 0);
  request(0x4403, 0, 0x1400, 0);
  request(0x4602, 21, 0x1400, 0);
  request(0x3000, 0, 0x1400, 0);
  request(0x1080, 174, 0x8000, 4);
  assert(cd->period == 11 && sat_run(&board, 4) == SH2_BUDGET && !cd->playing);
  assert(cd->partitions[20].count == 2 && cd->partitions[21].count == 2);
  request(0x3100, 0, 0, 0);
  assert(get(SAT_CR1 + 8) == 0x1400);
  request(0x3200, 0, 0, 0);
  assert(get(SAT_CR1 + 8) == 0x1500);
  request(0x4700, 0, 0x1400, 0);
  assert(get(SAT_CR1 + 4) == 0x1415);
  request(0x5400, 1, 0x1500, 0); // where the sector is from
  assert(get(SAT_CR1) == 0x200 && get(SAT_CR1 + 4) == 177 && get(SAT_CR1 + 8) == 0x902 &&
         get(SAT_CR1 + 12) == 0x2800);
  request(0x5500, 0, 0x1400, 175); // the last one at or before 175
  request(0x5600, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 0 && get(SAT_CR1 + 8) == 0x1400 && get(SAT_CR1 + 12) == 174);
  request(0x5200, 0, 0x1500, 0xffff); // one sector of each form
  request(0x5300, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 1024 + 1162);
  request(0x6300, 0, 0x1500, 2);
  put(SAT_HIRQ, SAT_DRDY);
  for (unsigned i = 0; i < 1024 + 1162; ++i)
    assert(get(SAT_CD_DATA) == (i < 1024 ? 0x4141 : 0x4343));
  assert(!cd->buffered && !cd->partitions[21].count);
  request(0x6300, 0, 0x1500, 1); // none left: ask again
  assert(get(SAT_CR1) >> 8 == 0x82 && !cd->buffered);
  request(0x6001, 0xff00, 0, 0); // from the subheader on
  request(0x6100, 0, 0x1400, 1);
  put(SAT_HIRQ, SAT_DRDY);
  assert(cd->buffered->length == 2336 && get(SAT_CD_DATA) == 0x0901);
  request(0x4080, 1, 0, 0); // a selector may be set up during the transfer
  assert(cd->buffered);
  request(0x0600, 0, 0, 0);
  // Copy to partition 3 and move both there.
  request(0x6503, 0, 0x1400, 1);
  assert(get(SAT_HIRQ) & SAT_ECPY);
  request(0x6603, 0, 0x1400, 0xffff);
  assert(!cd->partitions[20].count && cd->partitions[3].count == 3);
  request(0x48fc, 0, 0, 0);
  assert(!cd->partitions[3].count && !cd->connected);
}

static void drive(sat_cd *cd) {
  memset(cd, 0, sizeof *cd);
  cd->disc = bytes;
  cd->sectors = 22;
  request(0x100, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 1 && get(SAT_CR1 + 12) == 1024);
  request(0x200, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 204);
  put(SAT_HIRQ, SAT_DRDY);
  assert(get(SAT_CD_DATA) == 0x4100 && get(SAT_CD_DATA) == 150);
  request(0x600, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 2 && !cd->buffered);
  request(0x1180, 157, 0, 0);
  assert(get(SAT_CR1 + 12) == 157);
  request(0x2000, 0, 0, 0);
  put(SAT_HIRQ, SAT_DRDY);
  const unsigned q[] = {0x4101, 0x100, 7, 0, 0x207};
  for (unsigned i = 0; i < 5; i++)
    assert(get(SAT_CD_DATA) == q[i]);
  const sat_track tracks[] = {{150, 150, 1}, {172, 180, 0}};
  assert(!sat_cd_tracks(cd, tracks, 2, 180) && sat_cd_tracks(cd, tracks, 2, 300));
  request(0x1180, 175, 0, 0);
  request(0x2000, 0, 0, 0);
  put(SAT_HIRQ, SAT_DRDY);
  assert(get(SAT_CD_DATA) == 0x102 && get(SAT_CD_DATA) == 0 && get(SAT_CD_DATA) == 5);
  request(0x600, 0, 0, 0);
  request(0x6400, 0, 0, 1);
  put(SAT_HIRQ, SAT_DRDY);
  for (unsigned i = 0; i < 1024; i++)
    put(SAT_CD_DATA, i + 12);
  request(0x6100, 0, 0, 1);
  put(SAT_HIRQ, SAT_DRDY);
  assert(get(SAT_CD_DATA) == 12 && cd->partitions[0].count == 1);
  request(0x600, 0, 0, 0);
  request(0x6200, 0, 0, 1);
  assert(!cd->partitions[0].count);
  uint8_t *p = bytes + 16 * 2048;
  memset(p, 0, 4096);
  memcpy(p, "\1CD001\1", 7);
  uint8_t *root = p + 156;
  root[0] = 34;
  root[2] = root[9] = 17;
  root[11] = root[16] = 8;
  root[25] = 2;
  root[32] = 1;
  for (unsigned i = 0; i < 3; i++)
    memcpy(p + 2048 + 34 * i, root, 34);
  uint8_t *file = p + 2048 + 68;
  file[2] = file[9] = 20;
  file[25] = 0;
  request(0x7000, 0, 255, 65535);
  request(0x7200, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 1);
  request(0x7300, 0, 0, 2);
  put(SAT_HIRQ, SAT_DRDY);
  assert(get(SAT_CD_DATA) == 0 && get(SAT_CD_DATA) == 170);
  request(0x600, 0, 0, 0);
  request(0x7400, 0, 0, 2);
  assert(cd->partitions[0].count == 1 &&
         !memcmp(cd->pool[cd->partitions[0].slot[cd->partitions[0].front]] + 16, bytes + 20 * 2048,
                 2048));
  // Two sectors more than the pool has left. Interleave the last command
  // word with the filling arrival, then consume via PIO.
  file[2] = file[9] = 2;
  file[11] = file[16] = (ROOM + 2) * 8;
  cd->step = 7;
  bytes[2 * 2048] = 0xab;
  request(0x4800, 0, 0, 0);
  reserve(cd, 1);
  request(0x7400, 0, 0x100, 2);
  assert(sat_run(&board, ROOM - 1) == SH2_BUDGET && cd->partitions[1].count == ROOM - 1);
  put(SAT_HIRQ, 0);
  put(SAT_CR1, 0x6300);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0x100);
  assert(sat_run(&board, 2) == SH2_BUDGET && (cd->hirq & SAT_BFUL));
  put(SAT_CR1 + 12, 2);
  assert((cd->hirq & SAT_CSCT) && (cd->hirq & SAT_DRDY));
  put(SAT_HIRQ, SAT_DRDY);
  assert(sat_run(&board, 2) == SH2_BUDGET && (cd->hirq & SAT_EFLS));
  assert(cd->partitions[1].count == ROOM && !cd->sector_due && get(SAT_CD_DATA) == 0xab00);
  reserve(cd, 0);
  for (unsigned i = 1; i < 2048; i++)
    (void)get(SAT_CD_DATA);
  assert((cd->hirq & SAT_EFLS) && (cd->hirq & SAT_EHST) && !cd->buffered);
  request(0x7400, 2, 0x200, 2);
  assert(cd->sector_due && cd->next_fad == 154);
  request(0x7500, 0, 0, 0);
  assert(!cd->sector_due && !cd->file_partition && !cd->partitions[2].count);
  // A record aliasing a later (audio) track stays listable but cannot be read.
  uint8_t *alias = p + 2048 + 102;
  memcpy(alias, file, 34);
  alias[2] = alias[9] = 30;
  request(0x7000, 0, 255, 65535);
  request(0x7200, 0, 0, 0);
  assert(get(SAT_CR1 + 4) == 2);
  put(SAT_HIRQ, 0);
  put(SAT_CR1, 0x7400);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0x300);
  uint32_t id = 3;
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &id) == SH2_MISSING);
  cd->index = 0;
  memset(alias, 0, 34);
}

static void periodic(sat_cd *cd) {
  sat_cd_power(cd);
  cd->disc = bytes;
  cd->sectors = 22;
  cd->fad = 150;
  cd->report_period = 32;
  cd->report_due = board.now + 32;
  cd->reply_pending = 1;
  cd->latency = 16;
  put(SAT_HIRQ, SAT_CMOK | SAT_EHST);
  assert(sat_run(&board, 1) == SH2_BUDGET);
  assert(get(SAT_CR1) == 0x43 && get(SAT_CR1 + 12) == 0x434b);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_EHST | SAT_SCDQ));
  put(SAT_HIRQ, SAT_EHST);
  put(SAT_CR1, 0x100);
  assert(sat_run(&board, 1) == SH2_BUDGET && get(SAT_CR1) == 0x100);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0);
  put(SAT_CR1 + 12, 0);
  assert(sat_run(&board, 2) == SH2_BUDGET);
  assert(get(SAT_CR1) == 0x200 && get(SAT_CR1 + 4) == 1);
  assert(get(SAT_CR1 + 12) == 0x400);
  put(SAT_HIRQ, 0xffffu ^ SAT_SCDQ);
  assert(!(get(SAT_HIRQ) & SAT_SCDQ));
  assert(sat_run(&board, 1) == SH2_BUDGET);
  assert(get(SAT_CR1) == 0x2200 && get(SAT_CR1 + 4) == 0x4101);
  assert(get(SAT_CR1 + 8) == 0x100 && get(SAT_CR1 + 12) == 150);
  assert(get(SAT_HIRQ) == (SAT_CMOK | SAT_EHST | SAT_SCDQ));
  cd->report_due = UINT64_MAX - 1;
  assert(sat_cd_report(cd) == SH2_CYCLE_OVERFLOW && cd->report_due == UINT64_MAX - 1);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  FILE *file = fopen(argv[1], "rb");
  assert(file && fread(bytes, 1, sizeof bytes, file) == sizeof bytes);
  fclose(file);
  const sat_vector vectors[] = {{1, SAT_HIGH, 0x06100000, SAT_LOW, 0, 0, 0},
                                {2, SAT_HIGH, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  assert(sat_init(&board, vectors, SAT_HZ) == SH2_OK);
  static sat_cd cd; // larger than a small stack
  memset(&cd, 0, sizeof cd);
  cd.modules = modules;
  cd.count = 2;
  cd.disc = bytes;
  cd.sectors = 22;
  board.cd = &cd;
  cpu->cpu.sleeping = 1;
  uint32_t value = 0;
  assert(sat_bus(cpu, SAT_CR1 + 4, 2, 1, &value) == SH2_BUS_ERROR);
  uint8_t expected[20] = {0};
  sat_module probe = {.address = SAT_HIGH + 4, .length = 20, .bytes = expected};
  value = 17;
  assert(sat_bus(cpu, 0xfffffe92, 1, 1, &value) == SH2_OK);
  assert(get(SAT_HIGH + 16) == 0);
  put(0x26000010, 0x1234);
  expected[12] = 0x12;
  expected[13] = 0x34;
  assert(!sat_visible(cpu, &probe));
  value = 16;
  assert(sat_bus(cpu, 0xfffffe92, 1, 1, &value) == SH2_OK && sat_visible(cpu, &probe));
  transfer(19);
  sat_dma_reset(&board);
  assert(sat_activate(cpu) == SH2_CHANGED);
  for (unsigned i = 0; i < 2; ++i) {
    if (i)
      assert(sat_fill(cpu) == SH2_OK);
    transfer(19 + i);
    assert(sat_run(&board, 1) == SH2_BUDGET && sat_activate(cpu) == SH2_CHANGED);
    assert(sat_run(&board, 1) == SH2_BUDGET && get(SAT_HIRQ) == SAT_EHST);
    assert(board.dma.pending && !memcmp(board.high, bytes + (19 + i) * 2048, 8));
    if (i) {
      assert(get(SAT_HIGH) == 0xe101 && sat_activate(cpu) == SH2_CHANGED);
      sat_purge(cpu);
    }
    cpu->cpu.image = i + 1;
    cpu->cpu.pc = SAT_HIGH;
    cpu->cpu.sleeping = 0;
    assert(sat_run(&board, 1) == SH2_CHANGED);
    cpu->cpu.pending = 1;
    assert(sat_activate(cpu) == SH2_CHANGED);
    cpu->cpu.pending = 0;
    assert(sat_activate(cpu) == SH2_OK);
    assert(cpu->cpu.image == i + 1 && cpu->cpu.pc == SAT_HIGH);
    put(SAT_HIGH + 6, 0);
    assert(sat_run(&board, 1) == SH2_CHANGED && cpu->cpu.pc == SAT_HIGH);
    put(SAT_HIGH + 6, 9);
    assert(sat_run(&board, 8) == SH2_SLEEPING && cpu->cpu.r[1] == i + 5);
    put(SAT_HIRQ, 0);
    sat_dma_reset(&board);
  }
  // Retry exactly the faulting bus transaction, never restart at CR1.
  assert(play(21) == SH2_MISSING && cd.index == 3);
  value = 1;
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &value) == SH2_MISSING && cd.index == 3);
  memset(&cd, 0, sizeof cd);
  cd.modules = modules;
  cd.count = 2;
  cd.disc = bytes;
  cd.sectors = 22;
  assert(play(22) == SH2_BUS_ERROR);
  memset(&cd, 0, sizeof cd);
  cd.modules = modules;
  cd.count = 2;
  cd.disc = bytes;
  cd.sectors = 22;
  bytes[19 * 2048] ^= 1;
  assert(play(19) == SH2_CHANGED && cd.index == 3 && !cd.buffered && !cd.sector[0]);
  bytes[19 * 2048] ^= 1;
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &value) == SH2_OK);
  assert(!cd.index && cd.buffered == modules && cd.sector[0] == 0xe1);
  put(SAT_HIRQ, 0);
  put(SAT_CR1, 0x6300);
  put(SAT_CR1 + 4, 0);
  put(SAT_CR1 + 8, 0);
  put(SAT_CR1 + 12, 1);
  put(SAT_HIRQ, SAT_DRDY);
  assert(get(SAT_CD_DATA) == 0xe101 && cd.consumed == 2);
  assert(sat_cd_transfer(&board) == SH2_BAD_INPUT);
  assert(sat_bus(cpu, SAT_CD_DATA, 4, 0, &value) == SH2_OK && value == 0x7104001b);
  assert(sat_bus(cpu, SAT_CD_DATA, 4, 0, &value) == SH2_BUS_ERROR && cd.consumed == 6);
  assert(get(SAT_CD_DATA) == 9 && cd.hirq == SAT_EHST && !cd.buffered && !cd.complete);
  assert(sat_bus(cpu, SAT_CD_DATA, 2, 0, &value) == SH2_BUS_ERROR);
  partitions(&cd);
  selector_reset(&cd);
  mode1_filter(&cd);
  session_and_auth(&cd);
  streaming(&cd);
  raw_track(&cd);
  drive(&cd);
  periodic(&cd);
  sat_cd_power(&cd);
  cd.latency = 16;
  assert(get(SAT_CR1) == 0x43 && get(SAT_CR1 + 12) == 0x434b);
  put(SAT_HIRQ, 0);
  put(SAT_HMASK, 1);
  for (unsigned i = 0; i < 4; ++i)
    put(SAT_CR1 + i * 4, 0);
  assert(!get(SAT_HIRQ) && get(SAT_HMASK) == 1 && cd.due == board.now + 16);
  assert(sat_bus(cpu, SAT_CR1, 2, 1, &value) == SH2_BUS_ERROR);
  assert(sat_run(&board, 1) == SH2_BUDGET && get(SAT_HIRQ) == SAT_CMOK && !cd.due);
  assert(get(SAT_CR1) == 0x7ff && get(SAT_CR1 + 12) == 0xffff);
}
