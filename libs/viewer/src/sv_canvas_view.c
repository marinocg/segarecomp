/* ADR 0419: the mod's picture in the window: which of the two pictures is shown, the soft change between them, the split view, and what the player's settings mean to the renderer (sv_canvas.c). */
#include "sv_internal.h"

#include <string.h>

#include "sv_canvas.h"

#define FADE_NS 180000000.0f   /* one picture to the other */

void sv_host_set_canvas(SvHost *h, const struct SvCanvasStore *store) { if (h != NULL) h->canvas_store = store; }
void sv_host_mark_canvas(SvHost *h) { if (h != NULL) h->canvas_scene = h->canvas_store != NULL ? h->canvas_store->scene.serial : 0U; }
void sv_host_set_canvas_phase(SvHost *h, float phase) {
  if (h == NULL) return;
  h->canvas_phase = h->canvas_store != NULL && h->canvas_scene != 0U && h->canvas_store->scene.serial != h->canvas_scene ? 0.0f : phase;
}
int sv_host_canvas_state(const SvHost *h) {
  if (h == NULL || h->canvas_store == NULL) return SV_CANVAS_NONE;
  return h->gpu == NULL ? SV_CANVAS_NO_GPU : h->canvas_broken ? SV_CANVAS_FAILED : SV_CANVAS_READY;
}
int sv_host_canvas_shown(const SvHost *h) { return h->canvas_mix > 0.0f && h->canvas_tex != NULL; }

const char *sv_canvas_option(const SvHost *h, int option, const char *names[8], int *count, int *now) {
  const SvCanvasOption *o;
  int i;
  if (h->canvas_store == NULL || option < 1 || option > (int)SEGA_MOD_CANVAS_OPTIONS) return NULL;
  o = &h->canvas_store->option[option];
  if (o->choice_count == 0U) return NULL;
  for (i = 0; i < (int)o->choice_count; ++i) names[i] = o->choice[i];
  *count = (int)o->choice_count;
  *now = sv_canvas_choice(&h->settings.video, option, *count, (int)o->initial);
  return o->label;
}

static SvCanvasLook look_of(const SvHost *h, int w, int hh) {
  const SvVideoSettings *v = &h->settings.video;
  SvCanvasLook l;
  int i;
  memset(&l, 0, sizeof l);
  l.width = w; l.height = hh;
  l.lines = v->resolution == SV_RESOLUTION_WINDOW ? 0 : 224 * v->resolution;
  if (l.lines > 2 * hh) l.lines = 2 * hh;
  l.multisample = v->antialias >= SV_AA_4X;
  l.supersample = v->antialias >= SV_AA_16X;
  l.shadows = v->canvas_shadows; l.reflections = v->canvas_reflections; l.detail = v->canvas_detail - SV_CANVAS_LOW; l.style = v->canvas_style;
  l.glow = (float)v->canvas_glow / 100.0f; l.field = (float)v->canvas_field / 100.0f;
  for (i = 1; i <= (int)SEGA_MOD_CANVAS_OPTIONS; ++i) l.choice[i] = sv_canvas_choice(v, i, (int)h->canvas_store->option[i].choice_count, (int)h->canvas_store->option[i].initial);
  l.flats = !h->photo.open;
  l.phase = h->canvas_phase;
  if (h->photo.open) {
    l.orbit = h->photo.moved; l.yaw = h->photo.yaw; l.pitch = h->photo.pitch; l.zoom = h->photo.zoom; l.pan[0] = h->photo.pan[0]; l.pan[1] = h->photo.pan[1];
    l.phase = 1.0f;
    if (h->photo.taking) { l.lines = 0; l.multisample = l.supersample = 1; l.shadows = SV_CANVAS_HIGH; l.reflections = SV_CANVAS_MEDIUM; l.detail = SV_CANVAS_HIGH - SV_CANVAS_LOW; }
  }
  l.game = h->last_rgb; l.game_w = h->last_w; l.game_h = h->last_h; l.game_serial = h->picture_serial;
  return l;
}

static void forget_texture(SvHost *h) {
  if (h->canvas_tex != NULL) SDL_DestroyTexture(h->canvas_tex);
  h->canvas_tex = NULL;
  h->canvas_gpu_tex = NULL;
}

static int draw(SvHost *h, int w, int hh) {
  SvCanvasLook look;
  SDL_GPUTexture *made;
  if (h->canvas == NULL && (h->canvas = sv_canvas_open(h->gpu)) == NULL) { h->canvas_broken = 1; sv_host_toast(h, "The mod's picture could not be started on this graphics processor"); return -1; }
  look = look_of(h, w, hh);
  if (!sv_canvas_has_camera(h->canvas_store, &look)) return h->canvas_tex != NULL ? 0 : -1;   /* it has stopped showing one: the last fades out */
  if (h->canvas_tex != NULL && (h->canvas_tex->w != w || h->canvas_tex->h != hh)) forget_texture(h);   /* before the renderer lets go of its image */
  made = sv_canvas_draw(h->canvas, h->canvas_store, &look);
  if (made == NULL) {
    forget_texture(h);
    h->canvas_broken = 1;
    sv_host_toast(h, sv_canvas_error(h->canvas)[0] != '\0' ? sv_canvas_error(h->canvas) : "The mod's picture could not be drawn; try a lower resolution");
    return -1;
  }
  if (made != h->canvas_gpu_tex) {
    const SDL_PropertiesID p = SDL_CreateProperties();
    forget_texture(h);
    SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER, SDL_PIXELFORMAT_RGBA32);
    SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER, SDL_TEXTUREACCESS_STATIC);
    SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, w);
    SDL_SetNumberProperty(p, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER, hh);
    SDL_SetPointerProperty(p, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER, made);
    h->canvas_tex = SDL_CreateTextureWithProperties(h->renderer, p);
    SDL_DestroyProperties(p);
    if (h->canvas_tex == NULL) { h->canvas_broken = 1; return -1; }
    h->canvas_gpu_tex = made;
  }
  return 0;
}

/* Draws the mod's picture for this window when it is on, or on its way in or out. Returns whether the game's own picture is (also) needed beneath it. */
int sv_canvas_view_prepare(SvHost *h, int w, int hh) {
  const Uint64 now = SDL_GetTicksNS();
  const int wanted = h->canvas_store != NULL && h->canvas_store->visible && h->settings.video.canvas && !h->canvas_broken;
  float step = (float)(now - h->canvas_drawn_ns);
  if (h->canvas_store == NULL) return 1;
  if (wanted && h->gpu == NULL) {
    if (!h->canvas_told) sv_host_toast(h, "This mod's picture needs a graphics processor (Vulkan or Metal): showing the game's own");
    h->canvas_told = 1;
    return 1;
  }
  if (h->canvas_drawn_ns == 0U || step > 34.0e6f) step = 34.0e6f;   /* a slow machine sees the change too */
  h->canvas_drawn_ns = now;
  h->canvas_mix += (wanted ? step : -step) / FADE_NS;
  if (h->canvas_mix > 1.0f || (wanted && h->photo.open)) h->canvas_mix = 1.0f;
  if (h->canvas_mix < 0.0f) h->canvas_mix = 0.0f;
  if (h->canvas_mix <= 0.0f && !(h->canvas_split && wanted)) return 1;
  if (draw(h, w, hh) != 0) { h->canvas_mix = 0.0f; return 1; }
  return h->canvas_mix < 1.0f || (h->canvas_split && !h->photo.open);
}

void sv_canvas_view_show(SvHost *h, int w, int hh) {
  const int split = h->canvas_split && !h->photo.open && h->canvas_store != NULL && h->canvas_store->visible;
  SDL_FRect all = {0.0f, 0.0f, (float)w, (float)hh};
  if (h->canvas_tex == NULL || (h->canvas_mix <= 0.0f && !split)) return;
  h->game_rect.x = h->game_rect.y = 0; h->game_rect.w = w; h->game_rect.h = hh;
  SDL_SetTextureBlendMode(h->canvas_tex, SDL_BLENDMODE_BLEND);
  SDL_SetTextureAlphaModFloat(h->canvas_tex, split ? 1.0f : h->canvas_mix * h->canvas_mix * (3.0f - 2.0f * h->canvas_mix));
  if (split) {
    const SDL_Rect half = {w / 2, 0, w - w / 2, hh};
    SDL_SetRenderClipRect(h->renderer, &half);
    SDL_RenderTexture(h->renderer, h->canvas_tex, NULL, &all);
    SDL_SetRenderClipRect(h->renderer, NULL);
    sv_host_fill(h, w / 2 - 1, 0, 2, hh, (SDL_Color){255, 255, 255, 255});
  } else SDL_RenderTexture(h->renderer, h->canvas_tex, NULL, &all);
}

void sv_canvas_view_cost(const SvHost *h, char *text, size_t cap) {
  unsigned triangles = 0U, calls = 0U;
  sv_canvas_cost(h->canvas, &triangles, &calls);
  snprintf(text, cap, "Mod picture %u k triangles, %u draws", (triangles + 500U) / 1000U, calls);
}

void sv_canvas_view_close(SvHost *h) {
  forget_texture(h);
  sv_canvas_close(h->canvas);
  h->canvas = NULL;
  h->canvas_store = NULL;
}
