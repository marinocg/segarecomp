#include "sv_settings.h"
#include "sv_net_text.h"
#include "sv_players.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SV_SETTINGS_MAX_TEXT 32768u

static const char *const system_keys[SV_SYSTEM_COUNT] = {"genesis", "sms", "saturn", "dreamcast"};
static const char *const action_keys[SV_ACT_COUNT] = {"up", "down", "left", "right", "b1", "b2", "b3", "start", "pause", "b4", "b5", "b6", "l", "r", "mode"};
static const char *const preset_names[SV_CRT_COUNT] = {"Pixel Perfect", "CRT Soft", "CRT Classic", "CRT Arcade", "Custom"};

const char *sv_system_name(SvSystem system) { return system == SV_SYSTEM_SMS ? "Master System" : system == SV_SYSTEM_SATURN ? "Saturn" : system == SV_SYSTEM_DREAMCAST ? "Dreamcast" : "Genesis"; }
int sv_system_has_triggers(SvSystem system) { return system == SV_SYSTEM_SATURN || system == SV_SYSTEM_DREAMCAST; }
const char *sv_system_key(SvSystem system) { return system_keys[(unsigned)system < SV_SYSTEM_COUNT ? (unsigned)system : 0u]; }
const char *sv_crt_preset_name(SvCrtPreset preset) { return (unsigned)preset < SV_CRT_COUNT ? preset_names[preset] : preset_names[0]; }

const char *sv_action_label(SvSystem system, SvAction action) {
  static const char *const genesis[SV_ACT_COUNT] = {"Up", "Down", "Left", "Right", "A", "B", "C", "Start", "-", "X", "Y", "Z", "-", "-", "Mode"};
  static const char *const sms[SV_ACT_COUNT] = {"Up", "Down", "Left", "Right", "Button 1", "Button 2", "-", "-", "Pause", "-", "-", "-", "-", "-", "-"};
  static const char *const saturn[SV_ACT_COUNT] = {"Up", "Down", "Left", "Right", "A", "B", "C", "Start", "-", "X", "Y", "Z", "L", "R", "-"};
  static const char *const dreamcast[SV_ACT_COUNT] = {"Up", "Down", "Left", "Right", "A", "B", "-", "Start", "-", "X", "Y", "-", "L", "R", "-"};
  if ((unsigned)action >= SV_ACT_COUNT) return "-";
  return system == SV_SYSTEM_SMS ? sms[action] : system == SV_SYSTEM_SATURN ? saturn[action] : system == SV_SYSTEM_DREAMCAST ? dreamcast[action] : genesis[action];
}

int sv_action_available(SvSystem system, int player, SvAction action) {
  if (player < 0 || player >= SV_PLAYERS || (unsigned)action >= SV_ACT_COUNT) return 0;
  switch (action) {
    case SV_ACT_UP: case SV_ACT_DOWN: case SV_ACT_LEFT: case SV_ACT_RIGHT: case SV_ACT_BUTTON1: case SV_ACT_BUTTON2: return 1;
    case SV_ACT_BUTTON3: case SV_ACT_BUTTON6: return system != SV_SYSTEM_SMS && system != SV_SYSTEM_DREAMCAST;
    case SV_ACT_START: case SV_ACT_BUTTON4: case SV_ACT_BUTTON5: return system != SV_SYSTEM_SMS;
    case SV_ACT_SHOULDER_L: case SV_ACT_SHOULDER_R: return sv_system_has_triggers(system);
    case SV_ACT_MODE: return system == SV_SYSTEM_GENESIS;
    case SV_ACT_PAUSE: return system == SV_SYSTEM_SMS && player == 0; /* the Pause button is a console button, wired to Player 1's slot only */
    default: return 0;
  }
}

void sv_video_defaults(SvVideoSettings *v) {
  memset(v, 0, sizeof *v);
  v->scale = SV_SCALE_FIT;
  v->aspect = SV_ASPECT_ORIGINAL;
  v->preset = SV_CRT_PIXEL_PERFECT;
  v->net_info = SV_NET_INFO_SIMPLE;
  v->brightness = 100;
  v->widescreen_width = SV_WS_WIDTH_DEFAULT;
  v->stereo_depth = SV_STEREO_DEPTH_DEFAULT;
  v->antialias = SV_AA_4X;   /* ADR 0399: the Clean preset */
  v->mesh_blend = 1;
  v->canvas = 1;
  v->canvas_shadows = SV_CANVAS_MEDIUM;
  v->canvas_reflections = SV_CANVAS_LOW;
  v->canvas_detail = SV_CANVAS_HIGH;
  v->canvas_glow = 100;
  v->canvas_field = 100;
  v->canvas_style = SV_CANVAS_NATURAL;
  v->tv_scaling = 1;   /* ADR 0418 */
  sv_tv_preset_apply(v, SV_TV_SHARP);
}

void sv_apply_crt_preset(SvVideoSettings *v, SvCrtPreset preset) {
  static const int table[SV_CRT_COUNT][5] = {/* scanlines, mask, curvature, bloom, brightness */
                                             {0, 0, 0, 0, 100}, {28, 0, 0, 12, 105}, {48, 35, 12, 20, 110}, {64, 55, 24, 32, 118}, {0, 0, 0, 0, 100}};
  if ((unsigned)preset >= SV_CRT_COUNT) preset = SV_CRT_PIXEL_PERFECT;
  v->preset = preset;
  if (preset == SV_CRT_CUSTOM) return;
  v->scanlines = table[preset][0];
  v->mask = table[preset][1];
  v->curvature = table[preset][2];
  v->bloom = table[preset][3];
  v->brightness = table[preset][4];
}

void sv_bindings_defaults(SvSettings *s, SvSystem system) {
  SvBindings *b = &s->bind[system];
  int p, a;
  for (p = 0; p < SV_PLAYERS; ++p)
    for (a = 0; a < SV_ACT_COUNT; ++a) { b->key[p][a] = 0; b->pad[p][a] = -1; }
  /* Player 1 keyboard: arrows, Z/X/C, Return; the SMS Pause button is P (a console button, distinct from the host menu). */
  b->key[0][SV_ACT_UP] = SV_KEY_UP; b->key[0][SV_ACT_DOWN] = SV_KEY_DOWN; b->key[0][SV_ACT_LEFT] = SV_KEY_LEFT; b->key[0][SV_ACT_RIGHT] = SV_KEY_RIGHT;
  b->key[0][SV_ACT_BUTTON1] = SV_KEY_Z; b->key[0][SV_ACT_BUTTON2] = SV_KEY_X;
  if (system != SV_SYSTEM_SMS) { b->key[0][SV_ACT_BUTTON3] = SV_KEY_C; b->key[0][SV_ACT_START] = SV_KEY_RETURN; }
  else b->key[0][SV_ACT_PAUSE] = SV_KEY_P;
  /* Player 2 keyboard: I/K/J/L, U/O(/P), Right Shift. */
  b->key[1][SV_ACT_UP] = SV_KEY_I; b->key[1][SV_ACT_DOWN] = SV_KEY_K; b->key[1][SV_ACT_LEFT] = SV_KEY_J; b->key[1][SV_ACT_RIGHT] = SV_KEY_L;
  b->key[1][SV_ACT_BUTTON1] = SV_KEY_U; b->key[1][SV_ACT_BUTTON2] = SV_KEY_O;
  if (system != SV_SYSTEM_SMS) { b->key[1][SV_ACT_BUTTON3] = SV_KEY_P; b->key[1][SV_ACT_START] = SV_KEY_RSHIFT; }
  if (system != SV_SYSTEM_SMS) {   /* the upper row X Y Z sits above A B C: A S D over Z X C; Player 2: Y G H */
    b->key[0][SV_ACT_BUTTON4] = SV_KEY_A; b->key[0][SV_ACT_BUTTON5] = SV_KEY_S; b->key[0][SV_ACT_BUTTON6] = SV_KEY_D;
    b->key[1][SV_ACT_BUTTON4] = SV_KEY_Y; b->key[1][SV_ACT_BUTTON5] = SV_KEY_G; b->key[1][SV_ACT_BUTTON6] = SV_KEY_H;
  }
  if (system == SV_SYSTEM_GENESIS) { b->key[0][SV_ACT_MODE] = SV_KEY_Q; b->key[1][SV_ACT_MODE] = SV_KEY_T; }   /* ADR 0426 */
  if (sv_system_has_triggers(system)) {   /* Q and W as L and R; Player 2: B N */
    b->key[0][SV_ACT_SHOULDER_L] = SV_KEY_Q; b->key[0][SV_ACT_SHOULDER_R] = SV_KEY_W;
    b->key[1][SV_ACT_SHOULDER_L] = SV_KEY_B; b->key[1][SV_ACT_SHOULDER_R] = SV_KEY_N;
  }
  if (system == SV_SYSTEM_DREAMCAST)   /* A B below X Y; no third column */
    for (p = 0; p < SV_PLAYERS; ++p) b->key[p][SV_ACT_BUTTON3] = b->key[p][SV_ACT_BUTTON6] = 0;
  /* Gamepads: the same layout for both players (each player uses the pad assigned to its slot). */
  for (p = 0; p < SV_PLAYERS; ++p) {
    b->pad[p][SV_ACT_UP] = SV_PAD_DPAD_UP; b->pad[p][SV_ACT_DOWN] = SV_PAD_DPAD_DOWN; b->pad[p][SV_ACT_LEFT] = SV_PAD_DPAD_LEFT;
    b->pad[p][SV_ACT_RIGHT] = SV_PAD_DPAD_RIGHT; b->pad[p][SV_ACT_BUTTON1] = SV_PAD_SOUTH; b->pad[p][SV_ACT_BUTTON2] = SV_PAD_EAST;
    if (system == SV_SYSTEM_GENESIS) {
      b->pad[p][SV_ACT_BUTTON3] = SV_PAD_WEST; b->pad[p][SV_ACT_START] = SV_PAD_START;
      b->pad[p][SV_ACT_BUTTON4] = SV_PAD_LSHOULDER; b->pad[p][SV_ACT_BUTTON5] = SV_PAD_NORTH; b->pad[p][SV_ACT_BUTTON6] = SV_PAD_RSHOULDER;   /* ADR 0426 */
      b->pad[p][SV_ACT_MODE] = SV_PAD_LTRIGGER;
    }
    if (system == SV_SYSTEM_SATURN) {
      b->pad[p][SV_ACT_BUTTON3] = SV_PAD_RSHOULDER; b->pad[p][SV_ACT_START] = SV_PAD_START;
      b->pad[p][SV_ACT_BUTTON4] = SV_PAD_WEST; b->pad[p][SV_ACT_BUTTON5] = SV_PAD_NORTH; b->pad[p][SV_ACT_BUTTON6] = SV_PAD_LSHOULDER;
      b->pad[p][SV_ACT_SHOULDER_L] = SV_PAD_LTRIGGER; b->pad[p][SV_ACT_SHOULDER_R] = SV_PAD_RTRIGGER;
    }
    if (system == SV_SYSTEM_DREAMCAST) {   /* where they are on its own pad */
      b->pad[p][SV_ACT_START] = SV_PAD_START; b->pad[p][SV_ACT_BUTTON4] = SV_PAD_WEST; b->pad[p][SV_ACT_BUTTON5] = SV_PAD_NORTH;
      b->pad[p][SV_ACT_SHOULDER_L] = SV_PAD_LTRIGGER; b->pad[p][SV_ACT_SHOULDER_R] = SV_PAD_RTRIGGER;
    }
  }
  if (system == SV_SYSTEM_SMS) b->pad[0][SV_ACT_PAUSE] = SV_PAD_START;
}

void sv_settings_defaults(SvSettings *s) {
  memset(s, 0, sizeof *s);
  sv_video_defaults(&s->video);
  s->audio.volume = 100;
  s->deadzone = 25;
  s->rumble = 1;
  s->menu_key = SV_KEY_ESCAPE;
  sv_bindings_defaults(s, SV_SYSTEM_GENESIS);
  sv_bindings_defaults(s, SV_SYSTEM_SMS);
  sv_bindings_defaults(s, SV_SYSTEM_SATURN);
  sv_bindings_defaults(s, SV_SYSTEM_DREAMCAST);
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

void sv_settings_sanitize(SvSettings *s) {
  SvVideoSettings *v = &s->video;
  int sys, p, a;
  v->fullscreen = v->fullscreen != 0;
  v->scale = (v->scale == SV_SCALE_INTEGER) ? SV_SCALE_INTEGER : SV_SCALE_FIT;
  v->aspect = (v->aspect == SV_ASPECT_4_3) ? SV_ASPECT_4_3 : SV_ASPECT_ORIGINAL;
  if ((unsigned)v->widescreen >= SV_WIDESCREEN_COUNT) v->widescreen = SV_WIDESCREEN_ORIGINAL;
  if ((unsigned)v->widescreen_side_style >= SV_SIDE_COUNT) v->widescreen_side_style = SV_SIDE_COMFORT;
  v->widescreen_width = clampi(v->widescreen_width, 0, 100);
  if (!sv_ratio_valid(v->widescreen_ratio)) { v->widescreen_ratio.num = 0; v->widescreen_ratio.den = 0; } /* an unsupported ratio is dropped, never clamped: the legacy width applies */
  if ((unsigned)v->preset >= SV_CRT_COUNT) v->preset = SV_CRT_PIXEL_PERFECT;
  v->scanlines = clampi(v->scanlines, 0, 100);
  v->mask = clampi(v->mask, 0, 100);
  v->curvature = clampi(v->curvature, 0, 100);
  v->bloom = clampi(v->bloom, 0, 100);
  v->brightness = clampi(v->brightness, 50, 150);
  v->tv = v->tv != 0;
  v->tv_scaling = v->tv_scaling != 0;
  v->tv_dots = clampi(v->tv_dots, 0, 100);
  v->tv_softness = clampi(v->tv_softness, 0, 100);
  v->tv_bleed = clampi(v->tv_bleed, 0, 100);
  v->tv_brightness = clampi(v->tv_brightness, 50, 150);
  v->tv_colour = clampi(v->tv_colour, 0, 200);
  v->tv_warmth = clampi(v->tv_warmth, -100, 100);
  v->tv_scanlines = clampi(v->tv_scanlines, 0, 100);
  v->tv_mask = clampi(v->tv_mask, 0, 100);
  v->tv_curvature = clampi(v->tv_curvature, 0, 100);
  v->tv_glow = clampi(v->tv_glow, 0, 100);
  v->tv_phosphors = clampi(v->tv_phosphors, SV_TV_STRIPES, SV_TV_PHOSPHORS - 1);
  v->vsync = v->vsync != 0;
  v->show_fps = v->show_fps != 0;
  v->perf_overlay = clampi(v->perf_overlay, 0, 2);
  if ((unsigned)v->stereo >= (unsigned)SV_STEREO_COUNT) v->stereo = SV_STEREO_OFF;
  if ((unsigned)v->volume >= (unsigned)SV_VOLUME_COUNT) v->volume = SV_VOLUME_OFF;
  v->stereo_depth = clampi(v->stereo_depth, SV_STEREO_DEPTH_MIN, SV_STEREO_DEPTH_MAX);
  if (v->fps_target != SV_FPS_CONSOLE && v->fps_target != SV_FPS_DISPLAY && (v->fps_target < SV_FPS_MIN || v->fps_target > SV_FPS_MAX)) v->fps_target = SV_FPS_CONSOLE;
  v->hardware = v->hardware != 0;
  v->antialias = clampi(v->antialias, SV_AA_OFF, SV_AA_COUNT - 1);
  v->smooth_polygons = clampi(v->smooth_polygons, SV_SMOOTH_OFF, SV_SMOOTH_COUNT - 1);
  v->smooth_sprites = clampi(v->smooth_sprites, SV_SMOOTH_OFF, SV_SMOOTH_COUNT - 1);
  v->smooth_layers = clampi(v->smooth_layers, SV_SMOOTH_OFF, SV_SMOOTH_COUNT - 1);
  v->mesh_blend = v->mesh_blend != 0;
  v->smooth_fades = v->smooth_fades != 0;
  v->canvas = v->canvas != 0;
  v->net_info = clampi(v->net_info, SV_NET_INFO_OFF, SV_NET_INFO_COUNT - 1);
  v->other_player = clampi(v->other_player, SV_OTHER_AUTO, SV_OTHER_COUNT - 1);
  v->canvas_shadows = clampi(v->canvas_shadows, SV_CANVAS_OFF, SV_CANVAS_HIGH);
  v->canvas_reflections = clampi(v->canvas_reflections, SV_CANVAS_OFF, SV_CANVAS_MEDIUM);
  v->canvas_detail = clampi(v->canvas_detail, SV_CANVAS_LOW, SV_CANVAS_HIGH);
  v->canvas_glow = clampi(v->canvas_glow, 0, 200);
  v->canvas_field = clampi(v->canvas_field, SV_CANVAS_FIELD_MIN, SV_CANVAS_FIELD_MAX);
  v->canvas_style = clampi(v->canvas_style, SV_CANVAS_NATURAL, SV_CANVAS_CONSOLE);
  v->canvas_choices = clampi(v->canvas_choices, 0, 99999999);
  v->resolution = clampi(v->resolution, SV_RESOLUTION_WINDOW, SV_RESOLUTION_MAX);
  if ((unsigned)v->blend >= (unsigned)SV_BLEND_COUNT) v->blend = SV_BLEND_OFF;
  v->window_w = (v->window_w >= 160 && v->window_w <= 16384) ? v->window_w : 0;
  v->window_h = (v->window_h >= 120 && v->window_h <= 16384) ? v->window_h : 0;
  s->audio.volume = clampi(s->audio.volume, 0, 100);
  s->audio.muted = s->audio.muted != 0;
  s->rewind_low = s->rewind_low != 0;
  s->deadzone = clampi(s->deadzone, 5, 60);
  s->rumble = s->rumble != 0;
  s->cpu_speed = clampi(s->cpu_speed, 0, SV_CPU_SPEED_MAX);
  for (p = 0; p < SV_PLAYERS; ++p) if ((unsigned)s->pad_type[p] >= (unsigned)SV_PAD_TYPE_COUNT) s->pad_type[p] = SV_PAD_TYPE_AUTO;
  if (s->menu_key <= 0 || s->menu_key >= 512) s->menu_key = SV_KEY_ESCAPE;
  s->pad_name[sizeof s->pad_name - 1u] = '\0';
  for (sys = 0; sys < SV_SYSTEM_COUNT; ++sys)
    for (p = 0; p < SV_PLAYERS; ++p)
      for (a = 0; a < SV_ACT_COUNT; ++a) {
        int *k = &s->bind[sys].key[p][a], *b = &s->bind[sys].pad[p][a];
        if (*k < 0 || *k >= 512 || sv_key_reserved(s, *k)) *k = 0;
        if (*b < -1 || *b > 30) *b = -1;
        if (!sv_action_available((SvSystem)sys, p, (SvAction)a)) { *k = 0; *b = -1; }
      }
}

int sv_key_reserved(const SvSettings *s, int key) {
  return key == SV_KEY_ESCAPE || key == s->menu_key || key == SV_KEY_F11 || key == SV_KEY_F12 || key == SV_KEY_F10 || key == SV_KEY_F1 ||
         key == SV_KEY_F5 || key == SV_KEY_F7 || key == SV_KEY_F8;  /* SEG-131: F5 quick save, F7 rewind, F8 quick load are host hotkeys, never game bindings */
}

/* ---- text form ---- */

static int parse_int(const char *text, int *out) {
  char *end = NULL;
  long v;
  if (*text == '\0') return 0;
  v = strtol(text, &end, 10);
  if (end == text || *end != '\0' || v < -99999999L || v > 99999999L) return 0;
  *out = (int)v;
  return 1;
}

static int match_binding(const char *key, int *sys, int *player, int *action, int *is_pad) {
  /* bind.<system>.p<1|2>.<key|pad>.<action> */
  char buffer[64];
  char *part[5];
  int n = 0, i;
  size_t len = strlen(key);
  if (len == 0 || len >= sizeof buffer) return 0;
  memcpy(buffer, key, len + 1u);
  part[n++] = buffer;
  for (i = 0; buffer[i] != '\0' && n < 5; ++i)
    if (buffer[i] == '.') { buffer[i] = '\0'; part[n++] = buffer + i + 1; }
  if (n != 5 || strcmp(part[0], "bind") != 0) return 0;
  for (i = 0; i < SV_SYSTEM_COUNT && strcmp(part[1], system_keys[i]) != 0; ++i) {}
  if (i == SV_SYSTEM_COUNT) return 0;
  *sys = i;
  if (strcmp(part[2], "p1") == 0) *player = 0; else if (strcmp(part[2], "p2") == 0) *player = 1; else return 0;
  if (strcmp(part[3], "key") == 0) *is_pad = 0; else if (strcmp(part[3], "pad") == 0) *is_pad = 1; else return 0;
  for (i = 0; i < SV_ACT_COUNT; ++i)
    if (strcmp(part[4], action_keys[i]) == 0) { *action = i; return 1; }
  return 0;
}

/* Stable text names of the widescreen modes (the settings file stores these, never the enum number). */
static const char *const widescreen_keys[SV_WIDESCREEN_COUNT] = {"original", "extended_backgrounds", "enhanced_gameplay"};

static const char *const side_style_keys[SV_SIDE_COUNT] = {"comfort", "borders", "raw"};

static int apply_pair(SvSettings *s, const char *key, const char *value) {
  int v, sys = 0, player = 0, action = 0, is_pad = 0;
  if (strcmp(key, "video.widescreen") == 0) { /* an unknown value is recognised and becomes Original */
    int m;
    s->video.widescreen = SV_WIDESCREEN_ORIGINAL;
    for (m = 0; m < SV_WIDESCREEN_COUNT; ++m) if (strcmp(value, widescreen_keys[m]) == 0) s->video.widescreen = (SvWidescreenMode)m;
    return 1;
  }
  if (strcmp(key, "video.widescreen_side_style") == 0) { /* an unknown value is recognised and becomes the default Comfort */
    int m;
    s->video.widescreen_side_style = SV_SIDE_COMFORT;
    for (m = 0; m < SV_SIDE_COUNT; ++m) if (strcmp(value, side_style_keys[m]) == 0) s->video.widescreen_side_style = (SvSideStyle)m;
    return 1;
  }
  if (strcmp(key, "video.widescreen_ratio") == 0) { /* SEG-139: an unreadable or unsupported value leaves the ratio unset (legacy width applies) */
    SvDisplayRatio r;
    s->video.widescreen_ratio.num = 0;
    s->video.widescreen_ratio.den = 0;
    s->ratio_rejected = 0;
    if (sv_ratio_parse(value, &r) == 0) s->video.widescreen_ratio = r;
    else s->ratio_rejected = 1; /* SEG-139: dropped, never clamped, and now said so (the viewer shows a notice) */
    return 1;
  }
  if (strcmp(key, "pad_name") == 0) { strncpy(s->pad_name, value, sizeof s->pad_name - 1u); s->pad_name[sizeof s->pad_name - 1u] = '\0'; return 1; }
  if (!parse_int(value, &v)) return 0;
  if (strcmp(key, "video.fullscreen") == 0) s->video.fullscreen = v;
  else if (strcmp(key, "video.widescreen_width") == 0) s->video.widescreen_width = v;
  else if (strcmp(key, "video.scale") == 0) s->video.scale = (SvScaleMode)v;
  else if (strcmp(key, "video.aspect") == 0) s->video.aspect = (SvAspect)v;
  else if (strcmp(key, "video.preset") == 0) s->video.preset = (SvCrtPreset)v;
  else if (strcmp(key, "video.scanlines") == 0) s->video.scanlines = v;
  else if (strcmp(key, "video.mask") == 0) s->video.mask = v;
  else if (strcmp(key, "video.curvature") == 0) s->video.curvature = v;
  else if (strcmp(key, "video.tv") == 0) s->video.tv = v;
  else if (strcmp(key, "video.tv_scaling") == 0) s->video.tv_scaling = v;
  else if (strcmp(key, "video.tv_dots") == 0) s->video.tv_dots = v;
  else if (strcmp(key, "video.tv_softness") == 0) s->video.tv_softness = v;
  else if (strcmp(key, "video.tv_bleed") == 0) s->video.tv_bleed = v;
  else if (strcmp(key, "video.tv_brightness") == 0) s->video.tv_brightness = v;
  else if (strcmp(key, "video.tv_colour") == 0) s->video.tv_colour = v;
  else if (strcmp(key, "video.tv_warmth") == 0) s->video.tv_warmth = v;
  else if (strcmp(key, "video.tv_scanlines") == 0) s->video.tv_scanlines = v;
  else if (strcmp(key, "video.tv_mask") == 0) s->video.tv_mask = v;
  else if (strcmp(key, "video.tv_curvature") == 0) s->video.tv_curvature = v;
  else if (strcmp(key, "video.tv_glow") == 0) s->video.tv_glow = v;
  else if (strcmp(key, "video.tv_phosphors") == 0) s->video.tv_phosphors = v;
  else if (strcmp(key, "video.bloom") == 0) s->video.bloom = v;
  else if (strcmp(key, "video.brightness") == 0) s->video.brightness = v;
  else if (strcmp(key, "video.vsync") == 0) s->video.vsync = v;
  else if (strcmp(key, "video.show_fps") == 0) s->video.show_fps = v;
  else if (strcmp(key, "video.perf_overlay") == 0) s->video.perf_overlay = v;
  else if (strcmp(key, "video.stereo") == 0) s->video.stereo = (SvStereoMode)v;
  else if (strcmp(key, "video.volume3d") == 0) s->video.volume = (SvVolumeMode)v;
  else if (strcmp(key, "video.stereo_depth") == 0) s->video.stereo_depth = v;
  else if (strcmp(key, "video.fps_target") == 0) s->video.fps_target = v;
  else if (strcmp(key, "video.hardware") == 0) s->video.hardware = v;
  else if (strcmp(key, "video.resolution") == 0) s->video.resolution = v;
  else if (strcmp(key, "video.antialias") == 0) s->video.antialias = v;
  else if (strcmp(key, "video.smooth_polygons") == 0) s->video.smooth_polygons = v;
  else if (strcmp(key, "video.smooth_sprites") == 0) s->video.smooth_sprites = v;
  else if (strcmp(key, "video.smooth_layers") == 0) s->video.smooth_layers = v;
  else if (strcmp(key, "video.mesh_blend") == 0) s->video.mesh_blend = v;
  else if (strcmp(key, "video.smooth_fades") == 0) s->video.smooth_fades = v;
  else if (strcmp(key, "video.other_player") == 0) s->video.other_player = v;
  else if (strcmp(key, "video.net_info") == 0) s->video.net_info = v;
  else if (strcmp(key, "video.canvas") == 0) s->video.canvas = v;
  else if (strcmp(key, "video.canvas_shadows") == 0) s->video.canvas_shadows = v;
  else if (strcmp(key, "video.canvas_reflections") == 0) s->video.canvas_reflections = v;
  else if (strcmp(key, "video.canvas_detail") == 0) s->video.canvas_detail = v;
  else if (strcmp(key, "video.canvas_glow") == 0) s->video.canvas_glow = v;
  else if (strcmp(key, "video.canvas_field") == 0) s->video.canvas_field = v;
  else if (strcmp(key, "video.canvas_style") == 0) s->video.canvas_style = v;
  else if (strcmp(key, "video.canvas_choices") == 0) s->video.canvas_choices = v;
  else if (strcmp(key, "video.blend") == 0) s->video.blend = (SvBlendMode)v;
  else if (strcmp(key, "video.window_w") == 0) s->video.window_w = v;
  else if (strcmp(key, "video.window_h") == 0) s->video.window_h = v;
  else if (strcmp(key, "audio.volume") == 0) s->audio.volume = v;
  else if (strcmp(key, "audio.muted") == 0) s->audio.muted = v;
  else if (strcmp(key, "rewind.low_resolution") == 0) s->rewind_low = v;
  else if (strcmp(key, "input.deadzone") == 0) s->deadzone = v;
  else if (strcmp(key, "input.rumble") == 0) s->rumble = v;
  else if (strcmp(key, "system.cpu_speed") == 0) s->cpu_speed = v;
  else if (strcmp(key, "input.menu_key") == 0) s->menu_key = v;
  else if (strcmp(key, "input.pad_type1") == 0) s->pad_type[0] = v;
  else if (strcmp(key, "input.pad_type2") == 0) s->pad_type[1] = v;
  else if (match_binding(key, &sys, &player, &action, &is_pad)) { if (is_pad) s->bind[sys].pad[player][action] = v; else s->bind[sys].key[player][action] = v; }
  else return 0;
  return 1;
}

/* ADR 0426: a settings file older than the six-button pad says nothing about its four buttons, which then have their defaults. A default never takes an input the file
 * gives to something else: that button starts unbound. `seen[player][0 key | 1 pad]`: the actions the file states. */
static void settle_new_actions(SvSettings *s, unsigned seen[SV_PLAYERS][2]) {
  static const SvAction added[] = {SV_ACT_BUTTON4, SV_ACT_BUTTON5, SV_ACT_BUTTON6, SV_ACT_MODE};
  SvBindings *b = &s->bind[SV_SYSTEM_GENESIS];
  size_t i;
  int p;
  for (p = 0; p < SV_PLAYERS; ++p)
    for (i = 0; i < sizeof added / sizeof added[0]; ++i) {
      SvBindingOwner owner;
      const int a = (int)added[i];
      if ((seen[p][0] >> a & 1u) == 0u && sv_find_key_conflict(s, SV_SYSTEM_GENESIS, b->key[p][a], p, added[i], &owner) && (seen[owner.player][0] >> (unsigned)owner.action & 1u) != 0u) b->key[p][a] = 0;
      if ((seen[p][1] >> a & 1u) == 0u && sv_find_pad_conflict(s, SV_SYSTEM_GENESIS, b->pad[p][a], p, added[i], &owner) && (seen[owner.player][1] >> (unsigned)owner.action & 1u) != 0u) b->pad[p][a] = -1;
    }
}

size_t sv_settings_parse(SvSettings *s, const char *text, size_t length) {
  size_t recognised = 0, at = 0;
  unsigned seen[SV_PLAYERS][2] = {{0u, 0u}, {0u, 0u}};
  if (text == NULL) return 0;
  if (length > SV_SETTINGS_MAX_TEXT) length = SV_SETTINGS_MAX_TEXT;
  while (at < length) {
    char line[160];
    size_t n = 0;
    char *eq;
    while (at < length && text[at] != '\n') { if (n + 1u < sizeof line) line[n++] = text[at]; ++at; }
    ++at;
    while (n > 0 && (line[n - 1u] == '\r' || line[n - 1u] == ' ')) --n;
    line[n] = '\0';
    if (n == 0 || line[0] == '#') continue;
    eq = strchr(line, '=');
    if (eq == NULL) continue;
    *eq = '\0';
    if (apply_pair(s, line, eq + 1)) {
      int sys, player, action, is_pad;
      ++recognised;
      if (match_binding(line, &sys, &player, &action, &is_pad) && sys == SV_SYSTEM_GENESIS) seen[player][is_pad] |= 1u << (unsigned)action;
    }
  }
  sv_settings_sanitize(s);
  settle_new_actions(s, seen);
  return recognised;
}

size_t sv_settings_format(const SvSettings *s, char *out, size_t cap) {
  size_t used = 0;
  int sys, p, a;
#define EMIT(...) do { int n_ = snprintf(out + used, cap - used, __VA_ARGS__); if (n_ < 0 || (size_t)n_ >= cap - used) { if (cap) out[0] = '\0'; return 0; } used += (size_t)n_; } while (0)
  if (out == NULL || cap == 0) return 0;
  EMIT("# Segarecomp viewer settings (presentation and input mapping only; never part of guest state)\n");
  EMIT("video.fullscreen=%d\nvideo.scale=%d\nvideo.aspect=%d\nvideo.preset=%d\nvideo.scanlines=%d\nvideo.mask=%d\nvideo.curvature=%d\n",
       s->video.fullscreen, (int)s->video.scale, (int)s->video.aspect, (int)s->video.preset, s->video.scanlines, s->video.mask, s->video.curvature);
  EMIT("video.bloom=%d\nvideo.brightness=%d\nvideo.vsync=%d\nvideo.show_fps=%d\nvideo.window_w=%d\nvideo.window_h=%d\n", s->video.bloom, s->video.brightness,
       s->video.vsync, s->video.show_fps, s->video.window_w, s->video.window_h);
  if (s->video.perf_overlay != 0) EMIT("video.perf_overlay=%d\n", s->video.perf_overlay);   /* SEG-125: written only when on, so existing settings files are byte-identical */
  /* ADR 0377: written only when they differ from the defaults, for the same reason */
  if (s->video.stereo != SV_STEREO_OFF) EMIT("video.stereo=%d\n", (int)s->video.stereo);
  if (s->video.volume != SV_VOLUME_OFF) EMIT("video.volume3d=%d\n", (int)s->video.volume);
  if (s->video.stereo_depth != SV_STEREO_DEPTH_DEFAULT) EMIT("video.stereo_depth=%d\n", s->video.stereo_depth);
  if (s->video.fps_target != SV_FPS_CONSOLE) EMIT("video.fps_target=%d\n", s->video.fps_target);
  if (s->video.hardware != 0) EMIT("video.hardware=1\n");   /* ADR 0398 */
  if (s->video.resolution != SV_RESOLUTION_WINDOW) EMIT("video.resolution=%d\n", s->video.resolution);
  if (s->video.antialias != SV_AA_4X) EMIT("video.antialias=%d\n", s->video.antialias);   /* ADR 0399 */
  if (s->video.smooth_polygons != SV_SMOOTH_OFF) EMIT("video.smooth_polygons=%d\n", s->video.smooth_polygons);
  if (s->video.smooth_sprites != SV_SMOOTH_OFF) EMIT("video.smooth_sprites=%d\n", s->video.smooth_sprites);
  if (s->video.smooth_layers != SV_SMOOTH_OFF) EMIT("video.smooth_layers=%d\n", s->video.smooth_layers);
  if (s->video.mesh_blend != 1) EMIT("video.mesh_blend=%d\n", s->video.mesh_blend);
  if (s->video.smooth_fades != 0) EMIT("video.smooth_fades=1\n");
  /* ADR 0419 */
  if (s->video.other_player != SV_OTHER_AUTO) EMIT("video.other_player=%d\n", s->video.other_player);
  if (s->video.net_info != SV_NET_INFO_SIMPLE) EMIT("video.net_info=%d\n", s->video.net_info);
  if (s->video.canvas != 1) EMIT("video.canvas=%d\n", s->video.canvas);
  if (s->video.canvas_shadows != SV_CANVAS_MEDIUM) EMIT("video.canvas_shadows=%d\n", s->video.canvas_shadows);
  if (s->video.canvas_reflections != SV_CANVAS_LOW) EMIT("video.canvas_reflections=%d\n", s->video.canvas_reflections);
  if (s->video.canvas_detail != SV_CANVAS_HIGH) EMIT("video.canvas_detail=%d\n", s->video.canvas_detail);
  if (s->video.canvas_glow != 100) EMIT("video.canvas_glow=%d\n", s->video.canvas_glow);
  if (s->video.canvas_field != 100) EMIT("video.canvas_field=%d\n", s->video.canvas_field);
  if (s->video.canvas_style != SV_CANVAS_NATURAL) EMIT("video.canvas_style=%d\n", s->video.canvas_style);
  if (s->video.canvas_choices != 0) EMIT("video.canvas_choices=%d\n", s->video.canvas_choices);
  if (s->video.blend != SV_BLEND_OFF) EMIT("video.blend=%d\n", (int)s->video.blend);
  if (s->video.tv != 0) EMIT("video.tv=1\n");   /* ADR 0418 */
  if (s->video.tv_scaling != 1) EMIT("video.tv_scaling=%d\n", s->video.tv_scaling);
  { /* what differs from the first look */
    SvVideoSettings first = s->video;
    sv_tv_preset_apply(&first, SV_TV_SHARP);
    if (s->video.tv_dots != first.tv_dots) EMIT("video.tv_dots=%d\n", s->video.tv_dots);
    if (s->video.tv_softness != first.tv_softness) EMIT("video.tv_softness=%d\n", s->video.tv_softness);
    if (s->video.tv_bleed != first.tv_bleed) EMIT("video.tv_bleed=%d\n", s->video.tv_bleed);
    if (s->video.tv_brightness != first.tv_brightness) EMIT("video.tv_brightness=%d\n", s->video.tv_brightness);
    if (s->video.tv_colour != first.tv_colour) EMIT("video.tv_colour=%d\n", s->video.tv_colour);
    if (s->video.tv_warmth != first.tv_warmth) EMIT("video.tv_warmth=%d\n", s->video.tv_warmth);
    if (s->video.tv_scanlines != first.tv_scanlines) EMIT("video.tv_scanlines=%d\n", s->video.tv_scanlines);
    if (s->video.tv_mask != first.tv_mask) EMIT("video.tv_mask=%d\n", s->video.tv_mask);
    if (s->video.tv_curvature != first.tv_curvature) EMIT("video.tv_curvature=%d\n", s->video.tv_curvature);
    if (s->video.tv_glow != first.tv_glow) EMIT("video.tv_glow=%d\n", s->video.tv_glow);
    if (s->video.tv_phosphors != first.tv_phosphors) EMIT("video.tv_phosphors=%d\n", s->video.tv_phosphors);
  }
  if (s->cpu_speed != 0) EMIT("system.cpu_speed=%d\n", s->cpu_speed);
  EMIT("video.widescreen=%s\n", widescreen_keys[(unsigned)s->video.widescreen < SV_WIDESCREEN_COUNT ? s->video.widescreen : SV_WIDESCREEN_ORIGINAL]);
  EMIT("video.widescreen_side_style=%s\n", side_style_keys[(unsigned)s->video.widescreen_side_style < SV_SIDE_COUNT ? s->video.widescreen_side_style : SV_SIDE_COMFORT]);
  EMIT("video.widescreen_width=%d\n", s->video.widescreen_width);
  if (sv_ratio_valid(s->video.widescreen_ratio)) { char r_[24]; EMIT("video.widescreen_ratio=%s\n", sv_ratio_format(s->video.widescreen_ratio, r_, sizeof r_)); } /* SEG-139: written only when set, so existing files stay byte-identical and a previous release ignores the unknown key */
  EMIT("audio.volume=%d\naudio.muted=%d\ninput.deadzone=%d\ninput.rumble=%d\ninput.menu_key=%d\n", s->audio.volume, s->audio.muted, s->deadzone, s->rumble, s->menu_key);
  for (p = 0; p < SV_PLAYERS; ++p) if (s->pad_type[p] != SV_PAD_TYPE_AUTO) EMIT("input.pad_type%d=%d\n", p + 1, s->pad_type[p]);   /* ADR 0426: likewise only when chosen */
  if (s->rewind_low != 0) EMIT("rewind.low_resolution=%d\n", s->rewind_low);   /* written only when chosen, so existing settings files are byte-identical */
  if (s->pad_name[0] != '\0') EMIT("pad_name=%s\n", s->pad_name);
  for (sys = 0; sys < SV_SYSTEM_COUNT; ++sys)
    for (p = 0; p < SV_PLAYERS; ++p)
      for (a = 0; a < SV_ACT_COUNT; ++a) {
        if (!sv_action_available((SvSystem)sys, p, (SvAction)a)) continue;
        EMIT("bind.%s.p%d.key.%s=%d\n", system_keys[sys], p + 1, action_keys[a], s->bind[sys].key[p][a]);
        EMIT("bind.%s.p%d.pad.%s=%d\n", system_keys[sys], p + 1, action_keys[a], s->bind[sys].pad[p][a]);
      }
#undef EMIT
  return used;
}

int sv_settings_load(SvSettings *settings, const char *path) {
  FILE *f;
  static char buffer[SV_SETTINGS_MAX_TEXT + 1u];
  size_t n;
  if (path == NULL || *path == '\0') return -1;
  f = fopen(path, "rb");
  if (f == NULL) return -1;
  n = fread(buffer, 1, SV_SETTINGS_MAX_TEXT, f);
  fclose(f);
  buffer[n] = '\0';
  (void)sv_settings_parse(settings, buffer, n);
  return 0;
}

int sv_settings_save(const SvSettings *settings, const char *path) {
  static char buffer[SV_SETTINGS_MAX_TEXT];
  char temporary[1100];
  size_t n;
  FILE *f;
  if (path == NULL || *path == '\0' || strlen(path) > 1000u) return -1;
  n = sv_settings_format(settings, buffer, sizeof buffer);
  if (n == 0) return -1;
  snprintf(temporary, sizeof temporary, "%s.tmp", path);
  f = fopen(temporary, "wb");
  if (f == NULL) return -1;
  if (fwrite(buffer, 1, n, f) != n || fflush(f) != 0) { fclose(f); remove(temporary); return -1; }
  if (fclose(f) != 0) { remove(temporary); return -1; }
#if defined(_WIN32)
  remove(path); /* rename() does not replace on the Windows C runtime */
#endif
  if (rename(temporary, path) != 0) { remove(temporary); return -1; }
  return 0;
}

/* ---- conflicts ---- */

static int find_conflict(const int table[SV_PLAYERS][SV_ACT_COUNT], SvSystem system, int none, int code, int player, SvAction action, int same_player, SvBindingOwner *owner) {
  int p, a;
  if (code == none) return 0;
  for (p = 0; p < SV_PLAYERS; ++p)
    for (a = 0; a < SV_ACT_COUNT; ++a) {
      if (same_player && p != player) continue;
      if ((p == player && a == (int)action) || !sv_action_available(system, p, (SvAction)a)) continue;
      if (table[p][a] == code) { if (owner != NULL) { owner->player = p; owner->action = (SvAction)a; } return 1; }
    }
  return 0;
}

int sv_find_key_conflict(const SvSettings *s, SvSystem system, int key, int player, SvAction action, SvBindingOwner *owner) {
  return find_conflict(s->bind[system].key, system, 0, key, player, action, 0, owner);
}
int sv_find_pad_conflict(const SvSettings *s, SvSystem system, int button, int player, SvAction action, SvBindingOwner *owner) {
  return find_conflict(s->bind[system].pad, system, -1, button, player, action, 1, owner);
}

int sv_assign_key(SvSettings *s, SvSystem system, int player, SvAction action, int key, SvBindingOwner *moved_from, int *had_conflict) {
  SvBindingOwner owner;
  int conflict;
  if (had_conflict != NULL) *had_conflict = 0;
  if (player < 0 || player >= SV_PLAYERS || !sv_action_available(system, player, action)) return -1;
  if (key == 0) { s->bind[system].key[player][action] = 0; return 0; } /* clear */
  if (key < 0 || key >= 512 || sv_key_reserved(s, key)) return -1;
  conflict = sv_find_key_conflict(s, system, key, player, action, &owner);
  if (conflict) { s->bind[system].key[owner.player][owner.action] = 0; if (moved_from != NULL) *moved_from = owner; }
  if (had_conflict != NULL) *had_conflict = conflict;
  s->bind[system].key[player][action] = key;
  return 0;
}

int sv_assign_pad(SvSettings *s, SvSystem system, int player, SvAction action, int button, SvBindingOwner *moved_from, int *had_conflict) {
  SvBindingOwner owner;
  int conflict;
  if (had_conflict != NULL) *had_conflict = 0;
  if (player < 0 || player >= SV_PLAYERS || !sv_action_available(system, player, action)) return -1;
  if (button == -1) { s->bind[system].pad[player][action] = -1; return 0; }
  if (button < 0 || button > 30) return -1;
  conflict = sv_find_pad_conflict(s, system, button, player, action, &owner);
  /* Two PLAYERS may legitimately share a pad layout (each reads its own device): only a clash inside the same player is a conflict. */
  if (conflict) { s->bind[system].pad[owner.player][owner.action] = -1; if (moved_from != NULL) *moved_from = owner; }
  if (had_conflict != NULL) *had_conflict = conflict;
  s->bind[system].pad[player][action] = button;
  return 0;
}

int sv_axis_direction(int value, int deadzone_percent) {
  const long threshold = (32767L * (long)clampi(deadzone_percent, 5, 90)) / 100L;
  if ((long)value > threshold) return 1;
  if ((long)value < -threshold) return -1;
  return 0;
}

SvWidescreenMode sv_widescreen_effective(SvWidescreenMode requested, const SvWidescreenCaps *caps) {
  if (caps == NULL) return SV_WIDESCREEN_ORIGINAL;
  if (requested == SV_WIDESCREEN_ENHANCED_GAMEPLAY && caps->enhanced != SV_WS_UNAVAILABLE) return SV_WIDESCREEN_ENHANCED_GAMEPLAY;
  if (requested != SV_WIDESCREEN_ORIGINAL && (unsigned)requested < SV_WIDESCREEN_COUNT && caps->extended != SV_WS_UNAVAILABLE)
    return SV_WIDESCREEN_EXTENDED_BACKGROUNDS;
  return SV_WIDESCREEN_ORIGINAL;
}

const char *sv_widescreen_name(SvWidescreenMode mode) {
  switch (mode) {
    case SV_WIDESCREEN_EXTENDED_BACKGROUNDS: return "Extended Backgrounds (Level 2)";
    case SV_WIDESCREEN_ENHANCED_GAMEPLAY: return "Enhanced Widescreen (Level 3)";
    default: return "Original";
  }
}

const char *sv_widescreen_description(SvWidescreenMode mode) {
  switch (mode) {
    case SV_WIDESCREEN_EXTENDED_BACKGROUNDS:
      return "Shows more background scenery at the sides. Gameplay stays in the original area; some scenery may be incomplete.";
    case SV_WIDESCREEN_ENHANCED_GAMEPLAY:
      return "Also shows sprites the game already places beside the picture, where supported. It does not make the game world wider.";
    default: return "Original game picture. Preserves the intended display area and compatibility.";
  }
}

const char *sv_widescreen_status(SvWidescreenMode requested, const SvWidescreenCaps *caps) {
  const SvWidescreenMode eff = sv_widescreen_effective(requested, caps);
  if (requested == SV_WIDESCREEN_ORIGINAL || (unsigned)requested >= SV_WIDESCREEN_COUNT) return "";
  if (eff == SV_WIDESCREEN_ORIGINAL) return "Not yet available for this game. Showing the original picture.";
  if (eff != requested) return "Level 3 is not available for this game. Showing Extended Backgrounds instead.";
  if ((eff == SV_WIDESCREEN_ENHANCED_GAMEPLAY ? caps->enhanced : caps->extended) == SV_WS_PARTIAL) {
    if (eff == SV_WIDESCREEN_ENHANCED_GAMEPLAY && caps->enhanced_note != NULL && caps->enhanced_note[0] != '\0') return caps->enhanced_note;
    if (caps->partial_note != NULL && caps->partial_note[0] != '\0') return caps->partial_note;
    return "Partly available for this game: some of the extra picture may be missing.";
  }
  return "Available for this game.";
}

const char *sv_side_style_name(SvSideStyle style) {
  switch (style) {
    case SV_SIDE_BORDERS: return "Borders";
    case SV_SIDE_RAW: return "Raw Extension";
    default: return "Comfort";
  }
}

const char *sv_side_style_description(SvSideStyle style) {
  switch (style) {
    case SV_SIDE_BORDERS: return "Plain neutral side panels around the original picture. No extra game data is shown.";
    case SV_SIDE_RAW: return "Shows the extension exactly as the game produced it, including distracting extra data. Useful for debugging.";
    default: return "Hides distracting extra game data with a soft ambient fill. It does not create new gameplay visibility.";
  }
}

void sv_widescreen_width_ratio(int width, int *num, int *den) {
  if (width < 0) width = 0;
  if (width > 100) width = 100;
  if (num != NULL) *num = 300 + width;
  if (den != NULL) *den = 225;
}

/* ---- SEG-139: exact rational display aspect ---- */

int sv_ratio_valid(SvDisplayRatio r) {
  if (r.num < 1 || r.den < 1 || r.num > SV_RATIO_MAX_TERM || r.den > SV_RATIO_MAX_TERM) return 0;
  /* 4:3 <= num/den <= 32:9 in exact integer arithmetic (the products are below 2^26) */
  return (int64_t)r.num * 3 >= (int64_t)r.den * 4 && (int64_t)r.num * 9 <= (int64_t)r.den * 32;
}

int sv_ratio_parse(const char *text, SvDisplayRatio *out) {
  SvDisplayRatio r = {0, 0};
  int *term = &r.num, digits = 0;
  const char *c;
  if (text == NULL || out == NULL) return -1;
  for (c = text; *c != '\0'; ++c) {
    if (*c >= '0' && *c <= '9') {
      if (++digits > 4) return -1;
      *term = *term * 10 + (*c - '0');
    } else if (*c == ':' && term == &r.num && digits > 0) {
      term = &r.den;
      digits = 0;
    } else {
      return -1;
    }
  }
  if (term != &r.den || digits == 0 || !sv_ratio_valid(r)) return -1;
  *out = r;
  return 0;
}

const char *sv_ratio_format(SvDisplayRatio r, char *buf, size_t cap) {
  if (buf == NULL || cap == 0) return "";
  if (!sv_ratio_valid(r)) buf[0] = '\0';
  else snprintf(buf, cap, "%d:%d", r.num, r.den);
  return buf;
}

SvDisplayRatio sv_ratio_preset(int index) {
  static const SvDisplayRatio presets[SV_RATIO_PRESET_COUNT] = {{4, 3}, {16, 9}, {21, 9}, {32, 9}};
  const SvDisplayRatio none = {0, 0};
  return index >= 0 && index < SV_RATIO_PRESET_COUNT ? presets[index] : none;
}

int sv_ratio_milli(int w, int h, SvAspect aspect) {
  if (w <= 0 || h <= 0 || w > 100000 || h > 100000) return 0;
  if (aspect == SV_ASPECT_4_3) return 1333;
  return (int)(((int64_t)w * 1000 + h / 2) / h);
}

const char *sv_ratio_text(int milli, char *buf, size_t cap) {
  if (buf == NULL || cap == 0) return "";
  if (milli >= 1332 && milli <= 1334) snprintf(buf, cap, "4:3");
  else if (milli >= 1777 && milli <= 1778) snprintf(buf, cap, "16:9");
  else snprintf(buf, cap, "%d.%02d:1", milli / 1000, (milli % 1000 + 5) / 10 > 99 ? 99 : (milli % 1000 + 5) / 10);
  return buf;
}

const char *sv_widescreen_width_text(int width, char *buf, size_t cap) {
  int n, d;
  sv_widescreen_width_ratio(width, &n, &d);
  if (width <= 0) { if (buf != NULL && cap > 0) snprintf(buf, cap, "4:3"); return buf != NULL ? buf : ""; }
  if (width >= 100) { if (buf != NULL && cap > 0) snprintf(buf, cap, "16:9"); return buf != NULL ? buf : ""; }
  return sv_ratio_text((int)(((int64_t)n * 1000 + d / 2) / d), buf, cap);
}

/* ---- per-game widescreen profile ---- */

static int profile_token_valid(const char *t, size_t min, size_t max, int hex) {
  size_t n = 0;
  if (t == NULL) return 0;
  for (; t[n] != '\0'; ++n) {
    const char c = t[n];
    const int ok = hex ? ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) : ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-');
    if (!ok || n >= max) return 0;
  }
  return n >= min && (!hex || n == 64u);
}

int sv_profile_identity_valid(const char *platform, const char *sha256) {
  return profile_token_valid(platform, 1, 24, 0) && profile_token_valid(sha256, 64, 64, 1);
}

int sv_profile_path(const char *settings_path, const char *platform, const char *sha256, char *out, size_t cap) {
  const char *slash, *slash2;
  size_t dir_len;
  char sha[65];
  size_t i;
  int n;
  if (out == NULL || cap == 0 || settings_path == NULL || !sv_profile_identity_valid(platform, sha256)) return -1;
  for (i = 0; i < 64; ++i) sha[i] = (char)((sha256[i] >= 'A' && sha256[i] <= 'F') ? sha256[i] - 'A' + 'a' : sha256[i]);
  sha[64] = '\0';
  slash = strrchr(settings_path, '/');
  slash2 = strrchr(settings_path, '\\');
  if (slash2 != NULL && (slash == NULL || slash2 > slash)) slash = slash2;
  dir_len = slash != NULL ? (size_t)(slash - settings_path) : 0u;
  if (dir_len > 900u) return -1;
  if (slash != NULL) n = snprintf(out, cap, "%.*s/viewer-widescreen/%s-%s.cfg", (int)dir_len, settings_path, platform, sha);
  else n = snprintf(out, cap, "viewer-widescreen/%s-%s.cfg", platform, sha);
  return n > 0 && (size_t)n < cap ? 0 : -1;
}

int sv_patch_profile_path(const char *settings_path, const char *platform, const char *sha256, const char *patch_identity, char *out, size_t cap) {
  char base[1100];
  size_t n;
  if (out == NULL || cap == 0 || !sv_profile_identity_valid(platform, patch_identity) /* the patch identity is a full lowercase hex digest as well */ ||
      sv_profile_path(settings_path, platform, sha256, base, sizeof base) != 0)
    return -1;
  n = strlen(base);
  if (n < 5u || strcmp(base + n - 4u, ".cfg") != 0) return -1;
  base[n - 4u] = '\0';
  if (snprintf(out, cap, "%s+%s.cfg", base, patch_identity) <= 0 || strlen(base) + 70u >= cap) { out[0] = '\0'; return -1; }
  return 0;
}

int sv_patch_defaults_apply(SvSettings *settings, const char *widescreen, const char *side_style) {
  int ws = -1, ss = -1, m;
  if (settings == NULL) return -1;
  if (widescreen != NULL && *widescreen != '\0') {
    for (m = 0; m < SV_WIDESCREEN_COUNT; ++m) if (strcmp(widescreen, widescreen_keys[m]) == 0) ws = m;
    if (ws < 0) return -1;
  }
  if (side_style != NULL && *side_style != '\0') {
    for (m = 0; m < SV_SIDE_COUNT; ++m) if (strcmp(side_style, side_style_keys[m]) == 0) ss = m;
    if (ss < 0) return -1;
  }
  if (ws < 0 && ss < 0) return -1;
  if (ws >= 0) settings->video.widescreen = (SvWidescreenMode)ws;
  if (ss >= 0) settings->video.widescreen_side_style = (SvSideStyle)ss;
  settings->video.widescreen_width = 100;   /* a widescreen patch defaults to full 16:9 (Level 3); the variant's own profile still overrides */
  return 0;
}

/* ADR 0381. The names and values are those of the package manifest (libs/media presentation_options()); `key` is the settings-file key of the same option. */
typedef struct OptionValue { const char *name; int value; } OptionValue;
static const struct { const char *name, *key; unsigned bit; OptionValue values[10]; } k_options[] = {
  {"dither_blending", "video.blend=", SV_OPT_BLEND, {{"off", SV_BLEND_OFF}, {"checkerboard", SV_BLEND_CHECKER}, {"lines", SV_BLEND_CHECKER_LINES}}},
  {"processor_speed", "system.cpu_speed=", SV_OPT_CPU, {{"original", 0}, {"117", 1}, {"140", 2}, {"175", 3}, {"233", 4}}},
  {"smooth_motion", "video.fps_target=", SV_OPT_FPS, {{"off", SV_FPS_CONSOLE}, {"display", SV_FPS_DISPLAY}, {"90", 90}, {"120", 120}, {"144", 144}, {"165", 165}, {"240", 240}, {"360", 360}, {"480", 480}}},
  {"stereo_3d", "video.stereo=", SV_OPT_STEREO, {{"off", SV_STEREO_OFF}, {"red_cyan", SV_STEREO_RED_CYAN}, {"green_magenta", SV_STEREO_GREEN_MAGENTA}}},
  {"volume_3d", "video.volume3d=", SV_OPT_VOLUME, {{"off", SV_VOLUME_OFF}, {"subtle", SV_VOLUME_SUBTLE}, {"strong", SV_VOLUME_STRONG}, {"extreme", SV_VOLUME_EXTREME}}},
  {"renderer", "video.hardware=", SV_OPT_HARDWARE, {{"software", 0}, {"hardware", 1}}},   /* ADR 0403: what a drawing mod needs */
  {NULL, "video.resolution=", SV_OPT_RESOLUTION, {{NULL, 0}}},   /* ADR 0399: no name: a patch cannot state these */
  {NULL, "video.antialias=", SV_OPT_ANTIALIAS, {{NULL, 0}}},
  {NULL, "video.smooth_polygons=", SV_OPT_POLYGONS, {{NULL, 0}}},
  {NULL, "video.smooth_sprites=", SV_OPT_SPRITES, {{NULL, 0}}},
  {NULL, "video.smooth_layers=", SV_OPT_LAYERS, {{NULL, 0}}},
  {NULL, "video.mesh_blend=", SV_OPT_MESH, {{NULL, 0}}},
  {NULL, "video.smooth_fades=", SV_OPT_FADES, {{NULL, 0}}},
  {NULL, "video.canvas=", SV_OPT_CANVAS, {{NULL, 0}}},   /* ADR 0419 */
  {NULL, "video.canvas_shadows=", SV_OPT_CANVAS_SHADOWS, {{NULL, 0}}},
  {NULL, "video.canvas_reflections=", SV_OPT_CANVAS_REFLECTIONS, {{NULL, 0}}},
  {NULL, "video.canvas_detail=", SV_OPT_CANVAS_DETAIL, {{NULL, 0}}},
  {NULL, "video.canvas_glow=", SV_OPT_CANVAS_GLOW, {{NULL, 0}}},
  {NULL, "video.canvas_field=", SV_OPT_CANVAS_FIELD, {{NULL, 0}}},
  {NULL, "video.canvas_style=", SV_OPT_CANVAS_STYLE, {{NULL, 0}}},
  {NULL, "video.canvas_choices=", SV_OPT_CANVAS_CHOICES, {{NULL, 0}}},
  {NULL, "input.pad_type1=", SV_OPT_PAD1, {{NULL, 0}}},   /* ADR 0426 */
  {NULL, "input.pad_type2=", SV_OPT_PAD2, {{NULL, 0}}},
};
#define K_OPTIONS (sizeof k_options / sizeof k_options[0])

static int option_get(const SvSettings *s, unsigned bit) {
  switch (bit) {
    case SV_OPT_BLEND: return (int)s->video.blend;
    case SV_OPT_CPU: return s->cpu_speed;
    case SV_OPT_FPS: return s->video.fps_target;
    case SV_OPT_STEREO: return (int)s->video.stereo;
    case SV_OPT_HARDWARE: return s->video.hardware;
    case SV_OPT_RESOLUTION: return s->video.resolution;
    case SV_OPT_ANTIALIAS: return s->video.antialias;
    case SV_OPT_POLYGONS: return s->video.smooth_polygons;
    case SV_OPT_SPRITES: return s->video.smooth_sprites;
    case SV_OPT_LAYERS: return s->video.smooth_layers;
    case SV_OPT_MESH: return s->video.mesh_blend;
    case SV_OPT_FADES: return s->video.smooth_fades;
    case SV_OPT_CANVAS: return s->video.canvas;
    case SV_OPT_CANVAS_SHADOWS: return s->video.canvas_shadows;
    case SV_OPT_CANVAS_REFLECTIONS: return s->video.canvas_reflections;
    case SV_OPT_CANVAS_DETAIL: return s->video.canvas_detail;
    case SV_OPT_CANVAS_GLOW: return s->video.canvas_glow;
    case SV_OPT_CANVAS_FIELD: return s->video.canvas_field;
    case SV_OPT_CANVAS_STYLE: return s->video.canvas_style;
    case SV_OPT_CANVAS_CHOICES: return s->video.canvas_choices;
    case SV_OPT_PAD1: return s->pad_type[0];
    case SV_OPT_PAD2: return s->pad_type[1];
    default: return (int)s->video.volume;
  }
}
static void option_set(SvSettings *s, unsigned bit, int v) {
  switch (bit) {
    case SV_OPT_BLEND: s->video.blend = (SvBlendMode)v; break;
    case SV_OPT_CPU: s->cpu_speed = v; break;
    case SV_OPT_FPS: s->video.fps_target = v; break;
    case SV_OPT_STEREO: s->video.stereo = (SvStereoMode)v; break;
    case SV_OPT_HARDWARE: s->video.hardware = v; break;
    case SV_OPT_RESOLUTION: s->video.resolution = v; break;
    case SV_OPT_ANTIALIAS: s->video.antialias = v; break;
    case SV_OPT_POLYGONS: s->video.smooth_polygons = v; break;
    case SV_OPT_SPRITES: s->video.smooth_sprites = v; break;
    case SV_OPT_LAYERS: s->video.smooth_layers = v; break;
    case SV_OPT_MESH: s->video.mesh_blend = v; break;
    case SV_OPT_FADES: s->video.smooth_fades = v; break;
    case SV_OPT_CANVAS: s->video.canvas = v; break;
    case SV_OPT_CANVAS_SHADOWS: s->video.canvas_shadows = v; break;
    case SV_OPT_CANVAS_REFLECTIONS: s->video.canvas_reflections = v; break;
    case SV_OPT_CANVAS_DETAIL: s->video.canvas_detail = v; break;
    case SV_OPT_CANVAS_GLOW: s->video.canvas_glow = v; break;
    case SV_OPT_CANVAS_FIELD: s->video.canvas_field = v; break;
    case SV_OPT_CANVAS_STYLE: s->video.canvas_style = v; break;
    case SV_OPT_CANVAS_CHOICES: s->video.canvas_choices = v; break;
    case SV_OPT_PAD1: s->pad_type[0] = v; break;
    case SV_OPT_PAD2: s->pad_type[1] = v; break;
    default: s->video.volume = (SvVolumeMode)v; break;
  }
}

/* ADR 0399 */
static const struct { const char *name; int resolution, antialias, polygons, sprites, layers, mesh, fps, fades; } k_hw_presets[SV_HW_CUSTOM] = {
  {"Original", 1, SV_AA_OFF, SV_SMOOTH_OFF, SV_SMOOTH_OFF, SV_SMOOTH_OFF, 0, SV_FPS_CONSOLE, 0},
  {"Clean", SV_RESOLUTION_WINDOW, SV_AA_4X, SV_SMOOTH_OFF, SV_SMOOTH_OFF, SV_SMOOTH_OFF, 1, SV_FPS_CONSOLE, 0},
  {"Modern", SV_RESOLUTION_WINDOW, SV_AA_4X, SV_SMOOTH_FULL, SV_SMOOTH_SHARP, SV_SMOOTH_SHARP, 1, SV_FPS_DISPLAY, 1},
};
void sv_hardware_preset_apply(SvVideoSettings *v, SvHardwarePreset p) {
  if ((unsigned)p >= (unsigned)SV_HW_CUSTOM) return;
  v->resolution = k_hw_presets[p].resolution; v->antialias = k_hw_presets[p].antialias;
  v->smooth_polygons = k_hw_presets[p].polygons; v->smooth_sprites = k_hw_presets[p].sprites; v->smooth_layers = k_hw_presets[p].layers;
  v->mesh_blend = k_hw_presets[p].mesh; v->fps_target = k_hw_presets[p].fps; v->smooth_fades = k_hw_presets[p].fades;
}
SvHardwarePreset sv_hardware_preset(const SvVideoSettings *v) {
  int p;
  for (p = 0; p < SV_HW_CUSTOM; ++p)
    if (v->resolution == k_hw_presets[p].resolution && v->antialias == k_hw_presets[p].antialias && v->smooth_polygons == k_hw_presets[p].polygons && v->smooth_sprites == k_hw_presets[p].sprites &&
        v->smooth_layers == k_hw_presets[p].layers && v->mesh_blend == k_hw_presets[p].mesh && v->fps_target == k_hw_presets[p].fps && v->smooth_fades == k_hw_presets[p].fades) return (SvHardwarePreset)p;
  return SV_HW_CUSTOM;
}
const char *sv_hardware_preset_name(SvHardwarePreset p) { return (unsigned)p < (unsigned)SV_HW_CUSTOM ? k_hw_presets[p].name : "Custom"; }

/* ADR 0418 */
static const struct { const char *name; int softness, bleed, dots, scanlines, mask, phosphors, glow, curvature, brightness, colour, warmth; } k_tv_presets[SV_TV_CUSTOM] = {
  {"Sharp Television", 0, 0, 100, 60, 30, SV_TV_STRIPES, 0, 10, 100, 100, 0},
  {"Clean", 0, 0, 100, 0, 0, SV_TV_STRIPES, 0, 0, 100, 100, 0},
  {"Living Room", 65, 100, 100, 50, 30, SV_TV_SLOTS, 15, 15, 100, 100, 0},
  {"Arcade Monitor", 10, 10, 100, 90, 50, SV_TV_DOTS, 25, 20, 105, 110, 0},
  {"Old Set", 100, 100, 100, 40, 40, SV_TV_SLOTS, 55, 45, 100, 85, 40},
};
void sv_tv_preset_apply(SvVideoSettings *v, SvTvPreset p) {
  if ((unsigned)p >= (unsigned)SV_TV_CUSTOM) return;
  v->tv_softness = k_tv_presets[p].softness;
  v->tv_bleed = k_tv_presets[p].bleed;
  v->tv_dots = k_tv_presets[p].dots;
  v->tv_scanlines = k_tv_presets[p].scanlines;
  v->tv_mask = k_tv_presets[p].mask;
  v->tv_phosphors = k_tv_presets[p].phosphors;
  v->tv_glow = k_tv_presets[p].glow;
  v->tv_curvature = k_tv_presets[p].curvature;
  v->tv_brightness = k_tv_presets[p].brightness;
  v->tv_colour = k_tv_presets[p].colour;
  v->tv_warmth = k_tv_presets[p].warmth;
}
SvTvPreset sv_tv_preset(const SvVideoSettings *v) {
  int p;
  for (p = 0; p < SV_TV_CUSTOM; ++p)
    if (v->tv_softness == k_tv_presets[p].softness && v->tv_bleed == k_tv_presets[p].bleed && v->tv_dots == k_tv_presets[p].dots && v->tv_scanlines == k_tv_presets[p].scanlines &&
        v->tv_mask == k_tv_presets[p].mask && v->tv_phosphors == k_tv_presets[p].phosphors && v->tv_glow == k_tv_presets[p].glow && v->tv_curvature == k_tv_presets[p].curvature &&
        v->tv_brightness == k_tv_presets[p].brightness && v->tv_colour == k_tv_presets[p].colour && v->tv_warmth == k_tv_presets[p].warmth) return (SvTvPreset)p;
  return SV_TV_CUSTOM;
}
const char *sv_tv_preset_name(SvTvPreset p) { return (unsigned)p < (unsigned)SV_TV_CUSTOM ? k_tv_presets[p].name : "Custom"; }

/* ADR 0419 */
static const struct { int resolution, antialias, shadows, reflections, detail, glow, style; } k_canvas_presets[SV_CANVAS_PRESET_CUSTOM] = {
  {1, SV_AA_4X, SV_CANVAS_MEDIUM, SV_CANVAS_LOW, SV_CANVAS_HIGH, 100, SV_CANVAS_CONSOLE},
  {3, SV_AA_OFF, SV_CANVAS_LOW, SV_CANVAS_OFF, SV_CANVAS_LOW, 100, SV_CANVAS_NATURAL},
  {SV_RESOLUTION_WINDOW, SV_AA_4X, SV_CANVAS_MEDIUM, SV_CANVAS_LOW, SV_CANVAS_HIGH, 100, SV_CANVAS_NATURAL},
  {SV_RESOLUTION_WINDOW, SV_AA_16X, SV_CANVAS_HIGH, SV_CANVAS_MEDIUM, SV_CANVAS_HIGH, 100, SV_CANVAS_NATURAL},
};
void sv_canvas_preset_apply(SvVideoSettings *v, SvCanvasPreset p) {
  if ((unsigned)p >= (unsigned)SV_CANVAS_PRESET_CUSTOM) return;
  v->resolution = k_canvas_presets[p].resolution; v->antialias = k_canvas_presets[p].antialias; v->canvas_shadows = k_canvas_presets[p].shadows; v->canvas_reflections = k_canvas_presets[p].reflections;
  v->canvas_detail = k_canvas_presets[p].detail; v->canvas_glow = k_canvas_presets[p].glow; v->canvas_style = k_canvas_presets[p].style;
}
SvCanvasPreset sv_canvas_preset(const SvVideoSettings *v) {
  int p;
  for (p = 0; p < SV_CANVAS_PRESET_CUSTOM; ++p)
    if (v->resolution == k_canvas_presets[p].resolution && v->antialias == k_canvas_presets[p].antialias && v->canvas_shadows == k_canvas_presets[p].shadows && v->canvas_reflections == k_canvas_presets[p].reflections &&
        v->canvas_detail == k_canvas_presets[p].detail && v->canvas_glow == k_canvas_presets[p].glow && v->canvas_style == k_canvas_presets[p].style) return (SvCanvasPreset)p;
  return SV_CANVAS_PRESET_CUSTOM;
}
static int digit_at(int option) { int d = 1; while (--option > 0) d *= 10; return d; }
int sv_canvas_choice(const SvVideoSettings *v, int option, int count, int initial) {
  const int kept = option >= 1 && option <= SV_CANVAS_OPTIONS ? v->canvas_choices / digit_at(option) % 10 : 0;
  return kept >= 1 && kept <= count ? kept - 1 : initial;
}
void sv_canvas_choose(SvVideoSettings *v, int option, int choice) {
  int d;
  if (option < 1 || option > SV_CANVAS_OPTIONS || choice < 0 || choice > 7) return;
  d = digit_at(option);
  v->canvas_choices += (choice + 1 - v->canvas_choices / d % 10) * d;
}

void sv_options_copy(SvSettings *to, const SvSettings *from, unsigned options) {
  size_t i;
  for (i = 0; i < K_OPTIONS; ++i) if ((options & k_options[i].bit) != 0u) option_set(to, k_options[i].bit, option_get(from, k_options[i].bit));
}
int sv_options_equal(const SvSettings *a, const SvSettings *b, unsigned options) {
  size_t i;
  for (i = 0; i < K_OPTIONS; ++i) if ((options & k_options[i].bit) != 0u && option_get(a, k_options[i].bit) != option_get(b, k_options[i].bit)) return 0;
  return 1;
}

int sv_patch_options_apply(SvSettings *settings, const char *text, unsigned *stated) {
  SvSettings out;
  unsigned bits = 0u;
  const char *p = text;
  if (settings == NULL || stated == NULL) return -1;
  *stated = 0u;
  if (text == NULL || *text == '\0') return 0;
  out = *settings;
  for (;;) {
    const size_t len = strcspn(p, ";"), name = strcspn(p, "=;");
    size_t i, v = 0;
    for (i = 0; i < K_OPTIONS; ++i) if (k_options[i].name != NULL && strlen(k_options[i].name) == name && strncmp(p, k_options[i].name, name) == 0) break;
    if (i == K_OPTIONS || name >= len || (bits & k_options[i].bit) != 0u) return -1;
    while (v < 10u && k_options[i].values[v].name != NULL &&
           (strlen(k_options[i].values[v].name) != len - name - 1u || strncmp(p + name + 1u, k_options[i].values[v].name, len - name - 1u) != 0)) ++v;
    if (v == 10u || k_options[i].values[v].name == NULL) return -1;
    option_set(&out, k_options[i].bit, k_options[i].values[v].value);
    bits |= k_options[i].bit;
    if (p[len] == '\0') break;
    p += len + 1u;
  }
  *settings = out;
  *stated = bits;
  return 0;
}

size_t sv_profile_load(SvSettings *settings, const char *path) { return sv_profile_load_options(settings, path, 0u); }

size_t sv_profile_load_options(SvSettings *settings, const char *path, unsigned options) {
  static char buffer[4096];
  SvSettings tmp;
  FILE *f;
  size_t n, i, applied = 0;
  const char *p;
  if (settings == NULL || path == NULL || *path == '\0') return 0;
  f = fopen(path, "rb");
  if (f == NULL) return 0;
  n = fread(buffer, 1, sizeof buffer - 1u, f);
  fclose(f);
  buffer[n] = '\0';
  tmp = *settings;
  (void)sv_settings_parse(&tmp, buffer, n);
  /* only the three keys (and the options asked for) that the file actually states override; everything else (and every key it does not state) keeps the global value */
  for (p = buffer; *p != '\0';) {
    const char *eol = strchr(p, '\n');
    const size_t len = eol != NULL ? (size_t)(eol - p) : strlen(p);
    if (len >= 17u && strncmp(p, "video.widescreen=", 17) == 0) { settings->video.widescreen = tmp.video.widescreen; ++applied; }
    else if (len >= 28u && strncmp(p, "video.widescreen_side_style=", 28) == 0) { settings->video.widescreen_side_style = tmp.video.widescreen_side_style; ++applied; }
    else if (len >= 23u && strncmp(p, "video.widescreen_width=", 23) == 0) { settings->video.widescreen_width = tmp.video.widescreen_width; ++applied; }
    for (i = 0; i < K_OPTIONS; ++i) {
      const size_t k = strlen(k_options[i].key);
      if ((options & k_options[i].bit) != 0u && len >= k && strncmp(p, k_options[i].key, k) == 0) { sv_options_copy(settings, &tmp, k_options[i].bit); ++applied; }
    }
    p = eol != NULL ? eol + 1 : p + len;
  }
  sv_settings_sanitize(settings);
  return applied;
}

int sv_profile_save(const SvVideoSettings *video, const char *path) {
  SvSettings s;
  if (video == NULL) return -1;
  memset(&s, 0, sizeof s);
  s.video = *video;
  return sv_profile_save_options(&s, path, 0u);
}

int sv_profile_save_options(const SvSettings *settings, const char *path, unsigned options) {
  char text[1024], temporary[1100];
  int n;
  size_t i;
  FILE *f;
  SvVideoSettings v;
  if (settings == NULL || path == NULL || *path == '\0' || strlen(path) > 1000u) return -1;
  v = settings->video;
  n = snprintf(text, sizeof text, "video.widescreen=%s\nvideo.widescreen_side_style=%s\nvideo.widescreen_width=%d\n",
               widescreen_keys[(unsigned)v.widescreen < SV_WIDESCREEN_COUNT ? v.widescreen : SV_WIDESCREEN_ORIGINAL],
               side_style_keys[(unsigned)v.widescreen_side_style < SV_SIDE_COUNT ? v.widescreen_side_style : SV_SIDE_COMFORT],
               v.widescreen_width < 0 ? 0 : (v.widescreen_width > 100 ? 100 : v.widescreen_width));
  if (n <= 0 || (size_t)n >= sizeof text) return -1;
  for (i = 0; i < K_OPTIONS; ++i) {
    if ((options & k_options[i].bit) == 0u) continue;
    n += snprintf(text + n, sizeof text - (size_t)n, "%s%d\n", k_options[i].key, option_get(settings, k_options[i].bit));
    if ((size_t)n >= sizeof text) return -1;
  }
  snprintf(temporary, sizeof temporary, "%s.tmp", path);
  f = fopen(temporary, "wb");
  if (f == NULL) return -1;
  if (fwrite(text, 1, (size_t)n, f) != (size_t)n || fflush(f) != 0) { fclose(f); remove(temporary); return -1; }
  if (fclose(f) != 0) { remove(temporary); return -1; }
#if defined(_WIN32)
  remove(path);
#endif
  if (rename(temporary, path) != 0) { remove(temporary); return -1; }
  return 0;
}
