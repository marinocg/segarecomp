// SEG-153-T057 (ADR 0347): synthetic, hermetic fixtures for Genesis VDP shadow/highlight mode (register #12 bit 3).
//
// Every expectation below is written by hand from the documented hardware rules (vdp_render.h, SEG-153-T057 block;
// Plutiedev "Shadow & highlight", Genesis Plus GX make_lut_bg_ste / make_lut_bgobj_ste / palette_init), never read back
// from the renderer: each case states which CRAM entry must be visible and at which intensity (with shadow/highlight on
// and off), and RGB is recomputed here from the CRAM words this file wrote, with the documented 0-14 output levels
// (shadow c, normal 2c, highlight c + 7; level * 255 / 14). No ROM, no commercial data.
#include "frame_export.h"
#include "frame_extension.h"
#include "runtime.h"
#include "vdp_render.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace {
int failures = 0;
void check(bool ok, const char *what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    ++failures;
  }
}
void checkf(bool ok, const char *what, unsigned a, unsigned b) {
  if (!ok) {
    std::printf("FAIL: %s (%u, %u)\n", what, a, b);
    ++failures;
  }
}

enum Intensity : unsigned { N = 0U, S = 0x40U, H = 0x80U };

// Patterns: tile 0 transparent; tile 1 = colour 5; tile 2 = colour 14; tile 3 = colour 15; tile 4 = colour 9.
constexpr unsigned kTileTransparent = 0, kTile5 = 1, kTile14 = 2, kTile15 = 3, kTile9 = 4;
constexpr unsigned kBackdrop = 2U;   // register #7 = 0x02: palette 0, colour 2

struct Scene {
  std::vector<uint8_t> vram = std::vector<uint8_t>(GENESIS_VDP_VRAM_BYTES, 0);
  uint8_t vsram[GENESIS_VDP_VSRAM_BYTES] = {};
  uint8_t cram[GENESIS_VDP_CRAM_BYTES] = {};
  uint16_t regs[GENESIS_VDP_REGISTER_COUNT] = {};
  unsigned sprites = 0;
};

void put16(Scene &s, uint32_t addr, unsigned value) {
  s.vram[addr & 0xFFFFU] = (uint8_t)(value >> 8);
  s.vram[(addr + 1U) & 0xFFFFU] = (uint8_t)value;
}

// CRAM entry i: R = i & 7, G = (i >> 3) & 7, B = (i ^ (i >> 3)) & 7, except the palette extremes: entry 25 (palette 1,
// colour 9) is white (7,7,7) and entry 41 (palette 2, colour 9) is black (0,0,0).
void channels(unsigned i, unsigned c[3]) {
  if (i == 25U) { c[0] = c[1] = c[2] = 7U; return; }
  if (i == 41U) { c[0] = c[1] = c[2] = 0U; return; }
  c[0] = i & 7U;
  c[1] = (i >> 3) & 7U;
  c[2] = (i ^ (i >> 3)) & 7U;
}
void fill_cram(uint8_t cram[GENESIS_VDP_CRAM_BYTES]) {
  for (unsigned i = 0; i < 64U; ++i) {
    unsigned c[3];
    channels(i, c);
    const unsigned word = (c[2] << 9) | (c[1] << 5) | (c[0] << 1);
    cram[i * 2U] = (uint8_t)(word >> 8);
    cram[i * 2U + 1U] = (uint8_t)word;
  }
}

struct Rgb { unsigned r, g, b; };
// The independent output-level model: shadow c, normal 2c, highlight c + 7 on 0..14, scaled linearly to 0..255.
unsigned level(unsigned c, unsigned intensity) { return intensity == S ? c : (intensity == H ? c + 7U : 2U * c); }
Rgb expected_rgb(unsigned entry, unsigned intensity) {
  unsigned c[3];
  channels(entry, c);
  return {level(c[0], intensity) * 255U / 14U, level(c[1], intensity) * 255U / 14U, level(c[2], intensity) * 255U / 14U};
}

void solid_tile(Scene &s, unsigned tile, unsigned color) {
  for (unsigned i = 0; i < 32U; ++i) s.vram[tile * 32U + i] = (uint8_t)((color << 4) | color);
}
unsigned nt_word(unsigned tile, unsigned pal, unsigned prio) { return (prio << 15) | (pal << 13) | (tile & 0x7FFU); }

// Plane A 0xC000, window 0xD000 (unused), Plane B 0xE000, SAT 0xF800, H-scroll 0xFC00, planes 64x32, H40.
void base_scene(Scene &s, bool ste) {
  fill_cram(s.cram);
  s.regs[1] = 0x44;
  s.regs[2] = 0x30;
  s.regs[3] = 0x34;
  s.regs[4] = 0x07;
  s.regs[5] = 0x7C;
  s.regs[7] = kBackdrop;
  s.regs[12] = (uint16_t)(0x81U | (ste ? 0x08U : 0U));
  s.regs[13] = 0x3F;
  s.regs[16] = 0x01;
  solid_tile(s, kTile5, 5);
  solid_tile(s, kTile14, 14);
  solid_tile(s, kTile15, 15);
  solid_tile(s, kTile9, 9);
}
void set_cell(Scene &s, uint32_t base, unsigned col, unsigned row, unsigned word) { put16(s, base + (row * 64U + col) * 2U, word); }

// One 1x1-cell sprite at screen (x, y); sprites are linked in the order they are added (earlier = in front).
void add_sprite(Scene &s, unsigned x, unsigned y, unsigned tile, unsigned pal, unsigned prio) {
  const uint32_t at = 0xF800U + s.sprites * 8U;
  if (s.sprites > 0U) {   // link the previous entry to this one
    const uint32_t prev = 0xF800U + (s.sprites - 1U) * 8U;
    put16(s, prev + 2U, s.sprites);
  }
  put16(s, at, y + 128U);
  put16(s, at + 2U, 0U);   // 1x1, link 0 (end) until a later sprite links on
  put16(s, at + 4U, nt_word(tile, pal, prio));
  put16(s, at + 6U, x + 128U);
  ++s.sprites;
}

struct Layer { unsigned tile, pal, prio; };
struct Case {
  const char *what;
  Layer a, b;
  Layer sprite;          // tile 0 = no sprite
  Layer sprite2;         // a second sprite at the same place, later in link order (tile 0 = none)
  unsigned on_entry, on_intensity;   // expected with shadow/highlight enabled
  unsigned off_entry;                // expected with it disabled (always normal)
};
constexpr Layer none{kTileTransparent, 0, 0};

// clang-format off
const Case kCases[] = {
  {"backdrop, both planes low: shadowed",                          none, none, none, none, kBackdrop, S, kBackdrop},
  {"backdrop, transparent high-priority A: normal",                {0,0,1}, none, none, none, kBackdrop, N, kBackdrop},
  {"backdrop, transparent high-priority B: normal",                none, {0,0,1}, none, none, kBackdrop, N, kBackdrop},
  {"low A: shadowed",                                              {kTile5,0,0}, none, none, none, 5, S, 5},
  {"high A: normal",                                               {kTile5,0,1}, none, none, none, 5, N, 5},
  {"low B alone: shadowed",                                        none, {kTile5,1,0}, none, none, 21, S, 21},
  {"low B under transparent high A: normal",                       {0,0,1}, {kTile5,1,0}, none, none, 21, N, 21},
  {"high B over low A: B normal",                                  {kTile5,0,0}, {kTile9,1,1}, none, none, 25, N, 25},
  {"low sprite alone: shadowed",                                   none, none, {kTile5,2,0}, none, 37, S, 37},
  {"high sprite alone: normal",                                    none, none, {kTile5,2,1}, none, 37, N, 37},
  {"low sprite over transparent high A: sprite normal",            {0,0,1}, none, {kTile5,2,0}, none, 37, N, 37},
  {"low sprite under opaque high A: A normal",                     {kTile5,0,1}, none, {kTile5,2,0}, none, 5, N, 5},
  {"high sprite over high A: sprite normal",                       {kTile5,0,1}, none, {kTile5,2,1}, none, 37, N, 37},
  {"low sprite colour 14 palette 0: never shadowed",               none, none, {kTile14,0,0}, none, 14, N, 14},
  {"low sprite colour 14 palette 1: never shadowed",               none, none, {kTile14,1,0}, none, 30, N, 30},
  {"highlight operator over shadowed low A: normal",               {kTile5,0,0}, none, {kTile14,3,0}, none, 5, N, 62},
  {"highlight operator over normal A (B high): highlight",         {kTile5,0,0}, {0,0,1}, {kTile14,3,0}, none, 5, H, 62},
  {"high highlight operator over high A: highlight",               {kTile5,0,1}, none, {kTile14,3,1}, none, 5, H, 62},
  {"low shadow operator under opaque high A: no effect",           {kTile5,0,1}, none, {kTile15,3,0}, none, 5, N, 5},
  {"high shadow operator over high A: shadowed",                   {kTile5,0,1}, none, {kTile15,3,1}, none, 5, S, 63},
  {"shadow operator over shadowed low A: shadowed once",           {kTile5,0,0}, none, {kTile15,3,0}, none, 5, S, 63},
  {"highlight operator over shadowed backdrop: normal",            none, none, {kTile14,3,0}, none, kBackdrop, N, 62},
  {"highlight operator over normal backdrop: highlight",           {0,0,1}, none, {kTile14,3,1}, none, kBackdrop, H, 62},
  {"shadow operator over normal backdrop: shadowed",               none, {0,0,1}, {kTile15,3,1}, none, kBackdrop, S, 63},
  {"operator in front of a sprite hides it",                       {kTile5,0,0}, none, {kTile14,3,0}, {kTile5,2,1}, 5, N, 62},
  {"sprite in front of an operator is drawn",                      none, none, {kTile5,2,0}, {kTile14,3,0}, 37, S, 37},
  {"palette extreme: white shadowed",                              {kTile9,1,0}, none, none, none, 25, S, 25},
  {"palette extreme: white highlighted",                           {kTile9,1,1}, none, {kTile14,3,1}, none, 25, H, 62},
  {"palette extreme: black highlighted",                           {kTile9,2,1}, none, {kTile14,3,1}, none, 41, H, 62},
};
// clang-format on
constexpr unsigned kCaseCount = sizeof(kCases) / sizeof(kCases[0]);
constexpr unsigned kPerBand = 15U;

// Case k occupies cell column 2 + 2 * (k % kPerBand) of cell row 2 * (k / kPerBand) + 1 (blank cells between cases).
unsigned case_x(unsigned k) { return (2U + 2U * (k % kPerBand)) * 8U; }
unsigned case_y(unsigned k) { return (2U * (k / kPerBand) + 1U) * 8U; }

void build_cases(Scene &s, bool ste) {
  base_scene(s, ste);
  for (unsigned k = 0; k < kCaseCount; ++k) {
    const Case &c = kCases[k];
    const unsigned col = case_x(k) / 8U, row = case_y(k) / 8U;
    set_cell(s, 0xC000U, col, row, nt_word(c.a.tile, c.a.pal, c.a.prio));
    set_cell(s, 0xE000U, col, row, nt_word(c.b.tile, c.b.pal, c.b.prio));
    if (c.sprite.tile != 0U) add_sprite(s, case_x(k), case_y(k), c.sprite.tile, c.sprite.pal, c.sprite.prio);
    if (c.sprite2.tile != 0U) add_sprite(s, case_x(k), case_y(k), c.sprite2.tile, c.sprite2.pal, c.sprite2.prio);
  }
}

std::unique_ptr<GenesisRasterFrameState> uniform_raster(const Scene &s) {
  auto raster = std::make_unique<GenesisRasterFrameState>();
  std::memset(raster.get(), 0, sizeof(*raster));
  for (auto &line : raster->lines) {
    std::memcpy(line.registers, s.regs, sizeof(line.registers));
    std::memcpy(line.cram, s.cram, sizeof(line.cram));
    std::memcpy(line.vsram, s.vsram, sizeof(line.vsram));
  }
  return raster;
}

std::unique_ptr<GenesisFrameArtifact> blank_frame() {
  auto f = std::make_unique<GenesisFrameArtifact>();
  std::memset(f.get(), 0, sizeof(*f));
  return f;
}

bool rgb_at(const GenesisFrameArtifact &f, unsigned x, unsigned y, Rgb *out) {
  uint8_t row[GENESIS_FRAME_MAX_WIDTH * 3];
  if (genesis_vdp_frame_row_rgb888(&f, y, row) != 0) return false;
  *out = {row[x * 3U], row[x * 3U + 1U], row[x * 3U + 2U]};
  return true;
}

// Every pixel of every case cell (8x8) against the hand-written expectation: the pixel byte and its RGB.
void verify_cases(const GenesisFrameArtifact &f, bool ste, unsigned first_row, unsigned last_row, const char *label) {
  for (unsigned k = 0; k < kCaseCount; ++k) {
    const Case &c = kCases[k];
    const unsigned entry = ste ? c.on_entry : c.off_entry;
    const unsigned intensity = ste ? c.on_intensity : N;
    bool bytes_ok = true, rgb_ok = true;
    for (unsigned dy = 0; dy < 8U; ++dy) {
      const unsigned y = case_y(k) + dy;
      if (y < first_row || y > last_row) continue;
      for (unsigned dx = 0; dx < 8U; ++dx) {
        const unsigned x = case_x(k) + dx;
        const unsigned byte = f.pixels[(size_t)y * f.width + x];
        Rgb got{};
        const Rgb want = expected_rgb(entry, intensity);
        bytes_ok = bytes_ok && byte == (entry | intensity);
        rgb_ok = rgb_ok && rgb_at(f, x, y, &got) && got.r == want.r && got.g == want.g && got.b == want.b;
      }
    }
    char what[200];
    std::snprintf(what, sizeof what, "%s [%s]: pixel byte", c.what, label);
    check(bytes_ok, what);
    std::snprintf(what, sizeof what, "%s [%s]: RGB", c.what, label);
    check(rgb_ok, what);
  }
}

void test_case_table() {
  for (int pass = 0; pass < 2; ++pass) {
    const bool ste = pass == 1;
    Scene s;
    build_cases(s, ste);
    auto raster = uniform_raster(s);
    auto frame = blank_frame();
    auto snapshot = blank_frame();
    check(genesis_vdp_produce_frame_raster(s.vram.data(), raster.get(), frame.get()) == 0, "case scene renders");
    check(genesis_vdp_produce_frame(s.vram.data(), s.vsram, s.cram, s.regs, snapshot.get()) == 0, "case scene renders (snapshot)");
    check(std::memcmp(frame.get(), snapshot.get(), sizeof(*frame)) == 0, "snapshot and scanline producers agree byte for byte");
    verify_cases(*frame, ste, 0U, 1000U, ste ? "S/H on" : "S/H off");
    if (!ste) {
      bool all_plain = true;
      for (size_t i = 0; i < (size_t)frame->width * frame->height; ++i) all_plain = all_plain && frame->pixels[i] < 64U;
      check(all_plain, "S/H off: every pixel byte is a plain CRAM index (normal-mode artifacts unchanged)");
    } else {
      // An unused blank cell (both planes transparent, low priority) is shadowed backdrop.
      check(frame->pixels[0] == (kBackdrop | S), "S/H on: untouched backdrop is shadowed");
      // compose_pixel (the per-pixel entry point) agrees with the frame for a highlighted and a shadowed case.
      for (unsigned k : {16U, 19U}) {
        GenesisRgb888 c{};
        const Rgb want = expected_rgb(kCases[k].on_entry, kCases[k].on_intensity);
        check(genesis_vdp_compose_pixel(s.vram.data(), s.vsram, s.cram, s.regs, case_x(k) + 3U, case_y(k) + 3U, &c) == 0 && c.r == want.r && c.g == want.g && c.b == want.b,
              "compose_pixel applies the intensity");
      }
      // The aux layer class of an operator pixel is the class of the plane/backdrop pixel it shows.
      auto aux = std::make_unique<GenesisVdpFrameAux>();
      auto aux_frame = blank_frame();
      check(genesis_vdp_produce_frame_aux(s.vram.data(), s.vsram, s.cram, s.regs, aux_frame.get(), aux.get()) == 0, "aux render");
      check(std::memcmp(aux_frame->pixels, frame->pixels, sizeof(frame->pixels)) == 0, "aux render has identical pixels");
      const unsigned w = frame->width;
      check(aux->layer[(size_t)case_y(15) * w + case_x(15)] == GENESIS_VDP_LAYER_LOW, "highlight operator over low A: layer LOW");
      check(aux->layer[(size_t)case_y(21) * w + case_x(21)] == GENESIS_VDP_LAYER_BACKDROP, "highlight operator over backdrop: layer BACKDROP");
      check(aux->layer[(size_t)case_y(17) * w + case_x(17)] == GENESIS_VDP_LAYER_HIGH, "operator over high A: layer HIGH");
      // The PPM export (original presentation) carries the same intensity.
      std::FILE *tmp = std::tmpfile();
      check(tmp != nullptr && genesis_frame_export_ppm_to_stream(frame.get(), tmp) == GENESIS_FRAME_EXPORT_STATUS_OK, "PPM export of a shadow/highlight frame");
      if (tmp != nullptr) {
        char header[32] = {};
        std::rewind(tmp);
        const unsigned width = frame->width, height = frame->height;
        std::snprintf(header, sizeof header, "P6\n%u %u\n255\n", width, height);
        std::vector<uint8_t> data((size_t)width * height * 3U + std::strlen(header));
        const size_t got = std::fread(data.data(), 1, data.size(), tmp);
        std::fclose(tmp);
        check(got == data.size() && std::memcmp(data.data(), header, std::strlen(header)) == 0, "PPM size/header");
        const unsigned k = 27U;   // white highlighted: (7 + 7) * 255 / 14 = 255
        const size_t at = std::strlen(header) + ((size_t)(case_y(k) + 1U) * width + case_x(k) + 1U) * 3U;
        const Rgb want = expected_rgb(kCases[k].on_entry, H);
        check(got == data.size() && data[at] == want.r && data[at + 1] == want.g && data[at + 2] == want.b && want.r == 255U, "PPM pixel is highlighted white");
      }
    }
  }
}

// Raster change: shadow/highlight switched on from line 12 (inside the first case band, rows 8-15) and the CRAM of the
// lower half replaced; each line uses its own state.
void test_raster_change() {
  Scene off, on;
  build_cases(off, false);
  build_cases(on, true);
  auto raster = uniform_raster(off);
  for (unsigned line = 12U; line < GENESIS_RASTER_MAX_LINES; ++line) std::memcpy(raster->lines[line].registers, on.regs, sizeof(on.regs));
  auto frame = blank_frame();
  check(genesis_vdp_produce_frame_raster(on.vram.data(), raster.get(), frame.get()) == 0, "raster-switched scene renders");
  verify_cases(*frame, false, 0U, 11U, "raster, lines before the switch");
  verify_cases(*frame, true, 12U, 1000U, "raster, lines after the switch");
  // ...and back off again at line 20 (the second band's first rows are normal again).
  for (unsigned line = 20U; line < GENESIS_RASTER_MAX_LINES; ++line) std::memcpy(raster->lines[line].registers, off.regs, sizeof(off.regs));
  check(genesis_vdp_produce_frame_raster(on.vram.data(), raster.get(), frame.get()) == 0, "raster-switched-back scene renders");
  verify_cases(*frame, false, 20U, 1000U, "raster, lines after switching back off");
  // Shadow levels follow a per-line palette change: replace entry 5 from line 14 on.
  auto raster2 = uniform_raster(on);
  const uint16_t new_word = (uint16_t)((1U << 9) | (6U << 5) | (3U << 1));   // B1 G6 R3
  for (unsigned line = 14U; line < GENESIS_RASTER_MAX_LINES; ++line) {
    raster2->lines[line].cram[10] = (uint8_t)(new_word >> 8);
    raster2->lines[line].cram[11] = (uint8_t)new_word;
  }
  check(genesis_vdp_produce_frame_raster(on.vram.data(), raster2.get(), frame.get()) == 0, "palette-switched scene renders");
  Rgb top{}, bottom{};
  const unsigned k = 3U;   // low A colour 5, shadowed
  check(rgb_at(*frame, case_x(k), case_y(k), &top) && rgb_at(*frame, case_x(k), case_y(k) + 7U, &bottom), "palette-switched rows convert");
  const Rgb want_top = expected_rgb(5U, S);
  checkf(top.r == want_top.r && top.g == want_top.g && top.b == want_top.b, "row before the palette change: old colour, shadowed", top.r, want_top.r);
  checkf(bottom.r == 3U * 255U / 14U && bottom.g == 6U * 255U / 14U && bottom.b == 1U * 255U / 14U, "row after the palette change: new colour, shadowed", bottom.r, bottom.g);
}

// Register #0 bit 5 (left-column mask) shows the backdrop at normal intensity even with shadow/highlight on.
void test_left_column_mask() {
  Scene s;
  build_cases(s, true);
  s.regs[0] = 0x20;
  auto frame = blank_frame();
  check(genesis_vdp_produce_frame(s.vram.data(), s.vsram, s.cram, s.regs, frame.get()) == 0, "masked scene renders");
  bool masked = true;
  for (unsigned y = 0; y < frame->height; ++y)
    for (unsigned x = 0; x < 8U; ++x) masked = masked && frame->pixels[(size_t)y * frame->width + x] == kBackdrop;
  check(masked, "left 8 columns: backdrop at normal intensity");
  check(frame->pixels[8] == (kBackdrop | S), "column 8: shadowed backdrop");
}

// Invalid pixel bytes (both intensity bits) are refused by the shared conversion; the decode helper agrees.
void test_invalid_byte() {
  Scene s;
  build_cases(s, true);
  auto frame = blank_frame();
  check(genesis_vdp_produce_frame(s.vram.data(), s.vsram, s.cram, s.regs, frame.get()) == 0, "scene renders");
  frame->pixels[5] = 0xC5;
  uint8_t row[GENESIS_FRAME_MAX_WIDTH * 3];
  check(genesis_vdp_frame_row_rgb888(frame.get(), 0, row) != 0, "a pixel byte with both intensity bits is refused");
  GenesisRgb888 c{};
  check(genesis_vdp_decode_pixel(s.cram, 0xC5, &c) != 0 && genesis_vdp_decode_pixel(s.cram, 0x100, &c) != 0, "decode_pixel refuses invalid bytes");
  check(genesis_vdp_decode_pixel(s.cram, 0x45, &c) == 0 && c.r == expected_rgb(5, S).r, "decode_pixel shadow");
  check(genesis_vdp_shadow_highlight_enabled(s.regs) != 0 && genesis_vdp_shadow_highlight_enabled(nullptr) == 0, "enable bit query");
}

// Widescreen (Level 2 extension): the extension columns obey the same rule as the picture.
int plan_side(void *ctx, unsigned, unsigned, unsigned *side) {
  *side = *static_cast<unsigned *>(ctx);
  return 0;
}
void test_extension() {
  for (int pass = 0; pass < 2; ++pass) {
    Scene s;
    base_scene(s, true);
    // Plane A everywhere: colour 5 palette 0, low priority; Plane B: transparent, priority = pass (normal on pass 1).
    for (unsigned row = 0; row < 32U; ++row)
      for (unsigned col = 0; col < 64U; ++col) {
        set_cell(s, 0xC000U, col, row, nt_word(kTile5, 0, 0));
        set_cell(s, 0xE000U, col, row, nt_word(0, 0, (unsigned)pass));
      }
    auto raster = uniform_raster(s);
    auto native = blank_frame();
    check(genesis_vdp_produce_frame_raster(s.vram.data(), raster.get(), native.get()) == 0, "extension scene renders");
    unsigned side = 32U;
    std::vector<uint8_t> surface(GENESIS_EXT_SURFACE_BYTES, 0xA5);
    GenesisFrameExtension ext{};
    ext.request = 1;
    ext.plan = plan_side;
    ext.plan_ctx = &side;
    ext.pixels = surface.data();
    ext.capacity = surface.size();
    GenesisExtensionResult res{};
    const int rc = genesis_vdp_produce_extension(s.vram.data(), raster.get(), native.get(), &ext, &res);
    check(rc == 0 && (res.status == GENESIS_EXT_AVAILABLE || res.status == GENESIS_EXT_PARTIAL), "extension produced");
    if (rc != 0) continue;
    const Rgb want = expected_rgb(5U, pass == 0 ? S : N);
    bool ok = true;
    for (unsigned y = 0; y < native->height; y += 37U)
      for (unsigned x : {0U, 5U, side - 1U, side + 100U, side + native->width, side + native->width + side - 1U}) {
        const uint8_t *px = surface.data() + (size_t)y * res.pitch + (size_t)x * 3U;
        ok = ok && px[0] == want.r && px[1] == want.g && px[2] == want.b;
      }
    check(ok, pass == 0 ? "extension and picture columns: shadowed" : "extension and picture columns: normal (transparent high B)");
  }
}
} // namespace

int main() {
  test_case_table();
  test_raster_change();
  test_left_column_mask();
  test_invalid_byte();
  test_extension();
  if (failures != 0) {
    std::printf("%d shadow/highlight check(s) failed\n", failures);
    return 1;
  }
  std::printf("genesis_vdp_shadow_highlight_tests: all checks passed\n");
  return 0;
}
