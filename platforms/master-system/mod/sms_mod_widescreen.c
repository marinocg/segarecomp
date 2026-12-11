/* SEG-147-T013 (ADR 0356): see sms_mod_widescreen.h. Strict C11; static storage only; no clock, no allocation. Pattern decoding is the renderer's own (sms_mode4_pattern_pixel). */
#include "sms_mod_widescreen.h"

#include <string.h>

/* Working surfaces in CRAM-value space (6-bit colours), then converted once. `front`: 1 where a background pixel has priority and a non-zero colour (it hides a BEHIND sprite). */
static uint8_t g_cram[SMS_FB_MAX_HEIGHT][SMS_WIDE_MAX_WIDTH];
static uint8_t g_front[SMS_FB_MAX_HEIGHT][SMS_WIDE_MAX_WIDTH];
static uint32_t g_pool_pixels; /* scenery pixels drawn from the provider's own pattern pool (not the frame's VRAM) */

const char *sms_wide_reason_name(SmsWideReason reason) {
  switch (reason) {
    case SMS_WIDE_OK: return "ok";
    case SMS_WIDE_NO_PRESENTATION: return "no_presentation";
    case SMS_WIDE_STALE: return "stale";
    case SMS_WIDE_NO_FRAME: return "no_frame";
    case SMS_WIDE_NO_PLAN: return "no_plan";
    case SMS_WIDE_NO_WINDOW: return "no_window";
    case SMS_WIDE_MISSING_CELL: return "missing_cell";
    case SMS_WIDE_UNAVAILABLE_CELL: return "unavailable_cell";
    case SMS_WIDE_POOL_PATTERN: return "pool_pattern";
    case SMS_WIDE_VSCROLL_LOCK: return "vscroll_lock";
    case SMS_WIDE_VRAM_UNSTABLE: return "vram_unstable";
    case SMS_WIDE_PLACEMENT: return "placement";
    case SMS_WIDE_DECLINED: return "declined";
    case SMS_WIDE_UNVERIFIED: return "unverified";
  }
  return "invalid";
}

static int32_t floor_div8(int32_t v) { return v >= 0 ? v / 8 : -((-v + 7) / 8); }

/* The first window containing plane cell (cx, cy): its word, or -1. */
static int32_t window_word(const SmsModPresentation *p, int32_t cx, int32_t cy) {
  uint32_t i;
  for (i = 0U; i < p->window_count; ++i) {
    const SmsModWindow *w = &p->windows[i];
    if (cx >= w->x0 && cy >= w->y0 && cx < w->x0 + (int32_t)w->cols && cy < w->y0 + (int32_t)w->rows)
      return (int32_t)p->window_words[w->first + (uint32_t)(cy - w->y0) * w->cols + (uint32_t)(cx - w->x0)];
  }
  return -1;
}

/* The 32 bytes the VDP drew pattern `pattern` with on line `y`: the journal's last change of that unit at or before `y`, else its line-0 bytes; NULL when its changes did not fit the journal (no record
 * describes every line). Only the patterns actually read are consulted, so a write elsewhere (sprite table, unused patterns) never matters. */
static const uint8_t *pattern_bytes(const SmsRasterFrame *f, uint32_t pattern, uint32_t y) {
  const uint32_t unit = pattern & 511U;
  const uint8_t *bytes = &f->vram_first[unit * 32U];
  uint32_t i;
  if (f->unit_state[unit] == 0U) return &f->vram[unit * 32U];
  if (f->unit_state[unit] == SMS_RASTER_UNIT_UNSTABLE) return NULL;
  for (i = 0U; i < f->change_count && f->changes[i].line <= y; ++i)
    if (f->changes[i].unit == unit) bytes = f->changes[i].bytes;
  return bytes;
}
static unsigned bytes_pixel(const uint8_t *p, unsigned row, unsigned col) { return sms_mode4_pattern_pixel(p, 0U, row, col); } /* pattern 0 of a 32-byte buffer */

/* One background pixel at screen column x (any integer) of line `y` from the windows: 0 on success with the colour and priority, else the failure. */
static SmsWideReason scenery_pixel(const SmsModPresentation *p, const SmsRasterFrame *f, uint32_t y, int32_t x, uint8_t *colour, uint8_t *front) {
  const SmsRasterLine *l = &f->lines[y];
  const int32_t px = x - (int32_t)l->hscroll, py = (int32_t)y + (int32_t)l->vscroll;
  const int32_t found = window_word(p, floor_div8(px), py >> 3);
  uint32_t word, pattern, row, col, index;
  if (found < 0) return SMS_WIDE_MISSING_CELL;
  word = (uint32_t)found;
  if ((word & SEGA_SMS_CELL_UNAVAILABLE) != 0U) return SMS_WIDE_UNAVAILABLE_CELL;
  pattern = word & 0x1FFU;
  row = (uint32_t)py & 7U;
  col = (uint32_t)(px - floor_div8(px) * 8);
  if ((word & SEGA_SMS_CELL_VFLIP) != 0U) row = 7U - row;
  if ((word & SEGA_SMS_CELL_HFLIP) != 0U) col = 7U - col;
  if ((word & SEGA_SMS_CELL_POOL) != 0U) {
    if (((p->scenery_set[pattern >> 3] >> (pattern & 7U)) & 1U) == 0U) return SMS_WIDE_POOL_PATTERN;
    index = sms_packed_pattern_pixel(&p->scenery_patterns[pattern * 32U], row, col);
    ++g_pool_pixels;
  } else {
    const uint8_t *bytes = pattern_bytes(f, pattern, y);
    if (bytes == NULL) return SMS_WIDE_VRAM_UNSTABLE;
    index = bytes_pixel(bytes, row, col);
  }
  *colour = (uint8_t)(l->cram[((word & SEGA_SMS_CELL_PALETTE) != 0U ? 16U : 0U) + index] & 63U);
  *front = (uint8_t)((word & SEGA_SMS_CELL_PRIORITY) != 0U && index != 0U);
  return SMS_WIDE_OK;
}

/* Fills the outside columns and the blanked columns from the windows. Returns SMS_WIDE_OK only when every needed pixel was answered. */
static SmsWideReason build_scenery(const SmsModPresentation *p, const SmsRasterFrame *f, uint32_t height, uint32_t left, uint32_t right, SmsWideResult *res) {
  uint32_t y;
  int32_t x;
  g_pool_pixels = 0U;
  for (y = 0U; y < height; ++y) {
    const SmsRasterLine *l = &f->lines[y];
    const int32_t base = (int32_t)left; /* surface column of screen x = 0 */
    const int display = (l->flags & SMS_RASTER_DISPLAY) != 0U;
    if (display && (l->flags & SMS_RASTER_VSCROLL_LOCK) != 0U) return SMS_WIDE_VSCROLL_LOCK;
    for (x = -(int32_t)left; x < (int32_t)(SMS_FB_WIDTH + right); ++x) {
      uint8_t colour = 0U, front = 0U;
      const int inside = x >= 0 && x < (int32_t)SMS_FB_WIDTH;
      if (inside && !(display && x < 8 && (l->flags & SMS_RASTER_LEFT_BLANK) != 0U)) continue; /* the VDP's own picture */
      if (!display) {
        colour = l->backdrop;
      } else {
        const SmsWideReason r = scenery_pixel(p, f, y, x, &colour, &front);
        if (r != SMS_WIDE_OK) return r;
        ++res->scenery_pixels;
      }
      g_cram[y][base + x] = colour;
      g_front[y][base + x] = front;
    }
    if (!display) continue;
    /* the hardware sprites this line selected outside the picture and under the blank, with the native priority rule */
    for (x = 0; x < (int32_t)SMS_JOURNAL_SPILL_LEFT; ++x) {
      const int32_t sx = x - (int32_t)SMS_JOURNAL_SPILL_LEFT;
      const uint8_t c = l->spill_left[x];
      if (c != 0U && sx >= -(int32_t)left && !g_front[y][base + sx]) {
        g_cram[y][base + sx] = (uint8_t)(l->cram[16U + c] & 63U);
        ++res->hardware_spill_pixels;
      }
    }
    for (x = 0; x < (int32_t)SMS_JOURNAL_SPILL_RIGHT && x < (int32_t)right; ++x) {
      const uint8_t c = l->spill_right[x];
      if (c != 0U && !g_front[y][base + 256 + x]) {
        g_cram[y][base + 256 + x] = (uint8_t)(l->cram[16U + c] & 63U);
        ++res->hardware_spill_pixels;
      }
    }
    if ((l->flags & SMS_RASTER_LEFT_BLANK) != 0U)
      for (x = 0; x < 8; ++x) {
        const uint8_t c = l->mask_sprite[x];
        if (c != 0U && !g_front[y][base + x]) {
          g_cram[y][base + x] = (uint8_t)(l->cram[16U + c] & 63U);
          ++res->hardware_spill_pixels;
        }
      }
  }
  return SMS_WIDE_OK;
}

/* Virtual sprites over the surface (columns -left .. 256 + right - 1 of the picture's coordinates). */
static SmsWideReason draw_vsprites(const SmsModPresentation *p, const SmsRasterFrame *f, uint32_t height, uint32_t left, uint32_t right, int served, SmsWideResult *res) {
  uint32_t i;
  for (i = 0U; i < p->vsprite_count; ++i) { /* art read from VRAM (every verified actor) needs this frame's own journal and patterns unchanged all frame: otherwise the whole set is refused before anything is drawn */
    const SegaSmsVirtualSprite *s = &p->vsprites[i];
    uint32_t c;
    if (s->source != SEGA_SMS_VSPRITE_VRAM) continue;
    if (f == NULL) return SMS_WIDE_UNVERIFIED;
    for (c = 0U; c < s->width_cells * s->height_cells; ++c)
      if (f->unit_state[(s->tile + c) & 511U] == SMS_RASTER_UNIT_UNSTABLE) return SMS_WIDE_VRAM_UNSTABLE;
  }
  for (i = 0U; i < p->vsprite_count; ++i) {
    const SegaSmsVirtualSprite *s = &p->vsprites[i];
    const int32_t pw = 8 * (int32_t)s->width_cells, ph = 8 * (int32_t)s->height_cells;
    int32_t x, y;
    for (y = 0; y < ph; ++y) {
      const int32_t sy = s->y + y;
      if (sy < 0 || sy >= (int32_t)height) continue;
      for (x = 0; x < pw; ++x) {
        const int32_t sx = s->x + x;
        const int32_t tx = (s->flags & SEGA_SMS_SPRITE_HFLIP) != 0U ? pw - 1 - x : x, ty = (s->flags & SEGA_SMS_SPRITE_VFLIP) != 0U ? ph - 1 - y : y;
        const uint32_t pattern = s->tile + (uint32_t)(ty / 8) * s->width_cells + (uint32_t)(tx / 8);
        const int inside = sx >= 0 && sx < (int32_t)SMS_FB_WIDTH;
        unsigned index;
        int32_t col;
        if (sx < -(int32_t)left || sx >= (int32_t)(SMS_FB_WIDTH + right)) continue;
        if (inside && (s->flags & SEGA_SMS_VSPRITE_OUTSIDE_ONLY) != 0U) continue;
        if (!inside && !served) continue; /* no world there to draw over: nothing outside unless the scenery is genuine */
        index = s->source == SEGA_SMS_VSPRITE_VRAM ? bytes_pixel(pattern_bytes(f, pattern, (uint32_t)sy), (unsigned)ty & 7U, (unsigned)tx & 7U)
                                                   : sms_packed_pattern_pixel(&p->patterns[pattern * 32U], (unsigned)ty & 7U, (unsigned)tx & 7U);
        if (index == 0U) continue;
        col = (int32_t)left + sx;
        if ((s->flags & SEGA_SMS_VSPRITE_BEHIND) != 0U) {
          const int front = inside && !(served && sx < 8 && f != NULL && (f->lines[sy].flags & SMS_RASTER_LEFT_BLANK) != 0U)
                                ? (f != NULL && ((f->lines[sy].bg_front[sx >> 3] >> (sx & 7)) & 1U) != 0U)
                                : g_front[sy][col] != 0U;
          if (front) continue;
        }
        g_cram[sy][col] = s->source == SEGA_SMS_VSPRITE_VRAM ? (uint8_t)(f->lines[sy].cram[16U + index] & 63U) : (uint8_t)(p->sprite_colours[index] & 63U);
        if (s->provenance == SEGA_SMS_ACTOR_VERIFIED) {
          if (inside) ++res->vs_verified_picture; else if (sx < 0) ++res->vs_verified_left; else ++res->vs_verified_right;
        } else {
          if (inside) ++res->vs_authored_picture; else if (sx < 0) ++res->vs_authored_left; else ++res->vs_authored_right;
        }
      }
    }
  }
  return SMS_WIDE_OK;
}

static int bound(const SmsModPresentation *p, uint64_t p_sequence, uint64_t sequence) { return p != NULL && p_sequence != 0U && p_sequence == sequence; }

int sms_mod_widescreen_compose(const SmsModPresentation *p, uint64_t p_sequence, const SmsRasterFrame *frame, const uint8_t *framebuffer, uint32_t height, uint64_t sequence, uint8_t *rgb,
                               SmsWideResult *res) {
  const SmsRasterFrame *f = frame != NULL && frame->sequence == sequence && frame->height == height ? frame : NULL;
  const int is_bound = bound(p, p_sequence, sequence);
  uint32_t left = 0U, right = 0U, side, y, x;
  int drew = 0;
  memset(res, 0, sizeof *res);
  res->sequence = sequence;
  res->height = height;
  res->scenery_reason = SMS_WIDE_NO_PRESENTATION;
  res->sprite_reason = SMS_WIDE_NO_PRESENTATION;
  if (height == 0U || height > SMS_FB_MAX_HEIGHT) return 0;
  side = f != NULL ? f->side : 0U;
  if (side > SEGA_SMS_MARGIN_MAX) side = 0U;
  res->side = side;
  if (p != NULL && !is_bound) {
    res->scenery_reason = res->sprite_reason = SMS_WIDE_STALE;
  } else if (is_bound) {
    memcpy(res->scene, p->scene, sizeof res->scene);
    res->declined = p->declined;
    res->decline_reason = p->decline_reason;
    if (p->has_scroll) { /* a legacy picture offset: the legacy composer owns the whole picture (scroll, palette, sprites, overlay); nothing is widened */
      res->scenery_reason = res->sprite_reason = SMS_WIDE_PLACEMENT;
      return 0;
    }
    /* ---- scenery ---- */
    if ((p->declined & SEGA_SMS_COMPONENT_SCENERY) != 0U) res->scenery_reason = SMS_WIDE_DECLINED;
    else if (p->has_scroll) res->scenery_reason = SMS_WIDE_PLACEMENT; /* a legacy picture offset would detach the picture from its world columns */
    else if (frame == NULL) res->scenery_reason = SMS_WIDE_NO_FRAME;
    else if (f == NULL) res->scenery_reason = SMS_WIDE_STALE;
    else if (side == 0U) res->scenery_reason = SMS_WIDE_NO_PLAN;
    else if (p->window_count == 0U) res->scenery_reason = SMS_WIDE_NO_WINDOW;
    else if (p->has_placement && p->margin_px != side) res->scenery_reason = SMS_WIDE_PLACEMENT;
    else {
      left = p->has_placement ? p->left_px : side;
      right = 2U * side - left;
      res->scenery_reason = build_scenery(p, f, height, left, right, res);
      if (res->scenery_reason != SMS_WIDE_OK) {
        left = right = 0U;
        res->scenery_pixels = res->hardware_spill_pixels = res->scenery_pool_pixels = 0U;
      } else {
        res->scenery_pool_pixels = g_pool_pixels;
      }
    }
    res->scenery_served = (uint8_t)(res->scenery_reason == SMS_WIDE_OK);
    if ((p->declined & SEGA_SMS_COMPONENT_HUD) == 0U) {
      uint32_t i;
      for (i = 1U; i <= SMS_MOD_LAYERS_MAX; ++i) {
        if (!p->layers[i].declared) continue;
        if (p->layers[i].with_scenery && !res->scenery_served) ++res->layers_dropped;
        else ++res->layers_composed;
      }
    }
    res->hud_served = (uint8_t)(res->layers_composed != 0U);
  }
  res->left = left;
  res->right = right;
  res->width = SMS_FB_WIDTH + left + right;
  /* the VDP's picture (columns 0..7 of a blanked line are already the served scenery when served) */
  for (y = 0U; y < height; ++y)
    for (x = 0U; x < SMS_FB_WIDTH; ++x) {
      const int keep = res->scenery_served && x < 8U && (f->lines[y].flags & (SMS_RASTER_LEFT_BLANK | SMS_RASTER_DISPLAY)) == (SMS_RASTER_LEFT_BLANK | SMS_RASTER_DISPLAY);
      if (!keep) g_cram[y][left + x] = (uint8_t)(framebuffer[y * SMS_FB_WIDTH + x] & 63U);
    }
  if (res->scenery_served) drew = 1;
  /* ---- virtual sprites ---- */
  if (is_bound) {
    if ((p->declined & SEGA_SMS_COMPONENT_SPRITES) != 0U) res->sprite_reason = SMS_WIDE_DECLINED;
    else if (p->has_scroll) res->sprite_reason = SMS_WIDE_PLACEMENT;
    else if (p->vsprite_count == 0U) res->sprite_reason = SMS_WIDE_OK;
    else res->sprite_reason = draw_vsprites(p, f, height, left, right, res->scenery_served, res);
    res->sprites_served = (uint8_t)(res->sprite_reason == SMS_WIDE_OK && p->vsprite_count != 0U);
    if (res->sprite_reason != SMS_WIDE_OK) res->vs_verified_picture = res->vs_verified_left = res->vs_verified_right = res->vs_authored_picture = res->vs_authored_left = res->vs_authored_right = 0U;
    if (res->vs_verified_picture + res->vs_verified_left + res->vs_verified_right + res->vs_authored_picture + res->vs_authored_left + res->vs_authored_right != 0U) drew = 1;
  }
  /* ---- one conversion (the mod's palette mapping applies to every presented column), then the legacy sprites and fixed overlay over the picture ---- */
  for (y = 0U; y < height; ++y)
    for (x = 0U; x < res->width; ++x) {
      const uint8_t v = g_cram[y][x];
      const uint32_t c = is_bound && p->mapped[v] != 0U ? p->colour[v] : sms_render_rgb888(v);
      uint8_t *d = &rgb[((size_t)y * res->width + x) * 3U];
      d[0] = (uint8_t)(c >> 16U);
      d[1] = (uint8_t)(c >> 8U);
      d[2] = (uint8_t)c;
    }
  if (is_bound) {
    if (p->has_palette || p->sprite_count != 0U || p->has_overlay) drew = 1;
    sms_mod_present_draw_top(p, height, rgb, res->width, left);
  }
  return drew;
}

int sms_mod_widescreen_layers(const SmsModPresentation *p, uint64_t p_sequence, uint64_t sequence, int scenery_served, SvOverlayLayer out[SMS_MOD_LAYERS_MAX]) {
  uint32_t i;
  int n = 0;
  if (!bound(p, p_sequence, sequence) || p->has_scroll || (p->declined & SEGA_SMS_COMPONENT_HUD) != 0U) return 0; /* a legacy picture offset: the legacy composer owns the picture */
  for (i = 1U; i <= SMS_MOD_LAYERS_MAX; ++i) {
    const SmsModLayer *l = &p->layers[i];
    SvOverlayLayer *o;
    if (!l->declared || (l->with_scenery && !scenery_served)) continue;
    o = &out[n++];
    memset(o, 0, sizeof *o);
    o->rgba = &p->layer_rgba[(size_t)l->first * 4U];
    o->w = (int)l->w;
    o->h = (int)l->h;
    o->anchor = (int)l->anchor;
    o->reference = (int)l->reference;
    o->z = (int)l->z;
    o->dx = l->dx;
    o->dy = l->dy;
  }
  return n;
}

void sms_mod_widescreen_blend_layers(const SvOverlayLayer *layers, int count, uint8_t *rgb, const SmsWideResult *res) {
  SvOverlayPlan plan;
  if (count <= 0 || res->width == 0U) return;
  sv_overlay_plan2(layers, count, (int)SMS_FB_WIDTH, (int)res->height, (int)res->left, (int)res->right, &plan);
  sv_overlay_compose(rgb, (int)res->width, (int)res->height, (int)res->width * 3, layers, &plan);
}
