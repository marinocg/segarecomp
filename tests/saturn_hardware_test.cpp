// The hardware renderer (ADR 0398): what it is given, how it moves things between two pictures,
// and, where a graphics processor is found, that its picture at the console's size is the software
// renderer's.
#include "hardware.hpp"
#include <array>
#include <cstdio>

static int failures;
#define CHECK(cond, what)                                                                          \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      std::printf("FAIL line %d: %s\n", __LINE__, what);                                           \
      ++failures;                                                                                  \
    }                                                                                              \
  } while (0)

static sat_video video, picture;

static void put(uint8_t *at, unsigned value) {
  at[0] = static_cast<uint8_t>(value >> 8);
  at[1] = static_cast<uint8_t>(value);
}
static void reg(unsigned at, unsigned value) { put(video.reg + at, value); }

static void command(unsigned index, unsigned control, unsigned mode, unsigned color,
                    std::array<int, 8> corners, unsigned source = 0, unsigned size = 0) {
  uint8_t *c = video.v1 + index * 32;
  std::memset(c, 0, 32);
  put(c, control);
  put(c + 4, mode);
  put(c + 6, color);
  put(c + 8, source / 8);
  put(c + 10, size);
  for (unsigned i = 0; i < 8; ++i)
    put(c + 12 + 2 * i, static_cast<unsigned>(corners[i]) & 65535);
}

// Clears both buffers, draws the list and shows it: the way a title draws one picture.
// `over`: the title leaves the clearing to its list; all lines hold that colour before, but for
// some dots of the first and the lines from `ground` on.
static std::shared_ptr<Drawing> drawn(Recorder &recorder, int over = -1, int stains = 0,
                                      size_t ground = 224) {
  uint32_t one = 1;
  video.width = 320, video.height = video.output_height = 224;
  video.clear_from = 0, video.clear_to = 40 << 9 | 223, video.clear_fill = 0;
  std::memset(video.fb, 0, sizeof video.fb);
  for (size_t i = 0; over > 0 && i < sizeof video.fb[0]; i += 2)
    put(video.fb[0] + i, static_cast<unsigned>(over));
  for (int i = 0; i < stains; ++i)
    put(video.fb[0] + 2 * 77 * i, 1);
  for (size_t i = ground * 1024; i < 224 * 1024; ++i)
    video.fb[0][i] = static_cast<uint8_t>(i * 7);
  video.front = 0;
  recorder.wanted = true;
  recorder.attach(video);
  video.buffers(video.buffers_context, &video, over < 0 ? SAT_BUFFER_CLEAR : SAT_BUFFER_LOST);
  video.front = 1;
  sat_video_bus(&video, 0, SAT_PTMR, 2, 1, &one);
  video.edge = UINT64_MAX / 2;
  while (video.done)
    sat_video_edge(&video);
  video.front = 0;
  return recorder.shown(video);
}

static std::unique_ptr<sat_scene> described() {
  auto scene = std::make_unique<sat_scene>();
  sat_video_init(&picture, 0);
  picture.scene = scene.get();
  video.defer = 1;
  for (video.line = 0; video.line < 224; ++video.line)
    sat_video_scan(&video);
  sat_video_take(&video, &picture);
  sat_picture_draw(&picture);
  return scene;
}

static void something() {
  sat_video_init(&video, 0);
  reg(0, 0x8000);
  reg(0x0e, 0x1000);                           // colour RAM mode 1
  for (unsigned at = 0x10; at < 0x20; at += 4) // every bank gives names and dots to both layers
    reg(at, 0x4501), reg(at + 2, 0x4501);
  for (unsigned i = 0; i < 1024; ++i)
    put(video.cram + 2 * i, i * 1057 & 0x7fff);
  uint32_t seed = 1;
  for (unsigned i = 0; i < 0x20000; ++i)
    video.v2[i] = static_cast<uint8_t>((seed = seed * 1664525u + 1013904223u) >> 16);
  reg(0x20, 3);      // layers 0 and 1
  reg(0x28, 0x1012); // 0: a bitmap of 256 colours; 1: characters
  reg(0x70, 5), reg(0x74, 9), reg(0x78, 1), reg(0x7c, 1);
  reg(0x80, 3), reg(0x88, 1), reg(0x8c, 1);
  reg(0xe0, 0x0020); // sprites with colours of their own
  for (unsigned at = 0xf0; at < 0x100; at += 2)
    reg(at, at < 0xf8 ? 0x0505 : 0x0203);
  reg(0xec, 0x0001), reg(0x108, 0x0f07);
  for (unsigned i = 0; i < 4096; ++i)
    video.v1[0x8000 + i] = static_cast<uint8_t>(i * 37 | (i & 1 ? 1 : 128));
  command(0, 9, 0, 0, {0, 0, 0, 0, 319, 223, 0, 0});
  command(1, 10, 0, 0, {10, 20, 0, 0, 0, 0, 0, 0});
  command(2, 0, 0xe8, 0, {20, 10, 0, 0, 0, 0, 0, 0}, 0x8000, 4 << 8 | 32);
  command(3, 4, 0xc0, 0x83ff, {100, 50, 180, 50, 180, 100, 100, 100});
  command(4, 4, 0xc3, 0xfc00, {120, 60, 200, 60, 200, 90, 120, 90}); // half transparent
  command(5, 6, 0xc0, 0x801f, {5, 120, 5, 160, 0, 0, 0, 0});
  command(6, 0x8000, 0, 0, {});
}

// A list that begins with a rectangle over what was there, as some titles clear a buffer: it leaves
// the first 12 lines out. Two sprites follow, one cut at the edge of the picture.
static void repainted(int left = 0) {
  something();
  command(1, 10, 0, 0, {});
  command(2, 4, 0xe8, 0, {left, 12, 319, 12, 319, 239, left, 239});
  command(3, 4, 0xc0, 0x83ff, {100, 50, 180, 50, 180, 100, 100, 100});
  command(4, 4, 0xc0, 0xfc00, {300, 60, 350, 60, 350, 90, 300, 90});
  command(5, 0x8000, 0, 0, {});
}

int main() {
  // The list as the hardware renderer gets it.
  Recorder recorder;
  something();
  auto drawing = drawn(recorder);
  CHECK(drawing && drawing->whole && drawing->sprites.size() == 4, "a list becomes sprites");
  if (failures)
    return 1;
  const auto &s = drawing->sprites;
  CHECK(s[0].x[0] == 30 && s[0].y[0] == 30 && s[0].x[2] == 61 && s[0].y[2] == 61,
        "corners are moved");
  CHECK((s[0].flags & SAT_SPRITE_TEXTURED) && !(s[0].flags & SAT_SPRITE_MESH) &&
            (s[1].flags & SAT_SPRITE_MESH) && (s[3].flags & SAT_SPRITE_LINE),
        "each is what it was");
  uint32_t dot = 0x1234;
  video.front = 1;
  sat_video_bus(&video, 0, SAT_FB, 2, 1, &dot);
  CHECK(!drawing->whole, "a buffer the program wrote to is not drawn again");
  video.front = 0;
  {
    repainted();
    const auto over = drawn(recorder, 0x8000);
    CHECK(over && over->whole && over->fill == 0x8000 && over->sprites.size() == 3 &&
              over->sprites[0].x[0] < -300 && over->sprites[0].x[1] > 620,
          "a list that paints all over is as good as a clear");
    something();
    CHECK(!drawn(recorder, 0x8000)->whole, "one that does not is not");
    // One that paints only the sky over, within a window, and a ground from column `from` on.
    const auto sky = [&](int from, unsigned mode) {
      something();
      command(1, 8, 0, 0, {0, 0, 0, 0, 319, 223, 0, 0});
      command(2, 10, 0, 0, {});
      command(3, 4, 0x4e8, 0, {0, 12, 320, 12, 320, 110, 0, 110});
      command(4, 4, mode, 0x83ff, {from, 111, 400, 111, 400, 250, from, 250});
      command(5, 0x8000, 0, 0, {});
    };
    sky(0, 0x4c0);
    CHECK(drawn(recorder, 0, 0, 111)->whole, "ground that the list draws over");
    sky(40, 0x4c0);
    CHECK(drawn(recorder, 0, 0, 111)->whole, "ground with a hole");
    sky(240, 0x4c0);
    CHECK(!drawn(recorder, 0, 0, 111)->whole, "ground that is mostly kept");
    CHECK(drawn(recorder, 0)->whole, "or is empty");
    sky(0, 0xc3);
    CHECK(!drawn(recorder, 0, 0, 111)->whole, "ground that shines through");
    repainted(1);
    CHECK(!drawn(recorder, 0x8000)->whole, "nor one that leaves a column out");
    repainted();
    const auto bar = drawn(recorder, 0);
    CHECK(bar->whole && !bar->fill, "the bar may have any colour");
    repainted();
    CHECK(drawn(recorder, 0x8000, 2)->whole, "with a stray dot");
    CHECK(!drawn(recorder, 0x8000, 3)->whole, "but not with more");
    something();
    drawing = drawn(recorder);
  }

  // The scene.
  drawing = drawn(recorder);
  auto scene = described();
  CHECK(scene->lines == 224 && scene->width == 320 && scene->height == 224,
        "every line is described");
  CHECK(Hardware::draws(*scene, drawing.get()), "this can be drawn");
  CHECK(scene->line[9].layer[0].on && scene->line[9].layer[0].sx == 5u << 16 &&
            scene->line[9].layer[0].sy == 18u << 16,
        "a layer says where a line begins");
  scene->native = 1;
  CHECK(!Hardware::draws(*scene, drawing.get()), "another frame buffer format is left alone");
  scene->native = 0;

  std::vector<uint32_t> seen(&picture.frame[0][0], &picture.frame[0][0] + 320);
  for (unsigned y = 1; y < 224; ++y)
    seen.insert(seen.end(), picture.frame[y], picture.frame[y] + 320);
  std::sort(seen.begin(), seen.end());
  CHECK(std::unique(seen.begin(), seen.end()) - seen.begin() > 200, "a picture worth comparing");

  // Moments in between.
  auto from = drawing->sprites, to = from;
  for (int k = 0; k < 4; ++k)
    to[0].x[k] += 8, to[1].y[k] -= 6, to[3].x[k] += 200;
  std::vector<motion::Shift> course;
  auto shift = motion::sprites(from, course, to);
  CHECK(shift[0].x[0] == -8 && shift[1].y[2] == 6 && shift[2].x[1] == 0, "sprites are followed");
  CHECK(shift[3].x[0] == 0, "a leap is not a movement");
  {
    // Two faces with a common edge, of which one is new: it goes with the other.
    std::vector<sat_scene_sprite> old{from[1]}, now{from[1], from[1]};
    now[1].color = 1, now[1].address = now[0].address + 4;
    for (int k = 0; k < 4; ++k)
      now[0].x[k] += 4, now[1].x[k] += 84;
    course.clear();
    shift = motion::sprites(old, course, now);
    CHECK(shift[1].x[0] == -4 && shift[1].x[2] == -4, "a mesh stays in one piece");
  }
  {
    // A row of the same tiles, drawn in another order than written, and an object that is written
    // first now: each part still finds itself, not its like.
    std::vector<sat_scene_sprite> old, now;
    const auto part = [&](int x, int y, uint32_t source, uint32_t address) {
      sat_scene_sprite s = from[1];
      s.flags |= SAT_SPRITE_TEXTURED;
      s.source = source, s.address = address;
      for (int k = 0; k < 4; ++k)
        s.x[k] = x + (k == 1 || k == 2 ? 15 : 0), s.y[k] = y + (k > 1 ? 15 : 0);
      return s;
    };
    for (int i = 0; i < 12; ++i)
      old.push_back(part(15 * i, 100, 0x100, static_cast<uint32_t>(4 * i)));
    for (int i = 0; i < 5; ++i)
      old.push_back(part(60 + 9 * i, 50, 0x800 + static_cast<uint32_t>(i) * 64,
                         static_cast<uint32_t>(100 + 4 * i)));
    for (size_t i = 0; i < old.size(); ++i) {
      now.push_back(old[i]);
      sat_scene_sprite &s = now.back();
      s.address = i < 12 ? 100 + s.address : s.address - 100;
      for (int k = 0; k < 4; ++k)
        s.x[k] += i < 12 ? -4 : 3;
    }
    std::reverse(now.begin(), now.end());
    course.clear();
    shift = motion::sprites(old, course, now);
    bool right = true;
    for (size_t i = 0; i < now.size(); ++i)
      for (int k = 0; k < 4; ++k)
        right = right && shift[i].x[k] == (i < 5 ? -3 : 4) && shift[i].y[k] == 0;
    CHECK(right, "alike parts keep apart, wherever their object is written");
    // Sparks: one picture, new places every time.
    old.clear(), now.clear();
    for (int i = 0; i < 8; ++i) {
      old.push_back(from[0]), now.push_back(from[0]);
      old.back().address = now.back().address = static_cast<uint32_t>(4 * i);
      for (int k = 0; k < 4; ++k)
        old.back().x[k] += i * 37 % 60, old.back().y[k] += i * 53 % 50,
            now.back().x[k] += i * 23 % 57, now.back().y[k] += i * 31 % 49;
    }
    course.clear();
    shift = motion::sprites(old, course, now);
    float most = 0;
    for (const auto &s : shift)
      most = std::max({most, std::abs(s.x[0]), std::abs(s.y[0])});
    CHECK(most <= 5, "sparks do not fly to each other's places");
  }
  auto later = std::make_unique<sat_scene>(*scene);
  for (auto &l : later->line)
    l.layer[0].sx += 4 << 16, l.layer[1].sy += 200 << 16;
  std::vector<sat_scene_line> lines(later->line, later->line + 224);
  motion::layers(*scene, *later, 0.5, lines);
  CHECK(lines[50].layer[0].sx == 7u << 16, "a layer is half way");
  CHECK(lines[50].layer[1].sy == later->line[50].layer[1].sy, "a jump is not a movement");
  CHECK(motion::color(0x80102030, 0x80203040, 0.5) == 0x80182838, "a fade is half way");
  CHECK(motion::color(0x000000, 0xffffff, 0.5) == 0xffffff, "another colour is not a fade");
  for (auto &l : later->line)
    l.up[0] = 0x101010, l.shifting = 0x3f;
  for (auto &l : scene->line)
    l.up[0] = 0x202020, l.shifting = 0x3f;
  lines.assign(later->line, later->line + 224);
  CHECK(motion::fades(*scene, *later, 0.25, lines) && lines[9].up[0] == 0x141414,
        "nor is only half a line moved");
  for (auto &l : scene->line)
    l.up[0] = 0, l.shifting = 0;
  CHECK(motion::step(2, 1022u, 1024) == -4 && motion::step(1022, 2, 1024) == 4, "round the edge");

  // The picture.
  SDL_GPUDevice *device =
      SDL_Init(SDL_INIT_VIDEO)
          ? SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV | SDL_GPU_SHADERFORMAT_MSL, false,
                                nullptr)
          : nullptr;
  const char *name = device ? SDL_GetStringProperty(SDL_GetGPUDeviceProperties(device),
                                                    SDL_PROP_GPU_DEVICE_NAME_STRING, "")
                            : "";
  if (!device || std::strstr(name, "llvmpipe"))
    std::printf("no graphics processor: nothing is drawn\n");
  else {
    Hardware hardware;
    CHECK(hardware.start(device), "the renderer starts");
    hardware.next(scene, drawing, false);
    CHECK(hardware.draw(1, 320, 224, {}) != nullptr, "it draws");
    const auto differ = [&](unsigned side = 0) {
      const auto out = hardware.pixels();
      const unsigned wide = 320 + 2 * side;
      unsigned wrong = 0;
      for (unsigned y = 0; y < 224; ++y)
        for (unsigned x = 0; x < 320; ++x)
          for (unsigned k = 0; k < 3; ++k) {
            const int c = static_cast<int>(picture.frame[y][x] >> 8 * k & 255);
            const int want = c >= 248 ? 255 : c * 255 / 248;
            if (std::abs(want - out[(y * wide + x + side) * 4 + k]) > 9) { // one of 32 steps
              ++wrong;
              break;
            }
          }
      return wrong;
    };
    const unsigned wrong = differ();
    std::printf("%s: %u of 71680 dots differ\n", name, wrong);
    CHECK(!wrong, "the same picture as the software renderer's");
    Hardware::Look look;
    look.polygons = look.sprites = look.layers = 1;
    look.blend = true;
    CHECK(hardware.draw(1, 320, 224, look) && !differ(), "sharp smoothing keeps whole dots");
    // Beside the picture its layers go on, and in it nothing changes.
    look = {};
    look.side = 40;
    CHECK(hardware.draw(1, 400, 224, look) && !differ(40),
          "the picture in the middle of a wider one");
    const auto wide = hardware.pixels();
    unsigned lit = 0;
    for (unsigned y = 0; y < 224; ++y)
      for (unsigned x : {5u, 395u})
        lit +=
            wide[(y * 400 + x) * 4] || wide[(y * 400 + x) * 4 + 1] || wide[(y * 400 + x) * 4 + 2];
    CHECK(lit > 200, "scenery beside it");
    look = {2, 2, 2, 2, true, true, 40};
    CHECK(hardware.draw(1, 800, 448, look) && hardware.pixels().size() == 1433600, "all options");
    CHECK(hardware.draw(1, 1000, 700, {}) != nullptr && hardware.pixels().size() == 2800000,
          "any size");
    repainted();
    drawing = drawn(recorder, 0x8000);
    scene = described();
    hardware.next(scene, drawing, false);
    look = {};
    look.side = 40;
    CHECK(hardware.draw(1, 400, 224, look) && !differ(40), "a list that clears by itself");
    const auto cleared = hardware.pixels();
    const auto at = [&](int x, int y) { return &cleared[static_cast<size_t>(y * 400 + x) * 4]; };
    CHECK(!at(5, 5)[0] && !at(5, 5)[1] && !at(5, 5)[2], "its bar goes on beside the picture");
    unsigned shown = 0;
    for (int y = 12; y < 224; ++y)
      shown += at(5, y)[0] || at(5, y)[1] || at(5, y)[2];
    CHECK(shown > 100, "and so does what it uncovers");
    CHECK(at(380, 70)[2] > 200 && at(380, 70)[0] < 50, "with the sprites in front");
  }
  if (device && !std::strstr(name, "llvmpipe")) {
    // A white mesh over red, both sprites, with nothing else on: alternate dots, or a blend.
    something();
    reg(0x20, 0), reg(0xec, 0), reg(0xac, 0), reg(0xae, 0);
    command(2, 4, 0xc0, 0x801f, {0, 0, 200, 0, 200, 100, 0, 100});
    command(3, 4, 0x1c0, 0xffff, {50, 20, 150, 20, 150, 80, 50, 80});
    command(4, 0x8000, 0, 0, {});
    drawing = drawn(recorder);
    scene = described();
    Hardware hardware;
    CHECK(hardware.start(device), "again");
    hardware.next(scene, drawing, false);
    const auto green = [&](bool blend, unsigned x) {
      Hardware::Look look;
      look.blend = blend;
      hardware.draw(1, 320, 224, look);
      return hardware.pixels()[(60 * 320 + x) * 4 + 1];
    };
    CHECK(green(false, 100) + green(false, 101) == 255, "a mesh is every other dot");
    CHECK(green(true, 100) == green(true, 101) && std::abs(green(true, 100) - 127) < 4,
          "blended it is half of each");
    CHECK(green(true, 180) == 0, "and nothing beside it");

    // Haze: a rotation's coefficients choose the line colour that is added to its layer. A black
    // polygon over all of the lower half also covers what lies beside the picture.
    sat_video_init(&video, 0);
    reg(0, 0x8000), reg(0x0e, 0x1331), reg(0x20, 0x10), reg(0x2a, 0x1200), reg(0x3e, 2);
    reg(0xbc, 1), reg(0xa8, 3), reg(0xb4, 0x10), reg(0xe8, 0x10), reg(0xec, 0x110);
    reg(0xe0, 0x20), reg(0xf0, 0x0606), reg(0xfc, 5);
    put(video.v2 + 0x20000 + 92, 1), put(video.v2 + 0x60000, 0x480);
    video.v2[0x40000] = 1;
    for (unsigned i = 0; i < 0x8000; ++i)
      video.v2[4 * i] = i & 127;
    for (unsigned i = 0; i < 128; ++i)
      put(video.cram + 2 * (0x480 + i), i * 97 + 99);
    command(0, 9, 0, 0, {0, 0, 0, 0, 319, 223, 0, 0});
    command(1, 10, 0, 0, {});
    command(2, 4, 0xc0, 0x8000, {0, 112, 319, 112, 319, 223, 0, 223});
    command(3, 0x8000, 0, 0, {});
    drawing = drawn(recorder);
    scene = described();
    hardware.next(scene, drawing, false);
    Hardware::Look look;
    look.side = 40;
    CHECK(hardware.draw(1, 400, 224, look) != nullptr, "a hazy layer");
    const auto out = hardware.pixels();
    unsigned wrong = 0, beside = 0;
    for (unsigned y = 0; y < 224; ++y) {
      for (unsigned x = 0; x < 320; ++x)
        for (unsigned k = 0; k < 3; ++k) {
          const int c = static_cast<int>(picture.frame[y][x] >> 8 * k & 255);
          wrong += std::abs((c >= 248 ? 255 : c * 255 / 248) - out[(y * 400 + x + 40) * 4 + k]) > 1;
        }
      for (unsigned x : {2u, 397u})
        beside +=
            (out[(y * 400 + x) * 4] | out[(y * 400 + x) * 4 + 1] | out[(y * 400 + x) * 4 + 2]) != 0;
    }
    CHECK(!wrong, "is the software renderer's");
    CHECK(beside == 224, "a fade covers the sides, where the haze goes on above it");

    // What a mod asks for (ADR 0403): a hidden sprite, one at each edge of the window, and an
    // image where a texture was, stretched over the same corners and turned as the texture is.
    something();
    reg(0x20, 0), reg(0xec, 0), reg(0xac, 0), reg(0xae, 0), reg(0xb4, 0), reg(0xe8, 0);
    command(1, 10, 0, 0, {});
    for (unsigned i = 0; i < 4; ++i) // 20 by 20, side by side
      command(2 + i, i == 3 ? 0x12 : 4, i == 3 ? 0x00e8 : 0x00c0, 0x801f,
              {static_cast<int>(40 * i) + 20, 50, static_cast<int>(40 * i) + 39, 50,
               static_cast<int>(40 * i) + 39, 69, static_cast<int>(40 * i) + 20, 69},
              0x8000, 1 << 8 | 8);
    command(6, 0x8000, 0, 0, {});
    drawing = drawn(recorder);
    scene = described();
    CHECK(drawing->sprites.size() == 4, "four sprites to change");
    auto images = std::make_shared<Images>();
    images->dots = {0, 0, 0xff00ff00, 0xffff0000}; // two dots at 2: green, then blue
    hardware.use(images);
    auto edited = std::make_shared<Drawing>(*drawing);
    edited->sprites[0].flags |= SAT_SPRITE_HIDDEN;
    edited->sprites[1].flags |= SAT_SPRITE_PIN_LEFT;
    edited->sprites[2].flags |= SAT_SPRITE_PIN_RIGHT;
    edited->sprites[3].flags |= SAT_SPRITE_IMAGE;
    edited->sprites[3].clip[6] = 2, edited->sprites[3].clip[7] = 1 << 16 | 2;
    hardware.next(scene, edited, false);
    look = {};
    look.side = 50;
    CHECK(hardware.draw(1, 420, 224, look) != nullptr, "an edited list");
    const auto shown = hardware.pixels();
    const auto at = [&](int x) { // dots of the original picture
      const uint8_t *p = &shown[static_cast<size_t>(60 * 420 + x + 50) * 4];
      return p[0] > 200 && p[1] < 50   ? 'r'
             : p[1] > 200 && p[2] < 50 ? 'g'
             : p[2] > 200 && p[1] < 50 ? 'b'
             : p[0] + p[1] + p[2] < 50 ? '.'
                                       : '?';
    };
    CHECK(at(35) == '.', "a hidden sprite is gone");
    CHECK(at(70) == '.' && at(15) == 'r', "one keeps to the left edge");
    CHECK(at(110) == '.' && at(165) == 'r', "one to the right edge");
    CHECK(at(142) == 'b' && at(157) == 'g', "an image, mirrored as the texture was");

    // A room that ends 20 dots left of the picture and 8 right of it (ADR 0434): its layers and
    // sprites end there, what is pinned to the window does not. The layer has scrolled by three
    // dots since the title noted its position, and once around.
    something();
    command(1, 10, 0, 0, {});
    command(2, 4, 0xc0, 0x801f, {-40, 50, -11, 50, -11, 69, -40, 69}); // beside the picture
    command(3, 4, 0xc0, 0x801f, {10, 80, 39, 80, 39, 99, 10, 99});     // and there once pinned
    command(4, 0x8000, 0, 0, {});
    drawing = drawn(recorder);
    scene = described();
    edited = std::make_shared<Drawing>(*drawing);
    edited->sprites[1].flags |= SAT_SPRITE_PIN_LEFT;
    const int sx = static_cast<int>(scene->line[112].layer[0].sx >> 16);
    const auto room = [&](int layer, int position, int left, int right) {
      something(), drawn(recorder), scene = described();
      const int of[] = {layer, position, left, right};
      std::copy(of, of + 4, scene->room);
      hardware.next(scene, edited, false);
      CHECK(hardware.draw(1, 420, 224, look) != nullptr, "a room");
      const auto dots = hardware.pixels();
      int from = 420, to = -1;
      for (int y = 150; y < 224; ++y)
        for (int x = 0; x < 420; ++x)
          if (const uint8_t *p = &dots[static_cast<size_t>(y * 420 + x) * 4]; p[0] | p[1] | p[2])
            from = std::min(from, x), to = std::max(to, x);
      const auto red = [&](int x, int y) {
        const uint8_t *p = &dots[static_cast<size_t>(y * 420 + x) * 4];
        return p[0] > 200 && p[1] < 50 && p[2] < 50;
      };
      CHECK(red(12, 90) && red(37, 90), "a pinned sprite stays whole");
      return std::array<int, 4>{from, to, red(25, 60), red(35, 60)};
    };
    CHECK((room(0, 0, 0, 0) == std::array<int, 4>{0, 419, 1, 1}), "without one all is filled");
    CHECK((room(1, sx + 1021, sx + 1004, sx + 1352) == std::array<int, 4>{30, 377, 0, 1}),
          "a room ends where the title says");
    CHECK((room(1, sx, sx, sx + 320) == std::array<int, 4>{50, 369, 0, 0}),
          "a room of one screen has nothing beside it");
    CHECK((room(1, sx + 200, 0, 4096) == std::array<int, 4>{50, 369, 0, 0}),
          "nor has a layer that shows something else");
  }
  if (device)
    SDL_DestroyGPUDevice(device);
  SDL_Quit();
  if (!failures)
    std::puts("saturn_hardware_test: ok");
  return failures != 0;
}
