/* ADR 0415: the hardware canvas. One picture is: what changed goes to the graphics processor, the sun's two shadow maps, the scene mirrored in the plane of wet roads and water, the scene itself with its sky and what is
 * transparent, the glow of what is brighter than paper, the finished colours at the window's size, and the flat elements over it. */
#include "sv_canvas.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sv_canvas_shaders.h"
#include "sv_font.h"

#define LEVELS 6                /* of the glow */
#define LIT 16                  /* lamps */
#define SIDE_MAX 8192           /* of a drawn image */
#define HDR SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT
#define PLAIN SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
#define DEPTH SDL_GPU_TEXTUREFORMAT_D32_FLOAT
#define PI 3.14159265358979f

typedef struct Vec { float x, y, z; } Vec;
typedef struct Mat { float m[16]; } Mat;   /* columns */

typedef struct Scene {   /* SCENE of common.glsl */
  Mat view_projection, shadow[2];
  float eye[4], sun[4], sun_color[4], top[4], horizon[4], ground[4], right[4], up[4], forward[4], shade[4], screen[4], turn[4], lamp_place[LIT][4], lamp_color[LIT][4], lamp_way[LIT][4];
} Scene;

typedef struct Buffer { SDL_GPUBuffer *buffer; uint32_t size; } Buffer;
typedef struct Held { Buffer vertices, indices; uint64_t made, indices_made; uint32_t revision, index_count; float phase; } Held;   /* phase: of the vertices held; 1 = the newest */
typedef struct Image { SDL_GPUTexture *texture; uint64_t made; uint32_t w, h; } Image;
typedef struct Run { uint32_t mesh, texture, flags, first, count; } Run;
typedef struct Runs { Run *run; uint32_t count, room; } Runs;
typedef struct Letter { float place[4], uv[4], tint[4], shape[4]; } Letter;
typedef struct Later { uint32_t offset, size; SDL_GPUBuffer *buffer; } Later;
enum { SOLID, CLEAR, LIGHT, MIXES };                       /* how a draw mixes */
enum { PICTURE, MIRRORED, PLACES };                        /* where it goes */
enum { NEAR, WIDE, BOUNCE, MAIN, PASSES };                 /* lists of runs */

struct SvCanvas {
  SDL_GPUDevice *device;
  const char *error;
  const SvCanvasStore *store;
  SDL_GPUGraphicsPipeline *mesh[PLACES][MIXES][2][2], *shadow[2], *sky[PLACES][2], *down, *up, *final, *flat;   /* mesh, sky: [multisampled]; mesh: [double sided]; shadow: [with holes] */
  SDL_GPUSampler *smooth, *square, *edge, *edge_square, *compare;
  SDL_GPUTexture *color, *many, *depth, *bounce, *bounce_depth, *map, *glow[LEVELS], *done;
  int color_w, color_h, bounce_w, bounce_h, map_side, glow_levels, done_w, done_h, multisampled;
  Image white, font, game, texture[SEGA_MOD_CANVAS_TEXTURES + 1U];
  Held held[SEGA_MOD_CANVAS_MESHES + 1U];
  Buffer instances, letters;
  SDL_GPUTransferBuffer *way; uint32_t way_size;
  uint8_t *staged; uint32_t staged_size, staged_room;      /* everything for buffers, one transfer */
  Later *later; uint32_t later_count, later_room;
  SegaModCanvasInstance *moved; uint32_t moved_room;       /* the scene's instances at the phase */
  SegaModCanvasInstance *chosen; uint32_t chosen_count, chosen_room;
  Runs runs[PASSES], over;
  uint32_t *known; uint32_t known_size;                    /* id -> instance of the scene before, open addressing, +1 */
  uint64_t known_for; uint32_t known_choice;
  unsigned triangles, calls;
};

/* ---- arithmetic ---- */
static Vec vec(const float *p) { const Vec v = {p[0], p[1], p[2]}; return v; }
static Vec add(Vec a, Vec b, float s) { a.x += b.x * s; a.y += b.y * s; a.z += b.z * s; return a; }
static float dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static Vec cross(Vec a, Vec b) { const Vec v = {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; return v; }
static Vec unit(Vec a) { const float n = sqrtf(dot(a, a)); return n > 1e-12f ? add((Vec){0, 0, 0}, a, 1.0f / n) : (Vec){0, 1, 0}; }
static void put(float *to, Vec v, float w) { to[0] = v.x; to[1] = v.y; to[2] = v.z; to[3] = w; }
static float mix(float a, float b, float t) { return a + (b - a) * t; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static Mat rows(const float r[4][4]) { Mat m; int i, j; for (i = 0; i < 4; ++i) for (j = 0; j < 4; ++j) m.m[j * 4 + i] = r[i][j]; return m; }
/* What was given as on the screen, as light; the part above 1 is strength. */
static void light(float *to, const float *color, float w) {
  const float most = fmaxf(fmaxf(color[0], color[1]), fmaxf(color[2], 1.0f));
  int k;
  for (k = 0; k < 3; ++k) to[k] = powf(fmaxf(color[k], 0.0f) / most, 2.2f) * most;
  to[3] = w;
}

/* ---- the graphics processor's things ---- */
static SDL_GPUShader *shader(SvCanvas *c, const uint32_t *spirv, size_t bytes, const char *const *metal, int fragment, unsigned images, unsigned uniforms) {
  SDL_GPUShaderCreateInfo info;
  SDL_GPUShader *made;
  char *text = NULL;
  memset(&info, 0, sizeof info);
  if ((SDL_GetGPUShaderFormats(c->device) & SDL_GPU_SHADERFORMAT_SPIRV) != 0) {
    info.code = (const Uint8 *)spirv; info.code_size = bytes; info.format = SDL_GPU_SHADERFORMAT_SPIRV; info.entrypoint = "main";
  } else {
    size_t size = 1U, at = 0U;
    const char *const *line;
    for (line = metal; *line != NULL; ++line) size += strlen(*line);
    text = (char *)malloc(size);
    if (text == NULL) return NULL;
    for (line = metal; *line != NULL; ++line) { const size_t n = strlen(*line); memcpy(text + at, *line, n); at += n; }
    text[at] = '\0';
    info.code = (const Uint8 *)text; info.code_size = at; info.format = SDL_GPU_SHADERFORMAT_MSL; info.entrypoint = "main0";
  }
  info.stage = fragment ? SDL_GPU_SHADERSTAGE_FRAGMENT : SDL_GPU_SHADERSTAGE_VERTEX;
  info.num_samplers = images;
  info.num_uniform_buffers = uniforms;
  made = SDL_CreateGPUShader(c->device, &info);
  free(text);
  return made;
}
#define SHADER(name, fragment, images, uniforms) shader(c, sv_##name##_spv, sizeof sv_##name##_spv, sv_##name##_msl, fragment, images, uniforms)

static SDL_GPUSampler *sampler(SvCanvas *c, int linear, int repeat, int compare) {
  SDL_GPUSamplerCreateInfo info;
  memset(&info, 0, sizeof info);
  info.min_filter = SDL_GPU_FILTER_LINEAR;
  info.mag_filter = linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
  info.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
  info.address_mode_u = info.address_mode_v = info.address_mode_w = repeat ? SDL_GPU_SAMPLERADDRESSMODE_REPEAT : SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
  info.max_lod = 16.0f;
  if (repeat) { info.enable_anisotropy = true; info.max_anisotropy = 8.0f; }
  if (compare) { info.enable_compare = true; info.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL; }
  return SDL_CreateGPUSampler(c->device, &info);
}

static void mixing(SDL_GPUColorTargetDescription *t, int how) {
  if (how == SOLID) return;
  t->blend_state.enable_blend = true;
  t->blend_state.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
  t->blend_state.dst_color_blendfactor = how == LIGHT ? SDL_GPU_BLENDFACTOR_ONE : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
  t->blend_state.color_blend_op = t->blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
  t->blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
  t->blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
}

static int build(SvCanvas *c) {
  static const SDL_GPUVertexBufferDescription streams[2] = {{0, sizeof(SegaModCanvasVertex), SDL_GPU_VERTEXINPUTRATE_VERTEX, 0}, {1, sizeof(SegaModCanvasInstance), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0}};
  static const SDL_GPUVertexAttribute parts[9] = {{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 0}, {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, 12}, {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 24},
    {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM, 32}, {4, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0}, {5, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16}, {6, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 32},
    {7, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 48}, {8, 1, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 64}};
  static const SDL_GPUVertexBufferDescription letter = {0, sizeof(Letter), SDL_GPU_VERTEXINPUTRATE_INSTANCE, 0};
  static const SDL_GPUVertexAttribute strokes[4] = {{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0}, {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16}, {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 32}, {3, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 48}};
  SDL_GPUShader *all[10];
  SDL_GPUShader *mesh = SHADER(mesh_vert, 0, 0, 2), *surface = SHADER(mesh_frag, 1, 3, 2), *nothing = SHADER(shadow_frag, 1, 0, 0), *holes = SHADER(cutout_frag, 1, 1, 0), *full = SHADER(full_vert, 0, 0, 0),
                *air = SHADER(sky_frag, 1, 0, 2), *down = SHADER(down_frag, 1, 1, 1), *up = SHADER(up_frag, 1, 1, 1), *last = SHADER(final_frag, 1, 2, 1), *corner = SHADER(flat_vert, 0, 0, 0), *plain = SHADER(flat_frag, 1, 1, 0);
  int ok, place, how, sides, many, i;
  all[0] = mesh; all[1] = surface; all[2] = nothing; all[3] = holes; all[4] = full; all[5] = air; all[6] = down; all[7] = up; all[8] = last; all[9] = corner;
  ok = plain != NULL;
  for (i = 0; i < 10; ++i) ok = ok && all[i] != NULL;
  if (ok) {
    SDL_GPUGraphicsPipelineCreateInfo info;
    SDL_GPUColorTargetDescription target;
    for (place = 0; place < PLACES; ++place)
      for (many = 0; many < 2; ++many) {
        if (place == MIRRORED && many) continue;
        memset(&info, 0, sizeof info);
        info.target_info.color_target_descriptions = &target;
        info.target_info.num_color_targets = 1;
        info.target_info.has_depth_stencil_target = true;
        info.target_info.depth_stencil_format = DEPTH;
        info.multisample_state.sample_count = many ? SDL_GPU_SAMPLECOUNT_4 : SDL_GPU_SAMPLECOUNT_1;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS_OR_EQUAL;
        info.rasterizer_state.enable_depth_clip = true;
        memset(&target, 0, sizeof target);
        target.format = HDR;
        info.vertex_shader = full; info.fragment_shader = air;
        ok = ok && (c->sky[place][many] = SDL_CreateGPUGraphicsPipeline(c->device, &info)) != NULL;
        info.vertex_shader = mesh; info.fragment_shader = surface;
        info.vertex_input_state.vertex_buffer_descriptions = streams; info.vertex_input_state.num_vertex_buffers = 2;
        info.vertex_input_state.vertex_attributes = parts; info.vertex_input_state.num_vertex_attributes = 9;
        for (how = 0; how < MIXES; ++how)
          for (sides = 0; sides < 2; ++sides) {
            memset(&target, 0, sizeof target);
            target.format = HDR;
            mixing(&target, how);
            info.depth_stencil_state.enable_depth_write = how == SOLID;
            info.rasterizer_state.cull_mode = sides ? SDL_GPU_CULLMODE_NONE : place == MIRRORED ? SDL_GPU_CULLMODE_FRONT : SDL_GPU_CULLMODE_BACK;
            ok = ok && (c->mesh[place][how][many][sides] = SDL_CreateGPUGraphicsPipeline(c->device, &info)) != NULL;
          }
      }
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.target_info.num_color_targets = 0;
    info.depth_stencil_state.enable_depth_write = true;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.rasterizer_state.enable_depth_bias = true;
    info.rasterizer_state.depth_bias_slope_factor = 1.5f;
    for (i = 0; i < 2; ++i) { info.fragment_shader = i ? holes : nothing; ok = ok && (c->shadow[i] = SDL_CreateGPUGraphicsPipeline(c->device, &info)) != NULL; }
    memset(&info, 0, sizeof info);
    info.target_info.color_target_descriptions = &target;
    info.target_info.num_color_targets = 1;
    info.vertex_shader = full;
    memset(&target, 0, sizeof target);
    target.format = HDR;
    info.fragment_shader = down; ok = ok && (c->down = SDL_CreateGPUGraphicsPipeline(c->device, &info)) != NULL;
    target.blend_state.enable_blend = true;
    target.blend_state.src_color_blendfactor = target.blend_state.dst_color_blendfactor = target.blend_state.src_alpha_blendfactor = target.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    target.blend_state.color_blend_op = target.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    info.fragment_shader = up; ok = ok && (c->up = SDL_CreateGPUGraphicsPipeline(c->device, &info)) != NULL;
    memset(&target, 0, sizeof target);
    target.format = PLAIN;
    info.fragment_shader = last; ok = ok && (c->final = SDL_CreateGPUGraphicsPipeline(c->device, &info)) != NULL;
    mixing(&target, CLEAR);
    info.vertex_shader = corner; info.fragment_shader = plain;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
    info.vertex_input_state.vertex_buffer_descriptions = &letter; info.vertex_input_state.num_vertex_buffers = 1;
    info.vertex_input_state.vertex_attributes = strokes; info.vertex_input_state.num_vertex_attributes = 4;
    ok = ok && (c->flat = SDL_CreateGPUGraphicsPipeline(c->device, &info)) != NULL;
  }
  for (i = 0; i < 10; ++i) if (all[i] != NULL) SDL_ReleaseGPUShader(c->device, all[i]);
  if (plain != NULL) SDL_ReleaseGPUShader(c->device, plain);
  c->smooth = sampler(c, 1, 1, 0); c->square = sampler(c, 0, 1, 0); c->edge = sampler(c, 1, 0, 0); c->edge_square = sampler(c, 0, 0, 0); c->compare = sampler(c, 1, 0, 1);
  return ok && c->smooth != NULL && c->square != NULL && c->edge != NULL && c->edge_square != NULL && c->compare != NULL;
}

static SDL_GPUTexture *texture(SvCanvas *c, SDL_GPUTextureFormat format, SDL_GPUTextureUsageFlags usage, int w, int h, int many, int levels) {
  SDL_GPUTextureCreateInfo info;
  memset(&info, 0, sizeof info);
  info.type = SDL_GPU_TEXTURETYPE_2D;
  info.format = format; info.usage = usage;
  info.width = (Uint32)w; info.height = (Uint32)h; info.layer_count_or_depth = 1; info.num_levels = (Uint32)levels;
  info.sample_count = many ? SDL_GPU_SAMPLECOUNT_4 : SDL_GPU_SAMPLECOUNT_1;
  return SDL_CreateGPUTexture(c->device, &info);
}
static void drop(SvCanvas *c, SDL_GPUTexture **t) { if (*t != NULL) SDL_ReleaseGPUTexture(c->device, *t); *t = NULL; }

/* Room for `count` things of `size` bytes; the array keeps what it held. */
static int room(void **array, uint32_t *have, uint32_t count, size_t size) {
  uint32_t want = *have != 0U ? *have : 256U;
  void *grown;
  if (count <= *have) return 1;
  while (want < count) want *= 2U;
  grown = realloc(*array, (size_t)want * size);
  if (grown == NULL) return 0;
  *array = grown; *have = want;
  return 1;
}

/* Notes `bytes` for a buffer, to go there with the picture's one transfer. The buffer grows; it is replaced whole, so a picture still being drawn keeps the old content. */
static void *stage(SvCanvas *c, Buffer *to, size_t bytes, SDL_GPUBufferUsageFlags usage) {
  uint8_t *at;
  if (bytes == 0U || bytes > 0x7FFFFFFFU - c->staged_size) return NULL;
  if (to->size < bytes) {
    SDL_GPUBufferCreateInfo info;
    memset(&info, 0, sizeof info);
    info.usage = usage; info.size = (Uint32)bytes + (Uint32)bytes / 4U;
    if (to->buffer != NULL) SDL_ReleaseGPUBuffer(c->device, to->buffer);
    to->buffer = SDL_CreateGPUBuffer(c->device, &info);
    to->size = to->buffer != NULL ? info.size : 0U;
    if (to->buffer == NULL) return NULL;
  }
  if (!room((void **)&c->staged, &c->staged_room, c->staged_size + (uint32_t)bytes, 1U) || !room((void **)&c->later, &c->later_room, c->later_count + 1U, sizeof *c->later)) return NULL;
  at = c->staged + c->staged_size;
  c->later[c->later_count++] = (Later){c->staged_size, (uint32_t)bytes, to->buffer};
  c->staged_size += (uint32_t)bytes;
  return at;
}

static int send(SvCanvas *c, SDL_GPUCopyPass *pass) {
  uint32_t i;
  void *map;
  if (c->staged_size == 0U) return 1;
  if (c->way_size < c->staged_size) {
    SDL_GPUTransferBufferCreateInfo info;
    memset(&info, 0, sizeof info);
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD; info.size = c->staged_size + c->staged_size / 4U;
    if (c->way != NULL) SDL_ReleaseGPUTransferBuffer(c->device, c->way);
    c->way = SDL_CreateGPUTransferBuffer(c->device, &info);
    c->way_size = c->way != NULL ? info.size : 0U;
    if (c->way == NULL) return 0;
  }
  map = SDL_MapGPUTransferBuffer(c->device, c->way, true);
  if (map == NULL) return 0;
  memcpy(map, c->staged, c->staged_size);
  SDL_UnmapGPUTransferBuffer(c->device, c->way);
  for (i = 0; i < c->later_count; ++i) {
    const SDL_GPUTransferBufferLocation from = {c->way, c->later[i].offset};
    const SDL_GPUBufferRegion to = {c->later[i].buffer, 0, c->later[i].size};
    SDL_UploadToGPUBuffer(pass, &from, &to, true);
  }
  return 1;
}

/* An image of the mod's (or the font, the white dot, the game's picture), with its smaller sizes when `levels`. Called outside a pass. */
static int image(SvCanvas *c, SDL_GPUCommandBuffer *commands, Image *to, const uint8_t *pixels, int three, uint32_t w, uint32_t h, int levels) {
  SDL_GPUTransferBufferCreateInfo info;
  SDL_GPUTransferBuffer *way;
  uint8_t *map;
  int count = 1;
  if (levels) { uint32_t side = w > h ? w : h; while (side > 1U) { side /= 2U; ++count; } }
  if (to->texture == NULL || to->w != w || to->h != h) {
    drop(c, &to->texture);
    to->texture = texture(c, PLAIN, SDL_GPU_TEXTUREUSAGE_SAMPLER | (count > 1 ? SDL_GPU_TEXTUREUSAGE_COLOR_TARGET : 0U), (int)w, (int)h, 0, count);
    to->w = w; to->h = h;
    if (to->texture == NULL) return 0;
  }
  memset(&info, 0, sizeof info);
  info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD; info.size = w * h * 4U;
  way = SDL_CreateGPUTransferBuffer(c->device, &info);
  if (way == NULL) return 0;
  map = (uint8_t *)SDL_MapGPUTransferBuffer(c->device, way, false);
  if (map != NULL) {
    SDL_GPUCopyPass *pass;
    SDL_GPUTextureTransferInfo from;
    SDL_GPUTextureRegion region;
    if (three) { size_t i; for (i = 0; i < (size_t)w * h; ++i) { memcpy(map + i * 4U, pixels + i * 3U, 3U); map[i * 4U + 3U] = 255U; } }
    else memcpy(map, pixels, (size_t)w * h * 4U);
    SDL_UnmapGPUTransferBuffer(c->device, way);
    memset(&from, 0, sizeof from); memset(&region, 0, sizeof region);
    from.transfer_buffer = way;
    region.texture = to->texture; region.w = w; region.h = h; region.d = 1;
    pass = SDL_BeginGPUCopyPass(commands);
    SDL_UploadToGPUTexture(pass, &from, &region, true);
    SDL_EndGPUCopyPass(pass);
    if (count > 1) SDL_GenerateMipmapsForGPUTexture(commands, to->texture);
  }
  SDL_ReleaseGPUTransferBuffer(c->device, way);
  return map != NULL;
}

SvCanvas *sv_canvas_open(SDL_GPUDevice *device) {
  SvCanvas *c = device != NULL ? (SvCanvas *)calloc(1, sizeof *c) : NULL;
  if (c == NULL) return NULL;
  c->device = device;
  if (!build(c)) { SDL_Log("canvas: %s", SDL_GetError()); sv_canvas_close(c); return NULL; }
  return c;
}

static void forget(SvCanvas *c) {   /* what belongs to one store */
  uint32_t i;
  for (i = 0; i <= SEGA_MOD_CANVAS_MESHES; ++i) {
    if (c->held[i].vertices.buffer != NULL) SDL_ReleaseGPUBuffer(c->device, c->held[i].vertices.buffer);
    if (c->held[i].indices.buffer != NULL) SDL_ReleaseGPUBuffer(c->device, c->held[i].indices.buffer);
  }
  for (i = 0; i <= SEGA_MOD_CANVAS_TEXTURES; ++i) drop(c, &c->texture[i].texture);
  memset(c->held, 0, sizeof c->held);
  memset(c->texture, 0, sizeof c->texture);
  c->known_for = 0U;
}

void sv_canvas_close(SvCanvas *c) {
  SDL_GPUGraphicsPipeline **pipes;
  size_t i;
  if (c == NULL) return;
  forget(c);
  pipes = &c->mesh[0][0][0][0];
  for (i = 0; i < sizeof c->mesh / sizeof *pipes; ++i) if (pipes[i] != NULL) SDL_ReleaseGPUGraphicsPipeline(c->device, pipes[i]);
  pipes = &c->sky[0][0];
  for (i = 0; i < sizeof c->sky / sizeof *pipes; ++i) if (pipes[i] != NULL) SDL_ReleaseGPUGraphicsPipeline(c->device, pipes[i]);
  {
    SDL_GPUGraphicsPipeline *rest[6] = {c->shadow[0], c->shadow[1], c->down, c->up, c->final, c->flat};
    SDL_GPUSampler *samplers[5] = {c->smooth, c->square, c->edge, c->edge_square, c->compare};
    for (i = 0; i < 6; ++i) if (rest[i] != NULL) SDL_ReleaseGPUGraphicsPipeline(c->device, rest[i]);
    for (i = 0; i < 5; ++i) if (samplers[i] != NULL) SDL_ReleaseGPUSampler(c->device, samplers[i]);
  }
  drop(c, &c->color); drop(c, &c->many); drop(c, &c->depth); drop(c, &c->bounce); drop(c, &c->bounce_depth); drop(c, &c->map); drop(c, &c->done);
  drop(c, &c->white.texture); drop(c, &c->font.texture); drop(c, &c->game.texture);
  for (i = 0; i < LEVELS; ++i) drop(c, &c->glow[i]);
  if (c->instances.buffer != NULL) SDL_ReleaseGPUBuffer(c->device, c->instances.buffer);
  if (c->letters.buffer != NULL) SDL_ReleaseGPUBuffer(c->device, c->letters.buffer);
  if (c->way != NULL) SDL_ReleaseGPUTransferBuffer(c->device, c->way);
  for (i = 0; i < PASSES; ++i) free(c->runs[i].run);
  free(c->over.run); free(c->staged); free(c->later); free(c->moved); free(c->chosen); free(c->known);
  free(c);
}
const char *sv_canvas_error(const SvCanvas *c) { return c != NULL && c->error != NULL ? c->error : ""; }
void sv_canvas_cost(const SvCanvas *c, unsigned *triangles, unsigned *calls) { *triangles = c != NULL ? c->triangles : 0U; *calls = c != NULL ? c->calls : 0U; }

/* ---- which parts of the description ---- */
int sv_canvas_applies(SvCanvasWhen when, const SvCanvasLook *look) {
  uint32_t i;
  if (when.choices[0] != 0U && ((unsigned)when.choices[0] >> look->detail & 1U) == 0U) return 0;
  for (i = 1U; i <= SEGA_MOD_CANVAS_OPTIONS; ++i) if (when.choices[i] != 0U && ((unsigned)when.choices[i] >> look->choice[i] & 1U) == 0U) return 0;
  return 1;
}
static const SegaModCanvasCamera *camera_of(const SvCanvasScene *s, const SvCanvasLook *look) {
  uint32_t i;
  for (i = s->view_count; i > 0U; --i) if (sv_canvas_applies(s->views[i - 1U].when, look)) return &s->views[i - 1U].camera;
  return NULL;
}
static const SegaModCanvasEnvironment *environment_of(const SvCanvasScene *s, const SvCanvasLook *look) {
  uint32_t i;
  for (i = s->surroundings_count; i > 0U; --i) if (sv_canvas_applies(s->surroundings[i - 1U].when, look)) return &s->surroundings[i - 1U].environment;
  return NULL;
}
int sv_canvas_has_camera(const SvCanvasStore *store, const SvCanvasLook *look) { return store != NULL && store->visible && camera_of(&store->scene, look) != NULL && environment_of(&store->scene, look) != NULL; }

static uint32_t choices(const SvCanvasLook *look) {
  uint32_t key = (uint32_t)look->detail + 1U, i;
  for (i = 1; i <= SEGA_MOD_CANVAS_OPTIONS; ++i) key = key * 9U + (uint32_t)look->choice[i];
  return key;
}
static uint32_t slot_of(uint32_t id, uint32_t size) { return (id * 2654435761U) >> 7 & (size - 1U); }

/* The scene's instances where they are at the phase. An id finds the same thing in the scene before; without one it stands where the newest scene has it. */
static int move(SvCanvas *c, const SvCanvasStore *store, const SvCanvasLook *look, int glide) {
  const SvCanvasScene *now = &store->scene, *old = &store->before;
  uint32_t i, k;
  if (!room((void **)&c->moved, &c->moved_room, now->instance_count + 1U, sizeof *c->moved)) return 0;
  if (now->instance_count > 0U) memcpy(c->moved, now->instances, (size_t)now->instance_count * sizeof *c->moved);
  if (!glide || old->instance_count == 0U) return 1;
  if (c->known_for != now->serial || c->known_choice != choices(look)) {
    uint32_t size = 1024U, d;
    while (size < old->instance_count * 2U) size *= 2U;
    if (size > c->known_size) { uint32_t *grown = (uint32_t *)realloc(c->known, (size_t)size * sizeof *grown); if (grown == NULL) return 1; c->known = grown; c->known_size = size; }
    memset(c->known, 0, (size_t)c->known_size * sizeof *c->known);
    for (d = 0; d < old->draw_count; ++d) {
      const SvCanvasDraw *draw = &old->draws[d];
      if (!sv_canvas_applies(draw->when, look)) continue;
      for (i = draw->first; i < draw->first + draw->count; ++i) {
        const uint32_t id = old->instances[i].id;
        uint32_t at = slot_of(id, c->known_size);
        if (id == 0U) continue;
        while (c->known[at] != 0U && old->instances[c->known[at] - 1U].id != id) at = (at + 1U) & (c->known_size - 1U);
        c->known[at] = i + 1U;
      }
    }
    c->known_for = now->serial; c->known_choice = choices(look);
  }
  for (i = 0; i < now->instance_count; ++i) {
    SegaModCanvasInstance *to = &c->moved[i];
    uint32_t at = slot_of(to->id, c->known_size);
    const SegaModCanvasInstance *from;
    if (to->id == 0U) continue;
    while (c->known[at] != 0U && old->instances[c->known[at] - 1U].id != to->id) at = (at + 1U) & (c->known_size - 1U);
    if (c->known[at] == 0U) continue;
    from = &old->instances[c->known[at] - 1U];
    for (k = 0; k < 12U; ++k) to->transform[k] = mix(from->transform[k], to->transform[k], look->phase);
    for (k = 0; k < 4U; ++k) to->color[k] = mix(from->color[k], to->color[k], look->phase);
    to->glow = mix(from->glow, to->glow, look->phase);
    to->gloss = mix(from->gloss, to->gloss, look->phase);
  }
  return 1;
}

/* ---- what each pass draws ---- */
static void planes(const Mat *m, float p[6][4]) {
  int i, k;
  for (i = 0; i < 6; ++i) {
    float n;
    for (k = 0; k < 4; ++k) {
      const float w = m->m[k * 4 + 3], v = m->m[k * 4 + i / 2];
      p[i][k] = i == 4 ? v : (i & 1) != 0 ? w - v : w + v;   /* z runs from 0 */
    }
    n = sqrtf(p[i][0] * p[i][0] + p[i][1] * p[i][1] + p[i][2] * p[i][2]);
    if (n > 0.0f) for (k = 0; k < 4; ++k) p[i][k] /= n;
  }
}

static int gather(SvCanvas *c, const SvCanvasStore *store, const SvCanvasLook *look, int pass, const Mat *view, float mirror) {
  const SvCanvasScene *s = &store->scene;
  Runs *list = &c->runs[pass];
  float side[6][4];
  uint32_t d;
  int turn, k;
  planes(view, side);
  list->count = 0U;
  for (turn = 0; turn < 2; ++turn)   /* what is transparent comes after everything else */
    for (d = 0; d < s->draw_count; ++d) {
      const SvCanvasDraw *draw = &s->draws[d];
      const SvCanvasMesh *mesh = &store->mesh[draw->mesh];
      const int clear = (draw->flags & (SEGA_MOD_CANVAS_BLEND | SEGA_MOD_CANVAS_ADD)) != 0U;
      const uint32_t first = c->chosen_count;
      uint32_t i;
      if (clear != turn || !sv_canvas_applies(draw->when, look) || c->held[draw->mesh].indices.buffer == NULL) continue;
      if (pass <= WIDE && (clear || (draw->flags & (SEGA_MOD_CANVAS_NO_SHADOW | SEGA_MOD_CANVAS_SKY)) != 0U)) continue;
      if (pass == BOUNCE && (draw->flags & SEGA_MOD_CANVAS_MIRROR) != 0U) continue;
      if (!room((void **)&c->chosen, &c->chosen_room, first + draw->count, sizeof *c->chosen)) return 0;
      for (i = draw->first; i < draw->first + draw->count; ++i) {
        const SegaModCanvasInstance *in = &c->moved[i];
        const float *t = in->transform;
        const Vec m = vec(mesh->center);
        const Vec at = {t[0] * m.x + t[1] * m.y + t[2] * m.z + t[3], t[4] * m.x + t[5] * m.y + t[6] * m.z + t[7], t[8] * m.x + t[9] * m.y + t[10] * m.z + t[11]};
        const float sx = t[0] * t[0] + t[4] * t[4] + t[8] * t[8], sy = t[1] * t[1] + t[5] * t[5] + t[9] * t[9], sz = t[2] * t[2] + t[6] * t[6] + t[10] * t[10];
        const float reach = mesh->radius * sqrtf(fmaxf(sx, fmaxf(sy, sz))) + ((draw->flags & SEGA_MOD_CANVAS_BILLBOARD) != 0U ? sqrtf(dot(m, m) * fmaxf(sx, sy)) * 2.0f : 0.0f);
        const int above = (draw->flags & SEGA_MOD_CANVAS_SKY) != 0U;
        int seen = in->color[3] > 0.0f || !clear;
        for (k = 0; k < 6 && seen && !above; ++k) {
          if (pass <= WIDE && k == 4) continue;   /* what stands before the light's box still throws a shadow into it */
          seen = side[k][0] * at.x + side[k][1] * at.y + side[k][2] * at.z + side[k][3] >= -reach;
        }
        if (pass == BOUNCE && !above && at.y + reach < mirror) seen = 0;
        if (seen) c->chosen[c->chosen_count++] = *in;
      }
      if (c->chosen_count == first) continue;
      if (!room((void **)&list->run, &list->room, list->count + 1U, sizeof *list->run)) return 0;
      list->run[list->count++] = (Run){draw->mesh, draw->texture, draw->flags, first, c->chosen_count - first};
    }
  return 1;
}

static SDL_GPUTexture *image_of(const SvCanvas *c, uint32_t id) {
  const Image *i = id == SEGA_MOD_CANVAS_GAME ? &c->game : id != 0U && id <= SEGA_MOD_CANVAS_TEXTURES ? &c->texture[id] : &c->white;
  return i->texture != NULL ? i->texture : c->white.texture;
}

static void draw_runs(SvCanvas *c, SDL_GPUCommandBuffer *commands, SDL_GPURenderPass *pass, int which, int transparent) {
  const Runs *list = &c->runs[which];
  SDL_GPUGraphicsPipeline *bound = NULL;
  uint32_t i;
  for (i = 0; i < list->count; ++i) {
    const Run *run = &list->run[i];
    const Held *held = &c->held[run->mesh];
    const int how = (run->flags & SEGA_MOD_CANVAS_ADD) != 0U ? LIGHT : (run->flags & SEGA_MOD_CANVAS_BLEND) != 0U ? CLEAR : SOLID, sides = (run->flags & SEGA_MOD_CANVAS_DOUBLE_SIDED) != 0U;
    const int holes = (run->flags & SEGA_MOD_CANVAS_CUTOUT) != 0U, shadow = which <= WIDE;
    SDL_GPUGraphicsPipeline *want = shadow ? c->shadow[holes] : which == BOUNCE ? c->mesh[MIRRORED][how][0][sides] : c->mesh[PICTURE][how][c->multisampled][sides];
    const uint32_t mark[4] = {run->flags, shadow ? (uint32_t)which + 1U : 0U, 0U, 0U};
    const SDL_GPUBufferBinding streams[2] = {{held->vertices.buffer, 0}, {c->instances.buffer, 0}}, indices = {held->indices.buffer, 0};
    SDL_GPUTextureSamplerBinding images[3];
    if ((how != SOLID) != transparent) continue;
    images[0].texture = image_of(c, run->texture); images[0].sampler = (run->flags & SEGA_MOD_CANVAS_NEAREST) != 0U ? c->square : c->smooth;
    images[1].texture = c->map; images[1].sampler = c->compare;
    images[2].texture = which == MAIN && c->bounce != NULL ? c->bounce : c->white.texture; images[2].sampler = c->edge;
    if (want != bound) { SDL_BindGPUGraphicsPipeline(pass, want); bound = want; }
    SDL_BindGPUVertexBuffers(pass, 0, streams, 2);
    SDL_BindGPUIndexBuffer(pass, &indices, SDL_GPU_INDEXELEMENTSIZE_32BIT);
    SDL_PushGPUVertexUniformData(commands, 1, mark, sizeof mark);
    if (!shadow) { SDL_PushGPUFragmentUniformData(commands, 1, mark, sizeof mark); SDL_BindGPUFragmentSamplers(pass, 0, images, 3); }
    else if (holes) SDL_BindGPUFragmentSamplers(pass, 0, images, 1);
    SDL_DrawGPUIndexedPrimitives(pass, held->index_count, run->count, 0, 0, run->first);
    c->triangles += held->index_count / 3U * run->count;
    ++c->calls;
  }
}

/* ---- the targets, by what the player chose ---- */
static int targets(SvCanvas *c, const SvCanvasLook *look, int w, int h, int mirror) {
  static const int sides[4] = {16, 1024, 2048, 4096};
  const SDL_GPUTextureUsageFlags both = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
  const int side = sides[look->shadows], bw = mirror ? w / (look->reflections > 1 ? 1 : 2) : 0, bh = mirror ? h / (look->reflections > 1 ? 1 : 2) : 0;
  int i;
  if (c->done == NULL || c->done_w != look->width || c->done_h != look->height) {
    drop(c, &c->done);
    c->done = texture(c, PLAIN, both, look->width, look->height, 0, 1);
    c->done_w = look->width; c->done_h = look->height;
  }
  if (c->color == NULL || c->color_w != w || c->color_h != h || c->multisampled != look->multisample) {
    drop(c, &c->color); drop(c, &c->many); drop(c, &c->depth);
    for (i = 0; i < LEVELS; ++i) drop(c, &c->glow[i]);
    c->multisampled = look->multisample;
    c->color = texture(c, HDR, both, w, h, 0, 1);
    if (look->multisample) c->many = texture(c, HDR, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET, w, h, 1, 1);
    c->depth = texture(c, DEPTH, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, w, h, look->multisample, 1);
    c->glow_levels = 0;
    for (i = 0; i < LEVELS && (w >> (i + 1)) >= 4 && (h >> (i + 1)) >= 4; ++i) { c->glow[i] = texture(c, HDR, both, w >> (i + 1), h >> (i + 1), 0, 1); if (c->glow[i] == NULL) return 0; ++c->glow_levels; }
    c->color_w = w; c->color_h = h;
  }
  if (bw != c->bounce_w || bh != c->bounce_h) {
    drop(c, &c->bounce); drop(c, &c->bounce_depth);
    if (bw > 0 && bh > 0) { c->bounce = texture(c, HDR, both, bw, bh, 0, 1); c->bounce_depth = texture(c, DEPTH, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET, bw, bh, 0, 1); }
    c->bounce_w = bw; c->bounce_h = bh;
  }
  if (c->map == NULL || c->map_side != side) {
    drop(c, &c->map);
    c->map = texture(c, DEPTH, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER, side * 2, side, 0, 1);
    c->map_side = side;
  }
  return c->done != NULL && c->color != NULL && c->depth != NULL && c->map != NULL && (!look->multisample || c->many != NULL) && (bw <= 0 || (c->bounce != NULL && c->bounce_depth != NULL));
}

/* The sun's view of a sphere of the world, moved in whole texels so that a shadow's edge does not crawl. */
static Mat sun_view(Vec sun, Vec at, float radius, int side) {
  const Vec back = {-sun.x, -sun.y, -sun.z}, pole = {0, 1, 0}, north = {0, 0, 1};
  const Vec right = unit(cross(back, fabsf(sun.y) > 0.99f ? north : pole)), up = cross(right, back);
  const float texel = 2.0f * radius / (float)side, deep = 4.0f * radius;
  const float x = floorf(dot(right, at) / texel) * texel, y = floorf(dot(up, at) / texel) * texel, z = dot(back, at);
  const float r[4][4] = {{right.x / radius, right.y / radius, right.z / radius, -x / radius}, {up.x / radius, up.y / radius, up.z / radius, -y / radius},
                         {back.x / deep, back.y / deep, back.z / deep, 0.5f - z / deep}, {0, 0, 0, 1}};
  return rows(r);
}

static void full_pass(SvCanvas *c, SDL_GPUCommandBuffer *commands, SDL_GPUTexture *to, int keep, SDL_GPUGraphicsPipeline *pipe, SDL_GPUTexture *a, SDL_GPUTexture *b, const float *numbers, uint32_t count) {
  SDL_GPUColorTargetInfo target;
  SDL_GPUTextureSamplerBinding images[2];
  SDL_GPURenderPass *pass;
  memset(&target, 0, sizeof target);
  target.texture = to; target.load_op = keep ? SDL_GPU_LOADOP_LOAD : SDL_GPU_LOADOP_DONT_CARE; target.store_op = SDL_GPU_STOREOP_STORE;
  images[0].texture = a; images[1].texture = b; images[0].sampler = images[1].sampler = c->edge;
  pass = SDL_BeginGPURenderPass(commands, &target, 1, NULL);
  SDL_BindGPUGraphicsPipeline(pass, pipe);
  SDL_BindGPUFragmentSamplers(pass, 0, images, b != NULL ? 2 : 1);
  SDL_PushGPUFragmentUniformData(commands, 0, numbers, count * (uint32_t)sizeof *numbers);
  SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
  SDL_EndGPURenderPass(pass);
  ++c->calls;
}

static int letters(SvCanvas *c, const SvCanvasScene *s, const SvCanvasLook *look) {
  const float unit_size = (float)look->height / 224.0f, wide = (float)look->width / unit_size;
  Letter *out = NULL;
  uint32_t i, n = 0U, count = 0U;
  int k;
  c->over.count = 0U;
  if (!look->flats) return 1;
  for (i = 0; i < s->flat_count; ++i) count += (uint32_t)sv_canvas_applies(s->flats[i].when, look);
  if (count == 0U) return 1;
  out = (Letter *)(void *)stage(c, &c->letters, (size_t)count * sizeof *out, SDL_GPU_BUFFERUSAGE_VERTEX);
  if (out == NULL) return 0;
  for (i = 0; i < s->flat_count; ++i) {
    const SvCanvasFlat *f = &s->flats[i];
    const SegaModCanvasQuad *q = &f->quad;
    const uint32_t image_id = f->glyph != 0U ? 0xFFFFFFFEU : q->texture;
    float x, y, w = q->w, h = q->h;
    Letter l;
    if (!sv_canvas_applies(f->when, look)) continue;
    x = q->x + ((q->anchor & 3U) == SEGA_MOD_CANVAS_CENTER ? wide * 0.5f : (q->anchor & 3U) == SEGA_MOD_CANVAS_RIGHT ? wide : 0.0f);
    y = q->y + ((q->anchor & 12U) == SEGA_MOD_CANVAS_MIDDLE ? 112.0f : (q->anchor & 12U) == SEGA_MOD_CANVAS_BOTTOM ? 224.0f : 0.0f);
    if ((q->anchor & SEGA_MOD_CANVAS_FULL) != 0U) { x = 0.0f; y = 0.0f; w = wide; h = 224.0f; }
    l.place[0] = x / wide * 2.0f - 1.0f; l.place[1] = 1.0f - y / 112.0f; l.place[2] = (x + w) / wide * 2.0f - 1.0f; l.place[3] = 1.0f - (y + h) / 112.0f;
    for (k = 0; k < 4; ++k) { l.uv[k] = q->uv[k]; l.tint[k] = (float)q->color[k] / 255.0f; }
    l.shape[0] = fabsf(w) * unit_size; l.shape[1] = fabsf(h) * unit_size;
    l.shape[2] = clampf(q->radius * unit_size, 0.0f, 0.5f * fminf(l.shape[0], l.shape[1]));
    l.shape[3] = f->glyph != 0U ? 2.0f : q->texture != 0U ? 1.0f : 0.0f;
    memcpy(&out[n], &l, sizeof l);
    if (c->over.count == 0U || c->over.run[c->over.count - 1U].texture != image_id) {
      if (!room((void **)&c->over.run, &c->over.room, c->over.count + 1U, sizeof *c->over.run)) return 0;
      c->over.run[c->over.count++] = (Run){0U, image_id, 0U, n, 0U};
    }
    ++c->over.run[c->over.count - 1U].count;
    ++n;
  }
  return 1;
}

static int shows_game(const SvCanvasScene *s) {
  uint32_t i;
  for (i = 0; i < s->draw_count; ++i) if (s->draws[i].texture == SEGA_MOD_CANVAS_GAME) return 1;
  for (i = 0; i < s->flat_count; ++i) if (s->flats[i].glyph == 0U && s->flats[i].quad.texture == SEGA_MOD_CANVAS_GAME) return 1;
  return 0;
}

/* Meshes and textures the store has and the graphics processor does not, or not at this phase. */
static int refresh(SvCanvas *c, SDL_GPUCommandBuffer *commands, const SvCanvasStore *store, const SvCanvasLook *look, int glide) {
  uint32_t i, k;
  if (c->white.texture == NULL) { static const uint8_t dot_white[4] = {255, 255, 255, 255}; if (!image(c, commands, &c->white, dot_white, 0, 1, 1, 0)) return 0; }
  if (c->font.texture == NULL) {
    const uint32_t w = (uint32_t)sv_font_atlas_w, h = (uint32_t)sv_font_atlas_h, row = (w + 7U) / 8U;
    uint8_t *dots = (uint8_t *)malloc((size_t)w * h * 4U);
    int ok;
    if (dots == NULL) return 0;
    for (i = 0; i < w * h; ++i) memset(dots + (size_t)i * 4U, (sv_font_atlas_bits[i / w * row + (i % w >> 3)] >> (7U - (i % w & 7U)) & 1) != 0 ? 255 : 0, 4U);
    ok = image(c, commands, &c->font, dots, 0, w, h, 0);
    free(dots);
    if (!ok) return 0;
  }
  if (look->game != NULL && look->game_w > 0 && look->game_h > 0 && shows_game(&store->scene) && (c->game.texture == NULL || c->game.made != look->game_serial)) {
    if (!image(c, commands, &c->game, look->game, 1, (uint32_t)look->game_w, (uint32_t)look->game_h, 0)) return 0;
    c->game.made = look->game_serial;
  }
  for (i = 1; i <= SEGA_MOD_CANVAS_TEXTURES; ++i) {
    const SvCanvasTexture *t = &store->texture[i];
    if (t->revision == 0U || c->texture[i].made == t->made) continue;
    if (!image(c, commands, &c->texture[i], t->rgba, 0, t->width, t->height, 1)) return 0;
    c->texture[i].made = t->made;
  }
  for (i = 1; i <= SEGA_MOD_CANVAS_MESHES; ++i) {
    const SvCanvasMesh *m = &store->mesh[i];
    Held *held = &c->held[i];
    const float phase = glide && m->before != NULL && m->made == store->scene.serial ? look->phase : 1.0f;
    if (m->revision == 0U || (held->made == m->made && held->revision == m->revision && !(held->phase < phase) && !(held->phase > phase))) continue;
    {
      SegaModCanvasVertex *to = (SegaModCanvasVertex *)(void *)stage(c, &held->vertices, (size_t)m->vertex_count * sizeof *to, SDL_GPU_BUFFERUSAGE_VERTEX);
      if (to == NULL) return 0;
      if (phase >= 1.0f) memcpy(to, m->vertices, (size_t)m->vertex_count * sizeof *to);
      else for (k = 0; k < m->vertex_count; ++k) {
        SegaModCanvasVertex v = m->vertices[k];
        const SegaModCanvasVertex *b = &m->before[k];
        int j;
        for (j = 0; j < 3; ++j) { v.position[j] = mix(b->position[j], v.position[j], phase); v.normal[j] = mix(b->normal[j], v.normal[j], phase); }
        v.uv[0] = mix(b->uv[0], v.uv[0], phase); v.uv[1] = mix(b->uv[1], v.uv[1], phase);
        memcpy(&to[k], &v, sizeof v);
      }
    }
    if (held->indices_made != m->indices_made) {
      void *to = stage(c, &held->indices, (size_t)m->index_count * 4U, SDL_GPU_BUFFERUSAGE_INDEX);
      if (to == NULL) return 0;
      memcpy(to, m->indices, (size_t)m->index_count * 4U);
      held->indices_made = m->indices_made; held->index_count = m->index_count;
    }
    held->made = m->made; held->revision = m->revision; held->phase = phase;
  }
  return 1;
}

static Vec turned(Vec v, float yaw, Vec axis, float pitch) {   /* about the pole, then about `axis` */
  const Vec a = {v.x * cosf(yaw) + v.z * sinf(yaw), v.y, v.z * cosf(yaw) - v.x * sinf(yaw)};
  const float s = sinf(pitch), k = cosf(pitch);
  return add(add(add((Vec){0, 0, 0}, a, k), cross(axis, a), s), axis, dot(axis, a) * (1.0f - k));
}

SDL_GPUTexture *sv_canvas_draw(SvCanvas *c, const SvCanvasStore *store, const SvCanvasLook *look) {
  const SegaModCanvasCamera *now, *old = NULL;
  const SegaModCanvasEnvironment *env;
  SegaModCanvasCamera cam;
  SDL_GPUCommandBuffer *commands;
  SDL_GPURenderPass *pass;
  SDL_GPUColorTargetInfo target;
  SDL_GPUDepthStencilTargetInfo depth;
  Scene scene, bounced;
  Vec eye, forward, right, up, pivot, sun;
  float aspect, tall, lens[4] = {0, 0, 0, 0}, time, sky_turn;
  int w, h, i, glide, mirror = 0, ok;
  uint32_t d;
  if (c == NULL || !sv_canvas_has_camera(store, look) || look->width < 1 || look->height < 1 || look->width > SIDE_MAX || look->height > SIDE_MAX) return NULL;
  if (c->store != store) { forget(c); c->store = store; }
  now = camera_of(&store->scene, look);
  env = environment_of(&store->scene, look);
  if (store->before.serial != 0U) old = camera_of(&store->before, look);
  glide = look->phase < 1.0f && old != NULL && old->id == now->id;
  cam = *now;
  time = env->time; sky_turn = env->sky_turn;
  if (glide) {
    const SegaModCanvasEnvironment *was = environment_of(&store->before, look);
    for (i = 0; i < 3; ++i) { cam.eye[i] = mix(old->eye[i], cam.eye[i], look->phase); cam.target[i] = mix(old->target[i], cam.target[i], look->phase); cam.up[i] = mix(old->up[i], cam.up[i], look->phase); cam.pivot[i] = mix(old->pivot[i], cam.pivot[i], look->phase); }
    cam.fov_y = mix(old->fov_y, cam.fov_y, look->phase);
    if (was != NULL && fabsf(was->time - time) < 1.0f) time = mix(was->time, time, look->phase);
    if (was != NULL && fabsf(was->sky_turn - sky_turn) < 0.5f) sky_turn = mix(was->sky_turn, sky_turn, look->phase);
  }
  for (d = 0; d < store->scene.draw_count; ++d) mirror |= look->reflections > 0 && (store->scene.draws[d].flags & SEGA_MOD_CANVAS_MIRROR) != 0U && sv_canvas_applies(store->scene.draws[d].when, look);

  /* sizes */
  aspect = (float)look->width / (float)look->height;
  h = look->lines > 0 ? look->lines : look->height;
  w = look->lines > 0 ? (int)((float)h * aspect + 0.5f) : look->width;
  { const int logical_w = w < 1 ? 1 : w, logical_h = h;
    if (look->supersample && logical_w * 2 <= SIDE_MAX && logical_h * 2 <= SIDE_MAX) { w = logical_w * 2; h = logical_h * 2; } else { w = logical_w < SIDE_MAX ? logical_w : SIDE_MAX; h = logical_h < SIDE_MAX ? logical_h : SIDE_MAX; } }
  if (!targets(c, look, w, h, mirror)) { c->error = "The graphics processor has no room for this picture."; c->color_w = c->bounce_w = c->map_side = 0; return NULL; }

  /* the camera */
  eye = vec(cam.eye); pivot = vec(cam.pivot);
  forward = unit(add(vec(cam.target), eye, -1.0f));
  right = unit(cross(forward, vec(cam.up)));
  up = cross(right, forward);
  if (look->orbit) {
    const Vec way = add(eye, pivot, -1.0f), pole = {0, 1, 0};
    const float far_off = sqrtf(dot(way, way));
    Vec level = unit((Vec){way.x, 0.0f, way.z});
    const Vec turned_level = turned(level, look->yaw, pole, 0.0f);
    float rise = asinf(clampf(way.y / fmaxf(far_off, 1e-6f), -1.0f, 1.0f)) + look->pitch;
    rise = clampf(rise, 0.03f, 1.45f);
    level = add(add((Vec){0, 0, 0}, turned_level, cosf(rise)), pole, sinf(rise));
    eye = add(pivot, level, far_off * look->zoom);
    forward = unit(add(pivot, eye, -1.0f));
    right = unit(cross(forward, pole));
    up = cross(right, forward);
    eye = add(add(eye, right, look->pan[0] * far_off * look->zoom), up, look->pan[1] * far_off * look->zoom);
  }
  tall = tanf(clampf(cam.fov_y * PI / 360.0f, 0.02f, 1.45f)) * look->field;
  lens[0] = tall * aspect; lens[1] = tall;
  sun = unit(vec(env->sun_direction));
  memset(&scene, 0, sizeof scene);
  {
    const float a = cam.far_z / (cam.far_z - cam.near_z), x = 1.0f / lens[0], y = 1.0f / lens[1], ex = -dot(right, eye), ey = -dot(up, eye), ez = -dot(forward, eye);
    const float r[4][4] = {{right.x * x, right.y * x, right.z * x, ex * x}, {up.x * y, up.y * y, up.z * y, ey * y}, {forward.x * a, forward.y * a, forward.z * a, (ez - cam.near_z) * a}, {forward.x, forward.y, forward.z, ez}};
    scene.view_projection = rows(r);
  }
  put(scene.eye, eye, fmodf(time, 4096.0f)); put(scene.sun, sun, env->ambient);
  light(scene.sun_color, env->sun_color, env->sun_size > 0.0f ? cosf(clampf(env->sun_size, 0.0f, 60.0f) * PI / 180.0f) : 2.0f);
  light(scene.top, env->sky_top, clampf(env->stars, 0.0f, 1.0f)); light(scene.horizon, env->sky_horizon, clampf(env->clouds, 0.0f, 1.0f)); light(scene.ground, env->ground, env->fog_density);
  { scene.turn[0] = cosf(sky_turn); scene.turn[1] = sinf(sky_turn); }
  put(scene.right, right, env->fog_start); put(scene.up, up, env->mirror_height); put(scene.forward, forward, env->ripple);
  {
    const float radius = env->shadow_radius > 0.0f ? env->shadow_radius : 1.0f, wide = radius * 5.0f;
    const Vec ahead = unit((Vec){forward.x, 0.0f, forward.z});
    scene.shadow[0] = sun_view(sun, add(pivot, ahead, radius * 0.55f), radius, c->map_side);
    scene.shadow[1] = sun_view(sun, add(pivot, ahead, wide * 0.7f), wide, c->map_side);
    scene.shade[0] = 1.0f / (float)c->map_side;
    scene.shade[1] = look->shadows == 0 || !(env->shadow_radius > 0.0f) ? 0.0f : look->shadows == 1 ? 4.0f : look->shadows == 2 ? 8.0f : 14.0f;
    scene.shade[2] = radius;
  }
  scene.screen[0] = 1.0f / (float)w; scene.screen[1] = 1.0f / (float)h; scene.screen[2] = mirror ? 1.0f : 0.0f;
  { /* the nearest lamps */
    float distance[LIT];
    int lit = 0;
    const int same = glide && store->before.lamp_count == store->scene.lamp_count;
    for (d = 0; d < store->scene.lamp_count; ++d) {
      const SvCanvasLight *l = &store->scene.lamps[d];
      Vec at = vec(l->lamp.position), way;
      float off;
      int k, j;
      if (!sv_canvas_applies(l->when, look)) continue;
      if (same) { const Vec was = vec(store->before.lamps[d].lamp.position), step = add(at, was, -1.0f); if (dot(step, step) < l->lamp.range * l->lamp.range * 0.1f) at = add(was, step, look->phase); }
      way = add(at, eye, -1.0f);
      off = sqrtf(dot(way, way)) - l->lamp.range;
      for (k = lit; k > 0 && distance[k - 1] > off; --k) { }
      if (k >= LIT) continue;
      if (lit < LIT) ++lit;
      for (j = lit - 1; j > k; --j) { distance[j] = distance[j - 1]; memcpy(scene.lamp_place[j], scene.lamp_place[j - 1], 16U); memcpy(scene.lamp_color[j], scene.lamp_color[j - 1], 16U); memcpy(scene.lamp_way[j], scene.lamp_way[j - 1], 16U); }
      distance[k] = off;
      put(scene.lamp_place[k], at, l->lamp.range);
      light(scene.lamp_color[k], l->lamp.color, l->lamp.cone > 0.0f ? cosf(l->lamp.cone * PI / 180.0f) : -2.0f);
      put(scene.lamp_way[k], unit(vec(l->lamp.direction)), 0.0f);
    }
    scene.screen[3] = (float)lit;
  }
  bounced = scene;
  if (mirror) {   /* the same scene seen from under the mirror: every axis turned over at its height */
    const float at = env->mirror_height;
    for (i = 0; i < 4; ++i) { bounced.view_projection.m[12 + i] += bounced.view_projection.m[4 + i] * 2.0f * at; bounced.view_projection.m[4 + i] = -bounced.view_projection.m[4 + i]; }
    bounced.eye[1] = 2.0f * at - bounced.eye[1];
    bounced.right[1] = -bounced.right[1]; bounced.up[1] = -bounced.up[1]; bounced.forward[1] = -bounced.forward[1];
    bounced.shade[3] = 1.0f; bounced.screen[2] = 0.0f; bounced.screen[0] = 1.0f / (float)c->bounce_w; bounced.screen[1] = 1.0f / (float)c->bounce_h;
    if (bounced.shade[1] > 4.0f) bounced.shade[1] = 4.0f;
  }

  /* what changed */
  commands = SDL_AcquireGPUCommandBuffer(c->device);
  if (commands == NULL) return NULL;
  c->staged_size = c->later_count = c->chosen_count = 0U;
  c->triangles = c->calls = 0U;
  for (i = 0; i < PASSES; ++i) c->runs[i].count = 0U;
  ok = refresh(c, commands, store, look, glide) && move(c, store, look, glide);
  if (scene.shade[1] > 0.0f) for (i = NEAR; i <= WIDE; ++i) ok = ok && gather(c, store, look, i, &scene.shadow[i], 0.0f);
  if (mirror) ok = ok && gather(c, store, look, BOUNCE, &bounced.view_projection, env->mirror_height);
  ok = ok && gather(c, store, look, MAIN, &scene.view_projection, 0.0f);
  if (ok && c->chosen_count > 0U) {
    void *to = stage(c, &c->instances, (size_t)c->chosen_count * sizeof *c->chosen, SDL_GPU_BUFFERUSAGE_VERTEX);
    if (to != NULL) memcpy(to, c->chosen, (size_t)c->chosen_count * sizeof *c->chosen); else ok = 0;
  }
  ok = ok && letters(c, &store->scene, look);
  if (ok) { SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands); ok = send(c, copy); SDL_EndGPUCopyPass(copy); }
  if (!ok) { c->error = "Not enough graphics memory for the mod's picture."; SDL_SubmitGPUCommandBuffer(commands); forget(c); return NULL; }

  /* shadows */
  memset(&depth, 0, sizeof depth);
  depth.clear_depth = 1.0f; depth.load_op = SDL_GPU_LOADOP_CLEAR; depth.store_op = SDL_GPU_STOREOP_STORE;
  depth.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE; depth.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE; depth.cycle = true;
  depth.texture = c->map;
  pass = SDL_BeginGPURenderPass(commands, NULL, 0, &depth);
  SDL_PushGPUVertexUniformData(commands, 0, &scene, sizeof scene);
  for (i = NEAR; i <= WIDE; ++i) {
    const SDL_GPUViewport half = {(float)(i * c->map_side), 0.0f, (float)c->map_side, (float)c->map_side, 0.0f, 1.0f};
    const SDL_Rect inside = {i * c->map_side, 0, c->map_side, c->map_side};
    SDL_SetGPUViewport(pass, &half);
    SDL_SetGPUScissor(pass, &inside);
    draw_runs(c, commands, pass, i, 0);
  }
  SDL_EndGPURenderPass(pass);

  /* the mirrored scene, then the scene */
  for (i = mirror ? BOUNCE : MAIN; i <= MAIN; ++i) {
    const Scene *s = i == BOUNCE ? &bounced : &scene;
    memset(&target, 0, sizeof target);
    target.load_op = SDL_GPU_LOADOP_DONT_CARE; target.store_op = SDL_GPU_STOREOP_STORE; target.cycle = true;
    target.texture = i == BOUNCE ? c->bounce : c->color;
    if (i == MAIN && c->multisampled) { target.texture = c->many; target.resolve_texture = c->color; target.store_op = SDL_GPU_STOREOP_RESOLVE; target.cycle_resolve_texture = true; }
    depth.texture = i == BOUNCE ? c->bounce_depth : c->depth;
    depth.store_op = SDL_GPU_STOREOP_DONT_CARE;
    pass = SDL_BeginGPURenderPass(commands, &target, 1, &depth);
    SDL_PushGPUVertexUniformData(commands, 0, s, sizeof *s);
    SDL_PushGPUFragmentUniformData(commands, 0, s, sizeof *s);
    draw_runs(c, commands, pass, i, 0);
    SDL_PushGPUFragmentUniformData(commands, 1, lens, sizeof lens);
    SDL_BindGPUGraphicsPipeline(pass, c->sky[i == BOUNCE ? MIRRORED : PICTURE][i == MAIN ? c->multisampled : 0]);
    SDL_DrawGPUPrimitives(pass, 3, 1, 0, 0);
    ++c->calls;
    draw_runs(c, commands, pass, i, 1);
    SDL_EndGPURenderPass(pass);
  }

  /* the glow, down to a few pixels and back */
  {
    const float strength = clampf(env->bloom * look->glow, 0.0f, 4.0f);
    const int levels = strength > 0.0f ? c->glow_levels : 0;
    float numbers[12];
    for (i = 0; i < levels; ++i) {
      const float step[4] = {1.0f / (float)(w >> i), 1.0f / (float)(h >> i), i == 0 ? 1.0f : 0.0f, 0.0f};
      full_pass(c, commands, c->glow[i], 0, c->down, i == 0 ? c->color : c->glow[i - 1], NULL, step, 4U);
    }
    for (i = levels - 1; i > 0; --i) {
      const float step[4] = {1.0f / (float)(w >> (i + 1)), 1.0f / (float)(h >> (i + 1)), 0.85f, 0.0f};
      full_pass(c, commands, c->glow[i - 1], 1, c->up, c->glow[i], NULL, step, 4U);
    }
    memset(numbers, 0, sizeof numbers);
    numbers[0] = env->exposure; numbers[1] = levels > 0 ? strength * 0.35f : 0.0f; numbers[2] = (float)look->style;
    numbers[3] = look->supersample && h > (look->lines > 0 ? look->lines : look->height) ? 1.0f : 0.0f;
    numbers[4] = (float)w; numbers[5] = (float)h; numbers[6] = numbers[3] > 0.0f ? (float)w * 0.5f : (float)w; numbers[7] = numbers[3] > 0.0f ? (float)h * 0.5f : (float)h;
    numbers[8] = look->lines > 0 && look->lines < look->height && look->lines <= 448 ? 1.0f : 0.0f;
    full_pass(c, commands, c->done, 0, c->final, c->color, levels > 0 ? c->glow[0] : c->white.texture, numbers, 12U);
  }

  /* over it */
  if (c->over.count > 0U) {
    const SDL_GPUBufferBinding from = {c->letters.buffer, 0};
    memset(&target, 0, sizeof target);
    target.texture = c->done; target.load_op = SDL_GPU_LOADOP_LOAD; target.store_op = SDL_GPU_STOREOP_STORE;
    pass = SDL_BeginGPURenderPass(commands, &target, 1, NULL);
    SDL_BindGPUGraphicsPipeline(pass, c->flat);
    SDL_BindGPUVertexBuffers(pass, 0, &from, 1);
    for (d = 0; d < c->over.count; ++d) {
      const Run *run = &c->over.run[d];
      const SDL_GPUTextureSamplerBinding one = {run->texture == 0xFFFFFFFEU ? c->font.texture : image_of(c, run->texture), run->texture == SEGA_MOD_CANVAS_GAME ? c->edge_square : c->edge};
      SDL_BindGPUFragmentSamplers(pass, 0, &one, 1);
      SDL_DrawGPUPrimitives(pass, 4, run->count, 0, run->first);
      ++c->calls;
    }
    SDL_EndGPURenderPass(pass);
  }
  c->error = NULL;
  return SDL_SubmitGPUCommandBuffer(commands) ? c->done : NULL;
}
