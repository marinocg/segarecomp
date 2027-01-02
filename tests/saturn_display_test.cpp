// The Saturn side of the shared in-game viewer, with real SDL key events and a virtual gamepad on the dummy drivers.
#include "display.hpp"
#include "states.hpp"
extern "C" {
#include "cd.h"
}
#include <cstdio>

// What a generated program says about its discs: here there are none to read.
extern "C" const char sat_disc_digest[] = "";
extern "C" const char *const sat_more_discs[] = {nullptr};

// No program runs here: only the pad and the picture are used.
extern "C" sh2_stop sh2_run(sh2_state *, uint64_t) { return SH2_MISSING; }
extern "C" sh2_stop sh2_burst(sh2_state *, sh2_span *) { return SH2_MISSING; }

static int failures = 0;
#define CHECK(x, text)                                                                                                  \
  do {                                                                                                                 \
    if (!(x)) {                                                                                                        \
      std::printf("FAIL: %s\n", text);                                                                                 \
      ++failures;                                                                                                      \
    }                                                                                                                  \
  } while (0)

static sat_machine board;
static sat_video video;
static Display display;

static void key(SDL_Scancode code, bool down) {
  SDL_Event e{};
  e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
  e.key.scancode = code;
  e.key.down = down;
  SDL_PushEvent(&e);
}
// Pressed wire bits of a port, as the SMPC will report them.
static unsigned pressed(unsigned port) { return static_cast<uint16_t>(~board.smpc.buttons[port]) & 0xfff8u; }

static int leave(void *steps, SvHost *, int) { return ++*static_cast<int *>(steps) > 3; }

int main() {
  SDL_setenv_unsafe("SDL_VIDEO_DRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_AUDIO_DRIVER", "dummy", 1);
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_SETTINGS", "saturn_display_test.cfg", 1);
  std::remove("saturn_display_test.cfg");
  CHECK(display.start(), "the shared host opens");
  if (!display.viewer())
    return 1;
  CHECK(display.poll(board, false) && board.smpc.connected[0] && !board.smpc.connected[1], "one pad is plugged in");

  // Every keyboard default reaches its Saturn button.
  const struct {
    SDL_Scancode code;
    unsigned bit;
  } keys[] = {{SDL_SCANCODE_UP, 0x1000}, {SDL_SCANCODE_DOWN, 0x2000}, {SDL_SCANCODE_LEFT, 0x4000}, {SDL_SCANCODE_RIGHT, 0x8000},
              {SDL_SCANCODE_Z, 0x0400},  {SDL_SCANCODE_X, 0x0100},    {SDL_SCANCODE_C, 0x0200},    {SDL_SCANCODE_RETURN, 0x0800},
              {SDL_SCANCODE_A, 0x0040},  {SDL_SCANCODE_S, 0x0020},    {SDL_SCANCODE_D, 0x0010},    {SDL_SCANCODE_Q, 0x0008},
              {SDL_SCANCODE_W, 0x0080}};
  for (const auto &k : keys) {
    key(k.code, true);
    CHECK(display.poll(board, false) && pressed(0) == k.bit, "a key drives exactly its button");
    key(k.code, false);
    for (unsigned i = 0; i < Display::HOLD; ++i)
      display.poll(board, false);
    CHECK(!pressed(0), "and releases it");
  }

  // A tap that begins and ends between two fields is still a press of HOLD fields.
  key(SDL_SCANCODE_RETURN, true);
  key(SDL_SCANCODE_RETURN, false);
  unsigned fields = 0;
  while (display.poll(board, false) && pressed(0) == 0x0800 && fields < 99)
    ++fields;
  CHECK(fields == Display::HOLD, "a tap shorter than a field is held long enough to be read");
  // A replay ignores the player, and the second pad appears with its first press.
  key(SDL_SCANCODE_Z, true);
  CHECK(display.poll(board, true) && !pressed(0), "a replay is not disturbed");
  key(SDL_SCANCODE_Z, false);
  key(SDL_SCANCODE_U, true);
  display.poll(board, false);
  CHECK(board.smpc.connected[1] && pressed(1) == 0x0400, "player 2 plugs in with a press");
  key(SDL_SCANCODE_U, false);

  // A gamepad: face buttons, shoulders, and the analog triggers as L and R.
  SDL_VirtualJoystickDesc desc;
  SDL_INIT_INTERFACE(&desc);
  desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
  desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
  desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
  const SDL_JoystickID id = SDL_AttachVirtualJoystick(&desc);
  SDL_Joystick *stick = SDL_OpenJoystick(id);
  CHECK(stick != nullptr, "the virtual gamepad opens");
  SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
  SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
  const auto settle = [&] {
    for (unsigned i = 0; i < Display::HOLD + 2; ++i)
      SDL_UpdateJoysticks(), display.poll(board, false);
  };
  settle();
  const struct {
    int button;
    unsigned bit;
  } buttons[] = {{SDL_GAMEPAD_BUTTON_SOUTH, 0x0400}, {SDL_GAMEPAD_BUTTON_EAST, 0x0100},          {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x0200},
                 {SDL_GAMEPAD_BUTTON_WEST, 0x0040},  {SDL_GAMEPAD_BUTTON_NORTH, 0x0020},         {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x0010},
                 {SDL_GAMEPAD_BUTTON_START, 0x0800}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x4000}};
  for (const auto &b : buttons) {
    SDL_SetJoystickVirtualButton(stick, b.button, true);
    settle();
    CHECK(pressed(0) == b.bit, "a gamepad button drives exactly its Saturn button");
    SDL_SetJoystickVirtualButton(stick, b.button, false);
    settle();
  }
  for (int side = 0; side < 2; ++side) {
    const int axis = side ? SDL_GAMEPAD_AXIS_RIGHT_TRIGGER : SDL_GAMEPAD_AXIS_LEFT_TRIGGER;
    SDL_SetJoystickVirtualAxis(stick, axis, SDL_JOYSTICK_AXIS_MAX);
    settle();
    CHECK(pressed(0) == (side ? 0x0080u : 0x0008u), "an analog trigger is L or R");
    SDL_SetJoystickVirtualAxis(stick, axis, SDL_JOYSTICK_AXIS_MIN);
    settle();
    CHECK(!pressed(0), "and releases it");
  }

  // The stick is the D-pad, or the 3D Control Pad's stick for a title that reads one.
  const auto &sent = board.smpc.peripheral[0][0];
  const auto lean = [&](int x, int y) {
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTX, static_cast<Sint16>(x));
    SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_LEFTY, static_cast<Sint16>(y));
    settle();
  };
  lean(32767, 0);
  CHECK(pressed(0) == 0x8000 && !sent[0], "the stick is the D-pad");
  lean(0, 0);
  display.allow_analog(true);
  settle();
  CHECK(!sent[0], "a stick at rest leaves the plain pad");
  lean(32767, -20000);
  CHECK(!pressed(0) && sent[0] == 0x16 && sent[3] == 255 && sent[4] == 49 && !sent[5], "a moved one is the analog pad's");
  SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_SOUTH, true);
  SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
  lean(0, 0);
  CHECK(sent[0] == 0x16 && sent[1] == 0xfb && sent[2] == 0x7f && sent[3] == 128 && sent[4] == 128 && sent[5] == 255 && !sent[6],
        "with its buttons and triggers, also at rest");
  SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_SOUTH, false);
  SDL_SetJoystickVirtualAxis(stick, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
  SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
  settle();
  CHECK(pressed(0) == 0x4000 && !sent[0], "a direction button is the plain pad again");
  SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_DPAD_LEFT, false);
  display.allow_analog(false);
  settle();

  // The gamepad's Back button opens the shared pause menu; the game waits.
  int steps = 0;
  sv_host_set_loop_hook(display.viewer(), leave, &steps);
  SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_BACK, true);
  display.poll(board, false);
  CHECK(steps == 0, "Back waits to be let go: held, it rewinds");
  SDL_SetJoystickVirtualButton(stick, SDL_GAMEPAD_BUTTON_BACK, false);
  settle();
  CHECK(steps > 3, "a tap of Back opens the pause menu");
  sv_host_set_loop_hook(display.viewer(), nullptr, nullptr);

  // Every display mode keeps the shape of the picture and its colours.
  const unsigned modes[][4] = {{320, 224, 320, 224}, {352, 240, 352, 240}, {704, 224, 704, 448}, {352, 448, 704, 448}, {640, 480, 640, 480}};
  for (const auto &mode : modes) {
    video.width = mode[0];
    video.output_height = mode[1];
    video.frame[0][0] = 0xf8;
    video.frame[mode[1] - 1][mode[0] - 1] = 0xf80000;
    CHECK(display.present(video), "a frame is presented");
    char path[600] = "";
    CHECK(sv_host_screenshot(display.viewer(), path, sizeof path) == 0, "and can be saved");
#if SDL_VERSION_ATLEAST(3, 4, 0)
    SDL_Surface *shot = SDL_LoadPNG(path);
#else
    SDL_Surface *shot = SDL_LoadBMP(path);
#endif
    uint8_t c[2][4] = {};
    CHECK(shot && shot->w == static_cast<int>(mode[2]) && shot->h == static_cast<int>(mode[3]) &&
              SDL_ReadSurfacePixel(shot, 0, 0, &c[0][0], &c[0][1], &c[0][2], &c[0][3]) &&
              SDL_ReadSurfacePixel(shot, shot->w - 1, shot->h - 1, &c[1][0], &c[1][1], &c[1][2], &c[1][3]) &&
              c[0][0] == 255 && !c[0][1] && !c[0][2] && !c[1][0] && c[1][2] == 255,
          "with the right size and colours");
    SDL_DestroySurface(shot);
    std::remove(path);
    video.frame[mode[1] - 1][mode[0] - 1] = 0;
  }

  // Fields drawn on the second thread are the ones a direct drawing gives, one field later.
  {
    Painter painter;
    static sat_video direct;
    sat_video_init(&video, 0);
    sat_video_init(&direct, 0);
    video.defer = 1;
    for (unsigned field = 0; field < 50; ++field) {
      const auto &before = painter.last();
      CHECK(!field || !std::memcmp(before.frame, direct.frame, sizeof before.frame[0] * 224), "the last field is finished");
      for (sat_video *v : {&video, &direct}) {
        v->reg[0] = 0x80;
        v->reg[0xae] = 0;
        v->v2[0] = static_cast<uint8_t>(field & 127);
        v->v2[1] = static_cast<uint8_t>(field * 7);
        for (v->line = 0; v->line < 224; ++v->line)
          sat_video_scan(v);
      }
      painter.next(video);
    }
    video.defer = 0;
  }

  // Sound goes to the shared host, and a field takes its time.
  {
    static const int16_t field[735][2] = {{1000, -1000}};
    const uint64_t begin = SDL_GetTicksNS();
    for (unsigned i = 0; i < 12; ++i) {
      display.sound(field, 735);
      display.pace(SAT_HZ / 60);
    }
    const uint64_t spent = SDL_GetTicksNS() - begin;
    CHECK(display.sounding(), "sound is playing");
    CHECK(spent > 170 * SDL_NS_PER_MS, "eleven fields are not hurried");
  }
  // Save slots and rewind through the shared menus' own entry points, beside the backup RAM file.
  {
    static const uint8_t disc[2048 * 20] = {};
    static sat_cd cd;
    sat_cd_power(&cd);
    cd.disc = disc;
    cd.sectors = 20;
    board.cd = &cd;
    board.video = &video;
    board.smpc.hz = SAT_HZ;
    board.chip[1].id = 1;
    sat_video_init(&video, 0);
    Painter painter;
    painter.next(video);
    const std::array<uint8_t, 32> program{5};
    Discs discs; // none in the drive
    const std::filesystem::path folder = "saturn_display_states";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    {
      States states;
      states.start(board, discs, program, painter, display, (folder / "backup.sav").string(), false);
      board.now = SAT_HZ;
      board.high[100] = 11;
      CHECK(sv_host_quick_save(display.viewer()) == 0, "a state is saved");
      CHECK(std::filesystem::exists(folder / "states" / "quick.sgstate"), "beside the backup RAM");
      for (unsigned second = 2; second < 12; ++second) {
        board.now = uint64_t{SAT_HZ} * second;
        board.high[100] = static_cast<uint8_t>(second);
        states.field();
      }
      CHECK(states.stats().history_entries == 10, "one moment a second");
      CHECK(sv_host_quick_load(display.viewer()) == 0 && board.high[100] == 11 && board.now == SAT_HZ,
            "the state is loaded");
    }
    {
      States replay;
      replay.start(board, discs, program, painter, display, (folder / "backup.sav").string(), true);
      std::filesystem::remove(folder / "states" / "quick.sgstate");
      sv_host_quick_save(display.viewer());
      CHECK(!std::filesystem::exists(folder / "states" / "quick.sgstate"), "a replay has no states");
    }
    std::filesystem::remove_all(folder);
    board.cd = nullptr;
    board.video = nullptr;
  }
  SDL_CloseJoystick(stick);
  std::printf(failures ? "%d failed\n" : "saturn display: ok\n", failures);
  return failures != 0;
}
