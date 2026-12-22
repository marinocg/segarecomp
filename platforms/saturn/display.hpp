#pragma once
// The Saturn's side of the shared in-game viewer (libs/viewer, ADR 0120): what a finished field
// looks like as RGB, what the shared control names mean on a Saturn pad, and the pace of a field.
// Window, gamepads, remapping, pause menu, video settings and screenshots belong to the host.
extern "C" {
#include "machine.h"
#include "video.h"
}
#include "sv_host.h"
#include <SDL3/SDL.h>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

class Display {
  SvHost *host = nullptr;
  SDL_AudioStream *audio = nullptr;
  std::vector<uint8_t> rgb;
  std::string title;
  uint64_t next = 0;
  uint32_t held[SV_PLAYERS][SV_ACT_COUNT] = {};

public:
  // A press lasts at least this many fields. A program slower than the console
  // would otherwise shorten a quick tap to a field or two, and titles that read
  // the pad every other frame, or want a button held, would miss it.
  static constexpr uint32_t HOLD = 4;

  Display() = default;
  Display(const Display &) = delete;
  Display &operator=(const Display &) = delete;
  ~Display() {
    if (audio) {
      sv_host_set_audio(host, nullptr);
      SDL_DestroyAudioStream(audio);
    }
    if (host)
      sv_host_close(host);
  }

  SvHost *viewer() { return host; }

  bool start(const char *disc = nullptr) {
    const char *game = std::getenv("SEGARECOMP_GAME_TITLE");
    title = game && *game ? std::string(game).substr(0, 100) + " - Segarecomp" : "Segarecomp Saturn";
    SvHostConfig config{};
    config.system = SV_SYSTEM_SATURN;
    config.title = title.c_str();
    config.picture_w = SAT_WIDTH;
    config.picture_h = SAT_HEIGHT;
    config.max_w = 704;
    config.max_h = 512;
    config.rom_sha256 = disc;
    config.platform_id = "saturn";
    host = sv_host_open(&config);
    rgb.resize(704 * 512 * 3);
    return host != nullptr;
  }

  bool play(const std::vector<uint8_t> &frames) {
    if (frames.empty())
      return true;
    if (!audio) {
      if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
        return false;
      SDL_AudioSpec format{SDL_AUDIO_S16LE, 2, 44100};
      audio =
          SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, nullptr, nullptr);
      if (!audio || !SDL_ResumeAudioStreamDevice(audio))
        return false;
      sv_host_set_audio(host, audio);
    }
    // Never let an unpaced guest grow the device queue without bound.
    const auto start = SDL_GetTicks();
    while (SDL_GetAudioStreamQueued(audio) > 44100) {
      if (SDL_GetTicks() - start > 2000)
        return SDL_SetError("Saturn audio output stalled");
      SDL_Delay(1);
    }
    return SDL_PutAudioStreamData(audio, frames.data(), static_cast<int>(frames.size()));
  }

  // Samples the host once a field. False when the player leaves the game.
  bool poll(sat_machine &machine, bool replay) {
    SvSample sample{};
    sv_host_service(host, &sample); // returns only after the pause menu is closed
    if (sample.menu_was_open)
      next = 0;
    if (sample.quit)
      return false;
    if (replay)
      return true;
    // SMPC wire order, by SvAction: directions, A B C, Start, (none), X Y Z, L R.
    static constexpr uint16_t wire[SV_ACT_COUNT] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0400, 0x0100, 0x0200,
                                                    0x0800, 0,      0x0040, 0x0020, 0x0010, 0x0008, 0x0080};
    for (unsigned player = 0; player < SV_PLAYERS; ++player) {
      uint16_t pressed = 0;
      for (unsigned a = 0; a < SV_ACT_COUNT; ++a) {
        if (sample.pad[player] >> a & 1u)
          held[player][a] = held[player][a] ? held[player][a] + 1 : 1;
        else if (held[player][a] && held[player][a] < HOLD)
          ++held[player][a];
        else
          held[player][a] = 0;
        if (held[player][a])
          pressed = static_cast<uint16_t>(pressed | wire[a]);
      }
      // The second pad is plugged in by its first press, so a one-player
      // title sees the console it expects.
      if (!player || pressed || machine.smpc.connected[player])
        sat_pad(&machine, player, 1, pressed);
    }
    return true;
  }

  // At most one field a display period. A program slower than the console is not held back.
  void pace(unsigned rate) {
    const uint64_t period = SDL_NS_PER_SECOND / rate, now = SDL_GetTicksNS();
    if (!next || now > next + 4 * period)
      next = now;
    else if (now < next)
      SDL_DelayPrecise(next - now);
    next += period;
  }

  // The Saturn stores red in the low five bits. High-resolution modes halve one
  // pixel axis; the picture keeps its shape by doubling the other one.
  bool present(const sat_video &v) {
    const unsigned w = v.width, h = v.output_height;
    if (!w || !h || w > 704 || h > 512)
      return true;
    const unsigned tall = w > 352 && h <= 256 ? 2 : 1, wide = w <= 352 && h > 256 ? 2 : 1;
    uint8_t *out = rgb.data();
    for (unsigned y = 0; y < h; ++y) {
      const uint8_t *row = out;
      for (unsigned x = 0; x < w; ++x) {
        const unsigned c = v.frame[y][x];
        const uint8_t r = static_cast<uint8_t>((c & 31) * 255 / 31), g = static_cast<uint8_t>((c >> 5 & 31) * 255 / 31),
                      b = static_cast<uint8_t>((c >> 10 & 31) * 255 / 31);
        for (unsigned k = 0; k < wide; ++k)
          *out++ = r, *out++ = g, *out++ = b;
      }
      if (tall == 2)
        std::memcpy(out, row, static_cast<size_t>(w) * 3), out += static_cast<size_t>(w) * 3;
    }
    return sv_host_present(host, rgb.data(), static_cast<int>(w * wide), static_cast<int>(h * tall),
                           static_cast<int>(w * wide * 3)) == 0;
  }

  // What stopped, on a screen the player can read, instead of a window that disappears.
  void stopped(const std::string &unit) {
    sv_host_stop_screen(host, "The game stopped",
                        ("It reached something Segarecomp does not support yet (" + unit +
                         "). Your save was kept. The run log has the details.").c_str());
  }
};
