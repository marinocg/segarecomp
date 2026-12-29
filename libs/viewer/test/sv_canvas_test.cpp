// ADR 0415: the canvas without any console: what the recorder accepts, keeps and refuses, and (where SDL finds a Vulkan or Metal device, a software one included) what the renderer makes of a small synthetic scene.
// usage: sv_canvas_test [folder for the pictures as PPM]
#include "sv_canvas_record.hpp"

#include <cstdlib>
#include <functional>
#include <limits>

#ifdef SV_CANVAS_TEST_GPU
extern "C" {
#include "../src/sv_canvas.h"
}
#endif

namespace cv = segarecomp::canvas;

static int failures = 0;
static void check(bool ok, const char *what) {
  if (!ok) { ++failures; std::fprintf(stderr, "FAILED: %s\n", what); }
}

static bool g_render = false, g_faulted = false;
static std::string g_cause;
static const cv::Binding binding = {[] { return g_render && !g_faulted; }, [](const char *cause) { g_faulted = true; g_cause = cause; }, [] { return !g_faulted; }, [] { return !g_faulted; }};

static void frame(const std::function<void(const SegaModCanvasApi &)> &body) {
  g_render = true;
  cv::begin();
  body(*cv::api());
  g_render = false;
  cv::finish();
}
static void fresh() { g_faulted = false; g_cause.clear(); cv::unbind(); cv::bind(binding); }

using Vertices = std::vector<SegaModCanvasVertex>;
using Indices = std::vector<std::uint32_t>;
static void box(Vertices &v, Indices &x) {
  for (int axis = 0; axis < 3; ++axis)
    for (int s = -1; s <= 1; s += 2) {
      const auto base = static_cast<std::uint32_t>(v.size());
      for (int k = 0; k < 4; ++k) {
        SegaModCanvasVertex q{};
        const int a = (axis + 1) % 3, b = (axis + 2) % 3;
        q.position[axis] = static_cast<float>(s) * 0.5F;
        q.position[a] = (k == 1 || k == 2 ? 0.5F : -0.5F) * static_cast<float>(s);
        q.position[b] = k >= 2 ? 0.5F : -0.5F;
        q.normal[axis] = static_cast<float>(s);
        q.uv[0] = k == 1 || k == 2 ? 1.0F : 0.0F; q.uv[1] = k >= 2 ? 1.0F : 0.0F;
        for (auto &c : q.color) c = 255;
        v.push_back(q);
      }
      for (const std::uint32_t i : {0U, 1U, 2U, 0U, 2U, 3U}) x.push_back(base + i);
    }
}
static SegaModCanvasInstance at(float x, float y, float z, float sx, float sy, float sz, float r, float g, float b, float glow = 0, float gloss = 0, std::uint32_t id = 0) {
  return {{sx, 0, 0, x, 0, sy, 0, y, 0, 0, sz, z}, {r, g, b, 1}, glow, gloss, 0, id};
}
static SegaModCanvasCamera camera() { return {{0, 5, 14}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, 45, 0.5F, 400, 1}; }
static SegaModCanvasEnvironment day() {
  SegaModCanvasEnvironment e{};
  const float sun[3] = {0.5F, 0.7F, 0.35F}, light[3] = {2.2F, 2.05F, 1.8F}, top[3] = {0.24F, 0.50F, 0.90F}, horizon[3] = {0.72F, 0.86F, 0.97F}, ground[3] = {0.45F, 0.42F, 0.35F};
  for (int k = 0; k < 3; ++k) { e.sun_direction[k] = sun[k]; e.sun_color[k] = light[k]; e.sky_top[k] = top[k]; e.sky_horizon[k] = horizon[k]; e.ground[k] = ground[k]; }
  e.ambient = 1; e.fog_density = 0.004F; e.fog_start = 20; e.sun_size = 2; e.clouds = 0.6F; e.exposure = 1; e.bloom = 0.6F; e.shadow_radius = 12; e.mirror_height = 0; e.ripple = 0.25F;
  return e;
}

static void scene(const SegaModCanvasApi &c, float shift, bool night) {
  Vertices v; Indices x;
  box(v, x);
  if (c.revision_of(0, 1) != 1) c.mesh(1, 1, v.data(), static_cast<std::uint32_t>(v.size()), x.data(), static_cast<std::uint32_t>(x.size()), 0);
  if (c.revision_of(1, 1) != 1) {
    std::vector<std::uint8_t> t(64 * 64 * 4, 255);
    for (std::size_t i = 0; i < 64 * 64; ++i) if (((i % 64 / 8) ^ (i / 64 / 8)) & 1U) t[i * 4] = t[i * 4 + 1] = t[i * 4 + 2] = 90;
    c.texture(1, 1, 64, 64, t.data());
  }
  c.option(1, "Camera", "Front\nTop", 0);
  c.show();
  SegaModCanvasCamera cam = camera();
  SegaModCanvasEnvironment e = day();
  if (night) { e.sun_color[0] = e.sun_color[1] = 0.25F; e.sun_color[2] = 0.4F; e.sky_top[0] = e.sky_top[1] = 0.02F; e.sky_top[2] = 0.08F; e.sky_horizon[0] = e.sky_horizon[1] = 0.10F; e.sky_horizon[2] = 0.2F; e.stars = 1; e.clouds = 0.2F; }
  c.camera(&cam);
  c.environment(&e);
  c.when(1, 2);
  cam.eye[0] = 0; cam.eye[1] = 20; cam.eye[2] = 0.1F; cam.id = 2;
  c.camera(&cam);
  c.when(0, 0);
  const SegaModCanvasInstance water = at(0, -0.5F, -10, 60, 1, 16, 0.10F, 0.28F, 0.42F, 0, 0.9F);
  c.draw(1, 0, SEGA_MOD_CANVAS_MIRROR | SEGA_MOD_CANVAS_NO_SHADOW, &water, 1);
  const SegaModCanvasInstance land = at(0, -0.45F, 8, 60, 1, 20, 0.75F, 0.72F, 0.60F);
  c.draw(1, 1, 0, &land, 1);
  std::vector<SegaModCanvasInstance> things = {at(-3 + shift, 1.05F, 0, 2, 2, 2, 0.9F, 0.15F, 0.1F, 0, 0.6F, 7), at(3, 1.55F, -4, 1.5F, 3, 1.5F, 0.2F, 0.7F, 0.3F), at(0, 0.5F, 3, 1, 1, 1, 0.95F, 0.9F, 0.3F, 6.0F)};
  c.draw(1, 0, 0, things.data(), 3);
  const SegaModCanvasInstance glass = {{0.8F, 0, 0, 1.5F, 0, 3, 0, 1.6F, 0, 0, 0.8F, 1}, {0.4F, 0.7F, 1, 0.4F}, 0, 0.5F, 0, 0};
  c.draw(1, 0, SEGA_MOD_CANVAS_BLEND, &glass, 1);
  if (night) { SegaModCanvasLamp lamp = {{-1, 3, 4}, 12, {3, 2.2F, 1.2F}, 0, {0, 0, 0}, 0}; c.lamp(&lamp); }
  SegaModCanvasQuad q = {8, 8, 70, 20, {0, 0, 1, 1}, {10, 20, 50, 200}, 0, 0, 5};
  c.quad(&q, 1);
  c.text(14, 13, 9, 0, 0xFFFFFFFFU, "CANVAS", 6);
  q = {-60, 8, 52, 40, {0, 0, 1, 1}, {255, 255, 255, 255}, SEGA_MOD_CANVAS_GAME, SEGA_MOD_CANVAS_RIGHT, 4};
  c.quad(&q, 1);
}

static void recorder() {
  static cv::State *s;
  fresh();
  s = &cv::state();
  frame([](const auto &c) { scene(c, 0, false); });
  check(!g_faulted && cv::store()->visible == 1 && cv::store()->scene.draw_count == 4 && cv::store()->scene.instance_count == 6 && cv::store()->scene.view_count == 2, "a scene is kept whole");
  check(cv::store()->mesh[1].index_count == 36 && std::fabs(cv::store()->mesh[1].radius - 0.8660254F) < 1e-4F, "a mesh knows its bounds");
  check(cv::store()->scene.flat_count == 8, "a text is one flat element a character");
  const std::uint64_t first = s->digest;
  frame([](const auto &c) { scene(c, 1, false); });
  check(cv::store()->before.instance_count == 6 && cv::store()->before.instances[2].transform[3] == -3.0F && cv::store()->scene.instances[2].transform[3] == -2.0F, "the scene before it is kept");
  check(s->digest != first, "the digest follows the scene");
  frame([](const auto &) {});
  check(!g_faulted && cv::store()->visible == 0, "a callback that shows nothing gives the game's picture back");
  frame([](const auto &c) { scene(c, 0, false); });
  check(cv::store()->visible == 1 && cv::store()->before.serial == 0, "and what comes after it does not glide from before it");

  frame([](const auto &c) { scene(c, 0, false); c.option(2, "Time", "Day\nNight", 0); c.when(1, 2); c.when(2, 1); const auto i = at(0, 0, 0, 1, 1, 1, 1, 1, 1); c.draw(1, 0, 0, &i, 1); c.when(1, 0); c.draw(1, 0, 0, &i, 1); });
  { const SvCanvasWhen both = cv::store()->scene.draws[4].when, one = cv::store()->scene.draws[5].when; check(both.choices[1] == 2 && both.choices[2] == 1 && one.choices[1] == 0 && one.choices[2] == 1, "conditions on two options hold together"); }

  // a surface that moves
  Vertices v; Indices x;
  box(v, x);
  const auto give = [&](std::uint32_t revision) { return [&, revision](const SegaModCanvasApi &c) { scene(c, 0, false); c.mesh(2, revision, v.data(), 24, x.data(), 36, SEGA_MOD_CANVAS_MORPH); }; };
  frame(give(1));
  v[0].position[0] += 1;
  frame(give(2));
  check(cv::store()->mesh[2].before != nullptr && cv::store()->mesh[2].before[0].position[0] + 1 == cv::store()->mesh[2].vertices[0].position[0] && cv::store()->mesh[2].made == cv::store()->scene.serial, "a morphing mesh keeps its last shape");

  // refusals: one bad call faults the callback and takes the picture away
  const float nan = std::numeric_limits<float>::quiet_NaN();
  struct Bad { const char *what, *cause; std::function<void(const SegaModCanvasApi &)> body; };
  const Bad bad[] = {
      {"a mesh index outside the mesh", "range", [&](const auto &c) { Indices y = x; y[5] = 24; c.mesh(3, 1, v.data(), 24, y.data(), 36, 0); }},
      {"a position that is no number", "range", [&](const auto &c) { Vertices w = v; w[3].position[1] = nan; c.mesh(3, 1, w.data(), 24, x.data(), 36, 0); }},
      {"a mesh id of 0", "range", [&](const auto &c) { c.mesh(0, 1, v.data(), 24, x.data(), 36, 0); }},
      {"a mesh id past the last", "range", [&](const auto &c) { c.mesh(SEGA_MOD_CANVAS_MESHES + 1U, 1, v.data(), 24, x.data(), 36, 0); }},
      {"too many vertices", "budget", [&](const auto &c) { c.mesh(3, 1, v.data(), SEGA_MOD_CANVAS_MESH_VERTICES + 1U, x.data(), 36, 0); }},
      {"a texture too large", "range", [&](const auto &c) { std::uint8_t p[4] = {}; c.texture(3, 1, SEGA_MOD_CANVAS_TEXTURE_SIDE + 1U, 1, p); }},
      {"textures past the memory allowed", "budget", [&](const auto &c) { const std::vector<std::uint8_t> p(2048U * 2048U * 4U); for (std::uint32_t i = 10; i < 30; ++i) if (c.texture(i, 1, 2048, 2048, p.data()) != 0) return; }},
      {"a draw of a mesh nobody gave", "range", [&](const auto &c) { const auto i = at(0, 0, 0, 1, 1, 1, 1, 1, 1); c.draw(9, 0, 0, &i, 1); }},
      {"a draw with a texture nobody gave", "range", [&](const auto &c) { const auto i = at(0, 0, 0, 1, 1, 1, 1, 1, 1); c.draw(1, 9, 0, &i, 1); }},
      {"an instance out of reach", "range", [&](const auto &c) { const auto i = at(2.0e6F, 0, 0, 1, 1, 1, 1, 1, 1); c.draw(1, 0, 0, &i, 1); }},
      {"too many instances", "budget", [&](const auto &c) { const std::vector<SegaModCanvasInstance> i(20000, at(0, 0, 0, 1, 1, 1, 1, 1, 1)); c.draw(1, 0, 0, i.data(), 20000); c.draw(1, 0, 0, i.data(), 20000); }},
      {"a camera that looks along its own up", "range", [&](const auto &c) { SegaModCanvasCamera k = camera(); k.eye[0] = 0; k.eye[2] = 0; c.camera(&k); }},
      {"a camera with nothing between near and far", "range", [&](const auto &c) { SegaModCanvasCamera k = camera(); k.far_z = k.near_z; c.camera(&k); }},
      {"a sun without a direction", "range", [&](const auto &c) { SegaModCanvasEnvironment e = day(); e.sun_direction[0] = e.sun_direction[1] = e.sun_direction[2] = 0; c.environment(&e); }},
      {"a condition on an option nobody declared", "range", [&](const auto &c) { c.when(5, 1); }},
      {"a condition on a choice there is not", "range", [&](const auto &c) { c.when(1, 4); }},
      {"an option with one choice", "range", [&](const auto &c) { c.option(2, "One", "Only", 0); }},
      {"an option with nine choices", "range", [&](const auto &c) { c.option(2, "Nine", "1\n2\n3\n4\n5\n6\n7\n8\n9", 0); }},
      {"an option with an unprintable name", "range", [&](const auto &c) { c.option(2, "Bad\x01", "a\nb", 0); }},
      {"an anchor there is not", "range", [&](const auto &c) { c.text(0, 0, 8, 3, 0, "x", 1); }},
      {"unknown draw flags", "range", [&](const auto &c) { const auto i = at(0, 0, 0, 1, 1, 1, 1, 1, 1); c.draw(1, 0, 1024, &i, 1); }},
  };
  for (const Bad &b : bad) {
    fresh();
    frame([](const auto &c) { scene(c, 0, false); });
    frame([&](const auto &c) { scene(c, 0, false); b.body(c); });
    if (!g_faulted || g_cause != b.cause || cv::store()->visible != 0) { ++failures; std::fprintf(stderr, "FAILED: %s must be refused (%s), got \"%s\"\n", b.what, b.cause, g_cause.c_str()); }
  }
  fresh();
  frame([](const auto &c) { c.show(); });
  check(g_faulted && cv::store()->visible == 0, "a picture without a camera is refused");
  fresh();
  check(cv::api()->show() != SEGA_MOD_OK && g_cause == "phase", "a call outside render is refused");
}

#ifdef SV_CANVAS_TEST_GPU
struct Picture {
  int w = 0, h = 0;
  std::vector<std::uint8_t> px;
  const std::uint8_t *at(float x, float y) const { return &px[(static_cast<std::size_t>(y * static_cast<float>(h)) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x * static_cast<float>(w))) * 4U]; }
};
static Picture read(SDL_GPUDevice *gpu, SDL_GPUTexture *texture, int w, int h, const char *folder, const char *name) {
  Picture p{w, h, std::vector<std::uint8_t>(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4U)};
  const SDL_GPUTransferBufferCreateInfo info = {SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, static_cast<Uint32>(p.px.size()), 0};
  SDL_GPUTransferBuffer *way = SDL_CreateGPUTransferBuffer(gpu, &info);
  SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(gpu);
  SDL_GPUCopyPass *copy = SDL_BeginGPUCopyPass(commands);
  SDL_GPUTextureRegion from{};
  SDL_GPUTextureTransferInfo to{};
  from.texture = texture; from.w = static_cast<Uint32>(w); from.h = static_cast<Uint32>(h); from.d = 1; to.transfer_buffer = way;
  SDL_DownloadFromGPUTexture(copy, &from, &to);
  SDL_EndGPUCopyPass(copy);
  SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(commands);
  SDL_WaitForGPUFences(gpu, true, &fence, 1);
  SDL_ReleaseGPUFence(gpu, fence);
  if (const void *map = SDL_MapGPUTransferBuffer(gpu, way, false)) std::memcpy(p.px.data(), map, p.px.size());
  SDL_UnmapGPUTransferBuffer(gpu, way);
  SDL_ReleaseGPUTransferBuffer(gpu, way);
  if (folder != nullptr)
    if (FILE *f = std::fopen((std::string(folder) + "/" + name + ".ppm").c_str(), "wb")) {
      std::fprintf(f, "P6 %d %d 255\n", w, h);
      for (std::size_t i = 0; i < p.px.size(); i += 4) std::fwrite(&p.px[i], 1, 3, f);
      std::fclose(f);
    }
  return p;
}
static double difference(const Picture &a, const Picture &b) {
  double sum = 0;
  for (std::size_t i = 0; i < a.px.size(); ++i) sum += std::abs(int(a.px[i]) - int(b.px[i]));
  return sum / static_cast<double>(a.px.size());
}

static int renderer(const char *folder) {
  if (!SDL_Init(SDL_INIT_VIDEO)) { std::fprintf(stderr, "sv_canvas_test: no video (%s); the renderer was not tested\n", SDL_GetError()); return 0; }
  SDL_GPUDevice *gpu = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, true, nullptr);
  if (gpu == nullptr) { std::fprintf(stderr, "sv_canvas_test: no graphics device (%s); the renderer was not tested\n", SDL_GetError()); SDL_Quit(); return 0; }
  SvCanvas *canvas = sv_canvas_open(gpu);
  check(canvas != nullptr, "the canvas opens");
  if (canvas == nullptr) return 1;
  std::vector<std::uint8_t> game(320 * 224 * 3);
  for (std::size_t i = 0; i < 320 * 224; ++i) { game[i * 3] = 255; game[i * 3 + 1] = static_cast<std::uint8_t>(i / 320); }
  SvCanvasLook look{};
  look.width = 640; look.height = 360; look.multisample = 1; look.shadows = 2; look.reflections = 1; look.detail = 2; look.glow = 1; look.field = 1; look.flats = 1; look.phase = 1; look.zoom = 1;
  look.game = game.data(); look.game_w = 320; look.game_h = 224; look.game_serial = 1;
  const auto shoot = [&](const char *name) {
    SDL_GPUTexture *t = sv_canvas_draw(canvas, cv::store(), &look);
    if (t == nullptr) { check(false, name); std::fprintf(stderr, "%s %s\n", sv_canvas_error(canvas), SDL_GetError()); return Picture{look.width, look.height, std::vector<std::uint8_t>(static_cast<std::size_t>(look.width * look.height * 4))}; }
    return read(gpu, t, look.width, look.height, folder, name);
  };
  fresh();
  frame([](const auto &c) { scene(c, 0, false); });
  const Picture first = shoot("day"), again = shoot("again");
  check(difference(first, again) == 0, "the same scene is the same picture");
  { const std::uint8_t *sky = first.at(0.5F, 0.04F), *red = first.at(0.33F, 0.52F), *game_px = first.at(0.9F, 0.1F);
    check(sky[2] > sky[0] && sky[2] > 120, "the sky is blue");
    check(red[0] > red[1] * 2 && red[0] > 80, "the red box is red, where the camera sees it");
    check(game_px[0] > 200 && game_px[2] < 60, "the game's own picture is on its quad"); }
  frame([](const auto &c) { scene(c, 0, false); const auto dome = at(50, 90, 0, 2, 2, 2, 0.80F, 0.35F, 0.15F); c.draw(1, 0, SEGA_MOD_CANVAS_SKY | SEGA_MOD_CANVAS_DOUBLE_SIDED, &dome, 1); });
  { const Picture own = shoot("own-sky");
    const std::uint8_t *sky = own.at(0.5F, 0.12F);
    check(std::abs(sky[0] - 204) < 14 && std::abs(sky[1] - 89) < 14 && std::abs(sky[2] - 38) < 18, "a sky of the mod's has the colour it was given, wherever it is put");
    check(difference(first, own) > 5 && std::abs(own.at(0.33F, 0.52F)[0] - first.at(0.33F, 0.52F)[0]) < 12, "and stands behind everything"); }
  frame([](const auto &c) { scene(c, 0, false); });
  look.shadows = 0;
  check(difference(first, shoot("no-shadows")) > 0.05, "shadows show");
  look.shadows = 2; look.reflections = 0;
  check(difference(first, shoot("no-reflections")) > 0.2, "reflections show");
  look.reflections = 1; look.multisample = 0;
  check(difference(first, shoot("no-aa")) > 0.02, "anti-aliasing shows");
  look.multisample = 1; look.supersample = 1; (void)shoot("best"); look.supersample = 0;
  look.lines = 224; look.style = 2; (void)shoot("retro"); look.lines = 0; look.style = 0;
  look.choice[1] = 1;
  check(difference(first, shoot("top")) > 5, "the other choice has the other camera");
  look.choice[1] = 0;
  look.orbit = 1; look.yaw = 0.8F; look.pitch = 0.2F; look.zoom = 0.8F;
  check(difference(first, shoot("photo")) > 5, "the photo mode's camera moves");
  look.orbit = 0;
  frame([](const auto &c) { scene(c, 1, false); });
  const Picture last = shoot("moved");
  look.phase = 0.5F;
  const Picture half = shoot("half");
  look.phase = 0;
  const Picture start = shoot("start");
  check(difference(start, first) < 0.3, "at phase 0 things are where they were");
  check(difference(half, first) > 0.1 && difference(half, last) > 0.1, "between two scenes they are between");
  look.phase = 1;
  frame([](const auto &c) { scene(c, 0, true); });
  { const Picture night = shoot("night"); check(night.at(0.5F, 0.04F)[2] < 90, "the night is dark"); }
  look.width = 333; look.height = 777;
  (void)shoot("narrow");
  sv_canvas_close(canvas);
  SDL_DestroyGPUDevice(gpu);
  SDL_Quit();
  return 0;
}
#endif

int main(int argc, char **argv) {
  recorder();
#ifdef SV_CANVAS_TEST_GPU
  if (renderer(argc > 1 ? argv[1] : nullptr) != 0) return 1;
#else
  (void)argc; (void)argv;
#endif
  cv::unbind();
  if (failures == 0) std::puts("sv_canvas_test: ok");
  return failures == 0 ? 0 : 1;
}
