#pragma once
// The hardware renderer (ADR 0432): the same scenes as raster.c draws, drawn by the graphics processor at any size, and between two
// pictures of the game at any moment. It only reads scenes, and changes nothing in the machine.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "motion.hpp"
#include "scene.h"
#include "shaders.h"

// The triangles of a list that is drawn far to near, in that order. The console sorts every dot; this agrees with it where no two
// triangles pass through each other.
class Sorter {
 public:
  struct Triangle {
    const dc_vertex *v;  // three
    std::uint32_t number;
    float left, right, top, bottom, near, far, middle;
  };
  std::vector<Triangle> list;

  void add(const dc_vertex *v, std::uint32_t number) {
    Triangle t{v, number, 0, 0, 0, 0, 0, 0, (v[0].z + v[1].z + v[2].z) / 3};
    std::tie(t.left, t.right) = std::minmax({v[0].x, v[1].x, v[2].x});
    std::tie(t.top, t.bottom) = std::minmax({v[0].y, v[1].y, v[2].y});
    std::tie(t.far, t.near) = std::minmax({v[0].z, v[1].z, v[2].z});
    if (t.near == t.far) t.middle = t.far;
    list.push_back(t);
  }
  void sort() {
    std::stable_sort(list.begin(), list.end(), [](const Triangle &a, const Triangle &b) { return a.middle < b.middle; });
    // Their middles may mislead where they lean. Those that overlap are compared where they do.
    std::size_t leaning = 0;
    for (const Triangle &t : list) leaning += t.near != t.far;
    if (!leaning || list.size() * leaning > MOST) return;
    bool wrong = false;
    for (std::size_t i = 0; i < list.size() && !wrong; ++i)
      for (std::size_t j = i + 1; j < list.size() && !wrong; ++j) wrong = leans(list[i], list[j]) && order(list[i], list[j]) > 0;
    if (!wrong) return;
    before_.assign(list.size(), {});
    for (std::size_t i = 0; i < list.size(); ++i)
      for (std::size_t j = i + 1; j < list.size(); ++j) {
        if (!touches(list[i], list[j])) continue;
        const int way = leans(list[i], list[j]) ? order(list[i], list[j]) : -1;
        if (way > 0) before_[i].push_back(static_cast<std::uint32_t>(j));
        else if (way < 0) before_[j].push_back(static_cast<std::uint32_t>(i));
      }
    sorted_.clear(), state_.assign(list.size(), 0);
    for (std::size_t k = 0; k < list.size(); ++k) take(static_cast<std::uint32_t>(k));
    list.swap(sorted_);
  }

 private:
  static constexpr std::size_t MOST = 4000000;  // comparisons
  std::vector<std::vector<std::uint32_t>> before_;
  std::vector<Triangle> sorted_;
  std::vector<std::uint8_t> state_;
  std::vector<std::pair<std::uint32_t, std::size_t>> stack_;

  void take(std::uint32_t first) {  // after everything that must be before it; a circle is cut anywhere
    if (state_[first]) return;
    state_[first] = 1, stack_.assign(1, {first, 0});
    while (!stack_.empty()) {
      auto &[k, next] = stack_.back();
      if (next < before_[k].size()) {
        const std::uint32_t other = before_[k][next++];
        if (!state_[other]) state_[other] = 1, stack_.emplace_back(other, 0);
      } else sorted_.push_back(list[k]), stack_.pop_back();
    }
  }
  static bool touches(const Triangle &a, const Triangle &b) { return a.left < b.right && b.left < a.right && a.top < b.bottom && b.top < a.bottom; }
  static bool leans(const Triangle &a, const Triangle &b) { return touches(a, b) && a.far < b.near && b.far < a.near && (a.near != a.far || b.near != b.far); }
  static float depth(const Triangle &t, float x, float y) {
    const dc_vertex *v = t.v;
    const float area = (v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y);
    if (area == 0) return t.middle;
    const float b = ((x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (y - v[0].y)) / area, c = ((v[1].x - v[0].x) * (y - v[0].y) - (x - v[0].x) * (v[1].y - v[0].y)) / area;
    return v[0].z + b * (v[1].z - v[0].z) + c * (v[2].z - v[0].z);
  }
  // Below 0: the first is farther in the middle of what they share; above 0: nearer; 0: they share nothing, or lie together.
  static int order(const Triangle &a, const Triangle &b) {
    struct Point { float x, y; } shape[12], cut[12];
    int count = 3;
    for (int k = 0; k < 3; ++k) shape[k] = {a.v[k].x, a.v[k].y};
    const float turn = (b.v[1].x - b.v[0].x) * (b.v[2].y - b.v[0].y) - (b.v[2].x - b.v[0].x) * (b.v[1].y - b.v[0].y);
    for (int e = 0; e < 3 && count > 2; ++e) {
      const dc_vertex &p = b.v[e], &q = b.v[(e + 1) % 3];
      const auto side = [&](Point at) { const float s = (q.x - p.x) * (at.y - p.y) - (at.x - p.x) * (q.y - p.y); return turn > 0 ? s : -s; };
      int kept = 0;
      for (int k = 0; k < count; ++k) {
        const Point from = shape[k], to = shape[(k + 1) % count];
        const float s = side(from), t = side(to);
        if (s >= 0) cut[kept++] = from;
        if ((s > 0 && t < 0) || (s < 0 && t > 0)) cut[kept++] = {from.x + (to.x - from.x) * s / (s - t), from.y + (to.y - from.y) * s / (s - t)};
      }
      count = kept;
      std::copy_n(cut, kept, shape);
    }
    if (count < 3) return 0;
    float area = 0, x = 0, y = 0;
    for (int k = 0; k < count; ++k) {
      const Point &p = shape[k], &q = shape[(k + 1) % count];
      area += p.x * q.y - q.x * p.y, x += p.x / static_cast<float>(count), y += p.y / static_cast<float>(count);
    }
    if (std::abs(area) < 1) return 0;  // half a dot
    const float za = depth(a, x, y), zb = depth(b, x, y), by = za - zb;
    if (std::abs(by) <= 1e-4F * std::max(std::abs(za), std::abs(zb))) return a.number < b.number ? -1 : 1;
    return by < 0 ? -1 : 1;
  }
};

class Hardware {
 public:
  // How it is to look; the numbers of sv_effects.h.
  struct Look {
    int across = 1;  // samples a pixel, and as many down
    int polygons = 0, sprites = 0;
    bool fades = false;
  };

 private:
  struct Vertex {
    float x, y, z, w, u, v;
    float base[4], offset[4];  // r g b a
    std::uint32_t mode;
  };
  // Triangles that are drawn with the same settings.
  struct Run {
    std::uint32_t pipeline, first, count;
    const dc_texture *texture;
    unsigned sampler;
    int clip[4];
    bool same(const Run &o) const { return pipeline == o.pipeline && texture == o.texture && sampler == o.sampler && std::equal(clip, clip + 4, o.clip); }
  };
  struct Held { SDL_GPUTexture *texture; std::uint64_t used; };
  struct Store { SDL_GPUBuffer *buffer = nullptr; SDL_GPUTransferBuffer *way = nullptr; std::uint32_t size = 0; };
  enum : std::uint32_t { ENVIRONMENT = 3, TEXTURED = 4, OWN_ALPHA = 8, SOLID_TEXTURE = 16, OFFSET = 32, HOLES = 64, SHARP = 128 };  // polygon.frag

  SDL_GPUDevice *device = nullptr;
  SDL_GPUShader *corner = nullptr, *dot = nullptr;
  SDL_GPUGraphicsPipeline *average = nullptr;
  std::unordered_map<std::uint32_t, SDL_GPUGraphicsPipeline *> pipelines;  // by how they blend and compare
  SDL_GPUSampler *samplers[18] = {};                                       // repeat, mirror, clamp across, and down; plain or blended
  std::unordered_map<std::uint64_t, Held> textures;                        // by dc_texture.id
  SDL_GPUTexture *none = nullptr;                                          // for a polygon without one
  SDL_GPUTexture *samples = nullptr, *depth = nullptr, *picture = nullptr, *retired = nullptr;
  Store corners, texels;
  const dc_scene *before = nullptr, *now = nullptr;
  std::vector<motion::Shift> shift, course;
  std::vector<dc_vertex> placed;
  std::vector<Vertex> vertices;
  std::vector<Run> runs;
  Sorter sorter;
  std::uint64_t drawings = 0;
  bool filled = false;  // `none`
  int width = 0, height = 0, density = 0;

  SDL_GPUShader *shader(const std::uint32_t *spirv, std::size_t bytes, const char *const *metal, bool fragment, unsigned pictures, unsigned uniforms) {
    SDL_GPUShaderCreateInfo info{};
    std::string text;
    if (SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_SPIRV) info.code = reinterpret_cast<const Uint8 *>(spirv), info.code_size = bytes, info.format = SDL_GPU_SHADERFORMAT_SPIRV, info.entrypoint = "main";
    else {
      while (*metal) text += *metal++;
      info.code = reinterpret_cast<const Uint8 *>(text.c_str()), info.code_size = text.size(), info.format = SDL_GPU_SHADERFORMAT_MSL, info.entrypoint = "main0";
    }
    info.stage = fragment ? SDL_GPU_SHADERSTAGE_FRAGMENT : SDL_GPU_SHADERSTAGE_VERTEX;
    info.num_samplers = pictures, info.num_uniform_buffers = uniforms;
    return SDL_CreateGPUShader(device, &info);
  }
  SDL_GPUTexture *image(SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage, int w, int h) {
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D, info.format = format, info.usage = usage;
    info.width = static_cast<std::uint32_t>(w), info.height = static_cast<std::uint32_t>(h), info.layer_count_or_depth = info.num_levels = 1;
    return SDL_CreateGPUTexture(device, &info);
  }

  bool build() {
#define DC_SHADER(name, fragment, pictures, uniforms) shader(shaders::name##_spv, sizeof shaders::name##_spv, shaders::name##_msl, fragment, pictures, uniforms)
    SDL_GPUShader *full = DC_SHADER(full_vert, false, 0, 0), *mean = DC_SHADER(average_frag, true, 1, 1);
    corner = DC_SHADER(polygon_vert, false, 0, 1), dot = DC_SHADER(polygon_frag, true, 1, 1);
#undef DC_SHADER
    if (full && mean) {
      SDL_GPUGraphicsPipelineCreateInfo info{};
      SDL_GPUColorTargetDescription target{};
      target.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
      info.vertex_shader = full, info.fragment_shader = mean;
      info.target_info.color_target_descriptions = &target, info.target_info.num_color_targets = 1;
      average = SDL_CreateGPUGraphicsPipeline(device, &info);
    }
    if (full) SDL_ReleaseGPUShader(device, full);
    if (mean) SDL_ReleaseGPUShader(device, mean);
    bool ok = average && corner && dot && SDL_GPUTextureSupportsFormat(device, SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
    static constexpr SDL_GPUSamplerAddressMode ways[] = {SDL_GPU_SAMPLERADDRESSMODE_REPEAT, SDL_GPU_SAMPLERADDRESSMODE_MIRRORED_REPEAT, SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE};
    for (unsigned k = 0; k < 18 && ok; ++k) {
      SDL_GPUSamplerCreateInfo info{};
      info.min_filter = info.mag_filter = k < 9 ? SDL_GPU_FILTER_NEAREST : SDL_GPU_FILTER_LINEAR;
      info.address_mode_u = ways[k % 3], info.address_mode_v = ways[k / 3 % 3], info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
      ok = (samplers[k] = SDL_CreateGPUSampler(device, &info)) != nullptr;
    }
    return ok && (none = image(SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, 1, 1)) != nullptr;
  }

  // `how`: bits 0 to 2 the comparison, 3 writes the depth, 4 blends, 5 to 7 the factor of what is there, 8 to 10 that of the dot.
  SDL_GPUGraphicsPipeline *pipeline(std::uint32_t how) {
    if (const auto at = pipelines.find(how); at != pipelines.end()) return at->second;
    const SDL_GPUVertexBufferDescription from{0, sizeof(Vertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0};
    const SDL_GPUVertexAttribute parts[] = {{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex, x)},
                                            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, u)},
                                            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex, base)},
                                            {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, offsetof(Vertex, offset)},
                                            {4, 0, SDL_GPU_VERTEXELEMENTFORMAT_UINT, offsetof(Vertex, mode)}};
    static constexpr SDL_GPUCompareOp compares[8] = {SDL_GPU_COMPAREOP_NEVER,   SDL_GPU_COMPAREOP_LESS,      SDL_GPU_COMPAREOP_EQUAL,            SDL_GPU_COMPAREOP_LESS_OR_EQUAL,
                                                     SDL_GPU_COMPAREOP_GREATER, SDL_GPU_COMPAREOP_NOT_EQUAL, SDL_GPU_COMPAREOP_GREATER_OR_EQUAL, SDL_GPU_COMPAREOP_ALWAYS};
    SDL_GPUGraphicsPipelineCreateInfo info{};
    SDL_GPUColorTargetDescription target{};
    target.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    if (how & 16U) {
      const auto factor = [](unsigned f, bool dot_s, bool alpha) {
        switch (f) {
          case 0: return SDL_GPU_BLENDFACTOR_ZERO;
          case 1: return SDL_GPU_BLENDFACTOR_ONE;
          case 2: return dot_s ? alpha ? SDL_GPU_BLENDFACTOR_DST_ALPHA : SDL_GPU_BLENDFACTOR_DST_COLOR : alpha ? SDL_GPU_BLENDFACTOR_SRC_ALPHA : SDL_GPU_BLENDFACTOR_SRC_COLOR;
          case 3: return dot_s ? alpha ? SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA : SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR : alpha ? SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
          case 4: return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
          case 5: return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
          case 6: return SDL_GPU_BLENDFACTOR_DST_ALPHA;
          default: return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
        }
      };
      SDL_GPUColorTargetBlendState &b = target.blend_state;
      b.enable_blend = true, b.color_blend_op = b.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
      b.src_color_blendfactor = factor(how >> 8U & 7U, true, false), b.src_alpha_blendfactor = factor(how >> 8U & 7U, true, true);
      b.dst_color_blendfactor = factor(how >> 5U & 7U, false, false), b.dst_alpha_blendfactor = factor(how >> 5U & 7U, false, true);
    }
    info.vertex_shader = corner, info.fragment_shader = dot;
    info.vertex_input_state = {&from, 1, parts, 5};
    info.rasterizer_state.enable_depth_clip = true;
    info.depth_stencil_state.compare_op = compares[how & 7U];
    info.depth_stencil_state.enable_depth_test = true, info.depth_stencil_state.enable_depth_write = (how & 8U) != 0;
    info.target_info.color_target_descriptions = &target, info.target_info.num_color_targets = 1;
    info.target_info.depth_stencil_format = SDL_GPU_TEXTUREFORMAT_D32_FLOAT, info.target_info.has_depth_stencil_target = true;
    return pipelines[how] = SDL_CreateGPUGraphicsPipeline(device, &info);
  }

  bool resize(int w, int h, int n) {
    if (picture && w == width && h == height && n == density) return true;
    SDL_ReleaseGPUTexture(device, retired);
    retired = picture;  // the window may still show it
    SDL_ReleaseGPUTexture(device, samples), SDL_ReleaseGPUTexture(device, depth);
    samples = image(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, w * n, h * n);
    depth = image(SDL_GPU_TEXTUREFORMAT_D32_FLOAT, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, w * n, h * n);
    picture = image(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, w, h);
    width = w, height = h, density = n;
    return samples && depth && picture;
  }

  bool room(Store &to, std::size_t bytes, SDL_GPUBufferUsageFlags usage) {
    const auto need = static_cast<std::uint32_t>(std::max<std::size_t>(bytes, 4096));
    if (need <= to.size) return true;
    SDL_ReleaseGPUBuffer(device, to.buffer), SDL_ReleaseGPUTransferBuffer(device, to.way);
    to = {nullptr, nullptr, need + need / 2};
    const SDL_GPUBufferCreateInfo info{usage, to.size, 0};
    const SDL_GPUTransferBufferCreateInfo way{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, to.size, 0};
    if (usage) to.buffer = SDL_CreateGPUBuffer(device, &info);
    to.way = SDL_CreateGPUTransferBuffer(device, &way);
    if (to.way && (to.buffer || !usage)) return true;
    SDL_ReleaseGPUBuffer(device, to.buffer), SDL_ReleaseGPUTransferBuffer(device, to.way);
    to = {};
    return false;
  }

  // The textures of the scene that are not there yet.
  bool fetch(SDL_GPUCopyPass *copy, const dc_scene &s) {
    std::vector<const dc_texture *> fresh;
    std::size_t bytes = filled ? 0 : 4;
    for (std::size_t k = 0; k < s.texture_count; ++k) {
      const dc_texture *t = s.textures[k];
      if (const auto at = textures.find(t->id); at != textures.end()) at->second.used = drawings;
      else fresh.push_back(t), bytes += std::size_t{t->width} * t->height * 4;
    }
    if (!bytes) return true;
    if (!room(texels, bytes, 0)) return false;
    auto *map = static_cast<std::uint8_t *>(SDL_MapGPUTransferBuffer(device, texels.way, true));
    if (!map) return false;
    std::uint32_t at = 0;
    std::vector<std::pair<SDL_GPUTexture *, SDL_GPUTextureTransferInfo>> made;
    if (!filled) std::memset(map, 255, 4), filled = true, made.push_back({none, {texels.way, 0, 1, 1}}), at = 4;
    for (const dc_texture *t : fresh) {
      SDL_GPUTexture *texture = image(SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM, SDL_GPU_TEXTUREUSAGE_SAMPLER, static_cast<int>(t->width), static_cast<int>(t->height));
      if (!texture) break;
      textures[t->id] = {texture, drawings};
      const std::uint32_t size = t->width * t->height * 4;
      std::memcpy(map + at, t->texels, size);  // ARGB words are these bytes on every host here
      made.push_back({texture, {texels.way, at, t->width, t->height}});
      at += size;
    }
    SDL_UnmapGPUTransferBuffer(device, texels.way);
    for (const auto &[texture, from] : made) {
      SDL_GPUTextureRegion to{};
      to.texture = texture, to.w = from.pixels_per_row, to.h = from.rows_per_layer, to.d = 1;
      SDL_UploadToGPUTexture(copy, &from, &to, false);
    }
    return made.size() >= fresh.size();
  }
  void forget() {  // those that no drawing used for two seconds or more
    if (drawings % 64) return;
    for (auto at = textures.begin(); at != textures.end();)
      if (at->second.used + 256 < drawings) SDL_ReleaseGPUTexture(device, at->second.texture), at = textures.erase(at);
      else ++at;
  }

  void put(const dc_polygon &g, const dc_vertex *v, float scale, bool sorted, const Look &look) {
    for (int k = 0; k < 3; ++k) if (!std::isfinite(v[k].x) || !std::isfinite(v[k].y) || !std::isfinite(v[k].z)) return;
    const bool flat = v[0].z == v[1].z && v[1].z == v[2].z;  // it faces the player: a sprite, text, a panel
    const int smooth = flat ? look.sprites : look.polygons;
    Run run{};
    std::uint32_t mode = 0;
    const bool write = !sorted && (g.isp >> 26U & 1U) == 0;
    run.pipeline = (sorted || g.list == 4 ? 6U : g.isp >> 29U) | (write ? 8U : 0U) | (g.list == 2 ? 16U | (g.tsp >> 26U & 7U) << 5U | (g.tsp >> 29U) << 8U : 0U);
    std::copy_n(g.clip, 4, run.clip);
    if (g.texture) {
      mode |= TEXTURED | (g.tsp >> 6U & ENVIRONMENT) | (g.tsp >> 19U & 1U ? SOLID_TEXTURE : 0U) | (g.offset ? OFFSET : 0U) | (smooth == 1 ? SHARP : 0U);
      const auto way = [&](unsigned clamp, unsigned flip) { return g.tsp >> clamp & 1U ? 2U : g.tsp >> flip & 1U; };
      run.texture = g.texture;
      run.sampler = way(16, 18) + 3 * way(15, 17) + (smooth || (g.tsp >> 13U & 3U) ? 9U : 0U);
    }
    if (g.tsp >> 20U & 1U) mode |= OWN_ALPHA;
    if (g.list == 4) mode |= HOLES;
    run.first = static_cast<std::uint32_t>(vertices.size()), run.count = 3;
    for (int k = 0; k < 3; ++k) {
      const dc_vertex &color = g.gouraud ? v[k] : v[2];
      const float z = std::max(v[k].z, 1e-12F);
      vertices.push_back({v[k].x, v[k].y, z * scale, flat ? 1.0F : 1 / z, v[k].u, v[k].v, {color.base[1], color.base[2], color.base[3], color.base[0]}, {color.offset[1], color.offset[2], color.offset[3], color.offset[0]}, mode});
    }
    if (!runs.empty() && runs.back().same(run)) runs.back().count += 3;
    else runs.push_back(run);
  }

  void gather(float back, const Look &look) {
    const dc_scene &s = *now;
    placed.assign(s.vertices, s.vertices + s.vertex_count);
    for (std::size_t p = 0; p < s.polygon_count && back > 0; ++p) {
      const dc_polygon &g = s.polygons[p];
      const bool solid = !motion::flat(s.vertices + g.first, g.count);
      for (std::uint32_t k = g.first; k < g.first + g.count; ++k) {
        const motion::Shift &m = shift[k];
        motion::place(placed[k], m, back, solid);
        for (int c = 0; c < 4 && look.fades; ++c) placed[k].base[c] += m.base[c] * back, placed[k].offset[c] += m.offset[c] * back;
      }
    }
    vertices.clear(), runs.clear();
    float most = std::max(s.far, 1e-12F);
    for (const dc_vertex &v : placed) if (std::isfinite(v.z)) most = std::max(most, v.z);
    const float scale = 1 / most;
    if (s.back_polygon.texture) {  // one texture over the whole picture, by the plane through the three corners
      const dc_vertex *b = s.back;
      const float area = (b[1].x - b[0].x) * (b[2].y - b[0].y) - (b[2].x - b[0].x) * (b[1].y - b[0].y);
      if (area != 0) {
        dc_vertex v[6] = {};
        for (int k = 0; k < 6; ++k) {
          dc_vertex &to = v[k];
          to.x = k == 1 || k == 3 || k == 4 ? static_cast<float>(s.width) : 0, to.y = k == 2 || k == 4 || k == 5 ? static_cast<float>(s.height) : 0, to.z = s.far;
          const float px = to.x - b[0].x, py = to.y - b[0].y, p = (px * (b[2].y - b[0].y) - (b[2].x - b[0].x) * py) / area, q = ((b[1].x - b[0].x) * py - px * (b[1].y - b[0].y)) / area;
          to.u = b[0].u + p * (b[1].u - b[0].u) + q * (b[2].u - b[0].u), to.v = b[0].v + p * (b[1].v - b[0].v) + q * (b[2].v - b[0].v);
        }
        dc_polygon g = s.back_polygon;
        g.isp = 7U << 29U | 1U << 26U, g.tsp &= ~(3U << 6U | 1U << 19U), g.list = 0, g.offset = 0;
        g.clip[0] = g.clip[1] = 0, g.clip[2] = s.width, g.clip[3] = s.height;
        put(g, v, scale, false, look), put(g, v + 3, scale, false, look);
      }
    }
    for (const int list : {0, 4, 2}) {
      const bool sorted = list == 2 && s.sorted;
      sorter.list.clear();
      for (std::size_t k = 0; k < s.polygon_count; ++k) {
        const dc_polygon &g = s.polygons[k];
        if (g.list != list) continue;
        for (std::uint32_t i = 0; i < g.count; i += 3) {
          if (sorted) owners_.push_back(static_cast<std::uint32_t>(k)), sorter.add(&placed[g.first + i], static_cast<std::uint32_t>(owners_.size() - 1));
          else put(g, &placed[g.first + i], scale, false, look);
        }
      }
      if (!sorted) continue;
      sorter.sort();
      for (const Sorter::Triangle &t : sorter.list) put(s.polygons[owners_[t.number]], t.v, scale, true, look);
      owners_.clear();
    }
  }
  std::vector<std::uint32_t> owners_;

  void clear() {
    dc_scene_release(before), dc_scene_release(now);
    before = now = nullptr;
    if (!device) return;
    for (const auto &[how, p] : pipelines) SDL_ReleaseGPUGraphicsPipeline(device, p);
    for (const auto &[id, t] : textures) SDL_ReleaseGPUTexture(device, t.texture);
    pipelines.clear(), textures.clear();
    SDL_ReleaseGPUGraphicsPipeline(device, average);
    SDL_ReleaseGPUShader(device, corner), SDL_ReleaseGPUShader(device, dot);
    for (auto *&s : samplers) SDL_ReleaseGPUSampler(device, s), s = nullptr;
    for (auto *t : {none, samples, depth, picture, retired}) SDL_ReleaseGPUTexture(device, t);
    for (Store *s : {&corners, &texels}) SDL_ReleaseGPUBuffer(device, s->buffer), SDL_ReleaseGPUTransferBuffer(device, s->way), *s = {};
    filled = false, average = nullptr, corner = dot = nullptr, none = samples = depth = picture = retired = nullptr, device = nullptr;
  }

 public:
  Hardware() = default;
  Hardware(const Hardware &) = delete;
  Hardware &operator=(const Hardware &) = delete;
  ~Hardware() { clear(); }

  bool start(SDL_GPUDevice *on) {
    device = on;
    if (on && build()) return true;
    if (on) SDL_Log("The hardware renderer cannot run here: %s", SDL_GetError());
    clear();
    return false;
  }
  void stop() { clear(); }  // before the device goes
  explicit operator bool() const { return device != nullptr; }

  // The next picture of the game. `follows`: it goes on from the one before it, so there are moments between the two.
  void next(const dc_scene *scene, bool follows) {
    dc_scene_hold(scene);
    dc_scene_release(before);
    before = now, now = scene;
    if (!follows || !before || !now || before->width != now->width || before->height != now->height) {
      dc_scene_release(before);
      before = nullptr;
      shift.clear(), course.clear();
    } else shift = motion::vertices(*before, course, *now);
  }
  bool ready() const { return device && now; }

  // Draws the moment `phase` of the way from the picture before to the newest, 1.
  SDL_GPUTexture *draw(float phase, int w, int h, const dc_part &part, const Look &look) {
    constexpr int LARGEST = 8192;
    int n = std::max(look.across, 1);
    while (n > 1 && std::max(w, h) > LARGEST / n) n /= 2;
    if (!ready() || w < 1 || h < 1 || w > LARGEST || h > LARGEST || !resize(w, h, n)) return nullptr;
    const dc_scene &s = *now;
    ++drawings;
    gather(before ? 1 - std::clamp(phase, 0.0F, 1.0F) : 0, look);
    SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(device);
    if (!commands) return nullptr;
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
    const std::size_t bytes = vertices.size() * sizeof vertices[0];
    bool ok = fetch(copy, s) && room(corners, bytes, SDL_GPU_BUFFERUSAGE_VERTEX);
    if (ok && bytes) {
      void *map = SDL_MapGPUTransferBuffer(device, corners.way, true);
      if ((ok = map != nullptr)) {
        std::memcpy(map, vertices.data(), bytes);
        SDL_UnmapGPUTransferBuffer(device, corners.way);
        const SDL_GPUTransferBufferLocation from{corners.way, 0};
        const SDL_GPUBufferRegion to{corners.buffer, 0, static_cast<std::uint32_t>(bytes)};
        SDL_UploadToGPUBuffer(copy, &from, &to, true);
      }
    }
    SDL_EndGPUCopyPass(copy);
    for (const Run &run : runs) ok = ok && pipeline(run.pipeline);
    if (!ok) {
      SDL_SubmitGPUCommandBuffer(commands);
      return nullptr;
    }
    // The part shown, in dots of the scene.
    const float top = static_cast<float>(part.line * s.target.down), wide = static_cast<float>(part.width * s.target.across), tall = static_cast<float>(part.height * part.step * s.target.down);
    const float place[4] = {0, top, wide, tall};
    SDL_GPUColorTargetInfo target{};
    const auto channel = [&](int k) { return std::clamp(s.back[2].base[k], 0.0F, 1.0F); };
    target.texture = samples, target.load_op = SDL_GPU_LOADOP_CLEAR, target.store_op = SDL_GPU_STOREOP_STORE;
    target.clear_color = {channel(1), channel(2), channel(3), channel(0)};
    SDL_GPUDepthStencilTargetInfo deep{};
    float most = std::max(s.far, 1e-12F);
    for (const dc_vertex &v : placed) if (std::isfinite(v.z)) most = std::max(most, v.z);
    deep.texture = depth, deep.clear_depth = std::clamp(s.far / most, 0.0F, 1.0F);
    deep.load_op = SDL_GPU_LOADOP_CLEAR, deep.store_op = SDL_GPU_STOREOP_DONT_CARE, deep.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE, deep.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    SDL_GPURenderPass *pass = SDL_BeginGPURenderPass(commands, &target, 1, &deep);
    SDL_PushGPUVertexUniformData(commands, 0, place, sizeof place);
    const float reference[4] = {s.reference - 1.0F / 1024, 0, 0, 0};
    SDL_PushGPUFragmentUniformData(commands, 0, reference, sizeof reference);
    const SDL_GPUBufferBinding from{corners.buffer, 0};
    const float across = static_cast<float>(w * n) / wide, down = static_cast<float>(h * n) / tall;
    for (const Run &run : runs) {
      const auto edge = [](float v, int most_) { return std::clamp(static_cast<int>(std::lround(v)), 0, most_); };
      const int x0 = edge(static_cast<float>(run.clip[0]) * across, w * n), x1 = edge(static_cast<float>(run.clip[2]) * across, w * n);
      const int y0 = edge((static_cast<float>(run.clip[1]) - top) * down, h * n), y1 = edge((static_cast<float>(run.clip[3]) - top) * down, h * n);
      if (x1 <= x0 || y1 <= y0) continue;
      const SDL_Rect clip{x0, y0, x1 - x0, y1 - y0};
      const SDL_GPUTextureSamplerBinding texture{run.texture ? textures.at(run.texture->id).texture : none, samplers[run.sampler]};
      SDL_BindGPUGraphicsPipeline(pass, pipeline(run.pipeline));
      SDL_SetGPUScissor(pass, &clip);
      SDL_BindGPUVertexBuffers(pass, 0, &from, 1);
      SDL_BindGPUFragmentSamplers(pass, 0, &texture, 1);
      SDL_DrawGPUPrimitives(pass, run.count, 1, run.first, 0);
    }
    SDL_EndGPURenderPass(pass);
    SDL_GPUColorTargetInfo shown{};
    shown.texture = picture, shown.load_op = SDL_GPU_LOADOP_DONT_CARE, shown.store_op = SDL_GPU_STOREOP_STORE;
    pass = SDL_BeginGPURenderPass(commands, &shown, 1, nullptr);
    const std::uint32_t of[4] = {static_cast<std::uint32_t>(n), 0, 0, 0};
    SDL_BindGPUGraphicsPipeline(pass, average);
    const SDL_GPUTextureSamplerBinding drawn{samples, samplers[8]};
    SDL_BindGPUFragmentSamplers(pass, 0, &drawn, 1);
    SDL_PushGPUFragmentUniformData(commands, 0, of, sizeof of);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    SDL_EndGPURenderPass(pass);
    forget();
    return SDL_SubmitGPUCommandBuffer(commands) ? picture : nullptr;
  }

  // The last drawing, for tests: RGBA8.
  std::vector<std::uint8_t> pixels() {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, static_cast<std::uint32_t>(out.size()), 0};
    SDL_GPUTransferBuffer *way = SDL_CreateGPUTransferBuffer(device, &info);
    SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
    SDL_GPUTextureRegion from{};
    from.texture = picture, from.w = static_cast<std::uint32_t>(width), from.h = static_cast<std::uint32_t>(height), from.d = 1;
    const SDL_GPUTextureTransferInfo to{way, 0, 0, 0};
    SDL_DownloadFromGPUTexture(copy, &from, &to);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
    SDL_WaitForGPUFences(device, true, &fence, 1);
    SDL_ReleaseGPUFence(device, fence);
    if (const void *map = SDL_MapGPUTransferBuffer(device, way, false)) std::memcpy(out.data(), map, out.size());
    SDL_UnmapGPUTransferBuffer(device, way);
    SDL_ReleaseGPUTransferBuffer(device, way);
    return out;
  }
};
