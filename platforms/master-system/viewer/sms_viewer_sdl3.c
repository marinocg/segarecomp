#include "sms_viewer_sdl3.h"

#include <SDL3/SDL.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sv_host.h"
#include "sv_layout.h"

/* Audio latency policy: at most ~100 ms (4,410 samples) may be queued in the SDL stream. A chunk that would exceed it is
 * dropped (overrun, counted); when the device drains faster than the viewer produces, SDL plays silence (underrun).
 * Neither direction feeds back into guest time or state: the stream is fed from the PCM the guest already produced. */
#define AUDIO_QUEUE_LIMIT_BYTES (4410 * 2)

struct SmsSdl3Viewer {
  SvHost *host; /* the shared viewer host (libs/viewer): window, input, settings, pause overlay, presenter */
  SDL_AudioStream *audio;
  uint64_t overruns;
  uint64_t frames;
  /* SEG-120 (ADR 0263): presentation-only Level 2. The target is adapter-owned and preallocated; the renderer fills it per line. */
  SmsExtension ext;
  const uint64_t *sequence; /* the renderer's frames_completed: the identity of the frame being presented */
  int ext_attached;
  SvAspect plan_aspect;     /* sampled with the requested mode once per guest frame */
  SvWidescreenSupport l2_support; /* the outcome of the latest frame produced under a request */
  /* SEG-132 automation seam (the other consoles' viewers have the same one): a file of `<poll> <keys>` lines (keys: any of U D L R 1 2 P, or `-` for none; plus the one-shot
   * commands K quick save, M quick load, Y rewind two moments and confirm, Z browse three moments back and cancel, Q quit) replaces player 1's sampled input from that poll
   * (one poll = one guest frame) on. The commands run at the frame barrier exactly as F5 / F8 / F7 do, and Y / Z queue real key events consumed by the real surface loop.
   * Unset in every shipped use. */
  struct { uint64_t poll; uint16_t actions; uint8_t commands; char menu[24]; } script[1024]; /* menu: optional menu keys (automation), see load_pad_script */
  size_t script_count, script_next;
  uint16_t script_pad;
  uint64_t polls;
  uint8_t wide_served; /* ADR 0356: the latest presented frame's authored scenery was served */
  SvWidescreenSupport l3_support; /* SEG-121: whether the latest Level 3 request produced the sprite spill (never Available) */
  SmsSdl3Composer composer; /* SEG-147-T006: a scheduled mod's presentation, or NULL */
  SmsSdl3WideComposer wide;  /* SEG-147-T013: a scheduled mod's authored widescreen, or NULL */
  SmsSdl3WidePlan wide_plan;
};

#define EXT_SURFACE_W (SMS_FB_WIDTH + 2u * SMS_EXT_MAX_SIDE)
static uint8_t g_ext_rgb[EXT_SURFACE_W * SMS_FB_MAX_HEIGHT * 3u];
static const char k_wrapped_note[] = "Background repeats existing scenery; this does not reveal more of the game world.";
static const char k_authored_note[] = "Authored scenery from the installed package; scenes it does not describe show the original picture.";
static const char k_authored_fallback_note[] = "The installed package does not describe this scene: the original picture is shown.";
static const char k_sprite_note[] = "Background repeats existing scenery. Only sprites crossing the screen edges can extend; this does not expand the game world.";

static uint64_t sdl_now(void *ctx) { (void)ctx; return SDL_GetTicksNS(); }
static void sdl_sleep(void *ctx, uint64_t ns) { (void)ctx; SDL_DelayNS(ns); }

/* Console mapping of the shared action masks: BUTTON1/2 are SMS buttons 1/2; PAUSE is the console's hardware Pause button (an NMI edge on
 * a press), which is distinct from the host pause menu (Esc / gamepad Back). */
static uint8_t pad_of(uint16_t actions) {
  SmsViewerKeys k;
  k.up = (actions & SV_ACTION_BIT(SV_ACT_UP)) != 0; k.down = (actions & SV_ACTION_BIT(SV_ACT_DOWN)) != 0;
  k.left = (actions & SV_ACTION_BIT(SV_ACT_LEFT)) != 0; k.right = (actions & SV_ACTION_BIT(SV_ACT_RIGHT)) != 0;
  k.button1 = (actions & SV_ACTION_BIT(SV_ACT_BUTTON1)) != 0; k.button2 = (actions & SV_ACTION_BIT(SV_ACT_BUTTON2)) != 0;
  return sms_viewer_pad_from_keys(&k);
}

enum { CMD_SAVE = 1, CMD_LOAD = 2, CMD_REWIND_YES = 4, CMD_REWIND_NO = 8, CMD_QUIT = 16 };

static void push_script_key(SDL_Scancode scancode) {   /* a queued key press, exactly what the keyboard would deliver */
  SDL_Event e;
  int down;
  for (down = 1; down >= 0; --down) {
    SDL_zero(e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.common.timestamp = SDL_GetTicksNS();
    e.key.scancode = scancode;
    e.key.down = down != 0;
    SDL_PushEvent(&e);
  }
}

static void load_pad_script(SmsSdl3Viewer *v) {
  const char *path = SDL_getenv("SEGARECOMP_VIEWER_PAD_SCRIPT");
  FILE *f = path != NULL ? fopen(path, "r") : NULL;
  char text[96];
  if (f == NULL) return;
  while (v->script_count < sizeof v->script / sizeof v->script[0] && fgets(text, sizeof text, f) != NULL) {
    unsigned long long poll = 0U;
    char keys[32] = "", menu[24] = "";
    uint16_t actions = 0U;
    uint8_t commands = 0U;
    const char *k;
    /* "<poll> <pad and command letters> [<menu keys>]": the optional third field presses real keys, in order, at that barrier: e Escape, u d l r arrows, a Return (others ignored) */
    if (sscanf(text, "%llu %31s %23s", &poll, keys, menu) < 2) continue;
    for (k = keys; *k != '\0'; ++k) {
      switch (*k) {
        case 'U': actions |= SV_ACTION_BIT(SV_ACT_UP); break;
        case 'D': actions |= SV_ACTION_BIT(SV_ACT_DOWN); break;
        case 'L': actions |= SV_ACTION_BIT(SV_ACT_LEFT); break;
        case 'R': actions |= SV_ACTION_BIT(SV_ACT_RIGHT); break;
        case '1': actions |= SV_ACTION_BIT(SV_ACT_BUTTON1); break;
        case '2': actions |= SV_ACTION_BIT(SV_ACT_BUTTON2); break;
        case 'P': actions |= SV_ACTION_BIT(SV_ACT_PAUSE); break;
        case 'K': commands |= CMD_SAVE; break;
        case 'M': commands |= CMD_LOAD; break;
        case 'Y': commands |= CMD_REWIND_YES; break;
        case 'Z': commands |= CMD_REWIND_NO; break;
        case 'Q': commands |= CMD_QUIT; break;
        default: break;
      }
    }
    v->script[v->script_count].poll = (uint64_t)poll;
    v->script[v->script_count].actions = actions;
    v->script[v->script_count].commands = commands;
    memcpy(v->script[v->script_count].menu, menu, sizeof menu);
    v->script_count += 1U;
  }
  fclose(f);
}

/* Once per guest frame, before the frame's input is recorded: the pause overlay (if opened) blocks here, so the guest does not advance. */
static int sdl_poll(void *ctx, SmsViewerInput *in) {
  SmsSdl3Viewer *v = (SmsSdl3Viewer *)ctx;
  SvSample s;
  sv_host_service(v->host, &s);
  while (v->script_next < v->script_count && v->script[v->script_next].poll <= v->polls) {   /* the automation seam: commands run once, at this barrier */
    const uint8_t commands = v->script[v->script_next].commands;
    v->script_pad = v->script[v->script_next].actions;
    { const char *m;
      for (m = v->script[v->script_next].menu; *m != '\0'; ++m)
        switch (*m) {
          case 'e': push_script_key(SDL_SCANCODE_ESCAPE); break;
          case 'u': push_script_key(SDL_SCANCODE_UP); break;
          case 'd': push_script_key(SDL_SCANCODE_DOWN); break;
          case 'l': push_script_key(SDL_SCANCODE_LEFT); break;
          case 'r': push_script_key(SDL_SCANCODE_RIGHT); break;
          case 'a': push_script_key(SDL_SCANCODE_RETURN); break;
          default: break;
        } }
    if ((commands & CMD_SAVE) != 0U) (void)sv_host_quick_save(v->host);
    if ((commands & CMD_LOAD) != 0U) (void)sv_host_quick_load(v->host);
    if ((commands & CMD_REWIND_YES) != 0U) { push_script_key(SDL_SCANCODE_LEFT); push_script_key(SDL_SCANCODE_LEFT); push_script_key(SDL_SCANCODE_RETURN); (void)sv_host_open_rewind(v->host); }
    if ((commands & CMD_REWIND_NO) != 0U) { push_script_key(SDL_SCANCODE_LEFT); push_script_key(SDL_SCANCODE_LEFT); push_script_key(SDL_SCANCODE_LEFT); push_script_key(SDL_SCANCODE_ESCAPE); (void)sv_host_open_rewind(v->host); }
    if ((commands & CMD_QUIT) != 0U) s.quit = 1;
    v->script_next += 1U;
  }
  if (v->script_count != 0U) s.pad[0] = v->script_pad;
  v->polls += 1U;
  if (v->ext_attached) { /* the requested mode is sampled here, between guest frames: a frame is produced wholly under one value */
    const SvVideoSettings *video = &sv_host_settings(v->host)->video;
    const int on = video->widescreen != SV_WIDESCREEN_ORIGINAL;
    v->ext.request_sprites = (uint8_t)(video->widescreen == SV_WIDESCREEN_ENHANCED_GAMEPLAY);
    v->plan_aspect = video->aspect;
    v->ext.request_side_192 = on ? (uint32_t)sv_layout_extension_side((int)SMS_FB_WIDTH, 192, video->aspect) : 0u;
    v->ext.request_side_224 = on ? (uint32_t)sv_layout_extension_side((int)SMS_FB_WIDTH, 224, video->aspect) : 0u;
  }
  if (v->wide_plan != NULL) { /* SEG-147-T013: the authored margin from the shared planner (the exact ratio when set, else the legacy 16:9 rule), sampled between guest frames */
    const SvVideoSettings *video = &sv_host_settings(v->host)->video;
    int s192 = 0, s224 = 0;
    if (video->widescreen != SV_WIDESCREEN_ORIGINAL) {
      if (sv_geom_resolve_production(video, (int)SMS_FB_WIDTH, 192, &s192) != SV_GEOM_OK) s192 = 0;
      if (sv_geom_resolve_production(video, (int)SMS_FB_WIDTH, 224, &s224) != SV_GEOM_OK) s224 = 0;
    }
    v->wide_plan((uint32_t)s192, (uint32_t)s224);
  }
  in->p1 = pad_of(s.pad[0]);
  in->p2 = pad_of(s.pad[1]);
  in->pause = (uint8_t)((s.pad[0] & SV_ACTION_BIT(SV_ACT_PAUSE)) != 0);
  in->reset = (uint8_t)s.reset;
  in->quit = (uint8_t)s.quit;
  return 0;
}

static void put_rgb(uint8_t *dst, uint8_t cram) {
  const uint32_t c = sms_render_rgb888(cram);
  dst[0] = (uint8_t)(c >> 16); dst[1] = (uint8_t)(c >> 8); dst[2] = (uint8_t)c;
}

/* Builds the borrowed extended surface for the frame being presented; returns 1 when `out` carries a usable extension. */
static int build_extension(SmsSdl3Viewer *v, const uint8_t *rgb, uint32_t height, SvExtendedSurface *out) {
  const SmsExtResult *r = &v->ext.result;
  uint32_t y, i;
  memset(out, 0, sizeof *out);
  out->mode = SV_WIDESCREEN_EXTENDED_BACKGROUNDS;
  out->status = SV_WS_UNAVAILABLE;
  out->sequence = r->sequence;
  if (r->cls == SMS_EXT_NONE) return 0;
  if (r->sequence != *v->sequence) { /* stale result: offered with no pixels so the shared check rejects (and counts) it; nothing is read */
    out->status = SV_WS_PARTIAL;
    return 1;
  }
  if (r->height != height) return 1; /* geometry the adapter will not offer: Original for this frame */
  if (r->cls == SMS_EXT_UNAVAILABLE) {
    v->l2_support = SV_WS_UNAVAILABLE;
    if (v->ext.request_sprites != 0u) v->l3_support = SV_WS_UNAVAILABLE; /* no background, so no sprite spill either */
    return 1;
  }
  if ((r->cls != SMS_EXT_WRAPPED && r->cls != SMS_EXT_DISTINCT) || r->side == 0u || r->side > SMS_EXT_MAX_SIDE) return 1;
  {
    const uint32_t w = SMS_FB_WIDTH + 2u * r->side;
    for (y = 0; y < height; ++y) {
      uint8_t *row = &g_ext_rgb[(size_t)y * w * 3u];
      for (i = 0; i < r->side; ++i) put_rgb(row + (size_t)i * 3u, v->ext.left[y][i]);
      memcpy(row + (size_t)r->side * 3u, rgb + (size_t)y * SMS_FB_WIDTH * 3u, (size_t)SMS_FB_WIDTH * 3u);
      for (i = 0; i < r->side; ++i) put_rgb(row + ((size_t)r->side + SMS_FB_WIDTH + i) * 3u, v->ext.right[y][i]);
    }
    out->rgb24 = g_ext_rgb;
    out->size = sizeof g_ext_rgb;
    out->width = (int)w;
    out->height = (int)height;
    out->pitch = (int)(w * 3u);
    out->side = (int)r->side;
    /* WRAPPED is real tilemap data that repeats the native picture: Partial, never Available. DISTINCT (no Mode 4 case) would be Available. */
    out->status = r->cls == SMS_EXT_DISTINCT ? SV_WS_AVAILABLE : SV_WS_PARTIAL;
    v->l2_support = out->status;
    /* the identity of the content is the producer's own: Level 3 only when this frame's result says it carries the sprite spill (never Available) */
    out->mode = r->sprites ? SV_WIDESCREEN_ENHANCED_GAMEPLAY : SV_WIDESCREEN_EXTENDED_BACKGROUNDS;
    if (v->ext.request_sprites != 0u) v->l3_support = r->sprites ? SV_WS_PARTIAL : SV_WS_UNAVAILABLE;
  }
  return 1;
}

void sms_sdl3_viewer_set_composer(SmsSdl3Viewer *viewer, SmsSdl3Composer composer) {
  if (viewer != NULL) viewer->composer = composer;
}

void sms_sdl3_viewer_set_wide(SmsSdl3Viewer *viewer, SmsSdl3WideComposer wide, SmsSdl3WidePlan plan) {
  if (viewer == NULL) return;
  viewer->wide = wide;
  viewer->wide_plan = plan;
  if (plan != NULL && wide == NULL) plan(0u, 0u);
}

static int sdl_present(void *ctx, const uint8_t *fb, uint32_t height) {
  SmsSdl3Viewer *v = (SmsSdl3Viewer *)ctx;
  static uint8_t rgb[SMS_FB_WIDTH * SMS_FB_MAX_HEIGHT * 3];
  uint32_t i;
  if (height == 0u || height > SMS_FB_MAX_HEIGHT) return -1;
  for (i = 0; i < SMS_FB_WIDTH * height; ++i) put_rgb(&rgb[i * 3u], fb[i]);
  v->frames++;
  if (v->wide != NULL && v->ext_attached) { /* SEG-147-T013: the authored widescreen presentation of exactly this frame */
    SvExtendedSurface authored;
    const int kind = v->wide(fb, height, *v->sequence, rgb, &authored);
    v->wide_served = kind == 1;
    if (kind == 1) return sv_host_present_extended(v->host, rgb, (int)SMS_FB_WIDTH, (int)height, (int)SMS_FB_WIDTH * 3, *v->sequence, &authored);
    /* ADR 0356 (fallback contract): an authored package's frame without served scenery (declined by the provider or rejected by the host) is the NATIVE picture, presented as Original with only the
     * layers the host kept (independent ones: every scenery-dependent layer was dropped with the scenery). The viewer's own generic wrapped extension never stands in for it, under any side style. */
    if (kind == 2) {
      authored.actor_stage = 0u; /* a picture-only surface: its sprite pixels are already in `rgb` */
      return sv_host_present_extended(v->host, rgb, (int)SMS_FB_WIDTH, (int)height, (int)SMS_FB_WIDTH * 3, *v->sequence, &authored);
    }
  }
  if (v->composer != NULL && v->composer(fb, height, rgb) != 0) /* the mod's presented picture replaces ours for this frame; a declined frame leaves `rgb` as converted above */
    return sv_host_present(v->host, rgb, (int)SMS_FB_WIDTH, (int)height, (int)SMS_FB_WIDTH * 3);
  /* The picture is 256 x 192 or 256 x 224 lines; the shared presenter fits the active height with the right aspect. The generic extension serves games without an authored composer only. */
  if (v->ext_attached && v->wide == NULL) {
    SvExtendedSurface surface;
    if (build_extension(v, rgb, height, &surface))
      return sv_host_present_extended(v->host, rgb, (int)SMS_FB_WIDTH, (int)height, (int)SMS_FB_WIDTH * 3, *v->sequence, &surface);
  }
  return sv_host_present(v->host, rgb, (int)SMS_FB_WIDTH, (int)height, (int)SMS_FB_WIDTH * 3);
}

/* What the producer last achieved. Master System Level 2 can be at best Partial (the name table wraps); Level 3 adds only the sprites that cross the screen edges, also at best Partial. */
static void sdl_widescreen_caps(void *ctx, SvWidescreenCaps *out) {
  const SmsSdl3Viewer *v = (const SmsSdl3Viewer *)ctx;
  if (v->wide != NULL) { /* ADR 0356: an authored package. Scenery is its own, served frame by frame (Partial: unsupported frames show the original picture); it offers no Level 3 and no generic repetition */
    out->extended = v->ext_attached ? SV_WS_PARTIAL : SV_WS_UNAVAILABLE;
    out->enhanced = SV_WS_UNAVAILABLE;
    out->partial_note = v->wide_served ? k_authored_note : k_authored_fallback_note;
    out->enhanced_note = NULL;
    return;
  }
  out->extended = v->ext_attached ? v->l2_support : SV_WS_UNAVAILABLE;
  out->enhanced = v->ext_attached && v->l2_support != SV_WS_UNAVAILABLE ? v->l3_support : SV_WS_UNAVAILABLE;
  out->partial_note = k_wrapped_note;
  out->enhanced_note = k_sprite_note;
}

static int sdl_audio(void *ctx, const int16_t *samples, uint32_t count) {
  SmsSdl3Viewer *v = (SmsSdl3Viewer *)ctx;
  if (v->audio == NULL) return -1;
  if (SDL_GetAudioStreamQueued(v->audio) > AUDIO_QUEUE_LIMIT_BYTES) { v->overruns++; return -1; }
  return SDL_PutAudioStreamData(v->audio, samples, (int)(count * 2u)) ? 0 : -1;
}

static void sdl_diagnostics(void *ctx, SvDiagnostics *out) {
  const SmsSdl3Viewer *v = (const SmsSdl3Viewer *)ctx;
  out->audio_active = v->audio != NULL;
  if (v->audio != NULL) {
    const int bytes = SDL_GetAudioStreamQueued(v->audio);
    out->audio_queued_ms = bytes > 0 ? (uint32_t)((uint64_t)bytes * 1000u / (SMS_VIEWER_PCM_RATE * 2u)) : 0u;
  }
  out->audio_dropped = v->overruns;
  out->guest_frames = v->frames;
}

SmsSdl3Viewer *sms_sdl3_viewer_open(const char *title, int scale, int want_audio) {
  SmsSdl3Viewer *v;
  SvHostConfig cfg;
  const char *sha = SDL_getenv("SEGARECOMP_ROM_SHA256");
  const char *profile = SDL_getenv("SEGARECOMP_PROFILE_ID");
  if (scale < 1) scale = 3;
  if (scale > INT_MAX / (int)SMS_FB_WIDTH || scale > INT_MAX / (int)SMS_FB_MAX_HEIGHT) return NULL;
  v = (SmsSdl3Viewer *)calloc(1, sizeof *v);
  if (v == NULL) return NULL;
  memset(&cfg, 0, sizeof cfg);
  cfg.system = SV_SYSTEM_SMS;
  cfg.title = title ? title : "segarecomp";
  cfg.picture_w = (int)SMS_FB_WIDTH;
  cfg.picture_h = 192;
  cfg.max_w = (int)SMS_FB_WIDTH;
  cfg.max_h = (int)SMS_FB_MAX_HEIGHT;
  cfg.default_scale = scale;
  cfg.can_reset = 1; /* sms_viewer_rig_reset is the proven deterministic reset seam (it restarts the input recording) */
  cfg.rom_sha256 = sha != NULL && strlen(sha) == 64u ? sha : NULL;
  cfg.platform_id = "master-system"; /* SEG-123: per-game widescreen profile namespace */
  cfg.profile_id = profile != NULL && strlen(profile) == 64u ? profile : cfg.rom_sha256;   /* SEG-122: the explicit identity wins over the image digest (same precedence as the other viewers) */
  /* SEG-147-T016: the launcher's selected-mod presentation defaults (validated by the host; the lot is ignored when one value is invalid), as in the other viewers */
  cfg.patch_id = SDL_getenv("SEGARECOMP_PATCH_ID");
  cfg.patch_widescreen = SDL_getenv("SEGARECOMP_PATCH_WIDESCREEN");
  cfg.patch_side_style = SDL_getenv("SEGARECOMP_PATCH_SIDE_STYLE");
  cfg.patch_options = SDL_getenv("SEGARECOMP_PATCH_OPTIONS");
#ifdef SEGARECOMP_GEOMETRY_DECLARATION
  cfg.geometry_declaration = SEGARECOMP_GEOMETRY_DECLARATION; /* SEG-147-T016: compiled in by the build from the verified package's [geometry]; the environment cannot loosen it */
#else
  cfg.geometry_declaration = SDL_getenv("SEGARECOMP_PATCH_GEOMETRY"); /* development override for a program built without a declaration (ADR 0302) */
#endif
  cfg.widescreen_caps = sdl_widescreen_caps;
  cfg.widescreen_ctx = v;
  cfg.diagnostics = sdl_diagnostics;
  cfg.diagnostics_ctx = v;
  v->host = sv_host_open(&cfg);
  if (v->host == NULL) { free(v); return NULL; }
  load_pad_script(v);
  if (want_audio && SDL_InitSubSystem(SDL_INIT_AUDIO)) {
    SDL_AudioSpec spec;
    SDL_zero(spec);
    spec.format = SDL_AUDIO_S16; spec.channels = 1; spec.freq = (int)SMS_VIEWER_PCM_RATE;
    v->audio = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
    if (v->audio != NULL) { SDL_ResumeAudioStreamDevice(v->audio); sv_host_set_audio(v->host, v->audio); } /* a failed open leaves the viewer silent */
  }
  return v;
}

int sms_sdl3_viewer_attach_extension(SmsSdl3Viewer *v, SmsViewerRig *rig) {
  if (v == NULL || rig == NULL) return -1;
  memset(&v->ext, 0, sizeof v->ext);
  v->sequence = &rig->renderer.frames_completed;
  v->l2_support = SV_WS_PARTIAL; /* capable (at best Partial) until a produced frame says otherwise */
  v->l3_support = SV_WS_PARTIAL;
  v->plan_aspect = sv_host_settings(v->host)->video.aspect;
  v->ext_attached = 1;
  sms_viewer_rig_set_extension(rig, &v->ext);
  return 0;
}

SmsExtension *sms_sdl3_viewer_extension(SmsSdl3Viewer *v) { return v != NULL && v->ext_attached ? &v->ext : NULL; }

struct SvHost *sms_sdl3_viewer_sv_host(SmsSdl3Viewer *v) { return v != NULL ? v->host : NULL; }

void sms_sdl3_viewer_host(SmsSdl3Viewer *viewer, SmsViewerHost *host) {
  host->ctx = viewer;
  host->now_ns = sdl_now;
  host->sleep_ns = sdl_sleep;
  host->poll = sdl_poll;
  host->present = sdl_present;
  host->audio = viewer->audio != NULL ? sdl_audio : NULL; /* muted or no device: the core only drains the ring */
}

/* SEG-132: a restore drops the audio of the abandoned future (host audio only; the guest-time PCM state is part of the restored machine). */
void sms_sdl3_viewer_audio_clear(SmsSdl3Viewer *v) {
  if (v != NULL && v->audio != NULL) (void)SDL_ClearAudioStream(v->audio);
}

void sms_sdl3_viewer_set_perf(SmsSdl3Viewer *v, struct SvPerf *perf) { if (v != NULL) sv_host_set_perf(v->host, perf); }
const char *sms_sdl3_viewer_renderer_name(const SmsSdl3Viewer *v) { return v != NULL ? sv_host_renderer_name(v->host) : NULL; }

int sms_sdl3_viewer_audio_active(const SmsSdl3Viewer *v, uint64_t *overruns) {
  if (overruns != NULL) *overruns = v->overruns;
  return v->audio != NULL;
}

void sms_sdl3_viewer_stop_screen(SmsSdl3Viewer *v, const char *title, const char *detail) {
  if (v != NULL) sv_host_stop_screen(v->host, title, detail);
}

void sms_sdl3_viewer_close(SmsSdl3Viewer *v) {
  if (v == NULL) return;
  if (v->audio) { sv_host_set_audio(v->host, NULL); SDL_DestroyAudioStream(v->audio); }
  sv_host_close(v->host); /* includes SDL_Quit */
  free(v);
}
