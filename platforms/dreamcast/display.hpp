#pragma once
// The Dreamcast's side of the shared in-game viewer (libs/viewer, ADR 0120, 0429): what a finished field looks like, what the shared
// control names mean on its pad, its sound, and the pace of a field. Window, gamepads, remapping, pause menu, video settings and
// screenshots belong to the host.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "hardware.hpp"
#include "machine.h"
#include "scene.h"
#include "sv_effects.h"
#include "sv_host.h"
#include "workers.hpp"

class Display {
  SvHost *host = nullptr;
  SDL_AudioStream *audio = nullptr;
  Workers workers;
  std::vector<std::uint32_t> dots = std::vector<std::uint32_t>(std::size_t{DC_MAX_WIDTH} * DC_MAX_HEIGHT);
  std::vector<std::uint8_t> rgb = std::vector<std::uint8_t>(std::size_t{DC_MAX_WIDTH} * DC_MAX_HEIGHT * 3);
  std::string title;
  std::uint64_t next = 0, shown = 0;
  bool silent = false, wanted = false;
  const bool unthrottled = std::getenv("SEGARECOMP_VIEWER_UNTHROTTLED") != nullptr;
  std::uint32_t pressed_for[SV_PLAYERS][SV_ACT_COUNT] = {};

  // The hardware renderer. With Smooth Motion a picture of the game is shown over the fields until its successor is due, from the
  // moment before it to itself; `staged` waits for the field to begin.
  Hardware hardware;
  const dc_scene *staged = nullptr, *latest = nullptr;
  dc_part part{};                            // of both
  bool waiting = false, going = false;
  unsigned interval = 1, held = 0, since = 0;  // fields a movement takes; of it shown; since another picture
  SvFxPlan plan{};
  std::uint32_t carry = 0, latest_phase = 65536;
  int due = 0;
  bool fine = false;                         // the picture shown is the hardware renderer's
  int kept_w = 0, kept_h = 0;                // the size of the picture the host keeps
  bool stale = false;                        // that is an older one
  std::uint64_t began = 0, field_ns = SDL_NS_PER_SECOND / 60;

  const SvVideoSettings &video() const { return sv_host_settings(host)->video; }
  std::uint32_t rate() const { return sv_fx_target_mhz(video().fps_target, sv_host_display_mhz(host), video().vsync); }
  Hardware::Look look() const {
    const SvVideoSettings &v = video();
    return {1 << v.antialias, v.smooth_polygons, v.smooth_sprites, v.smooth_fades != 0};
  }

  // What the machine shows, as the software renderer draws it. Black while the display is off.
  void paint() {
    unsigned w = 0, h = 0;
    if (!dc_picture(dots.data(), dots.size(), &w, &h)) {
      w = static_cast<unsigned>(kept_w ? kept_w : 640), h = static_cast<unsigned>(kept_h ? kept_h : 480);
      std::fill_n(dots.begin(), std::size_t{w} * h, 0U);
    }
    std::uint8_t *out = rgb.data();
    for (std::size_t k = 0; k < std::size_t{w} * h; ++k) *out++ = static_cast<std::uint8_t>(dots[k] >> 16U), *out++ = static_cast<std::uint8_t>(dots[k] >> 8U), *out++ = static_cast<std::uint8_t>(dots[k]);
    kept_w = static_cast<int>(w), kept_h = static_cast<int>(h), stale = false;
  }
  // For a screenshot of the console's own picture: it is not drawn as long as nobody wants it.
  static void picture(void *ctx) {
    auto &d = *static_cast<Display *>(ctx);
    if (!d.stale) return;
    d.paint();
    sv_host_keep_picture(d.host, d.rgb.data(), d.kept_w, d.kept_h, d.kept_w * 3);
  }
  // The pause menu changed an option: the moment on the screen again.
  static void repaint(void *ctx) {
    auto &d = *static_cast<Display *>(ctx);
    if (d.video().hardware && d.fine && d.draw(d.latest_phase, false)) return;
    picture(ctx);
    sv_host_show_fine(d.host, nullptr, 0, 0);
  }

  bool draw(std::uint32_t phase, bool present = true) {
    latest_phase = phase;
    const int dots_ = sv_host_tv_active(host) ? 1 : video().resolution;  // ADR 0418: the television wants the console's own
    int w = part.width * dots_, h = part.height * dots_;
    if (!w) sv_host_shown_size(host, &w, &h);
    const float at = (static_cast<float>(held) + static_cast<float>(phase) / 65536) / static_cast<float>(interval);
    SDL_GPUTexture *texture = hardware.draw(at, w, h, part, look());
    return fine = texture && (present ? sv_host_present_fine : sv_host_show_fine)(host, texture, w, h) == 0;
  }
  std::uint64_t moment(int i) const { return began + (field_ns * plan.offset[i] >> 16U); }
  // The field whose pictures were planned begins now.
  void begin(std::uint64_t when) {
    began = when, due = 0;
    if (!waiting) { plan.count = 0; return; }
    waiting = false;
    const bool changed = staged != latest;
    ++held, ++since;
    if (!changed && going && interval > 1 && since < 4) {
      // the game has not drawn since: the same movement goes on
    } else {
      interval = changed && going && since <= 4 ? since : 1;  // a game that draws every other field moves over two fields
      if (changed) since = 0;
      held = 0;
      hardware.next(staged, going);
      take(latest, staged);
    }
    going = true;
    sv_fx_plan(rate(), static_cast<std::uint32_t>(1000 * SDL_NS_PER_SECOND / field_ns), &carry, &plan);
  }
  static void take(const dc_scene *&to, const dc_scene *scene) {
    dc_scene_hold(scene);
    dc_scene_release(to);
    to = scene;
  }
  void still() {  // what comes next does not go on from what is shown
    waiting = going = false;
    interval = 1, held = since = 0, plan.count = 0;
    take(latest, nullptr);
  }

  static void report(void *ctx, SvDiagnostics *out) {
    const auto &d = *static_cast<Display *>(ctx);
    out->audio_active = d.audio != nullptr;
    if (d.audio) out->audio_queued_ms = static_cast<std::uint32_t>(SDL_GetAudioStreamQueued(d.audio) / 4 * 10 / 441);
    out->guest_frames = d.shown;
  }

 public:
  // A press lasts at least this many fields: titles that read the pad every other field, or a program slower than the console, would
  // miss a quick tap.
  static constexpr std::uint32_t HOLD = 4;

  Display() = default;
  Display(const Display &) = delete;
  Display &operator=(const Display &) = delete;
  ~Display() {
    dc_between = nullptr, dc_draw_ahead = 0;
    take(staged, nullptr), take(latest, nullptr);
    hardware.stop();
    if (audio) {
      sv_host_set_audio(host, nullptr);
      SDL_DestroyAudioStream(audio);
    }
    if (host) sv_host_close(host);
  }

  SvHost *viewer() { return host; }

  bool start(const char *program) {
    const char *game = std::getenv("SEGARECOMP_GAME_TITLE");
    title = game && *game ? std::string(game).substr(0, 100) + " - Segarecomp" : "Segarecomp Dreamcast";
    SvHostConfig config{};
    config.system = SV_SYSTEM_DREAMCAST;
    config.title = title.c_str();
    config.picture_w = 640, config.picture_h = 480;
    config.max_w = DC_MAX_WIDTH, config.max_h = DC_MAX_HEIGHT;
    config.rom_sha256 = program;
    config.platform_id = "dreamcast";
    config.can_reset = 1;
    config.diagnostics = report, config.diagnostics_ctx = this;
    config.want_gpu = 1;
    config.repaint = repaint, config.repaint_ctx = this;
    config.picture = picture, config.picture_ctx = this;
    host = sv_host_open(&config);
    if (host && hardware.start(sv_host_gpu(host))) sv_host_set_effects(host, SV_FX_HARDWARE | SV_FX_FPS);
    dc_draw_ahead = 1;
    return host != nullptr;
  }

  // Samples the host once a field. False when the player leaves the game.
  bool poll(bool replay) {
    SvSample sample{};
    sv_host_service(host, &sample);  // returns only after the pause menu is closed
    if (sample.menu_was_open) next = 0;
    wanted |= sample.reset != 0;
    if (sample.quit) return false;
    if (replay) return true;
    static constexpr std::uint16_t wire[SV_ACT_COUNT] = {DC_UP, DC_DOWN, DC_LEFT, DC_RIGHT, DC_A, DC_B, 0, DC_START, 0, DC_X, DC_Y, 0, 0, 0, 0};
    static_assert(SV_PLAYERS <= 4);
    for (unsigned player = 0; player < SV_PLAYERS; ++player) {
      dc_pad &pad = dc_pads[player];
      const SvStick &stick = sample.stick[player];
      std::uint16_t pressed = 0;
      for (unsigned a = 0; a < SV_ACT_COUNT; ++a) {
        std::uint32_t &fields = pressed_for[player][a];
        if (stick.buttons >> a & 1U) ++fields;
        else if (fields && fields < HOLD) ++fields;
        else fields = 0;
        if (fields) pressed = static_cast<std::uint16_t>(pressed | wire[a]);
      }
      const auto place = [](int v) { return static_cast<std::uint8_t>((v + 32768) >> 8); };
      pad.buttons = pressed, pad.x = place(stick.x), pad.y = place(stick.y);
      pad.left = pressed_for[player][SV_ACT_SHOULDER_L] ? 255 : 0, pad.right = pressed_for[player][SV_ACT_SHOULDER_R] ? 255 : 0;
      // The second pad is plugged in by its first use, so that a title for one player sees the console it expects.
      if (!player || pressed || stick.x || stick.y || pad.left || pad.right) pad.connected = 1;
    }
    return true;
  }

  // The sound of the field just run. The device's clock and the display's pace never agree exactly: the rate is bent by at most half a
  // percent, which is not heard, to keep about 60 ms waiting.
  void sound(const std::int16_t (*frames)[2], unsigned count) {
    if (!count || (!audio && silent)) return;
    if (!audio) {
      const SDL_AudioSpec format{SDL_AUDIO_S16, 2, DC_SAMPLE_RATE};
      if (!SDL_InitSubSystem(SDL_INIT_AUDIO) || !(audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, nullptr, nullptr))) {
        SDL_Log("The game runs without sound: %s", SDL_GetError());
        silent = true;
        return;
      }
      sv_host_set_audio(host, audio);
      SDL_ResumeAudioStreamDevice(audio);
    }
    constexpr int target = DC_SAMPLE_RATE * 60 / 1000;
    const int queued = SDL_GetAudioStreamQueued(audio) / 4;
    if (queued > 4 * target) SDL_ClearAudioStream(audio);  // after a pause or a stall
    if (!queued) {
      const std::vector<std::int16_t> quiet(2 * target);
      SDL_PutAudioStreamData(audio, quiet.data(), static_cast<int>(quiet.size() * 2));
    }
    const float off = static_cast<float>(queued - target) / target;
    SDL_SetAudioStreamFrequencyRatio(audio, 1.0F + 0.005F * SDL_clamp(off, -1.0F, 1.0F));
    SDL_PutAudioStreamData(audio, frames, static_cast<int>(count * 4));
  }
  bool sounding() const { return audio && SDL_GetAudioStreamQueued(audio) > 0; }

  // The machine was switched off and on.
  void restarted() {
    if (audio) SDL_ClearAudioStream(audio);
    next = 0;
    still();
    std::memset(pressed_for, 0, sizeof pressed_for);
  }
  bool reset() { return std::exchange(wanted, false); }  // true once for each reset the player confirmed

  // One field takes as long as it takes the console, never less. A program slower than the console is not held back.
  void pace(std::uint64_t cycles) {
    if (unthrottled) {  // measurements only, as in the other consoles' viewers
      begin(0);
      while (due < plan.count) draw(plan.phase[due++]);
      return;
    }
    const std::uint64_t period = cycles * 5, now = SDL_GetTicksNS();  // of 200 MHz
    static_assert(DC_CLOCK == 200000000);
    if (!next || now > next + 4 * period) next = now;
    else if (now < next) {
      for (std::uint64_t at; due < plan.count && (at = moment(due)) < next;) {
        const std::uint64_t here = SDL_GetTicksNS();
        if (here < at) SDL_DelayPrecise(at - here);
        tick();
      }
      const std::uint64_t here = SDL_GetTicksNS();
      if (here < next) SDL_DelayPrecise(next - here);
    }
    if (period) field_ns = period;
    begin(next);
    tick();
    next += period;
  }
  // Shows the picture in between that is due, if there is one. Called while the game runs too (dc_between).
  void tick() {
    if (due >= plan.count) return;
    const std::uint64_t now = SDL_GetTicksNS();
    if (now < moment(due)) return;
    while (due + 1 < plan.count && now >= moment(due + 1)) ++due;  // too late for this one
    draw(plan.phase[due++]);
  }

  bool present() {
    ++shown;
    const bool gpu = hardware && video().hardware;
    dc_draw_ahead = !gpu;
    dc_part where{};
    const dc_scene *scene = gpu ? dc_scene_shown(&where) : nullptr;
    if (scene) {
      if (where.width != kept_w || where.height != kept_h) {
        paint();
        if (sv_host_keep_picture(host, rgb.data(), kept_w, kept_h, kept_w * 3) != 0) return false;
      }
      stale = true, part = where;
      take(staged, scene);
      if (rate()) { waiting = true; return true; }
      still();
      hardware.next(staged, false);
      if (draw(65536)) return true;
    }
    still();
    fine = false;
    paint();
    return sv_host_present(host, rgb.data(), kept_w, kept_h, kept_w * 3) == 0;
  }

  // What stopped, on a screen the player can read, instead of a window that disappears.
  void stopped(const std::string &why) {
    sv_host_stop_screen(host, "The game stopped", ("It reached something Segarecomp does not support yet (" + why + "). The run log has the details.").c_str());
  }
};
