/* ADR 0428: the connection to the other player, over the game's picture (dummy video driver, software renderer): nothing without an online game or when switched off, a small line top right by
 * default, every figure on request, the same words from the same figures, and a setting that is written only when it is not the default. With a directory as argument it also writes the pictures
 * for a person to look at. Strict C11. */
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sv_host.h"
#include "../src/sv_internal.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

enum { W = 320, H = 224 };
static SvNetplayInfo g_info;
static unsigned g_reads;
static void read_info(void *ctx, SvNetplayInfo *out) { ++g_reads; *out = *(const SvNetplayInfo *)ctx; }

static SvNetplayInfo sample(SvNetplayQuality q, uint32_t ping, uint32_t loss) {
  SvNetplayInfo i;
  unsigned k;
  memset(&i, 0, sizeof i);
  i.running = 1; i.quality = q; i.ping_ms = ping; i.jitter_ms = 9U; i.loss_in = loss; i.loss_out = 4U; i.delay = 1U; i.delay_needed = 3U; i.ahead_q4 = 40U; i.ahead_max = 5U; i.rollbacks_q4 = 35U; i.again_q4 = 100U;
  i.deepest = 6U; i.wait_permille = 2U; i.sent = 60U; i.received = 58U; i.sent_bytes = 5200U; i.received_bytes = 5100U; i.lead_q4 = -8; i.checks = 41U; i.depths = SV_NETPLAY_GRAPH;
  for (k = 0U; k < SV_NETPLAY_GRAPH; ++k) i.depth[k] = (uint8_t)(k % 9U == 0U ? 1U + k % 8U : 0U);
  return i;
}
static SvHost *open_host(const char *settings_file) {
  SvHostConfig cfg;
  memset(&cfg, 0, sizeof cfg);
  cfg.system = SV_SYSTEM_GENESIS; cfg.title = "connection info test"; cfg.picture_w = W; cfg.picture_h = H; cfg.max_w = W; cfg.max_h = 240; cfg.default_scale = 3;
  SDL_setenv_unsafe("SEGARECOMP_VIEWER_SETTINGS", settings_file, 1);
  return sv_host_open(&cfg);
}
typedef struct Box { int n, x0, y0, x1, y1; } Box;
static Box changed(SDL_Surface *a, SDL_Surface *b) {
  Box r = {0, 1 << 20, 1 << 20, -1, -1};
  int x, y;
  for (y = 0; y < a->h; ++y)
    for (x = 0; x < a->w; ++x) {
      Uint8 p[4], q[4];
      SDL_ReadSurfacePixel(a, x, y, &p[0], &p[1], &p[2], &p[3]); SDL_ReadSurfacePixel(b, x, y, &q[0], &q[1], &q[2], &q[3]);
      if (memcmp(p, q, 3) == 0) continue;
      ++r.n;
      if (x < r.x0) r.x0 = x;
      if (x > r.x1) r.x1 = x;
      if (y < r.y0) r.y0 = y;
      if (y > r.y1) r.y1 = y;
    }
  return r;
}
static SDL_Surface *shoot(SvHost *h, const char *toast) { sv_host_toast(h, toast); return sv_host_capture_output(h); }
static void set_mode(SvHost *h, int mode) { SvSettings s = *sv_host_settings(h); s.video.net_info = mode; s.video.show_fps = 0; sv_host_apply_settings(h, &s); }
static int file_has(const char *path, const char *text) {
  static char data[65536];
  FILE *f = fopen(path, "rb");
  size_t n;
  if (f == NULL) return 0;
  n = fread(data, 1U, sizeof data - 1U, f);
  data[n] = '\0';
  fclose(f);
  return strstr(data, text) != NULL;
}

static void words(void) {
  char line[SV_NET_TEXT_WIDTH], lines[SV_NET_TEXT_LINES][SV_NET_TEXT_WIDTH];
  SvNetplayInfo i = sample(SV_NETPLAY_QUALITY_GOOD, 42U, 3U);
  int n, k, seen = 0;
  sv_net_text_simple(&i, line); CHECK(strcmp(line, "42 ms") == 0, "a good line: the ping and nothing else");
  i = sample(SV_NETPLAY_QUALITY_FAIR, 180U, 3U); sv_net_text_simple(&i, line); CHECK(strcmp(line, "180 ms  Slow") == 0, "slow");
  i = sample(SV_NETPLAY_QUALITY_POOR, 420U, 3U); sv_net_text_simple(&i, line); CHECK(strcmp(line, "420 ms  Very slow") == 0, "very slow");
  i = sample(SV_NETPLAY_QUALITY_FAIR, 30U, 120U); sv_net_text_simple(&i, line); CHECK(strcmp(line, "30 ms  Unstable") == 0, "datagrams that are lost");
  i.ping_ms = SV_NETPLAY_UNKNOWN; sv_net_text_simple(&i, line); CHECK(strcmp(line, "Connected") == 0, "nothing measured yet");
  i.silence_ms = 2300U; sv_net_text_simple(&i, line); CHECK(strcmp(line, "No answer") == 0, "the other side is silent");
  n = sv_net_text_advanced(&i, lines); CHECK(strcmp(lines[0], "No answer for 2.3 s") == 0, "for how long");
  i = sample(SV_NETPLAY_QUALITY_GOOD, 42U, 3U);
  n = sv_net_text_advanced(&i, lines);
  CHECK(n > 5 && n <= SV_NET_TEXT_LINES, "every line has its place");
  CHECK(strcmp(lines[1], "Lost 0.3% in, 0.4% out") == 0, "shares are per cent");
  for (k = 0; k < n; ++k) seen += strstr(lines[k], "Delay 1, no guessing from 3") != NULL;
  CHECK(seen == 1, "the delay that would need no guessing");
  memset(&i, 0xFF, sizeof i);   /* the largest figures there are stay inside their lines */
  n = sv_net_text_advanced(&i, lines);
  for (k = 0; k < n; ++k) CHECK(strlen(lines[k]) < SV_NET_TEXT_WIDTH, "a line ends");
}

int main(int argc, char **argv) {
  char dir[512], file[600];
  const char *tmp = SDL_getenv("TMPDIR") ? SDL_getenv("TMPDIR") : (SDL_getenv("TEMP") ? SDL_getenv("TEMP") : "/tmp");
  static uint8_t native[W * H * 3];
  static const int sizes[3][2] = {{640, 448}, {1280, 720}, {1920, 1080}};
  SvHost *host;
  int x, y, k;
  words();
  for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) { uint8_t *p = native + ((size_t)y * W + (size_t)x) * 3U; p[0] = (uint8_t)(30 + x % 100); p[1] = (uint8_t)(90 + y % 90); p[2] = (uint8_t)(60 + (x + y) % 80); }
  snprintf(dir, sizeof dir, "%s/sv_net_info_test_%d", tmp, (int)SDL_GetTicks());
  SDL_CreateDirectory(dir);
  snprintf(file, sizeof file, "%s/viewer-settings.cfg", dir);
  SDL_setenv_unsafe("SDL_VIDEODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_AUDIODRIVER", "dummy", 1);
  SDL_setenv_unsafe("SDL_RENDER_DRIVER", "software", 1);
  host = open_host(file);
  CHECK(host != NULL, "setup");
  if (host == NULL) return 1;
  CHECK(sv_host_settings(host)->video.net_info == SV_NET_INFO_SIMPLE, "the simple line is the default");
  for (k = 0; k < 3; ++k) {
    SDL_Surface *plain, *s, *t;
    Box simple, advanced, moved;
    SDL_SetWindowSize(host->window, sizes[k][0], sizes[k][1]);
    sv_host_set_net_info(host, NULL, NULL);
    set_mode(host, SV_NET_INFO_ADVANCED);
    CHECK(sv_host_present(host, native, W, H, W * 3) == 0, "present");
    plain = shoot(host, "");
    sv_host_set_net_info(host, read_info, &g_info);
    memset(&g_info, 0, sizeof g_info);
    s = shoot(host, ""); CHECK(changed(plain, s).n == 0, "nothing is shown without an online game"); SDL_DestroySurface(s);
    g_info = sample(SV_NETPLAY_QUALITY_GOOD, 42U, 3U);
    set_mode(host, SV_NET_INFO_OFF);
    g_reads = 0U;
    s = shoot(host, ""); CHECK(changed(plain, s).n == 0 && g_reads == 0U, "off: not a pixel, and nobody is asked"); SDL_DestroySurface(s);
    set_mode(host, SV_NET_INFO_SIMPLE);
    s = shoot(host, ""); simple = changed(plain, s);
    if (argc > 1) { snprintf(dir, sizeof dir, "%s/simple-%d.bmp", argv[1], sizes[k][0]); SDL_SaveBMP(s, dir); }
    CHECK(simple.n > 50 && simple.x0 > plain->w * 3 / 4 && simple.y1 < plain->h / 6, "simple: a small line top right");
    SDL_DestroySurface(s);
    t = shoot(host, "");
    s = shoot(host, "Saved"); moved = changed(t, s);
    CHECK(moved.n > 0 && moved.y0 > simple.y1, "a message stands below it");
    SDL_DestroySurface(s); SDL_DestroySurface(t);
    set_mode(host, SV_NET_INFO_ADVANCED);
    s = shoot(host, ""); advanced = changed(plain, s);
    if (argc > 1) { snprintf(dir, sizeof dir, "%s/advanced-%d.bmp", argv[1], sizes[k][0]); SDL_SaveBMP(s, dir); }
    CHECK(advanced.n > 4 * simple.n && advanced.x0 > 0 && advanced.x1 < plain->w && advanced.y1 < plain->h * 3 / 4, "advanced: more, and inside the window");
    CHECK(advanced.x0 > plain->w / 4, "the left of the picture stays free");
    SDL_DestroySurface(s);
    SDL_DestroySurface(plain);
  }
  {   /* Shift+F3 goes round; F3 alone does not touch it */
    static const int expect[3] = {SV_NET_INFO_OFF, SV_NET_INFO_SIMPLE, SV_NET_INFO_ADVANCED};
    SDL_Event ev;
    SvSample in;
    for (k = 0; k < 4; ++k) {
      memset(&ev, 0, sizeof ev);
      ev.type = SDL_EVENT_KEY_DOWN; ev.key.scancode = SDL_SCANCODE_F3; ev.key.key = SDLK_F3; ev.key.down = true; ev.key.mod = k < 3 ? SDL_KMOD_LSHIFT : SDL_KMOD_NONE;
      SDL_PushEvent(&ev);
      sv_host_service(host, &in);
      CHECK(sv_host_settings(host)->video.net_info == expect[k < 3 ? k : 2], "Shift+F3 cycles the connection info");
    }
  }
  sv_host_close(host);
  CHECK(file_has(file, "video.net_info=2"), "the choice is kept");
  host = open_host(file);
  CHECK(host != NULL && sv_host_settings(host)->video.net_info == SV_NET_INFO_ADVANCED, "and read again");
  if (host == NULL) return 1;
  set_mode(host, SV_NET_INFO_SIMPLE);
  sv_host_close(host);
  CHECK(!file_has(file, "net_info"), "the default is not written");
  remove(file);
  if (failures == 0) puts("sv_net_info_test: ok");
  return failures == 0 ? 0 : 1;
}
