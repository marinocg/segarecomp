#ifndef SEGARECOMP_VIEWER_SV_HOST_H
#define SEGARECOMP_VIEWER_SV_HOST_H

/*
 * The shared SDL3 host of the in-game viewers (Genesis and Master System).
 *
 * It owns the window, the event pump, persistent settings, gamepads, the video presenter (layout, nearest/integer scaling, CRT presets),
 * the pause overlay, screenshots and playback-only audio gain. It does NOT own any guest execution: the console adapters keep their own
 * run loops and call sv_host_service() at their existing deterministic sampling points and sv_host_present() with a finished RGB frame.
 * While the pause menu is open the call to sv_host_service() simply does not return, so the guest does not advance.
 *
 * Headless targets never link this library.
 */
#include <stddef.h>
#include <stdint.h>

#include "sv_layout.h"
#include "sv_settings.h"
#include "sv_state.h"

struct SDL_AudioStream;
struct SDL_GPUDevice;
struct SDL_GPUTexture;

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SvHost SvHost;

typedef struct SvDiagnostics {
  int audio_active;            /* an audio device is open */
  uint32_t audio_queued_ms;    /* playback queue, 0 when unknown */
  uint64_t audio_dropped;      /* chunks the adapter had to drop */
  uint64_t guest_frames;       /* frames the adapter has run (0 = not reported) */
} SvDiagnostics;
typedef void (*SvDiagnosticsFn)(void *ctx, SvDiagnostics *out);

typedef struct SvHostConfig {
  SvSystem system;
  const char *title;           /* window title */
  int picture_w, picture_h;    /* nominal picture size (initial window size) */
  int max_w, max_h;            /* largest picture the adapter will present */
  int default_scale;           /* initial window = picture * scale when no window size was saved; 0 = 3 */
  int can_reset;               /* 1 only where the adapter has a proven safe reset seam */
  const char *rom_sha256;      /* optional, 64 hex characters, shown in System */
  /* SEG-123: per-game widescreen profile identity. `platform_id` ([a-z0-9-], e.g. "genesis", "master-system", "sega-cd") and `profile_id` (the full 64-hex SHA-256
   * of the game; NULL falls back to rom_sha256). Without a valid pair there is no per-game profile and the widescreen preferences are the global ones. */
  const char *platform_id;
  const char *profile_id;
  /* SEG-122: a verified, selected Patched variant (set by the launcher only for such a program): its full identity (64 hex) and the patch's typed presentation defaults
   * (stable setting names). Honoured only with a valid per-game identity above; anything invalid or incomplete means no override at all. NULL = Vanilla / no patch. */
  const char *patch_id;
  const char *patch_widescreen;
  const char *patch_side_style;
  const char *patch_options;       /* ADR 0381: `name=value;...` (sv_patch_options_apply); the same rules */
  /* SEG-139-T004: the verified package's geometry declaration as the compact text of sv_geomdecl_parse (NULL/empty = the package declares nothing: nothing is claimed
   * and nothing is restricted). Anything unreadable fails closed: no provider content is shown as authored. */
  const char *geometry_declaration;
  SvDiagnosticsFn diagnostics; /* optional */
  void *diagnostics_ctx;
  /* Optional (NULL = the platform extends nothing: both enhanced levels are Unavailable and the picture stays Original). Called from the
   * menu/presentation thread between guest slices; it only reports what the viewer can currently do and must not touch guest state. */
  void (*widescreen_caps)(void *ctx, SvWidescreenCaps *out);
  void *widescreen_ctx;
  int want_canvas;             /* ADR 0419: the program holds a mod that draws its own picture: the window is opened on the graphics processor for it, and its options are saved for this game */
  int want_gpu;                /* ADR 0398: open the window on SDL's GPU interface if a graphics processor supports it, so that the adapter can draw on it (sv_host_gpu) */
  void (*repaint)(void *ctx);  /* ADR 0399: an option of the hardware renderer changed in the pause menu: draw the shown moment again and hand it to sv_host_show_fine. Optional */
  void *repaint_ctx;
  void (*picture)(void *ctx);  /* ADR 0432: somebody wants the picture behind the one of sv_host_show_fine now (a screenshot): hand it over with sv_host_keep_picture. For an adapter that only draws it then. Optional */
  void *picture_ctx;
} SvHostConfig;

/* Opens SDL video (+ gamepad when available), the window and the renderer, and loads the persistent settings. NULL on failure. */
SvHost *sv_host_open(const SvHostConfig *config);
/* Saves settings if changed and tears everything down (including SDL_Quit). */
void sv_host_close(SvHost *host);

/* The left stick of a player's gamepad, for a console that had an analog pad: right and down are positive, 0 0 inside the dead zone. `pad` below
 * counts the stick as the D-pad; `buttons` is the same mask without it. */
typedef struct SvStick {
  int16_t x, y;
  uint16_t buttons;
} SvStick;

typedef struct SvSample {
  uint16_t pad[SV_PLAYERS]; /* SV_ACTION_BIT masks; the SMS Pause bit is true for a held press or a tap since the previous sample */
  int quit;                 /* the window was closed or Quit/Return was confirmed */
  int reset;                /* a confirmed reset (only when config.can_reset) */
  SvStick stick[SV_PLAYERS];
  int menu_was_open;        /* the pause overlay ran during this call (the guest was not advanced meanwhile) */
} SvSample;

/* Pumps events and samples input. Opens the pause overlay (blocking) on the menu key / gamepad Back button. */
void sv_host_service(SvHost *host, SvSample *out);
/* Presents one finished frame (RGB24, `pitch` bytes per row). Returns 0 on success. */
int sv_host_present(SvHost *host, const uint8_t *rgb24, int width, int height, int pitch);
/* SEG-118: presents one finished frame like sv_host_present, optionally with a borrowed extended surface built around it (Level 2). The native picture
 * is always the authority: when `ext` is NULL or fails sv_extended_surface_check against this frame (identity, geometry, pitch, size, status, mode) the
 * original picture is presented unchanged for this frame and a bounded rejection counter is incremented; nothing from a rejected surface is read beyond
 * the check. The surface is read only during this call. CRT presets, fit/integer scaling, fullscreen and resize apply to the extended picture exactly as
 * to the original, and the native pixels in the centre are always taken from `rgb24`, never from the surface. Returns 0 on success. */
int sv_host_present_extended(SvHost *host, const uint8_t *rgb24, int width, int height, int pitch, uint64_t sequence, const SvExtendedSurface *ext);
/* Extension of the last presented frame in source pixels per side (0 = the original picture was shown), and bounded counters: surfaces accepted,
 * surfaces offered but rejected, and frame-texture (re)creations (constant at unchanged geometry). Test/diagnostic seams. */
int sv_host_extension_side(const SvHost *host);
void sv_host_extension_stats(const SvHost *host, uint32_t *accepted, uint32_t *rejected, uint32_t *texture_creations);
/* SEG-123: what the last presented frame shows at its sides: PASSTHROUGH (original picture, Raw, or an AUTHORED surface under Comfort), COMFORT or BORDERS;
 * and the provenance of the extension on screen (GENERIC when there is none). The treatment follows `video.widescreen_side_style` and the provenance
 * the producer declared, never the mode, the status or the pixels. Applied at once when the style changes; presentation only. */
SvSideTreatment sv_host_side_treatment(const SvHost *host);
/* Visible side width of the frame on screen in source pixels per side (<= the produced `sv_host_extension_side`), from `video.widescreen_width` and the native geometry. */
int sv_host_visible_side(const SvHost *host);
/* ADR 0315: the visible extension columns left and right of the picture (both 0 when none is shown). Equal to sv_host_visible_side on each side for a centred surface; an asymmetric surface is shown whole. */
void sv_host_visible_columns(const SvHost *host, int *left, int *right);
/* 1 when this game has a valid identity (widescreen preferences are saved per game); path of its profile file (NULL when none). */
int sv_host_profile_active(const SvHost *host);
const char *sv_host_profile_path(const SvHost *host);
/* SEG-122: 1 when a verified patch's presentation defaults are active for this run (the Video menu says so). */
int sv_host_patch_defaults_active(const SvHost *host);
SvExtSource sv_host_extension_source(const SvHost *host);
/* SEG-148-T015: 1 while the frame shown declared a sprite replacement the view cannot show whole: the game's own picture is shown and none of the replacement is drawn. */
int sv_host_replacement_withheld(const SvHost *host);
/* W04: rows of the shown frame whose Comfort fill was replaced by verified provider pixels (0 for an authored frame, Raw, Borders and every frame without row provenance). */
int sv_host_authored_rows(const SvHost *host);
/* SEG-139-T004: names the scene the following frames belong to (a declared scene id; NULL or "" = unscoped). Bounded copy; a scene the package did not declare is accounted
 * in the unscoped bucket. Provider/adapter-supplied, never inferred by the host. */
void sv_host_set_scene(SvHost *host, const char *scene);

/* SEG-140-T004 (ADR 0303): diagnostics of the positioned/layered overlays. `rejected` is the saturating count of layers the planner rejected over the session (planned per presented frame
 * against that frame's geometry); `last_index`/`last_reason` (an SvOvReject, see sv_ovl_reject_name) describe the most recent rejection (-1 / 0 = none yet). Any pointer may be NULL. */
void sv_host_overlay_diag(const SvHost *host, uint32_t *rejected, int *last_index, int *last_reason);
/* Coverage report of the frames presented through sv_host_present_extended: stable JSON (sv_cov_report_json); returns the length needed (snprintf-like). */
size_t sv_host_coverage_json(const SvHost *host, char *buf, size_t cap);
/* 1 when the last extended frame was outside the declared aspect range and was therefore presented through the generic path (provider content dropped). */
int sv_host_geometry_fallback(const SvHost *host);
/* SEG-139-T004: one honest sentence about the package's declared aspect range for the Video page ("" when the package declares nothing): the range, whether the aspect now requested is
 * inside it, and (when frames have been accounted) how many scenery/hud/actors frames were delivered inside the range. Pure text, bounded by `cap`. */
void sv_host_geometry_note(const SvHost *host, char *buf, size_t cap);
/* Re-applies the side style to the frame already shown (also done by sv_host_apply_settings and by the menu). */
void sv_host_restyle(SvHost *host);
/* Registers the adapter's playback stream so volume/mute (gain only) and pause apply; NULL unregisters. */
void sv_host_set_audio(SvHost *host, struct SDL_AudioStream *stream);
/* Shows the final state of a stopped guest instead of a blank window and waits for a key/button/close. Returns immediately on a
 * headless video driver or when SEGARECOMP_VIEWER_NO_STOP_SCREEN is set. */
void sv_host_stop_screen(SvHost *host, const char *title, const char *detail);
/* Called when the guest stopped on code the build does not contain. In a launcher play session (SEGARECOMP_AUTO_SAVE=1) keeps the newest rewind moment as
 * the automatic state, so another build of the game can resume from it. 1 when a state was written; 0 otherwise (no session, no history, no states). */
int sv_host_keep_recovery_state(SvHost *host);
/* SEG-131 (ADR 0278): registers the adapter's whole-machine save-state / rewind capabilities (copied; NULL unregisters). Without a provider the pause menu shows
 * accurate disabled Save State / Load State / Rewind rows. The provider is called only from sv_host_service (the adapter's snapshot barrier). */
void sv_host_set_state_provider(SvHost *host, const SvStateProvider *provider);
/* SEG-146-T006: the adapter's session recorder (sv_session.h) as a pause-menu entry. `status` fills a short text and returns 0 idle, 1 recording, 2 replaying, 3 recording-is-ending; `stop` asks the adapter to end the recording at its next guest-frame boundary (0 = accepted, nonzero = failed; `message` says what happened). The host calls both only from sv_host_service (the frame barrier).
 * Registering shows the "Stop recording" row (disabled with a reason unless a recording is in progress); NULL unregisters (no row). */
typedef struct SvSessionControl {
  void *ctx;
  int (*status)(void *ctx, char *text, size_t cap);
  int (*stop)(void *ctx, char *message, size_t cap);
} SvSessionControl;
void sv_host_set_session_control(SvHost *host, const SvSessionControl *control);
/* Test/automation seams: run quick save / quick load / the rewind surface as the F5 / F8 / F7 keys do. Return 0 when the action ran (success or a reported failure). */
/* SEG-131: opens the visual rewind surface (the F7 key, the pause-menu row and the two-trigger shortcut all call this). The guest is frozen while it is open; it
 * returns 1 when the player confirmed a moment and the adapter restored it (the game then continues from it), 0 when it was cancelled, unavailable or failed. */
int sv_host_open_rewind(SvHost *host);
int sv_host_quick_save(SvHost *host);
int sv_host_quick_load(SvHost *host);
/* Transient on-screen message (screenshot saved, binding changed, ...). */
void sv_host_toast(SvHost *host, const char *text);
/* ADR 0427: online play. A line that stays over the picture (and the menu) until it is replaced; NULL or "" = none. */
void sv_host_set_notice(SvHost *host, const char *text);
/* Shows the last picture and whatever lies over it once more: a game that waits for the other player still has a living window. */
void sv_host_refresh(SvHost *host);
/* Called about sixty times a second while a menu holds the game (pause menu, rewind, photo mode): the connection must not fall silent. NULL removes it. */
void sv_host_set_idle(SvHost *host, void (*idle)(void *ctx), void *ctx);
/* The other player's picture for the NEXT presented one: `w` x `hgt` RGB24 (at most the configured size), small in a corner, or sharing the window with the presented one. `side` (0 in the corner): widescreen
 * columns on each side of the `w`, so that `rgb24` has `w + 2 * side`. It is copied, and stays until the next call; NULL = none. */
void sv_host_set_second(SvHost *host, const uint8_t *rgb24, int w, int hgt, int side, int pitch, SvPlayersParts parts);
/* The video settings with the aspect a picture needs when two share the window (sv_geom_for_parts, with this program's declaration). */
SvVideoSettings sv_host_video_for(const SvHost *host, SvPlayersParts parts);
/* A mod of this program draws a picture for each player: the menu then offers where the other one goes. */
void sv_host_offer_players(SvHost *host);
/* Online the two pictures are at two computers (the menu's words). */
void sv_host_set_online(SvHost *host, int online);
/* ADR 0428: the connection to the other player: `read` is asked for the figures (sv_rollback.h) whenever the window is drawn, and the menu offers how much of them is shown. NULL removes it. */
struct SvNetplayInfo;
void sv_host_set_net_info(SvHost *host, void (*read)(void *ctx, struct SvNetplayInfo *out), void *ctx);
const SvSettings *sv_host_settings(const SvHost *host);
/* ADR 0426: whether the running game's header asks for a six-button pad (what the Automatic controller type means for it). Shown in the Controls page. */
void sv_host_set_auto_pad(SvHost *host, int six_button);
/* SEG-153-T085 (ADR 0355): rumbles the gamepad assigned to `player` (0 or 1): low/high-frequency motor strengths 0..65535 for duration_ms (0 stops). Presentation-only: nothing
 * happens when the player switched rumble off (settings.rumble), no pad is assigned or the pad cannot rumble. Returns 1 when a pad accepted the request. */
int sv_host_rumble(SvHost *host, int player, uint16_t low, uint16_t high, uint32_t duration_ms);
/* Stops every pad's rumble (rumble switched off, menu opened, session end). */
void sv_host_rumble_stop(SvHost *host);
/* Widescreen. REQUESTED is `sv_host_settings(host)->video.widescreen` (the saved preference, kept even when unsupported); CAPABILITY is what
 * the platform reports per level; EFFECTIVE is the fallback Level 3 -> Level 2 -> Original of the two. None of them is visible to the guest. */
void sv_host_widescreen_caps(const SvHost *host, SvWidescreenCaps *out);
SvWidescreenMode sv_host_widescreen_effective(const SvHost *host);
/* Bounded diagnostic: how many times a requested mode was selected that the platform could not honour (saturating). */
uint32_t sv_host_widescreen_fallbacks(const SvHost *host);
/* Replaces the settings as if they were edited in the menu (applies fullscreen/VSync/gain, sanitizes, persists). For automation and tests. */
void sv_host_apply_settings(SvHost *host, const SvSettings *settings);
/* Automation seam: `hook` is called once per frame while the pause overlay (or stop screen) is shown, with the finished overlay in the
 * back buffer (sv_host_capture_output reads it). Returning nonzero closes the overlay. NULL removes it. */
void sv_host_set_loop_hook(SvHost *host, int (*hook)(void *ctx, SvHost *host, int iteration), void *ctx);
/* Test/automation seams. */
const char *sv_host_renderer_name(const SvHost *host);
/* SEG-125 (ADR 0273): attaches the console adapter's performance collector (sv_perf.h). The host times its present call and texture upload into it
 * and draws the optional performance overlay from it; it never changes what is presented. NULL detaches. */
struct SvPerf;
void sv_host_set_perf(SvHost *host, struct SvPerf *perf);
/* ADR 0377: the presentation effects the console adapter implements (SV_FX_* bits, sv_effects.h). Only these appear in the video menu; without the call none does. */
void sv_host_set_effects(SvHost *host, unsigned effects);
/* ADR 0418: is the CRT television filter drawn now (chosen, and the graphics processor can)? It wants the console's own pixels: an adapter that draws finer ones, or blends dots itself, does not while this is 1. */
int sv_host_tv_active(const SvHost *host);
/* The dither blending to apply: the player's choice, but none under that filter, which does the same as a television did. */
SvBlendMode sv_host_blend(const SvHost *host);
/* ADR 0379: the depth rank (0 = the backdrop, 1..6 = the console's layers, far to near) of every pixel of the NEXT presented frame, one byte each, tightly packed: the native picture; the picture without the sprites a
 * replacement leaves out (NULL = none); the whole extended surface (NULL = none). Read during that call. A frame without ranks is shown flat. Only for an adapter that offers SV_FX_VOLUME. */
void sv_host_set_ranks(SvHost *host, const uint8_t *native, const uint8_t *replaced, const uint8_t *wide);
/* ADR 0419: a mod's own picture. `store` (sv_canvas_store.h) is the adapter's recorder's and must live until it is replaced or the host is closed; NULL = none. While its scene is visible and the player's setting is on,
 * that is drawn over the whole window in place of the presented picture, which is still presented as always. The phase belongs to the NEXT present: 1 (default) = the newest scene, less = on the way to it (Smooth Motion). */
struct SvCanvasStore;
enum { SV_CANVAS_NONE = 0, SV_CANVAS_NO_GPU, SV_CANVAS_FAILED, SV_CANVAS_READY };
void sv_host_set_canvas(SvHost *host, const struct SvCanvasStore *store);
void sv_host_set_canvas_phase(SvHost *host, float phase);
/* The newest scene belongs to the pictures shown from now on. When the mod has made another one before the last of them is shown, sv_host_set_canvas_phase keeps them at the scene they were moving to: the store
 * holds two scenes, and the same moment between the newer two would be a step back (ADR 0436). */
void sv_host_mark_canvas(SvHost *host);
int sv_host_canvas_state(const SvHost *host);
/* The photo mode: the game stands still, the camera is the player's. A modal loop like the pause menu; 0 when there is no such picture. */
int sv_host_open_photo(SvHost *host);
/* ADR 0398: the graphics processor the window is on, for an adapter that draws there itself; NULL without `want_gpu`, without one that takes the shader formats (SPIR-V, MSL), or if it is a program that only acts as one
 * (SEGARECOMP_VIEWER_GPU=any allows that, SEGARECOMP_VIEWER_GPU=off asks for none). Everything made on it must be released before sv_host_close. */
struct SDL_GPUDevice *sv_host_gpu(const SvHost *host);
/* Shows `texture` (RGBA8, `width` x `height`, made for sampling) in place of the last presented picture, at the same place in the window, until the next sv_host_present. It must live as long as it is shown; the menu shows it
 * too. Screenshots and state thumbnails keep using the picture. Returns 0 on success. */
int sv_host_keep_picture(SvHost *host, const uint8_t *rgb24, int width, int height, int pitch);   /* like sv_host_present without showing it: sv_host_present_fine follows */
int sv_host_show_fine(SvHost *host, struct SDL_GPUTexture *texture, int width, int height);   /* the same without presenting; NULL shows the kept picture */
int sv_host_present_fine(SvHost *host, struct SDL_GPUTexture *texture, int width, int height);
/* ADR 0401: how many dots of its own the adapter should show beside the picture, left and right, so that it fills the aspect the player chose: 0 in Original, or for a picture already that wide; at most `most`. The next
 * sv_host_present_fine / sv_host_show_fine textures hold them: they are `width + 2 * side` dots wide, and are placed so. */
int sv_host_plan_side(SvHost *host, int width, int height, int most);
/* The size in window pixels at which the last picture is shown. */
void sv_host_shown_size(const SvHost *host, int *width, int *height);
/* The refresh rate of the display the window is on, in millihertz; 0 when it is unknown. */
uint32_t sv_host_display_mhz(const SvHost *host);
/* The drawn rectangle (x, y, w, h) of the Video page's preset button `index` (0..3); returns 0 when that page is not on screen. */
int sv_host_ui_preset_rect(const SvHost *host, int index, int rect[4]);
/* The whole-number UI scale used for an output of this size in pixels (text is 13 px * scale). */
int sv_host_ui_scale(int out_w, int out_h);
int sv_host_menu_open(const SvHost *host);
/* Renders the current frame + overlays into the back buffer and returns the pixels of the output (caller frees with SDL_DestroySurface). */
struct SDL_Surface *sv_host_capture_output(SvHost *host);
/* Saves the last presented game picture (game pixels only) as PNG (BMP on older SDL); fills `path_out`. 0 == ok. */
int sv_host_screenshot(SvHost *host, char *path_out, size_t cap);
/* The same, of the picture as it is shown (widescreen and effects, no menu or notices). F12 takes this one; Shift+F12 takes sv_host_screenshot's. */
int sv_host_screenshot_shown(SvHost *host, char *path_out, size_t cap);

#ifdef __cplusplus
}
#endif
#endif
