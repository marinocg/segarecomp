/* Sega CD widescreen example, native C11 (SEG-148-T015, ADR 0358). EXPERIMENTAL. It targets the project-authored test disc `mod_widescreen` of tools/sega_cd_bios_loader_fixture.py, whose picture is
 * the backdrop and whose patterns 2 and 3 are solid colours 2 and 3. In the exact-frame `render` callback (frame.vdp is REQUIRED: the callback runs once per presented frame) it
 *   - reads one word of main Word RAM from the frame's Word RAM copy (frame.word_ram; the game's module runs from main-owned 2M Word RAM). When the copy is not main's (Word RAM belongs to the
 *     graphics side, e.g. a stamp scene) it declines the whole frame as UNSUPPORTED_SCENE: the frame is presented natively, nothing authored is claimed;
 *   - submits a scenery window of plane A around the picture (tile 2 left of it, tile 3 right of it, the picture's own cells left to the VDP's word 0);
 *   - places the widescreen view at the margin the host shows (view_left) and binds its HUD and virtual sprite to that view (view_bound): when the host withdraws the view, they go with it;
 *   - draws an 8 x 8 HUD rectangle whose blue channel is the low byte of the Word RAM word it read, and one authored 8 x 8 virtual sprite left of the picture.
 * A native provider is trusted code compiled into the program; it is not sandboxed. Strict C11, SDK headers only. */
#include <segarecomp_mod_scd.h>

#define WORD_RAM_PROBE 0x0000U /* main Word RAM: the first word of the game's module (the manifest declares exactly these two bytes) */

static GenesisVirtualSpriteSet g_set;
static uint16_t g_words[32U * 128U];

static void render(const SegaModHost *host, const SegaCdFeatures *f) {
  const SegaGenesisRenderApi *api = f->render;
  const uint32_t side = f->frame->side;
  uint32_t probe = 0U, cols, c, r, x0, i;
  if (host->read(SEGA_SCD_SPACE_MAIN_WORD_RAM, WORD_RAM_PROBE, 2U, &probe) != SEGA_MOD_OK) { /* not main's Word RAM at this frame's end */
    (void)api->decline(SEGA_GEN_COMPONENT_HUD | SEGA_GEN_COMPONENT_SCENERY | SEGA_GEN_COMPONENT_SPRITES, SEGA_GEN_REASON_UNSUPPORTED_SCENE);
    return;
  }
  (void)api->scene("wide", 4U);
  (void)api->overlay_rect(0, 0, 8, 8, 0xFF0000FFU | ((probe & 0xFFU) << 8U)); /* 0xRRGGBBAA */
  x0 = (side + 7U) / 8U + 1U; /* whole cells left of the picture, plus one */
  cols = 40U + 2U * x0;
  if (cols > 128U) cols = 128U;
  for (r = 0U; r < 32U; ++r)
    for (c = 0U; c < cols; ++c) {
      const int32_t cell = (int32_t)c - (int32_t)x0;
      g_words[r * cols + c] = (uint16_t)(cell < 0 ? 2U : cell >= 40 ? 3U : 0U);
    }
  (void)api->scenery_window(0U, -(int32_t)x0, 0, cols, 32U, g_words);
  {
    uint8_t *bytes = (uint8_t *)&g_set;
    for (i = 0U; i < sizeof g_set; ++i) bytes[i] = 0U; /* no <string.h> in the SDK allowlist */
  }
  g_set.space = GENESIS_VSPRITE_SPACE_PRESENTATION;
  g_set.count = 1U;
  g_set.sprites[0].provenance = GENESIS_VSPRITE_MOD_AUTHORED;
  g_set.sprites[0].layer = GENESIS_VSPRITE_LAYER_ABOVE_ALL;
  g_set.sprites[0].width_cells = 1U;
  g_set.sprites[0].height_cells = 1U;
  g_set.sprites[0].palette = 1U;
  g_set.sprites[0].tile_index = 1U;
  g_set.sprites[0].x = -16;
  g_set.sprites[0].y = 8;
  for (i = 0U; i < 32U; ++i) g_set.authored_vram[32U + i] = 0x55U;                    /* authored pattern 1: every pixel colour 5 */
  g_set.authored_cram[2U * 21U] = 0x00U; g_set.authored_cram[2U * 21U + 1U] = 0xE0U; /* authored line 1 colour 5 = $00E0 */
  (void)api->virtual_sprites(&g_set);
  if (side > 0U) (void)api->view_left(side, side); /* the view for the margin the host shows (Original shows none: then nothing is placed) */
  (void)api->view_bound(SEGA_GEN_COMPONENT_HUD | SEGA_GEN_COMPONENT_SPRITES);
}

static void phase(void *state, const SegaModHost *host) {
  const SegaCdFeatures *f = (const SegaCdFeatures *)host->platform_features;
  (void)state;
  if (host->phase != SEGA_MOD_PHASE_RENDER || f == NULL || f->size < sizeof(SegaCdFeatures) || f->render == NULL || f->frame == NULL) return;
  render(host, f);
}

static const SegaModProvider provider = {sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 7U, SEGA_MOD_PLATFORM, "scd-widescreen-example-native", 1U, NULL, phase, NULL, NULL, NULL,
                                         {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}};

const SegaModProvider *segarecomp_mod_provider(void **state_out) {
  if (state_out != NULL) *state_out = NULL;
  return &provider;
}
