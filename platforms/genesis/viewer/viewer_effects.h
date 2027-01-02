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
#define GENESIS_FX_NEIGHBOUR_PX 40  /* a sprite that changed its tiles follows a sprite that did not, this near at most */

#define GENESIS_FX_SUDDEN_PX 6      /* a part that seems to change its speed by more than this at once was put elsewhere in a new pose: what it did is not believed until the next frame repeats it */
#define GENESIS_FX_CARRY_FRAMES 6   /* so many frames in a row a figure that changes its tiles keeps the speed it had */

typedef struct GenesisFxSprite {
  int32_t x, y;
  uint16_t tile;
  uint8_t w, h, palette, flip, live;
  /* how it came here from the frame before (previous minus current place): `dx` / `dy` as it is shown, `raw_dx` / `raw_dy` as the one sprite with the same picture says,
   * `old_dx` / `old_dy` the same one frame earlier (many games move things every second frame) */
  uint8_t known, has_raw, carried, standing;   /* `standing`: it moved with plane `standing` - 1, which did move */
  int16_t dx, dy, raw_dx, raw_dy, old_dx, old_dy;
} GenesisFxSprite;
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
  uint8_t wide;                /* `beside` is of this frame */
  /* fx_record clears everything before these two */
  uint8_t vram[GENESIS_VDP_VRAM_BYTES];   /* as it was when the frame was finished */
  GenesisVdpBeside beside;                /* written while the frame's extension was produced (fx_beside) */
} GenesisFxMotion;

typedef struct GenesisFxView {   /* one finished picture to present */
  uint8_t *native, *suppressed, *wide;
  uint8_t *rank_native, *rank_suppressed, *rank_wide;   /* ADR 0379: one depth rank per pixel of each of the three, when the volume effect is on */
  int16_t layer_dx[GENESIS_COMPAT_LAYERS_MAX], layer_dy[GENESIS_COMPAT_LAYERS_MAX];
} GenesisFxView;

/* The pictures of one frame, whole: nothing in here is touched while the next frame is made (ADR 0436). */
typedef struct GenesisFxPictures {
  SvFxPlan plan;
  GenesisFxView view[SV_FX_VIEWS_MAX];
  size_t native_bytes, wide_bytes;   /* what every allocated view holds */
  uint8_t have_wide, have_suppressed, have_ranks;
  uint8_t use_between;
  uint8_t layers[GENESIS_COMPAT_LAYER_BYTES], layers_between[GENESIS_COMPAT_LAYER_BYTES];   /* `layers`: filled by fx_take, when a later picture needs them */
  uint8_t overlay[GENESIS_COMPAT_OVERLAY_BYTES];
} GenesisFxPictures;

typedef struct GenesisViewerEffects {
  /* the adapter's request, sampled once per host slice */
  SvStereoMode stereo;
  SvBlendMode blend;
  int depth;
  SvVolumeMode volume;
  uint32_t target_mhz, guest_mhz;
  /* state */
  uint32_t next_offset;
  GenesisFxPictures set[2];
  GenesisFxPictures *made, *shown;   /* the frame being produced, and the one on its way to the screen: the guest finishes a frame while most pictures of the one before it are still to be shown */
  /* called between two renders, so that pictures that fall due while a frame's are being made are not held back until the last one is done (NULL = nobody waits) */
  void (*service)(void *ctx);
  void *service_ctx;
  GenesisFxMotion motion[2];
  unsigned current;
  size_t scratch_native, scratch_wide;
  uint8_t *scratch, *eye;            /* one picture (native or wide) each */
  uint8_t *finished;                 /* the finished frame without the left-out sprites: the renderer keeps only the newest one, and every extra view overwrites it */
  int ready;                         /* views valid for the frame `ready_native_only` / result describes */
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
  uint8_t layers_before[GENESIS_COMPAT_LAYER_BYTES];
  uint64_t frames, views, flat_frames;   /* diagnostics */
} GenesisViewerEffects;

static void fx_init(GenesisViewerEffects *fx) { fx->made = &fx->set[0]; fx->shown = &fx->set[1]; }

/* The pictures just made are the ones to show from now on; the next frame is made in the other set. `layers` / `overlay`: the finished frame's images, kept with its pictures because the producer reuses that storage (NULL = none). */
static void fx_take(GenesisViewerEffects *fx, const uint8_t *layers, const uint8_t *overlay) {
  GenesisFxPictures *now = fx->made;
  fx->made = fx->shown;
  fx->shown = now;
  fx->ready = 0;
  if (now->plan.count < 2) return;   /* shown at once */
  if (layers != NULL) memcpy(now->layers, layers, sizeof now->layers);
  if (overlay != NULL) memcpy(now->overlay, overlay, sizeof now->overlay);
}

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

/* Where the extension of the frame that is being finished is to record its cells. */
static GenesisVdpBeside *fx_beside(GenesisViewerEffects *fx) { return &fx->motion[fx->current ^ 1U].beside; }

static void fx_record(GenesisFxMotion *m, const uint8_t *vram, const GenesisRasterFrameState *raster, uint8_t *work) {
  GenesisVdpDisplayGeometry geometry;
  unsigned cells_w = 0U, cells_h = 0U, applied = 0U, order[GENESIS_VDP_SAT_H40_MAX_SPRITES], count = 0U, row, i;
  uint32_t sat = 0U;
  const int journaled = raster->has_vram_journal != 0U && raster->vram_write_count <= GENESIS_RASTER_VRAM_WRITE_CAPACITY;
  const uint8_t *start = journaled ? raster->vram_start : vram;
  memset(m, 0, offsetof(GenesisFxMotion, vram));
  memcpy(m->vram, vram, sizeof m->vram);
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
      s->flip = (uint8_t)((e.h_flip != 0U ? 1U : 0U) | (e.v_flip != 0U ? 2U : 0U));
    }
  } else {
    m->sprites_ok = 0U;
  }
  m->valid = 1U;
}

static int fx_abs(int v) { return v < 0 ? -v : v; }
static int fx_same_picture(const GenesisFxMotion *p, const GenesisFxSprite *q, const GenesisFxMotion *c, const GenesisFxSprite *s) {
  const size_t at = (size_t)s->tile * 32U, bytes = (size_t)s->w * s->h * 32U;
  return q->tile == s->tile && q->w == s->w && q->h == s->h && q->palette == s->palette && q->flip == s->flip && at + bytes <= GENESIS_VDP_VRAM_BYTES && memcmp(p->vram + at, c->vram + at, bytes) == 0;
}
static int fx_off(int x, int y, int px, int py) { return fx_abs(x - px) + fx_abs(y - py); }
static int fx_near(int x, int y, int px, int py) { return fx_abs(x - px) <= GENESIS_FX_SUDDEN_PX && fx_abs(y - py) <= GENESIS_FX_SUDDEN_PX; }
/* How far plane `pl` came under a sprite (previous minus current place). */
static void fx_scenery(const GenesisFxMotion *p, const GenesisFxMotion *c, const GenesisFxSprite *s, unsigned pl, int *x, int *y) {
  const int32_t middle = s->y + 4 * s->h;
  const unsigned row = middle < 0 ? 0U : middle >= (int32_t)c->height ? c->height - 1U : (unsigned)middle;
  *x = fx_wrap_delta(c->h[pl][row], p->h[pl][row], c->plane_w);
  *y = fx_wrap_delta(p->v[pl][row][0], c->v[pl][row][0], c->plane_h);
}
/* The plane (1 = A, 2 = B) a move is the one of, or 0: what stands in the scenery moves with it, however suddenly the camera does. */
static unsigned fx_with_scenery(const GenesisFxMotion *p, const GenesisFxMotion *c, const GenesisFxSprite *s, int dx, int dy) {
  unsigned pl;
  for (pl = 0U; pl < 2U; ++pl) {
    int x, y;
    fx_scenery(p, c, s, pl, &x, &y);
    if (fx_abs(x - dx) <= 1 && fx_abs(y - dy) <= 1) return pl + 1U;
  }
  return 0U;
}
/* The pixels between two sprites, 0 = they touch or overlap; `q` is taken at `qx` / `qy`. */
static int fx_gap(const GenesisFxSprite *s, const GenesisFxSprite *q, int32_t qx, int32_t qy) {
  const int32_t x = qx > s->x ? qx - s->x - 8 * s->w : s->x - qx - 8 * q->w, y = qy > s->y ? qy - s->y - 8 * s->h : s->y - qy - 8 * q->h;
  return (int)(x > y ? (x > 0 ? x : 0) : (y > 0 ? y : 0));
}

/* The sprite of `p` in the same place of the same figure, drawn anew: the same tiles by number, size, palette and flips, whatever they hold now; NULL = none. */
static const GenesisFxSprite *fx_redrawn(const GenesisFxMotion *p, const GenesisFxSprite *s) {
  const GenesisFxSprite *found = NULL;
  int best = INT32_MAX;
  unsigned j;
  for (j = 0U; j < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++j) {
    const GenesisFxSprite *q = &p->sprite[j];
    const int x = (int)(q->x - s->x), y = (int)(q->y - s->y);
    if (!q->live || q->tile != s->tile || q->w != s->w || q->h != s->h || q->palette != s->palette || q->flip != s->flip || fx_abs(x) > GENESIS_FX_CUT_PX || fx_abs(y) > GENESIS_FX_CUT_PX) continue;
    if (fx_off(x, y, q->dx, q->dy) < best) { best = fx_off(x, y, q->dx, q->dy); found = q; }
  }
  return found;
}

/* How far each sprite of `c` came since `p` (previous minus current place); kept in `c` for the frame after it. Figures must stay whole, so a move is only believed when it is likely (ADR 0436):
 * - the sprite with the same picture (tiles, their content, size, palette, flips) nearest to where it was going says how far it came, unless that is a sudden change of speed that is not the camera's;
 * - one without such a witness belongs to a figure that changed its pose: it moves with the part it touches that has one, else as far as the same tiles did that were drawn anew, if every part it touches says the same, else as the figure did before (with the scenery, if it stood in it), else with the nearest part that has one;
 * - anything else is shown where it is. */
static void fx_sprite_deltas(const GenesisFxMotion *p, GenesisFxMotion *c, int16_t dx[GENESIS_SPRITE_SUPPRESS_ENTRIES], int16_t dy[GENESIS_SPRITE_SUPPRESS_ENTRIES]) {
  uint8_t taken[GENESIS_SPRITE_SUPPRESS_ENTRIES] = {0}, witness[GENESIS_SPRITE_SUPPRESS_ENTRIES] = {0}, still[GENESIS_SPRITE_SUPPRESS_ENTRIES] = {0};
  unsigned i, j;
  memset(dx, 0, GENESIS_SPRITE_SUPPRESS_ENTRIES * sizeof dx[0]);
  memset(dy, 0, GENESIS_SPRITE_SUPPRESS_ENTRIES * sizeof dy[0]);
  if (!p->sprites_ok || !c->sprites_ok) return;
  for (i = 0U; i < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++i) {   /* what stands still is known first: nothing else may be taken for it */
    const GenesisFxSprite *s = &c->sprite[i], *q = &p->sprite[i];
    still[i] = taken[i] = (uint8_t)(s->live && q->live && s->x == q->x && s->y == q->y && fx_same_picture(p, q, c, s));
  }
  for (i = 0U; i < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++i) {
    GenesisFxSprite *s = &c->sprite[i];
    int best = INT32_MAX;
    unsigned at = 0U;
    s->known = s->has_raw = s->carried = s->standing = 0U;
    s->dx = s->dy = s->raw_dx = s->raw_dy = s->old_dx = s->old_dy = 0;
    if (!s->live) continue;
    if (still[i]) {
      witness[i] = s->known = s->has_raw = 1U;
      s->old_dx = p->sprite[i].raw_dx;
      s->old_dy = p->sprite[i].raw_dy;
      continue;
    }
    for (j = 0U; j < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++j) {
      const GenesisFxSprite *q = &p->sprite[j];
      int off, older;
      if (!q->live || taken[j] || q->tile != s->tile || fx_abs((int)(q->x - s->x)) > GENESIS_FX_CUT_PX || fx_abs((int)(q->y - s->y)) > GENESIS_FX_CUT_PX) continue;
      off = fx_off((int)(q->x - s->x), (int)(q->y - s->y), q->dx, q->dy);
      older = fx_off((int)(q->x - s->x), (int)(q->y - s->y), q->old_dx, q->old_dy);
      if (q->has_raw != 0U && older < off) off = older;
      off += i != j;
      if (off < best && fx_same_picture(p, q, c, s)) { best = off; at = j; }
    }
    if (best == INT32_MAX) continue;
    {
      const GenesisFxSprite *q = &p->sprite[at];
      const int rx = (int)(q->x - s->x), ry = (int)(q->y - s->y);
      const int again = q->has_raw != 0U && (fx_near(rx, ry, q->raw_dx, q->raw_dy) || fx_near(rx, ry, q->old_dx, q->old_dy));
      taken[at] = 1U;
      s->has_raw = 1U;
      s->raw_dx = (int16_t)rx;
      s->raw_dy = (int16_t)ry;
      s->old_dx = q->raw_dx;
      s->old_dy = q->raw_dy;
      if (q->known != 0U && !fx_near(rx, ry, q->dx, q->dy) && !again && fx_with_scenery(p, c, s, rx, ry) == 0U) continue;
      if (rx != 0 || ry != 0) s->standing = (uint8_t)fx_with_scenery(p, c, s, rx, ry);
      witness[i] = s->known = 1U;
      s->dx = (int16_t)rx;
      s->dy = (int16_t)ry;
    }
  }
  for (i = 0U; i < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++i) {
    GenesisFxSprite *s = &c->sprite[i];
    const GenesisFxSprite *from = NULL, *old;
    int best = INT32_MAX;
    if (!s->live || witness[i]) continue;
    for (j = 0U; j < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++j) {   /* the part it touches */
      const GenesisFxSprite *q = &c->sprite[j];
      const int d = fx_abs((int)(q->x - s->x)) + fx_abs((int)(q->y - s->y));
      if (witness[j] && q->palette == s->palette && d < best && fx_gap(s, q, q->x, q->y) <= 1) { best = d; from = q; }
    }
    if (from == NULL && (old = fx_redrawn(p, s)) != NULL) {   /* the figure drawn anew in the same arrangement */
      const int rx = (int)(old->x - s->x), ry = (int)(old->y - s->y);
      int same = 1, others = 0;
      for (j = 0U; j < GENESIS_SPRITE_SUPPRESS_ENTRIES && same; ++j) {
        const GenesisFxSprite *t = &c->sprite[j], *q;
        if (j == i || !t->live || t->palette != s->palette || fx_gap(s, t, t->x, t->y) > 1) continue;
        q = fx_redrawn(p, t);
        same = q != NULL && fx_abs((int)(q->x - t->x) - rx) <= 1 && fx_abs((int)(q->y - t->y) - ry) <= 1;
        ++others;
      }
      if (same && (others > 0 || fx_near(rx, ry, old->dx, old->dy))) {
        s->known = 1U;
        s->dx = (int16_t)rx;
        s->dy = (int16_t)ry;
        if (rx != 0 || ry != 0) s->standing = (uint8_t)fx_with_scenery(p, c, s, rx, ry);
        continue;
      }
    }
    if (from == NULL)
      for (j = 0U; j < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++j) {   /* the figure as it moved before */
        const GenesisFxSprite *q = &p->sprite[j];
        const int32_t qx = q->x - q->dx, qy = q->y - q->dy;
        const int d = fx_abs((int)(qx - s->x)) + fx_abs((int)(qy - s->y));
        if (q->live && q->known != 0U && q->carried < GENESIS_FX_CARRY_FRAMES && q->palette == s->palette && d < best && fx_gap(s, q, qx, qy) <= 1) { best = d; from = q; s->carried = (uint8_t)(q->carried + 1U); }
      }
    if (from == NULL) {
      best = GENESIS_FX_NEIGHBOUR_PX + 1;
      for (j = 0U; j < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++j) {
        const GenesisFxSprite *q = &c->sprite[j];
        const int ax = fx_abs((int)(q->x - s->x)), ay = fx_abs((int)(q->y - s->y)), d = ax > ay ? ax : ay;
        if (witness[j] && d < best) { best = d; from = q; }
      }
    }
    if (from == NULL) continue;
    s->known = 1U;
    s->standing = from->standing;
    s->dx = from->dx;
    s->dy = from->dy;
    if (s->carried != 0U && from->standing != 0U) {   /* it stood in the scenery: it still does */
      int x, y;
      fx_scenery(p, c, s, from->standing - 1U, &x, &y);
      if (fx_abs(x) <= GENESIS_FX_CUT_PX && fx_abs(y) <= GENESIS_FX_CUT_PX) { s->dx = (int16_t)x; s->dy = (int16_t)y; }
    }
  }
  for (i = 0U; i < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++i) {
    dx[i] = c->sprite[i].dx;
    dy[i] = c->sprite[i].dy;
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
  if (c->wide != 0U) out->beside = &c->beside;
  if (p != NULL && phase < 65536U) {
    const int placed = (int)(p->left - c->left);   /* the picture itself moved inside the wide view: what did not move on the screen must not move here either */
    out->before = p->vram;
    if (p->wide != 0U) out->beside_before = &p->beside;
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
  fx->made->use_between = 0U;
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
      if (!fx->made->use_between) { memcpy(fx->made->layers_between, now, GENESIS_COMPAT_LAYER_BYTES); fx->made->use_between = 1U; }
      for (y = 0U; y < b->height; ++y) {
        uint8_t *d = fx->made->layers_between + b->offset + (size_t)y * stride + (size_t)x * 4U;
        if (d[3] != 0xFFU) memcpy(d, before + (size_t)y * stride + (size_t)x * 4U, 4U);
      }
    }
  }
}

static int fx_reserve(GenesisViewerEffects *fx, unsigned views, size_t native, size_t wide) {
  GenesisFxPictures *m = fx->made;
  unsigned i;
  if (native > fx->scratch_native || wide > fx->scratch_wide || fx->scratch == NULL) {
    free(fx->scratch);
    if (native > fx->scratch_native) fx->scratch_native = native;
    if (wide > fx->scratch_wide) fx->scratch_wide = wide;
    fx->scratch = (uint8_t *)malloc(2U * (fx->scratch_native + fx->scratch_wide) + fx->scratch_native);
    fx->eye = fx->scratch != NULL ? fx->scratch + fx->scratch_native + fx->scratch_wide : NULL;
    fx->finished = fx->scratch != NULL ? fx->eye + fx->scratch_native + fx->scratch_wide : NULL;
    if (fx->scratch == NULL) { fx->scratch_native = fx->scratch_wide = 0U; return -1; }
  }
  if (native > m->native_bytes || wide > m->wide_bytes) {
    for (i = 0U; i < SV_FX_VIEWS_MAX; ++i) { free(m->view[i].native); memset(&m->view[i], 0, sizeof m->view[i]); }
    if (native > m->native_bytes) m->native_bytes = native;
    if (wide > m->wide_bytes) m->wide_bytes = wide;
  }
  for (i = 0U; i < views; ++i) {
    GenesisFxView *v = &m->view[i];
    if (v->native != NULL) continue;
    v->native = (uint8_t *)malloc(2U * m->native_bytes + m->wide_bytes + (2U * m->native_bytes + m->wide_bytes) / 3U);
    if (v->native == NULL) return -1;
    v->suppressed = v->native + m->native_bytes;
    v->wide = v->suppressed + m->native_bytes;
    v->rank_native = v->wide + m->wide_bytes;
    v->rank_suppressed = v->rank_native + m->native_bytes / 3U;
    v->rank_wide = v->rank_suppressed + m->native_bytes / 3U;
  }
  return 0;
}

static int fx_rgb(const GenesisFrameArtifact *a, uint8_t *out) {
  return genesis_vdp_frame_rgb888(a, out, (size_t)GENESIS_FRAME_ARTIFACT_WIDTH(a) * 3U);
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
static int fx_wide(GenesisViewerEffects *fx, const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster, const GenesisFrameExtension *target, const GenesisExtensionResult *result, uint8_t *out, size_t wide_bytes) {
  GenesisFrameExtension t = *target;
  GenesisExtensionResult r;
  memset(&r, 0, sizeof r);
  t.pixels = out;
  t.capacity = wide_bytes;
  t.classes = NULL;
  t.classes_capacity = 0U;
  t.vsprite_set = target->vsprite_set != NULL ? &fx->shim_vsprites : NULL;   /* nothing is submitted, but the renderer places a window band by whether the adapter carries sets (ADR 0353) */
  t.vsprite_compose = NULL;
  t.layer_rgba = NULL;
  t.beside = NULL;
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
    ok = fx_wide(fx, vram, &fx->rank_raster, target, result, fx->eye, fx->scratch_wide);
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
  GenesisFxPictures *made = fx->made;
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
    c->wide = (uint8_t)(target->beside == &c->beside);
    c->layer_count = result->layer_count < GENESIS_COMPAT_LAYERS_MAX ? result->layer_count : (uint8_t)GENESIS_COMPAT_LAYERS_MAX;
    memcpy(c->layer, result->layers, sizeof c->layer);
    if (genesis_vdp_column_scroll() != NULL) c->columns = *genesis_vdp_column_scroll();
  }
  fx->current ^= 1U;
  if (!c->valid || w != c->width || h != c->height) { ++fx->flat_frames; return; }   /* interlace: no effects */
  if (wide && result->vsprite.status != 0U) { ++fx->flat_frames; fx->finished_only = 1U; return; }   /* composed virtual sprites belong to the finished frame only: no second view, but its pictures can be blended */
  sv_fx_plan(fx->target_mhz, fx->guest_mhz, &fx->next_offset, &made->plan);
  moving = fx->target_mhz != 0U && fx_continuous(p, c);
  if (!moving) for (i = 0; i < made->plan.count; ++i) made->plan.phase[i] = 65536U;   /* a cut: the new picture, at once and whole */
  if (made->plan.count < 1) return;   /* cannot happen above the console's rate; below it the plan has one picture */
  if (fx_reserve(fx, (unsigned)made->plan.count, (size_t)w * h * 3U, (size_t)total * h * 3U) != 0) return;
  if (suppressed != NULL && fx_rgb(suppressed, fx->finished) != 0) return;
  if (fx->volume != SV_VOLUME_OFF) fx_rank_state(&fx->rank_raster, raster);
  made->use_between = 0U;
  if (moving) fx_sprite_deltas(p, c, sdx, sdy);
  if (moving && wide) fx_layers(fx, p, c, target->layer_rgba);
  for (i = 0; i < made->plan.count && ok; ++i) {
    GenesisFxView *v = &made->view[i];
    const uint32_t phase = made->plan.phase[i];
    int eye;
    unsigned k;
    if (fx->service != NULL) fx->service(fx->service_ctx);   /* no view shift is set here */
    fx_columns(fx, moving ? p : NULL, c, phase);
    if (i > 0 && !moving) {   /* the same picture again */
      const GenesisFxView *q = &made->view[0];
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
        ok = fx_wide(fx, vram, raster, target, result, wide_out, (size_t)total * h * 3U);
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
  made->have_wide = (uint8_t)wide;
  made->have_suppressed = (uint8_t)(suppressed != NULL);
  made->have_ranks = (uint8_t)(fx->volume != SV_VOLUME_OFF);
  fx->ready = 1;
}

/* Keeps this frame's layer images for the next frame's in-between pictures. Called last, whatever became of the frame. */
static void fx_keep_layers(GenesisViewerEffects *fx, const GenesisFrameExtension *target, const GenesisExtensionResult *result) {
  if (fx->target_mhz != 0U && target != NULL && target->layer_rgba != NULL && result != NULL && result->layer_count > 0U) memcpy(fx->layers_before, target->layer_rgba, GENESIS_COMPAT_LAYER_BYTES);
}

static void fx_free(GenesisViewerEffects *fx) {
  unsigned k, i;
  for (k = 0U; k < 2U; ++k)
    for (i = 0U; i < SV_FX_VIEWS_MAX; ++i) { free(fx->set[k].view[i].native); memset(&fx->set[k].view[i], 0, sizeof fx->set[k].view[i]); }
  free(fx->scratch);
  free(fx->flat);
  fx->scratch = fx->flat = NULL;
  fx->flat_bytes = 0U;
}
#endif
