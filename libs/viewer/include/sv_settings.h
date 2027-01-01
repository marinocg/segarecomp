#ifndef SEGARECOMP_VIEWER_SV_SETTINGS_H
#define SEGARECOMP_VIEWER_SV_SETTINGS_H

/*
 * Shared in-game viewer foundation: persistent viewer settings (SDL-free, strict C11).
 *
 * The settings are PRESENTATION and INPUT-MAPPING choices of the host. They never reach guest state: a binding only changes which physical
 * input produces which console button, and the console adapters sample the resulting mask at the same deterministic points as before.
 * Keys are SDL3 scancodes (USB HID usage ids, a stable ABI; sv_host.c asserts the values) and gamepad buttons are SDL_GamepadButton
 * values, stored as plain ints so this file needs no SDL header.
 */
#include <stddef.h>
#include <stdint.h>

#include "sv_effects.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum SvSystem { SV_SYSTEM_GENESIS = 0, SV_SYSTEM_SMS = 1, SV_SYSTEM_SATURN = 2, SV_SYSTEM_DREAMCAST = 3, SV_SYSTEM_COUNT = 4 } SvSystem;

/* Generic console actions. Each console adapter maps the bits to its own pad mask. */
typedef enum SvAction {
  SV_ACT_UP = 0, SV_ACT_DOWN, SV_ACT_LEFT, SV_ACT_RIGHT,
  SV_ACT_BUTTON1, SV_ACT_BUTTON2, SV_ACT_BUTTON3, /* Genesis and Saturn A/B/C, SMS 1/2 (BUTTON3 unused) */
  SV_ACT_START,                                   /* Genesis and Saturn Start */
  SV_ACT_PAUSE,                                   /* SMS hardware Pause button (console button, not the host menu) */
  SV_ACT_BUTTON4, SV_ACT_BUTTON5, SV_ACT_BUTTON6, /* Saturn X/Y/Z, and those of the Genesis six-button pad */
  SV_ACT_SHOULDER_L, SV_ACT_SHOULDER_R,           /* Saturn L/R */
  SV_ACT_MODE,                                    /* ADR 0426: Mode of the Genesis six-button pad */
  SV_ACT_COUNT
} SvAction;
#define SV_ACTION_BIT(a) ((uint16_t)(1u << (unsigned)(a)))

typedef enum SvScaleMode { SV_SCALE_FIT = 0, SV_SCALE_INTEGER = 1 } SvScaleMode;
typedef enum SvAspect { SV_ASPECT_ORIGINAL = 0, SV_ASPECT_4_3 = 1 } SvAspect;
typedef enum SvCrtPreset { SV_CRT_PIXEL_PERFECT = 0, SV_CRT_SOFT, SV_CRT_CLASSIC, SV_CRT_ARCADE, SV_CRT_CUSTOM, SV_CRT_COUNT } SvCrtPreset;

/* Widescreen Mode: ONE mutually exclusive presentation preference (never a set of booleans). Level 2 extends background scenery at the
 * sides, Level 3 additionally attempts enhanced gameplay. It is only the REQUESTED mode; what is actually shown (the effective mode) is
 * derived from the platform's reported capability (sv_widescreen_effective) and is Original wherever the platform cannot honour it. */
typedef enum SvWidescreenMode {
  SV_WIDESCREEN_ORIGINAL = 0,
  SV_WIDESCREEN_EXTENDED_BACKGROUNDS = 1, /* Level 2 */
  SV_WIDESCREEN_ENHANCED_GAMEPLAY = 2,    /* Level 3 */
  SV_WIDESCREEN_COUNT
} SvWidescreenMode;
/* SEG-123: how the EXTRA side area of a generic Level 2/3 extension is displayed. Presentation only: it never reaches the producer, the guest or the
 * native pixels. COMFORT (default, value 0 so an unconfigured/zeroed struct is Comfort) subdues the side regions, BORDERS shows neutral panels and RAW
 * shows the extension exactly as produced. */
typedef enum SvSideStyle { SV_SIDE_COMFORT = 0, SV_SIDE_BORDERS = 1, SV_SIDE_RAW = 2, SV_SIDE_COUNT } SvSideStyle;
const char *sv_side_style_name(SvSideStyle style);        /* menu / launcher label */
const char *sv_side_style_description(SvSideStyle style); /* one-sentence explanation */

/* SEG-123 amendment: the widescreen width is the target display aspect (300 + width) / 225: 0 = 4:3, 100 = 16:9, linear between (bounded integer arithmetic). */
#define SV_WS_WIDTH_DEFAULT 100
void sv_widescreen_width_ratio(int width, int *num, int *den);
/* SEG-139: an exact rational display aspect `num`:`den` (reduced is not required). {0, 0} means "not set" (the legacy width above decides). A SET ratio is valid only
 * inside [4:3, 32:9] with both terms in 1..SV_RATIO_MAX_TERM; anything else is rejected, never clamped. Presets: 4:3, 16:9, 21:9, 32:9; any other N:M is "custom". */
#define SV_RATIO_MAX_TERM 4096
typedef struct SvDisplayRatio { int num, den; } SvDisplayRatio;
int sv_ratio_valid(SvDisplayRatio ratio);                          /* 1 when set and inside the supported range */
int sv_ratio_parse(const char *text, SvDisplayRatio *out);          /* "N:M" (decimal digits only); 0 ok, -1 not a valid supported ratio (out untouched) */
const char *sv_ratio_format(SvDisplayRatio ratio, char *buf, size_t cap); /* "N:M" (a preset keeps its name, e.g. "21:9"); "" for an unset/invalid ratio */
#define SV_RATIO_PRESET_COUNT 4
/* A custom ratio chosen in the UI is `value`:100 with value in SV_RATIO_CUSTOM_MIN..SV_RATIO_CUSTOM_MAX (1.34 to 3.55, always inside 4:3..32:9). */
#define SV_RATIO_CUSTOM_MIN 134
#define SV_RATIO_CUSTOM_MAX 355
SvDisplayRatio sv_ratio_preset(int index);                          /* 0: 4:3, 1: 16:9, 2: 21:9, 3: 32:9; {0,0} out of range */
/* "4:3", "16:9" or "1.50:1" for the target aspect of `width` (readable value for the menu/launcher). Returns `buf`. */
const char *sv_widescreen_width_text(int width, char *buf, size_t cap);
/* Display aspect times 1000 of a picture `w` x `h` source pixels (pixel aspect `aspect`), for reporting the effective aspect. */
int sv_ratio_milli(int w, int h, SvAspect aspect);
const char *sv_ratio_text(int milli, char *buf, size_t cap);

/* What a platform viewer observes it can do for the running game, per enhanced level. Reporting nothing means UNAVAILABLE. */
typedef enum SvWidescreenSupport { SV_WS_UNAVAILABLE = 0, SV_WS_PARTIAL = 1, SV_WS_AVAILABLE = 2 } SvWidescreenSupport;
/* `partial_note` (optional, NULL = the generic wording) is a static platform sentence shown when the selected level is Partial, for a platform whose
 * limitation is specific (Master System: the extension repeats scenery). It must outlive the call and never promise more than the capability. */
/* `enhanced_note` (optional, falls back to `partial_note`) is the same for a Partial Level 3 (SEG-121). */
typedef struct SvWidescreenCaps { SvWidescreenSupport extended, enhanced; const char *partial_note; const char *enhanced_note; } SvWidescreenCaps;

typedef struct SvVideoSettings {
  int fullscreen;               /* borderless desktop fullscreen (never a display mode change) */
  SvScaleMode scale;
  SvAspect aspect;
  SvCrtPreset preset;
  int scanlines, mask, curvature, bloom; /* 0..100 */
  int brightness;                        /* 50..150 percent */
  /* ADR 0418: the CRT television, a filter on the graphics processor; it takes the place of dither blending (sv_host_blend) */
  int tv;                                /* 1 = on (default 0) */
  int tv_scaling;                        /* 1 (default) = the tube draws the picture at the size of the window; 0 = only the colours are blended and `scale` and the CRT preset show the result */
  int tv_dots;                           /* 0..100: how far dots and stripes blend */
  int tv_softness, tv_bleed;             /* 0..100: how much the whole picture gets of what a television did to brightness and to colour */
  int tv_brightness, tv_colour, tv_warmth; /* 50..150 and 0..200 percent; -100 cool .. 100 warm */
  int tv_scanlines, tv_mask, tv_curvature, tv_glow; /* 0..100, only with tv_scaling, like the next */
  int tv_phosphors;                      /* SvTvPhosphors */
  int vsync, show_fps;
  int perf_overlay;             /* SEG-125: 0 off (default), 1 player view, 2 developer view; only offered when the console adapter attached a collector */
  SvWidescreenMode widescreen;  /* requested mode, default Original */
  SvSideStyle widescreen_side_style; /* SEG-123: side-area presentation of a generic extension, default Comfort */
  int widescreen_width;         /* SEG-123: target presentation aspect 0 (4:3) .. 100 (16:9), linear in the ratio; default 100 */
  SvDisplayRatio widescreen_ratio; /* SEG-139: exact target aspect (4:3 .. 32:9); {0, 0} (default) = unset: the legacy widescreen_width above applies unchanged. Global file only, never in a per-game profile */
  /* ADR 0377: presentation effects; offered only when the console adapter names them (sv_host_set_effects). Defaults: all off. */
  SvStereoMode stereo;          /* anaglyph 3D */
  int stereo_depth;             /* SV_STEREO_DEPTH_MIN..MAX pixels between the eyes for the far plane */
  int hardware;                 /* ADR 0398: 1 = the graphics processor draws the picture where the adapter can (default 0: the console's own way) */
  int resolution;               /* ADR 0398: SV_RESOLUTION_WINDOW or 1..SV_RESOLUTION_MAX; only for that renderer */
  int antialias;                /* ADR 0399: SvAntialias, default SV_AA_4X; these seven, too, only for that renderer */
  int smooth_polygons, smooth_sprites, smooth_layers; /* SvSmoothing: textures of free-form shapes, of upright sprites, and scroll layers */
  int mesh_blend;               /* 1 (default) = a sprite the console draws as a mesh of dots is really half transparent */
  int smooth_fades;             /* 1 = colour fades move with Smooth Motion too */
  int fps_target;               /* SV_FPS_CONSOLE, SV_FPS_DISPLAY or SV_FPS_MIN..MAX pictures per second */
  SvBlendMode blend;            /* dither blending */
  SvVolumeMode volume;          /* ADR 0379: solid layers with sides, shadows and light */
  /* ADR 0419: a mod's own picture (render.canvas); resolution, antialias and fps_target above serve it too */
  int canvas;                   /* 1 (default) = shown where the mod draws one, 0 = the game's own picture */
  int other_player;             /* ADR 0427: SvOtherPlayer: where the other player's picture goes, when a mod draws one for each */
  int net_info;                 /* ADR 0428: SvNetInfoMode: the connection while two play online: 0 off, 1 simple (default), 2 advanced */
  int canvas_shadows, canvas_reflections, canvas_detail; /* SvCanvasQuality; detail from SV_CANVAS_LOW */
  int canvas_glow, canvas_field; /* percent of what the mod asks for */
  int canvas_style;             /* SvCanvasStyle */
  int canvas_choices;           /* the mod's options, a decimal digit each from option 1 on: 0 = as the mod starts, 1 = its first choice .. 8 */
  int window_w, window_h;                /* last windowed size in points, 0 = default */
} SvVideoSettings;

typedef struct SvAudioSettings {
  int volume; /* 0..100, playback gain only */
  int muted;
} SvAudioSettings;

#define SV_PLAYERS 2
/* ADR 0426: Automatic follows what the game's own header says it supports. */
typedef enum SvPadType { SV_PAD_TYPE_AUTO = 0, SV_PAD_TYPE_THREE = 1, SV_PAD_TYPE_SIX = 2, SV_PAD_TYPE_COUNT } SvPadType;
typedef struct SvBindings {
  int key[SV_PLAYERS][SV_ACT_COUNT]; /* SDL scancode, 0 = unbound */
  int pad[SV_PLAYERS][SV_ACT_COUNT]; /* SDL_GamepadButton, -1 = unbound */
} SvBindings;

typedef struct SvSettings {
  SvVideoSettings video;
  SvAudioSettings audio;
  int deadzone;      /* analog stick dead zone, percent 5..60 */
  int menu_key;      /* scancode of the pause-menu key; Escape always works too */
  SvBindings bind[SV_SYSTEM_COUNT];
  char pad_name[64]; /* preferred gamepad name for Player 1, empty = first connected */
  int cpu_speed;     /* ADR 0378: 0 = the console's processor speed (default), 1..SV_CPU_SPEED_MAX = faster steps; offered only when the adapter names SV_FX_CPU. It changes the game's timing. */
  int rumble;        /* SEG-153-T085: 1 = a mod's rumble requests drive the gamepads (default), 0 = never */
  int pad_type[SV_PLAYERS]; /* ADR 0426: the Genesis / Sega CD pad in each port (SvPadType). It belongs to a game (its profile) */
  int rewind_low;    /* ADR 0394: 1 = small pictures of rewind moments and save states (less memory), 0 = the game's own resolution (default) */
  int ratio_rejected; /* SEG-139: transient, never saved: 1 when the loaded file held a video.widescreen_ratio that is not a valid 4:3..32:9 ratio and was ignored (the legacy width applies); cleared when the user picks an aspect */
} SvSettings;

/* Scancodes (USB HID) and buttons used by the defaults and by host hotkeys; sv_host.c static-asserts them against SDL. */
enum {
  SV_KEY_A = 4, SV_KEY_B = 5, SV_KEY_C = 6, SV_KEY_D = 7, SV_KEY_G = 10, SV_KEY_H = 11, SV_KEY_I = 12, SV_KEY_J = 13, SV_KEY_K = 14, SV_KEY_L = 15, SV_KEY_N = 17, SV_KEY_O = 18, SV_KEY_P = 19, SV_KEY_Q = 20, SV_KEY_T = 23,
  SV_KEY_S = 22, SV_KEY_W = 26, SV_KEY_Y = 28,
  SV_KEY_U = 24, SV_KEY_X = 27, SV_KEY_Z = 29, SV_KEY_RETURN = 40, SV_KEY_ESCAPE = 41, SV_KEY_BACKSPACE = 42, SV_KEY_DELETE = 76,
  SV_KEY_F11 = 68, SV_KEY_F12 = 69, SV_KEY_RIGHT = 79, SV_KEY_LEFT = 80, SV_KEY_DOWN = 81, SV_KEY_UP = 82, SV_KEY_RSHIFT = 229,
  SV_KEY_F1 = 58, SV_KEY_F10 = 67,
  SV_KEY_F5 = 62, SV_KEY_F7 = 64, SV_KEY_F8 = 65   /* SEG-131: quick save, rewind, quick load */
};
enum {
  SV_PAD_SOUTH = 0, SV_PAD_EAST = 1, SV_PAD_WEST = 2, SV_PAD_NORTH = 3, SV_PAD_BACK = 4, SV_PAD_GUIDE = 5, SV_PAD_START = 6,
  SV_PAD_DPAD_UP = 11, SV_PAD_DPAD_DOWN = 12, SV_PAD_DPAD_LEFT = 13, SV_PAD_DPAD_RIGHT = 14,
  SV_PAD_LSHOULDER = 9, SV_PAD_RSHOULDER = 10,
  /* The analog triggers as buttons, on a console with enough of them (Saturn, and the Genesis six-button pad). Above every SDL_GamepadButton. */
  SV_PAD_LTRIGGER = 29, SV_PAD_RTRIGGER = 30
};

/* Which actions a console exposes for a player, and their labels there. */
int sv_action_available(SvSystem system, int player, SvAction action);
const char *sv_action_label(SvSystem system, SvAction action);
const char *sv_system_name(SvSystem system);
int sv_system_has_triggers(SvSystem system);   /* L and R are buttons of its pad, on the triggers: Saturn and Dreamcast */
const char *sv_system_key(SvSystem system); /* short stable name: settings keys and screenshot files */

void sv_settings_defaults(SvSettings *settings);
void sv_bindings_defaults(SvSettings *settings, SvSystem system);
void sv_video_defaults(SvVideoSettings *video);
/* Loads the CRT tuning of `preset` into the video settings (and selects it). SV_CRT_CUSTOM leaves the numbers untouched. */
void sv_apply_crt_preset(SvVideoSettings *video, SvCrtPreset preset);
const char *sv_crt_preset_name(SvCrtPreset preset);

/* Fallback Level 3 -> Level 2 -> Original: the mode that is actually rendered. NULL `caps` (no provider) means nothing is supported. */
SvWidescreenMode sv_widescreen_effective(SvWidescreenMode requested, const SvWidescreenCaps *caps);
const char *sv_widescreen_name(SvWidescreenMode mode);        /* menu / launcher label */
const char *sv_widescreen_description(SvWidescreenMode mode); /* one-sentence explanation shown beneath the selector */
/* Honest per-selection support text (requested vs capability); empty string for Original with nothing to explain. */
const char *sv_widescreen_status(SvWidescreenMode requested, const SvWidescreenCaps *caps);

/* Clamps every field into its documented range. Called after every parse and every edit. */
void sv_settings_sanitize(SvSettings *settings);

/* Text form: `key=value` lines. Unknown keys and malformed lines are ignored; values are clamped. Returns the number of recognised
 * keys. Never fails on bad content (a damaged file leaves defaults), and bounds its work (input capped at 32 KiB). */
size_t sv_settings_parse(SvSettings *settings, const char *text, size_t length);
/* Serializes into `out` (NUL terminated). Returns the length, or 0 when `cap` is too small. */
size_t sv_settings_format(const SvSettings *settings, char *out, size_t cap);
/* File helpers: load keeps defaults when the file is missing or damaged; save is atomic (temporary file + rename). 0 == ok. */
int sv_settings_load(SvSettings *settings, const char *path);
int sv_settings_save(const SvSettings *settings, const char *path);

/* ---- SEG-123 amendment: per-game widescreen profile (video.widescreen, video.widescreen_side_style, video.widescreen_width only) ----
 * Identity: platform id ([a-z0-9-], 1..24, e.g. genesis, master-system, sega-cd) + the full 64-hex SHA-256 of the game; anything else is refused and no path is built. */
int sv_profile_identity_valid(const char *platform, const char *sha256);
/* `<directory of settings_path>/viewer-widescreen/<platform>-<lowercase sha256>.cfg`; 0 ok, -1 invalid identity/too long. The directory name is `viewer-widescreen`. */
int sv_profile_path(const char *settings_path, const char *platform, const char *sha256, char *out, size_t cap);
/* Reads the file (bounded, damaged content ignored) and overlays ONLY the three keys that are present onto `settings`. Returns the number of keys applied (0 = missing/empty). */
size_t sv_profile_load(SvSettings *settings, const char *path);
/* Atomically writes the three keys of `video`. 0 ok. The directory must exist. */
int sv_profile_save(const SvVideoSettings *video, const char *path);

/* ---- SEG-122 (ADR 0266): the widescreen profile of one verified PATCHED variant ----
 * Precedence: global file < original-game profile < the patch's typed presentation defaults < this variant's own profile. The variant profile lives next to the
 * original-game one as `viewer-widescreen/<platform>-<sha256>+<patch identity>.cfg` (same three keys), so a change made while playing Patched never touches the
 * original game's profile or the global file, and Vanilla never reads it. */
int sv_patch_profile_path(const char *settings_path, const char *platform, const char *sha256, const char *patch_identity, char *out, size_t cap);
/* Applies the patch defaults (either name may be NULL/empty = not stated) to settings->video.widescreen / widescreen_side_style by their exact stable names; the width is
 * never touched (it is inherited). Returns 0 when something valid was applied, -1 (nothing changed) for an unknown name or when nothing is stated. */
int sv_patch_defaults_apply(SvSettings *settings, const char *widescreen, const char *side_style);
/* ADR 0381: the other options a patch may start with, as `name=value;name=value` with the names and values of mod.toml's [presentation]. An option the patch states belongs
 * to the variant's profile (saved there, never to the global file); one it does not state stays the player's global setting. */
enum { SV_OPT_BLEND = 1, SV_OPT_CPU = 2, SV_OPT_FPS = 4, SV_OPT_STEREO = 8, SV_OPT_VOLUME = 16,
  /* ADR 0399: not a patch's: the hardware renderer's options, which belong to a game (its profile) */
  SV_OPT_HARDWARE = 32, SV_OPT_RESOLUTION = 64, SV_OPT_ANTIALIAS = 128, SV_OPT_POLYGONS = 256, SV_OPT_SPRITES = 512, SV_OPT_LAYERS = 1024, SV_OPT_MESH = 2048, SV_OPT_FADES = 4096,
  SV_OPT_RENDERER = 4 | (8192 - 32),
  /* ADR 0419: a mod's own picture: they belong to the game's (the variant's) profile */
  SV_OPT_CANVAS = 8192, SV_OPT_CANVAS_SHADOWS = 16384, SV_OPT_CANVAS_REFLECTIONS = 32768, SV_OPT_CANVAS_DETAIL = 65536, SV_OPT_CANVAS_GLOW = 131072, SV_OPT_CANVAS_FIELD = 262144, SV_OPT_CANVAS_STYLE = 524288,
  SV_OPT_CANVAS_CHOICES = 1048576, SV_OPT_CANVAS_ALL = 4 | 64 | 128 | (2097152 - 8192),
  SV_OPT_PAD1 = 2097152, SV_OPT_PAD2 = 4194304, SV_OPT_PADS = 2097152 | 4194304 /* ADR 0426 */ };
/* ADR 0418: the looks of the CRT television. A new settings file has the first; SV_TV_CUSTOM is any other mix. */
typedef enum SvTvPreset { SV_TV_SHARP = 0, SV_TV_CLEAN, SV_TV_LIVING_ROOM, SV_TV_ARCADE, SV_TV_OLD_SET, SV_TV_CUSTOM } SvTvPreset;
typedef enum SvTvPhosphors { SV_TV_STRIPES = 0, SV_TV_SLOTS, SV_TV_DOTS, SV_TV_PHOSPHORS } SvTvPhosphors;
void sv_tv_preset_apply(SvVideoSettings *video, SvTvPreset preset); /* SV_TV_CUSTOM changes nothing; tv_scaling is not part of a look */
SvTvPreset sv_tv_preset(const SvVideoSettings *video);
const char *sv_tv_preset_name(SvTvPreset preset);
void sv_canvas_preset_apply(SvVideoSettings *video, SvCanvasPreset preset);
SvCanvasPreset sv_canvas_preset(const SvVideoSettings *video);
/* A mod's option (from 1): the choice in effect, from 0, and changing it. */
int sv_canvas_choice(const SvVideoSettings *video, int option, int count, int initial);
void sv_canvas_choose(SvVideoSettings *video, int option, int choice);
/* Sets every option a preset names (not `hardware` itself); SV_HW_CUSTOM changes nothing. The second tells which preset the settings are. */
void sv_hardware_preset_apply(SvVideoSettings *video, SvHardwarePreset preset);
SvHardwarePreset sv_hardware_preset(const SvVideoSettings *video);
const char *sv_hardware_preset_name(SvHardwarePreset preset);
/* Applies the text and returns 0 with the SV_OPT_* bits it states (NULL/empty = none); -1 and nothing changed for anything unknown, repeated or malformed. */
int sv_patch_options_apply(SvSettings *settings, const char *text, unsigned *stated);
void sv_options_copy(SvSettings *to, const SvSettings *from, unsigned options);
int sv_options_equal(const SvSettings *a, const SvSettings *b, unsigned options);
/* sv_profile_load / sv_profile_save plus the named options. */
size_t sv_profile_load_options(SvSettings *settings, const char *path, unsigned options);
int sv_profile_save_options(const SvSettings *settings, const char *path, unsigned options);

/* Conflicts. A key or pad button may drive only one action of one player of a console. Returns 1 and fills the owner when `code` is
 * already bound to something other than (player, action). */
typedef struct SvBindingOwner { int player; SvAction action; } SvBindingOwner;
int sv_find_key_conflict(const SvSettings *settings, SvSystem system, int key, int player, SvAction action, SvBindingOwner *owner);
int sv_find_pad_conflict(const SvSettings *settings, SvSystem system, int button, int player, SvAction action, SvBindingOwner *owner);
/* Keys that can never be game bindings (menu key, Escape, host hotkeys). */
int sv_key_reserved(const SvSettings *settings, int key);
/* Assigns with conflict resolution: the previous owner of `code` becomes unbound and is reported through `moved_from` (may be NULL).
 * Returns 0 ok, -1 reserved/invalid code. */
int sv_assign_key(SvSettings *settings, SvSystem system, int player, SvAction action, int key, SvBindingOwner *moved_from, int *had_conflict);
int sv_assign_pad(SvSettings *settings, SvSystem system, int player, SvAction action, int button, SvBindingOwner *moved_from, int *had_conflict);

/* Stick/dpad helper: converts a signed 16-bit axis to -1/0/+1 with the dead zone `percent` (hysteresis-free, pure). */
int sv_axis_direction(int value, int deadzone_percent);

#ifdef __cplusplus
}
#endif
#endif
