#pragma once
// The hardware renderer (ADR 0398): the same scene as the software renderer draws, drawn by the
// graphics processor at any size, and between two pictures of the game at any moment. It reads the
// machine and changes nothing in it. A picture it cannot draw is left to the software renderer.
extern "C" {
#include "scene.h"
}
#include "shaders.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

// What a VDP1 frame buffer holds, as far as it can be drawn again.
struct Drawing {
  std::vector<sat_scene_sprite> sprites;
  std::vector<uint8_t> memory; // VDP1 VRAM when the list was issued
  uint16_t fill = 0;
  bool whole = false;  // cleared all over, then drawn into by one list
  bool listed = false; // that list was issued
};

// Follows the two frame buffers on the game's thread. A list the chip had no time to finish is
// taken whole: what the console leaves out then is drawn here.
class Recorder {
  std::shared_ptr<Drawing> buffer[2];
  std::shared_ptr<Drawing> &fresh(unsigned which) {
    return buffer[which] = std::make_shared<Drawing>();
  }

  void hear(const sat_video &v, sat_buffer_event event) {
    const unsigned back = v.front ^ 1;
    switch (event) {
    case SAT_BUFFER_CLEAR: {
      const unsigned wide = v.width > 352 ? v.width / 2 : v.width;
      const bool all = !(v.clear_from >> 9) && !(v.clear_from & 511) &&
                       ((v.clear_to >> 9) + 1u) * 8 >= wide &&
                       (v.clear_to & 511) + 1u >= std::min(v.height, 256u);
      const auto &held = buffer[v.front];
      // A part cleared in a buffer that is empty already changes nothing.
      const bool empty = held && held->whole && held->sprites.empty() && held->fill == v.clear_fill;
      Drawing &d = *fresh(v.front);
      d.fill = v.clear_fill;
      d.whole = wanted && (all || empty);
      break;
    }
    case SAT_BUFFER_DRAW: {
      auto &at = buffer[back];
      if (!at || !at->whole || at->listed) {
        fresh(back)->listed = true;
        break;
      }
      at->listed = true;
      at->sprites.resize(SPRITES);
      const int count = sat_scene_sprites(&v, at->sprites.data(), SPRITES);
      at->whole = count >= 0;
      at->sprites.resize(static_cast<size_t>(std::max(count, 0)));
      at->memory.assign(v.v1, v.v1 + sizeof v.v1);
      break;
    }
    case SAT_BUFFER_TOUCHED:
      if (buffer[back])
        buffer[back]->whole = false;
      break;
    case SAT_BUFFER_LOST:
      buffer[0] = buffer[1] = nullptr;
      break;
    }
  }

public:
  static constexpr unsigned SPRITES = 16384;
  bool wanted = false;
  void attach(sat_video &v) {
    v.buffers_context = this;
    v.buffers = [](void *to, const sat_video *from, sat_buffer_event event) {
      static_cast<Recorder *>(to)->hear(*from, event);
    };
  }
  // What the buffer on display holds.
  std::shared_ptr<Drawing> shown(const sat_video &v) const { return buffer[v.front]; }
};

// Where things were a picture earlier.
namespace motion {
inline constexpr int LEAP = 64; // dots; further is another place, not a movement

struct Shift {
  float x[4] = {}, y[4] = {};
};

// Finds each sprite's predecessor: the same character or colour, whose corners are nearest. A
// corner shared by polygons moves as one, or the mesh would tear.
inline std::vector<Shift> sprites(const std::vector<sat_scene_sprite> &from,
                                  const std::vector<sat_scene_sprite> &to) {
  std::vector<Shift> shift(to.size());
  const auto key = [](const sat_scene_sprite &s) {
    uint64_t k = 14695981039346656037u;
    for (uint32_t part : {s.mode, s.color, s.source, s.width << 16 | s.height, s.flags})
      k = (k ^ part) * 1099511628211u;
    return k;
  };
  std::unordered_map<uint64_t, std::vector<uint32_t>> known;
  known.reserve(from.size());
  for (size_t i = 0; i < from.size(); ++i)
    known[key(from[i])].push_back(static_cast<uint32_t>(i));
  struct Corner {
    float x = 0, y = 0;
    unsigned count = 0;
  };
  std::unordered_map<uint32_t, Corner> corners;
  corners.reserve(to.size() * 2);
  const auto place = [](const sat_scene_sprite &s, int k) {
    return static_cast<uint32_t>(s.x[k]) << 16 | (static_cast<uint32_t>(s.y[k]) & 0xffff);
  };
  std::vector<uint8_t> found(to.size());
  for (size_t i = 0; i < to.size(); ++i) {
    const auto list = known.find(key(to[i]));
    if (list == known.end())
      continue;
    const sat_scene_sprite &s = to[i];
    size_t best = 0;
    int least = 4 * LEAP;
    for (size_t j = 0; j < list->second.size(); ++j) {
      const sat_scene_sprite &o = from[list->second[j]];
      int far = 0, sum = 0;
      for (int k = 0; k < 4; ++k) {
        const int dx = std::abs(s.x[k] - o.x[k]), dy = std::abs(s.y[k] - o.y[k]);
        far = std::max({far, dx, dy});
        sum += dx + dy;
      }
      if (far <= LEAP && sum < least) {
        least = sum;
        best = j + 1;
        if (!sum)
          break;
      }
    }
    if (!best)
      continue;
    const sat_scene_sprite &o = from[list->second[best - 1]];
    list->second[best - 1] = list->second.back();
    list->second.pop_back();
    found[i] = 1;
    for (int k = 0; k < 4; ++k) {
      shift[i].x[k] = static_cast<float>(o.x[k] - s.x[k]);
      shift[i].y[k] = static_cast<float>(o.y[k] - s.y[k]);
      if (s.flags & SAT_SPRITE_MESH) {
        Corner &c = corners[place(s, k)];
        c.x += shift[i].x[k], c.y += shift[i].y[k], ++c.count;
      }
    }
  }
  for (size_t i = 0; i < to.size(); ++i) {
    if (!(to[i].flags & SAT_SPRITE_MESH))
      continue;
    Corner all;
    bool missing[4] = {};
    for (int k = 0; k < 4; ++k) {
      const auto at = corners.find(place(to[i], k));
      if ((missing[k] = at == corners.end()))
        continue;
      const float n = static_cast<float>(at->second.count);
      shift[i].x[k] = at->second.x / n, shift[i].y[k] = at->second.y / n;
      all.x += shift[i].x[k], all.y += shift[i].y[k], ++all.count;
    }
    if (all.count) // a new face of a known body goes with it
      for (int k = 0; k < 4; ++k)
        if (missing[k])
          shift[i].x[k] = all.x / static_cast<float>(all.count),
          shift[i].y[k] = all.y / static_cast<float>(all.count);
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
  };
  // A storage or vertex buffer that grows, and what is waiting to be copied to it.
  struct Store {
    SDL_GPUBuffer *buffer = nullptr;
    SDL_GPUTransferBuffer *way = nullptr;
    uint32_t size = 0;
  };
  enum { LINES, SURFACES, PALETTES, MEMORY, SPRITES, CHARACTERS, VERTICES, STORES };
  enum { OPAQUE, SHADOW, HALF, KINDS };

  SDL_GPUDevice *device = nullptr;
  SDL_GPUGraphicsPipeline *layers = nullptr, *sprites[KINDS] = {};
  SDL_GPUTexture *codes = nullptr, *colors = nullptr, *picture = nullptr, *retired = nullptr;
  Store store[STORES];
  Moment before, now;
  std::vector<motion::Shift> shift;
  std::vector<sat_scene_line> lines;
  std::vector<Vertex> vertices;
  std::vector<Run> runs;
  int width = 0, height = 0;
  bool fresh = false;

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
                  *dots = SAT_SHADER(picture_frag, true, 2, 4, 1),
                  *corner = SAT_SHADER(sprite_vert, false, 0, 0, 1),
                  *texel = SAT_SHADER(sprite_frag, true, 0, 2, 1);
#undef SAT_SHADER
    bool ok = full && dots && corner && texel;
    if (ok) {
      SDL_GPUGraphicsPipelineCreateInfo info{};
      SDL_GPUColorTargetDescription target[2]{};
      target[0].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
      info.vertex_shader = full;
      info.fragment_shader = dots;
      info.target_info.color_target_descriptions = target;
      info.target_info.num_color_targets = 1;
      layers = SDL_CreateGPUGraphicsPipeline(device, &info);
      const SDL_GPUVertexBufferDescription from{0, sizeof(Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX,
                                                0};
      const SDL_GPUVertexAttribute parts[] = {{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 0},
                                              {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 8},
                                              {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, 16}};
      info.vertex_input_state = {&from, 1, parts, 3};
      info.vertex_shader = corner;
      info.fragment_shader = texel;
      info.target_info.num_color_targets = 2;
      target[0].format = SDL_GPU_TEXTUREFORMAT_R16_UINT;
      target[1].format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
      for (unsigned kind = 0; kind < KINDS; ++kind) {
        SDL_GPUColorTargetBlendState &blend = target[1].blend_state;
        // The alpha of a colour is one half: see sprite.frag.
        if (kind != OPAQUE) {
          blend.enable_blend = true;
          blend.color_blend_op = blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
          blend.src_color_blendfactor =
              kind == HALF ? SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA : SDL_GPU_BLENDFACTOR_ZERO;
          blend.dst_color_blendfactor = kind == HALF ? SDL_GPU_BLENDFACTOR_DST_ALPHA
                                                     : SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
          blend.src_alpha_blendfactor =
              kind == HALF ? SDL_GPU_BLENDFACTOR_ONE : SDL_GPU_BLENDFACTOR_ZERO;
          blend.dst_alpha_blendfactor =
              kind == HALF ? SDL_GPU_BLENDFACTOR_ZERO : SDL_GPU_BLENDFACTOR_ONE;
        }
        target[0].blend_state.enable_color_write_mask = kind == SHADOW;
        sprites[kind] = SDL_CreateGPUGraphicsPipeline(device, &info);
        ok = ok && sprites[kind];
      }
      ok = ok && layers;
    }
    for (SDL_GPUShader *made : {full, dots, corner, texel})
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

  bool resize(int w, int h) {
    if (picture && w == width && h == height)
      return true;
    SDL_ReleaseGPUTexture(device, retired);
    retired = picture; // the window may still show it
    SDL_ReleaseGPUTexture(device, codes);
    SDL_ReleaseGPUTexture(device, colors);
    const auto make = [&](SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags read) {
      SDL_GPUTextureCreateInfo info{};
      info.type = SDL_GPU_TEXTURETYPE_2D;
      info.format = format;
      info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | read;
      info.width = static_cast<uint32_t>(w);
      info.height = static_cast<uint32_t>(h);
      info.layer_count_or_depth = info.num_levels = 1;
      return SDL_CreateGPUTexture(device, &info);
    };
    codes = make(SDL_GPU_TEXTUREFORMAT_R16_UINT, SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ);
    colors = make(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ);
    picture = make(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    width = w, height = h;
    return codes && colors && picture;
  }

  // The corners of a sprite where its dots end, not where their numbers are: a dot is a square,
  // and the last one is drawn too.
  void corners(const sat_scene_sprite &s, uint32_t index, const motion::Shift *moved, float back) {
    float x[4], y[4];
    for (int k = 0; k < 4; ++k) {
      x[k] = static_cast<float>(s.x[k]) + (moved ? moved->x[k] * back : 0);
      y[k] = static_cast<float>(s.y[k]) + (moved ? moved->y[k] * back : 0);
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
      vertices.push_back({mix(x), mix(y), a, b, index});
    };
    for (int j = 0; j < pieces; ++j)
      for (int i = 0; i < pieces; ++i)
        at(i, j), at(i + 1, j), at(i, j + 1), at(i, j + 1), at(i + 1, j), at(i + 1, j + 1);
  }

  void gather(float back) {
    vertices.clear();
    runs.clear();
    const auto &list = now.drawing->sprites;
    for (size_t i = 0; i < list.size(); ++i) {
      const unsigned effect = list[i].mode & 7;
      const unsigned kind = effect == 1 ? SHADOW : (effect & 3) == 3 ? HALF : OPAQUE;
      const auto first = static_cast<unsigned>(vertices.size());
      corners(list[i], static_cast<uint32_t>(i), shift.empty() ? nullptr : &shift[i], back);
      const auto count = static_cast<unsigned>(vertices.size()) - first;
      if (!runs.empty() && runs.back().kind == kind)
        runs.back().count += count;
      else
        runs.push_back({kind, first, count});
    }
  }

  void clear() {
    if (!device)
      return;
    SDL_ReleaseGPUGraphicsPipeline(device, layers);
    for (auto *&p : sprites)
      SDL_ReleaseGPUGraphicsPipeline(device, p), p = nullptr;
    for (auto *t : {codes, colors, picture, retired})
      SDL_ReleaseGPUTexture(device, t);
    for (Store &s : store)
      SDL_ReleaseGPUBuffer(device, s.buffer), SDL_ReleaseGPUTransferBuffer(device, s.way), s = {};
    layers = nullptr;
    codes = colors = picture = retired = nullptr;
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
    shift.clear();
    if (follows && before.drawing)
      shift = motion::sprites(before.drawing->sprites, now.drawing->sprites);
    else
      before.drawing = nullptr;
    fresh = true;
  }
  bool ready() const { return device && now.drawing; }

  // Draws the moment `phase` of the way from the picture before to the newest, 1.
  SDL_GPUTexture *draw(float phase, int w, int h) {
    if (!ready() || w < 1 || h < 1 || w > 8192 || h > 8192 || !resize(w, h))
      return nullptr;
    const sat_scene &s = *now.scene;
    const float back = before.drawing ? 1 - std::clamp(phase, 0.0f, 1.0f) : 0;
    lines.assign(s.line, s.line + s.height);
    if (back > 0)
      motion::layers(*before.scene, s, back, lines);
    gather(back);
    SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(device);
    if (!commands)
      return nullptr;
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
    bool ok = put(copy, LINES, lines.data(), lines.size() * sizeof lines[0]) &&
              put(copy, VERTICES, vertices.data(), vertices.size() * sizeof vertices[0]);
    if (fresh) {
      const Drawing &d = *now.drawing;
      ok = ok && put(copy, SURFACES, s.surface, s.surfaces * sizeof s.surface[0]) &&
           put(copy, PALETTES, s.palette, s.palettes * sizeof s.palette[0]) &&
           put(copy, MEMORY, s.v2, sizeof s.v2 + sizeof s.cram + sizeof s.fb) &&
           put(copy, SPRITES, d.sprites.data(), d.sprites.size() * sizeof(sat_scene_sprite)) &&
           put(copy, CHARACTERS, d.memory.data(), d.memory.size());
      fresh = !ok;
    }
    SDL_EndGPUCopyPass(copy);
    if (!ok) {
      SDL_SubmitGPUCommandBuffer(commands);
      return nullptr;
    }
    const uint16_t fill = now.drawing->fill;
    SDL_GPUColorTargetInfo target[2]{};
    target[0].texture = codes;
    target[0].clear_color.r = static_cast<float>(fill);
    target[1].texture = colors;
    const auto channel = [&](unsigned at) { return static_cast<float>(fill >> at & 31) * 8 / 255; };
    target[1].clear_color = {channel(0), channel(5), channel(10), fill & 0x8000 ? 0.5f : 0.0f};
    for (auto &t : target)
      t.load_op = SDL_GPU_LOADOP_CLEAR, t.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(commands, target, 2, nullptr);
    const float size[2] = {static_cast<float>(s.width > 352 ? s.width / 2 : s.width),
                           static_cast<float>(s.height)};
    const float scale[2] = {static_cast<float>(w) / size[0], static_cast<float>(h) / size[1]};
    SDL_PushGPUVertexUniformData(commands, 0, size, sizeof size);
    SDL_PushGPUFragmentUniformData(commands, 0, scale, sizeof scale);
    const SDL_GPUBufferBinding from{store[VERTICES].buffer, 0};
    SDL_GPUBuffer *const reads[] = {store[SPRITES].buffer, store[CHARACTERS].buffer};
    for (const Run &run : runs) {
      SDL_BindGPUGraphicsPipeline(pass, sprites[run.kind]);
      SDL_BindGPUVertexBuffers(pass, 0, &from, 1);
      SDL_BindGPUFragmentStorageBuffers(pass, 0, reads, 2);
      SDL_DrawGPUPrimitives(pass, run.count, 1, run.first, 0);
    }
    SDL_EndGPURenderPass(pass);
    SDL_GPUColorTargetInfo shown{};
    shown.texture = picture;
    shown.load_op = SDL_GPU_LOADOP_DONT_CARE;
    shown.store_op = SDL_GPU_STOREOP_STORE;
    pass = SDL_BeginGPURenderPass(commands, &shown, 1, nullptr);
    const uint32_t place[8] = {
        s.width, s.height, static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1, 0, 0, 0};
    SDL_GPUBuffer *const tables[] = {store[LINES].buffer, store[SURFACES].buffer,
                                     store[PALETTES].buffer, store[MEMORY].buffer};
    SDL_GPUTexture *const images[] = {codes, colors};
    SDL_BindGPUGraphicsPipeline(pass, layers);
    SDL_BindGPUFragmentStorageTextures(pass, 0, images, 2);
    SDL_BindGPUFragmentStorageBuffers(pass, 0, tables, 4);
    SDL_PushGPUFragmentUniformData(commands, 0, place, sizeof place);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    return SDL_SubmitGPUCommandBuffer(commands) ? picture : nullptr;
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
