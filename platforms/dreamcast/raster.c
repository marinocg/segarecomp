// The software renderer: draws a scene as the PowerVR2 would, a band of lines at a time, each band on any thread. Only one scene at a
// time. Which thread draws what changes nothing in the picture. Not done: modifier volumes, fog, bump maps, mipmap filtering,
// secondary accumulation.
#include "scene.h"
#include <fenv.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { BAND = 32, BANDS = DC_MAX_HEIGHT / BAND };
typedef struct { float z; float c[4]; uint32_t next; uint8_t source, target; } fragment;
static float depth[DC_MAX_HEIGHT][DC_MAX_WIDTH];
static float colour[DC_MAX_HEIGHT][DC_MAX_WIDTH][4];
static uint32_t heads[DC_MAX_HEIGHT][DC_MAX_WIDTH];  // translucent fragments of a dot, latest first; 0 none
static uint32_t stored[DC_MAX_HEIGHT][DC_MAX_WIDTH];
static struct { fragment *list; size_t count, capacity; } fragments[BANDS];  // of a band; without memory for them they are left out
static const dc_scene *drawing;

int dc_draw_ahead;
void (*dc_work)(void (*job)(void *, unsigned), void *argument, unsigned count);
void (*dc_work_wait)(void);

static void packed(float out[4], uint32_t c) {
  for (unsigned k = 0; k < 4; ++k) out[k] = (float)(c >> (24 - 8 * k) & 255u) / 255.0f;
}
static float clamp(float v) { return v > 0 ? v < 1 ? v : 1 : 0; }

static uint32_t texel(const dc_texture *t, uint32_t tsp, int x, int y) {
  const int w = (int)t->width, h = (int)t->height;
  if (tsp >> 16 & 1u) x = x < 0 ? 0 : x >= w ? w - 1 : x;
  else if (tsp >> 18 & 1u) x &= 2 * w - 1, x = x >= w ? 2 * w - 1 - x : x;
  else x &= w - 1;
  if (tsp >> 15 & 1u) y = y < 0 ? 0 : y >= h ? h - 1 : y;
  else if (tsp >> 17 & 1u) y &= 2 * h - 1, y = y >= h ? 2 * h - 1 - y : y;
  else y &= h - 1;
  return t->texels[y * w + x];
}
static void sample(const dc_texture *t, uint32_t tsp, float u, float v, float out[4]) {
  u *= (float)t->width, v *= (float)t->height;
  if (!(u > -1e6f && u < 1e6f && v > -1e6f && v < 1e6f)) u = v = 0;
  if ((tsp >> 13 & 3u) == 0) { packed(out, texel(t, tsp, (int)floorf(u), (int)floorf(v))); return; }
  u -= 0.5f, v -= 0.5f;
  const float fu = floorf(u), fv = floorf(v), a = u - fu, b = v - fv;
  const int x = (int)fu, y = (int)fv;
  float c[4][4];
  for (int k = 0; k < 4; ++k) packed(c[k], texel(t, tsp, x + (k & 1), y + (k >> 1)));
  for (unsigned k = 0; k < 4; ++k) out[k] = (c[0][k] * (1 - a) + c[1][k] * a) * (1 - b) + (c[2][k] * (1 - a) + c[3][k] * a) * b;
}

static int passes(unsigned how, float z, float there) {
  switch (how) {
    case 0: return 0;
    case 1: return z < there;
    case 2: return z == there;
    case 3: return z <= there;
    case 4: return z > there;
    case 5: return z != there;
    case 6: return z >= there;
    default: return 1;
  }
}

static void factor(unsigned how, const float s[4], const float d[4], int source, float out[4]) {
  for (unsigned k = 0; k < 4; ++k) switch (how) {
    case 0: out[k] = 0; break;
    case 1: out[k] = 1; break;
    case 2: out[k] = source ? d[k] : s[k]; break;
    case 3: out[k] = 1 - (source ? d[k] : s[k]); break;
    case 4: out[k] = s[0]; break;
    case 5: out[k] = 1 - s[0]; break;
    case 6: out[k] = d[0]; break;
    default: out[k] = 1 - d[0]; break;
  }
}
static void blend(float d[4], const float s[4], unsigned source, unsigned target) {
  float a[4], b[4];
  factor(source, s, d, 1, a), factor(target, s, d, 0, b);
  for (unsigned k = 0; k < 4; ++k) d[k] = clamp(s[k] * a[k] + d[k] * b[k]);
}

static fragment *fresh(unsigned band) {  // number 0 is no fragment
  if (fragments[band].count + 2 > fragments[band].capacity) {
    const size_t n = fragments[band].capacity ? 2 * fragments[band].capacity : 4096;
    void *q = n > UINT32_MAX ? NULL : realloc(fragments[band].list, n * sizeof(fragment));
    if (!q) return NULL;
    fragments[band].list = q, fragments[band].capacity = n;
  }
  return fragments[band].list + ++fragments[band].count;
}

static void triangle(const dc_scene *scene, const dc_polygon *g, const dc_vertex *v, unsigned band, int first, int last) {
  const float x0 = v[0].x, y0 = v[0].y, x1 = v[1].x, y1 = v[1].y, x2 = v[2].x, y2 = v[2].y;
  const float top = fminf(y0, fminf(y1, y2)), bottom = fmaxf(y0, fmaxf(y1, y2));
  if (!(bottom > (float)first && top < (float)last)) return;
  const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
  if (!(area > 1e-6f || area < -1e-6f)) return;
  const float inverse = 1 / area;
  const float left = fminf(x0, fminf(x1, x2)), right = fmaxf(x0, fmaxf(x1, x2));
  if (!(right > 0 && left < (float)scene->width)) return;
  int from_x = (int)ceilf(fmaxf(left, 0) - 0.5f), to_x = (int)ceilf(fminf(right, (float)scene->width) - 0.5f);
  int from_y = (int)ceilf(fmaxf(top, (float)first) - 0.5f), to_y = (int)ceilf(fminf(bottom, (float)last) - 0.5f);
  if (from_x < g->clip[0]) from_x = g->clip[0];
  if (from_y < g->clip[1]) from_y = g->clip[1];
  if (from_y < first) from_y = first;
  if (to_x > g->clip[2]) to_x = g->clip[2];
  if (to_y > g->clip[3]) to_y = g->clip[3];
  if (to_x > scene->width) to_x = scene->width;
  if (to_y > last) to_y = last;
  const dc_texture *const t = g->texture;
  const int sorted = scene->sorted && g->list == 2;
  const unsigned how = sorted || g->list == 4 ? 6u : g->isp >> 29;
  const int write_depth = !(g->isp >> 26 & 1u);
  const unsigned source = g->tsp >> 29, target = g->tsp >> 26 & 7u;
  // Edges own their points when they run left or up, so that triangles which share one do not both draw it.
  const float sign = area > 0 ? 1.0f : -1.0f;
  const float ex[3] = {(x2 - x1) * sign, (x0 - x2) * sign, (x1 - x0) * sign}, ey[3] = {(y2 - y1) * sign, (y0 - y2) * sign, (y1 - y0) * sign};
  const float ox[3] = {x1, x2, x0}, oy[3] = {y1, y2, y0};
  int owner[3];
  for (unsigned k = 0; k < 3; ++k) owner[k] = ey[k] < 0 || (ey[k] == 0 && ex[k] > 0);
  for (int y = from_y; y < to_y; ++y) {
    const float py = (float)y + 0.5f;
    // About where the line enters and leaves the triangle; the dots there are tested one by one.
    float enter = (float)from_x, leave = (float)to_x;
    for (unsigned k = 0; k < 3; ++k) {
      if (ey[k] == 0) continue;
      const float at = ox[k] + ex[k] * (py - oy[k]) / ey[k];
      if (ey[k] < 0) enter = fmaxf(enter, at - 2);
      else leave = fminf(leave, at + 2);
    }
    if (!(enter < leave)) continue;
    for (int x = (int)enter; x < (int)leave; ++x) {
      const float px = (float)x + 0.5f;
      float w[3];
      int inside = 1;
      for (unsigned k = 0; k < 3; ++k) {
        const float e = ex[k] * (py - oy[k]) - ey[k] * (px - ox[k]);
        if (e < 0 || (e == 0 && !owner[k])) { inside = 0; break; }
        w[k] = e * inverse * sign;
      }
      if (!inside) continue;
      const float z = w[0] * v[0].z + w[1] * v[1].z + w[2] * v[2].z;
      if (!passes(how, z, depth[y][x])) continue;
      const float back = z != 0 ? 1 / z : 1;
      const float a = w[0] * v[0].z * back, b = w[1] * v[1].z * back, c = w[2] * v[2].z * back;
      float s[4];
      if (g->gouraud) for (unsigned k = 0; k < 4; ++k) s[k] = clamp(a * v[0].base[k] + b * v[1].base[k] + c * v[2].base[k]);
      else for (unsigned k = 0; k < 4; ++k) s[k] = clamp(v[2].base[k]);
      if (!(g->tsp >> 20 & 1u)) s[0] = 1;
      if (t) {
        float q[4];
        sample(t, g->tsp, a * v[0].u + b * v[1].u + c * v[2].u, a * v[0].v + b * v[1].v + c * v[2].v, q);
        if (g->tsp >> 19 & 1u) q[0] = 1;
        switch (g->tsp >> 6 & 3u) {
          case 0: for (unsigned k = 0; k < 4; ++k) s[k] = q[k]; break;
          case 1: for (unsigned k = 1; k < 4; ++k) s[k] *= q[k]; s[0] = q[0]; break;
          case 2: for (unsigned k = 1; k < 4; ++k) s[k] = q[k] * q[0] + s[k] * (1 - q[0]); break;
          default: for (unsigned k = 0; k < 4; ++k) s[k] *= q[k]; break;
        }
        if (g->offset)
          for (unsigned k = 1; k < 4; ++k) s[k] = clamp(s[k] + clamp(g->gouraud ? a * v[0].offset[k] + b * v[1].offset[k] + c * v[2].offset[k] : v[2].offset[k]));
      }
      if (g->list == 4) {
        if (s[0] < scene->reference) continue;
        s[0] = 1;
      }
      if (sorted) {
        fragment *f = fresh(band);
        if (!f) continue;
        f->z = z, f->source = (uint8_t)source, f->target = (uint8_t)target, f->next = heads[y][x];
        memcpy(f->c, s, sizeof s);
        heads[y][x] = (uint32_t)fragments[band].count;
        continue;
      }
      if (write_depth) depth[y][x] = z;
      if (g->list == 2) blend(colour[y][x], s, source, target);
      else memcpy(colour[y][x], s, sizeof s);
    }
  }
}

static void resolve(float *c, const fragment *list, uint32_t head) {  // far to near; of equal depth, as sent
  uint32_t order[256];
  unsigned n = 0;
  for (uint32_t k = head; k && n < 256; k = list[k].next) order[n++] = k;
  for (unsigned i = 0; i < n / 2; ++i) { const uint32_t k = order[i]; order[i] = order[n - 1 - i], order[n - 1 - i] = k; }
  for (unsigned i = 1; i < n; ++i) {
    const uint32_t k = order[i];
    unsigned j = i;
    for (; j && list[order[j - 1]].z > list[k].z; --j) order[j] = order[j - 1];
    order[j] = k;
  }
  for (unsigned i = 0; i < n; ++i) blend(c, list[order[i]].c, list[order[i]].source, list[order[i]].target);
}

static void background(const dc_scene *scene, int first, int last) {
  const dc_vertex *v = scene->back;
  const dc_texture *t = scene->back_polygon.texture;
  // One texture over the whole picture, by the plane through the three corners.
  const float area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
  for (int y = first; y < last; ++y)
    for (int x = 0; x < scene->width; ++x) {
      depth[y][x] = scene->far, heads[y][x] = 0;
      if (!t || area == 0.0f) { memcpy(colour[y][x], v[2].base, sizeof colour[y][x]); continue; }
      const float px = (float)x + 0.5f - v[0].x, py = (float)y + 0.5f - v[0].y;
      const float s = (px * (v[2].y - v[0].y) - (v[2].x - v[0].x) * py) / area, r = ((v[1].x - v[0].x) * py - px * (v[1].y - v[0].y)) / area;
      sample(t, scene->back_polygon.tsp, v[0].u + s * (v[1].u - v[0].u) + r * (v[2].u - v[0].u), v[0].v + s * (v[1].v - v[0].v) + r * (v[2].v - v[0].v), colour[y][x]);
    }
}

static uint32_t byte_of(float v) { return (uint32_t)(clamp(v) * 255.0f + 0.5f); }
static void store(const dc_target *to, int y, int width) {
  const uint32_t control = to->control;
  for (int x = 0; x < width / to->across; ++x) {
    const float *c = colour[y * to->down][x * to->across];
    const uint32_t a = byte_of(c[0]), r = byte_of(c[1]), g = byte_of(c[2]), b = byte_of(c[3]);
    uint32_t v;
    switch (control & 7u) {
      case 0: v = (control >> 8 & 0x80u) << 8 | r >> 3 << 10 | g >> 3 << 5 | b >> 3; break;
      case 1: v = r >> 3 << 11 | g >> 2 << 5 | b >> 3; break;
      case 2: v = a >> 4 << 12 | r >> 4 << 8 | g >> 4 << 4 | b >> 4; break;
      case 3: v = (uint32_t)(a >= (control >> 16 & 255u)) << 15 | r >> 3 << 10 | g >> 3 << 5 | b >> 3; break;
      case 4: v = r << 16 | g << 8 | b; break;
      default: v = ((control & 7u) == 6 ? a : control >> 8 & 255u) << 24 | r << 16 | g << 8 | b; break;
    }
    stored[y][x] = v;
  }
}

static void draw_band(void *argument, unsigned band) {
  const dc_scene *const scene = argument;
  const int first = (int)band * BAND, last = first + BAND < scene->height ? first + BAND : scene->height;
  fenv_t host;  // the program's own rounding, on its thread
  fegetenv(&host);
  fesetenv(FE_DFL_ENV);
  fragments[band].count = 0;
  background(scene, first, last);
  static const uint8_t order[3] = {0, 4, 2};
  for (unsigned pass = 0; pass < 3; ++pass)
    for (size_t k = 0; k < scene->polygon_count; ++k) {
      const dc_polygon *g = scene->polygons + k;
      if (g->list == order[pass])
        for (uint32_t v = 0; v < g->count; v += 3) triangle(scene, g, scene->vertices + g->first + v, band, first, last);
    }
  if (fragments[band].count)
    for (int y = first; y < last; ++y)
      for (int x = 0; x < scene->width; ++x) if (heads[y][x]) resolve(colour[y][x], fragments[band].list, heads[y][x]);
  for (int y = (first + scene->target.down - 1) / scene->target.down; y * scene->target.down < last; ++y) store(&scene->target, y, scene->width);
  fesetenv(&host);
}

void dc_raster_start(const dc_scene *scene) {
  if (drawing) dc_raster_finish();
  drawing = scene;
  const unsigned bands = (unsigned)(scene->height + BAND - 1) / BAND;
  void *const argument = (void *)(uintptr_t)scene;
  if (dc_work) dc_work(draw_band, argument, bands);
  else for (unsigned band = 0; band < bands; ++band) draw_band(argument, band);
}
const uint32_t *dc_raster_finish(void) {
  if (drawing && dc_work) dc_work_wait();
  drawing = NULL;
  return stored[0];
}
