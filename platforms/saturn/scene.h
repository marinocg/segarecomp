#ifndef SEGARECOMP_SATURN_SCENE_H
#define SEGARECOMP_SATURN_SCENE_H
#include "video.h"

// What a finished picture is made of, for a renderer other than the one in video.c (ADR 0398).
// Everything is 32-bit words, laid out as the shaders read it. A line has its registers and
// tables already read, as they were when the line was shown; characters, pattern names and
// bitmaps are read from one copy of VRAM.

enum { SAT_SCENE_LINES = 512, SAT_SCENE_SURFACES = 64, SAT_SCENE_PALETTES = 64 };

typedef struct {
  uint32_t fmt, bitmap, width, height, base, pal, special, shift;
  uint32_t bytes, wide, tall, planes, opaque, offset, names, pixels;
  uint32_t over, edge_x, edge_y, beyond, ctl, by_character, spare[2];
  uint32_t map[16];
} sat_scene_surface; // 40 words

typedef struct {
  uint32_t control, always, left[2], right[2], row; // `row`: bit i, the line is in window i
  uint32_t spare;
} sat_scene_window; // 8 words

typedef struct {
  uint32_t on, priority, weight, direct;
  uint32_t surface[2], rotates, mosaic; // the block's width, or 0
  uint32_t sx, sy, dx, dy;              // 16.16
  uint32_t columns, between, spare[2];  // vertical cell scroll: its table + 1
  sat_scene_window window;
} sat_scene_layer; // 24 words

typedef struct {
  int32_t at[2], step[2], origin[2], k[2];
  uint32_t index, index_step, ctl, banks;
} sat_scene_turn; // 12 words

typedef struct {
  uint32_t shown, backdrop, line_color, line_ratio, back_ratio, control, lined, shifting;
  uint32_t up[2], down[2], shadows, sprites, sprite_base, palette;
  uint32_t priorities, ratios[2], small, extended, rotation_mode, coefficients;
  uint32_t haze; // 0, or 1, the rotation parameter mode, and from bit 7 the line colour's bank
  sat_scene_window sprite_window, rotation_window;
  sat_scene_turn turn[2];
  sat_scene_layer layer[5];
} sat_scene_line; // 184 words

typedef struct sat_scene {
  unsigned width, height, surfaces, palettes;
  unsigned lines; // so many were described; without all of them there is no picture
  int native;     // the frame buffer's format is one only `fb` shows
  unsigned odd;   // interlaced: the rows of this field
  // The room the title shows (ADR 0434): 1 and the number of its layer, or 0, where the title has
  // its picture, and the ends of the room, in dots.
  int room[4];
  sat_scene_line line[SAT_SCENE_LINES];
  sat_scene_surface surface[SAT_SCENE_SURFACES];
  uint32_t palette[SAT_SCENE_PALETTES][2048];
  uint8_t v2[524288], cram[4096], fb[512 * 256 * 2];
} sat_scene;

// A drawing command, its corners resolved and moved to where they are drawn.
typedef struct {
  int32_t x[4], y[4];
  uint32_t shade[4];
  uint32_t mode, color, source, width, height, flags, bank;
  uint32_t address; // of the command, in the order the program wrote them; drawn is in linked order
  int32_t clip[8];  // right, bottom, then the user window's left, top, right, bottom; two spare
  uint32_t table[8]; // the 16 colours of format 1, two a word
} sat_scene_sprite;  // 36 words
enum {
  SAT_SPRITE_TEXTURED = 1,
  SAT_SPRITE_FLIP_X = 2,
  SAT_SPRITE_FLIP_Y = 4,
  SAT_SPRITE_ENDS = 8, // some row of the character is cut by end codes
  SAT_SPRITE_GOURAUD = 16,
  SAT_SPRITE_LINE = 32, // corners 0 and 1 only
  SAT_SPRITE_MESH = 64, // four free corners, which it may share with its neighbours
  // What a mod asks for (ADR 0403); the chip's own list has none of these.
  SAT_SPRITE_IMAGE = 128, // an image of the mod: clip[6] is where, clip[7] its width and height
  SAT_SPRITE_HIDDEN = 256,
  SAT_SPRITE_PIN_LEFT = 512, // at the edge of the window, however wide it is
  SAT_SPRITE_PIN_RIGHT = 1024,
  SAT_SPRITE_MOVED = 2048,
  SAT_SPRITE_EDITED = SAT_SPRITE_IMAGE | SAT_SPRITE_HIDDEN | SAT_SPRITE_PIN_LEFT |
                      SAT_SPRITE_PIN_RIGHT | SAT_SPRITE_MOVED
};

// The list last issued. Returns how many sprites it became, or -1 if it holds something that only
// the console's own drawing shows right. `out` has room for `max`.
int sat_scene_sprites(const sat_video *, sat_scene_sprite *out, unsigned max);
#endif
