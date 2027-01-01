/* ADR 0421: the six-button pad through the real SDL3 Genesis viewer adapter: keyboard keys and gamepad buttons reach the console as X, Y, Z and Mode, and the pad in each port follows the
 * game's header, the Controls choice and SEGARECOMP_GENESIS_PADS. Dummy video driver, synthetic cartridge header, no ROM. Strict C11. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runtime.h"
#include "sv_host.h"
#include "viewer_sdl3.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

static uint8_t rom[0x200];
static GenesisOwnedCartridgeRegion region;

static GenesisSdl3Viewer *viewer;
static GenesisViewerHost host;

static int open_viewer(const char *pads) {
  if (pads != NULL) SDL_setenv_unsafe("SEGARECOMP_GENESIS_PADS", pads, 1); else SDL_unsetenv_unsafe("SEGARECOMP_GENESIS_PADS");
  viewer = genesis_sdl3_viewer_open("pad test", 2);
  if (viewer == NULL) return -1;
  genesis_sdl3_viewer_host(viewer, &host);
  return 0;
}
static void key(SDL_Scancode sc, int down) {
  SDL_Event e;
  SDL_zero(e);
  e.type = (Uint32)(down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP);
  e.common.timestamp = SDL_GetTicksNS();
  e.key.scancode = sc;
  e.key.down = down != 0;
  SDL_PushEvent(&e);
}
static uint16_t held(int port) {
  CHECK(host.window_closed(host.ctx) == 0, "the window stays open");
  return port == 0 ? host.pad1(host.ctx) : host.pad2(host.ctx);
}
static void expect_types(GenesisRuntime *rt, GenesisPadType one, GenesisPadType two, const char *what) {
  GenesisPadType t[2] = {GENESIS_PAD_THREE_BUTTON, GENESIS_PAD_THREE_BUTTON};
  host.pad_types(host.ctx, rt, t);
  CHECK(t[0] == one && t[1] == two, what);
}
static void choose(int one, int two) {
  SvHost *h = genesis_sdl3_viewer_sv_host(viewer);
  SvSettings s = *sv_host_settings(h);
  s.pad_type[0] = one;
  s.pad_type[1] = two;
  sv_host_apply_settings(h, &s);
}

int main(void) {
  GenesisRuntime *rt = (GenesisRuntime *)calloc(1, sizeof *rt);
  const GenesisPadType T = GENESIS_PAD_THREE_BUTTON, S = GENESIS_PAD_SIX_BUTTON;
  if (rt == NULL) return 1;
  SDL_setenv_unsafe("SDL_VIDEODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_AUDIODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_RENDER_DRIVER", "software", 1);
  SDL_setenv_unsafe("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1", 1);
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_SETTINGS", "genesis_viewer_pad_sdl_test.cfg", 1);   /* never the user's own settings */
  (void)remove("genesis_viewer_pad_sdl_test.cfg");
  SDL_unsetenv_unsafe("SEGARECOMP_VIEWER_PAD_SCRIPT");
  memset(rom + 0x190, ' ', 16);
  rom[0x190] = 'J'; rom[0x191] = '6';
  region.begin = 0U; region.end = sizeof rom; region.data = rom; region.length = sizeof rom;
  rt->owned_regions = &region;
  rt->owned_region_count = 1U;

  if (open_viewer(NULL) != 0) { printf("FAIL: the viewer opens\n"); return 1; }
  /* keyboard: X Y Z above A B C, Mode on Q; Player 2 has its own four */
  {
    static const struct { SDL_Scancode sc; uint16_t want; int port; } k[] = {
        {SDL_SCANCODE_A, GENESIS_PAD_X, 0}, {SDL_SCANCODE_S, GENESIS_PAD_Y, 0}, {SDL_SCANCODE_D, GENESIS_PAD_Z, 0}, {SDL_SCANCODE_Q, GENESIS_PAD_MODE, 0}, {SDL_SCANCODE_Z, GENESIS_PAD_A, 0},
        {SDL_SCANCODE_Y, GENESIS_PAD_X, 1}, {SDL_SCANCODE_G, GENESIS_PAD_Y, 1}, {SDL_SCANCODE_H, GENESIS_PAD_Z, 1}, {SDL_SCANCODE_T, GENESIS_PAD_MODE, 1}};
    size_t i;
    for (i = 0; i < sizeof k / sizeof k[0]; ++i) {
      key(k[i].sc, 1);
      CHECK(held(k[i].port) == k[i].want, SDL_GetScancodeName(k[i].sc));
      key(k[i].sc, 0);
      (void)held(0);
      CHECK(held(k[i].port) == 0U, "released again");
    }
  }
  /* gamepad: shoulders X and Z, the top face button Y, left trigger Mode */
  {
    SDL_VirtualJoystickDesc desc;
    SDL_JoystickID id;
    SDL_Joystick *joy;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = "Fictional Six Pad";
    id = SDL_AttachVirtualJoystick(&desc);
    joy = id != 0 ? SDL_OpenJoystick(id) : NULL;
    CHECK(joy != NULL, "virtual gamepad");
    if (joy != NULL) {
      static const struct { int button; uint16_t want; } b[] = {{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, GENESIS_PAD_X}, {SDL_GAMEPAD_BUTTON_NORTH, GENESIS_PAD_Y}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, GENESIS_PAD_Z}, {SDL_GAMEPAD_BUTTON_SOUTH, GENESIS_PAD_A}};
      size_t i;
      (void)SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
      (void)SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
      (void)held(0);
      (void)held(0);
      for (i = 0; i < sizeof b / sizeof b[0]; ++i) {
        (void)SDL_SetJoystickVirtualButton(joy, b[i].button, true);
        CHECK(held(0) == b[i].want, "a gamepad button");
        (void)SDL_SetJoystickVirtualButton(joy, b[i].button, false);
        (void)held(0);
      }
      (void)SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MAX);
      CHECK(held(0) == GENESIS_PAD_MODE, "the left trigger is Mode");
      (void)SDL_SetJoystickVirtualAxis(joy, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, SDL_JOYSTICK_AXIS_MIN);
      (void)held(0);
      CHECK(held(0) == 0U, "and releases");
      SDL_CloseJoystick(joy);
      (void)SDL_DetachVirtualJoystick(id);
    }
  }
  /* which pad: Automatic reads the header; a choice wins over it, per port and at once */
  expect_types(rt, S, S, "a game whose header names a six-button pad gets one");
  choose(SV_PAD_TYPE_THREE, SV_PAD_TYPE_SIX);
  expect_types(rt, T, S, "the player's choice wins, port by port");
  choose(SV_PAD_TYPE_AUTO, SV_PAD_TYPE_AUTO);
  expect_types(rt, S, S, "and back to Automatic");
  genesis_sdl3_viewer_close(viewer);

  rom[0x191] = ' ';
  if (open_viewer(NULL) != 0) return 1;
  expect_types(rt, T, T, "a game that does not name it gets the three-button pad");
  choose(SV_PAD_TYPE_SIX, SV_PAD_TYPE_AUTO);
  expect_types(rt, S, T, "unless the player says otherwise");
  genesis_sdl3_viewer_close(viewer);

  if (open_viewer("3,6") != 0) return 1;
  choose(SV_PAD_TYPE_SIX, SV_PAD_TYPE_AUTO);
  expect_types(rt, T, S, "SEGARECOMP_GENESIS_PADS decides over both");
  genesis_sdl3_viewer_close(viewer);

  /* the choice belongs to the game: kept for it, unknown to another, and not in the settings every game shares */
  {
    static const char one[] = "1111111111111111111111111111111111111111111111111111111111111111", two[] = "2222222222222222222222222222222222222222222222222222222222222222";
    char text[16384];
    size_t n = 0U;
    FILE *f;
    (void)remove("viewer-widescreen/genesis-1111111111111111111111111111111111111111111111111111111111111111.cfg");
    (void)remove("genesis_viewer_pad_sdl_test.cfg");   /* the viewers above had no game identity, so their choice went here */
    SDL_setenv_unsafe("SEGARECOMP_ROM_SHA256", one, 1);
    if (open_viewer(NULL) != 0) return 1;
    choose(SV_PAD_TYPE_SIX, SV_PAD_TYPE_THREE);
    genesis_sdl3_viewer_close(viewer);
    if (open_viewer(NULL) != 0) return 1;
    expect_types(rt, S, T, "the next session of the game has the chosen pads");
    genesis_sdl3_viewer_close(viewer);
    SDL_setenv_unsafe("SEGARECOMP_ROM_SHA256", two, 1);
    if (open_viewer(NULL) != 0) return 1;
    expect_types(rt, T, T, "another game is still Automatic");
    genesis_sdl3_viewer_close(viewer);
    SDL_unsetenv_unsafe("SEGARECOMP_ROM_SHA256");
    f = fopen("genesis_viewer_pad_sdl_test.cfg", "rb");
    if (f != NULL) { n = fread(text, 1, sizeof text - 1U, f); fclose(f); }
    text[n] = 0;
    CHECK(n > 0U && strstr(text, "pad_type") == NULL, "the shared settings do not name it");
  }

  /* the automation script: lower-case x y z m are buttons, the old upper-case commands are not */
  {
    static const struct { const char *text; uint16_t pad; int quit; } s[] = {
        {"0 xm\n", GENESIS_PAD_X | GENESIS_PAD_MODE, 0}, {"0 yzA\n", GENESIS_PAD_Y | GENESIS_PAD_Z | GENESIS_PAD_A, 0}, {"0 xQ\n", GENESIS_PAD_X, 1}, {"0 M\n", 0U, 0}};
    size_t i;
    SDL_setenv_unsafe("SEGARECOMP_VIEWER_PAD_SCRIPT", "genesis_viewer_pad_sdl_test.pad", 1);
    for (i = 0; i < sizeof s / sizeof s[0]; ++i) {
      FILE *f = fopen("genesis_viewer_pad_sdl_test.pad", "w");
      int quit;
      if (f != NULL) { fputs(s[i].text, f); fclose(f); }
      if (open_viewer(NULL) != 0) return 1;
      quit = host.window_closed(host.ctx) != 0;
      CHECK(host.pad1(host.ctx) == s[i].pad && quit == s[i].quit, s[i].text);
      genesis_sdl3_viewer_close(viewer);
    }
    (void)remove("genesis_viewer_pad_sdl_test.pad");
  }
  (void)remove("genesis_viewer_pad_sdl_test.cfg");
  free(rt);
  if (failures != 0) { printf("%d failure(s)\n", failures); return 1; }
  printf("genesis_viewer_pad_sdl_test: ok\n");
  return 0;
}
