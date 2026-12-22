#ifndef SEGARECOMP_SATURN_VIDEO_H
#define SEGARECOMP_SATURN_VIDEO_H
#include "machine.h"

enum {
  SAT_V1 = 0x05c00000,
  SAT_FB = 0x05c80000,
  SAT_PTMR = 0x05d00004,
  SAT_V2 = 0x05e00000,
  SAT_CRAM = 0x05f00000,
  SAT_TVMD = 0x05f80000,
  SAT_WIDTH = 352,
  SAT_HEIGHT = 224,
  SAT_LINES = 263,
  SAT_VIN = 0x40,
  SAT_VOUT = 0x41,
  SAT_HIN = 0x42,
  SAT_TIMER0 = 0x43,
  SAT_TIMER1 = 0x44,
  SAT_DRAW = 0x4d
};

typedef struct {
  int right, bottom, x, y, left, top, end_x, end_y;
} sat_drawing;

typedef struct {
  sat_drawing clip;
  unsigned address;
  uint8_t bytes[32];
} sat_draw_command;

enum { SAT_DRAW_LIMIT = 524288 / 32 };

// What a line is drawn from, beside the video memories.
typedef struct {
  uint8_t reg[0x120];
  unsigned line, width, field, cycles, tvmr;
} sat_line;

typedef struct sat_video {
  sat_draw_command list[SAT_DRAW_LIMIT];
  unsigned cursor;
  uint8_t v1[524288], v2[524288], cram[4096], reg[0x120];
  uint8_t fb[2][512 * 256 * 2];
  uint16_t frame[512][704];
  uint16_t erase, upper, lower;
  unsigned automatic, copr, lopr, tvmr;
  unsigned width, height, output_height, lines, pal, field, cycles;
  unsigned signals;
  unsigned front, drawn, manual, exchange, line, hblank, frames;
  unsigned pending, enabled, timer, compare, timer1;
  int reference; // draw with the pixel-by-pixel reference renderer
  // With `defer`, finished lines are only noted; sat_video_take collects the
  // picture for drawing elsewhere. A write that a noted line must not see
  // draws the noted lines first.
  int defer;
  unsigned noted;
  sat_line note[313];
  uint8_t early[512]; // rows drawn before the picture was taken
  uint64_t edge, done, timer_due;
} sat_video;

void sat_video_reset(sat_video *, uint64_t);
void sat_video_scan(sat_video *); // draws the current line
// Moves the noted lines and the memories they need into `picture`, whose own
// frame keeps the rows of earlier fields. sat_picture_draw then needs nothing
// else, and may run on another thread.
void sat_video_take(sat_video *, struct sat_video *picture);
void sat_picture_draw(struct sat_video *picture);
void sat_video_init(sat_video *, uint64_t);
sh2_stop sat_video_bus(sat_video *, uint64_t, uint32_t, unsigned, int, uint32_t *);
uint64_t sat_video_grant(const sat_video *, uint32_t, uint64_t);
uint64_t sat_video_due(const sat_video *);
sh2_stop sat_video_edge(sat_video *);
unsigned sat_video_irq(const sat_video *, unsigned *vector);
#endif
