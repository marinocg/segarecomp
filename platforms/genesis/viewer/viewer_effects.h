#ifndef SEGARECOMP_VIEWER_GENESIS_VIEWER_EFFECTS_H
#define SEGARECOMP_VIEWER_GENESIS_VIEWER_EFFECTS_H
/* ADR 0377, ADR 0379: the Genesis half of the presentation effects: extra renders of the frame that just finished, with the planes and the sprites moved by a view shift (frame_extension.h). A shift gives the second eye of a
 * stereo picture, or the picture between the previous frame and this one. Everything here reads the frame's own raster state; the guest never sees any of it. Included by viewer_sdl3.c only (static, one viewer). */
#include <stdlib.h>
#include <string.h>

#include "frame_extension.h"
#include "sv_effects.h"
#include "vdp_render.h"

#define GENESIS_FX_CUT_PX 32        /* a plane or sprite that moves farther than this in one frame was moved, not scrolled: it is shown where it is */
#define GENESIS_FX_NEIGHBOUR_PX 40  /* a sprite that changed its tiles follows the nearest sprite that did not */

typedef struct GenesisFxSprite { int32_t x, y; uint16_t tile; uint8_t w, h, palette, live; } GenesisFxSprite;
/* Where everything was in one finished frame. */
typedef struct GenesisFxMotion {
  uint8_t valid, sprites_ok;
  uint16_t width, height;
  uint16_t plane_w, plane_h;   /* pixels: scroll values are equal modulo these */
  int16_t h[2][GENESIS_VIEW_SHIFT_ROWS];
  int16_t v[2][GENESIS_VIEW_SHIFT_ROWS][GENESIS_VIEW_SHIFT_COLUMNS];
  GenesisFxSprite sprite[GENESIS_SPRITE_SUPPRESS_ENTRIES];
  uint8_t per_column[2];       /* 2-cell vertical scroll on some line */
  GenesisVdpColumnScroll columns;   /* ADR 0380: a provider's values for the groups beside the picture (all zero = none) */
  int32_t left;                /* presented columns left of the picture */
  uint8_t layer_count;
  GenesisCompatLayer layer[GENESIS_COMPAT_LAYERS_MAX];
} GenesisFxMotion;

typedef struct GenesisFxView {   /* one finished picture to present */
  uint8_t *native, *suppressed, *wide;
  uint8_t *rank_native, *rank_suppressed, *rank_wide;   /* ADR 0379: one depth rank per pixel of each of the three, when the volume effect is on */
  int16_t layer_dx[GENESIS_COMPAT_LAYERS_MAX], layer_dy[GENESIS_COMPAT_LAYERS_MAX];
} GenesisFxView;

typedef struct GenesisViewerEffects {
  /* the adapter's request, sampled once per host slice */
  SvStereoMode stereo;
  SvBlendMode blend;
  int depth;
  SvVolumeMode volume;
  uint32_t target_mhz, guest_mhz;
  /* state */
  uint32_t next_offset;
  SvFxPlan plan;
  GenesisFxMotion motion[2];
  unsigned current;
  GenesisFxView view[SV_FX_VIEWS_MAX];
  size_t native_bytes, wide_bytes;   /* what every allocated view holds */
  uint8_t *scratch, *eye;            /* one picture (native or wide) each */
  uint8_t *finished;                 /* the finished frame without the left-out sprites: the renderer keeps only the newest one, and every extra view overwrites it */
  int ready;                         /* views valid for the frame `ready_native_only` / result describes */
  uint8_t have_wide, have_suppressed;
  uint8_t finished_only;             /* the newest frame has no views but its finished pictures may still be blended (fx_finished) */
  uint8_t *flat;                     /* FX_FINISHED_* pictures of `flat_bytes` each */
  size_t flat_bytes;
  GenesisFrameArtifact artifact;
  GenesisVdpViewShift shift;
  GenesisRasterFrameState rank_raster;   /* the frame's state with a palette that spells the ranks */
  uint8_t shim_vram_scratch[GENESIS_VDP_VRAM_BYTES];
  /* the replayed provider decision */
  const GenesisNativeCompat *provider;
  void *provider_state;
  const GenesisExtensionResult *shim_result;
  const uint8_t *shim_mask;
  GenesisVdpColumnScroll shim_columns;
  GenesisNativeCompat shim;
  uint8_t shim_overlay[GENESIS_COMPAT_OVERLAY_BYTES];
  GenesisVirtualSpriteSet shim_vsprites;   /* always empty */
  /* the provider's layer images: of the previous frame, and those an in-between picture shows (see fx_layers) */
  uint8_t layers_before[GENESIS_COMPAT_LAYER_BYTES], layers_between[GENESIS_COMPAT_LAYER_BYTES];
  uint8_t use_between;
  uint64_t frames, views, flat_frames;   /* diagnostics */
} GenesisViewerEffects;

static int fx_active(const GenesisViewerEffects *fx) {
  return fx->stereo != SV_STEREO_OFF || fx->blend != SV_BLEND_OFF || fx->volume != SV_VOLUME_OFF || fx->target_mhz != 0U;
}

/* The shortest signed way from `from` to `to` on a circle of `span` pixels. */
static int fx_wrap_delta(int32_t from, int32_t to, unsigned span) {
  int32_t d;
  if (span == 0U) return 0;
  d = (to - from) % (int32_t)span;
  if (d < 0) d += (int32_t)span;
  return d > (int32_t)span / 2 ? (int)(d - (int32_t)span) : (int)d;
}

static void fx_record(GenesisFxMotion *m, const uint8_t *vram, const GenesisRasterFrameState *raster, uint8_t *work) {
  GenesisVdpDisplayGeometry geometry;
  unsigned cells_w = 0U, cells_h = 0U, applied = 0U, order[GENESIS_VDP_SAT_H40_MAX_SPRITES], count = 0U, row, i;
  uint32_t sat = 0U;
  const int journaled = raster->has_vram_journal != 0U && raster->vram_write_count <= GENESIS_RASTER_VRAM_WRITE_CAPACITY;
  const uint8_t *start = journaled ? raster->vram_start : vram;
  memset(m, 0, sizeof *m);
  if (genesis_vdp_display_geometry(raster->lines[0].registers, &geometry) != 0 || geometry.im2 || geometry.height > GENESIS_VIEW_SHIFT_ROWS || geometry.height > GENESIS_RASTER_MAX_LINES) return;
  if (genesis_vdp_decode_plane_size(raster->lines[0].registers, &cells_w, &cells_h) != 0) return;
  m->width = (uint16_t)geometry.width;
  m->height = (uint16_t)geometry.height;
  m->plane_w = (uint16_t)(cells_w * GENESIS_VDP_TILE_WIDTH);
  m->plane_h = (uint16_t)(cells_h * GENESIS_VDP_TILE_HEIGHT);
  m->sprites_ok = genesis_vdp_sat_base_address(raster->lines[0].registers, &sat) == 0;
  if (journaled) memcpy(work, raster->vram_start, GENESIS_VDP_VRAM_BYTES);
  for (row = 0U; row < geometry.height; ++row) {
    const GenesisRasterLine *line = &raster->lines[row];
    unsigned p, g;
    while (journaled && applied < raster->vram_write_count && (unsigned)raster->vram_writes[applied].line < row) {
      const uint16_t a = raster->vram_writes[applied].address;
      work[a] = raster->vram_writes[applied++].value;
      if (a >= sat && a < sat + GENESIS_SPRITE_SUPPRESS_ENTRIES * GENESIS_VDP_SPRITE_ENTRY_BYTES) m->sprites_ok = 0U;   /* the sprite table changed in the middle of the picture: its entries have no single place */
    }
    for (p = 0U; p < 2U; ++p) {
      const GenesisVdpPlaneSelector plane = p == 0U ? GENESIS_VDP_PLANE_A : GENESIS_VDP_PLANE_B;
      const unsigned groups = genesis_vdp_vscroll_mode_is_2cell(line->registers) ? GENESIS_VIEW_SHIFT_COLUMNS : 1U;
      int32_t value = 0;
      if (groups > 1U) m->per_column[p] = 1U;
      if (genesis_vdp_read_hscroll(journaled ? work : vram, line->registers, plane, row, &value) != 0) return;
      m->h[p][row] = (int16_t)value;
      for (g = 0U; g < GENESIS_VIEW_SHIFT_COLUMNS; ++g) {
        if (g < groups) { value = 0; (void)genesis_vdp_read_vscroll(line->vsram, line->registers, plane, g * 2U, &value); }
        m->v[p][row][g] = (int16_t)value;   /* full-screen scroll: every column has the one value */
      }
    }
  }
  if (m->sprites_ok && genesis_vdp_sat_traverse(start, raster->lines[0].registers, order, &count) == 0) {
    for (i = 0U; i < count; ++i) {
      GenesisVdpSpriteEntry e;
      GenesisFxSprite *s;
      if (order[i] >= GENESIS_SPRITE_SUPPRESS_ENTRIES || genesis_vdp_read_sprite_entry(start, raster->lines[0].registers, order[i], &e) != 0) continue;
      s = &m->sprite[order[i]];
      s->x = e.x; s->y = e.y; s->tile = e.tile_index; s->w = (uint8_t)e.width_cells; s->h = (uint8_t)e.height_cells; s->palette = e.palette; s->live = 1U;
    }
  } else {
    m->sprites_ok = 0U;
  }
  m->valid = 1U;
}

/* How far each sprite of `c` came since `p` (previous minus current place). A sprite is recognised by its tiles, size and palette; one that changed its tiles moves with the nearest one that did not, so the parts of one
 * figure stay together; anything else is shown where it is. */
static void fx_sprite_deltas(const GenesisFxMotion *p, const GenesisFxMotion *c, int16_t dx[GENESIS_SPRITE_SUPPRESS_ENTRIES], int16_t dy[GENESIS_SPRITE_SUPPRESS_ENTRIES]) {
  uint8_t known[GENESIS_SPRITE_SUPPRESS_ENTRIES] = {0}, taken[GENESIS_SPRITE_SUPPRESS_ENTRIES] = {0};
  unsigned i, j;
  memset(dx, 0, GENESIS_SPRITE_SUPPRESS_ENTRIES * sizeof dx[0]);
  memset(dy, 0, GENESIS_SPRITE_SUPPRESS_ENTRIES * sizeof dy[0]);
  if (!p->sprites_ok || !c->sprites_ok) return;
  for (i = 0U; i < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++i) {
    const GenesisFxSprite *s = &c->sprite[i];
    int32_t best = INT32_MAX;
    unsigned at = 0U;
    if (!s->live) continue;
    for (j = 0U; j < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++j) {
      const GenesisFxSprite *q = &p->sprite[j];
      const int32_t ax = q->x > s->x ? q->x - s->x : s->x - q->x, ay = q->y > s->y ? q->y - s->y : s->y - q->y;
      if (!q->live || taken[j] || q->tile != s->tile || q->w != s->w || q->h != s->h || q->palette != s->palette || ax > GENESIS_FX_CUT_PX || ay > GENESIS_FX_CUT_PX) continue;
      if (ax + ay < best) { best = ax + ay; at = j; }
    }
    if (best == INT32_MAX) continue;
    taken[at] = 1U;
    known[i] = 1U;
    dx[i] = (int16_t)(p->sprite[at].x - s->x);
    dy[i] = (int16_t)(p->sprite[at].y - s->y);
  }
  for (i = 0U; i < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++i) {
    const GenesisFxSprite *s = &c->sprite[i];
    int32_t best = GENESIS_FX_NEIGHBOUR_PX + 1;
    if (!s->live || known[i]) continue;
    for (j = 0U; j < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++j) {
      const GenesisFxSprite *q = &c->sprite[j];
      const int32_t ax = q->x > s->x ? q->x - s->x : s->x - q->x, ay = q->y > s->y ? q->y - s->y : s->y - q->y;
      const int32_t d = ax > ay ? ax : ay;
      if (known[j] && d < best) { best = d; dx[i] = dx[j]; dy[i] = dy[j]; }
    }
  }
}

/* `d` * (1 - phase), rounded to the nearest pixel. */
static int fx_part(int d, uint32_t phase) {
  const int64_t v = (int64_t)d * (int64_t)(65536U - phase);
  return (int)(v >= 0 ? (v + 32768) >> 16 : -((-v + 32768) >> 16));
}

/* The vertical scroll of the plane column that is under group `g` of row `row` in `c`, as it was in `p` (0 = unknown). The groups are numbered from the edge of the screen: when the scroll passes a multiple of 16 the same
 * column of the plane has another number (ADR 0380). `dh` = the horizontal scroll of `p` minus that of `c`. */
static int fx_column_before(const GenesisFxMotion *p, const GenesisFxMotion *c, unsigned pl, unsigned row, int g, int dh, int32_t *value) {
  const int32_t hc = (int32_t)c->h[pl][row] + 4096, hp = hc + dh;   /* positive: the division rounds down */
  const int at = g + (int)(hp / 16 - hc / 16), known = at - GENESIS_VDP_COLUMN_FIRST;
  if (at >= 0 && at < (int)(p->width / 16U)) { *value = p->v[pl][row][at]; return 1; }
  if (known < 0 || known >= GENESIS_VDP_COLUMN_COUNT || p->columns.have[pl][known] == 0U) return 0;
  *value = p->columns.value[pl][known];
  return 1;
}
static int fx_dv_part(const GenesisFxMotion *c, int32_t now, int32_t before, uint32_t phase) {
  const int dv = fx_wrap_delta(now, before, c->plane_h);
  return dv > GENESIS_FX_CUT_PX || dv < -GENESIS_FX_CUT_PX ? 0 : fx_part(dv, phase);
}
/* A provider's column values for an in-between picture: each column of the plane on its way, like those of the picture. */
static void fx_columns(GenesisViewerEffects *fx, const GenesisFxMotion *p, const GenesisFxMotion *c, uint32_t phase) {
  unsigned pl;
  int k;
  fx->shim_columns = c->columns;
  if (p == NULL || phase >= 65536U) return;
  for (pl = 0U; pl < 2U; ++pl) {
    const int dh = fx_wrap_delta(c->h[pl][0], p->h[pl][0], c->plane_w);
    int32_t before = 0;
    if (dh > GENESIS_FX_CUT_PX || dh < -GENESIS_FX_CUT_PX) continue;
    for (k = 0; k < GENESIS_VDP_COLUMN_COUNT; ++k)
      if (c->columns.have[pl][k] != 0U && fx_column_before(p, c, pl, 0U, k + GENESIS_VDP_COLUMN_FIRST, dh, &before))
        fx->shim_columns.value[pl][k] = (int16_t)(c->columns.value[pl][k] + fx_dv_part(c, c->columns.value[pl][k], before, phase));
  }
}

/* Builds the shift of one view. `p` NULL = nothing to move from (the first frame, a cut). Returns 0 when nothing moves at all (the view is the finished frame). */
static int fx_build_shift(GenesisVdpViewShift *out, const GenesisFxMotion *p, const GenesisFxMotion *c, uint32_t phase, int plane_b_dx, int sprite_dx,
                          const int16_t sdx[GENESIS_SPRITE_SUPPRESS_ENTRIES], const int16_t sdy[GENESIS_SPRITE_SUPPRESS_ENTRIES]) {
  int any = plane_b_dx != 0 || sprite_dx != 0;
  unsigned pl, row, g, i;
  memset(out, 0, sizeof *out);
  if (p != NULL && phase < 65536U) {
    const int placed = (int)(p->left - c->left);   /* the picture itself moved inside the wide view: what did not move on the screen must not move here either */
    for (pl = 0U; pl < 2U; ++pl)
      for (row = 0U; row < c->height; ++row) {
        const int dh = fx_wrap_delta(c->h[pl][row], p->h[pl][row], c->plane_w);
        const int x = dh > GENESIS_FX_CUT_PX || dh < -GENESIS_FX_CUT_PX ? 0 : fx_part(dh + placed, phase);
        out->plane_dx[pl][row] = (int16_t)x;
        any |= x != 0;
        for (g = 0U; g < GENESIS_VIEW_SHIFT_COLUMNS; ++g) {
          int32_t before = p->v[pl][row][g];
          const int known = c->per_column[pl] == 0U || p->per_column[pl] == 0U || dh > GENESIS_FX_CUT_PX || dh < -GENESIS_FX_CUT_PX || fx_column_before(p, c, pl, row, (int)g, dh, &before);
          const int y = known ? fx_dv_part(c, c->v[pl][row][g], before, phase) : 0;
          out->plane_dy[pl][row][g] = (int16_t)y;
          any |= y != 0;
        }
      }
    for (i = 0U; i < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++i) {
      if (!c->sprite[i].live) continue;
      out->sprite_dx[i] = (int16_t)fx_part(sdx[i] + placed, phase);
      out->sprite_dy[i] = (int16_t)fx_part(sdy[i], phase);
      any |= out->sprite_dx[i] != 0 || out->sprite_dy[i] != 0;
    }
  }
  for (row = 0U; row < GENESIS_VIEW_SHIFT_ROWS; ++row) out->plane_dx[1][row] = (int16_t)(out->plane_dx[1][row] + plane_b_dx);
  for (i = 0U; i < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++i) out->sprite_dx[i] = (int16_t)(out->sprite_dx[i] + sprite_dx);
  return any;
}

/* Motion between the two frames may be shown only when most of the picture scrolled: a new screen, a new room or a camera jump is a cut. */
static int fx_continuous(const GenesisFxMotion *p, const GenesisFxMotion *c) {
  unsigned pl, row, cuts = 0U;
  const int placed = (int)(p->left - c->left);
  if (!p->valid || !c->valid || p->width != c->width || p->height != c->height || p->plane_w != c->plane_w || p->plane_h != c->plane_h || placed > GENESIS_FX_CUT_PX || placed < -GENESIS_FX_CUT_PX) return 0;
  for (pl = 0U; pl < 2U; ++pl)
    for (row = 0U; row < c->height; ++row) {
      const int dh = fx_wrap_delta(c->h[pl][row], p->h[pl][row], c->plane_w);
      int32_t before = p->v[pl][row][0];
      int dv;
      if (c->per_column[pl] != 0U && p->per_column[pl] != 0U && dh <= GENESIS_FX_CUT_PX && dh >= -GENESIS_FX_CUT_PX && !fx_column_before(p, c, pl, row, 0, dh, &before)) before = c->v[pl][row][0];
      dv = fx_wrap_delta(c->v[pl][row][0], before, c->plane_h);
      cuts += dh > GENESIS_FX_CUT_PX || dh < -GENESIS_FX_CUT_PX || dv > GENESIS_FX_CUT_PX || dv < -GENESIS_FX_CUT_PX;
    }
  return cuts * 2U < (unsigned)c->height;
}

/* ---- the provider's answers for this frame, replayed: `prepare` and `hud` are asked once per frame only (they advance the provider's own state); its scenery is a pure lookup and is forwarded ---- */
static void fx_shim_prepare(void *state, const GenesisCompatFrame *frame, GenesisCompatDecision *out) {
  const GenesisViewerEffects *fx = (const GenesisViewerEffects *)state;
  const GenesisExtensionResult *r = fx->shim_result;
  (void)frame;
  out->accepted = r->compat_accepted;
  out->reason = r->compat_reason;
  out->left_px = (int32_t)r->side + r->shift;
  out->has_left_px = 1U;
  genesis_vdp_sprite_suppress_set(fx->shim_mask);
  genesis_vdp_column_scroll_set(&fx->shim_columns);
}
static int fx_shim_scenery(void *state, unsigned plane, unsigned row, int x, int hscroll, int vscroll, uint16_t *word) {
  const GenesisViewerEffects *fx = (const GenesisViewerEffects *)state;
  return fx->provider->scenery_word(fx->provider_state, plane, row, x, hscroll, vscroll, word);
}
static int fx_shim_hud(void *state, GenesisCompatOverlay *out) {   /* the overlay itself is the finished frame's; this only says that the replacement of the left-out sprites exists */
  (void)state;
  out->width = 1U;
  out->height = 1U;
  return 1;
}

/* A panel a provider draws over the margins (a curtain at the end of a stage) is one column narrower the moment the stage slid away, while an in-between picture still shows the stage where it was. Such a picture keeps
 * every solid column (opaque on all rows) the previous frame's image had: the panel leaves with the stage, never before it. A HUD has no solid columns and is always the finished frame's. */
static void fx_layers(GenesisViewerEffects *fx, const GenesisFxMotion *p, const GenesisFxMotion *c, const uint8_t *now) {
  unsigned k, x, y;
  fx->use_between = 0U;
  if (now == NULL) return;
  for (k = 0U; k < c->layer_count && k < p->layer_count; ++k) {
    const GenesisCompatLayer *a = &p->layer[k], *b = &c->layer[k];
    const size_t bytes = (size_t)b->width * b->height * 4U, stride = (size_t)b->width * 4U;
    const uint8_t *before = fx->layers_before + a->offset;
    if (b->height < 64U || a->width != b->width || a->height != b->height || a->anchor != b->anchor || a->reference != b->reference || a->z != b->z || a->dx != b->dx || a->dy != b->dy || a->has_clip != 0U || b->has_clip != 0U ||
        (size_t)a->offset + bytes > GENESIS_COMPAT_LAYER_BYTES || (size_t)b->offset + bytes > GENESIS_COMPAT_LAYER_BYTES) continue;
    for (x = 0U; x < b->width; ++x) {
      int solid = 1, already = 1;
      for (y = 0U; y < b->height && solid; ++y) solid = before[(size_t)y * stride + (size_t)x * 4U + 3U] == 0xFFU;
      if (!solid) continue;
      for (y = 0U; y < b->height && already; ++y) already = now[b->offset + (size_t)y * stride + (size_t)x * 4U + 3U] == 0xFFU;
      if (already) continue;
      if (!fx->use_between) { memcpy(fx->layers_between, now, GENESIS_COMPAT_LAYER_BYTES); fx->use_between = 1U; }
      for (y = 0U; y < b->height; ++y) {
        uint8_t *d = fx->layers_between + b->offset + (size_t)y * stride + (size_t)x * 4U;
        if (d[3] != 0xFFU) memcpy(d, before + (size_t)y * stride + (size_t)x * 4U, 4U);
      }
    }
  }
}

static int fx_reserve(GenesisViewerEffects *fx, unsigned views, size_t native, size_t wide) {
  unsigned i;
  if (native > fx->native_bytes || wide > fx->wide_bytes || fx->scratch == NULL) {
    for (i = 0U; i < SV_FX_VIEWS_MAX; ++i) { free(fx->view[i].native); memset(&fx->view[i], 0, sizeof fx->view[i]); }
    free(fx->scratch);
    if (native > fx->native_bytes) fx->native_bytes = native;
    if (wide > fx->wide_bytes) fx->wide_bytes = wide;
    fx->scratch = (uint8_t *)malloc(2U * (fx->native_bytes + fx->wide_bytes) + fx->native_bytes);
    fx->eye = fx->scratch != NULL ? fx->scratch + fx->native_bytes + fx->wide_bytes : NULL;
    fx->finished = fx->scratch != NULL ? fx->eye + fx->native_bytes + fx->wide_bytes : NULL;
    if (fx->scratch == NULL) { fx->native_bytes = fx->wide_bytes = 0U; return -1; }
  }
  for (i = 0U; i < views; ++i) {
    GenesisFxView *v = &fx->view[i];
    if (v->native != NULL) continue;
    v->native = (uint8_t *)malloc(2U * fx->native_bytes + fx->wide_bytes + (2U * fx->native_bytes + fx->wide_bytes) / 3U);
    if (v->native == NULL) return -1;
    v->suppressed = v->native + fx->native_bytes;
    v->wide = v->suppressed + fx->native_bytes;
    v->rank_native = v->wide + fx->wide_bytes;
    v->rank_suppressed = v->rank_native + fx->native_bytes / 3U;
    v->rank_wide = v->rank_suppressed + fx->native_bytes / 3U;
  }
  return 0;
}

static int fx_rgb(const GenesisFrameArtifact *a, uint8_t *out) {
  const unsigned w = GENESIS_FRAME_ARTIFACT_WIDTH(a), h = GENESIS_FRAME_ARTIFACT_HEIGHT(a);
  unsigned y;
  for (y = 0U; y < h; ++y) if (genesis_vdp_frame_row_rgb888(a, y, out + (size_t)y * w * 3U) != 0) return -1;
  return 0;
}

static void fx_smooth(GenesisViewerEffects *fx, uint8_t *picture, unsigned w, unsigned h) {
  if (fx->blend == SV_BLEND_OFF || picture == NULL) return;
  memcpy(fx->scratch, picture, (size_t)w * h * 3U);
  (void)sv_fx_blend(fx->scratch, picture, (int)w, (int)h, (size_t)w * 3U, fx->blend);
}

/* The pictures the host may choose from for a frame that is presented as it was finished. */
enum { FX_FINISHED_NATIVE = 0, FX_FINISHED_REPLACED, FX_FINISHED_ACTORS, FX_FINISHED_WIDE, FX_FINISHED_UNREPLACED, FX_FINISHED_COUNT };

/* Room for the blended copies of one frame; 0 = the frame is to be shown unblended (nothing to blend, or no memory). */
static int fx_finished_begin(GenesisViewerEffects *fx, size_t bytes) {
  const int wanted = fx->finished_only != 0U && fx->blend != SV_BLEND_OFF;
  fx->finished_only = 0U;
  if (!wanted || bytes == 0U) return 0;
  if (bytes > fx->flat_bytes) {
    uint8_t *grown = (uint8_t *)malloc(bytes * (size_t)FX_FINISHED_COUNT);
    if (grown == NULL) return 0;
    free(fx->flat);
    fx->flat = grown;
    fx->flat_bytes = bytes;
  }
  return 1;
}

/* The blended copy of one finished picture (`pitch` * `h` bytes, within what fx_finished_begin made room for). The renderer's own picture is not touched. */
static const uint8_t *fx_finished(GenesisViewerEffects *fx, int which, const uint8_t *picture, unsigned w, unsigned h, size_t pitch) {
  uint8_t *out = fx->flat + (size_t)which * fx->flat_bytes;
  if (picture == NULL) return NULL;
  (void)sv_fx_blend(picture, out, (int)w, (int)h, pitch, fx->blend);
  return out;
}

/* One more production of the same extension under the current view shift, into `out`; the provider's answers are replayed. */
static int fx_wide(GenesisViewerEffects *fx, const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster, const GenesisFrameExtension *target, const GenesisExtensionResult *result, uint8_t *out) {
  GenesisFrameExtension t = *target;
  GenesisExtensionResult r;
  memset(&r, 0, sizeof r);
  t.pixels = out;
  t.capacity = fx->wide_bytes;
  t.classes = NULL;
  t.classes_capacity = 0U;
  t.vsprite_set = target->vsprite_set != NULL ? &fx->shim_vsprites : NULL;   /* nothing is submitted, but the renderer places a window band by whether the adapter carries sets (ADR 0353) */
  t.vsprite_compose = NULL;
  t.layer_rgba = NULL;
  if (t.compat != NULL) {
    fx->provider = target->compat;
    fx->provider_state = target->compat_state;
    fx->shim_result = result;
    fx->shim = *target->compat;
    fx->shim.prepare = fx_shim_prepare;
    fx->shim.scenery_word = target->compat->scenery_word != NULL ? fx_shim_scenery : NULL;
    fx->shim.hud = fx_shim_hud;
    t.compat = &fx->shim;
    t.compat_state = fx;
    t.overlay_rgba = fx->shim_overlay;
  }
  return genesis_vdp_produce_extension(vram, raster, &fx->artifact, &t, &r) == 0 && r.side == result->side && r.shift == result->shift && r.pitch == result->pitch && r.sprites_suppressed == result->sprites_suppressed;
}

/* ADR 0379: the depth rank of every pixel of view `v`: the very same renders, by the same code, with a palette in which colour n has red level n. What the renderer writes without asking which layer won (a blanked line,
 * the masked left column) is the backdrop, colour 0 here. */
static void fx_rank_state(GenesisRasterFrameState *out, const GenesisRasterFrameState *raster) {
  unsigned l, i;
  *out = *raster;
  for (l = 0U; l < GENESIS_RASTER_MAX_LINES; ++l) {
    out->lines[l].registers[7] = 0U;
    memset(out->lines[l].cram, 0, sizeof out->lines[l].cram);
    for (i = 1U; i <= GENESIS_VDP_RANK_SPRITE_HIGH; ++i) out->lines[l].cram[i * 2U + 1U] = (uint8_t)(i << 1);
  }
}
static void fx_rank_of(const uint8_t *rgb, uint8_t *ranks, size_t pixels) {
  static int known = 0;
  static uint8_t table[256];   /* red level n of the colour table, by its 8-bit value */
  size_t i;
  if (!known) {
    unsigned n;
    for (n = 0U; n <= GENESIS_VDP_RANK_SPRITE_HIGH; ++n) {
      uint8_t cram[GENESIS_VDP_CRAM_BYTES] = {0};
      GenesisRgb888 c;
      cram[1] = (uint8_t)(n << 1);
      if (genesis_vdp_decode_pixel(cram, 0U, &c) == 0) table[c.r] = (uint8_t)n;
    }
    known = 1;
  }
  for (i = 0U; i < pixels; ++i) ranks[i] = table[rgb[i * 3U]];
}
static int fx_ranks(GenesisViewerEffects *fx, GenesisFxView *v, const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisFrameExtension *target, const GenesisExtensionResult *result, size_t native_px, size_t wide_px, int suppressed) {
  const GenesisFrameArtifact *s;
  int ok;
  fx->shift.ranks = 1U;
  genesis_vdp_view_shift_set(&fx->shift);
  ok = genesis_vdp_produce_frame_raster_undigested(vram, &fx->rank_raster, &fx->artifact) == 0 && fx_rgb(&fx->artifact, fx->eye) == 0;
  if (ok) fx_rank_of(fx->eye, v->rank_native, native_px);
  if (ok && wide_px != 0U) {
    ok = fx_wide(fx, vram, &fx->rank_raster, target, result, fx->eye);
    if (ok) fx_rank_of(fx->eye, v->rank_wide, wide_px);
    if (ok && suppressed) {
      s = genesis_vdp_sprite_suppressed_native();
      ok = s != NULL && fx_rgb(s, fx->eye) == 0;
      if (ok) fx_rank_of(fx->eye, v->rank_suppressed, native_px);
    }
  }
  fx->shift.ranks = 0U;
  genesis_vdp_view_shift_set(NULL);
  return ok;
}

/* Produces every picture of the frame that just finished. `target`/`result` NULL: only the native picture exists (no extension was asked for). Called while the frame's raster state and VRAM are valid. On any failure
 * nothing is ready and the finished frame is presented exactly as without effects. */
static void fx_produce(GenesisViewerEffects *fx, const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster, const GenesisFrameArtifact *native, const GenesisFrameExtension *target,
                       const GenesisExtensionResult *result) {
  GenesisFxMotion *c = &fx->motion[fx->current ^ 1U];
  const GenesisFxMotion *p = &fx->motion[fx->current];
  const int wide = target != NULL && result != NULL && (result->status == GENESIS_EXT_AVAILABLE || result->status == GENESIS_EXT_PARTIAL);
  const unsigned w = GENESIS_FRAME_ARTIFACT_WIDTH(native), h = GENESIS_FRAME_ARTIFACT_HEIGHT(native), total = wide ? w + 2U * result->side : 0U;
  int16_t sdx[GENESIS_SPRITE_SUPPRESS_ENTRIES], sdy[GENESIS_SPRITE_SUPPRESS_ENTRIES];
  const GenesisFrameArtifact *suppressed = wide && result->sprites_suppressed != 0U ? genesis_vdp_sprite_suppressed_native() : NULL;
  int moving, saved = 0, ok = 1, i;
  fx->ready = 0;
  fx->finished_only = 0U;
  ++fx->frames;
  fx_record(c, vram, raster, fx->shim_vram_scratch);
  if (wide) {
    c->left = (int32_t)result->side + result->shift;
    c->layer_count = result->layer_count < GENESIS_COMPAT_LAYERS_MAX ? result->layer_count : (uint8_t)GENESIS_COMPAT_LAYERS_MAX;
    memcpy(c->layer, result->layers, sizeof c->layer);
    if (genesis_vdp_column_scroll() != NULL) c->columns = *genesis_vdp_column_scroll();
  }
  fx->current ^= 1U;
  if (!c->valid || w != c->width || h != c->height) { ++fx->flat_frames; return; }   /* interlace: no effects */
  if (wide && result->vsprite.status != 0U) { ++fx->flat_frames; fx->finished_only = 1U; return; }   /* composed virtual sprites belong to the finished frame only: no second view, but its pictures can be blended */
  sv_fx_plan(fx->target_mhz, fx->guest_mhz, &fx->next_offset, &fx->plan);
  moving = fx->target_mhz != 0U && fx_continuous(p, c);
  if (!moving) for (i = 0; i < fx->plan.count; ++i) fx->plan.phase[i] = 65536U;   /* a cut: the new picture, at once and whole */
  if (fx->plan.count < 1) return;   /* cannot happen above the console's rate; below it the plan has one picture */
  if (fx_reserve(fx, (unsigned)fx->plan.count, (size_t)w * h * 3U, (size_t)total * h * 3U) != 0) return;
  if (suppressed != NULL && fx_rgb(suppressed, fx->finished) != 0) return;
  if (fx->volume != SV_VOLUME_OFF) fx_rank_state(&fx->rank_raster, raster);
  fx->use_between = 0U;
  if (moving) fx_sprite_deltas(p, c, sdx, sdy);
  if (moving && wide) fx_layers(fx, p, c, target->layer_rgba);
  for (i = 0; i < fx->plan.count && ok; ++i) {
    GenesisFxView *v = &fx->view[i];
    const uint32_t phase = fx->plan.phase[i];
    int eye;
    unsigned k;
    fx_columns(fx, moving ? p : NULL, c, phase);
    if (i > 0 && !moving) {   /* the same picture again */
      const GenesisFxView *q = &fx->view[0];
      memcpy(v->native, q->native, (size_t)w * h * 3U);
      if (suppressed != NULL) memcpy(v->suppressed, q->suppressed, (size_t)w * h * 3U);
      if (wide) memcpy(v->wide, q->wide, (size_t)total * h * 3U);
      if (fx->volume != SV_VOLUME_OFF) {
        memcpy(v->rank_native, q->rank_native, (size_t)w * h);
        if (suppressed != NULL) memcpy(v->rank_suppressed, q->rank_suppressed, (size_t)w * h);
        if (wide) memcpy(v->rank_wide, q->rank_wide, (size_t)total * h);
      }
      memset(v->layer_dx, 0, sizeof v->layer_dx);
      memset(v->layer_dy, 0, sizeof v->layer_dy);
      continue;
    }
    for (eye = 0; eye < (fx->stereo != SV_STEREO_OFF ? 2 : 1) && ok; ++eye) {
      /* the left eye sees the frame as it is; the right eye sees Plane B farther away and the sprites a little closer than Plane A, which stays on the screen */
      const int moved = fx_build_shift(&fx->shift, moving ? p : NULL, c, phase, eye != 0 ? fx->depth : 0, eye != 0 ? -((fx->depth + 2) / 4) : 0, sdx, sdy);
      uint8_t *native_out = eye == 0 ? v->native : fx->eye, *wide_out = eye == 0 ? v->wide : fx->eye, *supp_out = eye == 0 ? v->suppressed : fx->eye;
      if (!moved) {
        ok = fx_rgb(native, native_out) == 0;
        if (ok && eye == 0) fx_smooth(fx, native_out, w, h);
        if (ok && suppressed != NULL && eye == 0) { memcpy(supp_out, fx->finished, (size_t)w * h * 3U); fx_smooth(fx, supp_out, w, h); }
        if (ok && wide && eye == 0) { memcpy(wide_out, target->pixels, (size_t)total * h * 3U); fx_smooth(fx, wide_out, total, h); }
        if (eye == 0) continue;
      }
      if (wide && !saved) { fx->shim_mask = genesis_vdp_sprite_suppress_save(); saved = 1; }
      genesis_vdp_view_shift_set(&fx->shift);
      ok = ok && genesis_vdp_produce_frame_raster_undigested(vram, raster, &fx->artifact) == 0 && fx_rgb(&fx->artifact, native_out) == 0;
      if (ok) fx_smooth(fx, native_out, w, h);
      if (ok && eye != 0) sv_fx_anaglyph(v->native, native_out, (size_t)w * h, fx->stereo);
      if (ok && wide) {
        ok = fx_wide(fx, vram, raster, target, result, wide_out);
        if (ok) fx_smooth(fx, wide_out, total, h);
        if (ok && eye != 0) sv_fx_anaglyph(v->wide, wide_out, (size_t)total * h, fx->stereo);
        if (ok && suppressed != NULL) {
          const GenesisFrameArtifact *supp_now = genesis_vdp_sprite_suppressed_native();
          ok = supp_now != NULL && fx_rgb(supp_now, supp_out) == 0;
          if (ok) fx_smooth(fx, supp_out, w, h);
          if (ok && eye != 0) sv_fx_anaglyph(v->suppressed, supp_out, (size_t)w * h, fx->stereo);
        }
      }
      genesis_vdp_view_shift_set(NULL);
    }
    if (ok && fx->volume != SV_VOLUME_OFF) {   /* the depth of the picture as the left eye sees it */
      (void)fx_build_shift(&fx->shift, moving ? p : NULL, c, phase, 0, 0, sdx, sdy);
      if (wide && !saved) { fx->shim_mask = genesis_vdp_sprite_suppress_save(); saved = 1; }
      ok = fx_ranks(fx, v, vram, target, result, (size_t)w * h, wide ? (size_t)total * h : 0U, suppressed != NULL);
    }
    /* a provider's layer that slid (a curtain, a marker) slides in between too: same image size and anchor, a small step */
    memset(v->layer_dx, 0, sizeof v->layer_dx);
    memset(v->layer_dy, 0, sizeof v->layer_dy);
    for (k = 0U; moving && k < c->layer_count && k < p->layer_count; ++k) {
      const GenesisCompatLayer *a = &p->layer[k], *b = &c->layer[k];
      const int x = a->dx - b->dx, y = a->dy - b->dy;
      if (a->width != b->width || a->height != b->height || a->anchor != b->anchor || a->reference != b->reference || a->z != b->z || x > GENESIS_FX_CUT_PX || x < -GENESIS_FX_CUT_PX || y > GENESIS_FX_CUT_PX || y < -GENESIS_FX_CUT_PX) continue;
      v->layer_dx[k] = (int16_t)fx_part(x, phase);
      v->layer_dy[k] = (int16_t)fx_part(y, phase);
    }
    ++fx->views;
  }
  genesis_vdp_view_shift_set(NULL);
  if (saved) { genesis_vdp_sprite_suppress_restore(); genesis_vdp_column_scroll_set(&c->columns); }
  if (!ok) { ++fx->flat_frames; return; }
  fx->have_wide = (uint8_t)wide;
  fx->have_suppressed = (uint8_t)(suppressed != NULL);
  fx->ready = 1;
}

/* Keeps this frame's layer images for the next frame's in-between pictures. Called last, whatever became of the frame. */
static void fx_keep_layers(GenesisViewerEffects *fx, const GenesisFrameExtension *target, const GenesisExtensionResult *result) {
  if (fx->target_mhz != 0U && target != NULL && target->layer_rgba != NULL && result != NULL && result->layer_count > 0U) memcpy(fx->layers_before, target->layer_rgba, GENESIS_COMPAT_LAYER_BYTES);
}

static void fx_free(GenesisViewerEffects *fx) {
  unsigned i;
  for (i = 0U; i < SV_FX_VIEWS_MAX; ++i) free(fx->view[i].native);
  free(fx->scratch);
  free(fx->flat);
  fx->scratch = fx->flat = NULL;
  fx->flat_bytes = 0U;
  memset(fx->view, 0, sizeof fx->view);
}
#endif
