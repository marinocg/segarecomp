// The Dreamcast's hardware renderer beside the software one: order of translucent triangles, movement between two pictures, and, where
// there is a graphics processor (SEGARECOMP_VIEWER_GPU=any: also a slow one), the drawing itself.
#include "hardware.hpp"

#include <cstdio>

#include "dreamcast_picture.hpp"

static int failures = 0;
#define CHECK(x, text)                                                                                                  \
  do {                                                                                                                 \
    if (!(x)) std::printf("line %d: FAIL: %s\n", __LINE__, text), ++failures;                                           \
  } while (0)

static void order() {
  const auto at = [](float x, float y, float z) { dc_vertex v{}; v.x = x, v.y = y, v.z = z; return v; };
  // A long one that leans from far to near, and a small one beside its far end: nearer there, though its middle is farther.
  const dc_vertex lean[3] = {at(0, 0, 0.1F), at(0, 20, 0.1F), at(300, 10, 2)}, small[3] = {at(2, 5, 0.3F), at(2, 15, 0.3F), at(20, 10, 0.3F)};
  for (const bool first : {false, true}) {
    Sorter s;
    s.add(first ? lean : small, 0), s.add(first ? small : lean, 1);
    s.sort();
    CHECK(s.list.size() == 2 && s.list[0].v == lean, "the one behind is drawn first, where they overlap");
  }
  Sorter flat;
  const dc_vertex same[3] = {at(0, 0, 1), at(0, 20, 1), at(20, 0, 1)};
  for (std::uint32_t k = 0; k < 4; ++k) flat.add(same, k);
  flat.sort();
  for (std::uint32_t k = 0; k < 4; ++k) CHECK(flat.list[k].number == k, "of equal depth, as sent");
}

// The scene on display, held.
static const dc_scene *scene() {
  dc_part part{};
  const dc_scene *s = dc_scene_shown(&part);
  if (s) dc_scene_hold(s);
  return s;
}

static void movement() {
  using namespace picture;
  const auto frame = [](float by, float scroll) {
    begin();
    // Far beyond the picture on both sides, as the ground under a camera is.
    quad(0, 6, SOLID | TIMES, 0, {{-9000 + 400 * by, 300, 0.01F, 0, scroll}, {9000 + 400 * by, 300, 0.01F, 8, scroll}, {-90000 + 4000 * by, 9000, 0.3F, 0, 8 + scroll}, {90000 + 4000 * by, 9000, 0.3F, 8, 8 + scroll}});
    upright(0, SOLID | TIMES, 0, 100 + by, 100, 160 + by, 160, 0.05F, 0xffffffffU);
    upright(0, SOLID | TIMES, 0, 100 - by, 200, 160 - by, 260, 0.05F, 0xffffffffU);
    end(), end(), end();
    show();
    return scene();
  };
  const dc_scene *a = frame(0, 0), *b = frame(6, 0.05F);
  CHECK(a && b && a != b && b->polygon_count == a->polygon_count, "two pictures");
  if (!a || !b) return;
  std::vector<motion::Shift> course;
  const auto shift = motion::vertices(*a, course, *b);
  CHECK(shift.size() == b->vertex_count, "a movement for every corner");
  for (std::size_t p = 0; p < b->polygon_count; ++p) {
    const dc_polygon &g = b->polygons[p];
    if (!g.textured) continue;
    for (std::uint32_t k = g.first; k < g.first + g.count; ++k) {
      const dc_vertex &v = b->vertices[k];
      const motion::Shift &s = shift[k];
      if (motion::flat(b->vertices + g.first, g.count)) CHECK(std::abs(s.x - (v.y < 180 ? -6.0F : 6.0F)) < 0.01F && s.y == 0, "things go back their own ways");
      else CHECK(s.x < -2000 && std::abs(s.v + 0.05F) < 1e-3F, "the ground moves as a whole, and its texture with it");
    }
  }
  dc_scene_release(a), dc_scene_release(b);
  // On the screen a corner goes straight and evenly; in space the eye sees it go as far as it is near.
  dc_vertex v{};
  v.x = 100, v.z = 1;
  motion::Shift s{};
  s.x = 100, s.z = 1;
  dc_vertex flat = v, solid = v;
  motion::place(flat, s, 0.5F, false), motion::place(solid, s, 0.5F, true);
  CHECK(flat.x == 150 && flat.z == 1.5F, "half the way on the screen");
  CHECK(std::abs(solid.x - 133.333F) < 0.01F && std::abs(solid.z - 4.0F / 3) < 1e-4F, "half the way in space");
  motion::place(solid = v, s, 1, true);
  CHECK(std::abs(solid.x - 200) < 1e-3F && std::abs(solid.z - 2) < 1e-4F, "all of it");
}

static void drawing(SDL_GPUDevice *device) {
  Hardware hardware;
  CHECK(hardware.start(device), "the renderer starts");
  if (!hardware) return;
  static std::uint32_t software[2][640 * 480];
  dc_part part{};
  const auto compare = [&](const std::uint32_t *with, const char *text) {
    const auto got = hardware.pixels();
    double sum = 0;
    unsigned far = 0;
    for (std::size_t k = 0; k < std::size(software[0]); ++k)
      for (unsigned c = 0; c < 3; ++c) {
        const int by = std::abs(static_cast<int>(got[4 * k + c]) - static_cast<int>(with[k] >> (16 - 8 * c) & 255U));
        sum += by, far += by > 24;
      }
    const double mean = sum / (3.0 * 640 * 480);
    if (mean > 3 || far > 4000) std::printf("mean %.2f, %u far\n", mean, far);
    CHECK(mean <= 3 && far <= 4000, text);
  };
  for (int k = 0; k < 2; ++k) {
    unsigned w = 0, h = 0;
    picture::everything(static_cast<float>(12 * k));
    CHECK(dc_picture(software[k], std::size(software[k]), &w, &h) && w == 640 && h == 480, "the software renderer draws");
    hardware.next(dc_scene_shown(&part), k != 0);
    CHECK(hardware.draw(1, 640, 480, part, {}) != nullptr, "the hardware renderer draws");
    compare(software[k], "both draw the same");
  }
  CHECK(hardware.draw(0, 640, 480, part, {}) != nullptr, "the moment before");
  compare(software[0], "is the picture before");
  for (const int across : {1, 2, 4})
    for (int smooth = 0; smooth < 3; ++smooth) {
      CHECK(hardware.draw(0.5F, 1920, 1440, part, {across, smooth, smooth, true}) != nullptr, "every option draws");
      const auto got = hardware.pixels();
      CHECK(got.size() == std::size_t{1920} * 1440 * 4 && got[0] == 0 && got[2] > 0x30 && got[2] < 0x50, "in its size, the background too");
    }
  hardware.stop();
}

int main() {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  order();
  CHECK(picture::start(), "the machine starts");
  movement();
  const char *any = SDL_getenv("SEGARECOMP_VIEWER_GPU");
  SDL_GPUDevice *device = SDL_Init(SDL_INIT_VIDEO) ? SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, false, nullptr) : nullptr;
  const char *name = device ? SDL_GetStringProperty(SDL_GetGPUDeviceProperties(device), SDL_PROP_GPU_DEVICE_NAME_STRING, "") : "";
  if (device && (!SDL_strstr(name, "llvmpipe") || (any && !SDL_strcmp(any, "any")))) drawing(device);
  else std::printf("no graphics processor: nothing is drawn\n");
  if (device) SDL_DestroyGPUDevice(device);
  SDL_Quit();
  std::printf(failures ? "%d failed\n" : "dreamcast hardware renderer: ok\n", failures);
  return failures != 0;
}
