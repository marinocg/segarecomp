/* The pause overlay: page construction, event application and drawing. Menu mechanics live in sv_menu.c (pure); everything here only
 * edits SvSettings (host presentation / input mapping) and never touches a guest. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sv_internal.h"
#include "sv_players.h"
#include "sv_state_service.h"


/* ---- naming ---- */

static const char *pad_button_name(int b) {
  if (b < 0) return "Unbound";
  return sv_pad_position_name(b);
}

static const char *key_name(int sc) {
  const char *n;
  if (sc <= 0) return "Unbound";
  n = SDL_GetScancodeName((SDL_Scancode)sc);
  return (n != NULL && *n != '\0') ? n : "Key";
}

/* ---- presets ---- */

static void reclassify_preset(SvVideoSettings *v) {
  SvCrtPreset p;
  for (p = SV_CRT_PIXEL_PERFECT; p < SV_CRT_CUSTOM; p = (SvCrtPreset)(p + 1)) {
    SvVideoSettings probe = *v;
    sv_apply_crt_preset(&probe, p);
    if (probe.scanlines == v->scanlines && probe.mask == v->mask && probe.curvature == v->curvature && probe.bloom == v->bloom && probe.brightness == v->brightness) {
      v->preset = p;
      return;
    }
  }
  v->preset = SV_CRT_CUSTOM;
}

/* ---- page construction ---- */

static SvItem *add_toggle(SvPage *p, int id, const char *label, int value, const char *hint) {
  SvItem *i = sv_page_add(p, SV_ITEM_TOGGLE, id, label);
  if (i != NULL) { i->value = value != 0; sv_item_set_text(i, value ? "On" : "Off"); sv_item_set_hint(i, hint); }
  return i;
}

static SvItem *add_slider(SvPage *p, int id, const char *label, int value, int lo, int hi, int step, const char *unit, const char *hint) {
  SvItem *i = sv_page_add(p, SV_ITEM_SLIDER, id, label);
  if (i != NULL) {
    char buf[24];
    i->value = value; i->min = lo; i->max = hi; i->step = step;
    snprintf(buf, sizeof buf, "%d%s", value, unit);
    sv_item_set_text(i, buf);
    sv_item_set_hint(i, hint);
  }
  return i;
}

static int clampi_pages(int v) { return v < SV_RATIO_CUSTOM_MIN ? SV_RATIO_CUSTOM_MIN : (v > SV_RATIO_CUSTOM_MAX ? SV_RATIO_CUSTOM_MAX : v); }
static int ratio_is_preset(SvDisplayRatio r) {
  int i;
  for (i = 0; i < SV_RATIO_PRESET_COUNT; ++i) if (r.num == sv_ratio_preset(i).num && r.den == sv_ratio_preset(i).den) return 1;
  return 0;
}
static void add_choice(SvPage *p, int id, const char *label, int value, int count, const char *const *names, const char *hint) {
  SvItem *i = sv_page_add(p, SV_ITEM_CHOICE, id, label);
  if (i == NULL) return;
  i->min = 0; i->max = count - 1; i->value = value;
  sv_item_set_text(i, names[value]);
  sv_item_set_hint(i, hint);
}

static void add_note(SvPage *p, const char *text);

/* ADR 0377: the presentation effects the running console adapter implements. A saved rate that is not in the list (hand-edited) is shown as it is and kept until the choice is changed. */
static const int k_fps_targets[] = {SV_FPS_CONSOLE, SV_FPS_DISPLAY, 90, 120, 144, 165, 240, 360, 480};
#define K_FPS_TARGETS ((int)(sizeof k_fps_targets / sizeof k_fps_targets[0]))
static void add_fps(SvHost *h, SvPage *p) {
  char hint[300], rate[40] = "";
  static const char *const fps[] = {"Console (60)", "Display rate", "90", "120", "144", "165", "240", "360", "480"};
  const SvVideoSettings *v = &h->settings.video;
  int i, at = 0;
  const uint32_t mhz = sv_host_display_mhz(h);
  for (i = 0; i < K_FPS_TARGETS; ++i) if (k_fps_targets[i] == v->fps_target) at = i;
  if (mhz != 0u) snprintf(rate, sizeof rate, " (this one: %u Hz)", (unsigned)((mhz + 500u) / 1000u));
  snprintf(hint, sizeof hint, "Draws the scrolling and the sprites between two game frames for a high-refresh display%s. The game itself still runs at its own speed; the picture is shown up to one frame later.", rate);
  add_choice(p, I_FPS_TARGET, "Smooth Motion (FPS)", at, K_FPS_TARGETS, fps, hint);
  if (at == 0 && v->fps_target != SV_FPS_CONSOLE) { char t[16]; snprintf(t, sizeof t, "%d", v->fps_target); sv_item_set_text(&p->items[p->count - 1], t); }
}

/* ADR 0399: everything about the hardware renderer. Changes show at once behind the menu and in the preview. */
static void section(SvPage *p, const char *name) { SvItem *i = sv_page_add(p, SV_ITEM_LABEL, 0, name); if (i != NULL) sv_item_set_icon(i, "section"); }
static void build_hardware(SvHost *h, SvPage *p) {
  static const char *const preset[] = {"Original", "Clean", "Modern", "Custom"};
  static const char *const fine[] = {"Window", "1x (original)", "2x", "3x", "4x", "5x", "6x", "7x", "8x"};
  static const char *const aa[] = {"Off", "4 samples", "16 samples"};
  static const char *const smooth[] = {"Off", "Sharp", "Smooth"}, *const as_asked[] = {"Console", "Sharp", "Smooth"};
  const int layers = h->cfg.system != SV_SYSTEM_DREAMCAST;   /* ADR 0432: it has no scroll layers and no meshes of dots, and blends most textures itself */
  const SvVideoSettings *v = &h->settings.video;
  const int now = (int)sv_hardware_preset(v);
  add_choice(p, I_HW_PRESET, "Preset", now, now == SV_HW_CUSTOM ? 4 : 3, preset, layers ? "Original keeps the console's own pixels. Clean draws them at the window's size with smooth edges and real transparency. Modern also smooths textures and motion." : "Original keeps the console's own pixels. Clean draws them at the window's size with smooth edges. Modern also smooths motion.");
  section(p, "Picture");
  if (sv_host_tv_active(h)) add_note(p, "CRT Television is on: the picture is drawn at the console's resolution, and the television blends the meshes of dots.");   /* ADR 0418 */
  else add_choice(p, I_RESOLUTION, "Internal Resolution", v->resolution, SV_RESOLUTION_MAX + 1, fine, "How finely polygons, sprites and rotated or zoomed layers are drawn. Window uses every pixel of the window.");
  add_choice(p, I_ANTIALIAS, "Anti-aliasing", v->antialias, SV_AA_COUNT, aa, "Smooths edges by drawing every pixel 4 or 16 times. 16 samples needs a fast graphics card; it falls back to 4 where the picture would become too large.");
  section(p, "Textures");
  add_choice(p, I_POLYGONS, "Polygons", v->smooth_polygons, SV_SMOOTH_COUNT, layers ? smooth : as_asked, layers ? "Textures on 3D shapes. Sharp keeps square texels with soft joints, Smooth blends them." : "Textures on 3D shapes. Console does what the game asks, which is mostly smooth. Sharp shows square texels.");
  add_choice(p, I_SPRITES, "Sprites", v->smooth_sprites, SV_SMOOTH_COUNT, layers ? smooth : as_asked, layers ? "Upright 2D sprites and most text and counters. Smooth can make text look soft." : "What faces the screen: 2D sprites, text, menus and movies. Sharp suits old pixel art.");
  if (layers) add_choice(p, I_LAYERS, "Backgrounds", v->smooth_layers, SV_SMOOTH_COUNT, smooth, "Scrolling and rotating layers, and movies.");
  section(p, "Transparency and motion");
  if (layers && !sv_host_tv_active(h)) add_toggle(p, I_MESH, "Dither Blend", v->mesh_blend, "What the console draws as a mesh of dots becomes really transparent.");
  add_fps(h, p);
  if (v->fps_target != SV_FPS_CONSOLE) add_toggle(p, I_FADES, "Smooth Fades", v->smooth_fades, "Colour fades move with Smooth Motion instead of stepping with the game.");
  add_note(p, sv_host_profile_active(h) ? "Saved for this game. F2 switches the renderer in the game." : "F2 switches the renderer in the game.");
}
/* ADR 0427: a mod that draws a picture for each player. */
static void build_players_row(SvHost *h, SvPage *p) {
  static const char *const where[] = {"Automatic", "Small picture", "Side by side", "Hidden", "One above the other"};
  if (!h->players_offered) return;
  add_choice(p, I_OTHER_PLAYER, "Other Player", h->settings.video.other_player, SV_OTHER_COUNT, where,
             h->online ? "Where the other player's picture goes. Automatic: small, in the corner of yours." : "Where player 2's picture goes. Automatic: one above the other in widescreen, else side by side.");
}
/* ADR 0428: how much is said about the connection. */
static void build_net_row(SvHost *h, SvPage *p) {
  static const char *const much[SV_NET_INFO_COUNT] = {"Off", "Simple", "Advanced"};
  if (h->net_read == NULL) return;
  add_choice(p, I_NET_INFO, "Connection Info", h->settings.video.net_info, SV_NET_INFO_COUNT, much,
             "While two play online. Simple: the ping, and a word when the connection is slow or unstable. Advanced: every figure, and a graph of the corrected frames. Shift+F3 cycles it.");
}
/* ADR 0419: the mod's own picture: the switch, and everything about how it is drawn. The panel stands beside the picture, which changes at once. */
static void build_canvas_rows(SvHost *h, SvPage *p) {
  static const char *const which[] = {"Original game", "Mod"};
  const int state = sv_host_canvas_state(h);
  SvItem *item;
  if (state == SV_CANVAS_NONE) return;
  add_choice(p, I_CANVAS, "Picture", h->settings.video.canvas, 2, which, "This mod draws the game anew on the graphics processor. The game itself runs the same either way. F2 or a right stick click switches at any time.");
  if (state == SV_CANVAS_NO_GPU) { if (p->count > 0) sv_item_disable(&p->items[p->count - 1], "The mod's picture needs a graphics processor with Vulkan or Metal; none was found."); return; }
  if (!h->settings.video.canvas) return;
  item = sv_page_add(p, SV_ITEM_BUTTON, I_GO_CANVAS, "Mod Picture Options");
  if (item != NULL) { sv_item_set_icon(item, "settings"); sv_item_set_hint(item, "The mod's own options, resolution, anti-aliasing, shadows, reflections, detail, glow, field of view and photo mode."); }
}
static void build_canvas(SvHost *h, SvPage *p) {
  static const char *const preset[] = {"Retro", "Light", "Balanced", "Ultra", "Custom"};
  static const char *const lines[] = {"Window", "224 lines (console)", "448 lines", "672 lines", "896 lines", "1120 lines", "1344 lines", "1568 lines", "1792 lines"};
  static const char *const aa[] = {"Off", "4x multisample", "4x + supersample"};
  static const char *const quality[] = {"Off", "Low", "Medium", "High"}, *const bounce[] = {"Off", "Half resolution", "Full resolution"};
  static const char *const style[] = {"Natural", "Vivid", "Console colours"};
  const SvVideoSettings *v = &h->settings.video;
  const int now = (int)sv_canvas_preset(v);
  int option;
  for (option = 1; option <= SV_CANVAS_OPTIONS; ++option) {
    const char *names[8], *label;
    int count = 0, at = 0;
    if ((label = sv_canvas_option(h, option, names, &count, &at)) == NULL) continue;
    if (option == 1) section(p, "This mod");
    add_choice(p, I_CANVAS_OPTION + option, label, at, count, names, option == 1 ? "An option of this mod. F4 or a left stick click changes it in the game." : "An option of this mod.");
  }
  section(p, "Quality");
  add_choice(p, I_CANVAS_PRESET, "Preset", now, now == SV_CANVAS_PRESET_CUSTOM ? 5 : 4, preset, "Retro draws it as the console could have shown it. Light suits built-in graphics, Balanced most computers, Ultra fast graphics cards.");
  add_choice(p, I_RESOLUTION, "Resolution", v->resolution, SV_RESOLUTION_MAX + 1, lines, "How finely the scene is drawn. Window uses every pixel of the window. Texts and gauges are always sharp.");
  add_choice(p, I_ANTIALIAS, "Anti-aliasing", v->antialias, SV_AA_COUNT, aa, "Smooth edges. Supersampling also calms fine patterns and reflections, at four times the work.");
  add_choice(p, I_CANVAS_SHADOWS, "Shadows", v->canvas_shadows, SV_CANVAS_QUALITIES, quality, "How sharp and how soft-edged the sun's shadows are.");
  add_choice(p, I_CANVAS_REFLECTIONS, "Reflections", v->canvas_reflections, 3, bounce, "The scene mirrored in water and wet ground, where the mod has any. Off mirrors only the sky.");
  { static const char *const detail[] = {"Low", "Medium", "High"}; add_choice(p, I_CANVAS_DETAIL, "Scene Detail", v->canvas_detail - SV_CANVAS_LOW, 3, detail, "How much the mod draws: small things and distant scenery."); }
  add_slider(p, I_CANVAS_GLOW, "Glow", v->canvas_glow, 0, 200, 10, "%", "Light that spills around the sun, lamps and other bright things.");
  add_slider(p, I_CANVAS_FIELD, "Field of View", v->canvas_field, SV_CANVAS_FIELD_MIN, SV_CANVAS_FIELD_MAX, 5, "%", "Wider shows more and feels faster.");
  add_choice(p, I_CANVAS_STYLE, "Colours", v->canvas_style, SV_CANVAS_STYLES, style, "Console colours uses the 512 colours of the original machine, with its dots in between.");
  if ((h->effects & SV_FX_FPS) != 0u) add_fps(h, p);
  section(p, "View");
  add_toggle(p, I_CANVAS_SPLIT, "Split View", h->canvas_split, "The original at the left, the mod's picture at the right. Shift+F2 in the game.");
  { SvItem *item = sv_page_add(p, SV_ITEM_BUTTON, I_PHOTO, "Photo Mode"); if (item != NULL) { sv_item_set_icon(item, "video"); sv_item_set_hint(item, "Stops the game and gives you the camera. F6 in the game."); } }
}

/* ADR 0418: the television: a look, and everything a look is made of. The panel stands beside the picture, which changes at once. */
static void add_tv_look(SvPage *p, const SvVideoSettings *v) {
  static const char *const hints[SV_TV_CUSTOM + 1] = {
    "Dots and stripes blend, everything else stays sharp, on a tube with fine lines.", "Dots and stripes blend, everything else stays sharp; no lines, no phosphors.",
    "The whole picture as a good set at home showed it: soft, with colours that run into each other.", "Sharp, with strong lines, round phosphors and some glow.",
    "Worn and warm, very soft, with bulging glass and a wide glow.", "Your own mix. Choosing a look replaces it."};
  const char *names[SV_TV_CUSTOM + 1];
  const int now = (int)sv_tv_preset(v);
  int i;
  for (i = 0; i <= SV_TV_CUSTOM; ++i) names[i] = sv_tv_preset_name((SvTvPreset)i);
  add_choice(p, I_TV_PRESET, "Look", now, now == SV_TV_CUSTOM ? SV_TV_CUSTOM + 1 : SV_TV_CUSTOM, names, hints[now]);
}
static void build_tv(SvHost *h, SvPage *p) {
  static const char *const phosphors[] = {"Stripes", "Slots", "Dots"};
  const SvVideoSettings *v = &h->settings.video;
  if (!sv_host_tv_active(h)) { add_note(p, "CRT Television is off."); return; }
  add_tv_look(p, v);
  add_toggle(p, I_TV_SPLIT, "Split View", h->tv_split, "The console's own pixels at the left, the television at the right. Shift+F9 in the game.");
  add_toggle(p, I_TV_MARKS, "Pattern View", h->tv_marks, "What the filter found, in colours. Green, blue and yellow blend; red looks like a pattern but is too small to be sure of, and stays. Shift+F10 in the game.");
  add_toggle(p, I_TV_SCALING, "Television Scaling", v->tv_scaling, "On: the tube draws the picture at the size of the window, with lines and phosphors. Off: only the colours are blended; the pixels stay square.");
  section(p, "Signal");
  add_slider(p, I_TV_DOTS, "Dots and Stripes", v->tv_dots, 0, 100, 5, "%", "How far the dots and stripes of fake transparency and shading blend into the shades they stand for.");
  add_slider(p, I_TV_SOFTNESS, "Softness", v->tv_softness, 0, 100, 5, "%", "How soft everything else is. 100% is what a television made of the whole picture, small text included.");
  add_slider(p, I_TV_BLEED, "Colour Bleed", v->tv_bleed, 0, 100, 5, "%", "How far colours run into each other everywhere. A television's colour was coarser than its brightness.");
  if (v->tv_scaling) {
    section(p, "Tube");
    add_slider(p, I_TV_SCANLINES, "Scanlines", v->tv_scanlines, 0, 100, 5, "%", "How thin the beam is between the lines; bright areas keep a wider beam. The picture stays as bright. Fades out where the window is too small for it.");
    add_choice(p, I_TV_PHOSPHORS, "Phosphor Pattern", v->tv_phosphors, SV_TV_PHOSPHORS, phosphors, "How red, green and blue lie on the screen: stripes, stripes cut into slots as on most sets, or dots as on many monitors.");
    add_slider(p, I_TV_MASK, "Phosphors", v->tv_mask, 0, 100, 5, "%", "How visible the red, green and blue are. The picture stays as bright.");
    add_slider(p, I_TV_GLOW, "Glow", v->tv_glow, 0, 100, 5, "%", "Light that strays in the glass around bright things.");
    add_slider(p, I_TV_CURVE, "Curvature", v->tv_curvature, 0, 100, 5, "%", "How far the glass bulges.");
  }
  section(p, "Picture");
  add_slider(p, I_TV_BRIGHTNESS, "Brightness", v->tv_brightness, 50, 150, 5, "%", "The set's brightness control. Above 100% the brightest areas lose detail.");
  add_slider(p, I_TV_COLOUR, "Colour", v->tv_colour, 0, 200, 5, "%", "The set's colour control: 0% is black and white.");
  add_slider(p, I_TV_WARMTH, "Warmth", v->tv_warmth, -100, 100, 10, "", "Below 0 whites are bluish, above 0 yellowish as on an old tube.");
  add_note(p, "F9 changes the look in the running game, Shift+F9 splits the view.");
}

static void build_effects(SvHost *h, SvPage *p) {
  static const char *const blend[] = {"Off", "Checkerboard", "Checkerboard + lines"};
  static const char *const volume[] = {"Off", "Subtle", "Strong", "Extreme"};
  static const char *const stereo[] = {"Off", "Red / cyan glasses", "Green / magenta glasses"};
  static const char *const cpu[] = {"Original", "117 %", "140 %", "175 %", "233 %"};
  const SvVideoSettings *v = &h->settings.video;
  SvItem *item;
  if (h->effects == 0u) return;
  item = sv_page_add(p, SV_ITEM_LABEL, 0, "Enhancements");
  if (item != NULL) sv_item_set_icon(item, "section");
  if (h->patch_options != 0u) add_note(p, "This patch chooses some of these. Change them freely; your choice is saved for this patched version.");   /* ADR 0381 */
  if ((h->effects & SV_FX_HARDWARE) != 0u) {   /* ADR 0398 */
    static const char *const renderer[] = {"Software (original)", "Hardware (GPU)"};
    add_choice(p, I_RENDERER, "Renderer", v->hardware, 2, renderer, "Software draws every pixel as the console does. Hardware draws the same scene on the graphics processor, as sharp and as smooth as chosen below. F2 switches in the game.");
    if (v->hardware) {
      item = sv_page_add(p, SV_ITEM_BUTTON, I_GO_HARDWARE, "Hardware Renderer Options");
      if (item != NULL) { sv_item_set_icon(item, "settings"); sv_item_set_hint(item, "Presets, resolution, anti-aliasing, texture smoothing, transparency and Smooth Motion."); }
    }
  }
  if ((h->effects & SV_FX_FPS) != 0u && (h->effects & SV_FX_HARDWARE) == 0u) add_fps(h, p);
  if ((h->effects & SV_FX_CPU) != 0u)
    add_choice(p, I_CPU, "Processor Speed", h->settings.cpu_speed, SV_CPU_SPEED_MAX + 1, cpu, "Removes slowdown where the original processor was too slow. Music and frame rate stay the same. It changes the game's timing, so a few games may misbehave; recordings always use Original.");
  if ((h->effects & SV_FX_BLEND) != 0u && sv_host_tv_active(h)) add_note(p, "Dither Blending rests while CRT Television is on, which blends the dots itself.");   /* ADR 0418 */
  else if ((h->effects & SV_FX_BLEND) != 0u)
    add_choice(p, I_BLEND, "Dither Blending", (int)v->blend, SV_BLEND_COUNT, blend, "Turns the console's dotted fake transparency and shading into real blended colours. Lines also blends striped ghosts, curtains and shadows, and may soften real grilles.");
  if ((h->effects & SV_FX_VOLUME) != 0u)
    add_choice(p, I_VOLUME3D, "3D Volume", (int)v->volume, SV_VOLUME_COUNT, volume, "Turns the flat layers into solid ones: scenery and characters get thick sides in perspective, rounded light and a shadow on what lies behind them. No glasses needed.");
  if ((h->effects & SV_FX_STEREO) != 0u) {
    add_choice(p, I_STEREO, "Stereo 3D", (int)v->stereo, SV_STEREO_COUNT, stereo, "Puts the far background behind the screen and the characters in front of it. Needs coloured 3D glasses.");
    if (v->stereo != SV_STEREO_OFF) add_slider(p, I_STEREO_DEPTH, "3D Depth", v->stereo_depth, SV_STEREO_DEPTH_MIN, SV_STEREO_DEPTH_MAX, 1, "", "How far the background lies behind the screen. Lower it if the picture is tiring.");
  }
}

static void build_video_core(SvHost *h, SvPage *p, int full) {
  SvItem *item;
  static const char *const scale[] = {"Fit to Window", "Integer"}, *const aspect[] = {"Square pixels", "4:3 (corrected)"};
  static const char *const preset[] = {"Pixel Perfect", "CRT Soft", "CRT Classic", "CRT Arcade", "Custom"};
  static const char *const wsname[] = {"Original", "Extended (Level 2)", "Enhanced (Level 3)"};
  const SvVideoSettings *v = &h->settings.video;
  char ws_hint[400], ws_full[300];
  const char *ws_status;
  SvWidescreenCaps caps;
  int k;
  build_canvas_rows(h, p);   /* ADR 0419 */
  build_players_row(h, p);   /* ADR 0427 */
  build_net_row(h, p);       /* ADR 0428 */
  /* the picture and the window first, the CRT effect and its strengths after (a section of their own on the full page) */
  add_toggle(p, I_FULLSCREEN, "Fullscreen", v->fullscreen, "Borderless desktop fullscreen; no display mode change. F11 also toggles.");
  add_choice(p, I_SCALE, "Scaling", (int)v->scale, 2, scale, "Fit uses any size; Integer keeps whole-number pixel multiples when they fit.");
  add_choice(p, I_ASPECT, "Aspect Ratio", (int)v->aspect, 2, aspect, "Original keeps square pixels; 4:3 stretches to the aspect of a TV picture.");
  /* Widescreen Mode: the description of the selected mode and the honest requested-vs-effective status live only here, never on the game picture */
  sv_host_widescreen_caps(h, &caps);
  ws_status = sv_widescreen_status(v->widescreen, &caps);
  if ((h->effects & SV_FX_HARDWARE) != 0u && !v->hardware && v->widescreen != SV_WIDESCREEN_ORIGINAL) ws_status = "Needs Renderer: Hardware (below).";   /* ADR 0401 */
  /* Level 3 falling back to a Partial Level 2 must still carry the platform's limitation wording (SEG-120: Master System repeats scenery) */
  if (v->widescreen == SV_WIDESCREEN_ENHANCED_GAMEPLAY && sv_widescreen_effective(v->widescreen, &caps) == SV_WIDESCREEN_EXTENDED_BACKGROUNDS &&
      caps.extended == SV_WS_PARTIAL && caps.partial_note != NULL && caps.partial_note[0] != '\0') {
    snprintf(ws_full, sizeof ws_full, "%s %s", ws_status, caps.partial_note);
    ws_status = ws_full;
  }
  /* the honest support status first: the footer shows two lines and cuts the rest, and the status must never be the part that is cut */
  snprintf(ws_hint, sizeof ws_hint, "%s%s%s", ws_status, ws_status[0] != '\0' ? " " : "", sv_widescreen_description(v->widescreen));
  add_choice(p, I_WIDESCREEN, "Widescreen Mode", (int)v->widescreen, SV_WIDESCREEN_COUNT, wsname, ws_hint);
  if (full && ws_status[0] != '\0') add_note(p, ws_status);
  if (sv_host_patch_defaults_active(h)) {   /* SEG-122: say where the starting values came from; they remain ordinary settings the user can change */
    char note[200], parts[80];
    const char *w = h->cfg.patch_widescreen, *sd = h->cfg.patch_side_style;
    const char *wn = w == NULL || *w == '\0' ? NULL : (strcmp(w, "enhanced_gameplay") == 0 ? "Level 3" : (strcmp(w, "extended_backgrounds") == 0 ? "Level 2" : "Original"));
    const char *sn = sd == NULL || *sd == '\0' ? NULL : (strcmp(sd, "raw") == 0 ? "Raw Extension" : (strcmp(sd, "borders") == 0 ? "Borders" : "Comfort"));
    snprintf(parts, sizeof parts, "%s%s%s", wn != NULL ? wn : "", wn != NULL && sn != NULL ? " + " : "", sn != NULL ? sn : "");
    snprintf(note, sizeof note, "Patch defaults: %s (change them freely; saved for this patched version).", parts);
    add_note(p, note);
  }
  /* Widescreen Width: the target aspect between 4:3 and 16:9, applied at once to the frame behind the menu (the host keeps the maximum extension) */
  {
    char ratio[24], hint[400], eff[24];
    SvItem *w;
    const int vis = sv_host_visible_side(h);
    const int ext = sv_host_extension_side(h);
    snprintf(ratio, sizeof ratio, "%s", "");
    (void)sv_widescreen_width_text(v->widescreen_width, ratio, sizeof ratio);
    if (v->widescreen == SV_WIDESCREEN_ORIGINAL)
      snprintf(hint, sizeof hint, "Target %s. Only applies when an extended widescreen mode is active; the value is kept. %s", ratio,
               sv_host_profile_active(h) ? "Saved for this game." : "This program has no game identity: saved for all games.");
    else if (ext > 0 && vis == 0)
      snprintf(hint, sizeof hint, "Target %s. The picture is already %s wide, so nothing is added; it is never stretched or cropped.", ratio,
               sv_ratio_text(sv_ratio_milli(h->last_w, h->last_h, v->aspect), eff, sizeof eff));
    else
      snprintf(hint, sizeof hint, "Target %s: how much of the wider picture is shown, 4:3 to 16:9. Imperfect edges are expected at in-between widths. %s", ratio,
               sv_host_profile_active(h) ? "Saved for this game." : "This program has no game identity: saved for all games.");
    if (sv_ratio_valid(v->widescreen_ratio)) snprintf(hint, sizeof hint, "Not used while Widescreen Aspect is a fixed ratio (below); choose Slider there to use it again.");
    w = add_slider(p, I_WS_WIDTH, "Widescreen Width", v->widescreen_width, 0, 100, 1, "%", hint);
    if (w != NULL) { char t[48]; snprintf(t, sizeof t, "%s (%d%%)", ratio, v->widescreen_width); sv_item_set_text(w, t); }
  }
  /* Widescreen Aspect (SEG-139): the exact display aspect, 4:3 through 32:9. The Width slider above keeps its 4:3..16:9 meaning and applies while this stays on "Slider". */
  {
    static const char *const rname[] = {"Slider", "4:3", "16:9", "21:9", "32:9", "Custom"};
    char note[480];
    int idx = 0, i;
    const SvDisplayRatio cur = v->widescreen_ratio;
    if (sv_ratio_valid(cur)) {
      idx = 5;
      for (i = 0; i < SV_RATIO_PRESET_COUNT; ++i) if (cur.num == sv_ratio_preset(i).num && cur.den == sv_ratio_preset(i).den) idx = i + 1;
    }
    add_choice(p, I_WS_RATIO, "Widescreen Aspect", idx, 6, rname,
               "Slider uses Widescreen Width above. A fixed aspect (4:3 to 32:9) replaces it; Custom lets you pick any value in between. Presentation only; wider than 16:9 shows more of the game's own background, never new gameplay.");
    if (idx == 5) {   /* a custom ratio (chosen here or hand-edited in the file): one clearly labelled slider, hundredths of the width/height ratio */
      char t[48], r[24];
      SvItem *c;
      const int hundredths = (int)(((int64_t)cur.num * 100 + cur.den / 2) / cur.den);
      c = add_slider(p, I_WS_CUSTOM, "Custom Aspect", clampi_pages(hundredths), SV_RATIO_CUSTOM_MIN, SV_RATIO_CUSTOM_MAX, 1, "",
                     "The exact aspect, from 1.34:1 (just above 4:3) to 3.55:1 (just below 32:9). Moving it stores a ratio of the form N:100.");
      if (c != NULL) { snprintf(t, sizeof t, "%s (%d.%02d:1)", sv_ratio_format(cur, r, sizeof r), hundredths / 100, hundredths % 100); sv_item_set_text(c, t); }
    }
    sv_host_geometry_note(h, note, sizeof note);
    if (note[0] != '\0') add_note(p, note);
  }
  /* Side Presentation: how the extra side area looks, separate from what the platform can produce. A treated side is decorative, never game content. */
  {
    static const char *const sidename[] = {"Comfort", "Borders", "Raw Extension"};
    char side_hint[300];
    const char *what = "";
    if (sv_host_extension_side(h) > 0) {
      if (sv_host_extension_source(h) == SV_EXTSRC_AUTHORED && sv_host_side_treatment(h) == SV_TREAT_PASSTHROUGH && v->widescreen_side_style == SV_SIDE_COMFORT)
        what = "This game's widescreen content is preserved in full. ";
      else if (sv_host_side_treatment(h) == SV_TREAT_COMFORT) what = "The sides are a decorative fill, not extra game content. ";
      else if (sv_host_side_treatment(h) == SV_TREAT_BORDERS) what = "Neutral panels are shown; no extra game content. ";
    }
    snprintf(side_hint, sizeof side_hint, "%s%s", what, sv_side_style_description(v->widescreen_side_style));
    add_choice(p, I_SIDE_STYLE, "Side Presentation", (int)v->widescreen_side_style, SV_SIDE_COUNT, sidename, side_hint);
  }
  if (full) {
    add_toggle(p, I_VSYNC, "VSync", v->vsync, "Syncs presentation to the display. Game speed is paced by the console clock either way.");
    add_toggle(p, I_FPS, "Show FPS Counter", v->show_fps, "Shows the presentation rate on the game screen.");
    if (h->perf != NULL) {   /* SEG-125: only a viewer that attached a collector offers it */
      static const char *const perf_names[] = {"Off", "Player", "Developer"};
      add_choice(p, I_PERF, "Performance Overlay", v->perf_overlay, 3, perf_names, "Host speed, frame times and subsystem timings. Measured on this computer only; never changes the game. F3 cycles it.");
    }
    build_effects(h, p);
    item = sv_page_add(p, SV_ITEM_LABEL, 0, "CRT effect");
    if (item != NULL) sv_item_set_icon(item, "section");
  }
  add_toggle(p, I_TV, "CRT Television", v->tv, "Blends the console's colours as a television did: dots and stripes become the shades they were drawn for. Replaces Dither Blending. Needs Vulkan or Metal. F9 in the game.");   /* ADR 0418 */
  if (v->tv && !sv_host_tv_active(h)) add_note(p, "CRT Television is not shown: no graphics processor with Vulkan or Metal was found.");
  if (sv_host_tv_active(h)) {
    add_tv_look(p, v);
    item = sv_page_add(p, SV_ITEM_BUTTON, I_GO_TV, "Television Options");
    if (item != NULL) { sv_item_set_icon(item, "settings"); sv_item_set_hint(item, "Looks, softness, colours, scanlines, phosphors, glow and glass, beside the game's picture, and a split view to compare."); }
  }
  if (sv_host_tv_active(h) && v->tv_scaling) {
  } else add_choice(p, I_PRESET, "Video Effect", (int)v->preset, v->preset == SV_CRT_CUSTOM ? 5 : 4, preset, "Pixel Perfect is the untouched picture. CRT presets add real scanline/mask/glow/curve passes.");
  if (full && !(sv_host_tv_active(h) && v->tv_scaling)) {
    add_slider(p, I_SCANLINES, "Scanlines", v->scanlines, 0, 100, 5, "%", "Darkens the gap between source lines (needs a window at least 1.5x the picture).");
    add_slider(p, I_MASK, "Phosphor mask", v->mask, 0, 100, 5, "%", "RGB stripe mask over the picture.");
    add_slider(p, I_CURVE, "Curvature", v->curvature, 0, 100, 5, "%", "Barrel distortion of the picture with corner falloff.");
    add_slider(p, I_BLOOM, "Bloom", v->bloom, 0, 100, 5, "%", "Soft glow around bright pixels.");
    add_slider(p, I_BRIGHT, "Brightness", v->brightness, 50, 150, 5, "%", "Picture brightness; values above 100 brighten to compensate for scanlines.");
  }
  if (full) {
    item = sv_page_add(p, SV_ITEM_BUTTON, I_VIDEO_DEFAULTS, "Restore video defaults");
    if (item != NULL) sv_item_set_icon(item, "reset");
    return;
  }
  /* Quick Settings: the design board's icon rows */
  add_toggle(p, I_VSYNC, "VSync", v->vsync, "Syncs presentation to the display. Game speed is paced by the console clock either way.");
  add_toggle(p, I_FPS, "Show FPS Counter", v->show_fps, "Shows the presentation rate on the game screen.");
  for (k = 0; k < p->count; ++k) {
    const int id = p->items[k].id;
    sv_item_set_icon(&p->items[k], id == I_FULLSCREEN ? "fullscreen" : (id == I_SCALE || id == I_ASPECT || id == I_WIDESCREEN || id == I_WS_WIDTH || id == I_WS_RATIO || id == I_WS_CUSTOM || id == I_SIDE_STYLE ? "video" : (id == I_PRESET || id == I_TV ? "settings" : (id == I_VSYNC ? "reset" : "info"))));
  }
}

static void build_controls(SvHost *h, SvPage *p) {
  static const char *const players[] = {"Player 1", "Player 2"};
  const SvBindings *b = &h->settings.bind[h->cfg.system];
  const int player = h->bind_player;
  int a, slot, i;
  SvItem *item;
  add_choice(p, I_PLAYER, "Player", player, 2, players, "Each console has two controller ports. Left/Right switches player.");
  slot = sv_host_pad_assigned(h, player);
  item = sv_page_add(p, SV_ITEM_LABEL, I_PAD_ASSIGNED, "Device");
  if (player == 0 && h->pad_count > 1) {
    const char *names[SV_MAX_PADS + 1];
    int current = 0;
    names[0] = "Auto (first connected)";
    for (i = 0; i < h->pad_count; ++i) { names[i + 1] = h->pads[i].name; if (strcmp(h->pads[i].name, h->settings.pad_name) == 0) current = i + 1; }
    item->kind = SV_ITEM_CHOICE; item->enabled = 1; item->id = I_PAD; item->min = 0; item->max = h->pad_count; item->value = current;
    sv_item_set_text(item, names[current]);
    sv_item_set_hint(item, "Choose which connected gamepad plays Player 1 (the next one plays Player 2).");
  } else if (slot >= 0) {
    /* the device and what has been PROVEN about it (never "connected" alone) */
    SvDiagContext ctx;
    char txt[56];
    const SvDiagDevice *dev = NULL;
    int k;
    for (k = 0; k < sv_diag_count(h->diag); ++k) if (sv_diag_device(h->diag, k)->id == h->pads[slot].id) dev = sv_diag_device(h->diag, k);
    ctx.settings = &h->settings; ctx.system = h->cfg.system; ctx.player = player; ctx.nav_checked = 0;
    snprintf(txt, sizeof txt, "%.34s - %s", h->pads[slot].name, dev != NULL && sv_diag_state_of(h->diag, dev, &ctx) == SV_PAD_LIVE ? "input OK" : "press a button");
    sv_item_set_text(item, txt);
  } else if (h->pad_count > 0) {
    sv_item_set_text(item, "Keyboard (no spare pad)");
  } else {
    char txt[48];
    const SvPadState st = sv_diag_overall(h->diag, NULL);
    if (sv_diag_count(h->diag) == 0) snprintf(txt, sizeof txt, "Keyboard (no controller seen)");
    else snprintf(txt, sizeof txt, "Keyboard (controller: state %s)", sv_pad_state_code(st));
    sv_item_set_text(item, txt);
  }
  item = sv_page_add(p, SV_ITEM_BUTTON, I_GO_PADSTATUS, "Controller status & test");
  if (item != NULL) { sv_item_set_icon(item, "controller"); sv_item_set_hint(item, "Shows what SDL sees (also controllers it cannot use), live buttons and the exact reason a pad does not work."); }
  if (h->cfg.system == SV_SYSTEM_GENESIS) {   /* ADR 0426 */
    const char *const types[SV_PAD_TYPE_COUNT] = {h->auto_pad_six < 0 ? "Automatic" : h->auto_pad_six ? "Automatic (6-button)" : "Automatic (3-button)", "3-button", "6-button"};
    add_choice(p, I_PAD_TYPE, "Controller type", h->settings.pad_type[player], SV_PAD_TYPE_COUNT, types,
               "For this game. Automatic: 6-button when the game says it supports one. Choose 6-button if its X, Y and Z do nothing, 3-button if the game misreads the controller.");
  }
  for (a = 0; a < SV_ACT_COUNT; ++a) {
    char label[24];
    if (!sv_action_available(h->cfg.system, player, (SvAction)a)) continue;
    item = sv_page_add(p, SV_ITEM_BINDING, I_BIND + a, "");
    snprintf(label, sizeof label, "%s", sv_action_label(h->cfg.system, (SvAction)a));
    snprintf(item->label, sizeof item->label, "%s", label);
    sv_item_set_text(item, key_name(b->key[player][a]));
    sv_item_set_text2(item, slot >= 0 || b->pad[player][a] >= 0 ? pad_button_name(b->pad[player][a]) : "No pad");
    sv_item_set_hint(item, h->cfg.system == SV_SYSTEM_GENESIS && ((a >= SV_ACT_BUTTON4 && a <= SV_ACT_BUTTON6) || a == SV_ACT_MODE) ?
                               "Only on a 6-button controller. Left/Right: keyboard or gamepad column. Enter: press the new input. Backspace while listening clears it." :
                               a == SV_ACT_PAUSE ? "The console's own Pause button (a game input, never the menu). Left/Right: keyboard or gamepad column; Enter: press the new input."
                                              : "Left/Right: keyboard or gamepad column. Enter: press the new input. Backspace while listening clears it.");
  }
  add_slider(p, I_DEADZONE, "Stick dead zone", h->settings.deadzone, 5, 60, 5, "%", "Analog stick travel ignored before a direction registers.");
  add_toggle(p, I_RUMBLE, "Rumble", h->settings.rumble, "Lets a mod that offers rumble vibrate the gamepad. Off: nothing ever rumbles. A mod may also have its own switch.");
  item = sv_page_add(p, SV_ITEM_BINDING, I_MENUKEY, "Menu key");
  if (item != NULL) { sv_item_set_text(item, key_name(h->settings.menu_key)); sv_item_set_text2(item, "Back"); sv_item_set_hint(item, "Opens this menu. Esc and the gamepad Back button always work as fallbacks."); }
  item = sv_page_add(p, SV_ITEM_BUTTON, I_CTRL_DEFAULTS, "Restore defaults");
  if (item != NULL) sv_item_set_icon(item, "reset");
}

static void add_section(SvPage *p, const char *title);
static void add_note(SvPage *p, const char *text);

static SvItem *status_row(SvPage *p, const char *label, const char *text) {
  SvItem *i = sv_page_add(p, SV_ITEM_LABEL, I_INFO, label);
  if (i != NULL) sv_item_set_text(i, text);
  return i;
}

static const char *conn_name(int c) {
  switch (c) {
    case SDL_JOYSTICK_CONNECTION_WIRED: return "wired (USB)";
    case SDL_JOYSTICK_CONNECTION_WIRELESS: return "wireless";
    case SV_DIAG_NOT_OPENED: return "not opened";
    default: return "unknown";
  }
}

static void build_padstatus(SvHost *h, SvPage *p) {
  SvDiagContext ctx;
  SvPadState overall;
  char buf[96];
  int i, b;
  SvItem *item;
  ctx.settings = &h->settings; ctx.system = h->cfg.system; ctx.player = h->bind_player; ctx.nav_checked = 0;
  overall = sv_diag_overall(h->diag, &ctx);
  add_section(p, "Controller status");
  snprintf(buf, sizeof buf, "[%s] %s", sv_pad_state_code(overall), sv_pad_state_title(overall));
  item = status_row(p, "State", buf);
  add_note(p, sv_pad_state_advice(overall));
  sv_diag_sdl_version(buf, sizeof buf);
  status_row(p, "SDL", buf);
  {
    char s2[1536];
    if (sv_diag_switch2_message(h->diag, &ctx, h->hid, h->hid_count > 0 ? h->hid_count : 0, s2, sizeof s2) != SV_S2_NOT_SEEN) {
      char *line = s2, *end;
      add_section(p, "Nintendo Switch 2 controller");
      while (*line != '\0') { /* one note per line: a note holds 299 characters */
        end = strchr(line, '\n');
        if (end != NULL) *end = '\0';
        add_note(p, line);
        if (end == NULL) break;
        line = end + 1;
      }
    }
  }
  if (!sv_diag_gamepad_subsystem_ok(h->diag)) {
    snprintf(buf, sizeof buf, "FAILED: %.80s", sv_diag_gamepad_init_error(h->diag)[0] != '\0' ? sv_diag_gamepad_init_error(h->diag) : "no SDL error text");
    item = status_row(p, "Gamepad subsystem", buf);
  }
  if (sv_diag_count(h->diag) == 0) status_row(p, "Devices", "none");
  for (i = 0; i < sv_diag_count(h->diag) && i < 2; ++i) {
    const SvDiagDevice *d = sv_diag_device(h->diag, i);
    const SvPadState st = sv_diag_state_of(h->diag, d, &ctx);
    char held[96] = "";
    add_section(p, d->name);
    snprintf(buf, sizeof buf, "[%s] %s", sv_pad_state_code(st), d->is_gamepad ? (d->open_ok ? "gamepad, open" : "gamepad, OPEN FAILED") : "raw joystick (no mapping)");
    status_row(p, "State", buf);
    snprintf(buf, sizeof buf, "%04x:%04x  %s", d->vendor, d->product, conn_name(d->connection));
    status_row(p, "VID:PID / link", buf);
    snprintf(buf, sizeof buf, "%.32s", d->guid);
    status_row(p, "GUID", buf);
    if (d->open_error[0] != '\0') { snprintf(buf, sizeof buf, "%.46s", d->open_error); status_row(p, "SDL error", buf); }
    snprintf(buf, sizeof buf, "%lu event(s)%s", d->is_gamepad ? d->events : d->raw_events, d->is_gamepad ? "" : " (raw)");
    status_row(p, "Input", buf);
    for (b = 0; b < 21; ++b) {
      if (!((d->buttons >> (unsigned)b) & 1u)) continue;
      if (strlen(held) + 20u < sizeof held) {
        const char *nl = sv_pad_nintendo_label(b);
        snprintf(held + strlen(held), sizeof held - strlen(held), "%s%s", held[0] != '\0' ? ", " : "", sv_pad_position_name(b));
        if (nl != NULL && strlen(held) + 6u < sizeof held) snprintf(held + strlen(held), sizeof held - strlen(held), "(%s)", nl);
      }
    }
    status_row(p, "Pressed now", held[0] != '\0' ? held : "(nothing: press a button)");
    snprintf(buf, sizeof buf, "x %+d%%  y %+d%%", d->axis[SDL_GAMEPAD_AXIS_LEFTX] * 100 / 32767, d->axis[SDL_GAMEPAD_AXIS_LEFTY] * 100 / 32767);
    status_row(p, "Left stick", buf);
  }
  add_section(p, "Menu button");
  add_note(p, "The pause menu opens with Back (Select, Nintendo -) or Guide (Home), or Esc. Start (Nintendo +) is a game button: Genesis Start / Master System Pause. "
              "Positions are SDL's: South/East are Nintendo B/A.");
  item = sv_page_add(p, SV_ITEM_BUTTON, I_PAD_RESCAN, "Rescan controllers");
  if (item != NULL) sv_item_set_icon(item, "reset");
  item = sv_page_add(p, SV_ITEM_BUTTON, I_PAD_HID, "Scan OS devices (Nintendo)");
  if (item != NULL) sv_item_set_hint(item, "Read-only: lists Nintendo HID devices the OS exposes (USB or Bluetooth), even ones SDL does not offer.");
  if (item != NULL && h->hid_thread != NULL) sv_item_disable(item, "Scanning in the background; menus remain responsive.");
  for (i = 0; i < h->hid_count && i < 4; ++i) {
    const SvDiagHid *hd = &h->hid[i];
    snprintf(buf, sizeof buf, "%04x:%04x %s %s%s", hd->vendor, hd->product, hd->bus == 1 ? "USB" : (hd->bus == 2 ? "Bluetooth" : "bus ?"), hd->family[0] != '\0' ? hd->family : hd->product_string,
             hd->matched_joystick ? " (seen by SDL)" : " (NOT a joystick in SDL)");
    status_row(p, "OS device", buf);
  }
  if (h->hid_scanned) {
    if (h->hid_count < 0) status_row(p, "OS scan", "failed");
    else if (h->hid_count == 0) status_row(p, "OS scan", "no Nintendo HID device found");
  }
}

static void add_section(SvPage *p, const char *title) {
  SvItem *i = sv_page_add(p, SV_ITEM_LABEL, 0, title);
  if (i != NULL) sv_item_set_icon(i, "section");
}

static void add_note(SvPage *p, const char *text) {
  SvItem *i = sv_page_add(p, SV_ITEM_LABEL, 0, "");
  if (i != NULL) { sv_item_set_icon(i, "note"); sv_item_set_hint(i, text); }
}

static void build_audio(SvHost *h, SvPage *p) {
  SvItem *item;
  add_slider(p, I_VOLUME, "Master Volume", h->settings.audio.volume, 0, 100, 5, "%", "Playback gain only; the console's generated sound is not changed.");
  add_toggle(p, I_MUTE, "Mute", h->settings.audio.muted, "Silences playback without touching the emulated sound.");
  item = sv_page_add(p, SV_ITEM_LABEL, I_AUDIO_NOTE, "Output Device");
  if (h->audio != NULL) {
    const SDL_AudioDeviceID dev = SDL_GetAudioStreamDevice(h->audio);
    const char *name = dev != 0 ? SDL_GetAudioDeviceName(dev) : NULL;
    sv_item_set_text(item, name != NULL ? name : "System default");
  } else {
    sv_item_set_text(item, "None (silent)");
  }
  add_note(p, "These settings only change how the sound is played on your device (gain). The console's sound itself is unchanged. The output device follows the OS default.");
  item = sv_page_add(p, SV_ITEM_BUTTON, I_AUDIO_DEFAULTS, "Restore audio defaults");
  if (item != NULL) sv_item_set_icon(item, "reset");
}

static void build_system(SvHost *h, SvPage *p) {
  SvDiagnostics d;
  SvItem *item;
  char buf[64];
  int out_w = 0, out_h = 0;
  SvRect dest;
  const unsigned secs = (unsigned)((SDL_GetTicks() - h->session_start) / 1000u);
  memset(&d, 0, sizeof d);
  if (h->cfg.diagnostics != NULL) h->cfg.diagnostics(h->cfg.diagnostics_ctx, &d);
  SDL_GetCurrentRenderOutputSize(h->renderer, &out_w, &out_h);
  dest = sv_layout_dest(out_w, out_h, h->last_w, h->last_h, h->settings.video.aspect, h->settings.video.scale);
  /* left column: the actions (all real); right column: the information */
  item = sv_page_add(p, SV_ITEM_BUTTON, I_SHOT, "Take Screenshot");
  if (item != NULL) { sv_item_set_icon(item, "screenshot"); sv_item_set_hint(item, h->last_screenshot[0] != '\0' ? h->last_screenshot : "Saves the game picture (without menus or effects) as an image."); }
  item = sv_page_add(p, SV_ITEM_BUTTON, I_RESET, "Reset Game");
  if (item != NULL) sv_item_set_icon(item, "reset");
  if (item != NULL && !h->cfg.can_reset) sv_item_disable(item, "Not available: this console's viewer has no proven reset seam.");
  else if (item != NULL) sv_item_set_hint(item, "Restarts the machine from power-on (the recorded input restarts too).");
  item = sv_page_add(p, SV_ITEM_BUTTON, I_GO_PADSTATUS, "Controller status & test");
  if (item != NULL) { sv_item_set_icon(item, "controller"); sv_item_set_hint(item, "What SDL sees (also controllers it cannot use), live buttons, and the exact reason a pad does not work."); }
  item = sv_page_add(p, SV_ITEM_TOGGLE, I_FPS, "Show FPS / status box");
  if (item != NULL) { item->value = h->settings.video.show_fps != 0; sv_item_set_text(item, item->value ? "On" : "Off"); sv_item_set_icon(item, "info"); sv_item_set_hint(item, "A small box on the game screen: system, frame rate, aspect and effect."); }
  item = sv_page_add(p, SV_ITEM_TOGGLE, I_REWIND_PICTURES, "Low-res rewind pictures");
  if (item != NULL) { item->value = h->settings.rewind_low != 0; sv_item_set_text(item, item->value ? "On" : "Off"); sv_item_set_icon(item, "storage"); sv_item_set_hint(item, "Off shows the last minute at the game's own resolution. On keeps small pictures and uses a little less memory. New moments use the choice at once."); }
  item = sv_page_add(p, SV_ITEM_BUTTON, I_INSPECT, "Freeze and Inspect");
  if (item != NULL) { sv_item_set_icon(item, "info"); sv_item_set_hint(item, "Holds the game, goes on one picture at a time and magnifies the pixels under the mouse. F10 in the game."); }
#define ROW(label, ...) do { item = sv_page_add(p, SV_ITEM_LABEL, I_INFO, label); if (item != NULL) { item->column = 1; snprintf(buf, sizeof buf, __VA_ARGS__); sv_item_set_text(item, buf); } } while (0)
#define SECTION(title) do { item = sv_page_add(p, SV_ITEM_LABEL, 0, title); if (item != NULL) { item->column = 1; sv_item_set_icon(item, "section"); } } while (0)
  SECTION("Game Information");
  ROW("System", "%s", sv_system_name(h->cfg.system));
  if (h->cfg.rom_sha256 != NULL && strlen(h->cfg.rom_sha256) == 64u) {
    char half[40];
    snprintf(half, sizeof half, "%.16s", h->cfg.rom_sha256);
    item = sv_page_add(p, SV_ITEM_LABEL, I_INFO, "ROM SHA-256"); if (item != NULL) { item->column = 1; sv_item_set_text(item, half); }
  }
  ROW("Session Time", "%02u:%02u:%02u", secs / 3600u, (secs / 60u) % 60u, secs % 60u);
  SECTION("Runtime Information");
  ROW("Renderer", "%s", sv_host_renderer_name(h));
  ROW("Picture / Output", "%dx%d -> %dx%d", h->last_w, h->last_h, dest.w, dest.h);
  ROW("Frame Rate", "%.1f FPS (%.1f ms)", h->fps, h->frame_ms);
  if (d.audio_active) ROW("Audio Queue", "%u ms, %llu dropped", (unsigned)d.audio_queued_ms, (unsigned long long)d.audio_dropped);
  else ROW("Audio", "no device (silent)");
  {
    const SvPadState st = sv_diag_overall(h->diag, NULL);
    ROW("Controllers", "%d usable, state %s", h->pad_count, sv_pad_state_code(st));
  }
#undef SECTION
#undef ROW
}

static const char *exit_label(const SvHost *h) { (void)h; return SDL_getenv("SEGARECOMP_LAUNCHED") != NULL ? "Return to Launcher" : "Quit"; }

/* ---- SEG-131: save states ---- */

static void slot_name(int slot, char *out, size_t cap) {
  if (slot == 0) snprintf(out, cap, "Quick Slot");
  else snprintf(out, cap, "Slot %d", slot);
}

static void playtime_text(uint64_t ms, char *out, size_t cap) {
  const uint64_t seconds = ms / 1000u, hours = seconds / 3600u, minutes = (seconds / 60u) % 60u, secs = seconds % 60u;
  if (hours > 0u) snprintf(out, cap, "%u:%02u:%02u", (unsigned)hours, (unsigned)minutes, (unsigned)secs);
  else snprintf(out, cap, "%u:%02u", (unsigned)minutes, (unsigned)secs);
}

void sv_pages_state_refresh(SvHost *h) {
  int slot;
  for (slot = 0; slot < SV_STATE_SLOTS; ++slot) {
    SvStateSlotInfo *info = &h->slot_info[slot];
    memset(info, 0, sizeof *info);
    if (!h->has_state || h->state.slot_info == NULL) continue;
    if (h->state.slot_info(h->state.ctx, slot, info) != 0) { memset(info, 0, sizeof *info); continue; }
    if (info->thumb.w > 0 && info->thumb.h > 0 && info->thumb.w <= SV_STATE_THUMB_MAX_W && info->thumb.h <= SV_STATE_THUMB_MAX_H && info->thumb.rgb565 != NULL) {
      memcpy(h->slot_thumb[slot], info->thumb.rgb565, (size_t)info->thumb.w * (size_t)info->thumb.h * 2u);
      info->thumb.rgb565 = h->slot_thumb[slot];
    } else {
      info->thumb.w = info->thumb.h = 0;
      info->thumb.rgb565 = NULL;
    }
  }
  h->slot_tex_stamp++;  /* the focus texture is rebuilt from the refreshed cache */
}

/* "Save State", "Load State" and "Rewind" rows on the pause menu. Without an adapter capability they are present but disabled with the reason. */
static void add_state_rows(SvHost *h, SvPage *p) {
  char why[96] = "";
  SvItem *item;
  const int states_ok = h->has_state && h->state.states_available != NULL && h->state.slot_info != NULL && h->state.states_available(h->state.ctx, why, sizeof why);
  const char *none = "Save states are not available for this system: only the Genesis has whole-machine states so far.";
  item = sv_page_add(p, SV_ITEM_BUTTON, I_STATE_SAVE, "Save State");
  if (item != NULL) {
    sv_item_set_icon(item, "storage");
    if (states_ok && h->state.save_slot != NULL) sv_item_set_hint(item, "Saves the whole machine to the quick slot or one of five numbered slots. Quick save: F5.");
    else sv_item_disable(item, h->has_state ? (why[0] != '\0' ? why : "Save states are not available right now.") : none);
  }
  item = sv_page_add(p, SV_ITEM_BUTTON, I_STATE_LOAD, "Load State");
  if (item != NULL) {
    sv_item_set_icon(item, "import");
    if (states_ok && h->state.load_slot != NULL) sv_item_set_hint(item, "Replaces the running game with a saved state after you confirm. Quick load: F8.");
    else sv_item_disable(item, h->has_state ? (why[0] != '\0' ? why : "Save states are not available right now.") : none);
  }
  item = sv_page_add(p, SV_ITEM_BUTTON, I_REWIND, "Rewind");
  if (item != NULL) {
    char rewind_why[96] = "";
    const int ok = h->has_state && h->state.rewind_available != NULL && h->state.history_count != NULL && h->state.rewind_available(h->state.ctx, rewind_why, sizeof rewind_why);
    sv_item_set_icon(item, "reset");
    if (ok) sv_item_set_hint(item, "Browse the last moments of play as pictures and resume from one of them. Rewind: F7.");
    else sv_item_disable(item, h->has_state && rewind_why[0] != '\0' ? rewind_why : "Rewind is not available for this system yet.");
  }
}

/* SEG-146-T006: the developer entry of the pause menu. Present only when the adapter registered a session control; usable only while a recording is in progress. */
static void add_session_rows(SvHost *h, SvPage *p) {
  char text[96] = "";
  SvItem *item;
  int mode;
  if (!h->has_session || h->session.status == NULL) return;
  mode = h->session.status(h->session.ctx, text, sizeof text);
  item = sv_page_add(p, SV_ITEM_BUTTON, I_SESSION_STOP, "Stop recording");
  if (item == NULL) return;
  sv_item_set_icon(item, "storage");
  if (mode == 1 && h->session.stop != NULL) sv_item_set_hint(item, "Ends the recording at this moment and saves the session file. Quitting the game does the same.");
  else if (mode == 2) sv_item_disable(item, "A recorded session is being replayed: nothing is being recorded.");
  else if (mode == 3) sv_item_disable(item, "The recording is ending at the next frame.");
  else sv_item_disable(item, "No recording is in progress. A recording starts at power-on (start the game with --record <file>).");
}

static void build_slots(SvHost *h, SvPage *p, int saving) {
  int slot;
  for (slot = 0; slot < SV_STATE_SLOTS; ++slot) {
    const SvStateSlotInfo *info = &h->slot_info[slot];
    char label[24], text[40], hint[200];
    SvItem *item;
    slot_name(slot, label, sizeof label);
    item = sv_page_add(p, SV_ITEM_BUTTON, I_SLOT + slot, label);
    if (item == NULL) continue;
    if (info->occupied) {
      char time_text[24];
      playtime_text(info->guest_ms, time_text, sizeof time_text);
      snprintf(text, sizeof text, "%s played", time_text);
      sv_item_set_text(item, text);
      snprintf(hint, sizeof hint, saving ? "Overwrites this state (you will be asked first). Played %s when saved." : "Loads this state: the running game is replaced after you confirm. Played %s when saved.", time_text);
      sv_item_set_hint(item, hint);
    } else if (info->damaged) {
      sv_item_set_text(item, "Unusable");
      if (saving) sv_item_set_hint(item, "A state file is here but cannot be used; saving replaces it after you confirm.");
      else sv_item_disable(item, info->note[0] != '\0' ? info->note : "This state file is damaged or belongs to another game or build.");
    } else {
      sv_item_set_text(item, "Empty");
      if (saving) sv_item_set_hint(item, "Saves the current game here.");
      else sv_item_disable(item, "This slot is empty.");
    }
  }
}

void sv_pages_rebuild(SvHost *h) {
  SvPage *p = sv_menu_top(&h->menu);
  char line_buf[64];
  int focus_id = 0, scroll;
  SvItem *item;
  if (p == NULL) return;
  if (p->focus >= 0 && p->focus < p->count) focus_id = p->items[p->focus].id;
  scroll = p->scroll;
  { int k; for (k = 0; k < p->count; ++k) { const int bi = p->items[k].id == I_MENUKEY ? SV_ACT_COUNT : p->items[k].id - I_BIND; if (p->items[k].kind == SV_ITEM_BINDING && bi >= 0 && bi <= SV_ACT_COUNT) h->bind_col[bi] = (unsigned char)p->items[k].value; } }
  p->count = 0;
  switch (p->page_id) {
    case PAGE_MAIN:
      item = sv_page_add(p, SV_ITEM_BUTTON, I_RESUME, "Resume Game");
      sv_item_set_icon(item, "play");
      sv_item_set_hint(item, "Esc or a gamepad's Back/Select (Nintendo -) opens this menu. Start is a game button.");
      add_state_rows(h, p);
      add_session_rows(h, p);
      sv_item_set_icon(sv_page_add(p, SV_ITEM_BUTTON, I_GO_QUICK, "Quick Settings"), "settings");
      sv_item_set_icon(sv_page_add(p, SV_ITEM_BUTTON, I_GO_VIDEO, "Video & Display"), "video");
      sv_item_set_icon(sv_page_add(p, SV_ITEM_BUTTON, I_GO_CONTROLS, "Controls"), "controller");
      sv_item_set_icon(sv_page_add(p, SV_ITEM_BUTTON, I_GO_AUDIO, "Audio"), "audio");
      sv_item_set_icon(sv_page_add(p, SV_ITEM_BUTTON, I_GO_SYSTEM, "System"), "info");
      sv_item_set_icon(sv_page_add(p, SV_ITEM_LABEL, 0, ""), "divider");  /* leaving the game is set apart from the settings pages */
      item = sv_page_add(p, SV_ITEM_BUTTON, I_QUIT, exit_label(h));
      if (item != NULL) sv_item_set_icon(item, "quit");
      if (item != NULL) sv_item_set_hint(item, h->has_state ? "Leaving does not save the game: use Save State first. Cartridge saves (battery memory) are kept." : "The game is not saved: this viewer has no save states for this system.");
      break;
    case PAGE_QUICK: build_video_core(h, p, 0); break;
    case PAGE_VIDEO: build_video_core(h, p, 1); break;
    case PAGE_HARDWARE: build_hardware(h, p); break;
    case PAGE_CANVAS: build_canvas(h, p); break;
    case PAGE_TV: build_tv(h, p); break;
    case PAGE_CONTROLS: build_controls(h, p); break;
    case PAGE_PADSTATUS: build_padstatus(h, p); break;
    case PAGE_AUDIO: build_audio(h, p); break;
    case PAGE_SYSTEM: build_system(h, p); break;
    case PAGE_STATE_SAVE: build_slots(h, p, 1); break;
    case PAGE_STATE_LOAD: build_slots(h, p, 0); break;
    case PAGE_CONFIRM_OVERWRITE:
      sv_page_add(p, SV_ITEM_BUTTON, I_YES, "Yes, Overwrite");
      sv_page_add(p, SV_ITEM_BUTTON, I_NO, "No, Keep the Old State");
      break;
    case PAGE_CONFIRM_LOADSTATE:
      sv_page_add(p, SV_ITEM_BUTTON, I_YES, "Yes, Load This State");
      sv_page_add(p, SV_ITEM_BUTTON, I_NO, "No, Keep Playing");
      break;
    case PAGE_CONFIRM_QUIT:
      snprintf(line_buf, sizeof line_buf, "Yes, %s", exit_label(h));
      sv_page_add(p, SV_ITEM_BUTTON, I_YES, line_buf);
      sv_page_add(p, SV_ITEM_BUTTON, I_NO, "No, Stay in Game");
      break;
    case PAGE_CONFIRM_RESET:
      sv_page_add(p, SV_ITEM_BUTTON, I_YES, "Yes, Reset Game");
      sv_page_add(p, SV_ITEM_BUTTON, I_NO, "No, Keep Playing");
      break;
    case PAGE_CONFIRM_VIDEO:
      sv_page_add(p, SV_ITEM_BUTTON, I_YES, "Yes, Restore Video Defaults");
      sv_page_add(p, SV_ITEM_BUTTON, I_NO, "No, Keep My Settings");
      break;
    case PAGE_CONFIRM_CONTROLS:
      sv_page_add(p, SV_ITEM_BUTTON, I_YES, "Yes, Restore Control Defaults");
      sv_page_add(p, SV_ITEM_BUTTON, I_NO, "No, Keep My Controls");
      break;
    default: break;
  }
  { int k; for (k = 0; k < p->count; ++k) { const int bi = p->items[k].id == I_MENUKEY ? SV_ACT_COUNT : p->items[k].id - I_BIND; if (p->items[k].kind == SV_ITEM_BINDING && bi >= 0 && bi <= SV_ACT_COUNT) p->items[k].value = h->bind_col[bi]; } }
  p->scroll = scroll;
  if (focus_id != 0) sv_page_restore_focus(p, focus_id); else sv_page_focus_first(p);
  if (p->focus >= p->count) sv_page_focus_first(p);
}

static void open_page(SvHost *h, int page_id, const char *title) {
  SvPage *p = sv_menu_push(&h->menu, page_id, title);
  if (p == NULL) return;
  sv_pages_rebuild(h);
  sv_page_focus_first(sv_menu_top(&h->menu));
  if (page_id >= PAGE_CONFIRM_QUIT) sv_page_restore_focus(sv_menu_top(&h->menu), I_NO); /* a destructive confirmation never starts on "yes" */
}

void sv_pages_open_main(SvHost *h) {
  sv_menu_reset(&h->menu);
  memset(&h->listen, 0, sizeof h->listen);
  h->bind_player = 0;
  open_page(h, PAGE_MAIN, "GAME PAUSED");
}

void sv_pages_close(SvHost *h) { h->menu_open = 0; }

void sv_pages_back(SvHost *h) {
  if (h->listen.kind != SV_LISTEN_NONE) { sv_pages_listen_cancel(h, "Binding cancelled"); return; }
  if (h->menu.depth > 1) { sv_menu_pop(&h->menu); sv_pages_rebuild(h); } else sv_pages_close(h);
}

int sv_pages_wants_preview(const SvHost *h) {
  const SvPage *p = h->menu.depth > 0 ? &h->menu.stack[h->menu.depth - 1] : NULL;
  return p != NULL && (p->page_id == PAGE_VIDEO || p->page_id == PAGE_QUICK || p->page_id == PAGE_HARDWARE || p->page_id == PAGE_CANVAS || p->page_id == PAGE_TV) && h->listen.kind == SV_LISTEN_NONE;
}

/* ---- binding listener ---- */

static void begin_listen(SvHost *h, SvListenKind kind, SvAction action) {
  h->listen.kind = kind;
  h->listen.player = h->bind_player;
  h->listen.action = action;
  h->listen.started = SDL_GetTicks();
  h->listen.after_ts = h->event_ts; /* only an event strictly newer than the activating one can be captured */
}

void sv_pages_listen_cancel(SvHost *h, const char *why) {
  h->listen.kind = SV_LISTEN_NONE;
  if (why != NULL) sv_host_toast(h, why);
}

static void report_move(SvHost *h, const char *what, const SvBindingOwner *from) {
  char msg[96], from_label[24];
  snprintf(from_label, sizeof from_label, "%s", sv_action_label(h->cfg.system, from->action));
  snprintf(msg, sizeof msg, "Conflict: %s was %s (P%d); that binding is now unbound", what, from_label, from->player + 1);
  snprintf(h->conflict_msg, sizeof h->conflict_msg, "%s", msg);
  sv_host_toast(h, msg);
}

void sv_pages_listen_key(SvHost *h, int sc) {
  char msg[96];
  int conflict = 0;
  SvBindingOwner moved = {0, SV_ACT_UP};
  h->conflict_msg[0] = '\0';
  if (h->listen.kind == SV_LISTEN_PAD) {
    if (sc == SDL_SCANCODE_ESCAPE) sv_pages_listen_cancel(h, "Binding cancelled");
    else if (sc == SDL_SCANCODE_BACKSPACE || sc == SDL_SCANCODE_DELETE) {
      sv_assign_pad(&h->settings, h->cfg.system, h->listen.player, h->listen.action, -1, NULL, NULL);
      h->listen.kind = SV_LISTEN_NONE; sv_host_mark_dirty(h); sv_host_toast(h, "Gamepad binding cleared");
    }
    return;
  }
  if (h->event_ts <= h->listen.after_ts) return;
  if (sc == SDL_SCANCODE_ESCAPE) { sv_pages_listen_cancel(h, "Binding cancelled"); return; }
  if (h->listen.kind == SV_LISTEN_MENU_KEY) {
    int sys, p, a;
    if (sc == SDL_SCANCODE_BACKSPACE || sc == SDL_SCANCODE_DELETE) { h->settings.menu_key = SV_KEY_ESCAPE; sv_host_toast(h, "Menu key restored to Esc"); }
    else {
      if (sc == SDL_SCANCODE_F3 || sc == SDL_SCANCODE_F10 || sc == SDL_SCANCODE_F11 || sc == SDL_SCANCODE_F12) { sv_host_toast(h, "That key is a host hotkey"); h->listen.kind = SV_LISTEN_NONE; return; }
      h->settings.menu_key = sc;
      for (sys = 0; sys < SV_SYSTEM_COUNT; ++sys)
        for (p = 0; p < SV_PLAYERS; ++p)
          for (a = 0; a < SV_ACT_COUNT; ++a)
            if (h->settings.bind[sys].key[p][a] == sc) { h->settings.bind[sys].key[p][a] = 0; conflict = 1; }
      snprintf(msg, sizeof msg, conflict ? "Menu key set to %s; a game binding using it was cleared" : "Menu key set to %s (Esc still works)", key_name(sc));
      sv_host_toast(h, msg);
    }
    h->listen.kind = SV_LISTEN_NONE;
    sv_host_mark_dirty(h);
    return;
  }
  if (sc == SDL_SCANCODE_BACKSPACE || sc == SDL_SCANCODE_DELETE) {
    sv_assign_key(&h->settings, h->cfg.system, h->listen.player, h->listen.action, 0, NULL, NULL);
    sv_host_toast(h, "Key binding cleared");
  } else if (sv_assign_key(&h->settings, h->cfg.system, h->listen.player, h->listen.action, sc, &moved, &conflict) != 0) {
    snprintf(msg, sizeof msg, "%s is reserved by the viewer", key_name(sc));
    sv_host_toast(h, msg);
  } else if (conflict) report_move(h, key_name(sc), &moved);
  else { snprintf(msg, sizeof msg, "%s bound to %s", sv_action_label(h->cfg.system, h->listen.action), key_name(sc)); sv_host_toast(h, msg); }
  h->listen.kind = SV_LISTEN_NONE;
  sv_host_mark_dirty(h);
}

void sv_pages_listen_pad(SvHost *h, int button) {
  char msg[96];
  int conflict = 0;
  h->conflict_msg[0] = '\0';
  SvBindingOwner moved = {0, SV_ACT_UP};
  if (h->listen.kind != SV_LISTEN_PAD || h->event_ts <= h->listen.after_ts) return;
  if (button == SDL_GAMEPAD_BUTTON_BACK || button == SDL_GAMEPAD_BUTTON_GUIDE) { sv_host_toast(h, "Back and Guide open the menu"); h->listen.kind = SV_LISTEN_NONE; return; }
  sv_assign_pad(&h->settings, h->cfg.system, h->listen.player, h->listen.action, button, &moved, &conflict);
  if (conflict) report_move(h, pad_button_name(button), &moved);
  else { snprintf(msg, sizeof msg, "%s bound to %s", sv_action_label(h->cfg.system, h->listen.action), pad_button_name(button)); sv_host_toast(h, msg); }
  h->listen.kind = SV_LISTEN_NONE;
  sv_host_mark_dirty(h);
}

/* ---- applying menu events ---- */

/* Saves the running game to `slot`; the outcome is always shown, and the slot list is refreshed so a failure never looks like a save. */
static void do_save_slot(SvHost *h, int slot) {
  char name[16], error[96] = "", text[160];
  slot_name(slot, name, sizeof name);
  if (h->state.save_slot != NULL && h->state.save_slot(h->state.ctx, slot, error, sizeof error) == 0) snprintf(text, sizeof text, "State saved - %s", name);
  else snprintf(text, sizeof text, "Save failed: %s", error[0] != '\0' ? error : "unknown error");
  sv_host_toast(h, text);
  sv_pages_state_refresh(h);
  sv_pages_rebuild(h);
}

void sv_pages_apply(SvHost *h, SvMenuEvent ev) {
  int repaint = 0;
  SvVideoSettings *v = &h->settings.video;
  const SvPage *page = sv_menu_top(&h->menu);
  if (ev.kind == SV_EVENT_NONE || page == NULL) return;
  if (ev.kind == SV_EVENT_BACK) { sv_pages_back(h); return; }
  if (ev.kind == SV_EVENT_ACTIVATE) {
    switch (ev.item_id) {
      case I_RESUME: sv_pages_close(h); return;
      case I_STATE_SAVE: sv_pages_state_refresh(h); open_page(h, PAGE_STATE_SAVE, "SAVE STATE"); return;
      case I_STATE_LOAD: sv_pages_state_refresh(h); open_page(h, PAGE_STATE_LOAD, "LOAD STATE"); return;
      case I_SESSION_STOP: {
        char message[200] = "";
        if (h->has_session && h->session.stop != NULL) {
          const int rc = h->session.stop(h->session.ctx, message, sizeof message);
          char toast[240];
          snprintf(toast, sizeof toast, rc == 0 ? "Recording stopped - %s" : "Recording problem: %s", message);
          sv_host_toast(h, toast);
        }
        sv_pages_rebuild(h);
        return;
      }
      case I_REWIND: sv_pages_close(h); h->want_rewind = 1; return;   /* the rewind surface opens when the pause menu has closed (sv_host.c) */
      case I_GO_QUICK: open_page(h, PAGE_QUICK, "QUICK SETTINGS"); return;
      case I_GO_VIDEO: open_page(h, PAGE_VIDEO, "VIDEO & DISPLAY"); return;
      case I_GO_CANVAS: open_page(h, PAGE_CANVAS, "MOD PICTURE"); return;
      case I_GO_TV: open_page(h, PAGE_TV, "TELEVISION"); return;
      case I_PHOTO: sv_pages_close(h); h->want_photo = 1; return;
      case I_INSPECT: sv_pages_close(h); h->want_inspect = 1; return;
      case I_GO_HARDWARE: open_page(h, PAGE_HARDWARE, "HARDWARE RENDERER"); return;
      case I_GO_CONTROLS: open_page(h, PAGE_CONTROLS, "CONTROLS"); return;
      case I_GO_PADSTATUS: open_page(h, PAGE_PADSTATUS, "CONTROLLER STATUS"); return;
      case I_PAD_RESCAN: sv_diag_scan(h->diag); sv_host_toast(h, "Rescanned controllers"); return;
      case I_PAD_HID: sv_host_start_hid_scan(h); return;
      case I_GO_AUDIO: open_page(h, PAGE_AUDIO, "AUDIO"); return;
      case I_AUDIO_DEFAULTS:
        h->settings.audio.volume = 100; h->settings.audio.muted = 0;
        sv_host_apply_audio(h); sv_host_mark_dirty(h); sv_host_toast(h, "Audio settings restored"); return;
      case I_GO_SYSTEM: open_page(h, PAGE_SYSTEM, "SYSTEM / DIAGNOSTICS"); return;
      case I_QUIT: open_page(h, PAGE_CONFIRM_QUIT, SDL_getenv("SEGARECOMP_LAUNCHED") != NULL ? "Return to Launcher?" : "Quit the game?"); return;
      case I_SHOT: sv_host_take_screenshot(h); return;
      case I_RESET: if (h->cfg.can_reset) open_page(h, PAGE_CONFIRM_RESET, "Reset the game?"); return;
      case I_VIDEO_DEFAULTS: open_page(h, PAGE_CONFIRM_VIDEO, "Restore video defaults?"); return;
      case I_CTRL_DEFAULTS: open_page(h, PAGE_CONFIRM_CONTROLS, "Restore control defaults?"); return;
      case I_MENUKEY: if (ev.value == 1) sv_host_toast(h, "Back always opens the menu on a gamepad"); else begin_listen(h, SV_LISTEN_MENU_KEY, SV_ACT_UP); return;
      case I_NO: sv_pages_back(h); return;
      case I_YES:
        switch (page->page_id) {
          case PAGE_CONFIRM_QUIT: h->quit = 1; sv_pages_close(h); break;
          case PAGE_CONFIRM_OVERWRITE:
            sv_menu_pop(&h->menu);
            do_save_slot(h, h->pending_slot);
            break;
          case PAGE_CONFIRM_LOADSTATE: {
            char name[16], error[96] = "", text[160];
            slot_name(h->pending_slot, name, sizeof name);
            if (h->state.load_slot != NULL && h->state.load_slot(h->state.ctx, h->pending_slot, error, sizeof error) == 0) {
              snprintf(text, sizeof text, "State loaded - %s", name);
              sv_host_toast(h, text);
              sv_host_release_inputs(h);
              sv_pages_close(h);   /* straight back into the game, not into a settings page */
            } else {
              snprintf(text, sizeof text, "Load failed: %s", error[0] != '\0' ? error : "unknown error");
              sv_host_toast(h, text);
              sv_menu_pop(&h->menu);   /* the running game is unchanged: stay on the slot list */
              sv_pages_state_refresh(h);
              sv_pages_rebuild(h);
            }
            break;
          }
          case PAGE_CONFIRM_RESET: h->reset = 1; sv_pages_close(h); break;
          case PAGE_CONFIRM_VIDEO: {
            SvVideoSettings keep = h->settings.video;
            sv_video_defaults(&h->settings.video); h->settings.cpu_speed = 0;
            h->settings.video.window_w = keep.window_w;
            h->settings.video.window_h = keep.window_h;
            sv_host_apply_video(h); sv_host_restyle(h); sv_host_mark_dirty(h); sv_host_toast(h, "Video settings restored");
            sv_menu_pop(&h->menu); sv_pages_rebuild(h);
            break;
          }
          case PAGE_CONFIRM_CONTROLS:
            sv_bindings_defaults(&h->settings, h->cfg.system);
            h->settings.deadzone = 25; h->settings.rumble = 1; h->settings.menu_key = SV_KEY_ESCAPE; h->settings.pad_name[0] = '\0';
            memset(h->settings.pad_type, 0, sizeof h->settings.pad_type);
            sv_host_mark_dirty(h); sv_host_toast(h, "Controls restored to defaults");
            sv_menu_pop(&h->menu); sv_pages_rebuild(h);
            break;
          default: break;
        }
        return;
      default: break;
    }
    if (ev.item_id >= I_SLOT && ev.item_id < I_SLOT + SV_STATE_SLOTS) {
      const int slot = ev.item_id - I_SLOT;
      char name[16];
      slot_name(slot, name, sizeof name);
      h->pending_slot = slot;
      if (page->page_id == PAGE_STATE_SAVE) {
        if (h->slot_info[slot].occupied || h->slot_info[slot].damaged) {
          char title[48];
          snprintf(title, sizeof title, "Overwrite %s?", name);
          open_page(h, PAGE_CONFIRM_OVERWRITE, title);
        } else {
          do_save_slot(h, slot);
        }
      } else if (page->page_id == PAGE_STATE_LOAD && h->slot_info[slot].occupied) {
        char title[48];
        snprintf(title, sizeof title, "Load %s?", name);
        open_page(h, PAGE_CONFIRM_LOADSTATE, title);
      }
      return;
    }
    if (ev.item_id >= I_BIND && ev.item_id < I_BIND + SV_ACT_COUNT) {
      if (ev.value == 1 && sv_host_pad_assigned(h, h->bind_player) < 0) sv_host_toast(h, "Connect a gamepad to rebind its buttons");
      else begin_listen(h, ev.value == 1 ? SV_LISTEN_PAD : SV_LISTEN_KEY, (SvAction)(ev.item_id - I_BIND));
    }
    return;
  }
  /* SV_EVENT_CHANGED */
  if (ev.item_id > I_CANVAS_OPTION && ev.item_id <= I_CANVAS_OPTION + SV_CANVAS_OPTIONS) {   /* ADR 0419: the mod's own option */
    sv_canvas_choose(v, ev.item_id - I_CANVAS_OPTION, ev.value);
    sv_host_mark_dirty(h);
    sv_pages_rebuild(h);
    return;
  }
  switch (ev.item_id) {
    case I_FULLSCREEN: v->fullscreen = ev.value; sv_host_apply_video(h); break;
    case I_SCALE: v->scale = (SvScaleMode)ev.value; break;
    case I_ASPECT: v->aspect = (SvAspect)ev.value; sv_host_restyle(h); break;
    case I_WS_WIDTH: /* presentation only: re-lays out and re-treats the retained frame at once; no guest frame is needed or advanced */
      v->widescreen_width = ev.value;
      sv_settings_sanitize(&h->settings);
      sv_host_restyle(h);
      sv_host_mark_dirty(h);
      sv_pages_rebuild(h);
      return;
    case I_WS_RATIO: /* an exact display aspect; 0 returns to the Width slider, 5 = Custom */
      h->settings.ratio_rejected = 0;
      if (ev.value == 0) { v->widescreen_ratio.num = 0; v->widescreen_ratio.den = 0; }
      else if (ev.value >= 1 && ev.value <= SV_RATIO_PRESET_COUNT) v->widescreen_ratio = sv_ratio_preset(ev.value - 1);
      else if (ev.value == 5 && !(sv_ratio_valid(v->widescreen_ratio) && !ratio_is_preset(v->widescreen_ratio))) {   /* start Custom from what is shown now, rounded to hundredths */
        int num, den, hundredths;
        if (sv_ratio_valid(v->widescreen_ratio)) { num = v->widescreen_ratio.num; den = v->widescreen_ratio.den; } else sv_widescreen_width_ratio(v->widescreen_width, &num, &den);
        hundredths = clampi_pages((int)(((int64_t)num * 100 + den / 2) / den));
        v->widescreen_ratio.num = hundredths; v->widescreen_ratio.den = 100;
      }
      sv_settings_sanitize(&h->settings);
      sv_host_restyle(h);
      sv_host_mark_dirty(h);
      sv_pages_rebuild(h);
      return;
    case I_WS_CUSTOM: /* the custom aspect in hundredths: N:100, always inside 4:3..32:9 by the slider's own range */
      h->settings.ratio_rejected = 0;
      v->widescreen_ratio.num = clampi_pages(ev.value);
      v->widescreen_ratio.den = 100;
      sv_settings_sanitize(&h->settings);
      sv_host_restyle(h);
      sv_host_mark_dirty(h);
      sv_pages_rebuild(h);
      return;
    case I_WIDESCREEN: /* a presentation preference only: nothing here touches the guest, the run loop or the recording */
      v->widescreen = (SvWidescreenMode)ev.value;
      sv_settings_sanitize(&h->settings);
      if (v->widescreen != sv_host_widescreen_effective(h) && h->widescreen_fallbacks != UINT32_MAX) h->widescreen_fallbacks++;
      sv_host_restyle(h);
      sv_host_mark_dirty(h);
      sv_pages_rebuild(h); /* refresh the explanation and the support status for the new selection */
      return;
    case I_SIDE_STYLE: /* presentation only; applied at once to the frame on screen, no guest, producer or recording involvement */
      v->widescreen_side_style = (SvSideStyle)ev.value;
      sv_settings_sanitize(&h->settings);
      sv_host_restyle(h);
      sv_host_mark_dirty(h);
      sv_pages_rebuild(h);
      return;
    case I_TV:   /* ADR 0418 */
      v->tv = ev.value;
      if (v->tv && !sv_host_tv_ready(h)) { v->tv = 0; sv_host_toast(h, "CRT Television needs a graphics processor: Vulkan or Metal was not found"); }
      sv_pages_rebuild(h);
      repaint = 1;
      break;
    case I_TV_SCALING: v->tv_scaling = ev.value; sv_pages_rebuild(h); break;
    case I_TV_PRESET: sv_tv_preset_apply(v, (SvTvPreset)ev.value); sv_pages_rebuild(h); break;
    case I_TV_SPLIT: h->tv_split = ev.value; return;   /* for this session */
    case I_TV_MARKS: h->tv_marks = ev.value; return;
    case I_TV_DOTS: v->tv_dots = ev.value; sv_pages_rebuild(h); break;
    case I_TV_SOFTNESS: v->tv_softness = ev.value; sv_pages_rebuild(h); break;
    case I_TV_BLEED: v->tv_bleed = ev.value; sv_pages_rebuild(h); break;
    case I_TV_SCANLINES: v->tv_scanlines = ev.value; sv_pages_rebuild(h); break;
    case I_TV_MASK: v->tv_mask = ev.value; sv_pages_rebuild(h); break;
    case I_TV_PHOSPHORS: v->tv_phosphors = ev.value; sv_pages_rebuild(h); break;
    case I_TV_GLOW: v->tv_glow = ev.value; sv_pages_rebuild(h); break;
    case I_TV_BRIGHTNESS: v->tv_brightness = ev.value; sv_pages_rebuild(h); break;
    case I_TV_COLOUR: v->tv_colour = ev.value; sv_pages_rebuild(h); break;
    case I_TV_WARMTH: v->tv_warmth = ev.value; sv_pages_rebuild(h); break;
    case I_TV_CURVE: v->tv_curvature = ev.value; sv_pages_rebuild(h); break;
    case I_PRESET: sv_apply_crt_preset(v, (SvCrtPreset)ev.value); sv_host_toast(h, sv_crt_preset_name(v->preset)); break;
    case I_VSYNC: v->vsync = ev.value; sv_host_apply_video(h); break;
    case I_FPS: v->show_fps = ev.value; break;
    case I_PERF: v->perf_overlay = ev.value; break;
    case I_OTHER_PLAYER: v->other_player = ev.value; break;
    case I_NET_INFO: v->net_info = ev.value; break;
    case I_CANVAS: v->canvas = ev.value; h->canvas_broken = 0; sv_pages_rebuild(h); break;   /* ADR 0419 */
    case I_CANVAS_PRESET: sv_canvas_preset_apply(v, (SvCanvasPreset)ev.value); h->canvas_broken = 0; sv_pages_rebuild(h); break;
    case I_CANVAS_SHADOWS: v->canvas_shadows = ev.value; sv_pages_rebuild(h); break;
    case I_CANVAS_REFLECTIONS: v->canvas_reflections = ev.value; sv_pages_rebuild(h); break;
    case I_CANVAS_DETAIL: v->canvas_detail = ev.value + SV_CANVAS_LOW; sv_pages_rebuild(h); break;
    case I_CANVAS_GLOW: v->canvas_glow = ev.value; break;
    case I_CANVAS_FIELD: v->canvas_field = ev.value; break;
    case I_CANVAS_STYLE: v->canvas_style = ev.value; sv_pages_rebuild(h); break;
    case I_CANVAS_SPLIT: h->canvas_split = ev.value; return;   /* for this session */
    case I_RENDERER: v->hardware = ev.value; sv_pages_rebuild(h); repaint = 1; break;   /* its row appears and disappears with it */
    case I_HW_PRESET: sv_hardware_preset_apply(v, (SvHardwarePreset)ev.value); sv_pages_rebuild(h); repaint = 1; break;   /* ADR 0399 */
    case I_RESOLUTION: v->resolution = ev.value; h->canvas_broken = 0; sv_pages_rebuild(h); repaint = 1; break;
    case I_ANTIALIAS: v->antialias = ev.value; h->canvas_broken = 0; sv_pages_rebuild(h); repaint = 1; break;
    case I_POLYGONS: v->smooth_polygons = ev.value; sv_pages_rebuild(h); repaint = 1; break;
    case I_SPRITES: v->smooth_sprites = ev.value; sv_pages_rebuild(h); repaint = 1; break;
    case I_LAYERS: v->smooth_layers = ev.value; sv_pages_rebuild(h); repaint = 1; break;
    case I_MESH: v->mesh_blend = ev.value; sv_pages_rebuild(h); repaint = 1; break;
    case I_FADES: v->smooth_fades = ev.value; sv_pages_rebuild(h); break;
    case I_FPS_TARGET: v->fps_target = ev.value >= 0 && ev.value < K_FPS_TARGETS ? k_fps_targets[ev.value] : SV_FPS_CONSOLE; if ((h->effects & SV_FX_HARDWARE) != 0u) sv_pages_rebuild(h); break;   /* it is part of a preset there */
    case I_BLEND: v->blend = (SvBlendMode)ev.value; break;
    case I_STEREO: v->stereo = (SvStereoMode)ev.value; sv_pages_rebuild(h); break;   /* the depth row appears and disappears with it */
    case I_CPU: h->settings.cpu_speed = ev.value; break;
    case I_VOLUME3D: v->volume = (SvVolumeMode)ev.value; break;
    case I_STEREO_DEPTH: v->stereo_depth = ev.value; break;
    case I_SCANLINES: v->scanlines = ev.value; reclassify_preset(v); break;
    case I_MASK: v->mask = ev.value; reclassify_preset(v); break;
    case I_CURVE: v->curvature = ev.value; reclassify_preset(v); break;
    case I_BLOOM: v->bloom = ev.value; reclassify_preset(v); break;
    case I_BRIGHT: v->brightness = ev.value; reclassify_preset(v); break;
    case I_VOLUME: h->settings.audio.volume = ev.value; sv_host_apply_audio(h); break;
    case I_REWIND_PICTURES: h->settings.rewind_low = ev.value; sv_state_set_low_pictures(h->settings.rewind_low); break;
    case I_MUTE: h->settings.audio.muted = ev.value; sv_host_apply_audio(h); break;
    case I_PLAYER: h->bind_player = ev.value; break;
    case I_PAD: h->settings.pad_name[0] = '\0'; if (ev.value >= 1 && ev.value <= h->pad_count) snprintf(h->settings.pad_name, sizeof h->settings.pad_name, "%s", h->pads[ev.value - 1].name); break;
    case I_DEADZONE: h->settings.deadzone = ev.value; break;
    case I_PAD_TYPE: h->settings.pad_type[h->bind_player] = ev.value; break;
    case I_RUMBLE: h->settings.rumble = ev.value; if (!ev.value) sv_host_rumble_stop(h); break;
    default: return;
  }
  sv_settings_sanitize(&h->settings);
  sv_host_mark_dirty(h);
  if (repaint && h->cfg.repaint != NULL) h->cfg.repaint(h->cfg.repaint_ctx);
}
