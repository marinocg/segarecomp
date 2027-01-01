#pragma once
// The 32X's side of the shared save states and rewind (libs/viewer, ADR 0279, 0425): slot files beside
// the game's battery memory, moments kept in memory, and the picture of each.
#include "display.hpp"
#include "state.h"
#include "sv_state_service.h"
#include <array>
#include <cstring>
#include <filesystem>

class States {
  s32x_sound *sound = nullptr;
  const std::array<uint8_t, 32> *program = nullptr;
  Display *display = nullptr;
  SvStateService *service = nullptr;
  std::vector<uint8_t> small;
  static constexpr uint64_t second = GENESIS_NTSC_MASTER_TICKS_PER_SECOND;

  static void say(char *out, size_t cap, const char *text) { SDL_strlcpy(out, text, cap); }
  static uint64_t milliseconds(uint64_t master) { return master / second * 1000 + master % second * 1000 / second; }

  void picture(int &w, int &h) {
    sv_state_thumb_size(S32X_WIDTH, S32X_HEIGHT, &w, &h);
    small.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 2);
    uint8_t *to = small.data();
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x, to += 2) {
        const uint8_t *from = sound->m->picture[(2 * y + 1) * S32X_HEIGHT / (2 * h)][(2 * x + 1) * S32X_WIDTH / (2 * w)];
        sv_state_put_rgb565(to, from[0], from[1], from[2]);
      }
  }

  static int capture(void *ctx, uint8_t **data, uint32_t *size, char *why, size_t cap) {
    auto &s = *static_cast<States *>(ctx);
    if (s.sound->m->end)
      return SV_CAPTURE_SKIP;
    int w = 0, h = 0;
    s.picture(w, h);
    const char *bad = s32x_state_save(s.sound, s.program->data(), static_cast<unsigned>(w), static_cast<unsigned>(h), s.small.data(), data, size);
    if (bad)
      say(why, cap, bad);
    return bad ? SV_CAPTURE_FAILED : SV_CAPTURE_OK;
  }
  static int peek(void *, const uint8_t *data, size_t size, SvStateInfo *info) {
    s32x_state_info header{};
    if (s32x_state_read(data, size, &header))
      return -1;
    if (info)
      *info = {milliseconds(header.master), static_cast<uint16_t>(header.width), static_cast<uint16_t>(header.height), header.picture};
    return 0;
  }
  static int load(void *ctx, const uint8_t *data, size_t size, int commit, char *why, size_t cap) {
    auto &s = *static_cast<States *>(ctx);
    const char *bad = s32x_state_load(s.sound, s.program->data(), data, size, commit);
    if (bad)
      say(why, cap, bad);
    return bad ? -1 : 0;
  }
  static int check(void *ctx, const uint8_t *data, size_t size, SvStateInfo *info, char *why, size_t cap) {
    return load(ctx, data, size, 0, why, cap) ? -1 : peek(ctx, data, size, info);
  }
  static int restore(void *ctx, const uint8_t *data, size_t size, char *why, size_t cap) { return load(ctx, data, size, 1, why, cap); }
  static void restored(void *ctx) { static_cast<States *>(ctx)->display->jumped(); }
  static uint64_t playtime(void *ctx) { return milliseconds(static_cast<States *>(ctx)->sound->m->now); }

public:
  States() = default;
  States(const States &) = delete;
  States &operator=(const States &) = delete;
  ~States() {
    if (service)
      sv_host_set_state_provider(display->viewer(), nullptr);
    sv_state_service_destroy(service);
  }

  // `identity` must outlive this. Without a save file there are no slots. A replay has neither.
  void start(s32x_sound &s, const std::array<uint8_t, 32> &identity, Display &d, const std::string &save, bool replay) {
    sound = &s, program = &identity, display = &d;
    SvStateServiceConfig config{};
    config.ops.ctx = this;
    config.ops.capture = capture, config.ops.peek = peek, config.ops.validate = check, config.ops.restore = restore;
    config.ops.after_restore = restored, config.ops.guest_ms = playtime;
    std::string folder;
    if (!save.empty()) {
      folder = (std::filesystem::path(save).parent_path() / "states").string();
      config.state_dir = folder.c_str();
    }
    if (replay)
      config.unavailable_reason = config.rewind_unavailable_reason = "Not available while inputs are replayed.";
    config.max_file_bytes = 4U << 20;
    const char *off = std::getenv("SEGARECOMP_REWIND");
    const bool none = off && (!std::strcmp(off, "0") || !std::strcmp(off, "off"));
    config.rewind_budget_bytes = none ? 0 : SV_STATE_REWIND_BUDGET_BYTES;
    service = sv_state_service_create(&config);
    if (!service)
      return;
    SvStateProvider provider{};
    sv_state_service_provider(service, &provider);
    sv_host_set_state_provider(display->viewer(), &provider);
  }
  // Once a frame, before the host is serviced.
  void frame() {
    if (service)
      sv_state_service_after_slice(service);
  }
};
