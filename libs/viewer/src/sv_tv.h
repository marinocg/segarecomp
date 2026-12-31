#ifndef SEGARECOMP_VIEWER_SV_TV_H
#define SEGARECOMP_VIEWER_SV_TV_H
/* ADR 0418: the CRT television: five fragment shaders on SDL's GPU renderer. The first two find patterns of dots and stripes at the console's resolution, the third makes each line of the picture what a television made of its
 * signal; the fourth spreads its light for the glow, and the last draws those lines at the size of the window as a tube does (scanlines, phosphors, curved glass). The state, then the drawing; the second part is included
 * by sv_host.c only. */
#include <SDL3/SDL.h>

enum { TV_PATTERN, TV_PATCH, TV_SIGNAL, TV_GLOW, TV_TUBE, TV_PASSES };
typedef struct SvTv {
  SDL_GPUShader *shader[TV_PASSES];
  SDL_GPURenderState *state[TV_PASSES];   /* all or none */
  int ready;
} SvTv;
typedef struct SvTvTargets { SDL_Texture *pattern, *patch, *signal, *glow; } SvTvTargets;   /* made as needed, for one place of drawing */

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
  int i;
  for (i = 0; i < TV_PASSES; ++i) {
    if (tv->state[i] != NULL) SDL_DestroyGPURenderState(tv->state[i]);
    if (device != NULL && tv->shader[i] != NULL) SDL_ReleaseGPUShader(device, tv->shader[i]);
  }
  memset(tv, 0, sizeof *tv);
}

/* 1 = the renderer can draw it (made once). */
static int tv_make(SDL_Renderer *r, SvTv *tv) {
  static const struct { const uint32_t *spirv; size_t bytes; const char *const *metal; } code[TV_PASSES] = {
    {sv_tv_pattern_spv, sizeof sv_tv_pattern_spv, sv_tv_pattern_msl}, {sv_tv_patch_spv, sizeof sv_tv_patch_spv, sv_tv_patch_msl}, {sv_tv_signal_spv, sizeof sv_tv_signal_spv, sv_tv_signal_msl},
    {sv_tv_glow_spv, sizeof sv_tv_glow_spv, sv_tv_glow_msl}, {sv_tv_tube_spv, sizeof sv_tv_tube_spv, sv_tv_tube_msl}};
  SDL_GPUDevice *device;
  int i;
  if (tv->ready) return 1;
  device = SDL_GetGPURendererDevice(r);
  if (device == NULL) return 0;
  for (i = 0; i < TV_PASSES; ++i) {
    SDL_GPURenderStateCreateInfo info;
    if ((tv->shader[i] = tv_shader(device, code[i].spirv, code[i].bytes, code[i].metal)) == NULL) break;
    SDL_zero(info);
    info.fragment_shader = tv->shader[i];
    if ((tv->state[i] = SDL_CreateGPURenderState(r, &info)) == NULL) break;
  }
  if (i == TV_PASSES) return tv->ready = 1;
  SDL_Log("viewer: no CRT television: %s", SDL_GetError());
  tv_destroy(r, tv);
  return 0;
}

/* One pass: `src` of `tex` into `d` of `*out`, a target made `w` x `h` (NULL = the window). */
static int tv_pass(SDL_Renderer *r, const SvTv *tv, int pass, SDL_Texture *tex, const SDL_FRect *src, SDL_Texture **out, int w, int h, const SDL_FRect *d, const float *uniforms, size_t bytes) {
  bool ok;
  if (out != NULL) {
    if (*out != NULL && ((*out)->w != w || (*out)->h != h)) { SDL_DestroyTexture(*out); *out = NULL; }
    if (*out == NULL) *out = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, w, h);
    if (*out == NULL) return 0;
  }
  SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_LINEAR);   /* read at the middle of a console pixel: that pixel, or the middle of a finer drawing's */
  SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
  ok = SDL_SetGPURenderStateFragmentUniforms(tv->state[pass], 0, uniforms, (Uint32)bytes) && (out == NULL || SDL_SetRenderTarget(r, *out)) && SDL_SetGPURenderState(r, tv->state[pass]) && SDL_RenderTexture(r, tex, src, d);
  SDL_SetGPURenderState(r, NULL);
  if (out != NULL) SDL_SetRenderTarget(r, NULL);
  return ok;
}

/* The first two passes. `show` = in t->patch what they decided, in colours (255 less its alpha: 0 nothing, 1 stripes or a checkerboard, 2 dots in four, 3 a closed gap, 4 a pattern too small to be sure of), whatever `dots` is. */
static int tv_draw_patterns(SDL_Renderer *r, const SvTv *tv, SDL_Texture *tex, const SDL_FRect *src, int cols, int rows, int dots, int show, SvTvTargets *t) {
  const float w = (float)cols, h = (float)rows;
  float pattern[8] = {0.0f, 0.0f, 1.0f, 1.0f};   /* struct Pattern of pattern.frag */
  const float patch[4] = {w, h, show ? 1.0f : (float)dots / 100.0f, show ? 1.0f : 0.0f};
  if (src != NULL) { pattern[0] = src->x / (float)tex->w; pattern[1] = src->y / (float)tex->h; pattern[2] = src->w / (float)tex->w; pattern[3] = src->h / (float)tex->h; }
  pattern[4] = w; pattern[5] = h;
  return tv_pass(r, tv, TV_PATTERN, tex, src, &t->pattern, cols, rows, NULL, pattern, sizeof pattern) && tv_pass(r, tv, TV_PATCH, t->pattern, NULL, &t->patch, cols, rows, NULL, patch, sizeof patch);
}

/* The part `src` (NULL = all) of `tex`, `cols` console pixels wide and `rows` lines high, as signal into the upper half of `t->signal`, `width` pixels wide with one row a line; `tube` = the glow into the lower half.
 * Without a tube the target is the signal alone. */
static int tv_draw_signal(SDL_Renderer *r, const SvTv *tv, SDL_Texture *tex, const SDL_FRect *src, int cols, int rows, int width, int tube, const SvVideoSettings *v, SvTvTargets *t) {
  const float w = (float)cols, h = (float)rows;
  const float signal[8] = {w, h, (float)v->tv_softness / 100.0f, (float)v->tv_bleed / 100.0f, (float)v->tv_brightness / 100.0f, (float)v->tv_colour / 100.0f, (float)v->tv_warmth / 100.0f, 0.0f};
  const float glow[4] = {w, h, 0.5f, 0.0f};
  const SDL_FRect upper = {0.0f, 0.0f, (float)width, h}, lower = {0.0f, h, (float)width, h};
  bool ok;
  if (!tv_draw_patterns(r, tv, tex, src, cols, rows, v->tv_dots, 0, t) ||
      !tv_pass(r, tv, TV_SIGNAL, t->patch, NULL, &t->signal, width, tube ? rows * 2 : rows, &upper, signal, sizeof signal)) return 0;
  if (!tube || v->tv_glow <= 0) return 1;
  if (!tv_pass(r, tv, TV_GLOW, t->signal, &upper, &t->glow, cols, rows, NULL, glow, sizeof glow)) return 0;
  SDL_SetTextureScaleMode(t->glow, SDL_SCALEMODE_LINEAR);
  SDL_SetTextureBlendMode(t->glow, SDL_BLENDMODE_NONE);
  ok = SDL_SetRenderTarget(r, t->signal) && SDL_RenderTexture(r, t->glow, NULL, &lower);
  SDL_SetRenderTarget(r, NULL);
  return ok;
}

/* The signal on the tube, into `d` of the window. */
static int tv_draw_tube(SDL_Renderer *r, const SvTv *tv, SDL_Texture *signal, SDL_FRect d, const SvVideoSettings *v) {
  const float stripe = floorf(d.h / 1080.0f + 0.5f);
  const float look[12] = {d.w, d.h, (float)signal->h * 0.5f, stripe > 1.0f ? stripe : 1.0f,   /* struct Tube of tube.frag */
    (float)v->tv_scanlines / 100.0f, (float)v->tv_mask / 100.0f, (float)v->tv_curvature / 100.0f, (float)v->tv_glow / 100.0f, (float)v->tv_phosphors, 0.0f, 0.0f, 0.0f};
  return tv_pass(r, tv, TV_TUBE, signal, NULL, NULL, 0, 0, &d, look, sizeof look);
}
#endif
#endif
