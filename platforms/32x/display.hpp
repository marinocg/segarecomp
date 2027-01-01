#pragma once
// The 32X's side of the shared in-game viewer (libs/viewer, ADR 0120). Window, gamepads, the pause
// menu, video settings and screenshots belong to the host.
#include "machine.h"
#include "sv_host.h"
#include <SDL3/SDL.h>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

class Display {
  SvHost *host = nullptr;
  SDL_AudioStream *audio = nullptr;
  std::string title;
  uint64_t next = 0, shown = 0;
  bool silent = false, wanted = false;
  const bool unthrottled = std::getenv("SEGARECOMP_VIEWER_UNTHROTTLED") != nullptr;

  static void report(void *ctx, SvDiagnostics *out) {
    const auto &d = *static_cast<Display *>(ctx);
    out->audio_active = d.audio != nullptr;
    if (d.audio)
      out->audio_queued_ms = static_cast<uint32_t>(SDL_GetAudioStreamQueued(d.audio) / 4 * 10 / 441);
    out->guest_frames = d.shown;
  }

public:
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

  bool start(const char *cartridge) {
    const char *game = std::getenv("SEGARECOMP_GAME_TITLE");
    title = game && *game ? std::string(game).substr(0, 100) + " - Segarecomp" : "Segarecomp 32X";
    SvHostConfig config{};
    config.system = SV_SYSTEM_GENESIS; // the pads are the Genesis's
    config.title = title.c_str();
    config.picture_w = config.max_w = S32X_WIDTH;
    config.picture_h = config.max_h = S32X_HEIGHT;
    config.rom_sha256 = cartridge;
    config.platform_id = "32x";
    config.can_reset = 1;
    config.diagnostics = report;
    config.diagnostics_ctx = this;
    host = sv_host_open(&config);
    return host != nullptr;
  }

  // Shows the frame just run and samples the pads. False when the player leaves the game.
  bool frame(s32x_machine &m, bool replay) {
    ++shown;
    if (sv_host_present(host, &m.picture[0][0][0], S32X_WIDTH, S32X_HEIGHT, S32X_WIDTH * 3) != 0)
      return false;
    SvSample sample{};
    sv_host_service(host, &sample); // returns only after the pause menu is closed
    if (sample.menu_was_open)
      next = 0;
    wanted |= sample.reset != 0;
    if (sample.quit)
      return false;
    static constexpr std::pair<SvAction, unsigned> wire[] = {
        {SV_ACT_UP, GENESIS_PAD_UP},         {SV_ACT_DOWN, GENESIS_PAD_DOWN},
        {SV_ACT_LEFT, GENESIS_PAD_LEFT},     {SV_ACT_RIGHT, GENESIS_PAD_RIGHT},
        {SV_ACT_BUTTON1, GENESIS_PAD_A},     {SV_ACT_BUTTON2, GENESIS_PAD_B},
        {SV_ACT_BUTTON3, GENESIS_PAD_C},     {SV_ACT_START, GENESIS_PAD_START}};
    unsigned pad[2] = {0, 0};
    for (unsigned player = 0; player < 2; ++player)
      for (const auto &[action, bit] : wire)
        if (sample.pad[player] & SV_ACTION_BIT(action))
          pad[player] |= bit;
    if (!replay) {
      genesis_runtime_set_pad1(m.genesis, static_cast<uint8_t>(pad[0]));
      genesis_runtime_set_pad2(m.genesis, static_cast<uint8_t>(pad[1]));
    }
    return true;
  }
  // True once for each reset the player confirmed.
  bool reset() { return std::exchange(wanted, false); }

  // The device's clock and the display's pace never agree exactly: the rate is bent by at most half
  // a percent, which is not heard, to keep about 60 ms waiting.
  void sound(const int16_t *samples, unsigned count) {
    if (!count || (!audio && silent))
      return;
    if (!audio) {
      const SDL_AudioSpec format{SDL_AUDIO_S16, 2, S32X_RATE};
      if (!SDL_InitSubSystem(SDL_INIT_AUDIO) ||
          !(audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, nullptr, nullptr))) {
        SDL_Log("The game runs without sound: %s", SDL_GetError());
        silent = true;
        return;
      }
      sv_host_set_audio(host, audio);
      SDL_ResumeAudioStreamDevice(audio);
    }
    constexpr int target = S32X_RATE * 60 / 1000;
    const int queued = SDL_GetAudioStreamQueued(audio) / 4;
    if (queued > 4 * target) // after a pause or a stall
      SDL_ClearAudioStream(audio);
    if (!queued) {
      const std::vector<int16_t> quiet(2 * target);
      SDL_PutAudioStreamData(audio, quiet.data(), static_cast<int>(quiet.size() * 2));
    }
    const float off = static_cast<float>(queued - target) / target;
    SDL_SetAudioStreamFrequencyRatio(audio, 1.0f + 0.005f * SDL_clamp(off, -1.0f, 1.0f));
    SDL_PutAudioStreamData(audio, samples, static_cast<int>(count * 4));
  }

  // One frame takes as long as on the console, never less.
  void pace() {
    if (unthrottled)
      return;
    constexpr uint64_t period = uint64_t{GENESIS_NTSC_MASTER_TICKS_PER_LINE} * GENESIS_NTSC_LINES_PER_FRAME *
                                SDL_NS_PER_SECOND / GENESIS_NTSC_MASTER_TICKS_PER_SECOND;
    const uint64_t now = SDL_GetTicksNS();
    if (!next || now > next + 4 * period)
      next = now;
    next += period;
    if (next > now)
      SDL_DelayPrecise(next - now);
  }

  SvHost *viewer() const { return host; }
  // Another moment goes on from here: what is queued and timed belongs to the one left.
  void jumped() {
    if (audio)
      SDL_ClearAudioStream(audio);
    next = 0;
  }

  void stopped(const char *why) { sv_host_stop_screen(host, "The game stopped", why); }
};
