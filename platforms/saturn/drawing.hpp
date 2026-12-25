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
  bool whole = false;  // cleared all over, then drawn into by one list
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
