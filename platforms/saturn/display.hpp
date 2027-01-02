#pragma once
// The Saturn's side of the shared in-game viewer (libs/viewer, ADR 0120): what a finished field
// looks like as RGB, what the shared control names mean on a Saturn pad, and the pace of a field.
// Window, gamepads, remapping, pause menu, video settings and screenshots belong to the host.
extern "C" {
#include "machine.h"
#include "video.h"
}
#include "hardware.hpp"
#include "sv_effects.h"
#include "sv_host.h"
#include <SDL3/SDL.h>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// Draws the last field on another core while the next one runs, so the picture
// is one field behind the machine. What it shows is the same.
class Painter {
  std::unique_ptr<sat_video> picture = std::make_unique<sat_video>();
  std::mutex lock;
  std::condition_variable changed;
  bool busy = false, leaving = false;
  std::thread worker{[this] {
    std::unique_lock hold(lock);
    for (;;) {
      changed.wait(hold, [this] { return busy || leaving; });
      if (leaving)
        return;
      hold.unlock();
      sat_picture_draw(picture.get());
      hold.lock();
      busy = false;
      changed.notify_all();
    }
  }};

public:
  ~Painter() {
    {
      const std::lock_guard hold(lock);
      leaving = true;
    }
    changed.notify_all();
    worker.join();
  }
  // The same picture for the hardware renderer, while it is wanted.
  std::unique_ptr<sat_scene> scene = std::make_unique<sat_scene>();
  std::shared_ptr<Drawing> drawing;
  // The picture handed over before, finished.
  const sat_video &last() {
    std::unique_lock hold(lock);
    changed.wait(hold, [this] { return !busy; });
    return *picture;
  }
  // `room` is that of sat_scene, as the title has it now.
  void next(sat_video &video, const Recorder *recorder = nullptr, const int *room = nullptr) {
    last();
    drawing = recorder && recorder->wanted ? recorder->shown(video) : nullptr;
    picture->scene = drawing ? scene.get() : nullptr;
    sat_video_take(&video, picture.get());
    for (int k = 0; k < 4; ++k)
      scene->room[k] = room ? room[k] : 0;
    const std::lock_guard hold(lock);
    busy = true;
    changed.notify_all();
  }
};

class Display {
  SvHost *host = nullptr;
  SDL_AudioStream *audio = nullptr;
  std::vector<uint8_t> rgb;
  std::string title;
  uint64_t next = 0;
  bool silent = false, wanted = false;
  const bool unthrottled = std::getenv("SEGARECOMP_VIEWER_UNTHROTTLED") != nullptr;
  uint32_t pressed_for[SV_PLAYERS][SV_ACT_COUNT] = {};
  int side = SIDE; // dots beside the picture at most
  bool edges = false, analog = false, steering[SV_PLAYERS] = {};
  uint64_t shown = 0;

  // The hardware renderer (ADR 0398). With Smooth Motion a picture of the game is shown over the
  // fields until its successor is due, from the moment before it to itself; `staged` waits for the
  // field to begin.
  static constexpr int SIDE = 300; // 32:9 of the narrowest picture
  Hardware hardware;
  std::unique_ptr<sat_scene> staged = std::make_unique<sat_scene>();
  std::shared_ptr<Drawing> staged_drawing, latest;
  bool waiting = false, going = false;
  unsigned interval = 1, held = 0,
           since = 0; // fields a movement takes; of it shown; since a drawing
  SvFxPlan plan{};
  uint32_t carry = 0;
  int due = 0;
  bool fine = false; // the picture shown is the hardware renderer's
  uint32_t latest_phase = 65536;
  uint64_t began = 0, field_ns = SDL_NS_PER_SECOND / 60;
  int fine_w = 0, fine_h = 0; // of the picture as the software renderer hands it over

  const SvVideoSettings &video() const { return sv_host_settings(host)->video; }
  uint32_t rate() const {
    return sv_fx_target_mhz(video().fps_target, sv_host_display_mhz(host), video().vsync);
  }
  Hardware::Look look() const {
    const SvVideoSettings &v = video();
    return {1 << v.antialias,
            v.smooth_polygons,
            v.smooth_sprites,
            v.smooth_layers,
            v.mesh_blend != 0 && !sv_host_tv_active(host), // ADR 0418: the television blends the dots
            v.smooth_fades != 0,
            sv_host_plan_side(host, fine_w, fine_h, side)};
  }
  static void wide(void *ctx, SvWidescreenCaps *out) {
    const auto &d = *static_cast<Display *>(ctx);
    *out = {};
    if (!d.hardware || !d.video().hardware)
      return;
    out->extended = SV_WS_PARTIAL;
    if (d.edges) {
      out->enhanced = SV_WS_PARTIAL;
      out->enhanced_note =
          "The game draws what lies beside the original picture too. A few things may still "
          "appear or vanish at its edge.";
    }
    out->partial_note = "Backgrounds go on at the sides, and so does what the game draws there. "
                        "Things may appear or vanish at the edge of the original picture.";
  }
  // The pause menu changed an option: the moment on the screen again.
  static void repaint(void *ctx) {
    auto &d = *static_cast<Display *>(ctx);
    if (!d.video().hardware || !d.fine)
      sv_host_show_fine(d.host, nullptr, 0, 0);
    else
      d.draw(d.latest_phase, false);
  }
  bool draw(uint32_t phase, bool present = true) {
    latest_phase = phase;
    const int beside = sv_host_plan_side(host, fine_w, fine_h, side);
    const int dots = sv_host_tv_active(host) ? 1 : video().resolution; // ADR 0418
    int w = (fine_w + 2 * beside) * dots, h = fine_h * dots;
    if (!w)
      sv_host_shown_size(host, &w, &h);
    const float at = (static_cast<float>(held) + static_cast<float>(phase) / 65536) /
                     static_cast<float>(interval);
    SDL_GPUTexture *texture = hardware.draw(at, w, h, look());
    const auto show = present ? sv_host_present_fine : sv_host_show_fine;
    return fine = texture && show(host, texture, w, h) == 0;
  }
  uint64_t moment(int i) const { return began + (field_ns * plan.offset[i] >> 16); }
  // The field whose pictures were planned begins now.
  void begin(uint64_t when) {
    began = when;
    due = 0;
    if (!waiting) {
      plan.count = 0;
      return;
    }
    waiting = false;
    const bool changed = staged_drawing != latest;
    ++held, ++since;
    if (going && !changed && interval > 1 && since < 4)
      ; // the game has not drawn since: the same movement goes on
    else {
      // A game that draws every other field moves over two fields; one that only scrolls, over one.
      interval = changed && going && since <= 4 ? since : 1;
      if (changed)
        since = 0;
      held = 0;
      hardware.next(staged, staged_drawing, going);
      latest = std::move(staged_drawing);
    }
    going = true;
    const auto console = static_cast<uint32_t>(1000 * SDL_NS_PER_SECOND / field_ns);
    sv_fx_plan(rate(), console, &carry, &plan);
  }

  static void report(void *ctx, SvDiagnostics *out) {
    const auto &d = *static_cast<Display *>(ctx);
    out->audio_active = d.audio != nullptr;
    if (d.audio)
      out->audio_queued_ms =
          static_cast<uint32_t>(SDL_GetAudioStreamQueued(d.audio) / 4 * 10 / 441);
    out->guest_frames = d.shown;
  }

public:
  // A press lasts at least this many fields. A program slower than the console
  // would otherwise shorten a quick tap to a field or two, and titles that read
  // the pad every other frame, or want a button held, would miss it.
  static constexpr uint32_t HOLD = 4;

  Display() = default;
  Display(const Display &) = delete;
  Display &operator=(const Display &) = delete;
  ~Display() {
    hardware.stop();
    if (audio) {
      sv_host_set_audio(host, nullptr);
      SDL_DestroyAudioStream(audio);
    }
    if (host)
      sv_host_close(host);
  }

  SvHost *viewer() { return host; }
  Recorder recorder;
  // For a title that reads the 3D Control Pad: its stick, once the player's own is moved. A
  // direction button makes it the plain pad again, like the switch on the real one.
  void allow_analog(bool allowed) { analog = allowed; }
  // The images of the program's mod.
  void use(std::shared_ptr<const Images> images) { hardware.use(std::move(images)); }
  // For a title whose map names the comparisons with the edge of the screen, and how many dots it
  // can fill beside the picture, if there is a limit.
  void allow_wide(bool allowed, int most) {
    edges = allowed;
    if (most)
      side = std::min(most, SIDE);
  }

  bool start(const char *disc = nullptr) {
    const char *game = std::getenv("SEGARECOMP_GAME_TITLE");
    title =
        game && *game ? std::string(game).substr(0, 100) + " - Segarecomp" : "Segarecomp Saturn";
    SvHostConfig config{};
    config.system = SV_SYSTEM_SATURN;
    config.title = title.c_str();
    config.picture_w = SAT_WIDTH;
    config.picture_h = SAT_HEIGHT;
    config.max_w = 704;
    config.max_h = 512;
    config.rom_sha256 = disc;
    config.platform_id = "saturn";
    // From the launcher, for a program with a mod: what the mod starts with, below the player's own
    // choice, which is kept apart from the original's (ADR 0381).
    config.patch_id = std::getenv("SEGARECOMP_PATCH_ID");
    config.patch_widescreen = std::getenv("SEGARECOMP_PATCH_WIDESCREEN");
    config.patch_side_style = std::getenv("SEGARECOMP_PATCH_SIDE_STYLE");
    config.patch_options = std::getenv("SEGARECOMP_PATCH_OPTIONS");
    config.can_reset = 1;
    config.diagnostics = report;
    config.diagnostics_ctx = this;
    config.want_gpu = 1;
    config.widescreen_caps = wide;
    config.widescreen_ctx = this;
    config.repaint = repaint;
    config.repaint_ctx = this;
    host = sv_host_open(&config);
    if (host && hardware.start(sv_host_gpu(host)))
      sv_host_set_effects(host, SV_FX_HARDWARE | SV_FX_FPS);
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
    wanted |= sample.reset != 0;
    if (sample.quit)
      return false;
    if (replay)
      return true;
    // SMPC wire order, by SvAction: directions, A B C, Start, (none), X Y Z, L R.
    static constexpr uint16_t wire[SV_ACT_COUNT] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0400,
                                                    0x0100, 0x0200, 0x0800, 0,      0x0040,
                                                    0x0020, 0x0010, 0x0008, 0x0080};
    for (unsigned player = 0; player < SV_PLAYERS; ++player) {
      uint16_t pressed = 0;
      const SvStick &stick = sample.stick[player];
      constexpr unsigned directions = SV_ACTION_BIT(SV_ACT_UP) | SV_ACTION_BIT(SV_ACT_DOWN) |
                                      SV_ACTION_BIT(SV_ACT_LEFT) | SV_ACTION_BIT(SV_ACT_RIGHT);
      if (analog && (stick.x || stick.y))
        steering[player] = true;
      else if (stick.buttons & directions)
        steering[player] = false;
      const unsigned down = steering[player] ? stick.buttons : sample.pad[player];
      for (unsigned a = 0; a < SV_ACT_COUNT; ++a) {
        if (down >> a & 1u)
          pressed_for[player][a] = pressed_for[player][a] ? pressed_for[player][a] + 1 : 1;
        else if (pressed_for[player][a] && pressed_for[player][a] < HOLD)
          ++pressed_for[player][a];
        else
          pressed_for[player][a] = 0;
        if (pressed_for[player][a])
          pressed = static_cast<uint16_t>(pressed | wire[a]);
      }
      // The second pad is plugged in by its first press, so a one-player
      // title sees the console it expects.
      if (!player || pressed || machine.smpc.connected[player])
        sat_pad(&machine, player, 1, pressed);
      if (steering[player]) {
        const auto place = [](int v) { return static_cast<uint8_t>((v + 32768) >> 8); };
        const auto pull = [&](SvAction a) {
          return static_cast<uint8_t>(pressed & wire[a] ? 255 : 0);
        };
        const uint8_t pad[] = {0x16,
                               static_cast<uint8_t>(~pressed >> 8),
                               static_cast<uint8_t>(~pressed | 7),
                               place(stick.x),
                               place(stick.y),
                               pull(SV_ACT_SHOULDER_R),
                               pull(SV_ACT_SHOULDER_L)};
        sat_device(&machine, player, 0, 0, pad, sizeof pad);
      }
    }
    return true;
  }

  // The sound of the field just run. The device's clock and the display's pace
  // never agree exactly: the rate is bent by at most half a percent, which is
  // not heard, to keep about 60 ms waiting.
  void sound(const int16_t (*frames)[2], unsigned count) {
    if (!count || (!audio && silent))
      return;
    if (!audio) {
      const SDL_AudioSpec format{SDL_AUDIO_S16, 2, 44100};
      if (!SDL_InitSubSystem(SDL_INIT_AUDIO) ||
          !(audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format, nullptr,
                                              nullptr))) {
        SDL_Log("The game runs without sound: %s", SDL_GetError());
        silent = true;
        return;
      }
      sv_host_set_audio(host, audio);
      SDL_ResumeAudioStreamDevice(audio);
    }
    constexpr int target = 44100 * 60 / 1000;
    const int queued = SDL_GetAudioStreamQueued(audio) / 4;
    if (queued > 4 * target) // after a pause or a stall
      SDL_ClearAudioStream(audio);
    if (!queued) {
      const std::vector<int16_t> quiet(2 * target);
      SDL_PutAudioStreamData(audio, quiet.data(), static_cast<int>(quiet.size() * 2));
    }
    const float off = static_cast<float>(queued - target) / target;
    SDL_SetAudioStreamFrequencyRatio(audio, 1.0f + 0.005f * SDL_clamp(off, -1.0f, 1.0f));
    SDL_PutAudioStreamData(audio, frames, static_cast<int>(count * 4));
  }

  bool sounding() const { return audio && SDL_GetAudioStreamQueued(audio) > 0; }

  // The machine is somewhere else in time: what was queued belongs to where it was.
  void jumped() {
    if (audio)
      SDL_ClearAudioStream(audio);
    next = 0;
    still();
    std::memset(pressed_for, 0, sizeof pressed_for);
  }
  // What comes next does not go on from what is shown.
  void still() {
    waiting = going = false;
    interval = 1, held = since = 0;
    plan.count = 0;
    latest = nullptr;
  }
  // True once for each reset the player confirmed.
  bool reset() { return std::exchange(wanted, false); }

  // One field takes as long as it takes the console, never less. A program
  // slower than the console is not held back.
  void pace(uint64_t ticks) {
    if (unthrottled) { // measurements only, as in the other consoles' viewers
      begin(0);
      while (due < plan.count)
        draw(plan.phase[due++]);
      return;
    }
    const uint64_t period = ticks * SDL_NS_PER_SECOND / SAT_HZ, now = SDL_GetTicksNS();
    if (!next || now > next + 4 * period)
      next = now;
    else if (now < next) {
      for (uint64_t at; due < plan.count && (at = moment(due)) < next;) {
        const uint64_t here = SDL_GetTicksNS();
        if (here < at)
          SDL_DelayPrecise(at - here);
        tick();
      }
      const uint64_t here = SDL_GetTicksNS();
      if (here < next)
        SDL_DelayPrecise(next - here);
    }
    if (period)
      field_ns = period;
    begin(next);
    tick();
    next += period;
  }
  // Shows the picture in between that is due, if there is one. Called while the game runs too.
  void tick() {
    if (due >= plan.count)
      return;
    const uint64_t now = SDL_GetTicksNS();
    if (now < moment(due))
      return;
    while (due + 1 < plan.count && now >= moment(due + 1)) // too late for this one
      ++due;
    draw(plan.phase[due++]);
  }

  // Five-bit channels end at 248, which is full brightness here. High-resolution modes halve one
  // pixel axis; the picture keeps its shape by doubling the other one.
  // `painter` has the same picture for the hardware renderer.
  bool present(const sat_video &v, Painter *painter = nullptr) {
    const unsigned w = v.width, h = v.output_height;
    ++shown;
    if (!w || !h || w > 704 || h > 512)
      return true;
    const unsigned tall = w > 352 && h <= 256 ? 2 : 1, wide = w <= 352 && h > 256 ? 2 : 1;
    uint8_t *out = rgb.data();
    uint8_t bright[256];
    for (unsigned i = 0; i < 256; ++i)
      bright[i] = static_cast<uint8_t>(i >= 248 ? 255 : i * 255 / 248);
    for (unsigned y = 0; y < h; ++y) {
      const uint8_t *row = out;
      for (unsigned x = 0; x < w; ++x) {
        const unsigned c = v.frame[y][x];
        const uint8_t r = bright[c & 255], g = bright[c >> 8 & 255], b = bright[c >> 16 & 255];
        for (unsigned k = 0; k < wide; ++k)
          *out++ = r, *out++ = g, *out++ = b;
      }
      if (tall == 2)
        std::memcpy(out, row, static_cast<size_t>(w) * 3), out += static_cast<size_t>(w) * 3;
    }
    fine_w = static_cast<int>(w * wide), fine_h = static_cast<int>(h * tall);
    recorder.wanted = hardware && video().hardware;
    sh2_side = recorder.wanted && edges && video().widescreen == SV_WIDESCREEN_ENHANCED_GAMEPLAY
                   ? sv_host_plan_side(host, fine_w, fine_h, side)
                   : 0;
    if (painter && recorder.wanted && Hardware::draws(*painter->scene, painter->drawing.get())) {
      if (sv_host_keep_picture(host, rgb.data(), fine_w, fine_h, fine_w * 3) != 0)
        return false;
      std::swap(staged, painter->scene);
      staged_drawing = std::move(painter->drawing);
      if (rate()) {
        waiting = true;
        return true;
      }
      still();
      hardware.next(staged, std::move(staged_drawing), false);
      if (draw(65536))
        return true;
    }
    still();
    fine = false;
    return sv_host_present(host, rgb.data(), fine_w, fine_h, fine_w * 3) == 0;
  }

  // What stopped, on a screen the player can read, instead of a window that disappears.
  void stopped(const std::string &unit) {
    sv_host_stop_screen(host, "The game stopped",
                        ("It reached something Segarecomp does not support yet (" + unit +
                         "). Your save was kept. The run log has the details.")
                            .c_str());
  }
};
