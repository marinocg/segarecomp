#pragma once
// The hardware renderer (ADR 0398): the same scene as the software renderer draws, drawn by the
// graphics processor at any size, and between two pictures of the game at any moment. It reads the
// machine and changes nothing in it. A picture it cannot draw is left to the software renderer.
#include "drawing.hpp"
#include "shaders.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// Where things were a picture earlier.
namespace motion {
inline constexpr int FADE = 48; // of 255 in a picture; more is another colour, not a fade
inline constexpr int LEAP = 64; // dots; further is another place, not a movement

struct Shift {
  float x[4] = {}, y[4] = {};
  bool known = false; // it had a predecessor
};

// Finds each sprite's predecessor. A program writes its parts in the same order in every picture,
// object by object, however it links them by depth: so the two lists are aligned like two
// texts, in the order they were written, by what the parts are and how little they changed.
class Matcher {
  struct Part {
    uint32_t index = 0, kind = 0, picture = 0, tint = 0;
    float x[4] = {}, y[4] = {}, mx = 0, my = 0;
    float vx = 0, vy = 0; // where it was heading
    float size = 0;
  };
  std::vector<Part> a, b;
  std::vector<float> row, last;
  std::vector<uint8_t> way;

  static void order(const std::vector<sat_scene_sprite> &list, const std::vector<Shift> *moved,
                    std::vector<Part> &out) {
    out.resize(list.size());
    for (size_t i = 0; i < list.size(); ++i) {
      const sat_scene_sprite &s = list[i];
      Part &p = out[i];
      p.index = static_cast<uint32_t>(i);
      const bool textured = s.flags & SAT_SPRITE_TEXTURED;
      p.kind = s.mode ^ (s.flags & ~6u) << 16 ^ (textured ? s.width << 23 ^ s.height << 8 : 0);
      p.picture = textured ? s.source : s.color;
      p.tint = s.color ^ (s.flags & 6) << 16;
      p.mx = p.my = p.vx = p.vy = 0;
      p.size = static_cast<float>(std::max({std::abs(s.x[2] - s.x[0]), std::abs(s.y[2] - s.y[0]),
                                            std::abs(s.x[3] - s.x[1]), std::abs(s.y[3] - s.y[1])}));
      if (moved)
        for (int k = 0; k < 4; ++k)
          p.vx -= (*moved)[i].x[k] / 4, p.vy -= (*moved)[i].y[k] / 4;
      for (int k = 0; k < 4; ++k) {
        p.x[k] = static_cast<float>(s.x[k]), p.y[k] = static_cast<float>(s.y[k]);
        p.mx += p.x[k] / 4, p.my += p.y[k] / 4;
      }
    }
    std::stable_sort(out.begin(), out.end(), [&](const Part &p, const Part &q) {
      return list[p.index].address < list[q.index].address;
    });
  }
  // How likely two parts are the same; none if not above 0.
  static float likeness(const Part &p, const Part &q) {
    if (p.kind != q.kind)
      return 0;
    const float dx = q.mx - p.mx, dy = q.my - p.my, far = std::max(std::abs(dx), std::abs(dy));
    if (far > LEAP)
      return 0;
    float bent = 0;
    for (int k = 0; k < 4; ++k)
      bent = std::max({bent, std::abs(q.x[k] - p.x[k] - dx), std::abs(q.y[k] - p.y[k] - dy)});
    // Off its course, or off its place if it had none.
    const float off = std::min(std::max(std::abs(dx - p.vx), std::abs(dy - p.vy)), far + 4);
    if (p.picture != q.picture &&
        (off > 10 || bent > 2)) // another picture in another place is another part
      return 0;
    return 2.0f + (p.picture == q.picture ? 4.0f : 0) + (p.tint == q.tint ? 1.5f : 0) -
           bent * 12 / (std::max(p.size, q.size) + 12) - off / 8;
  }

public:
  // For each of `to` its predecessor in `from`, whose parts had `moved` before, or -1; and `to` in
  // the order it was written. An object may be written earlier or later than before: what one
  // round leaves over is aligned again among itself.
  std::vector<int> match(const std::vector<sat_scene_sprite> &from, const std::vector<Shift> *moved,
                         const std::vector<sat_scene_sprite> &to, std::vector<uint32_t> &written) {
    order(from, moved && moved->size() == from.size() ? moved : nullptr, a);
    order(to, nullptr, b);
    written.resize(b.size());
    for (size_t i = 0; i < b.size(); ++i)
      written[i] = b[i].index;
    std::vector<int> found(to.size(), -1);
    for (int round = 0; round < 6 && !a.empty() && !b.empty(); ++round) {
      heir.assign(a.size(), -1);
      align();
      std::vector<uint8_t> taken(b.size());
      size_t left = 0;
      for (size_t i = 0; i < a.size(); ++i)
        if (heir[i] >= 0) {
          found[b[static_cast<size_t>(heir[i])].index] = static_cast<int>(a[i].index);
          taken[static_cast<size_t>(heir[i])] = 1;
        } else
          a[left++] = a[i];
      if (left == a.size())
        break;
      a.resize(left);
      left = 0;
      for (size_t i = 0; i < b.size(); ++i)
        if (!taken[i])
          b[left++] = b[i];
      b.resize(left);
    }
    return found;
  }

private:
  std::vector<int> heir; // of each of `a`, in `b`
  void align() {
    constexpr int BAND = 192;
    const int n = static_cast<int>(a.size()), m = static_cast<int>(b.size());
    // Row i: the best sum for the first i of `a` and j of `b`, for j near i * m / n.
    const int wide = 2 * BAND + 1;
    way.assign(static_cast<size_t>(n + 1) * static_cast<size_t>(wide), 0);
    last.assign(static_cast<size_t>(m) + 1, 0);
    row.assign(static_cast<size_t>(m) + 1, 0);
    const auto first_of = [&](int i) {
      return static_cast<int>(static_cast<int64_t>(i) * m / n) - BAND;
    };
    for (int i = 1; i <= n; ++i) {
      const int first = first_of(i), low = std::max(first, 1), high = std::min(first + wide, m + 1);
      // Outside the band the row goes on as it ended.
      for (int j = std::max(first_of(i - 1), 0); j < low; ++j)
        row[static_cast<size_t>(j)] = last[static_cast<size_t>(j)];
      uint8_t *steps = &way[static_cast<size_t>(i) * static_cast<size_t>(wide)];
      const Part &p = a[static_cast<size_t>(i - 1)];
      for (int j = low; j < high; ++j) {
        const auto at = static_cast<size_t>(j);
        float best = last[at];
        uint8_t step = 1;
        if (row[at - 1] > best)
          best = row[at - 1], step = 2;
        const float same = likeness(p, b[at - 1]);
        if (same > 0 && last[at - 1] + same > best)
          best = last[at - 1] + same, step = 3;
        row[at] = best;
        steps[j - first] = step;
      }
      for (int j = high; j <= std::min(high + 2 + m / n, m); ++j)
        row[static_cast<size_t>(j)] = row[static_cast<size_t>(high - 1)];
      std::swap(row, last);
    }
    for (int i = n, j = m; i > 0 && j > 0;) {
      const int k = j - first_of(i);
      const uint8_t step =
          k < 0 ? 1
          : k >= wide
              ? 2
              : way[static_cast<size_t>(i) * static_cast<size_t>(wide) + static_cast<size_t>(k)];
      if (step == 3)
        heir[static_cast<size_t>(i - 1)] = j - 1;
      i -= step != 2, j -= step != 1;
    }
  }
};

// How far each sprite's corners were from where they are now. `course` is how the sprites of `from`
// had moved before, and becomes how those of `to` did, believed or not.
inline std::vector<Shift> sprites(const std::vector<sat_scene_sprite> &from,
                                  std::vector<Shift> &course,
                                  const std::vector<sat_scene_sprite> &to) {
  constexpr int NEAR = 48; // parts written this close belong together
  std::vector<Shift> shift(to.size());
  std::vector<uint32_t> written;
  Matcher matcher;
  std::vector<int> found = matcher.match(from, &course, to, written);
  for (size_t i = 0; i < to.size(); ++i)
    if (found[i] >= 0) {
      const sat_scene_sprite &s = to[i], &o = from[static_cast<size_t>(found[i])];
      shift[i].known = true;
      for (int k = 0; k < 4; ++k) {
        shift[i].x[k] = static_cast<float>(o.x[k] - s.x[k]);
        shift[i].y[k] = static_cast<float>(o.y[k] - s.y[k]);
      }
    }
  // Sparks are placed anew in every picture, and each finds another one's place. A movement is
  // believed if it is small, goes on as the part moved before, or is that of a part beside it; or
  // if there is no other part like it.
  std::unordered_map<uint64_t, std::array<int, 2>> alike;
  const auto name = [](const sat_scene_sprite &s) {
    return static_cast<uint64_t>(s.source) << 32 ^ static_cast<uint64_t>(s.color) << 16 ^ s.mode;
  };
  for (const auto &s : from)
    ++alike[name(s)][0];
  for (const auto &s : to)
    ++alike[name(s)][1];
  const auto apart = [](const Shift &a, const Shift &b) {
    float far = 0;
    for (int k = 0; k < 4; ++k)
      far = std::max({far, std::abs(a.x[k] - b.x[k]), std::abs(a.y[k] - b.y[k])});
    return far;
  };
  const std::vector<Shift> raw = shift;
  for (size_t r = 0; r < written.size(); ++r) {
    const uint32_t i = written[r];
    if (found[i] < 0)
      continue;
    const Shift &own = raw[i];
    const float length = apart(own, {});
    bool good = length <= 5 || (length <= 32 && alike[name(to[i])] == std::array{1, 1});
    const auto before = static_cast<size_t>(found[i]);
    if (!good && course.size() == from.size() && course[before].known)
      good = apart(own, course[before]) <= 4 + length / 3;
    for (size_t q = r > 5 ? r - 5 : 0; q < std::min(r + 6, written.size()) && !good; ++q)
      good = q != r && found[written[q]] >= 0 && apart(own, raw[written[q]]) <= 3 + length / 6;
    if (!good)
      found[i] = -2 - found[i], shift[i] = {};
  }
  course = raw;
  struct Vote {
    int rank;
    float x, y;
  };
  std::unordered_map<uint32_t, std::vector<Vote>> corners;
  corners.reserve(to.size() * 2);
  const auto place = [](const sat_scene_sprite &s, int k) {
    return static_cast<uint32_t>(s.x[k]) << 16 | (static_cast<uint32_t>(s.y[k]) & 0xffff);
  };
  for (size_t r = 0; r < written.size(); ++r) {
    const uint32_t i = written[r];
    if (found[i] < 0)
      continue;
    const sat_scene_sprite &s = to[i];
    if (!(s.flags & SAT_SPRITE_MESH))
      continue;
    for (int k = 0; k < 4; ++k) {
      corners[place(s, k)].push_back({static_cast<int>(r), shift[i].x[k], shift[i].y[k]});
    }
  }
  // A corner that polygons of one body share moves as one, or the mesh would tear: the movement
  // most of them agree on.
  for (size_t r = 0; r < written.size(); ++r) {
    const uint32_t i = written[r];
    const sat_scene_sprite &s = to[i];
    float sx = 0, sy = 0;
    int known = 0;
    bool missing[4] = {true, true, true, true};
    if (s.flags & SAT_SPRITE_MESH)
      for (int k = 0; k < 4; ++k) {
        const auto at = corners.find(place(s, k));
        const Vote *best = nullptr;
        if (at != corners.end()) {
          const int here = static_cast<int>(r);
          const auto close = [](const Vote &v, const Vote &w) {
            return std::abs(w.x - v.x) <= 1 && std::abs(w.y - v.y) <= 1;
          };
          // Its own movement, if another part shares it; else what the parts written nearby
          // agree on; else what any do. Two bodies may well meet in a corner by chance.
          const Vote *own = nullptr;
          for (const Vote &v : at->second)
            if (v.rank == here)
              own = &v;
          for (const int reach : {NEAR, 1 << 20}) {
            int most = own ? 1 : 0;
            for (const Vote &v : at->second) {
              if (std::abs(v.rank - here) > reach)
                continue;
              int agree = 0;
              for (const Vote &w : at->second)
                agree += std::abs(w.rank - here) <= reach && close(v, w);
              if (agree > most || (agree == most && own && close(v, *own)))
                most = agree, best = &v;
            }
            if (best && (most > 1 || !own))
              break;
          }
          if (own)
            for (const Vote &v : at->second)
              if (&v != own && close(v, *own)) {
                // The first of those that agree: exactly the same place for all of them.
                best = close(at->second.front(), *own) ? &at->second.front() : own;
                break;
              }
          if (own && !best)
            best = own;
        }
        if (!best)
          continue;
        missing[k] = false;
        shift[i].x[k] = best->x, shift[i].y[k] = best->y;
        sx += best->x, sy += best->y, ++known;
      }
    if (found[i] >= 0)
      continue;
    if (!known && (s.flags & SAT_SPRITE_MESH)) { // a new part goes with what was written beside it,
                                                 // if that moves together
      float lx = 1e9f, hx = -1e9f, ly = 1e9f, hy = -1e9f;
      for (size_t q = r > 4 ? r - 4 : 0; q < std::min(r + 5, written.size()); ++q) {
        const uint32_t o = written[q];
        if (found[o] < 0 || std::abs(to[o].x[0] - s.x[0]) > 48 ||
            std::abs(to[o].y[0] - s.y[0]) > 48)
          continue;
        const float x = shift[o].x[0], y = shift[o].y[0];
        lx = std::min(lx, x), hx = std::max(hx, x), ly = std::min(ly, y), hy = std::max(hy, y);
        sx += x, sy += y, ++known;
      }
      if (known && (hx - lx > 6 || hy - ly > 6))
        known = 0;
    }
    if (known)
      for (int k = 0; k < 4; ++k)
        if (missing[k])
          shift[i].x[k] = sx / static_cast<float>(known),
          shift[i].y[k] = sy / static_cast<float>(known);
  }
  return shift;
}

// The step from one place to another of something that repeats every `size` (0: it does not).
inline int64_t step(uint32_t from, uint32_t to, uint64_t size) {
  int64_t d = static_cast<int32_t>(to - from);
  if (size) {
    d %= static_cast<int64_t>(size);
    if (d > static_cast<int64_t>(size / 2))
      d -= static_cast<int64_t>(size);
    else if (d < -static_cast<int64_t>(size / 2))
      d += static_cast<int64_t>(size);
  }
  return d;
}
template <class T> void part(T &to, T from, double back) {
  to = static_cast<T>(static_cast<int64_t>(to) -
                      std::llround(static_cast<double>(static_cast<int64_t>(static_cast<int32_t>(
                                       static_cast<uint32_t>(to) - static_cast<uint32_t>(from)))) *
                                   back));
}

// Where a rotating line shows its first and last dot.
inline std::array<double, 4> ends(const sat_scene_turn &t, unsigned width) {
  std::array<double, 4> at{};
  for (int i = 0; i < 2; ++i)
    for (int e = 0; e < 2; ++e)
      at[static_cast<size_t>(2 * e + i)] =
          (t.origin[i] + static_cast<double>(t.k[i]) / 65536 *
                             (t.at[i] + static_cast<double>(t.step[i]) * (e ? width - 1 : 0))) /
          1024;
  return at;
}

// The colour `back` of the way to `from`, or `to` itself if that is another colour.
inline uint32_t color(uint32_t from, uint32_t to, double back) {
  uint32_t out = to & 0xff000000;
  for (unsigned bit = 0; bit < 24; bit += 8) {
    const int a = static_cast<int>(from >> bit & 255), b = static_cast<int>(to >> bit & 255);
    if (std::abs(a - b) > FADE)
      return to;
    out |= static_cast<uint32_t>(std::lround(b + (a - b) * back)) << bit;
  }
  return out;
}

// The same for what a line does to all colours. True if anything moved.
inline bool fades(const sat_scene &from, const sat_scene &to, double back,
                  std::vector<sat_scene_line> &lines) {
  bool moved = false;
  if (from.width != to.width || from.height != to.height || back <= 0)
    return false;
  const auto part_of = [&](uint32_t &at, uint32_t was) {
    const uint32_t now = at;
    at = color(was, now, back);
    moved |= at != now;
  };
  for (unsigned y = 0; y < to.height; ++y) {
    const sat_scene_line &a = from.line[y];
    sat_scene_line &b = lines[y];
    if (!a.shown || !b.shown)
      continue;
    part_of(b.backdrop, a.backdrop);
    part_of(b.line_color, a.line_color);
    if (a.shifting == b.shifting)
      for (int i = 0; i < 2; ++i)
        part_of(b.up[i], a.up[i]), part_of(b.down[i], a.down[i]);
    if (a.control == b.control) {
      part_of(b.line_ratio, a.line_ratio);
      part_of(b.back_ratio, a.back_ratio);
      part_of(b.ratios[0], a.ratios[0] & 0xffffff), part_of(b.ratios[1], a.ratios[1] & 0xffffff);
      for (int n = 0; n < 5; ++n)
        if (a.layer[n].on && b.layer[n].on)
          part_of(b.layer[n].weight, a.layer[n].weight);
    }
  }
  return moved;
}

// Moves the layers of `to` back towards `from`, `back` of the way.
inline void layers(const sat_scene &from, const sat_scene &to, double back,
                   std::vector<sat_scene_line> &lines) {
  if (from.width != to.width || from.height != to.height || back <= 0)
    return;
  const auto shares = [&](unsigned n, auto &&moves) {
    unsigned moved = 0, all = 0;
    for (unsigned y = 0; y < to.height; ++y) {
      const auto &a = from.line[y].layer[n], &b = to.line[y].layer[n];
      if (from.line[y].shown && to.line[y].shown && a.on && b.on && a.rotates == b.rotates)
        ++all, moved += moves(y, false) ? 1 : 0;
    }
    return all && moved * 4 >= all * 3; // else it is another scene
  };
  const auto each = [&](unsigned n, auto &&moves) {
    if (!shares(n, moves))
      return;
    for (unsigned y = 0; y < to.height; ++y) {
      const auto &a = from.line[y].layer[n], &b = to.line[y].layer[n];
      if (from.line[y].shown && to.line[y].shown && a.on && b.on && a.rotates == b.rotates)
        moves(y, true);
    }
  };
  for (unsigned n = 0; n < 4; ++n)
    each(n, [&](unsigned y, bool apply) {
      const sat_scene_layer &a = from.line[y].layer[n], &b = to.line[y].layer[n];
      if (b.rotates)
        return true;
      const sat_scene_surface &s = to.surface[b.surface[0]];
      const uint64_t wide = s.bitmap ? s.width : uint64_t{512} * s.planes * s.wide;
      const uint64_t tall = s.bitmap ? s.height : uint64_t{512} * s.planes * s.tall;
      const int64_t dx = step(a.sx, b.sx, wide << 16), dy = step(a.sy, b.sy, tall << 16);
      if (std::abs(dx) > int64_t{LEAP} << 16 || std::abs(dy) > int64_t{LEAP} << 16)
        return false;
      if (apply) {
        sat_scene_layer &l = lines[y].layer[n];
        l.sx -= static_cast<uint32_t>(std::llround(static_cast<double>(dx) * back));
        l.sy -= static_cast<uint32_t>(std::llround(static_cast<double>(dy) * back));
        part(l.dx, a.dx, back);
        part(l.dy, a.dy, back);
      }
      return true;
    });
  // Both rotation layers share the two parameter sets.
  for (unsigned k = 0; k < 2; ++k) {
    const unsigned n = to.line[to.height / 2].layer[4].on ? 4 : 0;
    each(n, [&](unsigned y, bool apply) {
      if (!to.line[y].layer[n].rotates)
        return false;
      const sat_scene_turn &a = from.line[y].turn[k], &b = to.line[y].turn[k];
      const auto was = ends(a, to.width), is = ends(b, to.width);
      for (size_t i = 0; i < 4; ++i)
        if (std::abs(std::remainder(is[i] - was[i], 4096.0)) > LEAP)
          return false;
      if (apply) {
        sat_scene_turn &t = lines[y].turn[k];
        for (int i = 0; i < 2; ++i) {
          part(t.at[i], a.at[i], back);
          part(t.step[i], a.step[i], back);
          part(t.origin[i], a.origin[i], back);
          part(t.k[i], a.k[i], back);
        }
      }
      return true;
    });
  }
}
} // namespace motion

class Hardware {
  struct Moment {
    std::unique_ptr<sat_scene> scene = std::make_unique<sat_scene>();
    std::shared_ptr<Drawing> drawing;
  };
  struct Vertex {
    float x, y, s, t;
    uint32_t sprite;
  };
  struct Run {
    unsigned kind, first, count;
    bool pinned; // at the edge of the window, whatever the room does
  };
  // A storage or vertex buffer that grows, and what is waiting to be copied to it.
public:
  // How it is to look (ADR 0399); the numbers of sv_effects.h.
  struct Look {
    int across = 1; // samples a pixel, and as many down
    int polygons = 0, sprites = 0, layers = 0;
    bool blend = false, fades = false;
    int side = 0; // dots shown beside the picture, left and right (ADR 0401)
  };

private:
  struct Store {
    SDL_GPUBuffer *buffer = nullptr;
    SDL_GPUTransferBuffer *way = nullptr;
    uint32_t size = 0;
  };
  enum { LINES, SURFACES, PALETTES, MEMORY, SPRITES, CHARACTERS, VERTICES, IMAGES, STORES };
  enum { OPAQUE, SHADOW, HALF, MESH, MESH_SHADOW, KINDS };

  SDL_GPUDevice *device = nullptr;
  SDL_GPUGraphicsPipeline *layers = nullptr, *average = nullptr, *sprites[KINDS] = {};
  SDL_GPUTexture *codes = nullptr, *colors = nullptr, *picture = nullptr, *retired = nullptr;
  SDL_GPUTexture *mesh_codes = nullptr, *mesh_colors = nullptr, *samples = nullptr;
  Store store[STORES];
  Moment before, now;
  std::vector<motion::Shift> shift, course;
  std::vector<sat_scene_line> lines;
  std::vector<Vertex> vertices;
  std::vector<Run> runs;
  int width = 0, height = 0, density = 0;
  std::vector<std::array<uint32_t, 2048>> palettes;
  bool fresh = false, faded = false;
  float aside = 0; // where the frame buffer's first dot is
  std::shared_ptr<const Images> images;
  bool pictured = false; // they are in their buffer

  SDL_GPUShader *shader(const uint32_t *spirv, size_t bytes, const char *const *metal,
                        bool fragment, unsigned images, unsigned buffers, unsigned uniforms) {
    SDL_GPUShaderCreateInfo info{};
    std::string text;
    if (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_SPIRV) {
      info.code = reinterpret_cast<const Uint8 *>(spirv);
      info.code_size = bytes;
      info.format = SDL_GPU_SHADERFORMAT_SPIRV;
      info.entrypoint = "main";
    } else {
      while (*metal)
        text += *metal++;
      info.code = reinterpret_cast<const Uint8 *>(text.c_str());
      info.code_size = text.size();
      info.format = SDL_GPU_SHADERFORMAT_MSL;
      info.entrypoint = "main0";
    }
    info.stage = fragment ? SDL_GPU_SHADERSTAGE_FRAGMENT : SDL_GPU_SHADERSTAGE_VERTEX;
    info.num_storage_textures = images;
    info.num_storage_buffers = buffers;
    info.num_uniform_buffers = uniforms;
    return SDL_CreateGPUShader(device, &info);
  }

  bool build() {
#define SAT_SHADER(name, fragment, images, buffers, uniforms)                                      \
  shader(shaders::name##_spv, sizeof shaders::name##_spv, shaders::name##_msl, fragment, images,   \
         buffers, uniforms)
    SDL_GPUShader *full = SAT_SHADER(full_vert, false, 0, 0, 0),
                  *dots = SAT_SHADER(picture_frag, true, 4, 4, 1),
                  *corner = SAT_SHADER(sprite_vert, false, 0, 0, 1),
                  *texel = SAT_SHADER(sprite_frag, true, 0, 5, 1),
                  *mean = SAT_SHADER(resolve_frag, true, 1, 0, 1);
#undef SAT_SHADER
    bool ok = full && dots && corner && texel && mean;
    if (ok) {
      SDL_GPUGraphicsPipelineCreateInfo info{};
      SDL_GPUColorTargetDescription target[4]{};
      target[0].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
      info.vertex_shader = full;
      info.fragment_shader = dots;
      info.target_info.color_target_descriptions = target;
      info.target_info.num_color_targets = 1;
      layers = SDL_CreateGPUGraphicsPipeline(device, &info);
      info.fragment_shader = mean;
      average = SDL_CreateGPUGraphicsPipeline(device, &info);
      const SDL_GPUVertexBufferDescription from{0, sizeof(Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX,
                                                0};
      const SDL_GPUVertexAttribute parts[] = {{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0},
                                              {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 8},
                                              {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, 16}};
      info.vertex_input_state = {&from, 1, parts, 3};
      info.vertex_shader = corner;
      info.fragment_shader = texel;
      info.target_info.num_color_targets = 4;
      target[0].format = target[2].format = SDL_GPU_TEXTUREFORMAT_R32_UINT;
      target[1].format = target[3].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
      const auto blend = [](SDL_GPUBlendFactor drawn, SDL_GPUBlendFactor held, bool alpha) {
        SDL_GPUColorTargetBlendState state{};
        state.enable_blend = true;
        state.color_blend_op = state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        state.src_color_blendfactor = drawn;
        state.dst_color_blendfactor = held;
        state.src_alpha_blendfactor = alpha ? SDL_GPU_BLENDFACTOR_ONE : SDL_GPU_BLENDFACTOR_ZERO;
        state.dst_alpha_blendfactor = alpha ? SDL_GPU_BLENDFACTOR_ZERO : SDL_GPU_BLENDFACTOR_ONE;
        return state;
      };
      SDL_GPUColorTargetBlendState none{}; // writes nothing
      none.enable_color_write_mask = true;
      constexpr auto ZERO = SDL_GPU_BLENDFACTOR_ZERO, HELD = SDL_GPU_BLENDFACTOR_DST_ALPHA,
                     REST = SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA,
                     THREE_QUARTERS = SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;
      // The alpha of a colour is one half: see sprite.frag. The frame buffer's code and colour,
      // then the mesh's.
      const SDL_GPUColorTargetBlendState states[KINDS][4] = {
          {{}, {}, {}, {}},
          {none, blend(ZERO, REST, false), none, blend(ZERO, REST, false)},
          {{}, blend(REST, HELD, true), none, blend(HELD, REST, false)},
          {none, none, {}, {}},
          {none, blend(ZERO, THREE_QUARTERS, false), none, blend(ZERO, REST, false)}};
      for (unsigned kind = 0; kind < KINDS; ++kind) {
        for (unsigned i = 0; i < 4; ++i)
          target[i].blend_state = states[kind][i];
        sprites[kind] = SDL_CreateGPUGraphicsPipeline(device, &info);
        ok = ok && sprites[kind];
      }
      ok = ok && layers && average;
    }
    for (SDL_GPUShader *made : {full, dots, corner, texel, mean})
      if (made)
        SDL_ReleaseGPUShader(device, made);
    return ok;
  }

  bool put(SDL_GPUCopyPass *pass, int which, const void *data, size_t bytes) {
    Store &to = store[which];
    const auto need = static_cast<uint32_t>(std::max<size_t>(bytes, 256));
    if (need > to.size) {
      SDL_ReleaseGPUBuffer(device, to.buffer);
      SDL_ReleaseGPUTransferBuffer(device, to.way);
      to.size = need + need / 2;
      const SDL_GPUBufferCreateInfo info{which == VERTICES
                                             ? SDL_GPU_BUFFERUSAGE_VERTEX
                                             : SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ,
                                         to.size, 0};
      const SDL_GPUTransferBufferCreateInfo way{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, to.size, 0};
      to.buffer = SDL_CreateGPUBuffer(device, &info);
      to.way = SDL_CreateGPUTransferBuffer(device, &way);
      if (!to.buffer || !to.way) {
        SDL_ReleaseGPUBuffer(device, to.buffer);
        SDL_ReleaseGPUTransferBuffer(device, to.way);
        to = {};
        return false;
      }
    }
    if (!bytes)
      return true;
    void *map = SDL_MapGPUTransferBuffer(device, to.way, true);
    if (!map)
      return false;
    std::memcpy(map, data, bytes);
    SDL_UnmapGPUTransferBuffer(device, to.way);
    const SDL_GPUTransferBufferLocation from{to.way, 0};
    const SDL_GPUBufferRegion place{to.buffer, 0, static_cast<uint32_t>(bytes)};
    SDL_UploadToGPUBuffer(pass, &from, &place, true);
    return true;
  }

  bool resize(int w, int h, int n) {
    if (picture && w == width && h == height && n == density)
      return true;
    SDL_ReleaseGPUTexture(device, retired);
    retired = picture; // the window may still show it
    SDL_ReleaseGPUTexture(device, codes);
    SDL_ReleaseGPUTexture(device, colors);
    SDL_ReleaseGPUTexture(device, mesh_codes);
    SDL_ReleaseGPUTexture(device, mesh_colors);
    SDL_ReleaseGPUTexture(device, samples);
    const auto make = [&](SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags read, int by) {
      SDL_GPUTextureCreateInfo info{};
      info.type = SDL_GPU_TEXTURETYPE_2D;
      info.format = format;
      info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | read;
      info.width = static_cast<uint32_t>(w * by);
      info.height = static_cast<uint32_t>(h * by);
      info.layer_count_or_depth = info.num_levels = 1;
      return SDL_CreateGPUTexture(device, &info);
    };
    constexpr auto CODE = SDL_GPU_TEXTUREFORMAT_R32_UINT;
    constexpr auto COLOR = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    constexpr auto READ = SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ;
    codes = make(CODE, READ, n), colors = make(COLOR, READ, n);
    mesh_codes = make(CODE, READ, n), mesh_colors = make(COLOR, READ, n);
    samples = n > 1 ? make(COLOR, READ, n) : nullptr;
    picture = make(COLOR, SDL_GPU_TEXTUREUSAGE_SAMPLER, 1);
    width = w, height = h, density = n;
    return codes && colors && mesh_codes && mesh_colors && picture && (samples || n == 1);
  }

  // The corners of a sprite where its dots end, not where their numbers are: a dot is a square,
  // and the last one is drawn too.
  void corners(const sat_scene_sprite &s, uint32_t index, const motion::Shift *moved, float back) {
    float x[4], y[4];
    for (int k = 0; k < 4; ++k) {
      x[k] = static_cast<float>(s.x[k]) + (moved ? moved->x[k] * back : 0);
      y[k] = static_cast<float>(s.y[k]) + (moved ? moved->y[k] * back : 0);
    }
    // What a mod wants at an edge of the window goes there.
    if (s.flags & (SAT_SPRITE_PIN_LEFT | SAT_SPRITE_PIN_RIGHT))
      for (float &v : x)
        v += s.flags & SAT_SPRITE_PIN_LEFT ? -aside : aside;
    // A plain polygon over the whole picture, a fade or a flash, covers what lies beside it too.
    else if (aside > 0 && (s.flags & SAT_SPRITE_MESH) && !(s.flags & SAT_SPRITE_TEXTURED)) {
      const float last =
          static_cast<float>(now.scene->width / (now.scene->width > 352 ? 2 : 1)) - 2;
      const auto edge = [&](float v) { return v <= 1 || v >= last; };
      if (std::all_of(x, x + 4, edge) && *std::min_element(x, x + 4) <= 1 &&
          *std::max_element(x, x + 4) >= last)
        for (float &v : x)
          v += v <= 1 ? -aside : aside;
    }
    const auto [left, right] = std::minmax({x[0], x[1], x[2], x[3]});
    const auto [top, bottom] = std::minmax({y[0], y[1], y[2], y[3]});
    float area = 0;
    for (int k = 0; k < 4; ++k)
      area += x[k] * y[(k + 1) & 3] - x[(k + 1) & 3] * y[k];
    const bool level = right - left < 1 || bottom - top < 1;
    if (s.flags & SAT_SPRITE_LINE ||
        (!level && std::abs(area) < std::max(right - left, bottom - top))) {
      // One dot thick across its longer axis.
      const int far = (s.flags & SAT_SPRITE_LINE) ? 1
                      : std::hypot(x[2] - x[0], y[2] - y[0]) >= std::hypot(x[3] - x[1], y[3] - y[1])
                          ? 2
                          : 3;
      const int near = far == 3 ? 1 : 0;
      const float ax = x[near], ay = y[near], bx = x[far], by = y[far];
      const bool across = std::abs(bx - ax) >= std::abs(by - ay);
      const float length = std::max({std::abs(bx - ax), std::abs(by - ay), 1.0f});
      float ux = (bx - ax) / length / 2, uy = (by - ay) / length / 2;
      if (bx == ax && by == ay)
        ux = 0.5f;
      const float nx = across ? 0 : 0.5f, ny = across ? 0.5f : 0;
      const float cx = 0.5f, cy = 0.5f;
      x[0] = ax - ux - nx + cx, y[0] = ay - uy - ny + cy;
      x[1] = bx + ux - nx + cx, y[1] = by + uy - ny + cy;
      x[2] = bx + ux + nx + cx, y[2] = by + uy + ny + cy;
      x[3] = ax - ux + nx + cx, y[3] = ay - uy + ny + cy;
    } else {
      const float mx = (x[0] + x[1] + x[2] + x[3]) / 4, my = (y[0] + y[1] + y[2] + y[3]) / 4;
      const bool flat = right - left < 1, low = bottom - top < 1;
      for (int k = 0; k < 4; ++k) {
        x[k] += flat ? static_cast<float>(k == 1 || k == 2)
                     : 0.5f + 0.5f * std::clamp((x[k] - mx) * 2, -1.0f, 1.0f);
        y[k] += low ? static_cast<float>(k >= 2)
                    : 0.5f + 0.5f * std::clamp((y[k] - my) * 2, -1.0f, 1.0f);
      }
    }
    // The chip joins the two outer edges by lines: straight along each, bent between them unless
    // opposite sides are parallel. Small pieces follow the bend.
    const float bend = std::abs(x[0] - x[1] + x[2] - x[3]) + std::abs(y[0] - y[1] + y[2] - y[3]);
    const int pieces = bend < 0.75f ? 1 : bend < 24 ? 4 : 8;
    const auto at = [&](int i, int j) {
      const float a = static_cast<float>(i) / static_cast<float>(pieces),
                  b = static_cast<float>(j) / static_cast<float>(pieces);
      const auto mix = [&](const float *c) {
        const float l = c[0] + (c[3] - c[0]) * b, r = c[1] + (c[2] - c[1]) * b;
        return l + (r - l) * a;
      };
      vertices.push_back({mix(x) + aside, mix(y), a, b, index});
    };
    for (int j = 0; j < pieces; ++j)
      for (int i = 0; i < pieces; ++i)
        at(i, j), at(i + 1, j), at(i, j + 1), at(i, j + 1), at(i + 1, j), at(i + 1, j + 1);
  }

  // Colours of the moment: each palette between itself and the one its first line had before.
  void fade(float back) {
    const sat_scene &a = *before.scene, &b = *now.scene;
    motion::fades(a, b, back, lines);
    palettes.assign(b.palettes, {});
    bool moved = false;
    if (a.height != b.height)
      return palettes.clear();
    for (unsigned y = 0, done = 0; y < b.height && done < b.palettes; ++y) {
      const unsigned i = b.line[y].palette;
      if (!b.line[y].shown || i != done)
        continue;
      ++done;
      for (unsigned c = 0; c < 2048; ++c) {
        const uint32_t to = b.palette[i][c];
        palettes[i][c] =
            a.line[y].shown ? motion::color(a.palette[a.line[y].palette][c], to, back) : to;
        moved |= palettes[i][c] != to;
      }
    }
    if (!moved)
      palettes.clear();
  }

  void gather(float back, bool blend) {
    vertices.clear();
    runs.clear();
    const auto &list = now.drawing->sprites;
    for (size_t i = 0; i < list.size(); ++i) {
      if (list[i].flags & SAT_SPRITE_HIDDEN)
        continue;
      const unsigned effect = list[i].mode & 7;
      const bool mesh = blend && (list[i].mode & 0x100);
      const unsigned kind = effect == 1         ? (mesh ? MESH_SHADOW : SHADOW)
                            : mesh              ? MESH
                            : (effect & 3) == 3 ? HALF
                                                : OPAQUE;
      const auto first = static_cast<unsigned>(vertices.size());
      corners(list[i], static_cast<uint32_t>(i), shift.empty() ? nullptr : &shift[i], back);
      const auto count = static_cast<unsigned>(vertices.size()) - first;
      const bool pinned = list[i].flags & (SAT_SPRITE_PIN_LEFT | SAT_SPRITE_PIN_RIGHT);
      if (!runs.empty() && runs.back().kind == kind && runs.back().pinned == pinned)
        runs.back().count += count;
      else
        runs.push_back({kind, first, count, pinned});
    }
  }

  void clear() {
    if (!device)
      return;
    SDL_ReleaseGPUGraphicsPipeline(device, layers);
    SDL_ReleaseGPUGraphicsPipeline(device, average);
    for (auto *&p : sprites)
      SDL_ReleaseGPUGraphicsPipeline(device, p), p = nullptr;
    for (auto *t : {codes, colors, mesh_codes, mesh_colors, samples, picture, retired})
      SDL_ReleaseGPUTexture(device, t);
    for (Store &s : store)
      SDL_ReleaseGPUBuffer(device, s.buffer), SDL_ReleaseGPUTransferBuffer(device, s.way), s = {};
    layers = average = nullptr;
    codes = colors = mesh_codes = mesh_colors = samples = picture = retired = nullptr;
    device = nullptr;
  }

public:
  Hardware() = default;
  Hardware(const Hardware &) = delete;
  Hardware &operator=(const Hardware &) = delete;
  ~Hardware() { clear(); }

  bool start(SDL_GPUDevice *on) {
    device = on;
    if (on && build())
      return true;
    if (on)
      SDL_Log("The hardware renderer cannot run here: %s", SDL_GetError());
    clear();
    return false;
  }
  // Before the device goes.
  void stop() { clear(); }
  explicit operator bool() const { return device != nullptr; }

  static bool draws(const sat_scene &s, const Drawing *d) {
    return d && d->whole && !s.native && !s.odd && s.lines == s.height && s.height && s.width;
  }

  // Takes the next picture of the game in exchange for storage. `follows`: it goes on from the one
  // before it, so there are moments between the two.
  void next(std::unique_ptr<sat_scene> &scene, std::shared_ptr<Drawing> drawing, bool follows) {
    std::swap(before, now);
    std::swap(now.scene, scene);
    now.drawing = std::move(drawing);
    if (follows && before.drawing)
      shift = motion::sprites(before.drawing->sprites, course, now.drawing->sprites);
    else {
      before.drawing = nullptr;
      shift.clear(), course.clear();
    }
    fresh = true;
  }
  bool ready() const { return device && now.drawing; }
  // The images of a mod, for every list from now on.
  void use(std::shared_ptr<const Images> with) { images = std::move(with), pictured = false; }

  // Draws the moment `phase` of the way from the picture before to the newest, 1.
  SDL_GPUTexture *draw(float phase, int w, int h, const Look &look) {
    constexpr int LARGEST = 8192;
    int n = std::max(look.across, 1);
    while (n > 1 && std::max(w, h) > LARGEST / n)
      n /= 2;
    if (!ready() || w < 1 || h < 1 || w > LARGEST || h > LARGEST || !resize(w, h, n))
      return nullptr;
    const sat_scene &s = *now.scene;
    const float back = before.drawing ? 1 - std::clamp(phase, 0.0f, 1.0f) : 0;
    lines.assign(s.line, s.line + s.height);
    if (back > 0)
      motion::layers(*before.scene, s, back, lines);
    if (back > 0 && look.fades)
      fade(back);
    else
      palettes.clear();
    aside = static_cast<float>(std::max(look.side, 0) / (s.width > 352 ? 2 : 1));
    const auto [left, right] = ends(s, lines, look.side);
    gather(back, look.blend);
    SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(device);
    if (!commands)
      return nullptr;
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
    bool ok = put(copy, LINES, lines.data(), lines.size() * sizeof lines[0]) &&
              put(copy, VERTICES, vertices.data(), vertices.size() * sizeof vertices[0]);
    if (ok && !pictured)
      pictured = put(copy, IMAGES, images ? images->dots.data() : nullptr,
                     images ? images->dots.size() * sizeof images->dots[0] : 0);
    if (fresh) {
      const Drawing &d = *now.drawing;
      ok = ok && put(copy, SURFACES, s.surface, s.surfaces * sizeof s.surface[0]) &&
           put(copy, MEMORY, s.v2, sizeof s.v2 + sizeof s.cram + sizeof s.fb) &&
           put(copy, SPRITES, d.sprites.data(), d.sprites.size() * sizeof(sat_scene_sprite)) &&
           put(copy, CHARACTERS, d.memory.data(), d.memory.size());
    }
    if (fresh || faded || !palettes.empty())
      ok = ok && (palettes.empty()
                      ? put(copy, PALETTES, s.palette, s.palettes * sizeof s.palette[0])
                      : put(copy, PALETTES, palettes.data(), palettes.size() * sizeof palettes[0]));
    faded = !palettes.empty(); // these are not the scene's own
    fresh = fresh && !ok;
    SDL_EndGPUCopyPass(copy);
    if (!ok) {
      SDL_SubmitGPUCommandBuffer(commands);
      return nullptr;
    }
    const uint16_t fill = now.drawing->fill;
    SDL_GPUColorTargetInfo target[4]{};
    target[0].texture = codes;
    // For whole numbers Vulkan takes the bits as they are, Metal converts the value.
    const char *driver = SDL_GetGPUDeviceDriver(device);
    target[0].clear_color.r = driver && !std::strcmp(driver, "vulkan")
                                  ? std::bit_cast<float>(uint32_t{fill})
                                  : static_cast<float>(fill);
    target[1].texture = colors;
    const auto channel = [&](unsigned at) { return static_cast<float>(fill >> at & 31) * 8 / 255; };
    target[1].clear_color = {channel(0), channel(5), channel(10), fill & 0x8000 ? 0.5f : 0.0f};
    target[2].texture = mesh_codes;
    target[3].texture = mesh_colors;
    for (auto &t : target)
      t.load_op = SDL_GPU_LOADOP_CLEAR, t.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(commands, target, 4, nullptr);
    const unsigned halves = s.width > 352 ? 2 : 1;
    const auto beside = static_cast<uint32_t>(std::max(look.side, 0));
    const float size[2] = {static_cast<float>((s.width + 2 * beside) / halves),
                           static_cast<float>(s.height)};
    const struct {
      float scale[2];
      uint32_t height, blend, polygons, sprites, side, width;
    } dots = {{static_cast<float>(w * n) / size[0], static_cast<float>(h * n) / size[1]},
              s.height,
              look.blend,
              static_cast<uint32_t>(look.polygons),
              static_cast<uint32_t>(look.sprites),
              beside / halves,
              s.width / halves};
    SDL_PushGPUVertexUniformData(commands, 0, size, sizeof size);
    SDL_PushGPUFragmentUniformData(commands, 0, &dots, sizeof dots);
    SDL_SetGPUBlendConstants(pass, {0.75f, 0.75f, 0.75f, 0.75f});
    const SDL_GPUBufferBinding from{store[VERTICES].buffer, 0};
    SDL_GPUBuffer *const reads[] = {store[SPRITES].buffer, store[CHARACTERS].buffer,
                                    store[LINES].buffer, store[PALETTES].buffer,
                                    store[IMAGES].buffer};
    const int across = static_cast<int>(s.width) + 2 * static_cast<int>(beside);
    const int from_x = (static_cast<int>(beside) - static_cast<int>(left)) * w * n / across;
    const int to_x = (static_cast<int>(beside + s.width + right)) * w * n / across;
    const SDL_Rect whole{0, 0, w * n, h * n}, room{from_x, 0, to_x - from_x, h * n};
    for (const Run &run : runs) {
      SDL_SetGPUScissor(pass, run.pinned ? &whole : &room);
      SDL_BindGPUGraphicsPipeline(pass, sprites[run.kind]);
      SDL_BindGPUVertexBuffers(pass, 0, &from, 1);
      SDL_BindGPUFragmentStorageBuffers(pass, 0, reads, 5);
      SDL_DrawGPUPrimitives(pass, run.count, 1, run.first, 0);
    }
    SDL_EndGPURenderPass(pass);
    SDL_GPUColorTargetInfo shown{};
    shown.texture = n > 1 ? samples : picture;
    shown.load_op = SDL_GPU_LOADOP_DONT_CARE;
    shown.store_op = SDL_GPU_STOREOP_STORE;
    pass = SDL_BeginGPURenderPass(commands, &shown, 1, nullptr);
    const uint32_t place[8] = {s.width,
                               s.height,
                               static_cast<uint32_t>(w * n),
                               static_cast<uint32_t>(h * n),
                               1,
                               static_cast<uint32_t>(look.layers),
                               beside,
                               left << 16 | right};
    SDL_GPUBuffer *const tables[] = {store[LINES].buffer, store[SURFACES].buffer,
                                     store[PALETTES].buffer, store[MEMORY].buffer};
    SDL_GPUTexture *const images[] = {codes, colors, mesh_codes, mesh_colors};
    SDL_BindGPUGraphicsPipeline(pass, layers);
    SDL_BindGPUFragmentStorageTextures(pass, 0, images, 4);
    SDL_BindGPUFragmentStorageBuffers(pass, 0, tables, 4);
    SDL_PushGPUFragmentUniformData(commands, 0, place, sizeof place);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    if (n > 1) {
      shown.texture = picture;
      pass = SDL_BeginGPURenderPass(commands, &shown, 1, nullptr);
      const uint32_t of[4] = {static_cast<uint32_t>(n), 0, 0, 0};
      SDL_BindGPUGraphicsPipeline(pass, average);
      SDL_BindGPUFragmentStorageTextures(pass, 0, &samples, 1);
      SDL_PushGPUFragmentUniformData(commands, 0, of, sizeof of);
      SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
      SDL_EndGPURenderPass(pass);
    }
    return SDL_SubmitGPUCommandBuffer(commands) ? picture : nullptr;
  }

  // How many of the dots beside the picture its layers fill, left and right: as far as the room
  // goes on (ADR 0434). The layer's own scroll tells where the picture stands; the title's position
  // only tells which of its repeats, and that the layer does show the room.
  static std::pair<uint32_t, uint32_t> ends(const sat_scene &s,
                                            const std::vector<sat_scene_line> &lines, int side) {
    const int most = std::clamp(side, 0, 65535), width = static_cast<int>(s.width);
    const auto all = static_cast<uint32_t>(most);
    if (!s.room[0] || lines.empty())
      return {all, all};
    const sat_scene_layer &layer = lines[lines.size() / 2].layer[s.room[0] - 1];
    const int place = static_cast<int>(layer.sx >> 16) - s.room[1];
    const int off = ((place + 512) & 1023) - 512, at = s.room[1] + off;
    if (!layer.on || std::abs(off) > 64 || at < s.room[2] || at + width > s.room[3])
      return {0, 0};
    return {static_cast<uint32_t>(std::min(at - s.room[2], most)),
            static_cast<uint32_t>(std::min(s.room[3] - at - width, most))};
  }

  // The last drawing, for tests: RGBA8.
  std::vector<uint8_t> pixels() {
    std::vector<uint8_t> out(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
    const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,
                                               static_cast<uint32_t>(out.size()), 0};
    SDL_GPUTransferBuffer *way = SDL_CreateGPUTransferBuffer(device, &info);
    SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
    SDL_GPUTextureRegion from{};
    from.texture = picture;
    from.w = static_cast<uint32_t>(width), from.h = static_cast<uint32_t>(height), from.d = 1;
    const SDL_GPUTextureTransferInfo to{way, 0, 0, 0};
    SDL_DownloadFromGPUTexture(copy, &from, &to);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
    SDL_WaitForGPUFences(device, true, &fence, 1);
    SDL_ReleaseGPUFence(device, fence);
    if (const void *map = SDL_MapGPUTransferBuffer(device, way, false))
      std::memcpy(out.data(), map, out.size());
    SDL_UnmapGPUTransferBuffer(device, way);
    SDL_ReleaseGPUTransferBuffer(device, way);
    return out;
  }
};
