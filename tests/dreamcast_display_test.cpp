// The Dreamcast's side of the shared in-game viewer, with real SDL key events and a virtual gamepad on the dummy drivers.
#include "display.hpp"

#include <cstdio>
#include <optional>

#include "dreamcast_picture.hpp"

static int failures = 0;
#define CHECK(x, text)                                                                                                  \
  do {                                                                                                                 \
    if (!(x)) std::printf("line %d: FAIL: %s\n", __LINE__, text), ++failures;                                           \
  } while (0)

static std::optional<Display> first;
static Display &display = first.emplace();

static void key(SDL_Scancode code, bool down) {
  SDL_Event e{};
  e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  e.key.scancode = code;
  e.key.down = down;
  SDL_PushEvent(&e);
}
static unsigned pressed(unsigned port) { return dc_pads[port].buttons; }
static int leave(void *steps, SvHost *, int) { return ++*static_cast<int *>(steps) > 3; }

// The screenshot the player would get must be what the machine shows.
static bool saved(Display &of = display) {
  static std::uint32_t dots[DC_MAX_WIDTH * DC_MAX_HEIGHT];
  unsigned w = 0, h = 0;
  char path[600] = "";
  if (!dc_picture(dots, std::size(dots), &w, &h) || sv_host_screenshot(of.viewer(), path, sizeof path) != 0) return false;
#if SDL_VERSION_ATLEAST(3, 4, 0)
  SDL_Surface *shot = SDL_LoadPNG(path);
#else
  SDL_Surface *shot = SDL_LoadBMP(path);
#endif
  std::remove(path);
  bool same = shot && shot->w == static_cast<int>(w) && shot->h == static_cast<int>(h);
  unsigned colours = 0;
  for (unsigned y = 0; y < h && same; y += 7)
    for (unsigned x = 0; x < w && same; x += 7) {
      std::uint8_t c[4] = {};
      const std::uint32_t dot = dots[y * w + x];
      same = SDL_ReadSurfacePixel(shot, static_cast<int>(x), static_cast<int>(y), &c[0], &c[1], &c[2], &c[3]) && (static_cast<std::uint32_t>(c[0]) << 16 | static_cast<std::uint32_t>(c[1]) << 8 | c[2]) == (dot & 0xffffffU);
      colours += dot != dots[0];
    }
  SDL_DestroySurface(shot);
  return same && colours > 1000;
}

int main() {
  SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_AUDIO_DRIVER", "dummy", 1);
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_SETTINGS", "dreamcast_display_test.cfg", 1);
  std::remove("dreamcast_display_test.cfg");
  CHECK(picture::start(), "the machine starts");
  CHECK(display.start(nullptr), "the shared host opens");
  if (!display.viewer()) return 1;
  CHECK(display.poll(false) && dc_pads[0].connected && !dc_pads[1].connected, "one pad is plugged in");

  // Every keyboard default reaches its button.
  const struct { SDL_Scancode code; unsigned bit; } keys[] = {
      {SDL_SCANCODE_UP, DC_UP}, {SDL_SCANCODE_DOWN, DC_DOWN}, {SDL_SCANCODE_LEFT, DC_LEFT}, {SDL_SCANCODE_RIGHT, DC_RIGHT},
      {SDL_SCANCODE_Z, DC_A},   {SDL_SCANCODE_X, DC_B},       {SDL_SCANCODE_A, DC_X},       {SDL_SCANCODE_S, DC_Y},         {SDL_SCANCODE_RETURN, DC_START}};
  const auto fields = [](unsigned n) { while (n--) SDL_UpdateJoysticks(), display.poll(false); };
  for (const auto &k : keys) {
    key(k.code, true);
    CHECK(display.poll(false) && pressed(0) == k.bit && dc_pads[0].x == 128 && dc_pads[0].y == 128, "a key drives exactly its button");
    key(k.code, false);
    fields(Display::HOLD);
    CHECK(!pressed(0), "and releases it");
  }
  key(SDL_SCANCODE_Q, true);
  CHECK(display.poll(false) && dc_pads[0].left == 255 && !dc_pads[0].right && !pressed(0), "a key pulls a trigger");
  key(SDL_SCANCODE_Q, false);

  // A tap that begins and ends between two fields is still a press of HOLD fields.
  fields(Display::HOLD);
  key(SDL_SCANCODE_RETURN, true), key(SDL_SCANCODE_RETURN, false);
  unsigned held = 0;
  while (display.poll(false) && pressed(0) == DC_START && held < 99) ++held;
  CHECK(held == Display::HOLD, "a tap shorter than a field is held long enough to be read");
  // A replay ignores the player, and the second pad appears with its first press.
  key(SDL_SCANCODE_Z, true);
  CHECK(display.poll(true) && !pressed(0), "a replay is not disturbed");
  key(SDL_SCANCODE_Z, false);
  key(SDL_SCANCODE_U, true);
  display.poll(false);
  CHECK(dc_pads[1].connected && pressed(1) == DC_A, "player 2 plugs in with a press");
  key(SDL_SCANCODE_U, false);

  // A gamepad.
  SDL_VirtualJoystickDesc desc;
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_GAMEPAD, desc.naxes = SDL_GAMEPAD_AXIS_COUNT, desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  SDL_Joystick *stick = SDL_OpenJoystick(SDL_AttachVirtualJoystick(&desc));
  CHECK(stick != nullptr, "the virtual gamepad opens");
  for (const int axis : {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER}) SDL_SetJoystickVirtualAxis(stick, axis, SDL_JOYSTICK_AXIS_MIN);
  const auto settle = [&] { fields(Display::HOLD + 2); };
  settle();
  const struct { int button; unsigned bit; } buttons[] = {
      {SDL_GAMEPAD_BUTTON_SOUTH, DC_A}, {SDL_GAMEPAD_BUTTON_EAST, DC_B},      {SDL_GAMEPAD_BUTTON_WEST, DC_X},
      {SDL_GAMEPAD_BUTTON_NORTH, DC_Y}, {SDL_GAMEPAD_BUTTON_START, DC_START}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, DC_LEFT}};
  for (const auto &b : buttons) {
    SDL_SetJoystickVirtualButton(stick, b.button, true), settle();
    CHECK(pressed(0) == b.bit, "a gamepad button drives exactly its button");
    SDL_SetJoystickVirtualButton(stick, b.button, false), settle();
  }
  for (int side = 0; side < 2; ++side) {
    const int axis = side ? SDL_GAMEPAD_AXIS_RIGHT_TRIGGER : SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
    SDL_SetJoystickVirtualAxis(stick, axis, SDL_JOYSTICK_AXIS_MAX), settle();
    CHECK(!pressed(0) && (side ? dc_pads[0].right : dc_pads[0].left) == 255 && !(side ? dc_pads[0].left : dc_pads[0].right), "a trigger is that trigger");
    SDL_SetJoystickVirtualAxis(stick, axis, SDL_JOYSTICK_AXIS_MIN), settle();
  }
  SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTX, 32767), SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTY, -20000), settle();
  CHECK(!pressed(0) && dc_pads[0].x == 255 && dc_pads[0].y == 49, "the stick is the stick, and not the D-pad");
  SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTX, 0), SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTY, 0), settle();
  CHECK(dc_pads[0].x == 128 && dc_pads[0].y == 128, "and rests in the middle");

  // The gamepad's Back button opens the shared pause menu; the game waits.
  int steps = 0;
  sv_host_set_loop_hook(display.viewer(), leave, &steps);
  SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_BACK, true), display.poll(false);
  SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_BACK, false), settle();
  CHECK(steps > 3, "a tap of Back opens the pause menu");
  sv_host_set_loop_hook(display.viewer(), nullptr, nullptr);
  CHECK(!display.reset(), "nobody asked for a reset");

  // Pictures: none yet, then what the machine shows; also one that the threads draw.
  CHECK(display.present(), "a display that is off is black");
  for (int k = 0; k < 4; ++k) {
    picture::everything(static_cast<float>(8 * k));
    CHECK(display.present() && saved(), "a picture is shown, and can be saved");
  }
  {
    static std::uint32_t threads[640 * 480], alone[640 * 480];
    unsigned w = 0, h = 0;
    dc_picture(threads, std::size(threads), &w, &h);
    const auto work = std::exchange(dc_work, nullptr);
    picture::everything(24);
    CHECK(dc_picture(alone, std::size(alone), &w, &h) && !std::memcmp(threads, alone, sizeof alone), "threads draw what one draws");
    dc_work = work;
  }

  // Sound goes to the shared host, and a field takes its time.
  {
    static const std::int16_t field[735][2] = {{1000, -1000}};
    display.restarted();
    const std::uint64_t begin = SDL_GetTicksNS();
    for (unsigned i = 0; i < 12; ++i) display.sound(field, 735), display.pace(DC_CLOCK / 60);
    CHECK(display.sounding(), "sound is playing");
    CHECK(SDL_GetTicksNS() - begin > 170 * SDL_NS_PER_MS, "eleven fields are not hurried");
  }
  SDL_CloseJoystick(stick);
  first.reset();

  // The hardware renderer, where there is a graphics processor. A screenshot stays the console's own picture.
  SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "offscreen", 1);  // the dummy driver has no graphics processor
  for (const bool smooth : {false, true}) {
    if (std::FILE *f = std::fopen("dreamcast_display_test.cfg", "w")) std::fputs(smooth ? "video.hardware=1\nvideo.resolution=2\nvideo.fps_target=120\n" : "video.hardware=1\n", f), std::fclose(f);
    Display other;
    CHECK(other.start(nullptr), "the shared host opens again");
    if (!other.viewer() || !sv_host_gpu(other.viewer())) {
      std::printf("no graphics processor: the hardware renderer is not tried\n");
      break;
    }
    CHECK(sv_host_settings(other.viewer())->video.hardware == 1, "the player chose it");
    for (int k = 0; k < 6; ++k) {
      picture::everything(static_cast<float>(8 * k));
      CHECK(other.present(), "the hardware renderer shows a picture");
      other.pace(DC_CLOCK / 60);
    }
    CHECK(saved(other), "a screenshot is the console's picture");
  }
  std::printf(failures ? "%d failed\n" : "dreamcast display: ok\n", failures);
  return failures != 0;
}
