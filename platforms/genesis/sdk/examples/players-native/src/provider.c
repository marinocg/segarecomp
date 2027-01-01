/* Players example (ABI 2 minor 10, strict C11; ADR 0427): a second player for a program made for one, and a picture of their own for each.
 *
 * It shows what a mod for two players keeps to:
 *  - the rules live in the phases of the frame (here POST_INPUT) and use only the machine and the mod's own state;
 *  - all of that state is saved and loaded (state.mod): online play goes back and runs frames again whenever a button of the other player arrives late;
 *  - `render` only describes. It may run a different number of times on the two computers, so nothing in it is ever kept. */
#include <segarecomp_mod_genesis.h>
#include <segarecomp_mod_view.h>
#include <stddef.h>

#define SCORE 0x10U
#define PLAYER1_X 0x12U
#define RIGHT 8U
#define LEFT 4U
#define B_BUTTON 16U
#define WORLD 1024
#define VIEW_W 160
#define VIEW_H 112
#define GROUND 80

static struct Partner { uint32_t x, collected; } partner; /* all the state there is */

static int provider_init(void *state, const SegaModHost *host) {
  const SegaGenesisFeatures *f = (const SegaGenesisFeatures *)host->platform_features;
  (void)state;
  return host->platform == SEGA_MOD_PLATFORM && f != NULL && f->size >= offsetof(SegaGenesisFeatures, players) + sizeof f->players && f->players != NULL ? 0 : 1;
}

/* Player 2 walks with their own controller and collects into the score of both. */
static void play(const SegaModHost *host) {
  uint32_t pad = 0U, score = 0U;
  if (host->input_get(2U, &pad) != 0) return;
  if ((pad & RIGHT) != 0U && partner.x < WORLD - 8U) partner.x += 2U;
  if ((pad & LEFT) != 0U && partner.x >= 2U) partner.x -= 2U;
  if ((pad & B_BUTTON) == 0U || host->read(SEGA_GEN_SPACE_M68K_WORK_RAM, SCORE, 2U, &score) != 0) return;
  (void)host->write(SEGA_GEN_SPACE_M68K_WORK_RAM, SCORE, 2U, (score + 1U) & 0xFFFFU);
  ++partner.collected;
}

/* The world from player 2's place, drawn with the patterns and colours the game itself has loaded. */
static void picture(const SegaGenesisFeatures *f) {
  static const uint8_t sky[3] = {40U, 60U, 110U}, red[3] = {230U, 60U, 50U}, gold[3] = {250U, 200U, 60U};
  static uint8_t rgba[VIEW_W * VIEW_H * 4];
  SegaModView v;
  int32_t camera = (int32_t)partner.x - VIEW_W / 2, player1_x, x;
  if (f->frame == NULL || f->frame->vram == NULL || f->frame->work_ram == NULL || f->frame->line_count == 0U) return;
  player1_x = (int32_t)(((uint32_t)f->frame->work_ram[PLAYER1_X] << 8U) | f->frame->work_ram[PLAYER1_X + 1U]);   /* the frame's own copy of the memory */
  camera = camera < 0 ? 0 : camera > WORLD - VIEW_W ? WORLD - VIEW_W : camera;
  v.rgba = rgba;
  v.width = VIEW_W;
  v.height = VIEW_H;
  v.vram = f->frame->vram;
  sega_mod_view_colours(&v, f->frame->lines[0].cram);
  sega_mod_view_rect(&v, 0, 0, VIEW_W, VIEW_H, sky);
  for (x = -(camera % 8); x < VIEW_W; x += 8) sega_mod_view_cell(&v, 2U, x, GROUND);
  sega_mod_view_rect(&v, (int32_t)partner.x - camera, GROUND - 16, 8, 16, gold);
  sega_mod_view_rect(&v, player1_x - camera, GROUND - 16, 8, 16, red);
  sega_mod_view_pointer(&v, player1_x - camera, GROUND - 8, red); /* where the other one is, when out of sight */
  (void)f->players->view(2U, VIEW_W, VIEW_H, rgba, 0U);
}

static void provider_phase(void *state, const SegaModHost *host) {
  (void)state;
  if (host->phase == SEGA_MOD_PHASE_RESET) {
    partner.x = 64U;
    partner.collected = 0U;
  } else if (host->phase == SEGA_MOD_PHASE_POST_INPUT) {
    play(host);
  } else if (host->phase == SEGA_MOD_PHASE_RENDER) {
    picture((const SegaGenesisFeatures *)host->platform_features);
  }
}

static int provider_save(void *state, uint8_t *out, uint32_t cap, uint32_t *len) {
  uint32_t i;
  (void)state;
  if (cap < 8U) return 1;
  for (i = 0U; i < 4U; ++i) {
    out[i] = (uint8_t)(partner.x >> (24U - 8U * i));
    out[4U + i] = (uint8_t)(partner.collected >> (24U - 8U * i));
  }
  *len = 8U;
  return 0;
}

static int provider_load(void *state, const uint8_t *in, uint32_t len) {
  struct Partner p = {0U, 0U};
  uint32_t i;
  (void)state;
  if (len != 8U) return 1;
  for (i = 0U; i < 4U; ++i) {
    p.x = (p.x << 8U) | in[i];
    p.collected = (p.collected << 8U) | in[4U + i];
  }
  if (p.x >= WORLD) return 1;
  partner = p;
  return 0;
}

static const SegaModProvider provider = {
    sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 10U, SEGA_MOD_PLATFORM, "players-example-native", 1U, provider_init, provider_phase, NULL, provider_save, provider_load,
    {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}};

const SegaModProvider *segarecomp_mod_provider(void **state_out) {
  if (state_out != NULL) *state_out = &partner;
  return &provider;
}
