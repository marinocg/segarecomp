/* SEG-148-T015: the body of a synthetic, project-authored ABI 2 provider that authors widescreen presentation from the frame it is shown. It is compiled UNCHANGED for the Genesis
 * (widescreen_artist_gen.c) and for the Sega CD (widescreen_artist_scd.c, also the package source of tests/mod_scd_widescreen_test.py): both feature tables reach the same Genesis VDP render API and
 * frame view (segarecomp_mod_genesis_vdp.h). The including unit defines WsFeatures, WS_STATE and WS_ENTRY after including its platform header. In its render callback it submits
 *   - a scenery window of plane A around the picture: every cell left of the picture is tile 2, every cell right of it tile 3 (palette line 0), the picture's own cells tile 0;
 *   - one MOD_AUTHORED virtual sprite (presentation space, above everything) of one cell at picture x = -16, y = 8: authored pattern 1, every pixel colour 5 of authored palette line 1 ($00E0);
 *   - a fixed 8 x 8 overlay rectangle at (0, 0) whose colour is (0xFF, work RAM byte $10 of the view, 0x00, 0xFF): the frame's own work-RAM copy, visible in the picture;
 *   - the scene token "wide" and (mode 1) a placement for a margin that is not the frame's.
 * Modes 4-8 (SEG-148-T015, ABI minor 7): 4 = mode 1 with the HUD and the sprites bound to the view (view_bound); 5 = the normal frame with both bound; 6 = mode 1 with only the HUD bound;
 * 7 = (Sega CD) the HUD's blue channel is the low byte of main Word RAM word $100 read from the frame's Word RAM copy (frame.word_ram); when that copy is not main's (a scene whose Word RAM belongs to
 * the graphics side) the provider declines the whole frame as UNSUPPORTED_SCENE instead of drawing anything; 8 = mode 7 reading $20000 (outside main's 1M bank).
 * Sprite suppression (ADR 0360): when `suppress_count` is non-zero the callback names those entries with suppress_sprites (after its drawing). Modes 9-13 use it: 9 = only the suppression, nothing drawn;
 * 10 = the normal frame but the HUD declined; 11 = HUD bound to the view and a window too narrow for the margin (a cell goes unanswered during production); 12 = a virtual-sprite set the compositor rejects;
 * 13 = the virtual sprite is the only drawing; 14 = the normal frame but the SPRITES declined; 15 = as 11 with only the SPRITES bound to the view.
 * Strict C11, the package SDK allowlist only (no libc header). */
typedef struct WidescreenState {
  unsigned calls, views, overlay_status, scenery_status;
  uint64_t last_frame;
  uint32_t last_side, last_flags, last_requested, margin_seen;
  int mode; /* 0 normal; 1 declare the placement for another margin; 2 draw without asking for the view (ordinary route); 3 only overlay_rect (the capability probe); 4-8 see above */
  int word_status;     /* modes 7/8: the status of the Word RAM read */
  uint32_t word_value; /* and its value */
  uint32_t suppress_count;
  uint8_t suppress[4];
  int suppress_status;
} WidescreenState;
WidescreenState WS_STATE;

static GenesisVirtualSpriteSet ws_set;
static uint16_t ws_words[64 * 128];

static void ws_phase(void *state, const SegaModHost *host) {
  const WsFeatures *f = (const WsFeatures *)host->platform_features;
  const SegaGenesisFrameView *v;
  uint32_t side = 0U, cols, c, r, x0;
  uint8_t ram10 = 0U;
  (void)state;
  if (host->phase != SEGA_MOD_PHASE_RENDER) return;
  ++WS_STATE.calls;
  WS_STATE.last_frame = host->frame;
  if (f->render == NULL) return;
  if (WS_STATE.mode == 3) {
    WS_STATE.overlay_status = (unsigned)f->render->overlay_rect(0, 0, 8, 8, 0xFFFFFFFFU); /* no overlay.rgba grant: a capability fault */
    return;
  }
  v = f->frame;
  if (v != NULL) {
    ++WS_STATE.views;
    side = v->side;
    WS_STATE.last_side = v->side;
    WS_STATE.last_flags = v->flags;
    WS_STATE.last_requested = v->requested;
    if (v->work_ram != NULL) ram10 = v->work_ram[0x10];
  } else {
    uint32_t value = 0U;
    (void)f->render->view_margin(&side);
    if (host->read(1U, 0x10U, 1U, &value) == SEGA_MOD_OK) ram10 = (uint8_t)value; /* the render-phase work-RAM copy (space 1 is the work RAM on both platforms) */
  }
  (void)f->render->view_margin(&WS_STATE.margin_seen);
  if (WS_STATE.mode == 9) {
    WS_STATE.suppress_status = f->render->suppress_sprites(WS_STATE.suppress, WS_STATE.suppress_count);
    return;
  }
  {
    uint32_t blue = 0U;
    if (WS_STATE.mode == 7 || WS_STATE.mode == 8) {
      WS_STATE.word_value = 0U;
      WS_STATE.word_status = host->read(2U, WS_STATE.mode == 7 ? 0x100U : 0x20000U, 2U, &WS_STATE.word_value);
      if (WS_STATE.word_status != SEGA_MOD_OK) { /* not main's Word RAM at this frame: nothing of this frame is drawn */
        (void)f->render->decline(SEGA_GEN_COMPONENT_HUD | SEGA_GEN_COMPONENT_SCENERY | SEGA_GEN_COMPONENT_SPRITES, SEGA_GEN_REASON_UNSUPPORTED_SCENE);
        return;
      }
      blue = WS_STATE.word_value & 0xFFU;
    }
    if (WS_STATE.mode != 13) WS_STATE.overlay_status = (unsigned)f->render->overlay_rect(0, 0, 8, 8, 0xFF0000FFU | ((uint32_t)ram10 << 16U) | (blue << 8U));
  }
  (void)f->render->scene("wide", 4U);
  x0 = (side + 7U) / 8U + 1U;              /* whole cells left of the picture, plus one */
  cols = 40U + 2U * x0;
  if (cols > 128U) cols = 128U;
  if (WS_STATE.mode == 11 || WS_STATE.mode == 15) {   /* only the picture's own cells: every column beside the picture is unanswered */
    x0 = 0U;
    cols = 40U;
  }
  for (r = 0U; r < 32U; ++r)
    for (c = 0U; c < cols; ++c) {
      const int32_t cell = (int32_t)c - (int32_t)x0;
      ws_words[r * cols + c] = (uint16_t)(cell < 0 ? 2U : cell >= 40 ? 3U : 0U);
    }
  WS_STATE.scenery_status = (unsigned)f->render->scenery_window(0U, -(int32_t)x0, 0, cols, 32U, ws_words);
  {
    uint8_t *bytes = (uint8_t *)&ws_set;
    size_t i;
    for (i = 0U; i < sizeof ws_set; ++i) bytes[i] = 0U;   /* the package SDK allowlist has no <string.h> */
  }
  ws_set.space = GENESIS_VSPRITE_SPACE_PRESENTATION;
  ws_set.count = 1U;
  ws_set.sprites[0].provenance = GENESIS_VSPRITE_MOD_AUTHORED;
  ws_set.sprites[0].layer = GENESIS_VSPRITE_LAYER_ABOVE_ALL;
  ws_set.sprites[0].width_cells = 1U;
  ws_set.sprites[0].height_cells = 1U;
  ws_set.sprites[0].palette = 1U;
  ws_set.sprites[0].tile_index = 1U;
  ws_set.sprites[0].x = -16;
  ws_set.sprites[0].y = 8;
  for (c = 0U; c < 32U; ++c) ws_set.authored_vram[32U + c] = 0x55U;     /* pattern 1: every pixel colour 5 */
  ws_set.authored_cram[2U * 21U] = 0x00U; ws_set.authored_cram[2U * 21U + 1U] = 0xE0U; /* line 1 colour 5 = $00E0: green 7 */
  if (WS_STATE.mode == 12) ws_set.sprites[0].width_cells = 9U;   /* invalid: the whole set is rejected at composition */
  (void)f->render->virtual_sprites(&ws_set);
  {
    const int wrong = WS_STATE.mode == 1 || WS_STATE.mode == 4 || WS_STATE.mode == 6;
    if (side > 0U) (void)f->render->view_left(side, wrong ? side + 8U : side);
    if (WS_STATE.mode == 4 || WS_STATE.mode == 5) (void)f->render->view_bound(SEGA_GEN_COMPONENT_HUD | SEGA_GEN_COMPONENT_SPRITES);
    if (WS_STATE.mode == 6 || WS_STATE.mode == 11) (void)f->render->view_bound(SEGA_GEN_COMPONENT_HUD);
  }
  if (WS_STATE.mode == 10) (void)f->render->decline(SEGA_GEN_COMPONENT_HUD, SEGA_GEN_REASON_UNSUPPORTED_SCENE);
  if (WS_STATE.mode == 14) (void)f->render->decline(SEGA_GEN_COMPONENT_SPRITES, SEGA_GEN_REASON_UNSUPPORTED_SCENE);
  if (WS_STATE.mode == 15) (void)f->render->view_bound(SEGA_GEN_COMPONENT_SPRITES);
  if (WS_STATE.suppress_count != 0U) WS_STATE.suppress_status = f->render->suppress_sprites(WS_STATE.suppress, WS_STATE.suppress_count);
}

static const SegaModProvider ws_provider = {sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 7U, SEGA_MOD_PLATFORM, "synthetic-widescreen-artist", 1U, NULL, ws_phase, NULL, NULL, NULL,
                                            {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}};

const SegaModProvider *WS_ENTRY(void **state_out) {
  if (state_out != NULL) *state_out = NULL;
  return &ws_provider;
}
