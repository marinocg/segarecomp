/* ADR 0377: the presentation effects of the Genesis viewer on project-authored synthetic VDP scenes (no ROM, no clock, no window).
 *
 * The standard is exact. A picture between two frames must be byte-identical to what the VDP itself renders when the scroll registers, the scroll table and the sprite table really hold the values in between, in the
 * native picture and in the widescreen columns; the right eye must be the frame with only the far plane and the sprites moved. Strict C11. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "virtual_sprite.h"
#include "viewer_effects.h"

static int failures = 0;
#define CHECK(cond, what) do { if (!(cond)) { ++failures; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)
#define SIDE 40U
#define HALF 32768U

typedef struct Place { int ha, hb, va, vb, x[3], y[3]; unsigned tile1; } Place;
typedef struct Scene { uint8_t vram[GENESIS_VDP_VRAM_BYTES]; GenesisRasterFrameState raster; GenesisFrameArtifact native; uint8_t wide[(320U + 2U * SIDE) * 224U * 3U]; GenesisFrameExtension ext; GenesisExtensionResult result; } Scene;

static void put(uint8_t *m, unsigned a, unsigned v) { m[a] = (uint8_t)(v >> 8); m[a + 1U] = (uint8_t)v; }
static uint32_t g_seed;
static unsigned rnd(void) { g_seed = g_seed * 1664525U + 1013904223U; return g_seed >> 8; }

static int plan40(void *ctx, unsigned w, unsigned h, unsigned *side) { (void)ctx; (void)w; (void)h; *side = SIDE; return 0; }

/* Random tiles and name tables (the same in every scene), scroll and sprites from `p`; `line_mode`: a scroll value per line (each line its own offset). */
static void build(Scene *s, const Place *p, int line_mode) {
  uint16_t regs[GENESIS_VDP_REGISTER_COUNT];
  uint8_t cram[GENESIS_VDP_CRAM_BYTES], vsram[GENESIS_VDP_VSRAM_BYTES];
  unsigned i;
  memset(s, 0, sizeof *s);
  memset(regs, 0, sizeof regs);
  memset(vsram, 0, sizeof vsram);
  g_seed = 7U;
  for (i = 0x20U; i < 0x4000U; ++i) s->vram[i] = (uint8_t)(rnd() & (rnd() % 3U == 0U ? 0x00U : 0xFFU));
  for (i = 0U; i < 0x1000U; i += 2U) { put(s->vram, 0xC000U + i, (rnd() % 4U << 13) | (rnd() % 2U << 15) | (rnd() % 400U)); put(s->vram, 0xE000U + i, (rnd() % 4U << 13) | (rnd() % 400U + 1U)); }
  for (i = 0U; i < 64U; ++i) put(cram, i * 2U, (rnd() % 512U) << 1);
  for (i = 0U; i < 224U; ++i) {
    put(s->vram, 0xFC00U + i * 4U, (unsigned)(p->ha + (line_mode ? (int)(i % 7U) : 0)) & 0x3FFU);
    put(s->vram, 0xFC02U + i * 4U, (unsigned)(p->hb + (line_mode ? (int)(i / 9U) : 0)) & 0x3FFU);
  }
  put(vsram, 0U, (unsigned)p->va & 0x3FFU);
  put(vsram, 2U, (unsigned)p->vb & 0x3FFU);
  for (i = 0U; i < 3U; ++i) {
    put(s->vram, 0xF800U + i * 8U, (unsigned)(p->y[i] + 128));
    put(s->vram, 0xF802U + i * 8U, 0x0500U | (i < 2U ? i + 1U : 0U));
    put(s->vram, 0xF804U + i * 8U, 0x8000U | (i == 1U ? p->tile1 : 40U + 8U * i));
    put(s->vram, 0xF806U + i * 8U, (unsigned)(p->x[i] + 128));
  }
  regs[1] = 0x44U; regs[2] = 0x30U; regs[3] = 0x34U; regs[4] = 0x07U; regs[5] = 0x7CU; regs[11] = line_mode ? 0x03U : 0x00U; regs[12] = 0x81U; regs[13] = 0x3FU; regs[16] = 0x01U;
  for (i = 0U; i < GENESIS_RASTER_MAX_LINES; ++i) {
    memcpy(s->raster.lines[i].registers, regs, sizeof regs);
    memcpy(s->raster.lines[i].cram, cram, sizeof cram);
    memcpy(s->raster.lines[i].vsram, vsram, sizeof vsram);
  }
  memcpy(s->raster.vram_start, s->vram, sizeof s->vram);
  s->raster.has_vram_journal = 1U;
  s->ext.request = GENESIS_EXT_MODE_SPRITES;
  s->ext.plan = plan40;
  s->ext.pixels = s->wide;
  s->ext.capacity = sizeof s->wide;
  CHECK(genesis_vdp_produce_frame_raster_undigested(s->vram, &s->raster, &s->native) == 0, "the scene renders");
  CHECK(genesis_vdp_produce_extension(s->vram, &s->raster, &s->native, &s->ext, &s->result) == 0, "the scene's extension renders");
}

static uint8_t g_rgb[320U * 224U * 3U];
static const uint8_t *rgb_of(const Scene *s) { CHECK(fx_rgb(&s->native, g_rgb) == 0, "rgb"); return g_rgb; }

static Scene a, b, half;
static GenesisViewerEffects fx;

static void run(const Scene *s) { fx_produce(&fx, s->vram, &s->raster, &s->native, &s->ext, &s->result); }
static void reset(uint32_t target, SvStereoMode stereo) {
  fx_free(&fx);
  memset(&fx, 0, sizeof fx);
  fx_init(&fx);
  fx.guest_mhz = 59920U;
  fx.target_mhz = target;
  fx.stereo = stereo;
  fx.depth = 4;
}

static void between_is_exact(const Place *p, const Place *c, const Place *m, int line_mode, const char *what) {
  build(&a, p, line_mode); build(&b, c, line_mode); build(&half, m, line_mode);
  reset(119840U, SV_STEREO_OFF);
  run(&a);
  CHECK(fx.ready && fx.made->plan.count == 2, "two pictures per frame at twice the console's rate");
  CHECK(memcmp(fx.made->view[0].native, rgb_of(&a), sizeof g_rgb) == 0 && memcmp(fx.made->view[1].wide, a.wide, sizeof a.wide) == 0, "the first frame has nothing to move from: it is shown as it is");
  run(&b);
  CHECK(fx.ready && fx.made->plan.phase[0] == HALF && fx.made->plan.phase[1] == 65536U, "the phases");
  CHECK(memcmp(fx.made->view[0].native, rgb_of(&half), sizeof g_rgb) == 0, what);
  CHECK(memcmp(fx.made->view[0].wide, half.wide, sizeof half.wide) == 0, what);
  CHECK(memcmp(fx.made->view[1].native, rgb_of(&b), sizeof g_rgb) == 0 && memcmp(fx.made->view[1].wide, b.wide, sizeof b.wide) == 0, "the last picture is the finished frame");
}

static void test_between(void) {
  const Place p = {100, 60, 10, 4, {50, 200, -20}, {60, 90, 100}, 48U};
  const Place c = {92, 56, 16, 6, {58, 196, -10}, {50, 90, 104}, 48U}, m = {96, 58, 13, 5, {54, 198, -15}, {55, 90, 102}, 48U};
  between_is_exact(&p, &c, &m, 0, "full-screen scroll and sprites are half way");
  between_is_exact(&p, &c, &m, 1, "per-line scroll and sprites are half way");
  {   /* across the end of the 512 x 256 plane, both ways */
    const Place p2 = {2, 510, 254, 2, {50, 200, 0}, {60, 90, 100}, 48U}, c2 = {-6 + 512, 2, 2, 254, {50, 200, 0}, {60, 90, 100}, 48U}, m2 = {-2 + 512, 0, 0, 0, {50, 200, 0}, {60, 90, 100}, 48U};
    between_is_exact(&p2, &c2, &m2, 0, "a scroll that wraps takes the short way");
  }
  {   /* sprite 1 changes its tiles next to sprite 0, which does not: the figure stays whole */
    const Place p3 = {0, 0, 0, 0, {100, 116, 250}, {60, 60, 100}, 48U}, c3 = {0, 0, 0, 0, {108, 124, 250}, {60, 60, 100}, 64U}, m3 = {0, 0, 0, 0, {104, 120, 250}, {60, 60, 100}, 64U};
    between_is_exact(&p3, &c3, &m3, 0, "an animated part follows its neighbour");
  }
}

static void test_cut(void) {
  const Place p = {100, 60, 10, 4, {50, 200, -20}, {60, 90, 100}, 48U}, c = {300, 200, 10, 4, {58, 196, -10}, {50, 90, 104}, 48U};
  build(&a, &p, 0); build(&b, &c, 0);
  reset(119840U, SV_STEREO_OFF);
  run(&a); run(&b);
  CHECK(fx.ready && fx.made->plan.count == 2 && memcmp(fx.made->view[0].native, rgb_of(&b), sizeof g_rgb) == 0 && memcmp(fx.made->view[0].wide, b.wide, sizeof b.wide) == 0, "a camera jump is a cut: the new frame at once, nothing half way");
}

static void test_stereo(void) {
  const Place c = {92, 56, 16, 6, {58, 196, -10}, {50, 90, 104}, 48U}, right = {92, 60, 16, 6, {57, 195, -11}, {50, 90, 104}, 48U};
  static uint8_t left_rgb[sizeof g_rgb];
  size_t i, wrong = 0U;
  build(&a, &c, 0); build(&b, &right, 0);
  memcpy(left_rgb, rgb_of(&a), sizeof left_rgb);
  reset(0U, SV_STEREO_RED_CYAN);
  run(&a);
  CHECK(fx.ready && fx.made->plan.count == 1, "one stereo picture per frame");
  (void)rgb_of(&b);
  for (i = 0U; i < sizeof g_rgb; i += 3U) {
    const unsigned luma = (77U * left_rgb[i] + 150U * left_rgb[i + 1U] + 29U * left_rgb[i + 2U] + 128U) >> 8;
    wrong += fx.made->view[0].native[i] != luma || fx.made->view[0].native[i + 1U] != g_rgb[i + 1U] || fx.made->view[0].native[i + 2U] != g_rgb[i + 2U];
  }
  CHECK(wrong == 0U, "red carries the frame, green and blue the frame with Plane B 4 pixels farther and the sprites 1 pixel nearer");
  for (wrong = 0U, i = 0U; i < sizeof a.wide; i += 3U) wrong += fx.made->view[0].wide[i + 1U] != b.wide[i + 1U] || fx.made->view[0].wide[i + 2U] != b.wide[i + 2U];
  CHECK(wrong == 0U, "the widescreen columns are stereo too");
}

/* A provider whose curtain is `cover` columns wide and which leaves sprite 0 out. */
typedef struct Mock { unsigned cover, prepared, drawn; } Mock;
static void mock_prepare(void *state, const GenesisCompatFrame *f, GenesisCompatDecision *out) {
  uint8_t mask[GENESIS_SPRITE_SUPPRESS_BYTES] = {1U};
  ++((Mock *)state)->prepared;
  out->accepted = f->requested; out->left_px = 30; out->has_left_px = 1U;
  genesis_vdp_sprite_suppress_set(mask);
}
static int mock_word(void *state, unsigned plane, unsigned row, int x, int hs, int vs, uint16_t *word) { (void)state; (void)plane; (void)row; (void)x; (void)hs; (void)vs; (void)word; return GENESIS_COMPAT_WORD_GENERIC; }
static int mock_hud(void *state, GenesisCompatOverlay *out) {
  Mock *m = (Mock *)state;
  unsigned x, y;
  ++m->drawn;
  out->layer_count = 1U;
  out->layers[0].width = 32U; out->layers[0].height = 224U; out->layers[0].reference = 1U;
  for (y = 0U; y < 224U; ++y) for (x = 0U; x < m->cover; ++x) memset(out->layer_rgba + ((size_t)y * 32U + x) * 4U, 0xFF, 4U);
  return 1;
}

static void test_provider(void) {
  static uint8_t overlay[GENESIS_COMPAT_OVERLAY_BYTES], layers[GENESIS_COMPAT_LAYER_BYTES];
  static GenesisFrameArtifact suppressed;
  const Place p = {100, 60, 10, 4, {50, 200, -20}, {60, 90, 100}, 48U}, c = {96, 58, 10, 4, {50, 200, -20}, {60, 90, 100}, 48U};
  Mock mock = {12U, 0U, 0U};
  GenesisNativeCompat compat;
  Scene *s[2];
  int i;
  memset(&compat, 0, sizeof compat);
  compat.abi_version = GENESIS_NATIVE_COMPAT_ABI; compat.components = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD; compat.prepare = mock_prepare; compat.scenery_word = mock_word; compat.hud = mock_hud;
  s[0] = &a; s[1] = &b;
  build(&a, &p, 0); build(&b, &c, 0);
  reset(119840U, SV_STEREO_RED_CYAN);
  for (i = 0; i < 2; ++i) {
    GenesisFrameExtension *e = &s[i]->ext;
    e->compat = &compat; e->compat_state = &mock; e->compat_components = compat.components; e->compat_caps = GENESIS_CAP_FRAME_VDP | GENESIS_CAP_SCENERY_WORDS | GENESIS_CAP_OVERLAY_RGBA; e->overlay_rgba = overlay; e->layer_rgba = layers;
    mock.cover = i == 0 ? 12U : 8U;
    CHECK(genesis_vdp_produce_extension(s[i]->vram, &s[i]->raster, &s[i]->native, e, &s[i]->result) == 0 && s[i]->result.sprites_suppressed == 1U && s[i]->result.shift == -10, "the provider places the picture and leaves a sprite out");
    CHECK(genesis_vdp_sprite_suppressed_native() != NULL, "the picture without it exists");
    suppressed = *genesis_vdp_sprite_suppressed_native();
    run(s[i]);
    fx_keep_layers(&fx, e, &s[i]->result);
    CHECK(fx.ready && fx.made->have_suppressed, "the effects cover the provider's frame");
    if (i == 1) {   /* smooth motion alone: the last picture is the finished frame, also in the version without the left-out sprite */
      static GenesisViewerEffects saved;
      static uint8_t want[sizeof g_rgb];
      saved = fx;
      memset(&fx, 0, sizeof fx);
      fx_init(&fx);
      fx.guest_mhz = 59920U; fx.target_mhz = 119840U;
      CHECK(fx_rgb(&suppressed, want) == 0, "rgb");
      fx.motion[0] = saved.motion[saved.current ^ 1U];
      run(s[1]);
      CHECK(fx.ready && fx.made->plan.phase[1] == 65536U && memcmp(fx.made->view[1].suppressed, want, sizeof want) == 0, "the finished picture without the left-out sprite is the finished frame's, not the in-between picture's");
      CHECK(memcmp(fx.made->view[0].suppressed, want, sizeof want) != 0, "and the in-between one moved");
      fx_free(&fx);
      fx = saved;
    }
    CHECK(genesis_vdp_sprite_suppressed_native() != NULL && memcmp(suppressed.pixels, genesis_vdp_sprite_suppressed_native()->pixels, sizeof suppressed.pixels) == 0, "the presenter still finds the finished frame's own picture");
  }
  CHECK(mock.prepared == 2U && mock.drawn == 2U, "the provider is asked once per frame, whatever is rendered again");
  CHECK(fx.made->use_between, "the panel became narrower");
  for (i = 0; i < 224; ++i) {
    const uint8_t *now = layers + (size_t)i * 128U, *mid = fx.made->layers_between + (size_t)i * 128U;
    if (now[7U * 4U + 3U] != 0xFFU || now[8U * 4U + 3U] != 0U || mid[11U * 4U + 3U] != 0xFFU || mid[12U * 4U + 3U] != 0U) { CHECK(0, "an in-between picture keeps the wider panel, the finished one its own"); break; }
  }
}

/* A window band at the top of a picture that is not in the middle of the view stays with the picture for a provider that may submit virtual sprites (ADR 0353), in the in-between pictures too. */
static void test_window_band(void) {
  static uint8_t overlay[GENESIS_COMPAT_OVERLAY_BYTES], layers[GENESIS_COMPAT_LAYER_BYTES];
  static GenesisVirtualSpriteSet set;
  const Place at[3] = {{100, 60, 10, 4, {400, 400, 400}, {0, 0, 0}, 48U}, {96, 58, 10, 4, {400, 400, 400}, {0, 0, 0}, 48U}, {98, 59, 10, 4, {400, 400, 400}, {0, 0, 0}, 48U}};
  Scene *s[3];
  Mock mock = {4U, 0U, 0U};
  GenesisNativeCompat compat;
  unsigned i, k;
  memset(&compat, 0, sizeof compat);
  compat.abi_version = GENESIS_NATIVE_COMPAT_ABI; compat.components = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD | GENESIS_COMPAT_SPRITES; compat.prepare = mock_prepare; compat.scenery_word = mock_word; compat.hud = mock_hud;
  s[0] = &a; s[1] = &b; s[2] = &half;
  reset(119840U, SV_STEREO_OFF);
  for (i = 0U; i < 3U; ++i) {
    GenesisFrameExtension *e = &s[i]->ext;
    build(s[i], &at[i], 0);
    for (k = 0U; k < 64U * 32U; ++k) put(s[i]->vram, 0xD000U + k * 2U, 0x8000U | (40U + k % 8U));
    memcpy(s[i]->raster.vram_start, s[i]->vram, sizeof s[i]->vram);
    for (k = 0U; k < GENESIS_RASTER_MAX_LINES; ++k) s[i]->raster.lines[k].registers[18] = 12U;
    e->compat = &compat; e->compat_state = &mock; e->compat_components = compat.components; e->compat_caps = GENESIS_CAP_FRAME_VDP | GENESIS_CAP_SCENERY_WORDS | GENESIS_CAP_OVERLAY_RGBA; e->overlay_rgba = overlay; e->layer_rgba = layers;
    e->vsprite_set = &set;
    CHECK(genesis_vdp_produce_frame_raster_undigested(s[i]->vram, &s[i]->raster, &s[i]->native) == 0 && genesis_vdp_produce_extension(s[i]->vram, &s[i]->raster, &s[i]->native, e, &s[i]->result) == 0 && s[i]->result.shift == -10, "the band renders beside the middle");
    if (i < 2U) run(s[i]);
  }
  CHECK(fx.ready && fx.made->plan.phase[0] == HALF && memcmp(fx.made->view[0].wide, half.wide, sizeof half.wide) == 0, "the band of an in-between picture is where the finished frames have it");
  half.ext.vsprite_set = NULL;
  CHECK(genesis_vdp_produce_extension(half.vram, &half.raster, &half.native, &half.ext, &half.result) == 0 && memcmp(fx.made->view[0].wide, half.wide, sizeof half.wide) != 0, "a provider without virtual sprites has it in the middle of the view");
}

/* ADR 0380: per-column vertical scroll in a wide view. Every 16-pixel column of the plane has a height of its own that moves from frame to frame; VSRAM holds those of the picture, the provider those beside it. The whole
 * wide picture must be the plane drawn column by column (computed here, not by the renderer), and an in-between picture the plane and its columns half way, also when the scroll passes a multiple of 16. */
static GenesisVdpColumnScroll g_given;
static void columns_prepare(void *state, const GenesisCompatFrame *f, GenesisCompatDecision *out) {
  uint8_t mask[GENESIS_SPRITE_SUPPRESS_BYTES] = {7U};   /* no sprites: the picture is composed anew */
  (void)state;
  out->accepted = f->requested; out->left_px = (int32_t)SIDE; out->has_left_px = 1U;
  genesis_vdp_sprite_suppress_set(mask);
  genesis_vdp_column_scroll_set(&g_given);
}
static int column_height(int plane, int column, int step) { return ((column * 37 + plane * 11) & 0x7F) + 8 + step * ((column & 3) - 1); }   /* `step` in half frames */
static int floor16(int v) { return v >= 0 ? v / 16 : -((15 - v) / 16); }
static void columned(Scene *s, const Place *p, int step) {
  int g, plane;
  unsigned l;
  build(s, p, 0);
  for (plane = 0; plane < 2; ++plane) {
    const int hs = plane == 0 ? p->ha : p->hb, first = -floor16(hs);   /* the plane column of group 0 */
    for (g = 0; g < 20; ++g)
      for (l = 0U; l < GENESIS_RASTER_MAX_LINES; ++l) put(s->raster.lines[l].vsram, (unsigned)(g * 4 + plane * 2), (unsigned)column_height(plane, first + g, step) & 0x3FFU);
    for (g = 0; g < GENESIS_VDP_COLUMN_COUNT; ++g) { g_given.have[plane][g] = 1U; g_given.value[plane][g] = (int16_t)column_height(plane, first + g + GENESIS_VDP_COLUMN_FIRST, step); }
  }
  for (l = 0U; l < GENESIS_RASTER_MAX_LINES; ++l) s->raster.lines[l].registers[11] = 0x04U;
}
/* The scene without sprites, straight from its name tables: wrong pixels of `got` (320 + 2 SIDE columns). */
static size_t columned_wrong(const Scene *s, const Place *p, int step, const uint8_t *got, int from, int to) {
  size_t wrong = 0U;
  int x, y, plane;
  for (y = 0; y < 224; ++y)
    for (x = from; x < to; ++x) {
      unsigned index = 0U, best = 0U;
      GenesisRgb888 c;
      for (plane = 1; plane >= 0; --plane) {
        const int px = x - (plane == 0 ? p->ha : p->hb), py = y + column_height(plane, floor16(px), step);
        const unsigned a = (plane == 0 ? 0xC000U : 0xE000U) + (((unsigned)py >> 3 & 31U) * 64U + ((unsigned)px >> 3 & 63U)) * 2U, e = (unsigned)s->vram[a] << 8 | s->vram[a + 1U];
        const unsigned tx = (e & 0x800U) != 0U ? 7U - ((unsigned)px & 7U) : (unsigned)px & 7U, ty = (e & 0x1000U) != 0U ? 7U - ((unsigned)py & 7U) : (unsigned)py & 7U;
        const unsigned b = s->vram[(e & 0x7FFU) * 32U + ty * 4U + tx / 2U], n = (tx & 1U) != 0U ? b & 15U : b >> 4, rank = 1U + (plane == 0 ? 1U : 0U) + (e >> 15) * 2U;
        if (n != 0U && rank > best) { best = rank; index = (e >> 13 & 3U) * 16U + n; }
      }
      CHECK(genesis_vdp_decode_cram_entry(s->raster.lines[0].cram, index, &c) == 0, "colour");
      { const uint8_t *q = got + ((size_t)y * (320U + 2U * SIDE) + (size_t)(x + (int)SIDE)) * 3U; wrong += q[0] != c.r || q[1] != c.g || q[2] != c.b; }
    }
  return wrong;
}
static void test_columns(void) {
  static const int scroll[3][2] = {{34, 30}, {30, 34}, {-3, -7}};   /* passes 32 one way, the other way, and stays in one group */
  static uint8_t overlay[GENESIS_COMPAT_OVERLAY_BYTES], layers[GENESIS_COMPAT_LAYER_BYTES];
  const int all = 320 + (int)SIDE;
  Mock mock = {4U, 0U, 0U};
  GenesisNativeCompat compat;
  int k, i;
  memset(&compat, 0, sizeof compat);
  compat.abi_version = GENESIS_NATIVE_COMPAT_ABI; compat.components = GENESIS_COMPAT_SCENERY | GENESIS_COMPAT_HUD; compat.prepare = columns_prepare; compat.scenery_word = mock_word; compat.hud = mock_hud;
  for (k = 0; k < 3; ++k) {
    reset(119840U, SV_STEREO_OFF);
    for (i = 0; i < 2; ++i) {
      Scene *s = i == 0 ? &a : &b;
      const Place at = {scroll[k][i], scroll[k][i] - 9, 0, 0, {400, 400, 400}, {0, 0, 0}, 48U}, mid = {(scroll[k][0] + scroll[k][1]) / 2, (scroll[k][0] + scroll[k][1]) / 2 - 9, 0, 0, {400, 400, 400}, {0, 0, 0}, 48U};
      GenesisFrameExtension *e = &s->ext;
      columned(s, &at, i * 2);
      e->compat = &compat; e->compat_state = &mock; e->compat_components = compat.components; e->compat_caps = GENESIS_CAP_FRAME_VDP | GENESIS_CAP_SCENERY_WORDS | GENESIS_CAP_OVERLAY_RGBA; e->overlay_rgba = overlay; e->layer_rgba = layers;
      CHECK(genesis_vdp_produce_frame_raster_undigested(s->vram, &s->raster, &s->native) == 0 && genesis_vdp_produce_extension(s->vram, &s->raster, &s->native, e, &s->result) == 0 && s->result.sprites_suppressed == 3U, "the scene renders");
      CHECK((s->result.flags & GENESIS_EXT_FLAG_COLUMN_VSCROLL) == 0U, "every column has a value of its own: no caveat");
      CHECK(columned_wrong(s, &at, i * 2, s->wide, -(int)SIDE, all) == 0U, "every column of the wide view has its own height, the partly visible one too");
      run(s);
      if (i == 1) {
        CHECK(columned_wrong(s, &mid, 1, fx.made->view[0].wide, -(int)SIDE, all) == 0U, "in between, every column is half way");
        CHECK(memcmp(fx.made->view[1].wide, s->wide, sizeof s->wide) == 0, "the last picture is the finished frame");
      }
    }
  }
  CHECK(genesis_vdp_column_scroll() != NULL, "the finished frame's values are back after the extra renders");
  {   /* the game's own picture never uses a provider's value */
    static GenesisFrameArtifact again;
    CHECK(genesis_vdp_produce_frame_raster_undigested(b.vram, &b.raster, &again) == 0 && memcmp(again.pixels, b.native.pixels, sizeof again.pixels) == 0, "the native picture is the VDP's");
    CHECK(memcmp(again.pixels, genesis_vdp_sprite_suppressed_native()->pixels, sizeof again.pixels) != 0, "whose partly visible column is another one");
    b.ext.compat = NULL;
    CHECK(genesis_vdp_produce_extension(b.vram, &b.raster, &b.native, &b.ext, &b.result) == 0 && (b.result.flags & GENESIS_EXT_FLAG_COLUMN_VSCROLL) != 0U && genesis_vdp_column_scroll() == NULL, "without a provider the caveat stands, and nothing survives a frame");
  }
}

static void test_inert(void) {
  const Place c = {92, 56, 16, 6, {58, 196, -10}, {50, 90, 104}, 48U};
  static GenesisFrameArtifact again;
  build(&a, &c, 1);
  reset(119840U, SV_STEREO_GREEN_MAGENTA);
  run(&a); run(&a);
  CHECK(genesis_vdp_produce_frame_raster_undigested(a.vram, &a.raster, &again) == 0 && memcmp(&again, &a.native, sizeof again) == 0, "after the effects ran the renderer draws the frame as before");
  reset(0U, SV_STEREO_OFF);
  CHECK(!fx_active(&fx), "all off is inactive");
}

/* A frame with composed virtual sprites has no second view, but Dither Blending still applies to the pictures it is presented with, whatever their sizes; no other effect does, and only for that frame. */
static void test_virtual_sprites(void) {
  const Place c = {92, 56, 16, 6, {58, 196, -10}, {50, 90, 104}, 48U};
  static uint8_t in[24U * 16U * 3U], want[sizeof in];
  const uint8_t *out;
  size_t i;
  for (i = 0U; i < sizeof in; ++i) in[i] = (uint8_t)((i / 3U + i / 72U) % 2U * 200U + i % 3U);
  build(&a, &c, 1);
  reset(119840U, SV_STEREO_GREEN_MAGENTA);
  fx.blend = SV_BLEND_CHECKER;
  a.result.vsprite.status = (uint8_t)GENESIS_VSPRITE_STATUS_COMPOSED;
  run(&a);
  CHECK(!fx.ready && fx_finished_begin(&fx, sizeof in), "no second view, but the finished pictures are to be blended");
  CHECK(sv_fx_blend(in, want, 24, 16, 72U, SV_BLEND_CHECKER) > 0U && (out = fx_finished(&fx, FX_FINISHED_WIDE, in, 24U, 16U, 72U)) != NULL && out != in && memcmp(out, want, sizeof want) == 0, "a finished picture is blended into a copy");
  CHECK(fx_finished(&fx, FX_FINISHED_ACTORS, NULL, 24U, 16U, 72U) == NULL && memcmp(out, want, sizeof want) == 0, "a picture the frame does not have stays absent");
  CHECK(!fx_finished_begin(&fx, sizeof in), "once per frame");
  fx.blend = SV_BLEND_OFF;
  run(&a);
  CHECK(!fx_finished_begin(&fx, sizeof in), "with Dither Blending off the frame is shown as it is");
  fx.blend = SV_BLEND_CHECKER;
  run(&a);
  a.result.vsprite.status = 0U;
  run(&a);
  CHECK(fx.ready && !fx_finished_begin(&fx, sizeof in), "a frame without them has its own views, blended there");
}

/* ADR 0379. What a rank means, without the code that makes it: a scene in which only the named layer exists shows the same colour at that pixel, and the renderer's own priority class agrees. */
static void only_layer(Scene *s, const Scene *from, int layer) {   /* 0 = Plane A, 1 = Plane B, 2 = sprites */
  unsigned i;
  *s = *from;
  if (layer != 0) for (i = 0U; i < 0x1000U; i += 2U) put(s->vram, 0xC000U + i, 0U);
  if (layer != 1) for (i = 0U; i < 0x1000U; i += 2U) put(s->vram, 0xE000U + i, 0U);
  if (layer != 2) memset(s->vram + 0xF800U, 0, 8U);
  memcpy(s->raster.vram_start, s->vram, sizeof s->vram);
  s->ext.pixels = s->wide;
  CHECK(genesis_vdp_produce_frame_raster_undigested(s->vram, &s->raster, &s->native) == 0 && genesis_vdp_produce_extension(s->vram, &s->raster, &s->native, &s->ext, &s->result) == 0, "a one-layer scene renders");
}
static void test_ranks(void) {
  static const int layer_of[7] = {-1, 1, 0, 2, 1, 0, 2}, class_of[7] = {0, 1, 1, 1, 2, 2, 2};
  static Scene only[3];
  static uint8_t classes[(320U + 2U * SIDE) * 224U];
  static uint8_t colours[sizeof g_rgb], wide_colours[sizeof a.wide];
  const Place p = {100, 60, 10, 4, {50, 200, -20}, {60, 90, 100}, 48U}, c = {92, 56, 16, 6, {58, 196, -10}, {50, 90, 104}, 48U}, m = {96, 58, 13, 5, {54, 198, -15}, {55, 90, 102}, 48U};
  size_t i, wrong = 0U, wrong_wide = 0U, seen[7] = {0};
  unsigned k;
  build(&a, &c, 1);
  for (i = 0U; i < 0x1000U; i += 6U) a.vram[0xE000U + i] |= 0x80U;   /* some of the far plane in front */
  a.vram[0xF804U + 8U] &= 0x7FU;                                     /* one sprite behind */
  memcpy(a.raster.vram_start, a.vram, sizeof a.vram);
  a.ext.classes = classes; a.ext.classes_capacity = sizeof classes;
  a.raster.lines[0].registers[7] = a.raster.lines[100].registers[7] = 5U;                             /* a backdrop colour whose number is also a rank */
  a.raster.lines[0].registers[0] |= 0x20U; a.raster.lines[1].registers[0] |= 0x20U;   /* the masked left column */
  CHECK(genesis_vdp_produce_frame_raster_undigested(a.vram, &a.raster, &a.native) == 0 && genesis_vdp_produce_extension(a.vram, &a.raster, &a.native, &a.ext, &a.result) == 0, "the scene renders");
  a.ext.classes = NULL; a.ext.classes_capacity = 0U;
  for (k = 0U; k < 3U; ++k) only_layer(&only[k], &a, (int)k);
  reset(0U, SV_STEREO_OFF);
  fx.volume = SV_VOLUME_STRONG;
  CHECK(fx_active(&fx), "the volume effect alone needs the views");
  run(&a);
  CHECK(fx.ready && fx.made->plan.count == 1 && memcmp(fx.made->view[0].native, rgb_of(&a), sizeof g_rgb) == 0 && memcmp(fx.made->view[0].wide, a.wide, sizeof a.wide) == 0, "the colours are the finished frame's");
  memcpy(colours, g_rgb, sizeof colours);
  memcpy(wide_colours, a.wide, sizeof wide_colours);
  for (k = 0U; k < 3U; ++k) {
    (void)rgb_of(&only[k]);
    for (i = 0U; i < sizeof g_rgb / 3U; ++i) { const unsigned r = fx.made->view[0].rank_native[i]; if (r > 6U) ++wrong; else if (layer_of[r] == (int)k) wrong += memcmp(colours + i * 3U, g_rgb + i * 3U, 3U) != 0; }
    for (i = 0U; i < sizeof a.wide / 3U; ++i) { const unsigned r = fx.made->view[0].rank_wide[i]; if (r > 6U) ++wrong_wide; else if (layer_of[r] == (int)k) wrong_wide += memcmp(wide_colours + i * 3U, only[k].wide + i * 3U, 3U) != 0; }
  }
  CHECK(wrong == 0U && wrong_wide == 0U, "every rank names the layer the colour came from");
  for (wrong = 0U, i = 0U; i < sizeof classes; ++i) { const unsigned x = (unsigned)(i % (320U + 2U * SIDE)); if (x < SIDE || x >= SIDE + 320U) wrong += class_of[fx.made->view[0].rank_wide[i]] != classes[i]; }
  CHECK(wrong == 0U, "and its priority");
  for (i = 0U; i < 320U * 224U; ++i) ++seen[fx.made->view[0].rank_native[i]];
  CHECK(seen[0] > 0U && seen[1] > 0U && seen[2] > 0U && seen[3] > 0U && seen[4] > 0U && seen[5] > 0U && seen[6] > 0U, "the scene has every rank");
  for (wrong = 0U, i = 0U; i < 8U; ++i) wrong += fx.made->view[0].rank_native[i] != 0U;
  CHECK(wrong == 0U, "the masked left column is the backdrop");
  /* between two frames the ranks are those of the frame that really stands there */
  build(&a, &p, 0); build(&b, &c, 0); build(&half, &m, 0);
  reset(119840U, SV_STEREO_OFF);
  fx.volume = SV_VOLUME_SUBTLE;
  run(&a); run(&b);
  { static uint8_t between[sizeof classes], centre[320U * 224U];
    memcpy(between, fx.made->view[0].rank_wide, sizeof between); memcpy(centre, fx.made->view[0].rank_native, sizeof centre);
    reset(0U, SV_STEREO_OFF); fx.volume = SV_VOLUME_SUBTLE; run(&half);
    CHECK(memcmp(between, fx.made->view[0].rank_wide, sizeof between) == 0 && memcmp(centre, fx.made->view[0].rank_native, sizeof centre) == 0, "the ranks of an in-between picture"); }
}

/* ADR 0436: the guest finishes a frame while pictures of the one before it are still to be shown, so making the next frame's pictures may not touch them. */
static unsigned serviced, serviced_wrong;
static uint8_t taken_native[sizeof g_rgb], taken_wide[sizeof a.wide], taken_layers[GENESIS_COMPAT_LAYER_BYTES], taken_overlay[GENESIS_COMPAT_OVERLAY_BYTES];
static int taken_intact(void) {
  return fx.shown->plan.count == 4 && fx.shown->plan.phase[1] == HALF && memcmp(fx.shown->view[1].native, taken_native, sizeof taken_native) == 0 && memcmp(fx.shown->view[1].wide, taken_wide, sizeof taken_wide) == 0 &&
         memcmp(fx.shown->layers, taken_layers, sizeof taken_layers) == 0 && memcmp(fx.shown->overlay, taken_overlay, sizeof taken_overlay) == 0;
}
static void on_service(void *ctx) { (void)ctx; ++serviced; if (!taken_intact()) ++serviced_wrong; }
static void test_pending_pictures(void) {
  static uint8_t layers[GENESIS_COMPAT_LAYER_BYTES], overlay[GENESIS_COMPAT_OVERLAY_BYTES];
  const Place p = {16, 24, 0, 0, {40, 96, 300}, {24, 40, 60}, 1U}, q = {24, 28, 0, 0, {48, 100, 308}, {24, 48, 60}, 1U}, r = {40, 32, 0, 0, {64, 108, 300}, {24, 64, 60}, 1U};
  build(&a, &p, 0); build(&b, &q, 0); build(&half, &r, 0);
  reset(4U * 59920U, SV_STEREO_OFF);
  run(&a); fx_take(&fx, NULL, NULL);
  run(&b);
  CHECK(fx.ready && fx.made->plan.count == 4, "four pictures per frame at four times the console's rate");
  memset(layers, 0x35, sizeof layers); memset(overlay, 0x5A, sizeof overlay);
  memcpy(taken_layers, layers, sizeof layers); memcpy(taken_overlay, overlay, sizeof overlay);
  memcpy(taken_native, fx.made->view[1].native, sizeof taken_native); memcpy(taken_wide, fx.made->view[1].wide, sizeof taken_wide);
  fx_take(&fx, layers, overlay);
  CHECK(!fx.ready && taken_intact(), "the taken pictures are the ones just made");
  memset(layers, 0, sizeof layers); memset(overlay, 0, sizeof overlay);   /* the producer reuses its storage */
  serviced = serviced_wrong = 0U;
  fx.service = on_service;
  run(&half);
  CHECK(fx.ready && serviced >= 4U && serviced_wrong == 0U, "the pending pictures can be shown between two renders of the next frame");
  CHECK(taken_intact() && memcmp(fx.made->view[1].native, taken_native, sizeof taken_native) != 0, "making the next frame's pictures leaves the pending ones alone");
}

/* A map wider than the plane: the VRAM holds only the cells the picture shows (the rest is `junk`, as when a game overwrites what has left the screen), the provider knows the others, and only for the very scroll the
 * finished frame has. */
typedef struct World { int h[2], v[2]; unsigned refused; } World;
static uint16_t world_cell(unsigned plane, int cx, int cy) {
  const unsigned n = ((unsigned)(cx + 512) * 2654435761U) ^ ((unsigned)(cy + 512) * 40503U) ^ (plane * 977U);
  return (uint16_t)((n >> 7 & 3U) << 13 | (n >> 9 & 0x1800U) | (n >> 12) % 400U);
}
static int world_word(void *state, unsigned plane, unsigned row, int x, int hs, int vs, uint16_t *word) {
  World *w = (World *)state;
  if (((hs - w->h[plane]) & 1023) != 0 || ((vs - w->v[plane]) & 1023) != 0 || (x >= 0 && x < 320)) { ++w->refused; return 0; }
  *word = world_cell(plane, (x - w->h[plane]) >> 3, ((int)row + w->v[plane]) >> 3);
  return 1;
}
static int no_hud(void *state, GenesisCompatOverlay *out) { (void)state; (void)out; return 0; }
static void world_scene(Scene *s, World *w, const GenesisNativeCompat *compat, GenesisVdpBeside *beside, unsigned junk) {
  const Place at = {w->h[0], w->h[1], w->v[0], w->v[1], {400, 400, 400}, {0, 0, 0}, 48U};
  unsigned plane, i;
  int x, y;
  build(s, &at, 0);
  for (plane = 0U; plane < 2U; ++plane) {
    const unsigned base = plane == 0U ? 0xC000U : 0xE000U;
    for (i = 0U; i < 0x1000U; i += 2U) put(s->vram, base + i, junk);
    for (y = w->v[plane] >> 3; y <= (w->v[plane] + 223) >> 3; ++y)
      for (x = -w->h[plane] >> 3; x <= (319 - w->h[plane]) >> 3; ++x) put(s->vram, base + (((unsigned)y & 31U) * 64U + ((unsigned)x & 63U)) * 2U, world_cell(plane, x, y));
  }
  memcpy(s->raster.vram_start, s->vram, sizeof s->vram);
  s->ext.compat = compat; s->ext.compat_state = w; s->ext.compat_components = compat->components; s->ext.compat_caps = GENESIS_CAP_FRAME_VDP | GENESIS_CAP_SCENERY_WORDS; s->ext.beside = beside;
  w->refused = 0U;
  CHECK(genesis_vdp_produce_frame_raster_undigested(s->vram, &s->raster, &s->native) == 0 && genesis_vdp_produce_extension(s->vram, &s->raster, &s->native, &s->ext, &s->result) == 0, "the scene renders");
  CHECK(w->refused == 0U, "the provider knows every cell beside the finished picture");
}
static void test_scenery(void) {
  static const World from[4] = {{{-100, -60}, {16, 8}, 0U}, {{-120, -66}, {16, 8}, 0U}, {{-100, -60}, {16, 8}, 0U}, {{-100, -60}, {30, 14}, 0U}};
  static const World to[4] = {{{-120, -66}, {16, 8}, 0U}, {{-100, -60}, {16, 8}, 0U}, {{-100, -60}, {30, 14}, 0U}, {{-100, -60}, {16, 8}, 0U}};
  static World now;
  GenesisNativeCompat compat;
  unsigned k, i;
  memset(&compat, 0, sizeof compat);
  compat.abi_version = GENESIS_NATIVE_COMPAT_ABI; compat.components = GENESIS_COMPAT_SCENERY; compat.prepare = columns_prepare; compat.scenery_word = world_word; compat.hud = no_hud;
  memset(&g_given, 0, sizeof g_given);
  for (k = 0U; k < 4U; ++k) {
    for (i = 0U; i < 2U; ++i) { now.h[i] = (from[k].h[i] + to[k].h[i]) / 2; now.v[i] = (from[k].v[i] + to[k].v[i]) / 2; }
    world_scene(&half, &now, &compat, NULL, 7U);
    reset(119840U, SV_STEREO_OFF);
    now = from[k];
    world_scene(&a, &now, &compat, fx_beside(&fx), 300U);
    run(&a);
    now = to[k];
    world_scene(&b, &now, &compat, fx_beside(&fx), 301U);
    run(&b);
    CHECK(fx.ready && now.refused == 0U, "an in-between picture asks the provider nothing it cannot answer");
    CHECK(memcmp(fx.made->view[0].native, rgb_of(&half), sizeof g_rgb) == 0, "what has just left the screen is shown as the frame before had it");
    CHECK(memcmp(fx.made->view[0].wide, half.wide, sizeof half.wide) == 0, "the columns beside the picture, its edges and the far edges are the map's");
    CHECK(memcmp(fx.made->view[1].wide, b.wide, sizeof b.wide) == 0, "the last picture is the finished frame");
  }
}

/* Three touching or separate sprites with any tiles, in otherwise equal scenes. */
static void posed(Scene *s, const Place *p, unsigned t0, unsigned t1, unsigned t2) {
  build(s, p, 0);
  put(s->vram, 0xF804U, 0x8000U | t0); put(s->vram, 0xF80CU, 0x8000U | t1); put(s->vram, 0xF814U, 0x8000U | t2);
  memcpy(s->raster.vram_start, s->vram, sizeof s->vram);
  CHECK(genesis_vdp_produce_frame_raster_undigested(s->vram, &s->raster, &s->native) == 0 && genesis_vdp_produce_extension(s->vram, &s->raster, &s->native, &s->ext, &s->result) == 0, "the scene renders");
}
static void test_figures(void) {
  {   /* a new pose that uses an old part in another place */
    const Place p = {0, 0, 0, 0, {100, 116, 250}, {60, 60, 100}, 48U}, c = {0, 0, 0, 0, {100, 96, 250}, {60, 84, 100}, 48U};
    posed(&a, &p, 40U, 48U, 56U); posed(&b, &c, 200U, 48U, 56U);
    reset(119840U, SV_STEREO_OFF);
    run(&a); run(&a); run(&b);
    CHECK(fx.ready && memcmp(fx.made->view[0].native, rgb_of(&b), sizeof g_rgb) == 0, "a figure that only changes its pose stays where it is");
  }
  {   /* a figure drawn anew in the same tiles: where its parts are says how far it came, when all say the same */
    const Place p = {0, 0, 0, 0, {100, 116, 250}, {60, 60, 100}, 48U}, c = {0, 0, 0, 0, {100, 116, 250}, {50, 50, 100}, 48U}, m = {0, 0, 0, 0, {100, 116, 250}, {55, 55, 100}, 48U};
    const Place bent = {0, 0, 0, 0, {100, 90, 250}, {50, 64, 100}, 48U};
    unsigned k;
    for (k = 0U; k < 2U; ++k) {
      build(&a, &p, 0); build(&b, k == 0U ? &c : &bent, 0); build(&half, k == 0U ? &m : &bent, 0);
      b.vram[40U * 32U + 5U] ^= 0x11U; b.vram[48U * 32U + 5U] ^= 0x11U;
      half.vram[40U * 32U + 5U] ^= 0x11U; half.vram[48U * 32U + 5U] ^= 0x11U;
      memcpy(b.raster.vram_start, b.vram, sizeof b.vram); memcpy(half.raster.vram_start, half.vram, sizeof half.vram);
      CHECK(genesis_vdp_produce_frame_raster_undigested(b.vram, &b.raster, &b.native) == 0 && genesis_vdp_produce_frame_raster_undigested(half.vram, &half.raster, &half.native) == 0, "the scenes render");
      reset(119840U, SV_STEREO_OFF);
      run(&a); run(&a); run(&b);
      CHECK(fx.ready && memcmp(fx.made->view[0].native, rgb_of(&half), sizeof g_rgb) == 0, k == 0U ? "a runner going uphill is half way up" : "parts that went different ways say nothing about the figure");
    }
  }
  {   /* a whole figure with new tiles keeps the speed it had */
    const Place p = {0, 0, 0, 0, {100, 116, 250}, {60, 60, 100}, 48U}, q = {0, 0, 0, 0, {104, 120, 250}, {60, 60, 100}, 48U}, c = {0, 0, 0, 0, {108, 124, 250}, {60, 60, 100}, 48U}, m = {0, 0, 0, 0, {106, 122, 250}, {60, 60, 100}, 48U};
    posed(&a, &p, 40U, 48U, 56U); posed(&b, &q, 40U, 48U, 56U);
    reset(119840U, SV_STEREO_OFF);
    run(&a); run(&b);
    posed(&a, &c, 200U, 210U, 56U); posed(&half, &m, 200U, 210U, 56U);
    run(&a);
    CHECK(fx.ready && memcmp(fx.made->view[0].native, rgb_of(&half), sizeof g_rgb) == 0, "a figure whose every tile changed goes on as it went");
  }
  {   /* a game that moves things every second frame; the parts are all alike and exactly one step apart */
    const Place p = {0, 0, 0, 0, {100, 120, 140}, {60, 60, 60}, 48U}, c = {0, 0, 0, 0, {120, 140, 160}, {60, 60, 60}, 48U}, d = {0, 0, 0, 0, {140, 160, 180}, {60, 60, 60}, 48U}, m = {0, 0, 0, 0, {130, 150, 170}, {60, 60, 60}, 48U};
    posed(&a, &p, 48U, 200U, 210U); posed(&b, &c, 48U, 200U, 210U);
    reset(119840U, SV_STEREO_OFF);
    run(&a); run(&a); run(&b); run(&b);
    CHECK(fx.ready && memcmp(fx.made->view[0].native, rgb_of(&b), sizeof g_rgb) == 0, "a repeated frame stands still");
    posed(&a, &d, 48U, 200U, 210U); posed(&half, &m, 48U, 200U, 210U);
    run(&a);
    CHECK(fx.ready && memcmp(fx.made->view[0].native, rgb_of(&half), sizeof g_rgb) == 0, "the next step of a movement that was seen two frames ago is believed");
  }
  {   /* the camera starts at full speed: what stands in the scenery goes with it, and only that */
    const Place p = {100, 60, 10, 4, {100, 200, 250}, {60, 60, 100}, 48U}, c = {112, 66, 18, 8, {112, 200, 262}, {52, 74, 100}, 48U}, m = {106, 63, 14, 6, {106, 200, 262}, {56, 74, 100}, 48U};
    build(&a, &p, 0); build(&b, &c, 0); build(&half, &m, 0);
    reset(119840U, SV_STEREO_OFF);
    run(&a); run(&a); run(&b);
    CHECK(fx.ready && memcmp(fx.made->view[0].native, rgb_of(&half), sizeof g_rgb) == 0, "what moves as a plane does is believed at once");
  }
  {   /* a ring that turns while the camera speeds up */
    const Place o = {100, 60, 10, 4, {100, 200, 250}, {60, 60, 100}, 48U}, p = {96, 58, 10, 4, {96, 200, 250}, {60, 60, 100}, 48U}, c = {84, 52, 10, 4, {84, 200, 250}, {60, 60, 100}, 48U}, m = {90, 55, 10, 4, {90, 200, 250}, {60, 60, 100}, 48U};
    build(&a, &o, 0); build(&b, &p, 0);
    reset(119840U, SV_STEREO_OFF);
    run(&a); run(&b);
    posed(&a, &c, 200U, 48U, 56U); posed(&half, &m, 200U, 48U, 56U);
    run(&a);
    CHECK(fx.ready && memcmp(fx.made->view[0].native, rgb_of(&half), sizeof g_rgb) == 0, "what stood in the scenery stays there while its picture changes");
  }
  {   /* two equal parts that came towards each other stop: each is where the other was going */
    const Place o = {0, 0, 0, 0, {94, 130, 250}, {60, 60, 100}, 48U}, p = {0, 0, 0, 0, {100, 122, 250}, {60, 60, 100}, 48U}, c = {0, 0, 0, 0, {106, 114, 250}, {60, 60, 100}, 48U};
    reset(119840U, SV_STEREO_OFF);
    posed(&a, &o, 48U, 48U, 56U);
    run(&a);
    posed(&a, &p, 48U, 48U, 56U); posed(&b, &c, 48U, 48U, 56U);
    run(&a); run(&b); run(&b);
    CHECK(fx.ready && memcmp(fx.made->view[0].native, rgb_of(&b), sizeof g_rgb) == 0, "parts that look alike do not change places while nothing moves");
  }
}

int main(void) {
  test_ranks();
  test_between();
  test_columns();
  test_cut();
  test_stereo();
  test_provider();
  test_window_band();
  test_inert();
  test_virtual_sprites();
  test_pending_pictures();
  test_scenery();
  test_figures();
  fx_free(&fx);
  if (failures == 0) puts("genesis_viewer_effects_test: ok");
  return failures != 0;
}
