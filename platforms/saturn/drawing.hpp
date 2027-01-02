#pragma once
// The drawing lists of the pictures, kept to be drawn again by something other than the chip: the
// hardware renderer (ADR 0398), and to be changed by a mod before that (ADR 0403).
extern "C" {
#include "scene.h"
}
#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

// What a VDP1 frame buffer holds, as far as it can be drawn again.
struct Drawing {
  std::vector<sat_scene_sprite> sprites;
  std::vector<uint8_t> memory; // VDP1 VRAM when the list was issued
  uint16_t fill = 0;
  bool whole = false;  // cleared or painted all over, then drawn into by one list
  bool listed = false; // that list was issued
};

// The images a mod brings, one after the other: RGBA, a word a dot (ADR 0403).
struct Images {
  std::vector<uint32_t> dots;
  uint64_t version = 0; // another number, other dots
};

// Follows the two frame buffers on the game's thread. A list whose drawing is stopped before its
// end is taken whole.
class Recorder {
  std::shared_ptr<Drawing> buffer[2];
  std::shared_ptr<Drawing> &fresh(unsigned which) {
    return buffer[which] = std::make_shared<Drawing>();
  }

  // Whether solid polygons and sprites of the list lie over most of these rows, looked at every
  // eighth dot. A picture in space may have holes where a wall is too near; what was there before
  // shows on the console, and what is behind it here. What a title painted once and keeps, a panel,
  // is not covered at all.
  static bool covered(const Drawing &d, const std::vector<uint8_t> &rows, int width) {
    constexpr int STEP = 8;
    const int across = (width + STEP - 1) / STEP;
    std::vector<uint8_t> open(rows.size() * static_cast<size_t>(across));
    size_t left = 0;
    for (size_t y = 0; y < rows.size(); y += STEP / 2)
      if (rows[y])
        std::fill_n(open.begin() + static_cast<std::ptrdiff_t>(y) * across, across, uint8_t{1}),
            left += static_cast<size_t>(across);
    const size_t few = left / 4;
    for (size_t i = 1; i < d.sprites.size() && left > few; ++i) {
      const sat_scene_sprite &s = d.sprites[i];
      if ((s.flags & SAT_SPRITE_LINE) || (s.mode & 0x303) ||
          ((s.flags & SAT_SPRITE_TEXTURED) && !(s.mode & 0x40)))
        continue;
      const auto [l, r] = std::minmax_element(s.x, s.x + 4);
      const auto [t, b] = std::minmax_element(s.y, s.y + 4);
      const bool window = (s.mode & 0x400) != 0;
      const int top = std::max({*t, 0, window ? s.clip[3] : 0});
      const int from = std::max({*l, 0, window ? s.clip[2] : 0});
      const int bottom = std::min(
          {*b, s.clip[1], static_cast<int>(rows.size()) - 1, window ? s.clip[5] : s.clip[1]});
      const int right = std::min({*r, s.clip[0], width - 1, window ? s.clip[4] : s.clip[0]});
      for (int y = (top + STEP / 2 - 1) & -(STEP / 2); y <= bottom; y += STEP / 2)
        for (int x = (from + STEP - 1) & -STEP; x <= right; x += STEP) {
          uint8_t &at = open[static_cast<size_t>(y * across + x / STEP)];
          if (!at)
            continue;
          const auto side = [&](int p, int q) {
            return int64_t{s.x[q] - s.x[p]} * (y - s.y[p]) -
                   int64_t{s.y[q] - s.y[p]} * (x - s.x[p]);
          };
          const auto inside = [](int64_t p, int64_t q, int64_t o) {
            return (p >= 0 && q >= 0 && o >= 0) || (p <= 0 && q <= 0 && o <= 0);
          };
          const int64_t half = side(0, 2);
          if (inside(side(0, 1), side(1, 2), -half) || inside(half, side(2, 3), side(3, 0)))
            at = 0, --left;
        }
    }
    return left <= few;
  }

  // Some titles do not clear a buffer: their list begins with a rectangle over the whole width (ADR
  // 0434). Then all is known if the lines it leaves out have one colour, the bars at the top and
  // bottom of a lower picture, or the list draws over them. The rectangle goes on beside the
  // picture, as a clear would.
  static bool painted_over(const sat_video &v, unsigned which, Drawing &d) {
    if (d.sprites.empty() || v.width > 352)
      return false;
    sat_scene_sprite &s = d.sprites[0];
    if (s.flags != SAT_SPRITE_MESH || (s.mode & 0x307)) // it may keep to the inside of the window
      return false;
    const int width = static_cast<int>(v.width);
    const auto lines = static_cast<size_t>(std::min(v.height, 256u));
    const auto [l, r] = std::minmax_element(s.x, s.x + 4);
    const auto [t, b] = std::minmax_element(s.y, s.y + 4);
    const int from = *l, to = *r, top = *t, bottom = *b;
    for (int k = 0; k < 4; ++k) // a rectangle: opposite corners differ in both, each is at an end
      if ((s.x[k] != from && s.x[k] != to) || (s.y[k] != top && s.y[k] != bottom) ||
          s.x[k] == s.x[(k + 2) & 3] || s.y[k] == s.y[(k + 2) & 3])
        return false;
    const bool window = (s.mode & 0x400) != 0;
    const int first = window ? std::max(top, s.clip[3]) : top;
    const int last = std::min({bottom, s.clip[1], window ? s.clip[5] : bottom});
    if (std::max(from, window ? s.clip[2] : from) > 0 ||
        std::min({to, s.clip[0], window ? s.clip[4] : to}) < width - 1 || first > last)
      return false;
    const auto dot = [&](size_t y, int x) {
      const uint8_t *at = v.fb[which] + y * 1024 + static_cast<size_t>(x) * 2;
      return static_cast<uint16_t>(at[0] << 8 | at[1]);
    };
    const auto out = [&](size_t y) {
      return static_cast<int>(y) < first || static_cast<int>(y) > last;
    };
    d.fill = static_cast<uint16_t>(s.color);
    for (size_t y : {lines - 1, size_t{0}})
      if (out(y))
        d.fill = dot(y, width / 2);
    std::vector<uint8_t> other(lines);
    bool any = false;
    for (size_t y = 0; y < lines; ++y) {
      int stray = 0;
      for (int x = 0; out(y) && x < width && stray < 3; ++x)
        stray += dot(y, x) != d.fill;
      other[y] = stray == 3, any |= stray == 3;
    }
    if (any && !covered(d, other, width))
      return false;
    for (int32_t &x : s.x)
      x = x == from ? -512 : width + 511;
    return true;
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
      const bool clean = at && at->whole && !at->listed;
      if (!clean)
        fresh(back);
      at->listed = true;
      if (!clean && !wanted)
        break;
      at->sprites.resize(SPRITES);
      const int count = sat_scene_sprites(&v, at->sprites.data(), SPRITES);
      at->sprites.resize(static_cast<size_t>(std::max(count, 0)));
      at->whole = count >= 0 && (clean || painted_over(v, back, *at));
      if (!at->whole)
        break;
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
