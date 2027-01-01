// The PowerVR2: what the tile accelerator is sent, drawn when the program starts a render. The lists are kept as sent instead of in
// the chip's own form, so a program that builds or edits object lists in video memory itself is not served. From the Dreamcast/Dev.Box
// System Architecture manual, chapters 3 and 8. Not done: modifier volumes, fog, bump maps, mipmap filtering, secondary accumulation.
#include "machine.h"
#include <stdlib.h>

#define PVR(offset) dc_pvr[(offset) >> 2]

typedef struct { float x, y, z, u, v; float base[4], offset[4]; } vertex;  // colours a r g b, 0 to 1
typedef struct {
  uint32_t isp, tsp, tcw;
  uint8_t list, textured, offset, gouraud;
  uint32_t first, count;  // vertices, three to a triangle
  int clip[4];            // x0 y0 x1 y1, inside only
} polygon;
typedef struct {
  uint32_t key;  // TA_ISP_BASE
  uint64_t age;
  uint8_t *data;
  size_t size, capacity;
} display_list;

static display_list lists[8];
static display_list *current;
static uint64_t ages;
static int open_list;  // the kind of list being sent, or -1
static uint8_t part[64];
static unsigned part_size;

static vertex *vertices;
static size_t vertex_count, vertex_capacity;
static polygon *polygons;
static size_t polygon_count, polygon_capacity;

static void *grow(void *p, size_t *capacity, size_t need, size_t size) {
  if (need <= *capacity) return p;
  size_t n = *capacity ? *capacity : 1024;
  while (n < need) n *= 2;
  void *q = realloc(p, n * size);
  if (!q) sh4_fail(SH4_DEVICE, 0);
  *capacity = n;
  return q;
}

void dc_ta_reset(void) { open_list = -1; part_size = 0; }

static display_list *find(uint32_t key) {
  for (unsigned k = 0; k < 8; ++k) if (lists[k].age && lists[k].key == key) return lists + k;
  return NULL;
}

void dc_ta_init(void) {
  const uint32_t key = PVR(0x128) & 0x7fffffu;
  current = find(key);
  if (!current) {
    current = lists;
    for (unsigned k = 1; k < 8; ++k) if (lists[k].age < current->age) current = lists + k;
  }
  current->key = key;
  current->age = ++ages;
  current->size = 0;
  PVR(0x138) = key;             // TA_ITP_CURRENT
  PVR(0x134) = PVR(0x164);      // TA_NEXT_OPB
  dc_ta_reset();
}

static unsigned polygon_bytes(uint32_t pcw) {
  const unsigned colour = pcw >> 4 & 3u;
  const int volume = (pcw & 0x40u) != 0;
  return colour == 2u && (volume || ((pcw & 8u) && (pcw & 4u))) ? 64 : 32;
}
static unsigned vertex_bytes(uint32_t pcw) {  // of a polygon with this control word
  const int textured = (pcw & 8u) != 0;
  return textured && ((pcw & 0x40u) || (pcw >> 4 & 3u) == 1u) ? 64 : 32;
}

static uint32_t sent_pcw;  // of the polygon being sent
static unsigned need_bytes(uint32_t pcw) {
  switch (pcw >> 29) {
    case 4: {
      const unsigned list = open_list >= 0 ? (unsigned)open_list : pcw >> 24 & 7u;
      return list == 1u || list == 3u ? 32 : polygon_bytes(pcw);
    }
    case 7: {
      if ((sent_pcw >> 29) == 5u || open_list == 1 || open_list == 3) return 64;
      return vertex_bytes(sent_pcw);
    }
    default: return 32;
  }
}

void dc_ta_write(const uint8_t *data, uint32_t bytes) {
  static const uint8_t done[5] = {DC_LIST_OPAQUE, DC_LIST_OPAQUE_MODIFIER, DC_LIST_TRANSLUCENT, DC_LIST_TRANSLUCENT_MODIFIER, DC_LIST_PUNCH_THROUGH};
  while (bytes) {
    const uint32_t room = 32 - (part_size & 31u), n = bytes < room ? bytes : room;
    memcpy(part + part_size, data, n);
    part_size += n, data += n, bytes -= n;
    if (part_size & 31u) return;
    uint32_t pcw;
    memcpy(&pcw, part, 4);
    if (part_size < need_bytes(pcw)) continue;
    const unsigned kind = pcw >> 29;
    if (kind == 4 || kind == 5) {
      if (open_list < 0) open_list = (int)(pcw >> 24 & 7u);
      sent_pcw = pcw;
    } else if (kind == 0) {
      if (open_list < 0) open_list = (int)(pcw >> 24 & 7u);  // an empty list ends as well
      if (open_list < 5) dc_raise_later(done[open_list], 2000);
      open_list = -1;
    }
    if (current) {
      current->data = grow(current->data, &current->capacity, current->size + part_size + 4, 1);
      memcpy(current->data + current->size, part, part_size);
      current->size += part_size;
    }
    part_size = 0;
  }
}

// --- The YUV converter: macroblocks of 4:2:0 in, 4:2:2 textures out -------------------------------------------------------------

static uint8_t yuv[384];
static unsigned yuv_size;
static uint32_t yuv_block;
void dc_yuv_reset(void) { yuv_size = 0, yuv_block = 0, PVR(0x150) = 0; }
void dc_yuv_write(const uint8_t *data, uint32_t bytes) {
  const uint32_t control = PVR(0x14c), wide = (control & 63u) + 1, high = (control >> 8 & 63u) + 1, size = sizeof yuv;
  if (control >> 24 & 1u) sh4_fail(SH4_DEVICE, 0x5f814cu);  // 4:2:2 in
  const uint32_t base = PVR(0x148) & 0x7ffff8u;
  while (bytes) {
    const uint32_t n = bytes < size - yuv_size ? bytes : size - yuv_size;
    memcpy(yuv + yuv_size, data, n);
    yuv_size += n, data += n, bytes -= n;
    if (yuv_size < size) return;
    yuv_size = 0;
    const uint32_t x0 = yuv_block % wide * 16, y0 = yuv_block / wide * 16;
    for (uint32_t y = 0; y < 16; ++y)
      for (uint32_t x = 0; x < 16; x += 2) {
        const uint32_t c = y / 2 * 8 + x / 2;
        const uint8_t *luma = yuv + 128 + (y & 8u) * 16 + (y & 7u) * 8;
        const uint8_t a = luma[x & 8u ? 64 + (x & 7u) : x], b = luma[x & 8u ? 65 + (x & 7u) : x + 1];
        uint8_t *out = dc_vram + ((base + ((y0 + y) * wide * 16 + x0 + x) * 2) & 0x7ffffcu);
        out[0] = yuv[c], out[1] = a, out[2] = yuv[64 + c], out[3] = b;
      }
    PVR(0x150) = ++yuv_block;
    if (yuv_block == wide * high) yuv_block = 0, dc_raise_later(DC_YUV, 1000);
  }
}

// --- Reading the lists -------------------------------------------------------------------------------------------------------------

static float real(const uint8_t *p, unsigned word) { float v; memcpy(&v, p + 4 * word, 4); return v; }
static uint32_t whole(const uint8_t *p, unsigned word) { uint32_t v; memcpy(&v, p + 4 * word, 4); return v; }
static void packed(float out[4], uint32_t c) {
  for (unsigned k = 0; k < 4; ++k) out[k] = (float)(c >> (24 - 8 * k) & 255u) / 255.0f;
}
static void scaled(float out[4], const float face[4], float by) {
  out[0] = face[0];
  for (unsigned k = 1; k < 4; ++k) out[k] = face[k] * by;
}
static void half_uv(vertex *v, uint32_t word) { v->u = sh4_f(word & 0xffff0000u), v->v = sh4_f(word << 16); }

static polygon *add_polygon(uint32_t pcw, unsigned list, const uint8_t *p, const int clip[4]) {
  polygons = grow(polygons, &polygon_capacity, polygon_count + 1, sizeof *polygons);
  polygon *g = polygons + polygon_count++;
  memset(g, 0, sizeof *g);
  g->isp = whole(p, 1), g->tsp = whole(p, 2), g->tcw = whole(p, 3);
  g->list = (uint8_t)list;
  g->textured = (pcw & 8u) != 0, g->offset = (pcw & 4u) != 0, g->gouraud = (pcw & 2u) != 0;
  g->first = (uint32_t)vertex_count;
  memcpy(g->clip, clip, sizeof g->clip);
  return g;
}
static void add_triangle(polygon *g, const vertex *a, const vertex *b, const vertex *c) {
  vertices = grow(vertices, &vertex_capacity, vertex_count + 3, sizeof *vertices);
  vertices[vertex_count++] = *a, vertices[vertex_count++] = *b, vertices[vertex_count++] = *c;
  g->count += 3;
}

static void sprite(polygon *g, const uint8_t *p, const float base[4], const float offset[4]) {
  vertex v[4];
  memset(v, 0, sizeof v);
  for (unsigned k = 0; k < 4; ++k) {
    v[k].x = real(p, 1 + 3 * k), v[k].y = real(p, 2 + 3 * k);
    if (k < 3) v[k].z = real(p, 3 + 3 * k), half_uv(v + k, whole(p, 13 + k));
    memcpy(v[k].base, base, sizeof v[k].base);
    memcpy(v[k].offset, offset, sizeof v[k].offset);
  }
  // The fourth corner lies in the plane of the others.
  const float x1 = v[1].x - v[0].x, y1 = v[1].y - v[0].y, x2 = v[2].x - v[0].x, y2 = v[2].y - v[0].y, x3 = v[3].x - v[0].x, y3 = v[3].y - v[0].y;
  const float area = x1 * y2 - x2 * y1;
  if (area == 0.0f) return;
  const float s = (x3 * y2 - x2 * y3) / area, t = (x1 * y3 - x3 * y1) / area;
  v[3].z = v[0].z + s * (v[1].z - v[0].z) + t * (v[2].z - v[0].z);
  v[3].u = v[0].u + s * (v[1].u - v[0].u) + t * (v[2].u - v[0].u);
  v[3].v = v[0].v + s * (v[1].v - v[0].v) + t * (v[2].v - v[0].v);
  add_triangle(g, v, v + 1, v + 2);
  add_triangle(g, v, v + 2, v + 3);
}

static void read_lists(const display_list *d) {
  vertex_count = polygon_count = 0;
  int list = -1, clip[4] = {0, 0, 4096, 4096};
  uint32_t pcw = 0;
  float face[4] = {1, 1, 1, 1}, face_offset[4] = {0}, base[4] = {0}, offset[4] = {0};
  polygon *g = NULL;
  vertex strip[3];
  unsigned length = 0;
  for (size_t at = 0; at + 32 <= d->size;) {
    const uint8_t *p = d->data + at;
    const uint32_t word = whole(p, 0);
    const unsigned kind = word >> 29;
    const int modifier = list == 1 || list == 3;
    if (kind == 0) { list = -1, g = NULL; at += 32; continue; }
    if (kind == 1) {
      clip[0] = (int)(whole(p, 4) & 63u) * 32, clip[1] = (int)(whole(p, 5) & 15u) * 32;
      clip[2] = ((int)(whole(p, 6) & 63u) + 1) * 32, clip[3] = ((int)(whole(p, 7) & 15u) + 1) * 32;
      at += 32;
      continue;
    }
    if (kind == 4 || kind == 5) {
      if (list < 0) list = (int)(word >> 24 & 7u);
      pcw = word;
      length = 0;
      g = NULL;
      if (list == 1 || list == 3) { at += 32; continue; }
      static const int everything[4] = {0, 0, 4096, 4096};
      g = add_polygon(word, (unsigned)list, p, (word >> 16 & 3u) == 2u ? clip : everything);
      if (kind == 5) packed(base, whole(p, 4)), packed(offset, whole(p, 5)), at += 32;
      else {
        const unsigned bytes = polygon_bytes(word);
        if (at + bytes > d->size) return;
        if ((word >> 4 & 3u) == 2u) {
          const unsigned from = bytes == 64 ? 8 : 4;
          for (unsigned k = 0; k < 4; ++k) face[k] = real(p, from + k), face_offset[k] = bytes == 64 && !(word & 0x40u) ? real(p, 12 + k) : 0;
        }
        at += bytes;
      }
      continue;
    }
    if (kind != 7) { at += 32; continue; }
    const unsigned bytes = modifier || (pcw >> 29) == 5u ? 64 : vertex_bytes(pcw);
    if (at + bytes > d->size) return;
    at += bytes;
    if (!g) continue;
    if ((pcw >> 29) == 5u) { sprite(g, p, base, offset); continue; }
    vertex v;
    memset(&v, 0, sizeof v);
    v.x = real(p, 1), v.y = real(p, 2), v.z = real(p, 3);
    const unsigned colour = pcw >> 4 & 3u;
    const int textured = (pcw & 8u) != 0, volume = (pcw & 0x40u) != 0;
    if (textured) {
      if (pcw & 1u) half_uv(&v, whole(p, 4));
      else v.u = real(p, 4), v.v = real(p, 5);
    }
    if (colour == 0) packed(v.base, whole(p, textured ? 6 : volume ? 4 : 6)), packed(v.offset, whole(p, 7));
    else if (colour == 1) {
      for (unsigned k = 0; k < 4; ++k) v.base[k] = real(p, (textured ? 8 : 4) + k), v.offset[k] = textured ? real(p, 12 + k) : 0;
    } else scaled(v.base, face, real(p, !textured && volume ? 4 : 6)), scaled(v.offset, face_offset, textured ? real(p, 7) : 0);
    if (length < 2) strip[length++] = v;
    else {
      // The third corner gives a flat triangle its colour. Every second triangle turns the other way; nothing here culls by side yet
      // but small ones, so the order does not matter.
      add_triangle(g, strip, strip + 1, &v);
      strip[0] = strip[1], strip[1] = v;
    }
    if (word >> 28 & 1u) length = 0;
  }
}

// --- Textures ----------------------------------------------------------------------------------------------------------------------

static uint32_t c1555(uint32_t c) { const uint32_t r = c >> 10 & 31u, g = c >> 5 & 31u, b = c & 31u; return (c >> 15 ? 0xff000000u : 0) | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2); }
static uint32_t c565(uint32_t c) { const uint32_t r = c >> 11 & 31u, g = c >> 5 & 63u, b = c & 31u; return 0xff000000u | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2); }
static uint32_t c4444(uint32_t c) { return (c >> 12) * 0x11000000u | (c >> 8 & 15u) * 0x110000u | (c >> 4 & 15u) * 0x1100u | (c & 15u) * 0x11u; }
static uint32_t palette(uint32_t k) {
  const uint32_t c = PVR(0x1000 + 4 * (k & 1023u));
  switch (PVR(0x108) & 3u) {
    case 0: return c1555(c & 0xffffu);
    case 1: return c565(c & 0xffffu);
    case 2: return c4444(c & 0xffffu);
    default: return c;
  }
}
static uint32_t limit(int v) { return v < 0 ? 0 : v > 255 ? 255 : (uint32_t)v; }
static uint32_t from_yuv(int y, int u, int v) {
  u -= 128, v -= 128;
  return 0xff000000u | limit(y + v * 11 / 8) << 16 | limit(y - (u * 11 + v * 22) / 32) << 8 | limit(y + u * 110 / 64);
}
static uint32_t spread(uint32_t v) { v = (v | v << 8) & 0xff00ffu, v = (v | v << 4) & 0xf0f0f0fu, v = (v | v << 2) & 0x33333333u; return (v | v << 1) & 0x55555555u; }
static uint32_t twiddled(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
  const uint32_t m = (w < h ? w : h) - 1;
  const uint32_t at = spread(y & m) | spread(x & m) << 1;
  return at + (x / (m + 1) + y / (m + 1)) * (m + 1) * (m + 1);
}

typedef struct { uint32_t tcw, tsp, palette; uint32_t width, height; uint32_t *texels; } texture;
static texture cache[512];
static unsigned cached;

static uint32_t peek16(uint32_t a) { uint16_t v; memcpy(&v, dc_vram + (a & 0x7ffffeu), 2); return v; }

static const texture *load_texture(uint32_t tcw, uint32_t tsp) {
  const uint32_t size_bits = tsp & 63u;
  for (unsigned k = 0; k < cached; ++k) if (cache[k].tcw == tcw && cache[k].tsp == size_bits) return cache + k;
  if (cached == 512) for (unsigned k = 0; k < cached; ++k) free(cache[k].texels);
  if (cached == 512) cached = 0;
  texture *t = cache + cached++;
  t->tcw = tcw, t->tsp = size_bits;
  const uint32_t w = t->width = 8u << (tsp >> 3 & 7u), format = tcw >> 27 & 7u;
  uint32_t h = t->height = 8u << (tsp & 7u);
  const int mipmapped = tcw >> 31 != 0, vq = (tcw >> 30 & 1u) != 0, indexed = format == 5 || format == 6;
  const int linear = !indexed && (tcw >> 26 & 1u);
  if (mipmapped) h = t->height = w;
  uint32_t base = (tcw & 0x1fffffu) << 3;
  const uint32_t stride = linear && (tcw >> 25 & 1u) ? (PVR(0xe4) & 31u) * 32 : w;
  if (!(t->texels = malloc((size_t)w * h * 4))) sh4_fail(SH4_DEVICE, 0);
  ++dc_statistics.textures;
  const uint32_t book = base;
  if (vq) base += 2048;
  if (mipmapped && !linear) {  // smaller ones come first
    uint32_t texels = 0;
    for (uint32_t s = w / 2; s; s /= 2) texels += s * s;
    base += vq ? texels / 4 + 1 : format == 5 ? (texels * 2 + 6) / 4 : format == 6 ? texels + 3 : texels * 2 + 6;
  }
  for (uint32_t y = 0; y < h; ++y)
    for (uint32_t x = 0; x < w; ++x) {
      uint32_t c, raw;
      if (format == 5) {
        const uint32_t at = twiddled(x, y, w, h);
        c = palette((tcw >> 21 & 63u) << 4 | (dc_vram[(base + at / 2) & 0x7fffffu] >> (at & 1u) * 4 & 15u));
      } else if (format == 6) {
        const uint32_t at = twiddled(x, y, w, h);
        c = palette((tcw >> 25 & 3u) << 8 | dc_vram[(base + at) & 0x7fffffu]);
      } else {
        uint32_t other = 0;
        const uint32_t px = format == 3 ? x & ~1u : x;
        if (vq) {
          const uint32_t code = dc_vram[(base + (linear ? y / 2 * (stride / 2) + px / 2 : twiddled(px / 2, y / 2, w / 2, h / 2))) & 0x7fffffu];
          raw = peek16(book + code * 8 + ((px & 1u) << 1 | (y & 1u)) * 2);
          other = peek16(book + code * 8 + (2u | (y & 1u)) * 2);
        } else {
          raw = peek16(base + (linear ? y * stride + px : twiddled(px, y, w, h)) * 2);
          if (format == 3) other = peek16(base + (linear ? y * stride + px + 1 : twiddled(px + 1, y, w, h)) * 2);
        }
        c = format == 1 ? c565(raw) : format == 2 ? c4444(raw) : format == 3 ? from_yuv((int)((x & 1u ? other : raw) >> 8), (int)(raw & 255u), (int)(other & 255u)) : format == 4 ? 0xffffffffu : c1555(raw);
      }
      t->texels[y * w + x] = c;
    }
  return t;
}

static uint32_t texel(const texture *t, uint32_t tsp, int x, int y) {
  const int w = (int)t->width, h = (int)t->height;
  if (tsp >> 16 & 1u) x = x < 0 ? 0 : x >= w ? w - 1 : x;
  else if (tsp >> 18 & 1u) x &= 2 * w - 1, x = x >= w ? 2 * w - 1 - x : x;
  else x &= w - 1;
  if (tsp >> 15 & 1u) y = y < 0 ? 0 : y >= h ? h - 1 : y;
  else if (tsp >> 17 & 1u) y &= 2 * h - 1, y = y >= h ? 2 * h - 1 - y : y;
  else y &= h - 1;
  return t->texels[y * w + x];
}
static void sample(const texture *t, uint32_t tsp, float u, float v, float out[4]) {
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

// --- Drawing -----------------------------------------------------------------------------------------------------------------------

#define MAX_WIDTH 1280
#define MAX_HEIGHT 1024
typedef struct { float z; float c[4]; uint32_t next; uint8_t source, target; } fragment;
static float depth[MAX_WIDTH * MAX_HEIGHT];
static float colour[MAX_WIDTH * MAX_HEIGHT][4];
static uint32_t heads[MAX_WIDTH * MAX_HEIGHT];  // translucent fragments of a pixel, latest first; 0 none
static fragment *fragments;
static size_t fragment_count, fragment_capacity;
static int width, height;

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
static float clamp(float v) { return v > 0 ? v < 1 ? v : 1 : 0; }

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

static void triangle(const polygon *g, const vertex *v, const texture *t, int sorted) {
  const float x0 = v[0].x, y0 = v[0].y, x1 = v[1].x, y1 = v[1].y, x2 = v[2].x, y2 = v[2].y;
  const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
  if (!(area > 1e-6f || area < -1e-6f)) return;
  const float inverse = 1 / area;
  const float left = fminf(x0, fminf(x1, x2)), right = fmaxf(x0, fmaxf(x1, x2)), top = fminf(y0, fminf(y1, y2)), bottom = fmaxf(y0, fmaxf(y1, y2));
  if (!(right > 0 && bottom > 0 && left < (float)width && top < (float)height)) return;
  int from_x = (int)ceilf(fmaxf(left, 0) - 0.5f), to_x = (int)ceilf(fminf(right, (float)width) - 0.5f), from_y = (int)ceilf(fmaxf(top, 0) - 0.5f), to_y = (int)ceilf(fminf(bottom, (float)height) - 0.5f);
  if (from_x < g->clip[0]) from_x = g->clip[0];
  if (from_y < g->clip[1]) from_y = g->clip[1];
  if (to_x > g->clip[2]) to_x = g->clip[2];
  if (to_y > g->clip[3]) to_y = g->clip[3];
  if (to_x > width) to_x = width;
  if (to_y > height) to_y = height;
  const unsigned how = g->list == 2 && sorted ? 6u : g->list == 4 ? 6u : g->isp >> 29;
  const int write_depth = !(g->isp >> 26 & 1u);
  const float reference = (float)(PVR(0x11c) & 255u) / 255.0f;
  // Edges own their points when they run left or up, so that triangles which share one do not both draw it.
  const float sign = area > 0 ? 1.0f : -1.0f;
  const float ex[3] = {(x2 - x1) * sign, (x0 - x2) * sign, (x1 - x0) * sign}, ey[3] = {(y2 - y1) * sign, (y0 - y2) * sign, (y1 - y0) * sign};
  const float ox[3] = {x1, x2, x0}, oy[3] = {y1, y2, y0};
  int owner[3];
  for (unsigned k = 0; k < 3; ++k) owner[k] = ey[k] < 0 || (ey[k] == 0 && ex[k] > 0);
  for (int y = from_y; y < to_y; ++y)
    for (int x = from_x; x < to_x; ++x) {
      const float px = (float)x + 0.5f, py = (float)y + 0.5f;
      float w[3];
      int inside = 1;
      for (unsigned k = 0; k < 3; ++k) {
        const float e = ex[k] * (py - oy[k]) - ey[k] * (px - ox[k]);
        if (e < 0 || (e == 0 && !owner[k])) { inside = 0; break; }
        w[k] = e * inverse * sign;
      }
      if (!inside) continue;
      const float z = w[0] * v[0].z + w[1] * v[1].z + w[2] * v[2].z;
      const size_t at = (size_t)y * MAX_WIDTH + (size_t)x;
      if (!passes(how, z, depth[at])) continue;
      const float back = z != 0 ? 1 / z : 1;
      const float a = w[0] * v[0].z * back, b = w[1] * v[1].z * back, c = w[2] * v[2].z * back;
      float s[4], o[4];
      for (unsigned k = 0; k < 4; ++k) {
        s[k] = clamp(g->gouraud ? a * v[0].base[k] + b * v[1].base[k] + c * v[2].base[k] : v[2].base[k]);
        o[k] = g->offset && g->textured ? clamp(g->gouraud ? a * v[0].offset[k] + b * v[1].offset[k] + c * v[2].offset[k] : v[2].offset[k]) : 0;
      }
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
        for (unsigned k = 1; k < 4; ++k) s[k] = clamp(s[k] + o[k]);
      }
      if (g->list == 4) {
        if (s[0] < reference) continue;
        s[0] = 1;
      }
      const unsigned source = g->tsp >> 29, target = g->tsp >> 26 & 7u;
      if (g->list == 2 && sorted) {
        fragments = grow(fragments, &fragment_capacity, fragment_count + 2, sizeof *fragments);
        fragment *f = fragments + ++fragment_count;  // 0 is no fragment
        f->z = z, f->source = (uint8_t)source, f->target = (uint8_t)target, f->next = heads[at];
        memcpy(f->c, s, sizeof s);
        heads[at] = (uint32_t)fragment_count;
        continue;
      }
      if (write_depth) depth[at] = z;
      if (g->list == 2) blend(colour[at], s, source, target);
      else memcpy(colour[at], s, sizeof s);
    }
}

static void resolve(void) {  // far to near; of equal depth, as sent
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const size_t at = (size_t)y * MAX_WIDTH + (size_t)x;
      uint32_t order[256];
      unsigned n = 0;
      for (uint32_t k = heads[at]; k && n < 256; k = fragments[k].next) order[n++] = k;
      for (unsigned i = 0; i < n / 2; ++i) { const uint32_t k = order[i]; order[i] = order[n - 1 - i], order[n - 1 - i] = k; }
      for (unsigned i = 1; i < n; ++i) {
        const uint32_t k = order[i];
        unsigned j = i;
        for (; j && fragments[order[j - 1]].z > fragments[k].z; --j) order[j] = order[j - 1];
        order[j] = k;
      }
      for (unsigned i = 0; i < n; ++i) blend(colour[at], fragments[order[i]].c, fragments[order[i]].source, fragments[order[i]].target);
    }
}

// The plane behind everything is one strip in the chip's own form, in video memory.
static uint32_t peek_word(uint32_t a) { uint32_t v; memcpy(&v, dc_vram + dc_vram32(a & 0x7ffffcu), 4); return v; }
static void background(void) {
  const uint32_t tag = PVR(0x8c), skip = tag >> 24 & 7u, first = tag & 7u;
  uint32_t at = (PVR(0x20) & 0xf00000u) + (tag >> 3 & 0x1fffffu) * 4;
  polygon g;
  memset(&g, 0, sizeof g);
  g.isp = peek_word(at), g.tsp = peek_word(at + 4), g.tcw = peek_word(at + 8);
  g.textured = (g.isp >> 25 & 1u) != 0, g.offset = (g.isp >> 24 & 1u) != 0, g.gouraud = (g.isp >> 23 & 1u) != 0;
  at += 12;
  const uint32_t step = (3 + skip) * 4;
  at += first * step;
  vertex v[3];
  memset(v, 0, sizeof v);
  for (unsigned k = 0; k < 3; ++k, at += step) {
    uint32_t p = at;
    v[k].x = sh4_f(peek_word(p)), v[k].y = sh4_f(peek_word(p + 4));
    p += 12;
    if (g.textured) {
      if (g.isp >> 22 & 1u) half_uv(v + k, peek_word(p)), p += 4;
      else v[k].u = sh4_f(peek_word(p)), v[k].v = sh4_f(peek_word(p + 4)), p += 8;
    }
    packed(v[k].base, peek_word(p));
    if (g.offset) packed(v[k].offset, peek_word(p + 4));
  }
  const float far = sh4_f(PVR(0x88));
  const texture *t = g.textured ? load_texture(g.tcw, g.tsp) : NULL;
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const size_t k = (size_t)y * MAX_WIDTH + (size_t)x;
      depth[k] = far, heads[k] = 0;
      memcpy(colour[k], v[2].base, sizeof colour[k]);
    }
  if (!t) return;
  // One texture over the whole picture, by the plane through the three corners.
  const float area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
  if (area == 0.0f) return;
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const float px = (float)x + 0.5f - v[0].x, py = (float)y + 0.5f - v[0].y;
      const float s = (px * (v[2].y - v[0].y) - (v[2].x - v[0].x) * py) / area, r = ((v[1].x - v[0].x) * py - px * (v[1].y - v[0].y)) / area;
      sample(t, g.tsp, v[0].u + s * (v[1].u - v[0].u) + r * (v[2].u - v[0].u), v[0].v + s * (v[1].v - v[0].v) + r * (v[2].v - v[0].v), colour[(size_t)y * MAX_WIDTH + (size_t)x]);
    }
}

static uint32_t byte_of(float v) { return (uint32_t)(clamp(v) * 255.0f + 0.5f); }

static void store_picture(void) {
  const uint32_t control = PVR(0x48), mode = control & 7u, base = PVR(0x60), stride = (PVR(0x4c) & 0x1ffu) * 8;
  const int to_texture = (base >> 24 & 1u) != 0;
  const uint32_t clip_x = PVR(0x68), clip_y = PVR(0x6c);
  const int x0 = (int)(clip_x & 0x7ffu), x1 = (int)(clip_x >> 16 & 0x7ffu), y0 = (int)(clip_y & 0x3ffu), y1 = (int)(clip_y >> 16 & 0x3ffu);
  const unsigned down = (PVR(0xf4) & 0xffffu) > 0x401u ? 2 : 1, across = PVR(0xf4) >> 16 & 1u ? 2 : 1;  // the scaler, as halving
  for (int y = 0; y < height / (int)down; ++y) {
    if (y < y0 || y > y1) continue;
    for (int x = 0; x < width / (int)across; ++x) {
      if (x < x0 || x > x1) continue;
      const float *c = colour[(size_t)y * down * MAX_WIDTH + (size_t)x * across];
      const uint32_t a = byte_of(c[0]), r = byte_of(c[1]), g = byte_of(c[2]), b = byte_of(c[3]);
      uint32_t v, bytes = 2;
      switch (mode) {
        case 0: v = (control >> 8 & 0x80u) << 8 | r >> 3 << 10 | g >> 3 << 5 | b >> 3; break;
        case 1: v = r >> 3 << 11 | g >> 2 << 5 | b >> 3; break;
        case 2: v = a >> 4 << 12 | r >> 4 << 8 | g >> 4 << 4 | b >> 4; break;
        case 3: v = (uint32_t)(a >= (control >> 16 & 255u)) << 15 | r >> 3 << 10 | g >> 3 << 5 | b >> 3; break;
        case 4: v = r << 16 | g << 8 | b, bytes = 3; break;
        default: v = (mode == 6 ? a : control >> 8 & 255u) << 24 | r << 16 | g << 8 | b, bytes = 4; break;
      }
      const uint32_t at = (base & 0x7ffffcu) + (uint32_t)y * stride + (uint32_t)x * bytes;
      for (uint32_t k = 0; k < bytes; ++k) dc_vram[(to_texture ? at + k : dc_vram32((at + k) & 0x7fffffu)) & 0x7fffffu] = (uint8_t)(v >> 8 * k);
    }
  }
}

void dc_render(void) {
  const display_list *d = find(PVR(0x20) & 0x7fffffu);
  const uint32_t tiles = PVR(0x13c);
  width = (int)((tiles & 63u) + 1) * 32, height = (int)((tiles >> 16 & 15u) + 1) * 32;
  if (width > MAX_WIDTH) width = MAX_WIDTH;
  for (unsigned k = 0; k < cached; ++k) free(cache[k].texels);
  cached = 0;
  background();
  if (d) {
    read_lists(d);
    dc_statistics.polygons += (uint32_t)polygon_count;
    const int sorted = !(PVR(0x98) & 1u);  // ISP_FEED_CFG: presorted or not
    fragment_count = 0;
    static const uint8_t order[3] = {0, 4, 2};
    for (unsigned pass = 0; pass < 3; ++pass)
      for (size_t k = 0; k < polygon_count; ++k) {
        const polygon *g = polygons + k;
        if (g->list != order[pass]) continue;
        const texture *t = g->textured && g->count ? load_texture(g->tcw, g->tsp) : NULL;
        for (uint32_t v = 0; v < g->count; v += 3) triangle(g, vertices + g->first + v, t, sorted);
      }
    if (fragment_count) resolve();
  }
  store_picture();
}

int dc_picture(uint32_t *out, size_t capacity, unsigned *wide, unsigned *high) {
  const uint32_t control = PVR(0x44), size = PVR(0x5c), format = control >> 2 & 3u;
  if (!(control & 1u) || (PVR(0xe8) & 8u)) return 0;
  const uint32_t words = (size & 0x3ffu) + 1, bytes = format < 2 ? 2 : format == 2 ? 3 : 4;
  const unsigned w = words * 4 / bytes, h = (size >> 10 & 0x3ffu) + 1;
  const uint32_t step = (words + (size >> 20 & 0x3ffu) - 1) * 4, base = PVR(0x50) & 0x7ffffcu;
  if ((size_t)w * h > capacity) return 0;
  for (unsigned y = 0; y < h; ++y)
    for (unsigned x = 0; x < w; ++x) {
      const uint32_t at = base + y * step + x * bytes;
      uint32_t v = 0;
      for (uint32_t k = 0; k < bytes; ++k) v |= (uint32_t)dc_vram[dc_vram32((at + k) & 0x7fffffu) & 0x7fffffu] << 8 * k;
      out[y * w + x] = 0xff000000u | (format == 0 ? c1555(v) : format == 1 ? c565(v) : v & 0xffffffu);
    }
  *wide = w, *high = h;
  return 1;
}
