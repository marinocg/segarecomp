#pragma once
// The Saturn's side of the shared save states and rewind (libs/viewer, ADR 0279, 0393): slot files
// beside the game's backup RAM, moments kept in memory, and the picture of each.
#include "display.hpp"
#include "keep.hpp"
#include "sv_state_service.h"
#include <array>
#include <cstdlib>
#include <filesystem>
extern "C" {
#include "state.h"
}

class States {
  sat_machine *machine = nullptr;
  Discs *discs = nullptr;
  const std::array<uint8_t, 32> *program = nullptr;
  Painter *painter = nullptr;
  Display *display = nullptr;
  SvStateService *service = nullptr;
  std::vector<uint8_t> small;

  static void say(char *out, size_t cap, const char *text) { SDL_strlcpy(out, text, cap); }

  // The picture on the screen, reduced. Wide and tall modes keep their shape.
  void picture(int &w, int &h) {
    const sat_video &v = painter->last();
    w = h = 0;
    if (!v.width || !v.output_height || v.width > 704 || v.output_height > 512)
      return;
    const int from_w = static_cast<int>(v.width), from_h = static_cast<int>(v.output_height);
    sv_state_thumb_size(from_w > 352 ? from_w / 2 : from_w, from_h > 256 ? from_h / 2 : from_h, &w,
                        &h);
    small.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 2);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const unsigned c = v.frame[(2 * y + 1) * from_h / (2 * h)][(2 * x + 1) * from_w / (2 * w)];
        const auto wide = [](unsigned c8) {
          return static_cast<uint8_t>(c8 >= 248 ? 255 : c8 * 255 / 248);
        };
        sv_state_put_rgb565(
            &small[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 2],
            wide(c & 255), wide(c >> 8 & 255), wide(c >> 16 & 255));
      }
  }

  static int capture(void *ctx, uint8_t **data, uint32_t *size, char *why, size_t cap) {
    auto &s = *static_cast<States *>(ctx);
    int w = 0, h = 0;
    s.picture(w, h);
    const char *bad = save_state(*s.machine, *s.discs, *s.program, static_cast<unsigned>(w),
                                 static_cast<unsigned>(h), s.small.data(), data, size);
    if (bad)
      say(why, cap, bad);
    return bad ? SV_CAPTURE_FAILED : SV_CAPTURE_OK;
  }
  static void fill(const sat_state_info &from, SvStateInfo *info) {
    if (info)
      *info = {from.tick / (SAT_HZ / 1000), static_cast<uint16_t>(from.width),
               static_cast<uint16_t>(from.height), from.picture};
  }
  static int peek(void *ctx, const uint8_t *data, size_t size, SvStateInfo *info) {
    sat_state_info header{};
    if (read_state(*static_cast<States *>(ctx)->discs, data, size, &header))
      return -1;
    fill(header, info);
    return 0;
  }
  static int check(void *ctx, const uint8_t *data, size_t size, SvStateInfo *info, char *why,
                   size_t cap) {
    auto &s = *static_cast<States *>(ctx);
    if (const char *bad = load_state(*s.machine, *s.discs, *s.program, data, size, false)) {
      say(why, cap, bad);
      return -1;
    }
    return peek(ctx, data, size, info);
  }
  static int restore(void *ctx, const uint8_t *data, size_t size, char *why, size_t cap) {
    auto &s = *static_cast<States *>(ctx);
    const char *bad = load_state(*s.machine, *s.discs, *s.program, data, size, true);
    if (bad)
      say(why, cap, bad);
    return bad ? -1 : 0;
  }
  static void restored(void *ctx) { static_cast<States *>(ctx)->display->jumped(); }
  static uint64_t playtime(void *ctx) {
    return static_cast<States *>(ctx)->machine->now / (SAT_HZ / 1000);
  }

public:
  States() = default;
  States(const States &) = delete;
  States &operator=(const States &) = delete;
  ~States() {
    if (service && display->viewer())
      sv_host_set_state_provider(display->viewer(), nullptr);
    sv_state_service_destroy(service);
  }

  // `program` must outlive this. Without a save file there are no slots. A replay has neither.
  void start(sat_machine &m, Discs &set, const std::array<uint8_t, 32> &identity, Painter &p,
             Display &d, const std::string &save, bool replay) {
    machine = &m, discs = &set, program = &identity, painter = &p, display = &d;
    SvStateServiceConfig config{};
    config.ops = {this, capture, peek, check, restore, restored, playtime};
    std::string folder;
    if (!save.empty())
      folder = (std::filesystem::path(save).parent_path() / "states").string();
    config.state_dir = folder.c_str();
    if (replay)
      config.unavailable_reason = config.rewind_unavailable_reason =
          "Not available while inputs are replayed.";
    config.max_file_bytes = 16U << 20;
    const char *off = std::getenv("SEGARECOMP_REWIND");
    const bool none = off && (!std::strcmp(off, "0") || !std::strcmp(off, "off"));
    config.rewind_budget_bytes = none ? 0 : SV_STATE_REWIND_BUDGET_BYTES;
    config.rewind_interval_ms = 1000; // a Saturn is large: fewer moments, further back
    service = sv_state_service_create(&config);
    if (!service)
      return;
    SvStateProvider provider{};
    sv_state_service_provider(service, &provider);
    sv_host_set_state_provider(display->viewer(), &provider);
  }
  // Once a field, before the host is serviced.
  void field() {
    if (service)
      sv_state_service_after_slice(service);
  }
  SvStateServiceStats stats() const {
    SvStateServiceStats out{};
    sv_state_service_stats(service, &out);
    return out;
  }
};
