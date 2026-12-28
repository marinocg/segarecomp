/* Canvas example (ABI 2 minor 9, strict C11; ADR 0415): four towers whose heights are the digits of the fixture program's score, on a wet floor.
 *
 * It shows the whole shape of a canvas mod: keep meshes and textures (made once), declare the player's options, then describe the picture for EVERY choice of them, each part under `when`. */
#include <segarecomp_mod_genesis.h>
#include <stddef.h>

#define SCORE 0x10U
#define CUBE 1U  /* mesh */
#define FLOOR 2U /* mesh */
#define TILES 1U /* texture */
#define OPT_CAMERA 1U
#define OPT_TIME 2U
#define DAY 1U   /* choices of OPT_TIME as bits */
#define NIGHT 2U

static const SegaModCanvasApi *canvas;
static uint32_t score;

static void face(SegaModCanvasVertex *v, uint32_t *index, uint32_t n, const float origin[3], const float a[3], const float b[3], const float normal[3]) {
  static const uint32_t order[6] = {0U, 1U, 2U, 0U, 2U, 3U};
  uint32_t i, k;
  for (i = 0U; i < 4U; ++i) {
    SegaModCanvasVertex *p = &v[4U * n + i];
    const float s = i == 1U || i == 2U ? 1.0f : 0.0f, t = i >= 2U ? 1.0f : 0.0f;
    for (k = 0U; k < 3U; ++k) {
      p->position[k] = origin[k] + s * a[k] + t * b[k];
      p->normal[k] = normal[k];
    }
    p->uv[0] = s;
    p->uv[1] = 1.0f - t;
    for (k = 0U; k < 4U; ++k) p->color[k] = 255U;
  }
  for (i = 0U; i < 6U; ++i) index[6U * n + i] = 4U * n + order[i];
}

/* A cube of side 1 that stands on the ground, and a floor of 80 by 80. Each face runs counter-clockwise from its front. */
static void make_meshes(void) {
  static const float o[6][3] = {{-0.5f, 0, 0.5f}, {0.5f, 0, -0.5f}, {0.5f, 0, 0.5f}, {-0.5f, 0, -0.5f}, {-0.5f, 1, 0.5f}, {-0.5f, 0, -0.5f}};
  static const float a[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, -1}, {0, 0, 1}, {1, 0, 0}, {1, 0, 0}};
  static const float b[6][3] = {{0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}};
  static const float normal[6][3] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
  static const float ground[3] = {-40, 0, 40}, right[3] = {80, 0, 0}, away[3] = {0, 0, -80};
  SegaModCanvasVertex v[24];
  uint32_t index[36], n;
  for (n = 0U; n < 6U; ++n) face(v, index, n, o[n], a[n], b[n], normal[n]);
  (void)canvas->mesh(CUBE, 1U, v, 24U, index, 36U, 0U);
  face(v, index, 0U, ground, right, away, normal[4]);
  (void)canvas->mesh(FLOOR, 1U, v, 4U, index, 6U, 0U);
}

static void make_textures(void) {
  uint8_t rgba[16 * 16 * 4];
  uint32_t x, y;
  for (y = 0U; y < 16U; ++y)
    for (x = 0U; x < 16U; ++x) {
      uint8_t *p = rgba + 4U * (y * 16U + x);
      p[0] = p[1] = p[2] = x == 0U || y == 0U || x == 15U || y == 15U ? 190U : 255U;
      p[3] = 255U;
    }
  (void)canvas->texture(TILES, 1U, 16U, 16U, rgba);
}

static void cameras(void) {
  SegaModCanvasCamera c = {{0, 5, 13}, {0, 2.5f, 0}, {0, 1, 0}, {0, 2, 0}, 45.0f, 0.1f, 300.0f, 1U};
  (void)canvas->when(OPT_CAMERA, 1U);
  (void)canvas->camera(&c);
  c.eye[0] = 9.0f, c.eye[1] = 1.0f, c.eye[2] = 9.0f, c.id = 2U;
  (void)canvas->when(OPT_CAMERA, 2U);
  (void)canvas->camera(&c);
  c.eye[0] = 0.0f, c.eye[1] = 18.0f, c.eye[2] = 4.0f, c.id = 3U;
  (void)canvas->when(OPT_CAMERA, 4U);
  (void)canvas->camera(&c);
  (void)canvas->when(0U, 0U);
}

static void light(uint32_t frame) {
  static const SegaModCanvasEnvironment day = {{0.4f, 0.8f, 0.5f}, {2.4f, 2.2f, 1.9f}, {0.20f, 0.42f, 0.80f}, {0.72f, 0.84f, 0.94f}, {0.36f, 0.34f, 0.32f}, 1.0f, 0.004f, 20.0f,
                                               0.6f, 0.0f, 0.5f, 0.0f, 1.0f, 0.3f, 16.0f, 0.0f, 0.15f, 0.0f};
  static const SegaModCanvasEnvironment night = {{-0.3f, 0.7f, 0.4f}, {0.25f, 0.30f, 0.45f}, {0.01f, 0.02f, 0.06f}, {0.05f, 0.07f, 0.14f}, {0.03f, 0.03f, 0.05f}, 0.8f, 0.004f, 20.0f,
                                                 0.8f, 1.0f, 0.2f, 0.0f, 1.0f, 0.8f, 16.0f, 0.0f, 0.15f, 0.0f};
  static const SegaModCanvasLamp lamp = {{0, 6, 5}, 14.0f, {2.6f, 1.9f, 1.1f}, 0.0f, {0, -1, 0}, 0.0f};
  SegaModCanvasEnvironment e = day;
  e.time = (float)frame / 60.0f;
  (void)canvas->when(OPT_TIME, DAY);
  (void)canvas->environment(&e);
  e = night;
  e.time = (float)frame / 60.0f;
  (void)canvas->when(OPT_TIME, NIGHT);
  (void)canvas->environment(&e);
  (void)canvas->lamp(&lamp);
  (void)canvas->when(0U, 0U);
}

static void scene(uint32_t frame) {
  static const float paint[4][3] = {{0.90f, 0.25f, 0.20f}, {0.95f, 0.70f, 0.15f}, {0.25f, 0.70f, 0.35f}, {0.20f, 0.45f, 0.90f}};
  static const SegaModCanvasInstance floor_tile = {{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0}, {0.45f, 0.47f, 0.52f, 1}, 0.0f, 0.7f, 0.0f, 0U};
  static const SegaModCanvasQuad screen = {-86, 10, 76, 53, {0, 0, 1, 1}, {255, 255, 255, 255}, SEGA_MOD_CANVAS_GAME, SEGA_MOD_CANVAS_RIGHT | SEGA_MOD_CANVAS_TOP, 4.0f};
  SegaModCanvasInstance tower[4];
  char digits[4];
  uint32_t i, k, left = score % 10000U;
  for (i = 4U; i-- > 0U; left /= 10U) {
    const SegaModCanvasInstance unit = {{1.6f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1.6f, 0}, {1, 1, 1, 1}, 0.0f, 0.3f, 0.0f, 0U};
    const uint32_t digit = left % 10U;
    tower[i] = unit;
    tower[i].transform[3] = -3.6f + 2.4f * (float)i;
    tower[i].transform[5] = 0.8f + 0.5f * (float)digit;
    for (k = 0U; k < 3U; ++k) tower[i].color[k] = paint[i][k];
    tower[i].id = i + 1U; /* the same tower as before: Smooth Motion lets it grow */
    digits[i] = (char)('0' + digit);
  }
  (void)canvas->show();
  cameras();
  light(frame);
  (void)canvas->draw(FLOOR, 0U, SEGA_MOD_CANVAS_MIRROR, &floor_tile, 1U);
  (void)canvas->draw(CUBE, TILES, SEGA_MOD_CANVAS_NEAREST, tower, 4U);
  (void)canvas->quad(&screen, 1U); /* the game's own picture as it is this frame */
  (void)canvas->text(0.0f, 10.0f, 16.0f, SEGA_MOD_CANVAS_CENTER | SEGA_MOD_CANVAS_TOP, 0xFFFFFFFFU, digits, 4U);
}

static int provider_init(void *state, const SegaModHost *host) {
  const SegaGenesisFeatures *f = (const SegaGenesisFeatures *)host->platform_features;
  (void)state;
  return host->platform == SEGA_MOD_PLATFORM && f != NULL && f->size >= offsetof(SegaGenesisFeatures, canvas) + sizeof f->canvas ? 0 : 1;
}

static void provider_phase(void *state, const SegaModHost *host) {
  const SegaGenesisFeatures *f = (const SegaGenesisFeatures *)host->platform_features;
  (void)state;
  if (host->phase == SEGA_MOD_PHASE_FRAME_END) { /* runs before the frame's render, for every frame of the game */
    if (host->read(SEGA_GEN_SPACE_M68K_WORK_RAM, SCORE, 2U, &score) != 0) return;
  }
  if (host->phase != SEGA_MOD_PHASE_RENDER || f->canvas == NULL) return;
  canvas = f->canvas;
  (void)canvas->option(OPT_CAMERA, "Camera", "Front\nLow\nAbove", 0U);
  (void)canvas->option(OPT_TIME, "Time of Day", "Day\nNight", 0U);
  if (canvas->revision_of(0U, CUBE) == 0U) { /* the first time, and after a state was loaded in a new session */
    make_meshes();
    make_textures();
  }
  scene((uint32_t)host->frame);
}

static const SegaModProvider provider = {
    sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 9U, SEGA_MOD_PLATFORM, "canvas-example-native", 1U, provider_init, provider_phase, NULL, NULL, NULL,
    {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}};

const SegaModProvider *segarecomp_mod_provider(void **state_out) {
  if (state_out != NULL) *state_out = NULL;
  return &provider;
}
