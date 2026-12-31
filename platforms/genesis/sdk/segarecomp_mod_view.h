/* segarecomp_mod_view.h -- draws with the console's own tiles into a picture of the mod's (for render.players, ADR 0420; plain memory, so for any other bitmap too). Helpers in source form: nothing here calls the host.
 *
 * Every function clips. `words` are the VDP's: priority, palette line, flips, pattern number. Colour 0 of a pattern is transparent. */
#ifndef SEGARECOMP_MOD_VIEW_H
#define SEGARECOMP_MOD_VIEW_H
#include <stdint.h>

typedef struct SegaModView {
  uint8_t *rgba;           /* width * height * 4 */
  int32_t width, height;
  const uint8_t *vram;     /* 65536 bytes: SegaGenesisFrameView::vram */
  uint8_t colour[64][3];
} SegaModView;

/* The 64 colours of a frame line's CRAM, at normal brightness. */
static inline void sega_mod_view_colours(SegaModView *v, const uint8_t cram[128]) {
  uint32_t i;
  for (i = 0U; i < 64U; ++i) {
    const uint32_t word = ((uint32_t)cram[2U * i] << 8) | cram[2U * i + 1U];
    uint32_t c;
    for (c = 0U; c < 3U; ++c) {
      const uint32_t level = (word >> (1U + 4U * c)) & 7U;
      v->colour[i][c] = (uint8_t)((level * 255U + 3U) / 7U);
    }
  }
}

static inline void sega_mod_view_rect(SegaModView *v, int32_t x, int32_t y, int32_t w, int32_t h, const uint8_t rgb[3]) {
  const int32_t x1 = x + w < v->width ? x + w : v->width, y1 = y + h < v->height ? y + h : v->height;
  int32_t px, py;
  for (py = y < 0 ? 0 : y; py < y1; ++py)
    for (px = x < 0 ? 0 : x; px < x1; ++px) {
      uint8_t *p = v->rgba + ((uint32_t)py * (uint32_t)v->width + (uint32_t)px) * 4U;
      p[0] = rgb[0]; p[1] = rgb[1]; p[2] = rgb[2]; p[3] = 255U;
    }
}

/* One 8 x 8 cell with its upper left corner at (x, y). */
static inline void sega_mod_view_cell(SegaModView *v, uint32_t word, int32_t x, int32_t y) {
  const uint8_t *cell = v->vram + (word & 0x7FFU) * 32U;
  const uint32_t line = ((word >> 13) & 3U) * 16U;
  int32_t cx, cy;
  if (x <= -8 || y <= -8 || x >= v->width || y >= v->height) return;
  for (cy = 0; cy < 8; ++cy) {
    const int32_t py = y + cy;
    const uint8_t *row = cell + ((word & 0x1000U) != 0U ? 7 - cy : cy) * 4;
    if (py < 0 || py >= v->height) continue;
    for (cx = 0; cx < 8; ++cx) {
      const int32_t px = x + cx, sx = (word & 0x0800U) != 0U ? 7 - cx : cx;
      const uint32_t index = (sx & 1) != 0 ? row[sx >> 1] & 15U : (uint32_t)row[sx >> 1] >> 4;
      uint8_t *p;
      if (index == 0U || px < 0 || px >= v->width) continue;
      p = v->rgba + ((uint32_t)py * (uint32_t)v->width + (uint32_t)px) * 4U;
      p[0] = v->colour[line + index][0]; p[1] = v->colour[line + index][1]; p[2] = v->colour[line + index][2]; p[3] = 255U;
    }
  }
}

/* A hardware sprite of `columns` x `rows` cells (1..4 each), its patterns numbered down the columns. */
static inline void sega_mod_view_sprite(SegaModView *v, uint32_t word, int32_t x, int32_t y, uint32_t columns, uint32_t rows) {
  uint32_t c, r;
  for (c = 0U; c < columns; ++c)
    for (r = 0U; r < rows; ++r) {
      const uint32_t from_c = (word & 0x0800U) != 0U ? columns - 1U - c : c, from_r = (word & 0x1000U) != 0U ? rows - 1U - r : r;
      sega_mod_view_cell(v, (word & 0xF800U) | ((word + from_c * rows + from_r) & 0x7FFU), x + (int32_t)(c * 8U), y + (int32_t)(r * 8U));
    }
}

/* An arrow at the picture's edge that points to (x, y), a place outside of it; nothing when it is inside. */
static inline void sega_mod_view_pointer(SegaModView *v, int32_t x, int32_t y, const uint8_t rgb[3]) {
  static const uint8_t dark[3] = {0U, 0U, 0U};
  const int32_t ax = x < 12 ? 12 : x > v->width - 13 ? v->width - 13 : x, ay = y < 12 ? 12 : y > v->height - 13 ? v->height - 13 : y;
  const int32_t dx = x < 0 ? -1 : x >= v->width ? 1 : 0, dy = y < 0 ? -1 : y >= v->height ? 1 : 0;
  int32_t i;
  if (dx == 0 && dy == 0) return;
  sega_mod_view_rect(v, ax - 9, ay - 9, 19, 19, dark);
  for (i = 0; i < 8; ++i) {   /* a triangle: straight for a side, along the corner for a diagonal */
    if (dx != 0 && dy != 0) sega_mod_view_rect(v, dx > 0 ? ax + 7 - i : ax - 7, ay + dy * (7 - i), i + 1, 1, rgb);
    else if (dx != 0) sega_mod_view_rect(v, ax + dx * (7 - i), ay - i, 1, 2 * i + 1, rgb);
    else sega_mod_view_rect(v, ax - i, ay + dy * (7 - i), 2 * i + 1, 1, rgb);
  }
}

#endif
