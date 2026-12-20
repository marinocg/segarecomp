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

public:
  Display() = default;
  Display(const Display &) = delete;
  Display &operator=(const Display &) = delete;
  ~Display() {
    if (audio)
      SDL_DestroyAudioStream(audio);
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
  }

  bool start() {
    if (!SDL_Init(SDL_INIT_VIDEO) ||
        !SDL_CreateWindowAndRenderer("Saturn", SAT_WIDTH * 2, SAT_HEIGHT * 2, 0, &window,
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
      const bool *keys = SDL_GetKeyboardState(nullptr);
      uint16_t pressed = 0;
      constexpr SDL_Scancode codes[] = {SDL_SCANCODE_B,      SDL_SCANCODE_C,    SDL_SCANCODE_A,
                                        SDL_SCANCODE_RETURN, SDL_SCANCODE_UP,   SDL_SCANCODE_DOWN,
                                        SDL_SCANCODE_LEFT,   SDL_SCANCODE_RIGHT};
      for (unsigned i = 0; i < 8; ++i)
        if (keys[codes[i]])
          pressed |= static_cast<uint16_t>(0x100u << i);
      sat_pad(&machine, 0, 1, pressed);
    }
    return true;
  }

  bool present(const sat_video &v) {
    SDL_FRect bounds{0, 0, static_cast<float>(v.width), static_cast<float>(v.output_height)};
    return SDL_UpdateTexture(texture, nullptr, v.frame, sizeof v.frame[0]) &&
           SDL_RenderTexture(renderer, texture, &bounds, nullptr) && SDL_RenderPresent(renderer);
  }
};
