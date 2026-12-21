#pragma once
#include <SDL3/SDL.h>
#include <vector>

// Presentation consumes the same completed field as the digest. The Saturn
// stores red in the low five bits, hence the host XBGR1555 format.
class Display {
  SDL_AudioStream *audio = nullptr;
  SDL_Window *window = nullptr;
  SDL_Renderer *renderer = nullptr;
  SDL_Texture *texture = nullptr;
  SDL_Gamepad *pad = nullptr;
  uint64_t next = 0;

public:
  Display() = default;
  Display(const Display &) = delete;
  Display &operator=(const Display &) = delete;
  ~Display() {
    if (audio)
      SDL_DestroyAudioStream(audio);
    if (pad)
      SDL_CloseGamepad(pad);
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
  }

  bool start() {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD) ||
        !SDL_CreateWindowAndRenderer("Saturn", SAT_WIDTH * 2, SAT_HEIGHT * 2, SDL_WINDOW_RESIZABLE, &window,
                                     &renderer))
      return false;
    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XBGR1555, SDL_TEXTUREACCESS_STREAMING,
                                704, 512);
    return texture && SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_NEAREST);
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

  bool poll(sat_machine &machine, bool replay) {
    SDL_Event event;
    while (SDL_PollEvent(&event))
      if (event.type == SDL_EVENT_QUIT)
        return false;
    if (!replay) {
      // SMPC wire order. Keyboard: arrows, Return, A S D for A B C, Q W E for X Y Z, 1 and 3 for L and R.
      constexpr struct {
        uint16_t bit;
        SDL_Scancode key;
        SDL_GamepadButton button;
      } map[] = {{0x0400, SDL_SCANCODE_A, SDL_GAMEPAD_BUTTON_SOUTH},
                 {0x0100, SDL_SCANCODE_S, SDL_GAMEPAD_BUTTON_EAST},
                 {0x0200, SDL_SCANCODE_D, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
                 {0x0040, SDL_SCANCODE_Q, SDL_GAMEPAD_BUTTON_WEST},
                 {0x0020, SDL_SCANCODE_W, SDL_GAMEPAD_BUTTON_NORTH},
                 {0x0010, SDL_SCANCODE_E, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER},
                 {0x0800, SDL_SCANCODE_RETURN, SDL_GAMEPAD_BUTTON_START},
                 {0x1000, SDL_SCANCODE_UP, SDL_GAMEPAD_BUTTON_DPAD_UP},
                 {0x2000, SDL_SCANCODE_DOWN, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
                 {0x4000, SDL_SCANCODE_LEFT, SDL_GAMEPAD_BUTTON_DPAD_LEFT},
                 {0x8000, SDL_SCANCODE_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT}};
      if (pad && !SDL_GamepadConnected(pad)) {
        SDL_CloseGamepad(pad);
        pad = nullptr;
      }
      if (int count = 0; !pad && SDL_HasGamepad())
        if (SDL_JoystickID *ids = SDL_GetGamepads(&count)) {
          pad = count ? SDL_OpenGamepad(ids[0]) : nullptr;
          SDL_free(ids);
        }
      const bool *keys = SDL_GetKeyboardState(nullptr);
      uint16_t pressed = 0;
      for (const auto &m : map)
        if (keys[m.key] || (pad && SDL_GetGamepadButton(pad, m.button)))
          pressed = static_cast<uint16_t>(pressed | m.bit);
      if (keys[SDL_SCANCODE_1] || (pad && SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16000))
        pressed |= 0x0008;
      if (keys[SDL_SCANCODE_3] || (pad && SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 16000))
        pressed |= 0x0080;
      sat_pad(&machine, 0, 1, pressed);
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

  bool present(const sat_video &v) {
    SDL_FRect bounds{0, 0, static_cast<float>(v.width), static_cast<float>(v.output_height)};
    return SDL_UpdateTexture(texture, nullptr, v.frame, sizeof v.frame[0]) &&
           SDL_RenderTexture(renderer, texture, &bounds, nullptr) && SDL_RenderPresent(renderer);
  }
};
