// ADR 0419: the recorder of the native SDK's render.canvas. It checks what the drawing mod describes in its `render` callback, keeps it as plain data (SvCanvasStore) and commits it with the callback; the shared
// viewer draws it (libs/viewer/src/sv_canvas.c). A headless program records exactly the same and draws nothing, so its reports and tests see what a player's program would. Header-only and free of any console
// type: another console's mod host binds it to its own scheduler with four functions.
#pragma once

#include "sv_canvas_store.h"

extern "C" {
#include "sv_font.h"
#include <segarecomp_mod.h>
}

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace segarecomp::canvas {

struct Binding {
  bool (*in_render)() = nullptr;             // a `render` callback of the drawing mod is running
  void (*fault)(const char *cause) = nullptr; // faults that callback
  bool (*callback_ok)() = nullptr;           // after it returned
  bool (*usable)() = nullptr;                // attached, not faulted, not disabled
};

struct Scene {
  std::vector<SvCanvasView> views;
  std::vector<SvCanvasSurroundings> surroundings;
  std::vector<SvCanvasLight> lamps;
  std::vector<SvCanvasDraw> draws;
  std::vector<SegaModCanvasInstance> instances;
  std::vector<SvCanvasFlat> flats;
  std::uint64_t serial = 0;
  void clear() { views.clear(); surroundings.clear(); lamps.clear(); draws.clear(); instances.clear(); flats.clear(); serial = 0; }
  SvCanvasScene plain() const {
    SvCanvasScene s{};
    s.serial = serial;
    s.views = views.data(); s.view_count = static_cast<std::uint32_t>(views.size());
    s.surroundings = surroundings.data(); s.surroundings_count = static_cast<std::uint32_t>(surroundings.size());
    s.lamps = lamps.data(); s.lamp_count = static_cast<std::uint32_t>(lamps.size());
    s.draws = draws.data(); s.draw_count = static_cast<std::uint32_t>(draws.size());
    s.instances = instances.data(); s.instance_count = static_cast<std::uint32_t>(instances.size());
    s.flats = flats.data(); s.flat_count = static_cast<std::uint32_t>(flats.size());
    return s;
  }
};
struct Mesh { std::vector<SegaModCanvasVertex> vertices, before; std::vector<std::uint32_t> indices; };

struct State {
  Binding bind;
  SvCanvasStore store{};
  Scene staged, scene, before;
  std::array<Mesh, SEGA_MOD_CANVAS_MESHES + 1U> meshes;
  std::array<std::vector<std::uint8_t>, SEGA_MOD_CANVAS_TEXTURES + 1U> pixels;
  SvCanvasWhen when{};
  bool shown = false, active = false;
  std::uint64_t serial = 0, bytes = 0, changes = 0;
  std::uint64_t scenes = 0, uploads = 0, digest = 14695981039346656037ULL;   // for the report
};
inline std::unique_ptr<State> &slot() { static std::unique_ptr<State> s; return s; }
inline State &state() { return *slot(); }

inline int refuse(int status, const char *cause) { state().bind.fault(cause); return status; }
inline int gate() { return slot() && state().bind.in_render() ? SEGA_MOD_OK : slot() ? refuse(SEGA_MOD_E_PHASE, "phase") : static_cast<int>(SEGA_MOD_E_PHASE); }
inline int range() { return refuse(SEGA_MOD_E_RANGE, "range"); }
inline int budget() { return refuse(SEGA_MOD_E_BUDGET, "budget"); }
inline bool finite(const float *v, std::size_t n) {
  bool ok = true;
  for (std::size_t i = 0; i < n; ++i) ok = ok && v[i] >= -SEGA_MOD_CANVAS_REACH && v[i] <= SEGA_MOD_CANVAS_REACH;   // false for NaN
  return ok;
}
inline float length(const float *v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
inline bool within(float v, float least, float most) { return v >= least && v <= most; }

inline std::uint32_t api_revision_of(std::uint32_t kind, std::uint32_t id) {
  if (gate() != SEGA_MOD_OK) return 0;
  if (kind == 0U && id <= SEGA_MOD_CANVAS_MESHES) return state().store.mesh[id].revision;
  if (kind == 1U && id <= SEGA_MOD_CANVAS_TEXTURES) return state().store.texture[id].revision;
  (void)range();
  return 0;
}

inline int api_mesh(std::uint32_t id, std::uint32_t revision, const SegaModCanvasVertex *v, std::uint32_t vn, const std::uint32_t *x, std::uint32_t xn, std::uint32_t flags) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  State &s = state();
  if (id == 0U || id > SEGA_MOD_CANVAS_MESHES || revision == 0U || v == nullptr || x == nullptr || vn == 0U || xn == 0U || xn % 3U != 0U || (flags & ~SEGA_MOD_CANVAS_MORPH) != 0U) return range();
  if (vn > SEGA_MOD_CANVAS_MESH_VERTICES || xn > SEGA_MOD_CANVAS_MESH_INDICES) return budget();
  Mesh &m = s.meshes[id];
  SvCanvasMesh &out = s.store.mesh[id];
  const std::uint64_t held = m.vertices.size() * sizeof *v + m.indices.size() * 4U, wanted = std::uint64_t{vn} * sizeof *v + std::uint64_t{xn} * 4U;
  if (s.bytes - held + wanted > SEGA_MOD_CANVAS_RESOURCE_BYTES) return budget();
  float low[3], high[3];
  for (int k = 0; k < 3; ++k) low[k] = high[k] = v[0].position[k];
  for (std::uint32_t i = 0; i < vn; ++i) {
    if (!finite(reinterpret_cast<const float *>(&v[i]), 8U)) return range();
    for (int k = 0; k < 3; ++k) { low[k] = std::fmin(low[k], v[i].position[k]); high[k] = std::fmax(high[k], v[i].position[k]); }
  }
  for (std::uint32_t i = 0; i < xn; ++i) if (x[i] >= vn) return range();
  s.bytes += wanted - held;
  const bool morph = (flags & SEGA_MOD_CANVAS_MORPH) != 0U && (out.flags & SEGA_MOD_CANVAS_MORPH) != 0U && out.revision != 0U && m.vertices.size() == vn;
  if (morph) std::swap(m.before, m.vertices);
  m.vertices.assign(v, v + vn);
  ++s.changes;
  if (m.indices.size() != xn || std::memcmp(m.indices.data(), x, std::size_t{xn} * 4U) != 0) { m.indices.assign(x, x + xn); out.indices_made = s.changes; }
  out.revision = revision; out.flags = flags; out.vertex_count = vn; out.index_count = xn; out.made = s.serial + 1U;
  out.vertices = m.vertices.data(); out.before = morph ? m.before.data() : nullptr; out.indices = m.indices.data();
  float half[3];
  for (int k = 0; k < 3; ++k) { out.center[k] = (low[k] + high[k]) * 0.5F; half[k] = (high[k] - low[k]) * 0.5F; }
  out.radius = length(half);
  ++s.uploads;
  return SEGA_MOD_OK;
}

inline int api_texture(std::uint32_t id, std::uint32_t revision, std::uint32_t w, std::uint32_t h, const std::uint8_t *rgba) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  State &s = state();
  if (id == 0U || id > SEGA_MOD_CANVAS_TEXTURES || revision == 0U || rgba == nullptr || w == 0U || h == 0U || w > SEGA_MOD_CANVAS_TEXTURE_SIDE || h > SEGA_MOD_CANVAS_TEXTURE_SIDE) return range();
  const std::uint64_t held = s.pixels[id].size(), wanted = std::uint64_t{w} * h * 4U;
  if (s.bytes - held + wanted > SEGA_MOD_CANVAS_RESOURCE_BYTES) return budget();
  s.bytes += wanted - held;
  s.pixels[id].assign(rgba, rgba + wanted);
  s.store.texture[id] = SvCanvasTexture{revision, w, h, s.pixels[id].data(), ++s.changes};
  ++s.uploads;
  return SEGA_MOD_OK;
}

inline int api_option(std::uint32_t id, const char *label, const char *choices, std::uint32_t initial) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  SvCanvasOption o{};
  if (id == 0U || id > SEGA_MOD_CANVAS_OPTIONS || label == nullptr || choices == nullptr) return range();
  const auto put = [](char *to, std::size_t cap, const char *from, std::size_t n) {
    if (n == 0U || n >= cap) return false;
    for (std::size_t i = 0; i < n; ++i) { if (from[i] < 0x20 || from[i] > 0x7E) return false; to[i] = from[i]; }
    return true;
  };
  if (!put(o.label, sizeof o.label, label, std::char_traits<char>::length(label))) return range();
  for (const char *p = choices;;) {
    const std::size_t n = std::strcspn(p, "\n");
    if (o.choice_count == SEGA_MOD_CANVAS_CHOICES || !put(o.choice[o.choice_count], sizeof o.choice[0], p, n)) return range();
    ++o.choice_count;
    if (p[n] == '\0') break;
    p += n + 1U;
  }
  if (o.choice_count < 2U || initial >= o.choice_count) return range();
  o.initial = initial;
  state().store.option[id] = o;
  return SEGA_MOD_OK;
}
inline int api_when(std::uint32_t option, std::uint32_t choices) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  State &s = state();
  const std::uint32_t count = option == SEGA_MOD_CANVAS_DETAIL ? 3U : option >= 1U && option <= SEGA_MOD_CANVAS_OPTIONS ? s.store.option[option].choice_count : 0U;
  if (option == 0U ? choices != 0U : count == 0U || choices >= 1U << count) return range();   // an option is declared before it is used
  if (option == 0U) s.when = SvCanvasWhen{};
  else s.when.choices[option == SEGA_MOD_CANVAS_DETAIL ? 0U : option] = static_cast<std::uint8_t>(choices);
  return SEGA_MOD_OK;
}
inline int api_show() {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  state().shown = true;
  return SEGA_MOD_OK;
}

inline int api_camera(const SegaModCanvasCamera *c) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  if (c == nullptr || !finite(reinterpret_cast<const float *>(c), 15U) || !within(c->fov_y, 10.0F, 120.0F) || !(c->near_z > 0.0F) || !(c->far_z > c->near_z)) return range();
  const float d[3] = {c->target[0] - c->eye[0], c->target[1] - c->eye[1], c->target[2] - c->eye[2]};
  const float side[3] = {d[1] * c->up[2] - d[2] * c->up[1], d[2] * c->up[0] - d[0] * c->up[2], d[0] * c->up[1] - d[1] * c->up[0]};
  if (!(length(side) > 1e-6F * length(d) * length(c->up)) || !(length(d) > 1e-5F)) return range();   // looks at itself, or along its own up
  State &s = state();
  if (s.staged.views.size() >= SEGA_MOD_CANVAS_VIEWS) return budget();
  s.staged.views.push_back({s.when, *c});
  return SEGA_MOD_OK;
}
inline int api_environment(const SegaModCanvasEnvironment *e) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  static_assert(sizeof(SegaModCanvasEnvironment) == 28U * sizeof(float) && sizeof(SegaModCanvasCamera) == 16U * sizeof(float) && sizeof(SegaModCanvasLamp) == 12U * sizeof(float));
  if (e == nullptr || !finite(reinterpret_cast<const float *>(e), 28U) || !(length(e->sun_direction) > 1e-5F) || !within(e->fog_density, 0.0F, 1000.0F) || !(e->shadow_radius >= 0.0F)) return range();
  State &s = state();
  if (s.staged.surroundings.size() >= SEGA_MOD_CANVAS_VIEWS) return budget();
  s.staged.surroundings.push_back({s.when, *e});
  return SEGA_MOD_OK;
}
inline int api_lamp(const SegaModCanvasLamp *l) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  if (l == nullptr || !finite(reinterpret_cast<const float *>(l), 12U) || !(l->range > 0.0F) || !within(l->cone, 0.0F, 89.0F) || (l->cone > 0.0F && !(length(l->direction) > 1e-5F))) return range();
  State &s = state();
  if (s.staged.lamps.size() >= SEGA_MOD_CANVAS_LAMPS) return budget();
  s.staged.lamps.push_back({s.when, *l});
  return SEGA_MOD_OK;
}
inline int api_draw(std::uint32_t mesh, std::uint32_t texture, std::uint32_t flags, const SegaModCanvasInstance *in, std::uint32_t n) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  State &s = state();
  const bool textured = texture == 0U || texture == SEGA_MOD_CANVAS_GAME || (texture <= SEGA_MOD_CANVAS_TEXTURES && s.store.texture[texture].revision != 0U);
  if (mesh == 0U || mesh > SEGA_MOD_CANVAS_MESHES || s.store.mesh[mesh].revision == 0U || !textured || (flags & ~1023U) != 0U || (n != 0U && in == nullptr)) return range();
  if (n == 0U) return SEGA_MOD_OK;
  if (s.staged.draws.size() >= SEGA_MOD_CANVAS_DRAWS || n > SEGA_MOD_CANVAS_INSTANCES - s.staged.instances.size()) return budget();
  static_assert(sizeof(SegaModCanvasInstance) == 80U && sizeof(SegaModCanvasVertex) == 36U);
  for (std::uint32_t i = 0; i < n; ++i) if (!finite(reinterpret_cast<const float *>(&in[i]), 19U)) return range();
  s.staged.draws.push_back({s.when, mesh, texture, flags, static_cast<std::uint32_t>(s.staged.instances.size()), n});
  s.staged.instances.insert(s.staged.instances.end(), in, in + n);
  return SEGA_MOD_OK;
}
inline bool anchor_ok(std::uint32_t a) { return (a & 3U) != 3U && (a & 12U) != 12U && (a & ~31U) == 0U; }
inline int api_quad(const SegaModCanvasQuad *q, std::uint32_t n) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  State &s = state();
  if (n != 0U && q == nullptr) return range();
  if (n > SEGA_MOD_CANVAS_QUADS - s.staged.flats.size()) return budget();
  for (std::uint32_t i = 0; i < n; ++i) {
    const bool textured = q[i].texture == 0U || q[i].texture == SEGA_MOD_CANVAS_GAME || (q[i].texture <= SEGA_MOD_CANVAS_TEXTURES && s.store.texture[q[i].texture].revision != 0U);
    if (!finite(reinterpret_cast<const float *>(&q[i]), 8U) || !finite(&q[i].radius, 1U) || !textured || !anchor_ok(q[i].anchor)) return range();
    s.staged.flats.push_back({s.when, q[i], 0U});
  }
  return SEGA_MOD_OK;
}
inline int api_text(float x, float y, float height, std::uint32_t anchor, std::uint32_t rgba, const char *text, std::uint32_t n) {
  if (const int g = gate(); g != SEGA_MOD_OK) return g;
  State &s = state();
  const float place[3] = {x, y, height};
  if ((n != 0U && text == nullptr) || !finite(place, 3U) || !(height > 0.0F) || !anchor_ok(anchor) || (anchor & SEGA_MOD_CANVAS_FULL) != 0U) return range();
  if (n > SEGA_MOD_CANVAS_QUADS - s.staged.flats.size()) return budget();
  const SvFontFace &face = sv_font_faces[SV_FONT_HEAD];
  const float unit = height / static_cast<float>(face.ascent);
  int wide = 0;
  for (std::uint32_t i = 0; i < n; ++i) wide += sv_font_glyph(SV_FONT_HEAD, static_cast<unsigned char>(text[i]))->advance;
  float pen = x - ((anchor & 3U) == SEGA_MOD_CANVAS_CENTER ? 0.5F : (anchor & 3U) == SEGA_MOD_CANVAS_RIGHT ? 1.0F : 0.0F) * static_cast<float>(wide) * unit;
  for (std::uint32_t i = 0; i < n; ++i) {
    const SvGlyph &c = *sv_font_glyph(SV_FONT_HEAD, static_cast<unsigned char>(text[i]));
    if (c.w > 0 && c.h > 0) {
      SvCanvasFlat f{};
      f.when = s.when;
      f.quad.x = pen + static_cast<float>(c.xoff) * unit;
      f.quad.y = y + static_cast<float>(face.ascent + c.yoff) * unit;
      f.quad.w = static_cast<float>(c.w) * unit; f.quad.h = static_cast<float>(c.h) * unit;
      f.quad.uv[0] = static_cast<float>(c.x) / static_cast<float>(sv_font_atlas_w); f.quad.uv[1] = static_cast<float>(c.y) / static_cast<float>(sv_font_atlas_h);
      f.quad.uv[2] = static_cast<float>(c.x + c.w) / static_cast<float>(sv_font_atlas_w); f.quad.uv[3] = static_cast<float>(c.y + c.h) / static_cast<float>(sv_font_atlas_h);
      for (unsigned k = 0; k < 4U; ++k) f.quad.color[k] = static_cast<std::uint8_t>(rgba >> (24U - 8U * k));
      f.quad.anchor = anchor;
      f.glyph = static_cast<unsigned char>(text[i]);
      s.staged.flats.push_back(f);
    }
    pen += static_cast<float>(c.advance) * unit;
  }
  return SEGA_MOD_OK;
}

inline const SegaModCanvasApi *api() {
  static const SegaModCanvasApi table = {static_cast<std::uint32_t>(sizeof(SegaModCanvasApi)), 0U, api_revision_of, api_mesh, api_texture, api_option, api_when, api_show, api_camera, api_environment, api_lamp, api_draw, api_quad, api_text, {}};
  return &table;
}

inline void bind(const Binding &binding) { slot() = std::make_unique<State>(); state().bind = binding; }
inline void unbind() { slot().reset(); }

inline void digest_bytes(const void *data, std::size_t n) {
  const auto *p = static_cast<const std::uint8_t *>(data);
  std::uint64_t h = state().digest;
  for (std::size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ULL; }
  state().digest = h;
}
template <typename T> void digest_all(const std::vector<T> &v) { if (!v.empty()) digest_bytes(v.data(), v.size() * sizeof(T)); }

// Around the drawing mod's `render` callback.
inline void begin() {
  if (!slot()) return;
  State &s = state();
  s.staged.clear();
  s.when = SvCanvasWhen{};
  s.shown = false;
}
inline void finish() {
  if (!slot()) return;
  State &s = state();
  if (!s.bind.callback_ok()) { s.store.visible = 0; return; }
  if (s.shown && (s.staged.views.empty() || s.staged.surroundings.empty())) { (void)range(); s.store.visible = 0; return; }   // a picture without a camera or a sky
  if (!s.shown) { s.store.visible = 0; s.before.serial = s.scene.serial = 0; s.store.before.serial = 0; return; }
  s.staged.serial = ++s.serial;
  std::swap(s.before, s.scene);   // the vectors keep their memory
  std::swap(s.scene, s.staged);
  s.store.scene = s.scene.plain();
  s.store.before = s.before.plain();
  s.store.visible = 1;
  ++s.scenes;
  digest_all(s.scene.views); digest_all(s.scene.surroundings); digest_all(s.scene.lamps); digest_all(s.scene.draws); digest_all(s.scene.instances); digest_all(s.scene.flats);
}

// What to draw now. A mod that faulted in another phase no longer has a picture.
inline const SvCanvasStore *store() {
  if (!slot()) return nullptr;
  State &s = state();
  if (!s.bind.usable()) s.store.visible = 0;
  return &s.store;
}

inline std::string report() {
  if (!slot()) return {};
  const State &s = state();
  char text[200];
  std::snprintf(text, sizeof text, ",\"canvas\":{\"scenes\":%llu,\"uploads\":%llu,\"bytes\":%llu,\"draws\":%u,\"instances\":%u,\"digest\":\"%016llx\"}", static_cast<unsigned long long>(s.scenes),
                static_cast<unsigned long long>(s.uploads), static_cast<unsigned long long>(s.bytes), s.store.scene.draw_count, s.store.scene.instance_count, static_cast<unsigned long long>(s.digest));
  return text;
}

}  // namespace segarecomp::canvas
