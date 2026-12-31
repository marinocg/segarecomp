#ifndef SEGARECOMP_VIEWER_SV_TV_H
#define SEGARECOMP_VIEWER_SV_TV_H
/* ADR 0418: the CRT television: two fragment shaders on SDL's GPU renderer. The first makes each line of the picture what a television made of its signal; the second draws those lines at the size of the window as a tube
 * does (scanlines, phosphor stripes, curved glass). The state, then the drawing; the second part is included by sv_host.c only. */
#include <SDL3/SDL.h>

typedef struct SvTv {
  SDL_GPUShader *signal_shader, *tube_shader;
  SDL_GPURenderState *signal, *tube;   /* both or neither */
} SvTv;

#ifdef SV_TV_DRAW   /* sv_host.c */
#include "sv_tv_shaders.h"

static SDL_GPUShader *tv_shader(SDL_GPUDevice *device, const uint32_t *spirv, size_t bytes, const char *const *metal) {
  SDL_GPUShaderCreateInfo info;
  SDL_GPUShader *shader;
  char *text = NULL;
  SDL_zero(info);
  info.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
  info.num_samplers = 1;
  info.num_uniform_buffers = 1;
  if ((SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_SPIRV) != 0u) {
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.entrypoint = "main";
    info.code = (const Uint8 *)(const void *)spirv;
    info.code_size = bytes;
  } else if ((SDL_GetGPUShaderFormats(device) & SDL_GPU_SHADERFORMAT_MSL) != 0u) {
    size_t size = 1u, used = 0u;
    int i;
    for (i = 0; metal[i] != NULL; ++i) size += strlen(metal[i]);
    text = (char *)malloc(size);
    if (text == NULL) return NULL;
    for (i = 0; metal[i] != NULL; ++i) { const size_t n = strlen(metal[i]); memcpy(text + used, metal[i], n); used += n; }
    text[used] = '\0';
    info.format = SDL_GPU_SHADERFORMAT_MSL;
    info.entrypoint = "main0";
    info.code = (const Uint8 *)text;
    info.code_size = used;
  } else return NULL;
  shader = SDL_CreateGPUShader(device, &info);
  free(text);
  return shader;
}

static void tv_destroy(SDL_Renderer *r, SvTv *tv) {
  SDL_GPUDevice *device = r != NULL ? SDL_GetGPURendererDevice(r) : NULL;
  if (tv->signal != NULL) SDL_DestroyGPURenderState(tv->signal);
  if (tv->tube != NULL) SDL_DestroyGPURenderState(tv->tube);
  if (device != NULL && tv->signal_shader != NULL) SDL_ReleaseGPUShader(device, tv->signal_shader);
  if (device != NULL && tv->tube_shader != NULL) SDL_ReleaseGPUShader(device, tv->tube_shader);
  memset(tv, 0, sizeof *tv);
}

/* 1 = the renderer can draw it (made once). */
static int tv_make(SDL_Renderer *r, SvTv *tv) {
  SDL_GPUDevice *device;
  SDL_GPURenderStateCreateInfo info;
  if (tv->signal != NULL) return 1;
  device = SDL_GetGPURendererDevice(r);
  if (device == NULL) return 0;
  tv->signal_shader = tv_shader(device, sv_tv_signal_spv, sizeof sv_tv_signal_spv, sv_tv_signal_msl);
  tv->tube_shader = tv_shader(device, sv_tv_tube_spv, sizeof sv_tv_tube_spv, sv_tv_tube_msl);
  if (tv->signal_shader != NULL && tv->tube_shader != NULL) {
    SDL_zero(info);
    info.fragment_shader = tv->signal_shader;
    tv->signal = SDL_CreateGPURenderState(r, &info);
    info.fragment_shader = tv->tube_shader;
    tv->tube = SDL_CreateGPURenderState(r, &info);
  }
  if (tv->signal != NULL && tv->tube != NULL) return 1;
  SDL_Log("viewer: no CRT television: %s", SDL_GetError());
  tv_destroy(r, tv);
  return 0;
}

/* The part `src` (NULL = all) of `tex`, `cols` console pixels wide and `rows` lines high, as signal into `*out`, a target `width` pixels wide with one row a line. */
static int tv_draw_signal(SDL_Renderer *r, const SvTv *tv, SDL_Texture *tex, const SDL_FRect *src, int cols, int rows, int width, int sharpness, SDL_Texture **out) {
  float place[8] = {0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};   /* struct Signal of signal.frag */
  bool ok;
  if (*out != NULL && ((*out)->w != width || (*out)->h != rows)) { SDL_DestroyTexture(*out); *out = NULL; }
  if (*out == NULL) *out = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, width, rows);
  if (*out == NULL) return 0;
  if (src != NULL) { place[0] = src->x / (float)tex->w; place[1] = src->y / (float)tex->h; place[2] = src->w / (float)tex->w; place[3] = src->h / (float)tex->h; }
  place[4] = (float)cols; place[5] = (float)rows; place[6] = (float)sharpness / 100.0f;
  SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);   /* read at the middle of a console pixel: that pixel, or the middle of a finer drawing's */
  SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
  ok = SDL_SetGPURenderStateFragmentUniforms(tv->signal, 0, place, (Uint32)sizeof place) && SDL_SetRenderTarget(r, *out) && SDL_SetGPURenderState(r, tv->signal) && SDL_RenderTexture(r, tex, src, NULL);
  SDL_SetGPURenderState(r, NULL);
  SDL_SetRenderTarget(r, NULL);
  return ok;
}

/* The signal on the tube, into `d` of the window. */
static int tv_draw_tube(SDL_Renderer *r, const SvTv *tv, SDL_Texture *signal, SDL_FRect d, const SvVideoSettings *v) {
  float look[8] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};   /* struct Tube of tube.frag */
  const float stripe = floorf(d.h / 1080.0f + 0.5f);
  bool ok;
  look[0] = d.w; look[1] = d.h; look[2] = (float)signal->h;
  look[3] = stripe > 1.0f ? stripe : 1.0f;
  look[4] = (float)v->tv_scanlines / 100.0f; look[5] = (float)v->tv_mask / 100.0f; look[6] = (float)v->tv_curvature / 100.0f;
  SDL_SetTextureScaleMode(signal, SDL_SCALEMODE_LINEAR);
  SDL_SetTextureBlendMode(signal, SDL_BLENDMODE_NONE);
  ok = SDL_SetGPURenderStateFragmentUniforms(tv->tube, 0, look, (Uint32)sizeof look) && SDL_SetGPURenderState(r, tv->tube) && SDL_RenderTexture(r, signal, NULL, &d);
  SDL_SetGPURenderState(r, NULL);
  return ok;
}
#endif
#endif
