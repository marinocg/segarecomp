/* Master System authored widescreen example, native C11 (SEG-147-T013, ADR 0356). A presentation-only provider that widens the synthetic fixture game (fixture_world.h) the way a real patch widens a
 * game: it reads the game's camera and actors from work RAM, reads the exact frame's per-line scroll from the frame view, and answers every planned outside column from the game's own LEVEL DATA (never
 * from the wrapped name table). Patterns the frame's VRAM holds are referenced; patterns the game has not streamed yet are decoded into the scenery pool. A cell the world does not have is marked
 * UNAVAILABLE (the host then refuses the frame's scenery instead of inventing it), a scene it does not understand is declined, and a scroll it cannot explain is declined as BAD_SCROLL / MISMATCH.
 * Nothing here can write guest state: the API has no such entry. Strict C11, the SDK include allowlist only. */
#include <segarecomp_mod_sms.h>

#include "fixture_world.h"

#define PLAN_COLS 64U

typedef struct State {
  uint32_t frames_widened; /* presentation-only bookkeeping; not saved (state.mod is not declared) */
} State;

static State g_state;
static uint16_t g_words[SEGA_SMS_SCENERY_WORDS_MAX];
static uint8_t g_pool_sent[SEGA_SMS_SCENERY_PATTERNS / 8U];
static uint8_t g_hud[8U * 40U * 4U];

static int32_t floor_div8(int32_t v) { return v >= 0 ? v / 8 : -((-v + 7) / 8); }
static uint32_t u16(const uint8_t *ram, uint32_t at) { return (uint32_t)ram[at] | ((uint32_t)ram[at + 1U] << 8U); }

/* The packed 4bpp rows (high nibble = left pixel) of a world pattern, decoded from the level data. */
static void pack_pattern(uint32_t pattern, uint8_t rows[32]) {
  uint32_t r, c;
  for (r = 0U; r < 8U; ++r)
    for (c = 0U; c < 8U; c += 2U) rows[r * 4U + c / 2U] = (uint8_t)((fw_art(pattern, r, c) << 4U) | fw_art(pattern, r, c + 1U));
}

/* One scenery window covering screen columns -left .. 255 + right of lines first..last, from world layer `layer`; the band's camera is (camx, camy). 0 = submitted, else a decline reason. */
static uint32_t band(const SegaSmsWidescreenApi *ws, const SegaSmsFrameView *fv, uint32_t first, uint32_t last, uint32_t layer, uint32_t camx, uint32_t camy, uint32_t left, uint32_t right,
                     uint32_t streamed) {
  const uint32_t h = fv->lines[first].hscroll, v = fv->lines[first].vscroll;
  const int32_t bx = (int32_t)camx + (int32_t)h, dy = (int32_t)camy - (int32_t)v; /* plane -> world offsets the game's own streaming implies */
  int32_t x0, x1, y0, y1, cx, cy;
  uint32_t line, cols, rows;
  for (line = first; line <= last; ++line)
    if (fv->lines[line].hscroll != h || fv->lines[line].vscroll != v) return SEGA_SMS_REASON_BAD_SCROLL; /* a raster split this provider does not model */
  if (bx % 256 != 0 || dy % 8 != 0) return SEGA_SMS_REASON_MISMATCH; /* the frame's scroll is not the camera's: never guess */
  x0 = floor_div8(-(int32_t)left - (int32_t)h);
  x1 = floor_div8(255 + (int32_t)right - (int32_t)h);
  y0 = ((int32_t)first + (int32_t)v) >> 3;
  y1 = ((int32_t)last + (int32_t)v) >> 3;
  cols = (uint32_t)(x1 - x0 + 1);
  rows = (uint32_t)(y1 - y0 + 1);
  if (cols > PLAN_COLS || rows > 64U || cols * rows > SEGA_SMS_SCENERY_WORDS_MAX / 2U) return SEGA_SMS_REASON_UNSUPPORTED_SCENE; /* an aspect this world plan does not cover */
  for (cy = y0; cy <= y1; ++cy)
    for (cx = x0; cx <= x1; ++cx) {
      const uint32_t word = fw_cell(layer, cx + bx / 8, cy + dy / 8);
      uint16_t out;
      if (word == 0xFFFFU) {
        out = (uint16_t)SEGA_SMS_CELL_UNAVAILABLE; /* outside the world: the truthful answer */
      } else if ((word & 0x1FFU) >= FW_STREAM_BASE && (word & 0x1FFU) < FW_STREAM_BASE + FW_STREAM_COUNT && streamed == 0U) {
        const uint32_t pattern = word & 0x1FFU;
        if (((g_pool_sent[pattern >> 3] >> (pattern & 7U)) & 1U) == 0U) {
          uint8_t rows_packed[32];
          pack_pattern(pattern, rows_packed);
          if (ws->scenery_pattern(pattern, rows_packed) != SEGA_MOD_OK) return SEGA_SMS_REASON_BAD_STATE;
          g_pool_sent[pattern >> 3] = (uint8_t)(g_pool_sent[pattern >> 3] | (1U << (pattern & 7U)));
        }
        out = (uint16_t)(word | SEGA_SMS_CELL_POOL); /* not in this frame's VRAM yet: the provider's own decode */
      } else {
        out = (uint16_t)word;
      }
      g_words[(uint32_t)(cy - y0) * cols + (uint32_t)(cx - x0)] = out;
    }
  return ws->scenery_window(x0, y0, cols, rows, g_words) == SEGA_MOD_OK ? 0U : SEGA_SMS_REASON_BAD_STATE;
}

/* Actors the hardware does not draw (left or right of the picture) as VERIFIED virtual sprites: the game's own pattern, from this frame's VRAM, outside the picture only. */
static void actors(const SegaSmsWidescreenApi *ws, const uint8_t *ram, uint32_t camx, uint32_t camy, uint32_t left, uint32_t right) {
  uint32_t i;
  for (i = 0U; i < FW_ACTORS; ++i) {
    const uint32_t at = FW_RAM_ACTORS + i * FW_ACTOR_BYTES;
    SegaSmsVirtualSprite s;
    int32_t sx, sy;
    if (ram[at + 4U] == 0U) continue;
    sx = (int32_t)u16(ram, at) - (int32_t)camx;
    sy = (int32_t)u16(ram, at + 2U) - (int32_t)camy;
    if (sx >= 0 && sx < 256) continue; /* the hardware draws it (and its spill) */
    if (sx + 8 <= -(int32_t)left || sx >= 256 + (int32_t)right) continue;
    s.x = sx;
    s.y = sy;
    s.width_cells = 1U;
    s.height_cells = 1U;
    s.tile = FW_SPRITE_BASE + (ram[at + 5U] & 3U);
    s.source = SEGA_SMS_VSPRITE_VRAM;
    s.provenance = SEGA_SMS_ACTOR_VERIFIED;
    s.flags = SEGA_SMS_VSPRITE_OUTSIDE_ONLY;
    (void)ws->vsprite_add(&s);
  }
}

/* A small HUD on the presented surface's top-left corner (not the picture's): it moves out to the widened edge. */
static void hud(const SegaSmsWidescreenApi *ws, const uint8_t *ram) {
  uint32_t x, y;
  const uint32_t scene = ram[FW_RAM_SCENE];
  if (ws->overlay_layer(1U, 0U, 1U, 2, 2, 40U, 8U, 0U) != SEGA_MOD_OK) return;
  for (y = 0U; y < 8U; ++y)
    for (x = 0U; x < 40U; ++x) {
      uint8_t *p = &g_hud[(y * 40U + x) * 4U];
      const int edge = x == 0U || y == 0U || x == 39U || y == 7U;
      p[0] = (uint8_t)(edge ? 255U : 32U);
      p[1] = (uint8_t)(edge ? 255U : 40U * (scene + 1U));
      p[2] = (uint8_t)(edge ? 255U : 96U);
      p[3] = (uint8_t)(edge ? 255U : 192U);
    }
  (void)ws->overlay_bitmap(1U, 0, 0, 40U, 8U, g_hud, 160U);
}

static void render(State *s, const SegaModHost *host) {
  const SegaMasterSystemFeatures *f = (const SegaMasterSystemFeatures *)host->platform_features;
  const SegaSmsWidescreenApi *ws;
  const SegaSmsFrameView *fv;
  const uint8_t *ram;
  uint32_t margin = 0U, left, right, scene, camx, camy, streamed, why;
  uint32_t i;
  if (f == NULL || f->size < sizeof *f || f->widescreen == NULL) return;
  ws = f->widescreen;
  fv = f->frame;
  if (fv == NULL || fv->work_ram == NULL) return; /* no exact frame: present nothing authored */
  ram = fv->work_ram;
  scene = ram[FW_RAM_SCENE];
  camx = u16(ram, FW_RAM_CAMX);
  camy = u16(ram, FW_RAM_CAMY);
  streamed = ram[FW_RAM_STREAMED];
  for (i = 0U; i < sizeof g_pool_sent; ++i) g_pool_sent[i] = 0U;
  hud(ws, ram);
  if (scene == FW_SCENE_MENU) {
    (void)ws->scene("menu", 4U);
    (void)ws->decline(SEGA_SMS_COMPONENT_SCENERY | SEGA_SMS_COMPONENT_SPRITES, SEGA_SMS_REASON_UNSUPPORTED_SCENE);
    return;
  }
  (void)ws->scene(scene == FW_SCENE_LEVEL_H ? "level_h" : "level_v", 7U);
  if (ws->view_margin(&margin) != SEGA_MOD_OK || margin == 0U || margin != fv->side) return; /* Original or 4:3: nothing to widen */
  left = ram[FW_RAM_FACING] != 0U ? margin / 2U : margin; /* facing right: more of the world ahead */
  right = 2U * margin - left;
  if (left != margin && ws->view_left(left, margin) != SEGA_MOD_OK) return;
  if (scene == FW_SCENE_LEVEL_H) {
    why = band(ws, fv, 0U, FW_FLOOR_LINE - 1U, 0U, camx, camy, left, right, streamed);
    if (why == 0U) why = band(ws, fv, FW_FLOOR_LINE, fv->height - 1U, 1U, u16(ram, FW_RAM_FLOORX), camy, left, right, streamed);
  } else {
    why = band(ws, fv, 0U, fv->height - 1U, 0U, camx, camy, left, right, streamed);
  }
  if (why != 0U) {
    (void)ws->decline(SEGA_SMS_COMPONENT_SCENERY | SEGA_SMS_COMPONENT_SPRITES, why);
    return;
  }
  actors(ws, ram, camx, camy, left, right);
  ++s->frames_widened;
}

static void phase(void *state, const SegaModHost *host) {
  State *s = (State *)state;
  if (host->phase == SEGA_MOD_PHASE_RESET) s->frames_widened = 0U;
  if (host->phase == SEGA_MOD_PHASE_RENDER) render(s, host);
}

static const SegaModProvider provider = {sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 7U, SEGA_MOD_PLATFORM, "sms-widescreen-native", 1U, NULL, phase, NULL, NULL, NULL, {NULL}};

const SegaModProvider *segarecomp_mod_provider(void **state_out) {
  if (state_out != NULL) *state_out = &g_state;
  return &provider;
}
