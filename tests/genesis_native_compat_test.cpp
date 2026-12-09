// SEG-124 (ADR 0267): the generic native-patch hook of the extension producer, the work-RAM snapshot timing of the runtime and the public SDK contract.
//
// Project-authored synthetic scenes only (no ROM, no clock). The hook is exercised with a MOCK provider (so the generic code is proven game-independent); no game provider exists in the product; a real
// provider is verified in its own package's tests (the Sonic 1 one lives in the private harness).
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#endif
#include "runtime.h"
#include "segarecomp/patch.hpp"
#include "vdp_render.h"
#include "virtual_sprite.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <vector>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

namespace {
int failures = 0;
void check(bool ok, const char *what) {
  if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}
void checkf(bool ok, const char *what, long a, long b = 0) {
  if (!ok) { std::printf("FAIL: %s (%ld %ld)\n", what, a, b); ++failures; }
}

std::vector<uint8_t> g_surface(GENESIS_EXT_SURFACE_BYTES);
std::vector<uint8_t> g_overlay(GENESIS_COMPAT_OVERLAY_BYTES);
std::vector<uint8_t> g_ram(GENESIS_COMPAT_RAM_BYTES);

struct PlanCtx { unsigned side; };
int plan_fn(void *ctx, unsigned, unsigned, unsigned *side_out) { *side_out = static_cast<PlanCtx *>(ctx)->side; return 0; }

// ---- a small deterministic scene: 64x32 planes, per-line scroll, solid-colour tiles ----------------------------------------
struct Lcg {
  uint32_t s;
  explicit Lcg(uint32_t seed) : s(seed) {}
  uint32_t next() { s = s * 1664525u + 1013904223u; return s >> 8; }
  uint32_t below(uint32_t n) { return next() % n; }
};

struct Scene {
  std::vector<uint8_t> vram = std::vector<uint8_t>(GENESIS_VDP_VRAM_BYTES, 0);
  std::unique_ptr<GenesisRasterFrameState> raster = std::make_unique<GenesisRasterFrameState>();
};

// Tile t (1..15) is a solid tile of palette index t; tile 0 is transparent. Nametables get random words over those tiles.
void build_scene(Scene &sc, uint32_t seed, int hscroll_a = -40, int hscroll_b = -23) {
  Lcg rnd(seed);
  std::memset(sc.raster.get(), 0, sizeof(*sc.raster));
  for (unsigned t = 1; t < 16; ++t)
    for (unsigned i = 0; i < 32; ++i) sc.vram[t * 32 + i] = (uint8_t)(t * 0x11);
  for (uint32_t base : {0xC000u, 0xE000u})
    for (uint32_t i = 0; i < 0x2000; i += 2) {
      const unsigned w = (rnd.below(2) << 15) | (rnd.below(4) << 13) | rnd.below(16);   // priority, palette line, tile 0..15 (no flips)
      sc.vram[base + i] = (uint8_t)(w >> 8);
      sc.vram[base + i + 1] = (uint8_t)w;
    }
  for (unsigned l = 0; l < 224; ++l) {                                  // per-line scroll table at 0xFC00
    const int a = hscroll_a, b = hscroll_b + (int)(l / 8);
    sc.vram[0xFC00 + l * 4] = (uint8_t)((a & 0x3FF) >> 8); sc.vram[0xFC00 + l * 4 + 1] = (uint8_t)a;
    sc.vram[0xFC00 + l * 4 + 2] = (uint8_t)((b & 0x3FF) >> 8); sc.vram[0xFC00 + l * 4 + 3] = (uint8_t)b;
  }
  uint8_t cram[GENESIS_VDP_CRAM_BYTES];
  for (unsigned i = 0; i < 64; ++i) { const unsigned w = ((i * 5 + 3) % 8) << 1 | ((i * 3 + 1) % 8) << 5 | ((i * 7 + 2) % 8) << 9; cram[i * 2] = (uint8_t)(w >> 8); cram[i * 2 + 1] = (uint8_t)w; }
  uint8_t vsram[GENESIS_VDP_VSRAM_BYTES] = {};
  vsram[1] = 0x20; vsram[3] = 0x40;                                      // vertical scroll A = 32, B = 64
  uint16_t regs[GENESIS_VDP_REGISTER_COUNT] = {};
  regs[1] = 0x04; regs[2] = 0x30; regs[3] = 0x34; regs[4] = 0x07; regs[5] = 0x7C; regs[7] = 2; regs[11] = 3; regs[12] = 0x81; regs[13] = 0x3F; regs[16] = 1;
  for (auto &line : sc.raster->lines) {
    std::memcpy(line.registers, regs, sizeof(line.registers));
    std::memcpy(line.cram, cram, sizeof(line.cram));
    std::memcpy(line.vsram, vsram, sizeof(line.vsram));
  }
  sc.raster->has_vram_journal = 1;
  std::memcpy(sc.raster->vram_start, sc.vram.data(), GENESIS_VDP_VRAM_BYTES);
}

// ---- the mock provider --------------------------------------------------------------------------------------------------------
constexpr unsigned kAllCaps = GENESIS_CAP_FRAME_WORK_RAM | GENESIS_CAP_FRAME_VDP | GENESIS_CAP_SCENERY_WORDS | GENESIS_CAP_OVERLAY_RGBA;
struct Mock {
  unsigned accept = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD;
  uint8_t reason = GENESIS_COMPAT_UNSUPPORTED_SCENE;
  int word_mode = 0;               // 0: a fixed solid word; 1: refuse every cell (provider fault); 2: the VDP's own cell (identity)
  uint16_t fixed_word = 5;         // solid tile 5, palette 0, low priority
  const uint8_t *vram = nullptr;
  unsigned prepared = 0, cells = 0, huds = 0;
  const uint8_t *seen_ram = nullptr, *seen_vram = nullptr;
  const GenesisCompatLine *seen_lines = nullptr;
  const GenesisCompatHost *seen_host = nullptr;
  unsigned ovl_w = 12, ovl_h = 9;
  bool bad_overlay = false;
  unsigned layers_n = 0;           // SEG-140-T004: positioned layers the mock supplies
  bool bad_layer_offset = false;
  int bad_layer_index = -1;        // only this descriptor's image leaves the buffer
  unsigned over_count = 0;         // report this many layers (more than the descriptor array holds)
  bool no_fixed = false;           // a layers-only provider
  int placement = -1000;           // ADR 0315: -1000 = declares none; otherwise the left_px the provider asks for
} g_mock;
std::vector<uint8_t> g_layer_buf(GENESIS_COMPAT_LAYER_BYTES);

void mock_prepare(void *state, const GenesisCompatFrame *f, GenesisCompatDecision *out) {
  Mock *m = static_cast<Mock *>(state);
  ++m->prepared;
  m->seen_ram = f->work_ram;
  m->seen_vram = f->vram;
  m->seen_lines = f->lines;
  m->seen_host = f->host;
  out->accepted = m->accept & f->requested;
  out->reason = m->reason;
  if (m->placement != -1000) { out->left_px = m->placement; out->has_left_px = 1; }
}
int mock_word(void *state, unsigned plane, unsigned row, int x, int hscroll, int vscroll, uint16_t *word) {
  Mock *m = static_cast<Mock *>(state);
  ++m->cells;
  if (m->word_mode == 1) return 0;
  if (m->word_mode == 3 && plane == 1) return GENESIS_COMPAT_WORD_GENERIC;   // ADR 0314: plane B is left to the VDP-derived extension
  if (m->word_mode == 4 && plane == 1) return 3;
  if (m->word_mode == 5) return GENESIS_COMPAT_WORD_GENERIC;                  // both planes generic: no authored word at all
  if (m->word_mode == 6 && plane == 0) return GENESIS_COMPAT_WORD_GENERIC;    // plane A generic, plane B answers
  if (m->word_mode == 9) {   // ADR 0353: plane A generic; plane B answers an authored word that depends on the cell and is unrelated to VRAM (priority, palette and solid tile all vary)
    if (plane == 0) return GENESIS_COMPAT_WORD_GENERIC;
    const unsigned cx = (unsigned)(x + 4096) / 8U, cy = (unsigned)((int)row + vscroll + 4096) / 8U;
    *word = (uint16_t)(((cx + cy) % 2U) << 15 | ((cx / 2U + cy) % 4U) << 13 | (1U + (cx * 7U + cy * 3U) % 15U));
    return 1;
  }
  if (m->word_mode == 8 && row < 100U) return GENESIS_COMPAT_WORD_GENERIC;    // generic on the first 100 rows, answers below                               never "generic"
  if (m->word_mode == 2 || m->word_mode == 3 || m->word_mode == 4 || m->word_mode == 6 || m->word_mode == 8) {
    const unsigned px = (unsigned)(x - hscroll) & 511U, py = (unsigned)((int)row + vscroll) & 255U;
    const uint32_t base = plane == 0 ? 0xC000u : 0xE000u;
    const uint32_t a = base + ((py / 8U) * 64U + px / 8U) * 2U;
    *word = (uint16_t)((m->vram[a] << 8) | m->vram[a + 1]);
    return 1;
  }
  *word = m->fixed_word;
  return 1;
}
int mock_hud(void *state, GenesisCompatOverlay *o) {
  Mock *m = static_cast<Mock *>(state);
  ++m->huds;
  if (!m->no_fixed) {
    o->width = (uint16_t)(m->bad_overlay ? GENESIS_COMPAT_OVERLAY_MAX_W + 1 : m->ovl_w);
    o->height = (uint16_t)m->ovl_h;
    if (!m->bad_overlay) for (unsigned i = 0; i < m->ovl_w * m->ovl_h; ++i) { o->rgba[i * 4] = 200; o->rgba[i * 4 + 3] = 255; }
  }
  if (m->layers_n != 0 && o->layer_rgba != nullptr) {   // each layer is 4 x 4 pixels filled with (50 + index)
    for (unsigned i = 0; i < m->layers_n; ++i) {
      GenesisCompatLayer &l = o->layers[i];
      l = GenesisCompatLayer{};
      l.width = 4; l.height = 4; l.anchor = (uint8_t)(i % 9); l.reference = (uint8_t)(i % 2); l.z = (uint8_t)i; l.dx = (int16_t)(i + 1); l.dy = (int16_t)-(int)i;
      const bool bad = m->bad_layer_offset || (int)i == m->bad_layer_index;
      l.offset = bad ? GENESIS_COMPAT_LAYER_BYTES - 8U : i * 64U;
      for (unsigned p = 0; p < 16; ++p) if (!bad) { o->layer_rgba[l.offset + p * 4] = (uint8_t)(50 + i); o->layer_rgba[l.offset + p * 4 + 3] = 255; }
    }
    o->layer_count = m->over_count != 0 ? m->over_count : m->layers_n;
  }
  return 1;
}
GenesisNativeCompat g_provider = {GENESIS_NATIVE_COMPAT_ABI, "synthetic.mock", 1, GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD, mock_prepare, mock_word, mock_hud};

struct Out { int rc; GenesisExtensionResult res; std::vector<uint8_t> surface; };

Out produce(const Scene &sc, GenesisFrameExtension &ext, unsigned side = 39) {
  PlanCtx pc{side};
  auto native = std::make_unique<GenesisFrameArtifact>();
  Out o{};
  if (genesis_vdp_produce_frame_raster(sc.vram.data(), sc.raster.get(), native.get()) != 0) { o.rc = -99; return o; }
  ext.plan = plan_fn; ext.plan_ctx = &pc; ext.producer = genesis_vdp_produce_extension; ext.pixels = g_surface.data(); ext.capacity = g_surface.size(); ext.request = 2;
  std::memset(g_surface.data(), 0xAA, g_surface.size());
  o.rc = genesis_vdp_produce_extension(sc.vram.data(), sc.raster.get(), native.get(), &ext, &o.res);
  if (o.rc == 0) o.surface.assign(g_surface.begin(), g_surface.begin() + (size_t)o.res.pitch * o.res.native_h);
  return o;
}

void attach(GenesisFrameExtension &ext, bool valid = true) {
  ext.compat = &g_provider;
  ext.compat_state = &g_mock;
  ext.compat_components = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD;
  ext.compat_caps = kAllCaps;
  ext.compat_ram = g_ram.data();
  ext.compat_ram_valid = valid ? 1 : 0;
  ext.overlay_rgba = g_overlay.data();
  ext.layer_rgba = nullptr;   // layers are opt-in per adapter (SEG-140-T004)
}

// ---- ADR 0315: the asymmetric placement of the picture inside the planned total ------------------------------------------------------------
// The reference is INDEPENDENT of the placement code: the same frame produced symmetrically with a side large enough to hold either margin (no provider), cropped. The asymmetric
// surface must equal that crop pixel for pixel, class for class, for every placement, with sprites crossing both picture edges.
void put_sprite(Scene &sc, unsigned index, int x, int y, unsigned cells_w, unsigned cells_h, unsigned tile, bool high, bool last, unsigned palette = 0) {
  uint8_t *e = &sc.vram[0xF800 + index * 8];
  const unsigned yy = (unsigned)(y + 128) & 0x3FF, xx = (unsigned)(x + 128) & 0x1FF, attr = ((high ? 1u : 0u) << 15) | ((palette & 3u) << 13) | (tile & 0x7FF);
  e[0] = (uint8_t)(yy >> 8); e[1] = (uint8_t)yy; e[2] = (uint8_t)(((cells_w - 1) << 2) | (cells_h - 1)); e[3] = last ? 0 : (uint8_t)(index + 1);
  e[4] = (uint8_t)(attr >> 8); e[5] = (uint8_t)attr; e[6] = (uint8_t)(xx >> 8); e[7] = (uint8_t)xx;
  std::memcpy(sc.raster->vram_start, sc.vram.data(), GENESIS_VDP_VRAM_BYTES);
}

void asymmetric_placement() {
  Scene sc;
  build_scene(sc, 23);
  put_sprite(sc, 0, -14, 40, 4, 3, 1, false, false);    // crosses the left picture edge
  put_sprite(sc, 1, 320 - 18, 90, 4, 4, 2, true, false);   // crosses the right edge, high priority
  put_sprite(sc, 2, -20, 150, 2, 2, 3, false, false);   // entirely in the left extension
  put_sprite(sc, 3, 330, 20, 2, 2, 4, true, true);      // entirely in the right extension
  constexpr unsigned kSide = 39, kBig = 2 * kSide;
  const size_t cap = (size_t)(320 + 2 * kBig) * 224;
  std::vector<uint8_t> ref_classes(cap, 0xEE), cls(cap, 0xEE);
  g_mock = Mock{}; g_mock.vram = sc.vram.data();
  GenesisFrameExtension refx{}; refx.classes = ref_classes.data(); refx.classes_capacity = cap;
  const Out ref = produce(sc, refx, kBig);   // symmetric, side 78, no provider
  check(ref.rc == 0 && ref.res.side == kBig && ref.res.shift == 0, "asymmetric: the symmetric reference is produced");
  const unsigned W = ref.res.native_w, H = ref.res.native_h;
  const size_t ref_pitch = ref.res.pitch;
  const int placements[] = {0, 1, 20, 38, 39, 40, 58, 77, 78};   // all-right, nearly, intermediate, centred +-1, nearly all-left, all-left
  for (int left : placements) {
    GenesisFrameExtension ext{}; attach(ext); ext.classes = cls.data(); ext.classes_capacity = cap;
    g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD; g_mock.placement = left;
    std::fill(cls.begin(), cls.end(), 0xEE);
    const Out o = produce(sc, ext, kSide);
    char what[160]; std::snprintf(what, sizeof what, "asymmetric %d/%d: produced, total unchanged, shift reported", left, 78 - left);
    check(o.rc == 0 && o.res.side == kSide && o.res.shift == left - (int)kSide && o.res.pitch == (size_t)(W + 2 * kSide) * 3, what);
    bool pix = true, cl = true;
    for (unsigned r = 0; r < H; ++r) {
      pix = pix && std::memcmp(&o.surface[(size_t)r * o.res.pitch], &ref.surface[r * ref_pitch + (size_t)(kBig - (unsigned)left) * 3], (size_t)(W + 2 * kSide) * 3) == 0;
      cl = cl && std::memcmp(&cls[(size_t)r * (W + 2 * kSide)], &ref_classes[(size_t)r * (W + 2 * kBig) + (kBig - (unsigned)left)], W + 2 * kSide) == 0;
    }
    std::snprintf(what, sizeof what, "asymmetric %d/%d: pixels equal the crop of a large symmetric source (sprites crossing both edges)", left, 78 - left);
    check(pix, what);
    std::snprintf(what, sizeof what, "asymmetric %d/%d: winner classes equal the crop", left, 78 - left);
    check(cl, what);
  }
  // a side wider than the symmetric bound: side 600 gives a total of 1200 columns, and one side of the view can hold all of it (> 672). No symmetric reference of that width exists (the bound is 672),
  // so two placements of the same frame are compared: the world columns both show must be identical, sprites included.
  {
    constexpr unsigned kWide = 600, kTotal = 2 * kWide;
    const size_t wcap = (size_t)(320 + kTotal) * 224;
    std::vector<uint8_t> c0(wcap), c1(wcap);
    GenesisFrameExtension e0{}, e1{}; attach(e0); attach(e1);
    e0.classes = c0.data(); e0.classes_capacity = wcap; e1.classes = c1.data(); e1.classes_capacity = wcap;
    g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD; g_mock.placement = 0;
    const Out all_right = produce(sc, e0, kWide);
    g_mock.placement = (int)kTotal;
    const Out all_left = produce(sc, e1, kWide);
    check(all_right.rc == 0 && all_left.rc == 0 && all_right.res.shift == -(int)kWide && all_left.res.shift == (int)kWide, "wide: 0/1200 and 1200/0 are produced");
    bool eq = true;
    const unsigned W2 = all_right.res.native_w, H2 = all_right.res.native_h;
    // world x of surface column c: all_right: c; all_left: c - kTotal. Shared world columns: 0 .. W2 + kTotal - 1 - kTotal = W2 - 1, i.e. the picture only, plus nothing else; compare the picture and the generic columns that coincide
    for (unsigned r = 0; r < H2 && eq; ++r)
      eq = std::memcmp(&all_right.surface[(size_t)r * all_right.res.pitch], &all_left.surface[(size_t)r * all_left.res.pitch + (size_t)kTotal * 3], (size_t)W2 * 3) == 0 &&
           std::memcmp(&c0[(size_t)r * (W2 + kTotal)], &c1[(size_t)r * (W2 + kTotal) + kTotal], W2) == 0;
    check(eq, "wide: the picture columns and their winner classes are identical in both extreme placements");
    g_mock.placement = 700;
    GenesisFrameExtension e2{}; attach(e2);
    const Out mid = produce(sc, e2, kWide);
    bool mid_eq = true;   // the middle placement (700 / 500) shares world columns -500 .. 819 with all_left?? no: compare against all_right (world 0..): mid column c is world c - 700
    for (unsigned r = 0; r < H2 && mid_eq; ++r)   // world columns 0 .. W2 + 499 are in both mid (columns 700 ..) and all_right (columns 0 ..)
      mid_eq = std::memcmp(&mid.surface[((size_t)r * mid.res.pitch / 3 + 700) * 3], &all_right.surface[(size_t)r * all_right.res.pitch], (size_t)(W2 + 499) * 3) == 0;
    check(mid.rc == 0 && mid.res.shift == 100 && mid_eq, "wide: the 700/500 placement shows the same world columns as 0/1200 where they overlap");
  }
  // a placement that is missing, out of range, or declared by a frame the provider did not accept is exactly the centred layout
  GenesisFrameExtension cx{}; g_mock = Mock{}; g_mock.vram = sc.vram.data();
  const Out centred = produce(sc, cx, kSide);
  struct Bad { int left; unsigned accept; const char *what; } bad[] = {
      {-1, GENESIS_COMPAT_HUD, "negative"}, {79, GENESIS_COMPAT_HUD, "one past the total"}, {1 << 30, GENESIS_COMPAT_HUD, "huge"}, {-1000, GENESIS_COMPAT_HUD, "none declared"}, {20, 0, "frame not accepted"}};
  for (const Bad &b : bad) {
    GenesisFrameExtension ext{}; attach(ext);
    g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = b.accept; g_mock.placement = b.left;
    const Out o = produce(sc, ext, kSide);
    char what[160]; std::snprintf(what, sizeof what, "placement %s: the centred layout, byte for byte", b.what);
    check(o.rc == 0 && o.res.shift == 0 && o.surface == centred.surface, what);
  }
  // framing without scenery: a provider whose verdict is OK but that accepts no component (generic scenery, nothing else to deliver) is still framed, and claims nothing
  {
    GenesisFrameExtension ext{}; attach(ext);
    g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = 0; g_mock.reason = GENESIS_COMPAT_OK; g_mock.placement = 20;
    const Out o = produce(sc, ext, kSide);
    check(o.rc == 0 && o.res.shift == 20 - (int)kSide && o.res.compat_accepted == 0 && o.res.authored == 0 && o.res.compat_reason == GENESIS_COMPAT_OK, "framing-only: the placement is applied, no component is accepted, nothing is authored");
    g_mock.reason = GENESIS_COMPAT_UNSUPPORTED_SCENE;
    GenesisFrameExtension e2{}; attach(e2);
    const Out o2 = produce(sc, e2, kSide);
    check(o2.rc == 0 && o2.res.shift == 0, "a declined verdict (not OK) never frames");
  }
  // the same placement presented under a different plan is validated against THAT plan, never reused: a placement valid for 39 is out of range for a total of 20
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD; g_mock.placement = 60;
    const Out o = produce(sc, ext, 10);
    check(o.rc == 0 && o.res.side == 10 && o.res.shift == 0, "a placement larger than the CURRENT plan's total is the centred layout");
  }
}

// ---- ADR 0353, an independent oracle for the top band. A window that owns every column of a line IS that line's Plane A: the VDP draws it in Plane A's place, with its own priority bit, under the
// same sprite, Plane B, shadow/highlight and left-column rules. So the expected frame of a band placed at `left` is the same scene WITHOUT the window, whose Plane A shows the window's tiles on the band
// lines, scrolled so that surface column X shows window column X - side (the centred position), produced centred with a side large enough for every placement and cropped at the placement. Nothing in
// the expectation comes from the band code: it is the ordinary producer on an ordinary Plane A scene.
struct BandVariant { const char *name; bool ste, left_blank, authored_b, bottom; };
constexpr unsigned kBandSide = 39, kBandBig = 78, kBandRows = 40, kBottomRows = 24;

void band_scene(Scene &sc, const BandVariant &v, bool window, int ref_left) {
  build_scene(sc, 57);
  Lcg rnd(91);
  std::vector<uint16_t> win(40 * 8);   // 5 top rows, 3 bottom rows; mixed priority and palette, a third transparent
  for (auto &w : win) w = (uint16_t)((rnd.below(2) << 15) | (rnd.below(4) << 13) | (rnd.below(3) == 0 ? 0u : 1u + rnd.below(15)));
  auto put_word = [&sc](uint32_t a, uint16_t w) { sc.vram[a] = (uint8_t)(w >> 8); sc.vram[a + 1] = (uint8_t)w; };
  if (window) {
    for (unsigned cy = 0; cy < 5; ++cy)
      for (unsigned cx = 0; cx < 40; ++cx) put_word(0xD000 + (cy * 64 + cx) * 2, win[cy * 40 + cx]);
  } else {   // lines 0..39 show Plane A cell rows 4..8 (vertical scroll 32): the window's tiles in plane columns 0..39, nothing in 40..63; those lines scroll Plane A by side - left
    for (unsigned cy = 0; cy < 5; ++cy)
      for (unsigned cx = 0; cx < 64; ++cx) put_word(0xC000 + ((cy + 4) * 64 + cx) * 2, cx < 40 ? win[cy * 40 + cx] : 0);
    const int h = (int)kBandSide - ref_left;
    for (unsigned l = 0; l < kBandRows; ++l) put_word(0xFC00 + l * 4, (uint16_t)(h & 0x3FF));
  }
  if (v.bottom)   // a bottom window band (lines 200..223) in both scenes: the ADR 0318 band, unchanged by the top one
    for (unsigned cy = 25; cy < 28; ++cy)
      for (unsigned cx = 0; cx < 40; ++cx) put_word(0xD000 + (cy * 64 + cx) * 2, win[(cy - 20) * 40 + cx]);
  put_sprite(sc, 0, -20, 6, 4, 3, 3, false, false);       // crosses the left picture edge on band rows, low priority
  put_sprite(sc, 1, 300, 20, 4, 4, 4, true, false);       // crosses the right edge and the band's last row, high priority
  put_sprite(sc, 2, 150, 30, 3, 2, 6, true, false);       // inside the picture across the band boundary, high
  put_sprite(sc, 3, 100, 0, 2, 2, 7, false, false);       // inside, low
  put_sprite(sc, 4, 350, 8, 2, 2, 8, false, false);       // wholly in the right margin
  put_sprite(sc, 5, -60, 12, 2, 2, 5, true, false);       // wholly in the left margin, high
  put_sprite(sc, 6, 200, 10, 2, 1, 14, false, false, 3);  // palette 3 entries 14 / 15: the highlight and shadow operators when shadow/highlight is on
  put_sprite(sc, 7, -6, 26, 2, 1, 14, true, false, 3);    // the same operators across the left edge, high
  put_sprite(sc, 8, 3, 2, 1, 2, 9, false, true);          // in the leftmost 8 columns (blanked when the left column is)
  for (auto &line : sc.raster->lines) {
    if (v.ste) line.registers[12] |= 0x08;
    if (v.left_blank) line.registers[0] |= 0x20;
  }
  for (unsigned l = 0; l < 224; ++l) sc.raster->lines[l].registers[18] = (uint16_t)(v.bottom && l >= 200 ? 0x80 | 25 : (window ? 5 : 0));
  std::memcpy(sc.raster->vram_start, sc.vram.data(), GENESIS_VDP_VRAM_BYTES);
}

// One placement of one variant against the oracle: every pixel of every row, and the winner class of every extension column. Returns the number of mismatches.
unsigned band_against_oracle(const BandVariant &v, int left) {
  const size_t cap = (size_t)(320 + 2 * kBandBig) * 224;
  std::vector<uint8_t> ref_cls(cap, 0xEE), cls(cap, 0xEE);
  Scene ref_sc, sc;
  band_scene(ref_sc, v, false, left);
  band_scene(sc, v, true, left);
  GenesisFrameExtension rx{}; rx.classes = ref_cls.data(); rx.classes_capacity = cap;
  if (v.authored_b) attach(rx);
  g_mock = Mock{}; g_mock.vram = ref_sc.vram.data(); g_mock.word_mode = 9;
  const Out ref = produce(ref_sc, rx, kBandBig);
  GenesisFrameExtension ext{}; attach(ext); ext.classes = cls.data(); ext.classes_capacity = cap;
  g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.word_mode = 9; g_mock.placement = left;
  g_mock.accept = v.authored_b ? (GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD) : GENESIS_COMPAT_HUD;
  const Out o = produce(sc, ext, kBandSide);
  char what[200];
  std::snprintf(what, sizeof what, "band oracle %s %d/%d: produced, placed, the bands reported", v.name, left, 78 - left);
  const bool shape = ref.rc == 0 && o.rc == 0 && ref.res.top_band_rows == 0 && o.res.shift == left - (int)kBandSide &&
                     o.res.top_band_rows == (left == (int)kBandSide ? 0u : kBandRows) && o.res.hud_rows == (v.bottom ? kBottomRows : 0u) && ref.res.hud_rows == o.res.hud_rows;
  check(shape, what);
  if (!shape) return 1;
  const unsigned W = o.res.native_w, H = o.res.native_h, T = W + 2 * kBandSide;
  unsigned bad = 0, bad_cls = 0;
  for (unsigned r = 0; r < H; ++r)
    for (unsigned X = 0; X < T; ++X) {
      const uint8_t *want = &ref.surface[(size_t)r * ref.res.pitch + (size_t)(kBandBig - (unsigned)left + X) * 3];
      if (std::memcmp(want, &o.surface[(size_t)r * o.res.pitch + (size_t)X * 3], 3) != 0) {
        if (bad == 0) std::printf("  band oracle %s %d: first pixel mismatch row %u column %u\n", v.name, left, r, X);
        ++bad;
      }
      const bool margin = X < (unsigned)left || X >= (unsigned)left + W;
      if (margin && cls[(size_t)r * T + X] != ref_cls[(size_t)r * (W + 2 * kBandBig) + kBandBig - (unsigned)left + X]) {
        if (bad_cls == 0) std::printf("  band oracle %s %d: first class mismatch row %u column %u\n", v.name, left, r, X);
        ++bad_cls;
      }
    }
  {   // the sprite accounting: the oracle scene produced at the SAME placement (no window, so no band: the ordinary per-column path) shows the same surface and counts the same visible sprite
      // pixels beside the picture (shadow/highlight operators excluded) as the recomposed band
    GenesisFrameExtension px{}; attach(px);
    g_mock = Mock{}; g_mock.vram = ref_sc.vram.data(); g_mock.word_mode = 9; g_mock.placement = left;
    g_mock.accept = v.authored_b ? (GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD) : GENESIS_COMPAT_HUD;
    const Out placed = produce(ref_sc, px, kBandSide);
    std::snprintf(what, sizeof what, "band oracle %s %d/%d: the same surface and sprite-pixel count as the window-as-Plane-A scene at the same placement", v.name, left, 78 - left);
    checkf(placed.rc == 0 && placed.res.top_band_rows == 0 && placed.surface == o.surface && placed.res.sprite_pixels == o.res.sprite_pixels && o.res.sprite_pixels > 0, what,
           (long)o.res.sprite_pixels, (long)placed.res.sprite_pixels);
  }
  std::snprintf(what, sizeof what, "band oracle %s %d/%d: every pixel equals the window-as-Plane-A frame cropped at the placement", v.name, left, 78 - left);
  checkf(bad == 0, what, (long)bad);
  std::snprintf(what, sizeof what, "band oracle %s %d/%d: every extension winner class equals the oracle's", v.name, left, 78 - left);
  checkf(bad_cls == 0, what, (long)bad_cls);
  return bad + bad_cls;
}

void top_window_band_oracle() {
  const BandVariant plain{"plain", false, false, false, false};
  for (int left = 0; left <= 78; ++left) band_against_oracle(plain, left);   // every legal placement of the 16:9 total, centred included
  const BandVariant variants[] = {{"shadow/highlight", true, false, false, false}, {"left column blank", false, true, false, false},
                                  {"authored plane B", false, false, true, false}, {"with a bottom band", false, false, false, true},
                                  {"everything", true, true, true, true}};
  for (const BandVariant &v : variants)
    for (int left : {0, 1, 8, 20, 38, 39, 40, 70, 77, 78}) band_against_oracle(v, left);
  {   // the authored words really differ from the VRAM sample beside the picture on the band rows (otherwise the authored variant would prove nothing)
    Scene sc;
    band_scene(sc, variants[2], true, 0);
    GenesisFrameExtension a{}; attach(a);
    g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.word_mode = 9; g_mock.placement = 0;
    const Out authored = produce(sc, a, kBandSide);
    GenesisFrameExtension g{}; attach(g);
    g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.word_mode = 9; g_mock.placement = 0; g_mock.accept = GENESIS_COMPAT_HUD;
    const Out generic = produce(sc, g, kBandSide);
    unsigned differ = 0;
    for (unsigned r = 0; authored.rc == 0 && generic.rc == 0 && r < kBandRows; ++r)
      differ += std::memcmp(&authored.surface[(size_t)r * authored.res.pitch + 320 * 3], &generic.surface[(size_t)r * generic.res.pitch + 320 * 3], 78 * 3) != 0;
    checkf(differ > 0, "band oracle: the authored Plane B words differ from the generic sample on the band rows beside the picture", (long)differ);
  }
  {   // the bounded fallback for a provider that can submit virtual sprites: nothing is recomposed, so at every placement the band rows are the window at its NATIVE position over the placed
      // scenery, exactly the window-as-Plane-A scene with Plane A unscrolled (left = side) at the same placement; the winner classes the compositor reads describe that same composition
    static GenesisVirtualSpriteSet set;
    for (unsigned accept : {GENESIS_COMPAT_HUD | GENESIS_COMPAT_SPRITES, GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_SPRITES})   // per provider, not per frame: a frame without the HUD component keeps the same layout
    for (int left : {0, 20, 38, 40, 78}) {
      const size_t cap = (size_t)(320 + 2 * kBandSide) * 224;
      std::vector<uint8_t> c_v(cap, 0xEE), c_r(cap, 0xEE);
      Scene sc, ref_sc;
      band_scene(sc, plain, true, 0);
      band_scene(ref_sc, plain, false, (int)kBandSide);
      GenesisFrameExtension ext{}; attach(ext); ext.classes = c_v.data(); ext.classes_capacity = cap;
      ext.compat_components |= GENESIS_COMPAT_SPRITES; ext.vsprite_set = &set;
      g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = accept; g_mock.placement = left;
      const Out o = produce(sc, ext, kBandSide);
      GenesisFrameExtension rx{}; attach(rx); rx.classes = c_r.data(); rx.classes_capacity = cap;
      g_mock = Mock{}; g_mock.vram = ref_sc.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD | (accept & GENESIS_COMPAT_SCENERY); g_mock.placement = left;
      const Out r = produce(ref_sc, rx, kBandSide);
      char what[200];
      std::snprintf(what, sizeof what, "band oracle, virtual-sprite provider %d/%d, accepted %#x: no band; the window at its native position over the placed scenery, pixels and classes", left, 78 - left, accept);
      check(o.rc == 0 && r.rc == 0 && o.res.shift == left - (int)kBandSide && o.res.top_band_rows == 0 && r.res.top_band_rows == 0 && o.surface == r.surface && c_v == c_r &&
                o.res.sprite_pixels == r.res.sprite_pixels, what);
    }
  }
  {   // a window that owns only part of the top rows is not a band: the picture is only placed. The window is the union of the vertical (register 18) and horizontal (register 17) regions, so
      // a partial-width window on the top lines is a horizontal region there (the left 20 cells, or the cells from 20 to the right edge) with no vertical one.
    for (uint16_t r17 : {(uint16_t)0x0A, (uint16_t)0x8A}) {
      Scene sc;
      band_scene(sc, plain, true, 0);
      for (unsigned l = 0; l < 224; ++l) { sc.raster->lines[l].registers[18] = 0; sc.raster->lines[l].registers[17] = l < kBandRows ? r17 : 0; }
      GenesisFrameExtension ext{}; attach(ext);
      g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD; g_mock.placement = 0;
      const Out o = produce(sc, ext, kBandSide);
      check(o.rc == 0 && o.res.shift == -(int)kBandSide && o.res.top_band_rows == 0, r17 == 0x0A ? "a left partial-width top window is not a band" : "a right partial-width top window is not a band");
    }
  }
}

// ---- ADR 0353: a full-width window band at the top stays at the centre of the planned total while the picture is placed ------------------------------------------------
// Independent reference: Plane A is transparent everywhere, so the frame without its window is Plane B + sprites; that frame produced symmetrically with a large side and cropped is the placed
// scenery. Every band pixel must be the window tile's colour where the centred window is opaque (all window tiles are high priority, all sprites low), else that crop; every other pixel the crop.
void top_window_band() {
  constexpr unsigned kSide = 39, kBig = 2 * kSide, kBand = 40;
  Scene with, without;
  for (Scene *sc : {&with, &without}) {
    build_scene(*sc, 31);
    for (uint32_t i = 0; i < 0x2000; ++i) sc->vram[0xC000 + i] = 0;   // Plane A transparent
    put_sprite(*sc, 0, -12, 10, 4, 3, 6, false, false);   // low-priority sprites crossing the band rows and both picture edges
    put_sprite(*sc, 1, 300, 24, 4, 2, 7, false, false);
    put_sprite(*sc, 2, 150, 60, 2, 2, 8, false, true);
  }
  // the window: 5 cell rows at the top (register 18 = 5), table at 0xD000 (register 3 = 0x34, H40); tile words: every third cell opaque (solid tile 9 or 11, palette line 1 or 2), all high priority
  for (unsigned cy = 0; cy < 5; ++cy)
    for (unsigned cx = 0; cx < 40; ++cx) {
      const unsigned w = (cx + cy) % 3 == 0 ? (0x8000u | ((1u + cx % 2u) << 13) | (cx % 2u ? 11u : 9u)) : 0u;
      with.vram[0xD000 + (cy * 64 + cx) * 2] = (uint8_t)(w >> 8);
      with.vram[0xD000 + (cy * 64 + cx) * 2 + 1] = (uint8_t)w;
    }
  for (auto &line : with.raster->lines) line.registers[18] = 5;
  std::memcpy(with.raster->vram_start, with.vram.data(), GENESIS_VDP_VRAM_BYTES);
  g_mock = Mock{}; g_mock.vram = without.vram.data();
  GenesisFrameExtension refx{};
  const Out ref = produce(without, refx, kBig);
  check(ref.rc == 0 && ref.res.top_band_rows == 0, "top band: the reference (no window, centred) is produced and has no band");
  const unsigned W = ref.res.native_w, H = ref.res.native_h;
  for (int left : {0, 1, 20, 38, 40, 77, 78}) {
    GenesisFrameExtension ext{}; attach(ext);
    g_mock = Mock{}; g_mock.vram = with.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD; g_mock.placement = left;
    const Out o = produce(with, ext, kSide);
    char what[160];
    std::snprintf(what, sizeof what, "top band %d/%d: produced, placed, the 40 band rows reported", left, 78 - left);
    check(o.rc == 0 && o.res.shift == left - (int)kSide && o.res.top_band_rows == kBand, what);
    if (o.rc != 0) continue;
    unsigned bad = 0, window_px = 0;
    for (unsigned r = 0; r < H; ++r)
      for (unsigned X = 0; X < W + 2 * kSide; ++X) {
        uint8_t want[3];
        std::memcpy(want, &ref.surface[(size_t)r * ref.res.pitch + (size_t)(kBig - (unsigned)left + X) * 3], 3);
        const int wx = (int)X - (int)kSide;
        if (r < kBand && wx >= 0 && wx < (int)W) {
          const unsigned cx = (unsigned)wx / 8, cy = r / 8;
          if ((cx + cy) % 3 == 0) { genesis_native_compat_host()->cram_rgb(with.raster->lines[r].cram, (1u + cx % 2u) * 16u + (cx % 2u ? 11u : 9u), want); ++window_px; }
        }
        if (std::memcmp(want, &o.surface[(size_t)r * o.res.pitch + (size_t)X * 3], 3) != 0) {
          if (bad == 0) std::printf("  top band %d: first mismatch row %u column %u\n", left, r, X);
          ++bad;
        }
      }
    std::snprintf(what, sizeof what, "top band %d/%d: window at the centre, scenery and sprites at the placement, every other row the placed crop", left, 78 - left);
    checkf(bad == 0 && window_px > 0, what, (long)bad);
  }
  {   // a provider's own Plane B words beside the picture survive the recomposition: the band rows are those of the same frame without its window (same provider words, same placement),
      // with the centred window's opaque tiles laid over them. The provider answers every cell with a solid word (tile 5, low priority), which the generic sample never gives.
    for (int left : {0, 20, 78}) {
      GenesisFrameExtension wx{}; attach(wx);
      g_mock = Mock{}; g_mock.vram = with.vram.data(); g_mock.placement = left;
      const Out o = produce(with, wx, kSide);
      GenesisFrameExtension nx{}; attach(nx);
      g_mock = Mock{}; g_mock.vram = without.vram.data(); g_mock.placement = left;
      const Out r = produce(without, nx, kSide);
      char what[160];
      std::snprintf(what, sizeof what, "top band %d with provider words: both produced and placed, the band reported", left);
      check(o.rc == 0 && r.rc == 0 && o.res.shift == left - (int)kSide && o.res.top_band_rows == kBand && r.res.top_band_rows == 0, what);
      if (o.rc != 0 || r.rc != 0) continue;
      unsigned bad = 0, beside = 0;
      for (unsigned r0 = 0; r0 < kBand; ++r0)
        for (unsigned X = 0; X < W + 2 * kSide; ++X) {
          uint8_t want[3];
          std::memcpy(want, &r.surface[(size_t)r0 * r.res.pitch + (size_t)X * 3], 3);
          const int wx0 = (int)X - (int)kSide;
          if (wx0 >= 0 && wx0 < (int)W && ((unsigned)wx0 / 8 + r0 / 8) % 3 == 0) {
            const unsigned cx = (unsigned)wx0 / 8;
            genesis_native_compat_host()->cram_rgb(with.raster->lines[r0].cram, (1u + cx % 2u) * 16u + (cx % 2u ? 11u : 9u), want);
          } else if (wx0 >= 0 && wx0 < (int)W && (X < (unsigned)left || X >= (unsigned)left + W)) {
            ++beside;
          }
          if (std::memcmp(want, &o.surface[(size_t)r0 * o.res.pitch + (size_t)X * 3], 3) != 0) {
            if (bad == 0) std::printf("  top band %d words: first mismatch row %u column %u\n", left, r0, X);
            ++bad;
          }
        }
      std::snprintf(what, sizeof what, "top band %d with provider words: the provider's Plane B words are kept beside the picture under the centred window", left);
      checkf(bad == 0 && (left == (int)kSide || beside > 0), what, (long)bad);
    }
  }
  {   // a provider that can submit virtual sprites keeps the band at the placement (the compositor draws them over the native picture there): nothing is recomposed
    static GenesisVirtualSpriteSet set;
    GenesisFrameExtension ext{}; attach(ext);
    ext.compat_components |= GENESIS_COMPAT_SPRITES; ext.vsprite_set = &set;
    g_mock = Mock{}; g_mock.vram = with.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD | GENESIS_COMPAT_SPRITES; g_mock.placement = 0;
    const Out o = produce(with, ext, kSide);
    GenesisFrameExtension px{}; attach(px);
    g_mock = Mock{}; g_mock.vram = with.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD; g_mock.placement = 0;
    const Out band = produce(with, px, kSide);
    check(o.rc == 0 && o.res.shift == -(int)kSide && o.res.top_band_rows == 0 && band.res.top_band_rows == kBand,
          "top band with a virtual-sprite provider: placed, not recomposed (the same frame without that path is)");
  }
  {   // centred: nothing is recomposed, the band is not reported and the surface is the plain production
    GenesisFrameExtension ext{}; attach(ext);
    g_mock = Mock{}; g_mock.vram = with.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD; g_mock.placement = (int)kSide;
    const Out o = produce(with, ext, kSide);
    GenesisFrameExtension cx{}; g_mock = Mock{}; g_mock.vram = with.vram.data();
    const Out plain = produce(with, cx, kSide);
    check(o.rc == 0 && o.res.shift == 0 && o.res.top_band_rows == 0 && o.surface == plain.surface, "top band centred: not reported, byte for byte the plain production");
  }
  {   // a window over the whole picture is not a band
    Scene full; build_scene(full, 31);
    for (auto &line : full.raster->lines) line.registers[18] = 0x1F;
    GenesisFrameExtension ext{}; attach(ext);
    g_mock = Mock{}; g_mock.vram = full.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD; g_mock.placement = 0;
    const Out o = produce(full, ext, kSide);
    check(o.rc == 0 && o.res.top_band_rows == 0, "a window covering the whole picture is not a top band");
  }
}

// SEG-152-T002 (ADR 0320 decision 4): what ABI 1 does today for a frame without a VRAM journal. The provider is STILL called and its HUD is STILL delivered; it receives the producer's own
// end-of-frame VRAM (not the frame-start copy `raster->vram_start`), and only the authored-scenery credit is withheld (GENESIS_EXT_FLAG_NO_VRAM_JOURNAL). The exact-frame contract must therefore not decline
// such a frame wholesale: it hands the same host-owned VRAM with an explicit "not frame-start" marker.
void non_journaled_frame() {
  Scene sc;
  build_scene(sc, 77);
  sc.raster->has_vram_journal = 0;
  std::vector<uint8_t> later = sc.vram;   // the producer's input VRAM (what the runtime hands it) differs from the frame-start copy: mark a byte unmistakably
  later[0x100] = 0x5A;
  sc.raster->vram_start[0x100] = 0x00;
  GenesisFrameExtension ext{}; attach(ext);
  g_mock = Mock{}; g_mock.vram = later.data();
  Scene use; use.vram = later; build_scene(use, 77); use.vram = later; use.raster->has_vram_journal = 0; std::memcpy(use.raster->vram_start, sc.vram.data(), GENESIS_VDP_VRAM_BYTES); use.raster->vram_start[0x100] = 0x00;
  const Out o = produce(use, ext);
  check(o.rc == 0 && g_mock.prepared == 1, "no VRAM journal: the provider is still called");
  check(g_mock.seen_vram == use.vram.data(), "no VRAM journal: the provider receives the producer's own VRAM, not the frame-start copy");
  check((o.res.flags & GENESIS_EXT_FLAG_NO_VRAM_JOURNAL) != 0U, "no VRAM journal: the extension result records it");
  check(o.res.overlay_w == 12 && o.res.overlay_h == 9 && g_mock.huds == 1, "no VRAM journal: the HUD is still delivered");
  check(o.res.authored == 0 && o.res.authored_row_count == 0, "no VRAM journal: authored-scenery credit is withheld");
}

void generic_hook() {
  Scene sc;
  build_scene(sc, 11);
  g_mock = Mock{};
  g_mock.vram = sc.vram.data();
  // baseline: no provider
  GenesisFrameExtension plain{};
  const Out base = produce(sc, plain);
  check(base.rc == 0 && base.res.compat_accepted == 0 && base.res.authored == 0 && base.res.overlay_w == 0, "no provider: nothing compat in the result");
  const unsigned side = base.res.side, W = base.res.native_w, H = base.res.native_h;
  const size_t pitch = base.res.pitch;
  auto centre_equal = [&](const Out &a, const Out &b) {
    for (unsigned r = 0; r < H; ++r)
      if (std::memcmp(&a.surface[r * pitch + side * 3], &b.surface[r * pitch + side * 3], (size_t)W * 3) != 0) return false;
    return true;
  };
  // provider serving a fixed solid word: every side pixel is that tile's colour; the native centre is untouched
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data();
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.res.compat_accepted == (GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD) && o.res.compat_reason == 0, "accepted frame: components reported");
    check(centre_equal(o, base), "accepted frame: the native centre is byte-identical to the generic frame");
    // the left strip must differ from the generic one (the provider replaced the wrapped nametable) and be one colour per line
    bool differs = false, one_colour = true;
    for (unsigned r = 0; r < H; ++r) {
      for (unsigned i = 1; i < side; ++i) one_colour = one_colour && std::memcmp(&o.surface[r * pitch], &o.surface[r * pitch + i * 3], 3) == 0 && std::memcmp(&o.surface[r * pitch + (side + W) * 3], &o.surface[r * pitch + (side + W + i) * 3], 3) == 0;
      differs = differs || std::memcmp(&o.surface[r * pitch], &base.surface[r * pitch], (size_t)side * 3) != 0;
    }
    check(differs && one_colour, "accepted frame: the side columns are the provider's cells, not the wrapped nametable");
    check(o.res.authored == 1, "accepted frame with scenery and no degradation is authored");
    check(o.res.overlay_w == 12 && o.res.overlay_h == 9 && g_mock.huds == 1, "the HUD overlay is reported with its size");
    check(g_mock.cells > 0 && g_mock.prepared == 1, "prepare once per frame, cells only for off-screen columns");
    // the provider is asked for exactly the off-screen columns: 2 planes x 2 sides x side x H cells
    checkf(g_mock.cells == 2u * 2u * side * H, "cell calls = planes x sides x side x rows", g_mock.cells, 2u * 2u * side * H);
    // identity words (the VDP's own cell at the same plane coordinates) reproduce the generic frame
    GenesisFrameExtension ext2{}; attach(ext2); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.word_mode = 2;
    const Out same = produce(sc, ext2);
    check(same.rc == 0 && same.surface == base.surface, "a provider returning the VDP's own cells reproduces the generic frame byte for byte");
  }
  // ADR 0314: a plane the provider leaves to the VDP-derived extension is not a failure; the other plane is served normally
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.word_mode = 3;   // plane A: the VDP's own words; plane B: GENERIC
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.surface == base.surface && o.res.compat_reason == 0 && o.res.authored == 1, "a plane left to the generic extension: no failure, the frame equals the generic one and stays authored");
    checkf(g_mock.cells == 2u * 2u * side * H, "a plane left to the generic extension: the provider is still asked for both planes", g_mock.cells, 2u * 2u * side * H);
    GenesisFrameExtension ext2{}; attach(ext2); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.word_mode = 4;   // plane B answers with an undefined result
    const Out bad = produce(sc, ext2);
    check(bad.rc == 0 && bad.surface == base.surface && bad.res.compat_reason == GENESIS_COMPAT_FAULT && bad.res.authored == 0, "an undefined answer is an unanswered cell: generic fallback and a failed scenery claim");
  }
  // ADR 0314 provenance: whole-frame `authored` and the row provenance are earned only by words the provider actually supplied, never by the absence of failures
  {
    struct Case { int mode; const char *what; bool authored; bool rows_all; bool rows_none; bool fault; bool generic_surface; };
    const Case cases[] = {
        {2, "both planes authored (the VDP's own words)", true, true, false, false, true},
        {3, "plane A authored, plane B generic", true, true, false, false, true},
        {6, "plane A generic, plane B authored", true, true, false, false, true},
        {5, "both planes generic: no authored word, no credit", false, false, true, false, true},
        {1, "every cell unanswered: a failure, no credit", false, false, true, true, true},
        {4, "plane B answers with an undefined value: a failure, no credit", false, false, true, true, true},
    };
    for (const Case &c : cases) {
      GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.word_mode = c.mode;
      const Out o = produce(sc, ext);
      check(o.rc == 0 && (o.res.authored == 1) == c.authored, c.what);
      check(c.rows_all ? o.res.authored_row_count == H : (c.rows_none ? o.res.authored_row_count == 0 : true), c.what);
      check((o.res.compat_reason == GENESIS_COMPAT_FAULT) == c.fault, c.what);
      check(!c.generic_surface || o.surface == base.surface || c.mode == 2, c.what);
    }
    // row level: generic on the first 100 rows, answered below: only the answered rows are authored, and the frame (it holds authored words and no failure) is
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.word_mode = 8;
    const Out o = produce(sc, ext);
    unsigned first_marked = 1000, marked = 0;
    for (unsigned r = 0; r < H; ++r) if ((o.res.authored_rows[r >> 3] >> (r & 7)) & 1U) { ++marked; if (first_marked == 1000) first_marked = r; }
    check(o.res.authored == 1 && o.res.authored_row_count == H - 100 && marked == H - 100 && first_marked == 100, "row provenance: generic rows are not authored, answered rows are, a mixed frame stays valid");
    check(o.surface == base.surface, "row provenance: the words equal the VDP's own, so the frame equals the generic one");
  }
  // declined frame: byte-identical to generic, accurate reason, never authored
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = 0; g_mock.reason = GENESIS_COMPAT_BAD_SCROLL;
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.surface == base.surface && o.res.compat_accepted == 0 && o.res.compat_reason == GENESIS_COMPAT_BAD_SCROLL && o.res.authored == 0 && o.res.overlay_w == 0, "declined frame: generic output, the provider's reason, not authored, no HUD");
    check(g_mock.cells == 0, "declined frame: no cell is requested");
  }
  // HUD only: scenery stays generic and is not authored
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = GENESIS_COMPAT_HUD;
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.surface == base.surface && o.res.compat_accepted == GENESIS_COMPAT_HUD && o.res.authored == 0 && o.res.overlay_w == 12, "HUD only: generic scenery, not authored, overlay present");
  }
  // scenery only: no overlay
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.accept = GENESIS_COMPAT_SCENERY;
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.res.authored == 1 && o.res.overlay_w == 0 && g_mock.huds == 0, "scenery only: no overlay and no HUD call");
  }
  // descriptor enables only one component: the other is never requested
  {
    GenesisFrameExtension ext{}; attach(ext); ext.compat_components = GENESIS_COMPAT_HUD; g_mock = Mock{}; g_mock.vram = sc.vram.data();
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.res.compat_accepted == GENESIS_COMPAT_HUD && o.surface == base.surface && g_mock.cells == 0, "only the descriptor's components are requested");
  }
  // a provider that fails a cell it accepted: generic fallback for that cell, FAULT reported, never authored
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.word_mode = 1;
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.surface == base.surface && o.res.authored == 0 && o.res.compat_reason == GENESIS_COMPAT_FAULT, "a failing provider falls back per cell, is reported as FAULT and is not authored");
  }
  // stale snapshot
  {
    GenesisFrameExtension ext{}; attach(ext, false); g_mock = Mock{}; g_mock.vram = sc.vram.data();
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.surface == base.surface && g_mock.prepared == 0 && o.res.compat_reason == GENESIS_COMPAT_STALE_STATE && o.res.authored == 0, "no fresh snapshot: the provider is not even asked");
  }
  // ABI mismatch / missing prepare / no RAM buffer
  {
    GenesisNativeCompat bad = g_provider; bad.abi_version = 99;
    GenesisFrameExtension ext{}; attach(ext); ext.compat = &bad; g_mock = Mock{}; g_mock.vram = sc.vram.data();
    Out o = produce(sc, ext);
    check(o.rc == 0 && o.surface == base.surface && o.res.compat_reason == GENESIS_COMPAT_FAULT && g_mock.prepared == 0, "a provider with another ABI version is refused");
    bad = g_provider; bad.prepare = nullptr; ext.compat = &bad; o = produce(sc, ext);
    check(o.rc == 0 && o.surface == base.surface && o.res.compat_reason == GENESIS_COMPAT_FAULT, "a provider without prepare is refused");
    ext.compat = &g_provider; ext.compat_ram = nullptr; o = produce(sc, ext);
    check(o.rc == 0 && o.surface == base.surface && o.res.compat_reason == GENESIS_COMPAT_STALE_STATE, "no snapshot buffer: stale, generic");
    ext.compat_ram = g_ram.data(); ext.compat_components = 0; o = produce(sc, ext);
    check(o.rc == 0 && o.surface == base.surface && o.res.compat_accepted == 0, "no enabled component: generic");
  }
  // an invalid overlay is dropped (never read), the frame is otherwise served
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.bad_overlay = true;
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.res.overlay_w == 0 && o.res.overlay_h == 0 && o.res.authored == 1, "an oversize overlay is dropped, the frame stays valid");
  }
  // SEG-140-T004 (ADR 0303): positioned layers are transported; a provider that supplies none, an adapter that has no layer buffer, and a bad descriptor all leave the frame otherwise intact
  {
    GenesisFrameExtension ext{}; attach(ext); ext.layer_rgba = g_layer_buf.data(); g_mock = Mock{}; g_mock.vram = sc.vram.data(); g_mock.layers_n = 3;
    const Out o = produce(sc, ext);
    check(o.rc == 0 && o.res.layer_count == 3 && o.res.overlay_w == 12 && o.res.authored == 1, "three layers are reported next to the fixed HUD");
    check(o.res.layers[2].anchor == 2 && o.res.layers[2].reference == 0 && o.res.layers[2].z == 2 && o.res.layers[2].dx == 3 && o.res.layers[2].dy == -2 && o.res.layers[2].offset == 128 && o.res.layers[2].width == 4,
          "the descriptors cross unchanged");
    check(g_layer_buf[2 * 64] == 52 && g_layer_buf[2 * 64 + 3] == 255 && g_layer_buf[64] == 51, "the layer pixels are in the adapter's buffer at their offsets");
    g_mock.no_fixed = true;   // a layers-only provider: nothing for the fixed overlay, layers still delivered
    const Out lo = produce(sc, ext);
    check(lo.rc == 0 && lo.res.overlay_w == 0 && lo.res.layer_count == 3, "a layers-only provider delivers its layers without a fixed overlay");
    g_mock.no_fixed = false; g_mock.bad_layer_offset = true;
    const Out bo = produce(sc, ext);
    check(bo.rc == 0 && bo.res.layer_count == 3 && bo.res.layer_bad == 7U && bo.res.overlay_w == 12 && bo.res.authored == 1, "bad_layer_offset: all three descriptors are flagged; the HUD and the frame are unaffected");
    g_mock.bad_layer_offset = false; g_mock.bad_layer_index = 1;
    const Out mid = produce(sc, ext);
    check(mid.rc == 0 && mid.res.layer_count == 3 && mid.res.layer_bad == 2U && mid.res.layers[0].offset == 0 && mid.res.layers[2].offset == 128 && mid.res.layers[0].z == 0 && mid.res.layers[2].z == 2, "one bad descriptor between two valid ones: only it is flagged; its siblings keep their slots, offsets and z");
    g_mock.bad_layer_index = -1; g_mock.over_count = 9; g_mock.layers_n = 4;
    const Out ov = produce(sc, ext);
    check(ov.rc == 0 && ov.res.layer_count == 9 && ov.res.layer_bad == 0U && ov.res.layers[2].offset == 128, "more than four submitted: the count is reported, only four descriptors are read");
    g_mock.over_count = 0; g_mock.layers_n = 3; g_mock.bad_layer_offset = true;
    ext.layer_rgba = nullptr; g_mock.bad_layer_offset = false;
    const Out nb = produce(sc, ext);
    check(nb.rc == 0 && nb.res.layer_count == 0 && nb.res.overlay_w == 12, "an adapter without a layer buffer receives no layers (the provider is not even offered a buffer)");
    g_mock = Mock{}; g_mock.vram = sc.vram.data(); ext.layer_rgba = g_layer_buf.data();
    const Out pl = produce(sc, ext);
    check(pl.rc == 0 && pl.res.layer_count == 0 && pl.res.overlay_w == 12, "a provider that supplies no layers is presented as before");
  }
  // not requested: no provider call at all
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data();
    GenesisExtensionResult r{}; uint8_t vram[GENESIS_VDP_VRAM_BYTES] = {}; GenesisRasterFrameState raster{}; GenesisFrameArtifact native{};
    ext.request = 0;
    genesis_frame_extension_run(&ext, vram, &raster, &native, &r);
    check(r.status == GENESIS_EXT_NONE && g_mock.prepared == 0, "request 0: no provider call");
  }
  // window plane covering an edge: provenance is not authored (the frame is Partial)
  {
    Scene w; build_scene(w, 11);
    for (auto &line : w.raster->lines) { line.registers[17] = 3; line.registers[18] = 0; }
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = w.vram.data();
    const Out o = produce(w, ext);
    check(o.rc == 0 && o.res.status == GENESIS_EXT_PARTIAL && (o.res.flags & GENESIS_EXT_FLAG_WINDOW_EDGE) && o.res.authored == 0, "a window-covered edge degrades the frame: not authored");
  }
  // W04: a window plane covering the picture's lower rows (a game status bar): every row ABOVE it is still fully provider-served and says so row by row, while the frame stays strictly not-authored;
  // the rows the window plane owns, unanswered cells, a stale snapshot and a frame without a provider carry no row provenance; the native picture is untouched
  {
    Scene w; build_scene(w, 11);
    for (auto &line : w.raster->lines) { line.registers[17] = 0; line.registers[18] = 0x80 | 24; }   // window plane: vertical, from cell row 24 down, the whole width
    GenesisFrameExtension e0{}, ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = w.vram.data();
    const Out base0 = produce(w, e0);
    const Out o = produce(w, ext);
    bool rows_ok = o.rc == 0 && o.res.authored == 0 && (o.res.flags & GENESIS_EXT_FLAG_WINDOW_EDGE) && o.res.compat_reason == 0 && o.res.authored_row_count == 192;
    for (unsigned r = 0; rows_ok && r < 224; ++r) rows_ok = (((o.res.authored_rows[r >> 3] >> (r & 7)) & 1u) != 0u) == (r < 192u);
    check(rows_ok, "a window-plane status bar: rows 0..191 are provider-served row by row, the frame is still not authored, the window rows carry no provenance");
    bool centre_ok = base0.rc == 0;
    for (unsigned r = 0; centre_ok && r < o.res.native_h; ++r) centre_ok = std::memcmp(&base0.surface[r * base0.res.pitch + base0.res.side * 3], &o.surface[r * o.res.pitch + o.res.side * 3], 320 * 3) == 0;
    check(centre_ok, "the native picture is the generic one's");
    GenesisFrameExtension ef{}; attach(ef); g_mock = Mock{}; g_mock.vram = w.vram.data(); g_mock.word_mode = 1;
    const Out of = produce(w, ef);
    check(of.rc == 0 && of.res.authored_row_count == 0 && of.res.compat_reason == GENESIS_COMPAT_FAULT, "unanswered cells earn no row credit");
    GenesisFrameExtension es{}; attach(es, false); g_mock = Mock{}; g_mock.vram = w.vram.data();
    const Out os = produce(w, es);
    check(os.rc == 0 && os.res.authored_row_count == 0, "a stale snapshot earns no row credit");
    check(base0.rc == 0 && base0.res.authored_row_count == 0, "no provider: no row credit");
  }
  // determinism
  {
    GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data();
    const Out a = produce(sc, ext); const Out b = produce(sc, ext);
    check(a.surface == b.surface && std::memcmp(&a.res, &b.res, sizeof a.res) == 0, "identical inputs give identical output");
  }
  // widths: every plan side from 1 to 256 produces a valid frame whose centre equals the generic centre
  for (unsigned side : {1u, 16u, 37u, 39u, 60u, 100u, 256u}) {
    GenesisFrameExtension e0{}, e1{}; attach(e1); g_mock = Mock{}; g_mock.vram = sc.vram.data();
    const Out a = produce(sc, e0, side), b = produce(sc, e1, side);
    bool ok = a.rc == 0 && b.rc == 0 && b.res.side == side;
    const size_t p = b.res.pitch;
    for (unsigned r = 0; ok && r < b.res.native_h; ++r) ok = std::memcmp(&a.surface[r * p + side * 3], &b.surface[r * p + side * 3], 320 * 3) == 0;
    checkf(ok, "native centre identical at this side width", side);
  }
}

// ---- runtime integration: snapshot timing, native invariance, allocation ----------------------------------------------------------
constexpr uint32_t kRamBegin = 0x00FF0000u;
struct Rig {
  std::unique_ptr<GenesisRuntime> r = std::make_unique<GenesisRuntime>();
  GenesisFrameArtifact frame;
  GenesisLiveFrameObserver observer;
  std::unique_ptr<GenesisRasterCapture> capture = std::make_unique<GenesisRasterCapture>();
  uint32_t pc = 0x200u;
  Rig(GenesisFrameExtension *ext) {
    std::memset(r.get(), 0, sizeof(*r));
    std::memset(&frame, 0, sizeof(frame));
    std::memset(&observer, 0, sizeof(observer));
    std::memset(capture.get(), 0, sizeof(*capture));
    r->pc = 0x200u; r->sr = 0x2000u; r->a[7] = kRamBegin + 0x8000u;
    Scene sc;
    build_scene(sc, 5);
    std::memcpy(r->devices.vdp.registers, sc.raster->lines[0].registers, sizeof(r->devices.vdp.registers));
    std::memcpy(r->devices.vdp.cram, sc.raster->lines[0].cram, sizeof(r->devices.vdp.cram));
    std::memcpy(r->devices.vdp.vsram, sc.raster->lines[0].vsram, sizeof(r->devices.vdp.vsram));
    std::memcpy(r->devices.vdp.vram, sc.vram.data(), GENESIS_VDP_VRAM_BYTES);
    observer.producer = genesis_vdp_produce_frame;
    observer.latest = &frame;
    capture->producer = genesis_vdp_produce_frame_raster;
    capture->extension = ext;
    r->live_frame_observer = &observer;
    r->live_raster = capture.get();
  }
  void run_frame() {
    const uint64_t vf = r->virtual_frame_count;
    while (r->virtual_frame_count == vf) pc = genesis_runtime_retire_m68k_instruction(r.get(), 4u, pc).next_pc;
  }
};

uint8_t g_seen_marker[64];
unsigned g_seen_count = 0, g_seen_valid_frames = 0;
void snapshot_prepare(void *state, const GenesisCompatFrame *f, GenesisCompatDecision *out) {
  (void)state;
  if (g_seen_count < 64) g_seen_marker[g_seen_count] = f->work_ram[0x1234];
  ++g_seen_count;
  ++g_seen_valid_frames;
  out->accepted = f->requested;
  out->reason = 0;
}

void runtime_snapshot() {
  GenesisNativeCompat snap = g_provider;
  snap.prepare = snapshot_prepare;
  snap.scenery_word = mock_word;
  g_mock = Mock{};
  PlanCtx pc{39};
  GenesisFrameExtension ext{};
  ext.plan = plan_fn; ext.plan_ctx = &pc; ext.producer = genesis_vdp_produce_extension; ext.pixels = g_surface.data(); ext.capacity = g_surface.size();
  ext.compat = &snap; ext.compat_state = &g_mock; ext.compat_components = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD; ext.compat_caps = kAllCaps; ext.compat_ram = g_ram.data(); ext.overlay_rgba = g_overlay.data();
  ext.request = 2;
  Rig with(&ext), without(nullptr);
  g_seen_count = 0;
  // Frame 1 is published at the first onset: no snapshot exists yet (the stamp is 0): the provider must not be asked.
  with.r->work_ram[0x1234] = 1; without.r->work_ram[0x1234] = 1;
  with.run_frame(); without.run_frame();
  check(ext.result.sequence == 1 && g_seen_count == 0 && ext.result.compat_reason == GENESIS_COMPAT_STALE_STATE && ext.result.compat_accepted == 0, "first frame: no snapshot yet, the provider is not asked");
  check(ext.compat_ram_stamp == with.r->virtual_frame_count, "a snapshot is taken right after each publication, stamped with the frame counter");
  // Frame k's provider sees the work RAM of the PREVIOUS onset (the state the game used to prepare frame k).
  for (unsigned k = 2; k <= 6; ++k) {
    with.r->work_ram[0x1234] = (uint8_t)(10 * k); without.r->work_ram[0x1234] = (uint8_t)(10 * k);
    with.run_frame(); without.run_frame();
    // RAM was set to 10k before this frame's onset; the snapshot taken at the previous onset held 10(k-1) (k == 2: the value 1).
    const uint8_t want = k == 2 ? 1 : (uint8_t)(10 * (k - 1));
    checkf(g_seen_count == k - 1 && g_seen_marker[k - 2] == want && ext.result.compat_accepted != 0, "the provider sees the previous onset's work RAM", g_seen_marker[k - 2], want);
  }
  // a missed snapshot (the extension was detached for a frame) makes the next frame stale instead of using old state
  with.capture->extension = nullptr;
  with.run_frame(); without.run_frame();
  with.capture->extension = &ext;
  const unsigned before = g_seen_count;
  with.run_frame(); without.run_frame();
  check(g_seen_count == before && ext.result.compat_reason == GENESIS_COMPAT_STALE_STATE, "after a frame without a snapshot the state is stale: the provider is not asked");
  with.run_frame(); without.run_frame();
  check(g_seen_count == before + 1 && ext.result.compat_accepted != 0, "the following frame is served again");
  // the provider and the snapshot never change the guest or the native frame
  check(std::memcmp(&with.frame, &without.frame, sizeof(with.frame)) == 0 && std::memcmp(with.frame.frame_digest, without.frame.frame_digest, 32) == 0, "native artifact identical to a run without the provider");
  check(with.r->scheduler.master_ticks == without.r->scheduler.master_ticks && with.r->pc == without.r->pc && with.r->virtual_frame_count == without.r->virtual_frame_count &&
            std::memcmp(&with.r->devices.vdp, &without.r->devices.vdp, sizeof(with.r->devices.vdp)) == 0 && std::memcmp(with.r->work_ram, without.r->work_ram, sizeof(with.r->work_ram)) == 0,
        "guest time, pc, VDP and work RAM identical with and without the provider");
  // not requested: the snapshot is still refreshed (so a later request is fresh), nothing is produced
  ext.request = 0;
  with.run_frame();
  ext.request = 2;
  const unsigned c0 = g_seen_count;
  with.run_frame();
  check(g_seen_count == c0 + 1, "snapshots are kept fresh while the extension is not requested");
  // steady state: no heap traffic
#if defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2, 33)
  { with.run_frame();
    const struct mallinfo2 a = mallinfo2();
    for (int i = 0; i < 6; ++i) with.run_frame();
    const struct mallinfo2 b = mallinfo2();
    check(a.uordblks == b.uordblks && a.arena == b.arena, "no heap allocation with a provider in the steady state"); }
#endif
#endif
}

// ---- the public SDK contract: capability gating, helper table, layout --------------------------------------------------------------
void sdk_contract() {
  Scene sc; build_scene(sc, 4242);
  { GenesisFrameExtension ext{}; attach(ext); g_mock = Mock{}; g_mock.vram = sc.vram.data(); const Out o = produce(sc, ext);
    check(o.rc == 0 && g_mock.prepared == 1 && g_mock.seen_ram == g_ram.data() && g_mock.seen_vram != nullptr && g_mock.seen_lines != nullptr && g_mock.seen_host != nullptr, "every granted capability is delivered"); }
  { GenesisFrameExtension ext{}; attach(ext); ext.compat_caps = GENESIS_CAP_SCENERY_WORDS | GENESIS_CAP_OVERLAY_RGBA; g_mock = Mock{}; g_mock.vram = sc.vram.data(); const Out o = produce(sc, ext);
    check(o.rc == 0 && g_mock.prepared == 1 && g_mock.seen_ram == nullptr && g_mock.seen_vram == nullptr && g_mock.seen_lines == nullptr && g_mock.seen_host != nullptr, "an undeclared capability is never exposed (no RAM, no VDP state)"); }
  { GenesisFrameExtension ext{}; attach(ext, false); ext.compat_caps = GENESIS_CAP_SCENERY_WORDS; g_mock = Mock{}; g_mock.vram = sc.vram.data(); const Out o = produce(sc, ext);
    check(o.rc == 0 && g_mock.prepared == 1, "a provider that does not need work RAM is not made stale by a missing snapshot"); }
  const GenesisCompatHost *h = genesis_native_compat_host();
  check(h != nullptr && h->size == sizeof(GenesisCompatHost) && h->read_hscroll && h->read_vscroll && h->vscroll_is_per_column && h->cram_rgb, "the host helper table is complete");
  int32_t v = 0; uint8_t rgb[3] = {1, 2, 3};
  check(h->read_hscroll(sc.vram.data(), sc.raster->lines[0].registers, 0U, 0U, &v) == 0 && h->read_hscroll(sc.vram.data(), sc.raster->lines[0].registers, 2U, 0U, &v) != 0, "hscroll helper validates the plane");
  check(h->cram_rgb(sc.raster->lines[0].cram, 0U, rgb) == 0 && h->cram_rgb(sc.raster->lines[0].cram, 64U, rgb) != 0, "cram helper validates the index");
  check(GENESIS_COMPAT_OVERLAY_BYTES == 128U * 256U * 4U && sizeof(GenesisCompatLine) == sizeof(GenesisRasterLine), "SDK layout constants");
}

}  // namespace

int main() {
  generic_hook();
  non_journaled_frame();
  asymmetric_placement();
  top_window_band();
  top_window_band_oracle();
  runtime_snapshot();
  sdk_contract();
  if (failures != 0) { std::printf("genesis_native_compat_test: %d failure(s)\n", failures); return 1; }
  std::printf("genesis_native_compat_test: ok\n");
  return 0;
}
