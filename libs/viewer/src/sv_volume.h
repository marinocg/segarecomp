#ifndef SEGARECOMP_VIEWER_SV_VOLUME_H
#define SEGARECOMP_VIEWER_SV_VOLUME_H
/* ADR 0379: the 3D Volume effect. The adapter says which layer won every pixel of the finished picture (its depth rank); from that alone the layers are rebuilt as solid slabs and drawn by the GPU, far to near: a soft
 * shadow on what lies behind, a side wall receding towards the vanishing point, the layer's own pixels and a rounded light. The front of every layer stays exactly where the game drew it, so nothing in the picture moves:
 * only pixels of layers farther away are covered by a wall or a shadow. Pure helpers first (tested without SDL), then the drawing; included by sv_host.c only. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sv_effects.h"

#define SV_RANK_BACKDROP 0
#define SV_RANK_FIRST_SOLID 2     /* the backdrop and the far plane are the back of the stage */
#define SV_RANK_OVERLAY 7         /* a provider's or the host's own overlay: in front of everything, casts a small shadow, has no side */
#define SV_RANK_COUNT 8

typedef struct SvVolumeLook {
  float recede;      /* how much smaller the back of a plane slab is than its front */
  float shadow_px;   /* shadow offset in source pixels */
  int shadow, light, haze;   /* strengths 0..255 */
} SvVolumeLook;

static inline SvVolumeLook sv_volume_look(SvVolumeMode mode) {
  static const SvVolumeLook look[SV_VOLUME_COUNT] = {{0.0f, 0.0f, 0, 0, 0}, {0.018f, 2.0f, 84, 70, 8}, {0.036f, 3.0f, 108, 104, 18}, {0.064f, 4.5f, 128, 136, 30}};
  return look[(unsigned)mode < (unsigned)SV_VOLUME_COUNT ? mode : SV_VOLUME_OFF];
}
/* Sprites and the far plane's front parts are thinner than the near plane. */
static inline float sv_volume_thickness(int rank) { return rank == 2 || rank == 5 ? 1.0f : (rank == SV_RANK_OVERLAY ? 0.0f : 0.6f); }

/* A single hole whose four neighbours all belong to one nearer layer is that layer's own (a dithered cloud, a mesh): it gets no wall and no light of its own. `out` and `in` must not overlap. */
static inline void sv_volume_close(const uint8_t *in, uint8_t *out, int w, int h) {
  int x, y;
  memcpy(out, in, (size_t)w * (size_t)h);
  for (y = 1; y + 1 < h; ++y)
    for (x = 1; x + 1 < w; ++x) {
      const uint8_t *p = in + (size_t)y * (size_t)w + (size_t)x;
      if (p[1] > *p && p[-1] == p[1] && p[-w] == p[1] && p[w] == p[1]) out[(size_t)y * (size_t)w + (size_t)x] = p[1];
    }
}

/* The rows [y0, y1) a rank has pixels in; y0 >= y1 = none. */
typedef struct SvVolumeRows { int y0[SV_RANK_COUNT], y1[SV_RANK_COUNT]; } SvVolumeRows;

/* Splits the picture into one RGBA image (w * h * 4) per rank from the near plane on, in a single pass: a pixel is opaque in its own rank's image only. The images are transparent on entry. */
static inline void sv_volume_split(const uint8_t *rgb, const uint8_t *rank, int w, int h, uint8_t *const layer[SV_RANK_COUNT], SvVolumeRows *rows) {
  size_t i = 0;
  int x, y, k;
  for (k = 0; k < SV_RANK_COUNT; ++k) { rows->y0[k] = h; rows->y1[k] = 0; }
  for (y = 0; y < h; ++y)
    for (x = 0; x < w; ++x, ++i) {
      uint8_t *d;
      k = rank[i];
      if (k < SV_RANK_FIRST_SOLID) continue;
      d = layer[k] + i * 4u;
      d[0] = rgb[i * 3u]; d[1] = rgb[i * 3u + 1u]; d[2] = rgb[i * 3u + 2u]; d[3] = 255;
      if (y < rows->y0[k]) rows->y0[k] = y;
      rows->y1[k] = y + 1;
    }
}

/* The light images, one RGBA image per rank, in a single pass too: every silhouette is inflated (the height rises over the first `radius[rank]` pixels from its edge) and lit from the upper left: white where the surface
 * faces the light, black where it turns away, transparent where it is flat. The picture's own border is no edge. Radius 0 = no light. The images are transparent on entry; `dist` holds w * h bytes. */
static inline void sv_volume_light(const uint8_t *rank, int w, int h, const uint8_t radius[SV_RANK_COUNT], int strength, uint8_t *dist, uint8_t *const light[SV_RANK_COUNT]) {
  static const uint8_t curve[7][8] = {{0}, {0, 255}, {0, 190, 255}, {0, 150, 225, 255}, {0, 128, 200, 240, 255}, {0, 112, 180, 222, 246, 255}, {0, 102, 164, 208, 236, 250, 255}};
  const ptrdiff_t down = w;
  int x, y;
  size_t i = 0;
  for (y = 0; y < h; ++y)
    for (x = 0; x < w; ++x, ++i) {
      const uint8_t *k = rank + i;
      uint8_t *d = dist + i;
      int m = radius[*k];
      if (m > 0 && x > 0) { const int n = k[-1] == *k ? d[-1] + 1 : 1; if (n < m) m = n; }
      if (m > 1 && y > 0) { const int n = k[-down] == *k ? d[-down] + 1 : 1; if (n < m) m = n; }
      *d = (uint8_t)m;
    }
  for (y = h - 1; y >= 0; --y)
    for (x = w - 1; x >= 0; --x) {
      const uint8_t *k = rank + --i;
      uint8_t *d = dist + i;
      int m = *d;
      if (m > 1 && x + 1 < w) { const int n = k[1] == *k ? d[1] + 1 : 1; if (n < m) m = n; }
      if (m > 1 && y + 1 < h) { const int n = k[down] == *k ? d[down] + 1 : 1; if (n < m) m = n; }
      *d = (uint8_t)m;
    }
  for (y = 0; y < h; ++y)
    for (x = 0; x < w; ++x, ++i) {
      const uint8_t *k = rank + i, *d = dist + i;
      const int r = radius[*k];
      if (r == 0) continue;
      if (r > 1 && *d == r && (x + 1 >= w || d[1] == r) && (y + 1 >= h || d[down] == r) && (x == 0 || d[-1] == r) && (y == 0 || d[-down] == r)) continue;   /* flat */
      {
        const uint8_t *c = curve[r > 6 ? 6 : r];
        const int le = x == 0 ? c[*d] : (k[-1] == *k ? c[d[-1]] : 0), ri = x + 1 >= w ? c[*d] : (k[1] == *k ? c[d[1]] : 0);
        const int up = y == 0 ? c[*d] : (k[-down] == *k ? c[d[-down]] : 0), dn = y + 1 >= h ? c[*d] : (k[down] == *k ? c[d[down]] : 0);
        const int s = ((ri - le) * 5 + (dn - up) * 7) * strength / (12 * 255);   /* > 0: the surface rises away from the light's side, so it faces the light */
        uint8_t *o = light[*k] + i * 4u;
        o[0] = o[1] = o[2] = s > 0 ? 255 : 0;
        o[3] = (uint8_t)(s > 255 ? 255 : (s >= 0 ? s : (s < -255 ? 255 : -s)));
      }
    }
}

/* How many copies make a wall without gaps: one per source pixel it spans at the picture's far corner. */
static inline int sv_volume_steps(float recede, float reach) {
  const int n = (int)(recede * reach) + 1;
  return n < 2 ? 2 : (n > 14 ? 14 : n);
}

#ifdef SV_VOLUME_TYPES
typedef struct SvVolume {
  /* the ranks of the retained frame, as the adapter gave them, and of the picture as it is shown */
  uint8_t *rank_native, *rank_repl, *rank_wide, *rank, *closed, *dist;
  uint8_t *rgb, *probe;              /* a copy of the frame texture; an overlay working buffer */
  uint8_t *image[SV_RANK_COUNT], *shade[SV_RANK_COUNT];   /* the images of the layer and light textures */
  SvVolumeRows rows;                 /* what they hold */
  int have, have_repl, have_wide;    /* the retained frame carries them */
  int ready;                         /* rank / rgb describe the frame texture */
  int dirty;                         /* the solid picture must be drawn again */
  int w, h, scale;
  SvVolumeMode drawn_mode;
  float drawn_vx, drawn_vy;
  uint8_t present[SV_RANK_COUNT];
  SDL_Texture *layer[SV_RANK_COUNT], *light[SV_RANK_COUNT], *rt;
} SvVolume;
#endif

#ifdef SV_VOLUME_DRAW   /* sv_host.c */

static void volume_textures_destroy(SvVolume *o) {
  int k;
  for (k = 0; k < SV_RANK_COUNT; ++k) {
    if (o->layer[k] != NULL) SDL_DestroyTexture(o->layer[k]);
    if (o->light[k] != NULL) SDL_DestroyTexture(o->light[k]);
    o->layer[k] = o->light[k] = NULL;
  }
  if (o->rt != NULL) SDL_DestroyTexture(o->rt);
  o->rt = NULL;
}
static void volume_destroy(SvVolume *o) {
  volume_textures_destroy(o);
  free(o->rgb);
  memset(o, 0, sizeof *o);
}
/* One allocation for the whole session, on the first frame that carries ranks. */
static int volume_reserve(SvVolume *o, size_t native_px, size_t wide_px) {
  uint8_t *m;
  int k;
  if (o->rgb != NULL) return 1;
  m = (uint8_t *)calloc(wide_px * (3u + 3u + 4u + 8u * (SV_RANK_COUNT - SV_RANK_FIRST_SOLID)) + native_px * 2u, 1u);
  if (m == NULL) return 0;
  o->rgb = m; m += wide_px * 3u;
  o->probe = m; m += wide_px * 3u;
  for (k = SV_RANK_FIRST_SOLID; k < SV_RANK_COUNT; ++k) { o->image[k] = m; m += wide_px * 4u; o->shade[k] = m; m += wide_px * 4u; }
  o->rank_wide = m; m += wide_px;
  o->rank = m; m += wide_px;
  o->closed = m; m += wide_px;
  o->dist = m; m += wide_px;
  o->rank_native = m; m += native_px;
  o->rank_repl = m;
  return 1;
}

/* Uploads the rows [y0, y1) of an image; the texture holds nothing visible elsewhere. */
static int volume_upload(SDL_Renderer *r, SDL_Texture **t, const uint8_t *rgba, int w, int h, int y0, int y1, SDL_ScaleMode filter) {
  SDL_Rect rows;
  if (*t == NULL) {
    *t = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
    if (*t == NULL) return 0;
    SDL_SetTextureBlendMode(*t, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(*t, filter);
    y0 = 0; y1 = h;
  }
  rows.x = 0; rows.y = y0; rows.w = w; rows.h = y1 - y0;
  return rows.h <= 0 || SDL_UpdateTexture(*t, &rows, rgba + (size_t)y0 * (size_t)w * 4u, w * 4) ? 1 : 0;
}

/* Draws the solid picture of the whole frame texture into `rt`, `scale` times as large. `vx`, `vy`: the vanishing point in source pixels. */
static int volume_draw(SDL_Renderer *r, SvVolume *o, SDL_Texture *flat, SvVolumeMode mode, int w, int h, int scale, float vx, float vy) {
  const SvVolumeLook look = sv_volume_look(mode);
  SDL_FRect full;
  int k, i;
  if (o->rt != NULL && (o->w != w || o->h != h)) {
    volume_textures_destroy(o);
    for (k = SV_RANK_FIRST_SOLID; k < SV_RANK_COUNT; ++k) { memset(o->image[k], 0, (size_t)o->w * (size_t)o->h * 4u); memset(o->shade[k], 0, (size_t)o->w * (size_t)o->h * 4u); }
    memset(&o->rows, 0, sizeof o->rows);
  }
  if (o->rt != NULL && o->scale != scale) { SDL_DestroyTexture(o->rt); o->rt = NULL; }
  if (o->rt == NULL) {
    o->rt = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, w * scale, h * scale);
    if (o->rt == NULL) return 0;
    SDL_SetTextureBlendMode(o->rt, SDL_BLENDMODE_NONE);
    o->w = w; o->h = h; o->scale = scale;
    o->dirty = 1;
  }
  if (!o->dirty && o->drawn_mode == mode && o->drawn_vx == vx && o->drawn_vy == vy) return 1;
  if (o->dirty || o->drawn_mode != mode) {
    static const uint8_t radius[SV_RANK_COUNT] = {0, 0, 3, 5, 3, 3, 5, 0};
    const SvVolumeRows old = o->rows;
    for (k = SV_RANK_FIRST_SOLID; k < SV_RANK_COUNT; ++k)
      if (old.y1[k] > old.y0[k]) {
        const size_t at = (size_t)old.y0[k] * (size_t)w * 4u, n = (size_t)(old.y1[k] - old.y0[k]) * (size_t)w * 4u;
        memset(o->image[k] + at, 0, n);
        memset(o->shade[k] + at, 0, n);
      }
    sv_volume_close(o->rank, o->closed, w, h);
    sv_volume_split(o->rgb, o->closed, w, h, o->image, &o->rows);
    sv_volume_light(o->closed, w, h, radius, look.light, o->dist, o->shade);
    for (k = SV_RANK_FIRST_SOLID; k < SV_RANK_COUNT; ++k) {   /* the rows used now, and those to be emptied */
      const int had = old.y1[k] > old.y0[k];
      const int y0 = had && old.y0[k] < o->rows.y0[k] ? old.y0[k] : o->rows.y0[k], y1 = had && old.y1[k] > o->rows.y1[k] ? old.y1[k] : o->rows.y1[k];
      o->present[k] = o->rows.y1[k] > o->rows.y0[k];
      if (!o->present[k] && !had) continue;
      if (!volume_upload(r, &o->layer[k], o->image[k], w, h, y0, y1, SDL_SCALEMODE_NEAREST)) return 0;
      if (radius[k] != 0U && !volume_upload(r, &o->light[k], o->shade[k], w, h, y0, y1, SDL_SCALEMODE_LINEAR)) return 0;
    }
  }
  if (!SDL_SetRenderTarget(r, o->rt)) return 0;
  full.x = full.y = 0.0f; full.w = (float)(w * scale); full.h = (float)(h * scale);
  {
    const Uint8 far = (Uint8)(255 - look.haze);
    SDL_SetTextureScaleMode(flat, SDL_SCALEMODE_NEAREST);
    SDL_SetTextureBlendMode(flat, SDL_BLENDMODE_NONE);
    SDL_SetTextureAlphaMod(flat, 255);
    SDL_SetTextureColorMod(flat, far, far, far);
    SDL_RenderTexture(r, flat, NULL, &full);
    SDL_SetTextureColorMod(flat, 255, 255, 255);
  }
  for (k = SV_RANK_FIRST_SOLID; k < SV_RANK_COUNT; ++k) {
    const float recede = look.recede * sv_volume_thickness(k), cx = vx * (float)scale, cy = vy * (float)scale;
    const float rx = vx > (float)w - vx ? vx : (float)w - vx, ry = vy > (float)h - vy ? vy : (float)h - vy;
    const int steps = sv_volume_steps(recede, rx > ry ? rx : ry);
    SDL_Texture *t = o->layer[k];
    if (!o->present[k]) continue;
    {   /* the shadow, where the back of the slab meets what is behind it; five soft taps */
      static const float tap[5][2] = {{0.0f, 0.0f}, {-1.0f, -0.6f}, {1.0f, -0.6f}, {-0.6f, 1.0f}, {0.8f, 1.0f}};
      const float s = 1.0f - recede, off = look.shadow_px * (k == SV_RANK_OVERLAY ? 0.4f : 1.0f) * (float)scale;
      SDL_SetTextureScaleMode(t, SDL_SCALEMODE_LINEAR);
      SDL_SetTextureColorMod(t, 0, 0, 0);
      SDL_SetTextureAlphaMod(t, (Uint8)(look.shadow / 4));
      for (i = 0; i < 5; ++i) {
        SDL_FRect d;
        d.x = cx - cx * s + off * 0.8f + tap[i][0] * (float)scale; d.y = cy - cy * s + off + tap[i][1] * (float)scale; d.w = full.w * s; d.h = full.h * s;
        SDL_RenderTexture(r, t, NULL, &d);
      }
      SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);
      SDL_SetTextureAlphaMod(t, 255);
    }
    for (i = steps; recede > 0.0f && i >= 1; --i) {   /* the side, back to front, a little lighter towards the front */
      const float s = 1.0f - recede * (float)i / (float)steps;
      const Uint8 c = (Uint8)(150 - 70 * i / steps);
      SDL_FRect d;
      d.x = cx - cx * s; d.y = cy - cy * s; d.w = full.w * s; d.h = full.h * s;
      SDL_SetTextureColorMod(t, c, c, c);
      SDL_RenderTexture(r, t, NULL, &d);
    }
    SDL_SetTextureColorMod(t, 255, 255, 255);
    SDL_RenderTexture(r, t, NULL, &full);
    if (o->light[k] != NULL) SDL_RenderTexture(r, o->light[k], NULL, &full);
  }
  SDL_SetRenderTarget(r, NULL);
  o->dirty = 0;
  o->drawn_mode = mode; o->drawn_vx = vx; o->drawn_vy = vy;
  return 1;
}
#endif
#endif
