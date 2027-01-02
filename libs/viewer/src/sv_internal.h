#ifndef SEGARECOMP_VIEWER_SV_INTERNAL_H
#define SEGARECOMP_VIEWER_SV_INTERNAL_H

#include <SDL3/SDL.h>

#include "sv_host.h"
#include "sv_font.h"
#include "sv_input_diag.h"
#include "sv_layout.h"
#include "sv_menu.h"
#include "sv_net_text.h"
#include "sv_perf.h"
#include "sv_rewind.h"
#define SV_VOLUME_TYPES
#include "sv_volume.h"
#include "sv_tv.h"

#define SV_MAX_PADS 4

/* SEG-131: the open rewind surface (NULL while closed). Entries and thumbnails are BORROWED from the adapter's provider, which cannot change them while the
 * guest is frozen; the textures are the host's and are destroyed with the surface. */
typedef struct SvRewindUi {
  SvRewindModel model;
  SvRewindLayout layout;
  SvRewindEntry *entries;       /* history entries, oldest first */
  SDL_Texture **tex;            /* lazily created, one per entry */
  int count;
  char error[128];              /* the last restore failure, shown in the surface */
  char note[128];               /* the retained history is shorter than the target (memory pressure) */
  Uint64 anim_start;
  float anim;                   /* 0 closed .. 1 open */
  int closing;                  /* 0 open, 1 cancelled, 2 restored */
  int hover;                    /* card index under the mouse, -1 none */
  int64_t span_ms;              /* age of the oldest retained moment */
} SvRewindUi;

typedef struct SvPadSlot {
  SDL_JoystickID id;
  char name[64];
  uint32_t buttons;
  uint32_t latched;            /* presses since the previous sample (a tap shorter than a sample still counts for Pause) */
  int ax, ay;
} SvPadSlot;

/* One set of working textures of the CRT pipeline (the game picture at window size, and the live preview of the Video page at its own size). */
typedef struct SvCrtState {
  SDL_Texture *rt;
  int rt_w, rt_h;
  SDL_Texture *scan_tex;
  int scan_h, scan_src_h, scan_strength;
  SDL_Texture *mask_tex;
  int mask_w, mask_strength;
  SvTvTargets tv;              /* ADR 0418 */
} SvCrtState;

typedef enum SvListenKind { SV_LISTEN_NONE = 0, SV_LISTEN_KEY, SV_LISTEN_PAD, SV_LISTEN_MENU_KEY } SvListenKind;

#define SV_CAPTURE_MAX 96  /* SEG-122: bounded list of automation-capture frames */
typedef struct SvReplacement {
  int declared;                              /* the surface names a replacement: its overlay, layers and virtual sprites are shown only together with `picture` */
  const uint8_t *picture;                    /* w * h * 3, tightly packed: the frame without the replaced sprites; NULL when the replacement cannot be whole */
  const uint8_t *unreplaced;                 /* the wide surface without the virtual sprites (NULL: it carries none); read during the present call only */
  int overlay, layers;                       /* the surface offered a fixed HUD overlay / positioned layers */
  uint32_t picture_px, left_px, right_px;    /* virtual-sprite pixels by region */
  int need_l, need_r;                        /* extension columns the producer made left / right of the picture */
} SvReplacement;

/* ADR 0420: what the inspector says about one pixel */
enum { SV_INSPECT_NONE, SV_INSPECT_STRIPES, SV_INSPECT_DOTS, SV_INSPECT_GAP, SV_INSPECT_SMALL };
typedef struct SvInspected { int x, y, what; Uint8 raw[3], shown[3]; } SvInspected;

struct SvHost {
  SvVolume volume;             /* ADR 0379 */
  const uint8_t *ranks_next[3];   /* one frame's: picture, picture without replaced sprites, wide surface */
  SvHostConfig cfg;
  SvSettings settings;
  char settings_path[1024];
  int settings_dirty;
  uint32_t widescreen_fallbacks; /* saturating count of selections the platform could not honour */
  SDL_Window *window;
  SDL_Renderer *renderer;
  SDL_Texture *frame_tex;      /* RGB24 streaming picture */
  struct SDL_GPUDevice *gpu;   /* ADR 0398: the device the renderer runs on, when the adapter asked for one and there is one */
  struct SDL_GPUTexture *fine; /* ADR 0398: the adapter's own finer drawing of the last picture, shown in its place */
  SDL_Texture *fine_tex;       /* the same for the renderer */
  int fine_side;               /* ADR 0401: dots of it beside the picture, left and right */
  unsigned profile_options;    /* ADR 0399: patch_options and those of the hardware renderer: saved for the game, not in the global file */
  /* ADR 0419 */
  const struct SvCanvasStore *canvas_store;   /* the adapter's; NULL = no mod draws a picture */
  struct SvCanvas *canvas;     /* the renderer, made with the first picture */
  struct SDL_GPUTexture *canvas_gpu_tex;
  SDL_Texture *canvas_tex;     /* its last picture */
  uint64_t canvas_scene;                      /* the scene sv_host_mark_canvas saw; 0 = not marked */
  float canvas_mix, canvas_phase;             /* 0 = the game's own picture .. 1 = the mod's; the moment between two scenes */
  Uint64 canvas_drawn_ns;
  uint64_t picture_serial;     /* counts the presented pictures' contents */
  int canvas_split, canvas_broken, canvas_told;
  int tv_split, tv_original;  /* ADR 0418: the untouched picture over the left half, for this session; the second while it is drawn */
  int tv_marks;               /* ADR 0420: what the search for patterns decided, in colours, in place of the television; for this session */
  int want_inspect;            /* the Freeze and Inspect row */
  struct {
    int open, cells;           /* cells = console pixels across the magnifier */
    uint64_t from;             /* pictures presented when the game last went on: with the next one it is held again */
    SDL_FRect shown;           /* the shown part of frame_tex, empty = another picture is shown */
    SvCrtState look, marks;
    SDL_Texture *probe;
    SvInspected last;          /* the pixel under the mouse, as last drawn */
  } inspect;
  struct { int open, moved, hints, taking; float yaw, pitch, zoom, pan[2], stick[4]; } photo;
  int keep_only;               /* sv_host_keep_picture is running */
  int tex_w, tex_h;
  int ext_shift;               /* ADR 0315: the picture starts at texture column ext_side + ext_shift (0 = centred) */
  int ext_top_rows;            /* ADR 0353: top rows of the retained surface recomposed by the producer (0 = none) */
  int ext_hud_rows;            /* ADR 0318: bottom rows of the retained surface that are a window-plane HUD band (0 = none) */
  int ext_side;                /* SEG-118: the frame texture holds an extended picture (native + ext_side px each side); 0 = the original picture */
  uint32_t ext_accepted, ext_rejected, tex_creations; /* saturating, bounded diagnostics */
  SvCovAccount cov_repeated;   /* ADR 0377: `cov` while a repeated picture is presented (it counts nothing) */
  SvCovAccount cov;            /* SEG-139-T004: the package's geometry declaration and the per-scene, per-component accounting */
  char cov_scene[SV_COV_ID_MAX + 1];
  SvGeomStatus geom_status;    /* SEG-139: the planner's verdict for the exact ratio on the last extended frame (SV_GEOM_OK when none is set) */
  int cov_fallback;            /* the last extended frame was outside the declared range and used the generic presentation */
  /* SEG-123: host-owned buffers allocated once at open (never per frame): the retained RAW accepted extension (so a style change in the paused menu is
   * applied at once and Raw is exact), the two treated side strips and the pure helper's scratch. */
  uint8_t *ext_raw;            /* (max_w + 2*SV_EXT_MAX_SIDE) x max_h RGB24, tightly packed at (last_w + 2*ext_side) * 3: points at ext_full or ext_bare, chosen by upload_picture */
  uint8_t *ext_full, *ext_bare; /* SEG-148-T015: the surface as produced, and the same without this frame's virtual sprites (shown while the replacement is withdrawn) */
  int ext_bare_valid;
  struct SvFrameAccount *account_next;   /* coverage of the frame being presented, booked once upload_picture knows what is shown */
  uint8_t *side_buf;           /* left strip then right strip, each ext_side x last_h RGB24 */
  uint8_t ext_rows[(SV_SIDE_MAX_ROWS + 7) / 8]; /* W04: row provenance of the retained generic surface (bit y), valid when ext_row_count > 0 */
  int ext_row_count;           /* rows set in ext_rows; 0 = none */
  int side_rows_applied;       /* authored rows left untouched by the latest Comfort fill */
  void *side_scratch;
  size_t side_buf_cap;
  SvExtSource ext_source;      /* provenance of the retained surface */
  SvWidescreenMode ext_prod_mode; /* mode the retained surface was produced as */
  uint8_t ovl_rgba[SV_OVERLAY_MAX * SV_OVERLAY_MAX * 4];   /* SEG-124: the retained HUD overlay of the accepted surface (private copy) */
  uint8_t ovl_scratch[SV_OVERLAY_MAX * SV_OVERLAY_MAX * 3];
  int ovl_w, ovl_h;                                         /* 0 = none */
  int ovl_fx, ovl_fy;                                       /* in-picture position when the visible side cannot hold it */
  /* SEG-140-T004 (ADR 0303): the retained positioned/layered overlays of the accepted surface (private copy; descriptors point into lay_pixels), the working buffer they are composed in,
   * and the bounded diagnostics of the planner (a rejection never stops the others). */
  SvOverlayLayer lay[SV_OVL_LAYERS_MAX];
  int lay_count, lay_overflow;                              /* layers retained / submitted beyond SV_OVL_LAYERS_MAX */
  uint8_t lay_pixels[SV_OVL_BUDGET_PIXELS * 4];
  uint8_t *lay_scratch;                                     /* (max_w + 2 * SV_EXT_MAX_SIDE) x max_h RGB24 */
  uint32_t lay_rejected;                                    /* saturating count of rejected layers over the session */
  int lay_last_index; SvOvReject lay_last_reason;           /* the most recent rejection (index -1 = none yet) */
  int lay_counted, lay_toasted;
  uint64_t capture_frames[SV_CAPTURE_MAX];  /* automation seam: 1-based presented-frame numbers whose composed output is saved (SEGARECOMP_VIEWER_CAPTURE_FRAMES) */
  int capture_count, capture_all_styles;
  char capture_dir[512];
  char profile_path[1100];     /* per-game widescreen profile file ('' = none: no trustworthy game identity) */
  SvVideoSettings global_ws;   /* the three widescreen fields as the GLOBAL file states them (written back unchanged) */
  int patch_defaults;          /* SEG-122: a verified patch's presentation defaults are in effect (profile_path then names the variant's own profile) */
  int global_cpu_speed, profile_cpu_speed;   /* ADR 0381: the same two values of SvSettings.cpu_speed */
  int global_pad_type[SV_PLAYERS], profile_pad_type[SV_PLAYERS];   /* ADR 0426: the same two values of SvSettings.pad_type */
  int auto_pad_six;            /* ADR 0426: what Automatic means for this game: 1 = six-button, 0 = three-button, -1 = not said */
  unsigned patch_options;      /* ADR 0381: SV_OPT_* the patch states; only these belong to the variant's profile and not to the global file */
  SvVideoSettings profile_ws;  /* the three fields as last loaded/saved for this game */
  int side_blocked;            /* the treatment could not be built: show no side (fail closed) */
  SvSideTreatment side_applied;   /* what the last uploaded frame shows at the sides (PASSTHROUGH when there is no extension) */
  uint8_t *last_rgb;           /* the last presented picture (tightly packed RGB24): points at plain_rgb or repl_rgb, chosen by upload_picture */
  /* SEG-148-T015 (ADR 0360): the game's own picture, and the one without the sprites a HUD replaces; the second is shown only while the whole replacement is visible (re-judged on every upload) */
  uint8_t *plain_rgb, *repl_rgb;
  SvReplacement repl;          /* what the retained repl_rgb depends on; repl.declared == 0: the surface replaces nothing */
  const SvReplacement *repl_next;   /* handed to the next present_frame */
  int repl_withheld;           /* a replacement was declared but the current view cannot show all of it: none of it is drawn and the game's own picture is shown */
  int last_w, last_h;
  uint64_t frames_presented;
  SvTv tv;                     /* ADR 0418: empty until the filter is first wanted, and where nothing can draw it */
  SvCrtState crt, crt_preview;   /* CRT working textures: the picture, and the Video page's live preview */
  SDL_Texture *font_tex;          /* the 1-bit bitmap font atlas as an RGBA texture (built on first use) */
  SDL_Texture *wordmark;          /* assets/wordmark.png when available (the header falls back to Silkscreen text) */
  int wordmark_tried;
  int last_ui_scale;
  /* ADR 0427 */
  char notice[128];
  void (*idle)(void *ctx);
  void *idle_ctx;
  SDL_Texture *second_tex;
  SvCrtState crt_second;
  int second_w, second_h, second_side, players_offered, online;   /* second_w == 0: none */
  SvPlayersParts second_parts;
  void (*net_read)(void *ctx, struct SvNetplayInfo *out);   /* ADR 0428: NULL = this program does not play online */
  void *net_ctx;
  /* input */
  uint8_t key_held[512];
  uint8_t key_latch[512];
  SvPadSlot pads[SV_MAX_PADS];
  SvDiagHid hid[SV_DIAG_MAX_HID];
  int hid_count, hid_scanned;  /* the last on-demand OS-level Nintendo HID scan */
  SDL_Thread *hid_thread;
  SDL_AtomicInt hid_done;
  SvDiagHid hid_pending[SV_DIAG_MAX_HID]; /* worker-owned until hid_done is published */
  int hid_pending_count;
  char hid_error[96];
  SvDiag *diag;                /* the one detection engine (shared with the launcher): owns the opened gamepads */
  int pad_count;
  int quit;
  int resume_tried, auto_saved;   /* the automatic slot: read at the first service point, written once on quitting */
  SDL_Rect game_rect;             /* where the picture was last drawn, in output pixels (for the screenshot) */
  int reset;
  /* audio */
  SDL_AudioStream *audio;
  /* overlay */
  SvMenu menu;
  int menu_open;
  int last_input_pad;          /* hint footer shows gamepad cues after pad input */
  int bind_player;             /* controls page: player being edited */
  struct { SvListenKind kind; int player; SvAction action; Uint64 started; Uint64 after_ts; } listen;
  unsigned char bind_col[16];  /* Controls: the focused column (0 keyboard, 1 gamepad) per binding row, kept across page rebuilds */
  struct { char text[96]; Uint64 until; } toasts[3]; /* concurrent notifications, oldest first: one never hides another */
  int toast_count;
  char conflict_msg[120];     /* Controls page: the last binding conflict, shown until the next change */
  SDL_Texture *icons[24];
  char icon_names[24][16];
  int icon_count;
  Uint64 session_start;
  /* pacing statistics */
  Uint64 fps_window_start;
  unsigned fps_frames;
  double fps, frame_ms;
  Uint64 last_present_ns;
  char last_screenshot[512];
  int ui_item_rect[SV_MENU_MAX_ITEMS][4]; /* x,y,w,h of the drawn rows, for the mouse */
  int ui_panel_right;                     /* the right edge of a menu that stands at the left of the picture, 0 = none does */
  int ui_item_index[SV_MENU_MAX_ITEMS];   /* page item index of each drawn row */
  int ui_preset_rect[4][4];               /* the Video page's preset buttons (x,y,w,h), w == 0 when not drawn */
  int ui_rows;
  float mouse_x, mouse_y;
  int stop_screen;
  Uint64 event_ts;             /* timestamp of the event being handled (a binding listener ignores anything not strictly newer) */
  int (*hook)(void *ctx, SvHost *host, int iteration); /* test/automation: called with the finished overlay in the back buffer */
  void *hook_ctx;
  unsigned effects;            /* ADR 0377: SV_FX_* the adapter implements */
  struct SvPerf *perf;         /* SEG-125: the adapter's collector (NULL = none); the host only appends spans and reads it for the overlay */
  /* SEG-131: whole-machine states. The slot cache (including copies of the thumbnails) is refreshed when a slot page opens and after a save. */
  SvStateProvider state;
  int has_state;
  SvSessionControl session;    /* SEG-146-T006: the adapter's record/replay control (the "Stop recording" row) */
  int has_session;
  SvStateSlotInfo slot_info[SV_STATE_SLOTS];
  uint8_t slot_thumb[SV_STATE_SLOTS][SV_STATE_THUMB_MAX_W * SV_STATE_THUMB_MAX_H * 2];
  int pending_slot;            /* the slot a confirmation page is about */
  int want_photo;              /* the Photo Mode row, likewise */
  int want_rewind;             /* the Rewind row was chosen: the rewind surface opens when the pause menu has closed */
  SvRewindUi *rewind;          /* the open rewind surface, or NULL */
  int trigger_l, trigger_r;    /* analog trigger positions (SDL axis values) for the two-trigger rewind shortcut */
  Uint64 trigger_since;        /* when both were last found held (0 = not both) */
  Uint64 hint_since;           /* ADR 0394: when the rewind hint of this session was first shown (0 = not yet) */
  int hint_done;               /* it has faded out, or the player already opened the menu or rewound */
  Uint64 back_since;           /* Saturn: when the controller's Back went down (0 = up, or its hold was used): a tap opens the menu, a hold rewinds */
  SDL_JoystickID back_pad;
  int trigger_latched;         /* the shortcut fired for this hold: re-armed when a trigger is released */
  SDL_Texture *slot_tex;       /* preview of the focused slot (recreated when the focus changes) */
  int slot_tex_slot, slot_tex_w, slot_tex_h;
  uint64_t slot_tex_stamp;
};

/* Page and item identifiers shared by the page builder (sv_pages.c) and the drawer (sv_draw.c). */
enum {
  PAGE_MAIN = 1, PAGE_QUICK, PAGE_VIDEO, PAGE_CONTROLS, PAGE_AUDIO, PAGE_SYSTEM, PAGE_PADSTATUS, PAGE_STATE_SAVE, PAGE_STATE_LOAD, PAGE_HARDWARE, PAGE_CANVAS, PAGE_TV, PAGE_CONFIRM_QUIT, PAGE_CONFIRM_RESET, PAGE_CONFIRM_VIDEO, PAGE_CONFIRM_CONTROLS,
  PAGE_CONFIRM_OVERWRITE, PAGE_CONFIRM_LOADSTATE
};
enum {
  I_RESUME = 1, I_GO_QUICK, I_GO_VIDEO, I_GO_CONTROLS, I_GO_AUDIO, I_GO_SYSTEM, I_QUIT,
  I_FULLSCREEN, I_SCALE, I_ASPECT, I_WIDESCREEN, I_WS_WIDTH, I_WS_RATIO, I_WS_CUSTOM, I_SIDE_STYLE, I_TV, I_GO_TV, I_TV_PRESET, I_TV_SPLIT, I_TV_MARKS, I_INSPECT, I_TV_SCALING, I_TV_DOTS, I_TV_SOFTNESS, I_TV_BLEED, I_TV_SCANLINES, I_TV_MASK, I_TV_PHOSPHORS, I_TV_GLOW, I_TV_CURVE, I_TV_BRIGHTNESS, I_TV_COLOUR, I_TV_WARMTH, I_PRESET, I_VSYNC, I_FPS, I_PERF, I_FPS_TARGET, I_RENDERER, I_RESOLUTION, I_GO_HARDWARE, I_HW_PRESET, I_ANTIALIAS, I_POLYGONS, I_SPRITES, I_LAYERS, I_MESH, I_FADES, I_CPU, I_BLEND, I_VOLUME3D, I_STEREO, I_STEREO_DEPTH, I_SCANLINES, I_MASK, I_CURVE, I_BLOOM, I_BRIGHT, I_VIDEO_DEFAULTS,
  I_OTHER_PLAYER, I_NET_INFO, I_CANVAS, I_GO_CANVAS, I_CANVAS_PRESET, I_CANVAS_SHADOWS, I_CANVAS_REFLECTIONS, I_CANVAS_DETAIL, I_CANVAS_GLOW, I_CANVAS_FIELD, I_CANVAS_STYLE, I_CANVAS_SPLIT, I_PHOTO,
  I_VOLUME, I_MUTE, I_AUDIO_NOTE, I_AUDIO_DEFAULTS,
  I_SHOT, I_RESET, I_INFO, I_REWIND_PICTURES,
  I_PLAYER, I_PAD, I_PAD_ASSIGNED, I_PAD_TYPE, I_DEADZONE, I_RUMBLE, I_MENUKEY, I_CTRL_DEFAULTS, I_GO_PADSTATUS, I_PAD_RESCAN, I_PAD_HID,
  I_YES, I_NO,
  I_STATE_SAVE, I_STATE_LOAD, I_REWIND, I_SESSION_STOP,
  I_CANVAS_OPTION = 200, /* + the mod's option (from 1) */
  I_SLOT = 300, /* + slot index (0 = quick) */
  I_BIND = 100 /* + action (one row per action: keyboard and gamepad columns) */
};


/* sv_pages.c */
void sv_pages_open_main(SvHost *host);
void sv_pages_rebuild(SvHost *host);
void sv_pages_apply(SvHost *host, SvMenuEvent ev);
void sv_pages_draw(SvHost *host, int out_w, int out_h);
int sv_pages_wants_preview(const SvHost *host); /* true on the Video page: the picture stays undimmed */
void sv_pages_listen_key(SvHost *host, int scancode);
void sv_pages_listen_pad(SvHost *host, int button);
void sv_pages_listen_cancel(SvHost *host, const char *why);
void sv_pages_back(SvHost *host);
void sv_pages_close(SvHost *host);
int sv_pages_click(SvHost *host, float x, float y); /* handles a click on a non-row control (the preset buttons); 1 when consumed */
void sv_pages_state_refresh(SvHost *host);
void sv_draw_rewind(SvHost *host, int out_w, int out_h);   /* sv_draw.c: the rewind surface, drawn over the game picture */
int sv_draw_rewind_hint(SvHost *host, int out_w, int out_h); /* sv_draw.c: how to rewind, at the lower centre when a game starts; 1 while it is on screen */
void sv_draw_stop_screen(SvHost *host, int out_w, int out_h, const char *title, const char *detail);

/* sv_canvas_view.c (ADR 0419) */
int sv_canvas_view_prepare(SvHost *host, int out_w, int out_h);   /* 1: the game's own picture is to be drawn first */
void sv_canvas_view_show(SvHost *host, int out_w, int out_h);
void sv_canvas_view_cost(const SvHost *host, char *text, size_t cap);
void sv_canvas_view_close(SvHost *host);
int sv_host_canvas_shown(const SvHost *host);
const char *sv_canvas_option(const SvHost *host, int option, const char *names[8], int *count, int *now);   /* the label; NULL = the mod has no such option */

/* sv_host.c */
void sv_host_tv_next(SvHost *h);   /* ADR 0418: F9: off, then each look */
int sv_host_tv_ready(SvHost *h);   /* ADR 0418: makes the television filter drawable, if need be by opening the window anew on the graphics processor; 0 = this computer cannot */
void sv_host_mark_dirty(SvHost *host);
void sv_host_apply_video(SvHost *host);
void sv_host_apply_audio(SvHost *host);
void sv_host_release_inputs(SvHost *host);
int sv_host_pad_assigned(const SvHost *host, int player); /* slot index or -1 */
int sv_host_triggers_are_buttons(const SvHost *host);
void sv_host_toggle_fullscreen(SvHost *host);
void sv_host_take_screenshot(SvHost *host);
void sv_host_start_hid_scan(SvHost *host);
void sv_host_draw_text(SvHost *host, float x, float y, int scale, SDL_Color color, const char *text); /* BODY face at an integer scale (legacy entry point) */
/* sv_ui.c: bitmap-font text and stepped-frame primitives. (x, y) is the top-left of the text line box; widths come from the real glyph advances. */
void sv_ui_text(SvHost *host, SvFontId face, int scale, int x, int y, SDL_Color color, const char *text);
int sv_ui_text_w(SvFontId face, int scale, const char *text);
int sv_ui_line_h(SvFontId face, int scale);
void sv_ui_text_shadow(SvHost *host, SvFontId face, int scale, int x, int y, SDL_Color color, const char *text); /* readable over any picture */
void sv_ui_chamfer(SvHost *host, int x, int y, int w, int h, int k, SDL_Color color);   /* rectangle with k-pixel stepped corners */
void sv_ui_frame(SvHost *host, int x, int y, int w, int h, int u, SDL_Color fill, SDL_Color edge, SDL_Color light, int glow);
SDL_Texture *sv_ui_wordmark(SvHost *host);
void sv_ui_destroy(SvHost *host);
void sv_host_fill(SvHost *host, int x, int y, int w, int h, SDL_Color color);
void sv_host_bevel(SvHost *host, int x, int y, int w, int h, int step, SDL_Color fill, SDL_Color edge, SDL_Color highlight, SDL_Color shadow);
void sv_host_round_fill(SvHost *host, float x, float y, float w, float h, float r, SDL_Color color);
void sv_host_round_stroke(SvHost *host, float x, float y, float w, float h, float r, int thickness, SDL_Color color);
void sv_host_icon_draw(SvHost *host, const char *name, float x, float y, float size, SDL_Color tint);
void sv_host_draw_picture(SvHost *host, float x, float y, float w, float h); /* the last picture, aspect-fitted, no effects */
void sv_host_draw_preview(SvHost *host, int x, int y, int w, int h);        /* a centre crop of the picture with the CURRENT video settings applied (live) */
SDL_Texture *sv_host_load_asset(SvHost *host, const char *relative);

#endif
