#pragma once
// Smooth Motion (ADR 0398, 0429): where the corners of a scene were a picture earlier.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "scene.h"

namespace motion {
inline constexpr float LEAP = 96;   // dots; further is another place, not a movement
inline constexpr float FADE = 0.2F; // of a colour; more is another colour, not a fade

// What to add to a vertex for where it was.
struct Shift {
  float x = 0, y = 0, z = 0, u = 0, v = 0;
  float base[4] = {}, offset[4] = {};
};

// Where a corner was, `back` of the way. A shape that is not flat moves in space, not on the screen: between two places of a corner
// lies what the eye would see of a straight way, which also holds for corners far outside the picture.
inline void place(dc_vertex &v, const Shift &s, float back, bool solid) {
  const float x = v.x + s.x, y = v.y + s.y, z = v.z + s.z;
  if (solid && v.z > 0 && z > 0) {
    const float now = (1 - back) / v.z, then = back / z, depth = now + then;
    v.x = (v.x * now + x * then) / depth, v.y = (v.y * now + y * then) / depth, v.z = 1 / depth;
  } else v.x += s.x * back, v.y += s.y * back, v.z += s.z * back;
  v.u += s.u * back, v.v += s.v * back;
}
inline bool flat(const dc_vertex *v, std::uint32_t count) {
  for (std::uint32_t k = 1; k < count; ++k) if (v[k].z != v[0].z) return false;
  return true;
}

// Polygons are compared by what can be seen of them: a corner outside counts where the picture ends.
struct Point { float x, y; };
class Frame {
  float right_, bottom_;

 public:
  explicit Frame(const dc_scene &s) : right_(static_cast<float>(s.width) + MARGIN), bottom_(static_cast<float>(s.height) + MARGIN) {}
  static constexpr float MARGIN = 32;
  Point operator()(float x, float y) const { return {std::clamp(x, -MARGIN, right_), std::clamp(y, -MARGIN, bottom_)}; }
  Point moved(const dc_vertex &v, const Shift &s) const {
    const Point now = (*this)(v.x, v.y), then = (*this)(v.x + s.x, v.y + s.y);
    return {then.x - now.x, then.y - now.y};
  }
};

// Finds each polygon's predecessor. A program sends its objects in much the same order in every picture, so the two lists are aligned
// like two texts, by what the polygons are and how little they moved.
class Matcher {
  struct Part {
    uint32_t index = 0, count = 0, kind = 0;
    uint64_t picture = 0;
    float mx = 0, my = 0, vx = 0, vy = 0, size = 0;  // v: how it moved before
    float u = 0, v = 0;
  };
  std::vector<Part> a_, b_;
  std::vector<float> row_, last_;
  std::vector<std::uint8_t> way_;
  std::vector<int> heir_;  // of each of a_, in b_

  static void list(const dc_scene &s, const std::vector<Shift> *moved, std::vector<Part> &out) {
    const Frame seen(s);
    out.clear();
    for (std::size_t k = 0; k < s.polygon_count; ++k) {
      const dc_polygon &g = s.polygons[k];
      if (!g.count) continue;
      Part p;
      p.index = static_cast<uint32_t>(k), p.count = g.count;
      p.kind = (g.tsp & ~0x3fU) ^ static_cast<uint32_t>(g.list) << 1U ^ static_cast<uint32_t>(g.textured) << 3U ^ (g.texture ? g.texture->width << 4U ^ g.texture->height << 17U : 0);
      p.picture = g.texture ? g.texture->id : 0;
      const auto n = static_cast<float>(g.count);
      float left = 1e9F, right = -1e9F, top = 1e9F, bottom = -1e9F;
      for (uint32_t i = 0; i < g.count; ++i) {
        const dc_vertex &v = s.vertices[g.first + i];
        const Point at = seen(v.x, v.y);
        p.mx += at.x / n, p.my += at.y / n, p.u += v.u / n, p.v += v.v / n;
        left = std::min(left, at.x), right = std::max(right, at.x), top = std::min(top, at.y), bottom = std::max(bottom, at.y);
        if (moved) {
          const Point was = seen.moved(v, (*moved)[g.first + i]);
          p.vx -= was.x / n, p.vy -= was.y / n;
        }
      }
      p.size = std::max(right - left, bottom - top);
      if (std::isfinite(p.mx) && std::isfinite(p.my) && std::isfinite(p.vx) && std::isfinite(p.vy)) out.push_back(p);
    }
  }
  // How likely two polygons are the same; none if not above 0.
  static float likeness(const Part &p, const Part &q) {
    if (p.kind != q.kind || p.count != q.count) return 0;
    const float dx = q.mx - p.mx, dy = q.my - p.my, far = std::max(std::abs(dx), std::abs(dy));
    if (far > LEAP) return 0;
    const float off = std::min(std::max(std::abs(dx - p.vx), std::abs(dy - p.vy)), far + 4);  // its course, or its place if it had none
    const float grown = std::abs(p.size - q.size) / (std::max(p.size, q.size) + 12);
    if (grown > 0.5F || (p.picture != q.picture && off > 10)) return 0;
    const bool same = p.picture == q.picture && std::abs(p.u - q.u) + std::abs(p.v - q.v) < 0.02F;
    return 2 + (p.picture == q.picture ? 2.0F : 0) + (same ? 2.0F : 0) - grown * 8 - off / 8;
  }
  void align() {
    constexpr int BAND = 192, WIDE = 2 * BAND + 1;
    const int n = static_cast<int>(a_.size()), m = static_cast<int>(b_.size());
    // Row i: the best sum for the first i of a_ and j of b_, for j near i * m / n.
    way_.assign(static_cast<std::size_t>(n + 1) * WIDE, 0);
    last_.assign(static_cast<std::size_t>(m) + 1, 0), row_.assign(static_cast<std::size_t>(m) + 1, 0);
    const auto first_of = [&](int i) { return static_cast<int>(static_cast<std::int64_t>(i) * m / n) - BAND; };
    for (int i = 1; i <= n; ++i) {
      const int first = first_of(i), low = std::max(first, 1), high = std::min(first + WIDE, m + 1);
      for (int j = std::max(first_of(i - 1), 0); j < low; ++j) row_[static_cast<std::size_t>(j)] = last_[static_cast<std::size_t>(j)];
      for (int j = low; j < high; ++j) {
        const auto at = static_cast<std::size_t>(j);
        float best = last_[at];
        std::uint8_t step = 1;
        if (row_[at - 1] > best) best = row_[at - 1], step = 2;
        const float same = likeness(a_[static_cast<std::size_t>(i - 1)], b_[at - 1]);
        if (same > 0 && last_[at - 1] + same > best) best = last_[at - 1] + same, step = 3;
        row_[at] = best;
        way_[static_cast<std::size_t>(i) * WIDE + static_cast<std::size_t>(j - first)] = step;
      }
      for (int j = high; j <= std::min(high + 2 + m / n, m); ++j) row_[static_cast<std::size_t>(j)] = row_[static_cast<std::size_t>(high - 1)];
      std::swap(row_, last_);
    }
    for (int i = n, j = m; i > 0 && j > 0;) {
      const int k = j - first_of(i);
      const int step = k < 0 ? 1 : k >= WIDE ? 2 : way_[static_cast<std::size_t>(i) * WIDE + static_cast<std::size_t>(k)];
      if (step == 3) heir_[static_cast<std::size_t>(i - 1)] = j - 1;
      i -= step != 2, j -= step != 1;
    }
  }

 public:
  // For each polygon of `to` its predecessor in `from`, whose vertices had `moved` before, or -1. What one round leaves over, because
  // an object was sent earlier or later than before, is aligned again among itself.
  std::vector<int> match(const dc_scene &from, const std::vector<Shift> *moved, const dc_scene &to) {
    list(from, moved && moved->size() == from.vertex_count ? moved : nullptr, a_);
    list(to, nullptr, b_);
    std::vector<int> found(to.polygon_count, -1);
    for (int round = 0; round < 6 && !a_.empty() && !b_.empty(); ++round) {
      heir_.assign(a_.size(), -1);
      align();
      std::vector<bool> taken(b_.size());
      std::size_t left = 0;
      for (std::size_t i = 0; i < a_.size(); ++i)
        if (heir_[i] >= 0) {
          found[b_[static_cast<std::size_t>(heir_[i])].index] = static_cast<int>(a_[i].index);
          taken[static_cast<std::size_t>(heir_[i])] = true;
        } else a_[left++] = a_[i];
      if (left == a_.size()) break;
      a_.resize(left);
      left = 0;
      for (std::size_t i = 0; i < b_.size(); ++i) if (!taken[i]) b_[left++] = b_[i];
      b_.resize(left);
    }
    return found;
  }
};

// For every vertex of `to`. `course` is how those of `from` had moved before, and becomes how those of `to` did, believed or not.
inline std::vector<Shift> vertices(const dc_scene &from, std::vector<Shift> &course, const dc_scene &to) {
  std::vector<Shift> shift(to.vertex_count);
  Matcher matcher;
  std::vector<int> found = matcher.match(from, &course, to);
  const Frame seen(to);
  const auto mean = [&](const dc_scene &scene, const std::vector<Shift> &of, const dc_polygon &g) {
    Point m{0, 0};
    for (uint32_t i = 0; i < g.count; ++i) {
      const Point by = seen.moved(scene.vertices[g.first + i], of[g.first + i]);
      m.x += by.x / static_cast<float>(g.count), m.y += by.y / static_cast<float>(g.count);
    }
    return m;
  };
  const auto apart = [](Point a, Point b) { return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)); };
  // A strip of several triangles with the same texture at the same corners is the same thing, wherever it went.
  const auto same = [&](const dc_polygon &g, const dc_polygon &o) {
    if (g.count < 9 || g.texture != o.texture || !g.texture) return false;
    for (uint32_t i = 0; i < g.count; ++i) {
      const dc_vertex &v = to.vertices[g.first + i], &w = from.vertices[o.first + i], &v0 = to.vertices[g.first], &w0 = from.vertices[o.first];
      if (std::abs(v.u - v0.u - w.u + w0.u) + std::abs(v.v - v0.v - w.v + w0.v) > 0.01F) return false;
    }
    return true;
  };
  std::vector<Point> moved(to.polygon_count, Point{0, 0});
  for (std::size_t k = 0; k < to.polygon_count; ++k) {
    if (found[k] < 0) continue;
    const dc_polygon &g = to.polygons[k], &o = from.polygons[found[k]];
    for (uint32_t i = 0; i < g.count; ++i) {
      const dc_vertex &v = to.vertices[g.first + i], &w = from.vertices[o.first + i];
      Shift &s = shift[g.first + i];
      s.x = w.x - v.x, s.y = w.y - v.y, s.z = w.z - v.z, s.u = w.u - v.u, s.v = w.v - v.v;
      for (int c = 0; c < 4; ++c) s.base[c] = w.base[c] - v.base[c], s.offset[c] = w.offset[c] - v.offset[c];
    }
    moved[k] = mean(to, shift, g);
  }
  const std::vector<Shift> raw = shift;
  // Sparks are placed anew in every picture, and each finds another one's place. A movement is believed if it is small, goes on as the
  // polygon moved before, or is that of one sent beside it.
  const std::vector<int> all = found;
  const auto count = static_cast<std::ptrdiff_t>(to.polygon_count);
  for (std::ptrdiff_t k = 0; k < count; ++k) {
    const auto at = static_cast<std::size_t>(k);
    if (all[at] < 0) continue;
    const dc_polygon &g = to.polygons[k];
    const float length = apart(moved[at], {0, 0});
    if (same(g, from.polygons[all[at]])) continue;
    bool good = length <= 6;
    if (!good && course.size() == from.vertex_count) {
      const Point was = mean(from, course, from.polygons[all[at]]);
      good = apart(was, {0, 0}) > 0 && apart(moved[at], was) <= 4 + length / 3;
    }
    for (std::ptrdiff_t q = std::max<std::ptrdiff_t>(k - 5, 0); q < std::min(k + 6, count) && !good; ++q)
      good = q != k && all[static_cast<std::size_t>(q)] >= 0 && apart(moved[at], moved[static_cast<std::size_t>(q)]) <= 3 + length / 6;
    // A corner that goes elsewhere than the rest: the strip was cut differently, or the polygon is another one. Movement in depth and
    // turning move corners apart too, but not by more than this.
    float size = 0;
    const Point first = seen(to.vertices[g.first].x, to.vertices[g.first].y);
    for (uint32_t i = 1; i < g.count; ++i) size = std::max(size, apart(first, seen(to.vertices[g.first + i].x, to.vertices[g.first + i].y)));
    for (uint32_t i = 0; i < g.count && good; ++i) good = apart(seen.moved(to.vertices[g.first + i], shift[g.first + i]), moved[at]) <= 4 + size / 3;
    if (good) continue;
    found[at] = -1;
    for (uint32_t i = 0; i < g.count; ++i) shift[g.first + i] = {};
  }
  course = raw;
  // A corner that several polygons share goes one way, or the mesh would tear; the corners of a polygon without a predecessor go with
  // those they meet, and the rest of it along with them.
  const auto corner = [](const dc_vertex &v) {
    std::uint32_t x = 0, y = 0;
    std::memcpy(&x, &v.x, 4), std::memcpy(&y, &v.y, 4);
    return static_cast<std::uint64_t>(x) << 32U | y;
  };
  std::unordered_map<std::uint64_t, std::uint32_t> corners;
  corners.reserve(to.vertex_count);
  for (std::size_t k = 0; k < to.polygon_count; ++k)
    for (uint32_t i = 0; i < to.polygons[k].count && found[k] >= 0; ++i) {
      const uint32_t v = to.polygons[k].first + i;
      const auto [first, fresh] = corners.emplace(corner(to.vertices[v]), v);
      if (fresh) continue;
      const Shift &s = shift[first->second];
      if (std::abs(s.x - shift[v].x) <= 2 && std::abs(s.y - shift[v].y) <= 2 && to.vertices[v].z == to.vertices[first->second].z) shift[v].x = s.x, shift[v].y = s.y, shift[v].z = s.z;
    }
  for (std::size_t k = 0; k < to.polygon_count; ++k) {
    const dc_polygon &g = to.polygons[k];
    if (found[k] >= 0 || !g.count) continue;
    Point sum{0, 0};
    float known = 0;
    std::vector<bool> has(g.count);
    for (uint32_t i = 0; i < g.count; ++i) {
      const auto at = corners.find(corner(to.vertices[g.first + i]));
      if (at == corners.end() || to.vertices[at->second].z != to.vertices[g.first + i].z) continue;
      const Shift &s = shift[at->second];
      shift[g.first + i].x = s.x, shift[g.first + i].y = s.y, shift[g.first + i].z = s.z;
      const Point by = seen.moved(to.vertices[g.first + i], s);
      sum.x += by.x, sum.y += by.y, ++known, has[i] = true;
    }
    for (uint32_t i = 0; i < g.count && known > 0; ++i) if (!has[i]) shift[g.first + i].x = sum.x / known, shift[g.first + i].y = sum.y / known;
  }
  // A texture that scrolls moves by little; anything else is another part of it, the next picture of an explosion for instance.
  for (std::size_t k = 0; k < to.polygon_count; ++k) {
    const dc_polygon &g = to.polygons[k];
    const float most = found[k] < 0 || !g.texture ? 0.0F : same(g, from.polygons[all[k]]) ? 24.0F : 4.0F;  // texels
    for (int axis = 0; axis < 2; ++axis) {
      const auto of = [&](Shift &s) -> float & { return axis ? s.v : s.u; };
      const bool stays = (g.tsp >> (axis ? 15U : 16U) & 1U) != 0;
      const float period = (g.tsp >> (axis ? 17U : 18U) & 1U) != 0 ? 2.0F : 1.0F, size = most > 0 ? static_cast<float>(axis ? g.texture->height : g.texture->width) : 0;
      bool near = most > 0;
      for (uint32_t i = 0; i < g.count && near; ++i) {
        float &by = of(shift[g.first + i]);
        if (!stays && std::isfinite(by)) by = std::remainder(by, period);
        near = std::isfinite(by) && std::abs(by) * size <= most;
      }
      for (uint32_t i = 0; i < g.count && !near; ++i) of(shift[g.first + i]) = 0;
    }
    for (uint32_t i = 0; i < g.count; ++i)
      for (int c = 0; c < 4; ++c) {
        float &b = shift[g.first + i].base[c], &o = shift[g.first + i].offset[c];
        if (!(std::abs(b) <= FADE)) b = 0;
        if (!(std::abs(o) <= FADE)) o = 0;
      }
  }
  return shift;
}
}  // namespace motion
