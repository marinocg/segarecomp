// The PowerVR2: what the tile accelerator is sent, drawn when the program starts a render. The lists are kept as sent instead of in
// the chip's own form, so a program that builds or edits object lists in video memory itself is not served. From the Dreamcast/Dev.Box
// System Architecture manual, chapters 3 and 8. A render becomes a scene here (scene.h); raster.c or the window's renderer draws it.
#include "machine.h"
#include "scene.h"
#include <fenv.h>
#include <stdlib.h>

#define PVR(offset) dc_pvr[(offset) >> 2]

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

static dc_scene *making;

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
        const uint32_t to = (base + ((y0 + y) * wide * 16 + x0 + x) * 2) & 0x7ffffcu;
        uint8_t *out = dc_vram + to;
        dc_video_touched(to, 4);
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
static void half_uv(dc_vertex *v, uint32_t word) { v->u = sh4_f(word & 0xffff0000u), v->v = sh4_f(word << 16); }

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

// What was written to video memory when, by pages: a texture is decoded again only if its own bytes changed.
enum { PAGE = 12, PAGES = DC_VRAM_BYTES >> PAGE };
static uint64_t written[PAGES], colours_written[64], writes = 1;  // colours: of 16 palette entries

typedef struct {
  uint32_t tcw, size, stride;  // what it was made from
  uint32_t from, to, colours, colours_end;  // bytes of video memory, and palette entries
  uint64_t seen, digest, used;
  dc_texture *picture;
} cached;
static cached cache[2048];
static size_t cache_count;
static uint64_t last_id, render_count;

static void release_texture(const dc_texture *t) {
  dc_texture *mine = (dc_texture *)(uintptr_t)t;
  if (mine && !--mine->holders) free(mine->texels), free(mine);
}
static uint64_t digest(const cached *c) {
  uint64_t h = 0x9e3779b97f4a7c15u ^ PVR(0x108);
  for (uint32_t a = c->from; a < c->to; a += 8) {
    uint64_t v;
    memcpy(&v, dc_vram + (a & 0x7ffff8u), 8);
    h = (h ^ v) * 0xff51afd7ed558ccdu, h ^= h >> 32;
  }
  for (uint32_t k = c->colours; k < c->colours_end; ++k) h = (h ^ PVR(0x1000 + 4 * k)) * 0xff51afd7ed558ccdu, h ^= h >> 32;
  return h;
}
static int unchanged(const cached *c) {
  for (uint32_t p = c->from >> PAGE; p <= (c->to - 1) >> PAGE; ++p) if (written[p & (PAGES - 1)] > c->seen) return 0;
  for (uint32_t k = c->colours / 16; k < (c->colours_end + 15) / 16; ++k) if (colours_written[k] > c->seen) return 0;
  return 1;
}

static uint32_t peek16(uint32_t a) { uint16_t v; memcpy(&v, dc_vram + (a & 0x7ffffeu), 2); return v; }

static dc_texture *decode(const cached *from, uint32_t w, uint32_t h, uint32_t book, uint32_t base, uint32_t stride, int linear) {
  const uint32_t tcw = from->tcw, format = tcw >> 27 & 7u;
  const int vq = (tcw >> 30 & 1u) != 0;
  dc_texture *t = calloc(1, sizeof *t);
  if (!t || !(t->texels = malloc((size_t)w * h * 4))) { free(t); sh4_fail(SH4_DEVICE, 0); }
  t->id = ++last_id, t->width = w, t->height = h, t->holders = 1;
  ++dc_statistics.textures;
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

// The texture these words name, as video memory has it now. The scene being made holds it.
static const dc_texture *use_texture(uint32_t tcw, uint32_t tsp) {
  cached want;
  memset(&want, 0, sizeof want);
  const uint32_t format = tcw >> 27 & 7u;
  const int mipmapped = tcw >> 31 != 0, vq = (tcw >> 30 & 1u) != 0, indexed = format == 5 || format == 6, linear = !indexed && (tcw >> 26 & 1u);
  const uint32_t w = 8u << (tsp >> 3 & 7u), h = mipmapped ? w : 8u << (tsp & 7u);
  want.tcw = tcw, want.size = tsp & 63u, want.stride = linear && (tcw >> 25 & 1u) ? (PVR(0xe4) & 31u) * 32 : w;
  cached *c = NULL;
  for (size_t k = 0; k < cache_count && !c; ++k) if (cache[k].tcw == tcw && cache[k].size == want.size && cache[k].stride == want.stride) c = cache + k;
  const uint32_t book = (tcw & 0x1fffffu) << 3;
  uint32_t base = book;
  if (vq) base += 2048;
  if (mipmapped && !linear) {  // smaller ones come first
    uint32_t texels = 0;
    for (uint32_t s = w / 2; s; s /= 2) texels += s * s;
    base += vq ? texels / 4 + 1 : format == 5 ? (texels * 2 + 6) / 4 : format == 6 ? texels + 3 : texels * 2 + 6;
  }
  if (!c) {
    if (cache_count < sizeof cache / sizeof *cache) c = cache + cache_count++;
    else {
      c = cache;
      for (size_t k = 1; k < cache_count; ++k) if (cache[k].used < c->used) c = cache + k;
      release_texture(c->picture);
    }
    const uint32_t texels = linear ? want.stride * (h - 1) + w : w * h;
    want.from = book & ~7u;
    want.to = base + (vq ? (linear ? want.stride / 2 * (h / 2 - 1) + w / 2 : w * h / 4) : format == 5 ? texels / 2 : format == 6 ? texels : texels * 2);
    want.to = (want.to + 7u) & ~7u;
    if (want.to > want.from + DC_VRAM_BYTES) want.to = want.from + DC_VRAM_BYTES;
    if (format == 5) want.colours = (tcw >> 21 & 63u) << 4, want.colours_end = want.colours + 16;
    if (format == 6) want.colours = (tcw >> 25 & 3u) << 8, want.colours_end = want.colours + 256;
    *c = want;
  }
  if (!c->picture || !unchanged(c)) {
    dc_video_needed(c->from, c->to - c->from);  // it may be a picture drawn before
    const uint64_t now = digest(c);
    if (!c->picture || now != c->digest) {
      release_texture(c->picture);
      c->picture = NULL;
      c->picture = decode(c, w, h, book, base, want.stride, linear);
      c->digest = now;
    }
    c->seen = writes++;
  }
  if (c->used != render_count) {
    c->used = render_count;
    making->textures = grow(making->textures, &making->texture_capacity, making->texture_count + 1, sizeof *making->textures);
    making->textures[making->texture_count++] = c->picture;
    ++c->picture->holders;
  } else {  // changed since the scene took it: a render cannot do that, since its own picture is not there yet
    size_t k = 0;
    while (k < making->texture_count && making->textures[k] != c->picture) ++k;
    if (k == making->texture_count) sh4_fail(SH4_DEVICE, 0);
  }
  return c->picture;
}

static dc_polygon *add_polygon(uint32_t pcw, unsigned list, const uint8_t *p, const int clip[4]) {
  making->polygons = grow(making->polygons, &making->polygon_capacity, making->polygon_count + 1, sizeof *making->polygons);
  dc_polygon *g = making->polygons + making->polygon_count++;
  memset(g, 0, sizeof *g);
  g->isp = whole(p, 1), g->tsp = whole(p, 2);
  g->list = (uint8_t)list;
  g->textured = (pcw & 8u) != 0, g->offset = (pcw & 4u) != 0, g->gouraud = (pcw & 2u) != 0;
  g->first = (uint32_t)making->vertex_count;
  memcpy(g->clip, clip, sizeof g->clip);
  if (g->textured) g->texture = use_texture(whole(p, 3), g->tsp);
  return g;
}
static void add_triangle(dc_polygon *g, const dc_vertex *a, const dc_vertex *b, const dc_vertex *c) {
  making->vertices = grow(making->vertices, &making->vertex_capacity, making->vertex_count + 3, sizeof *making->vertices);
  dc_vertex *to = making->vertices + making->vertex_count;
  to[0] = *a, to[1] = *b, to[2] = *c;
  making->vertex_count += 3;
  g->count += 3;
}

static void sprite(dc_polygon *g, const uint8_t *p, const float base[4], const float offset[4]) {
  dc_vertex v[4];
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
  int list = -1, clip[4] = {0, 0, 4096, 4096};
  uint32_t pcw = 0;
  float face[4] = {1, 1, 1, 1}, face_offset[4] = {0}, base[4] = {0}, offset[4] = {0};
  dc_polygon *g = NULL;
  dc_vertex strip[3];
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
    dc_vertex v;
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

// The plane behind everything is one strip in the chip's own form, in video memory.
static uint32_t peek_word(uint32_t a) { uint32_t v; memcpy(&v, dc_vram + dc_vram32(a & 0x7ffffcu), 4); return v; }
static void background(void) {
  const uint32_t tag = PVR(0x8c), skip = tag >> 24 & 7u, first = tag & 7u;
  uint32_t at = (PVR(0x20) & 0xf00000u) + (tag >> 3 & 0x1fffffu) * 4;
  dc_polygon g;
  memset(&g, 0, sizeof g);
  dc_video_needed(dc_vram32(at & 0x7ffffcu), 4);
  g.isp = peek_word(at), g.tsp = peek_word(at + 4);
  const uint32_t tcw = peek_word(at + 8);
  g.textured = (g.isp >> 25 & 1u) != 0, g.offset = (g.isp >> 24 & 1u) != 0, g.gouraud = (g.isp >> 23 & 1u) != 0;
  at += 12;
  const uint32_t step = (3 + skip) * 4;
  at += first * step;
  dc_vertex *v = making->back;
  memset(making->back, 0, sizeof making->back);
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
  making->far = sh4_f(PVR(0x88));
  if (g.textured) g.texture = use_texture(tcw, g.tsp);
  making->back_polygon = g;
}

// --- Scenes and the pictures they leave in video memory ------------------------------------------------------------------------------

// The last renders whose pictures are in video memory, or would be if somebody looked. Newest first.
enum { PICTURES = 8 };
typedef struct { dc_scene *scene; int drawn; } left_picture;
static left_picture pictures[PICTURES];
static unsigned picture_count;
static const dc_scene *under_way;  // at the software renderer
static dc_scene *unused;
static uint64_t serial;

void dc_scene_hold(const dc_scene *scene) { if (scene) ++((dc_scene *)(uintptr_t)scene)->holders; }
void dc_scene_release(const dc_scene *scene) {
  dc_scene *mine = (dc_scene *)(uintptr_t)scene;
  if (!mine || --mine->holders) return;
  if (under_way == mine) dc_raster_finish(), under_way = NULL;
  for (size_t k = 0; k < mine->texture_count; ++k) release_texture(mine->textures[k]);
  mine->texture_count = 0;
  mine->next = unused, unused = mine;
}
static void forget(unsigned n) {
  dc_scene *scene = pictures[n].scene;
  --picture_count;
  memmove(pictures + n, pictures + n + 1, (picture_count - n) * sizeof *pictures);
  dc_scene_release(scene);
}

static uint32_t dot_bytes(const dc_target *t) { const uint32_t mode = t->control & 7u; return mode < 4 ? 2 : mode == 4 ? 3 : 4; }
static uint32_t lines_of(const dc_scene *s) { const int n = s->height / s->target.down - 1; return (uint32_t)(n < s->target.y1 ? n : s->target.y1) + 1; }
// Does this part of video memory, in the order of dc_vram, hold some of the picture?
static int reaches(const dc_scene *s, uint32_t at, uint32_t bytes) {
  const dc_target *t = &s->target;
  const uint32_t from = t->base, to = from + (lines_of(s) - 1) * t->stride + (uint32_t)(s->width / t->across) * dot_bytes(t);
  if (t->to_texture) return at < to && at + bytes > from;
  // The 32-bit path: every other word here, from one half of its addresses or the other.
  const uint32_t a = at >> 1 & 0x3ffffcu, b = ((at + bytes - 1) >> 1 & 0x3ffffcu) + 4;
  const int low = bytes > 4 || !(at & 4u), high = bytes > 4 || (at & 4u);
  return (low && a < to && b > from) || (high && (a | 0x400000u) < to && (b + 0x400000u) > from);
}
static void mark(uint32_t at, uint32_t bytes) {
  const uint64_t now = writes++;
  for (uint32_t p = at >> PAGE; p <= (at + bytes - 1) >> PAGE; ++p) written[p & (PAGES - 1)] = now;
}

static void draw_picture(left_picture *p) {  // into video memory
  const dc_scene *s = p->scene;
  const dc_target *t = &s->target;
  p->drawn = 1;
  if (under_way != s) dc_raster_start(s);
  const uint32_t *from = dc_raster_finish();
  under_way = NULL;
  const uint32_t bytes = dot_bytes(t);
  int x1 = s->width / t->across - 1;
  if (x1 > t->x1) x1 = t->x1;
  const uint32_t lines = lines_of(s);
  for (uint32_t y = (uint32_t)t->y0; y < lines; ++y)
    for (int x = t->x0; x <= x1; ++x) {
      const uint32_t at = t->base + y * t->stride + (uint32_t)x * bytes, v = from[y * DC_MAX_WIDTH + (uint32_t)x];
      for (uint32_t k = 0; k < bytes; ++k) dc_vram[(t->to_texture ? at + k : dc_vram32((at + k) & 0x7fffffu)) & 0x7fffffu] = (uint8_t)(v >> 8 * k);
    }
}

void dc_video_needed(uint32_t at, uint32_t bytes) {
  for (unsigned n = picture_count; n--;) if (!pictures[n].drawn && reaches(pictures[n].scene, at, bytes)) draw_picture(pictures + n);  // the oldest first
}
void dc_video_touched(uint32_t at, uint32_t bytes) {
  if (picture_count) {
    dc_video_needed(at, bytes);
    for (unsigned n = picture_count; n--;) if (reaches(pictures[n].scene, at, bytes)) forget(n);
  }
  mark(at, bytes);
}
void dc_colours_touched(uint32_t entry) { colours_written[entry >> 4 & 63u] = writes++; }

static int same_place(const dc_target *a, const dc_target *b) {
  return a->base == b->base && a->stride == b->stride && a->control == b->control && a->to_texture == b->to_texture && a->x0 == b->x0 && a->y0 == b->y0 && a->x1 == b->x1 && a->y1 == b->y1 &&
         a->across == b->across && a->down == b->down;
}

void dc_render(void) {
  fenv_t program;
  fegetenv(&program);
  fesetenv(FE_DFL_ENV);
  const display_list *d = find(PVR(0x20) & 0x7fffffu);
  if (unused) making = unused, unused = making->next;
  else if (!(making = calloc(1, sizeof *making))) sh4_fail(SH4_DEVICE, 0);
  dc_scene *const s = making;
  ++render_count;
  s->serial = ++serial, s->holders = 1, s->next = NULL;
  s->vertex_count = s->polygon_count = s->texture_count = 0;
  const uint32_t tiles = PVR(0x13c);
  s->width = (int)((tiles & 63u) + 1) * 32, s->height = (int)((tiles >> 16 & 15u) + 1) * 32;
  if (s->width > DC_MAX_WIDTH) s->width = DC_MAX_WIDTH;
  s->sorted = !(PVR(0x98) & 1u);  // ISP_FEED_CFG: presorted or not
  s->reference = (float)(PVR(0x11c) & 255u) / 255.0f;
  background();
  if (d) read_lists(d);
  dc_statistics.polygons += (uint32_t)s->polygon_count;

  const uint32_t clip_x = PVR(0x68), clip_y = PVR(0x6c);
  dc_target *t = &s->target;
  *t = (dc_target){PVR(0x60) & 0x7ffffcu, (PVR(0x4c) & 0x1ffu) * 8, PVR(0x48) & 0xffff07u, (PVR(0x60) >> 24 & 1u) != 0, (int)(clip_x & 0x7ffu), (int)(clip_y & 0x3ffu), (int)(clip_x >> 16 & 0x7ffu), (int)(clip_y >> 16 & 0x3ffu),
                   PVR(0xf4) >> 16 & 1u ? 2 : 1, (PVR(0xf4) & 0xffffu) > 0x401u ? 2 : 1};  // the scaler, as halving
  // A picture at the same place replaces that one, seen or not. One that is only partly covered stays, below this one.
  for (unsigned n = picture_count; n--;) if (same_place(&pictures[n].scene->target, t) && pictures[n].scene->width == s->width && pictures[n].scene->height == s->height) forget(n);
  if (picture_count == PICTURES) {
    if (!pictures[PICTURES - 1].drawn) draw_picture(pictures + PICTURES - 1);
    forget(PICTURES - 1);
  }
  memmove(pictures + 1, pictures, picture_count * sizeof *pictures);
  pictures[0] = (left_picture){s, 0};
  ++picture_count;
  making = NULL;
  if (t->to_texture) mark(t->base, lines_of(s) * t->stride + 1);  // what is there now is another picture, drawn or not
  else mark(t->base << 1 & 0x7ffff8u, lines_of(s) * t->stride * 2 + 1);
  if (dc_draw_ahead) {
    if (under_way) for (unsigned n = picture_count; n--;) if (pictures[n].scene == under_way) draw_picture(pictures + n);
    dc_raster_start(s);
    under_way = s;
  }
  fesetenv(&program);
}

void dc_video_start(void) {
  while (picture_count) forget(picture_count - 1);
  for (size_t k = 0; k < cache_count; ++k) release_texture(cache[k].picture);
  cache_count = 0;
  memset(written, 0, sizeof written), memset(colours_written, 0, sizeof colours_written);
  for (unsigned k = 0; k < 8; ++k) lists[k].age = 0, lists[k].size = 0;
  current = NULL;
  sent_pcw = 0;
  yuv_size = 0, yuv_block = 0;
  if (making) making->holders = 1, dc_scene_release(making);  // a stop in the middle of a render
  making = NULL;
  dc_ta_reset();
}

// --- The display --------------------------------------------------------------------------------------------------------------------

typedef struct { uint32_t base, step, bytes, format; unsigned width, height; } display;
static int displayed(display *o) {
  const uint32_t control = PVR(0x44), size = PVR(0x5c), words = (size & 0x3ffu) + 1;
  if (!(control & 1u) || (PVR(0xe8) & 8u)) return 0;
  o->format = control >> 2 & 3u;
  o->bytes = o->format < 2 ? 2 : o->format == 2 ? 3 : 4;
  o->width = words * 4 / o->bytes, o->height = (size >> 10 & 0x3ffu) + 1;
  o->step = (words + (size >> 20 & 0x3ffu) - 1) * 4, o->base = PVR(0x50) & 0x7ffffcu;
  return 1;
}

const dc_scene *dc_scene_shown(dc_part *part) {
  display o;
  if (!displayed(&o)) return NULL;
  for (unsigned n = 0; n < picture_count; ++n) {
    const dc_scene *s = pictures[n].scene;
    const dc_target *t = &s->target;
    const uint32_t end = o.base + (o.height - 1) * o.step + o.width * o.bytes;
    if (t->to_texture || end <= t->base || o.base >= t->base + lines_of(s) * t->stride) continue;
    // The newest one that is there must be all of it, and no older one may show beside it.
    if (o.base < t->base || (o.base - t->base) % t->stride || o.step % t->stride || dot_bytes(t) != o.bytes || t->x0 || t->y0) return NULL;
    *part = (dc_part){(int)((o.base - t->base) / t->stride), (int)(o.step / t->stride), (int)o.width, (int)o.height};
    if (!part->step || o.width > (unsigned)(s->width / t->across) || (int)o.width - 1 > t->x1 || part->line + (part->height - 1) * part->step >= (int)lines_of(s)) return NULL;
    return s;
  }
  return NULL;
}

int dc_picture(uint32_t *out, size_t capacity, unsigned *wide, unsigned *high) {
  display o;
  if (!displayed(&o) || (size_t)o.width * o.height > capacity) return 0;
  for (unsigned y = 0; y < o.height; ++y) {
    const uint32_t from = o.base + y * o.step, bytes = o.width * o.bytes;
    for (uint32_t a = from; picture_count && a < from + bytes; a += 64) dc_video_needed(dc_vram32(a & 0x7ffffcu), 4);
    for (unsigned x = 0; x < o.width; ++x) {
      const uint32_t at = from + x * o.bytes;
      uint32_t v = 0;
      for (uint32_t k = 0; k < o.bytes; ++k) v |= (uint32_t)dc_vram[dc_vram32((at + k) & 0x7fffffu) & 0x7fffffu] << 8 * k;
      out[y * o.width + x] = 0xff000000u | (o.format == 0 ? c1555(v) : o.format == 1 ? c565(v) : v & 0xffffffu);
    }
  }
  *wide = o.width, *high = o.height;
  return 1;
}
