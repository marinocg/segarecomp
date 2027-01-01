#pragma once
// For tests of what shows a Dreamcast picture: a machine without a program, and pictures sent to its video chip as a program would.
#include <cstdint>
#include <cstring>

#include "machine.h"
#include "scene.h"

extern "C" {
const sh4_program sh4_image = [] { sh4_program p{}; p.base = 0x8c010000U, p.size = 4; return p; }();
const arm7_program arm7_image{};
}

namespace picture {
inline void video(std::uint32_t offset, std::uint32_t v) { sh4_bus_write(0xa05f8000U + offset, v, 4); }
inline void send(const std::uint32_t (&w)[8]) { for (unsigned k = 0; k < 8; ++k) sh4_bus_write(0x10000000U + 4 * k, w[k], 4); }
inline std::uint32_t bits(float v) { std::uint32_t w; std::memcpy(&w, &v, 4); return w; }
inline void end() { send({0, 0, 0, 0, 0, 0, 0, 0}); }

// Two textures of 32 x 32, 4444: one solid, one with every opacity.
inline constexpr std::uint32_t TEXTURES[2] = {0x300000, 0x302000};
inline bool start() {
  static const std::uint8_t program[4] = {}, header[0x8000] = {};
  static dc_disc disc;
  disc.read = [](void *, std::uint32_t, std::uint32_t, std::uint8_t *) { return 0; };
  if (!dc_start(program, sizeof program, header, nullptr, &disc)) return false;
  for (unsigned which = 0; which < 2; ++which)
    for (unsigned y = 0; y < 32; ++y)
      for (unsigned x = 0; x < 32; ++x) {
        const unsigned alpha = which ? (x + y) & 15U : 15U;
        sh4_bus_write(0xa4000000U + TEXTURES[which] + 2 * (y * 32 + x), alpha << 12 | (x & 15U) << 8 | (y & 15U) << 4 | ((x ^ y) & 8U ? 15U : 2U), 2);
      }
  // A dark blue background behind 640 x 480 dots of 565.
  video(0x20, 0x100000), video(0x8c, 1U << 24), video(0x128, 0x100000), video(0x13c, 14U << 16 | 19U);
  const std::uint32_t plain[3] = {0xe0000000U, 0x20000000U, 0};
  for (unsigned k = 0; k < 3; ++k) sh4_bus_write(0xa5100000U + 4 * k, plain[k], 4), sh4_bus_write(0xa5100000U + 24 + 16 * k, 0xff000040U, 4);
  video(0x48, 1), video(0x4c, 160), video(0x68, 639U << 16), video(0x6c, 479U << 16), video(0xf4, 0x400), video(0x11c, 0x80);
  video(0x5c, 1U << 20 | 479U << 10 | 319U), video(0xe8, 0), video(0x44, 5);
  return true;
}
inline void begin() { video(0x144, 0x80000000U); }

struct Corner { float x, y, z, u = 0, v = 0; std::uint32_t colour = 0xffffffffU; };
// list 0, 2 or 4; texture -1: none. `tsp` without the texture's size.
inline void quad(std::uint32_t list, std::uint32_t depth, std::uint32_t tsp, int texture, const Corner (&c)[4]) {
  const std::uint32_t has = texture >= 0, shape = has << 3 | 2U;
  send({0x80000000U | list << 24 | shape, depth << 29 | shape << 22, tsp | (has ? 2U << 3 | 2U : 0), has ? 2U << 27 | 1U << 26 | TEXTURES[texture] >> 3 : 0, 0, 0, 0, 0});
  for (unsigned k = 0; k < 4; ++k) send({k == 3 ? 0xf0000000U : 0xe0000000U, bits(c[k].x), bits(c[k].y), bits(c[k].z), bits(c[k].u), bits(c[k].v), c[k].colour, 0});
}
inline void upright(std::uint32_t list, std::uint32_t tsp, int texture, float x0, float y0, float x1, float y1, float z, std::uint32_t colour) {
  quad(list, 6, tsp, texture, {{x0, y0, z, 0, 0, colour}, {x1, y0, z, 1, 0, colour}, {x0, y1, z, 0, 1, colour}, {x1, y1, z, 1, 1, colour}});
}
// Draws what was sent, and puts it on display. Two places in memory take turns.
inline void show() {
  static unsigned turn;
  const std::uint32_t at = (++turn & 1U) ? 0x200000U : 0x400000U;
  video(0x60, at), video(0x14, 1), video(0x50, at);
}

inline constexpr std::uint32_t SOLID = 1U << 29 | 2U << 22, MIXED = 4U << 29 | 5U << 26 | 2U << 22 | 1U << 20, ADDED = 4U << 29 | 1U << 26 | 2U << 22 | 1U << 20, SMOOTH = 1U << 13;
inline constexpr std::uint32_t TIMES = 1U << 6, TIMES_ALL = 3U << 6;  // texture by colour; also their opacities

// Something of everything, `by` dots further right.
inline void everything(float by = 0) {
  begin();
  quad(0, 6, SOLID | TIMES, 0, {{20, 300, 0.01F, 0, 0}, {620, 300, 0.01F, 8, 0}, {-400, 480, 0.2F, 0, 8}, {1040, 480, 0.2F, 8, 8}});  // a floor
  quad(0, 6, SOLID, -1, {{40, 40, 0.05F, 0, 0, 0xffff0000U}, {200, 40, 0.05F, 0, 0, 0xff00ff00U}, {40, 200, 0.05F, 0, 0, 0xff0000ffU}, {200, 200, 0.05F, 0, 0, 0xffffffffU}});
  upright(0, SOLID | TIMES | SMOOTH, 0, 220 + by, 40, 380 + by, 200, 0.06F, 0xffffc0a0U);
  end();
  // Two that lean through the depth in opposite ways, sent nearest first, over each other.
  quad(2, 6, MIXED | TIMES_ALL, 1, {{300 + by, 160, 0.3F, 0, 0}, {460 + by, 160, 0.1F, 1, 0}, {300 + by, 320, 0.3F, 0, 1}, {460 + by, 320, 0.1F, 1, 1}});
  quad(2, 6, MIXED, -1, {{280 + by, 200, 0.02F, 0, 0, 0x80ff8000U}, {400 + by, 200, 0.08F, 0, 0, 0x80ff8000U}, {280 + by, 280, 0.02F, 0, 0, 0x80ff8000U}, {400 + by, 280, 0.08F, 0, 0, 0x80ff8000U}});
  upright(2, ADDED | SMOOTH | TIMES_ALL, 1, 100, 120, 260, 260, 0.4F, 0xc0ffffffU);
  end();
  upright(4, MIXED | TIMES_ALL, 1, 460, 40, 620, 200, 0.07F, 0xffffffffU);
  end();
  show();
}
}  // namespace picture
