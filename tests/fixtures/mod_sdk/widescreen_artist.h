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
 * scenery_approximate (SEG-148-T019, ADR 0362) is driven by the both_planes / approx_* / generic_b fields, on top of any mode.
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
  /* SEG-148-T019 (scenery_approximate). `both_planes`: plane A's window holds only the left cells and plane B's only the right cells, so each side of the picture is one plane's word. */
  uint32_t both_planes;
  uint32_t approx_planes;                 /* bit p: mark rows approx_from[p] .. approx_to[p] - 1 of plane p */
  uint32_t approx_from[2], approx_to[2];
  uint32_t generic_b;                     /* also answer every row of plane B with the VDP's own word (scenery_generic_rows) */
  uint32_t approx_probe;                  /* 1 NULL mask, 2 plane 2, 3 plane 0 twice, 4 rows approx_rows / mask_bytes approx_bytes / last byte approx_last; 5 only the call (capability probe); 6 the call at frame-end */
  uint32_t approx_rows, approx_bytes, approx_last;
  int approx_status;
  /* ADR 0380 (scenery_column_scroll): 1 values for both planes, 2 NULL, 3 plane 2, 4 plane 0 twice, 5 only the call (capability probe), 6 the call at frame-end, 7 first below the range, 8 one value too many, 9 no value */
  uint32_t column_probe;
  int column_status;
} WidescreenState;
WidescreenState WS_STATE;

static GenesisVirtualSpriteSet ws_set;
static uint16_t ws_words[64 * 128];

static void ws_mask(uint8_t mask[56], uint32_t from, uint32_t to) {
  uint32_t i;
  for (i = 0U; i < 56U; ++i) mask[i] = 0U;
  for (i = from; i < to && i < 448U; ++i) mask[i >> 3U] |= (uint8_t)(1U << (i & 7U));
}

static void ws_phase(void *state, const SegaModHost *host) {
  const WsFeatures *f = (const WsFeatures *)host->platform_features;
  const SegaGenesisFrameView *v;
  uint32_t side = 0U, cols, c, r, x0;
  uint8_t ram10 = 0U;
  (void)state;
  if (WS_STATE.approx_probe == 6U && host->phase == SEGA_MOD_PHASE_FRAME_END && f->render != NULL) {
    uint8_t mask[56];
    ws_mask(mask, 0U, 8U);
    WS_STATE.approx_status = f->render->scenery_approximate(0U, mask, 224U, 28U);
    return;
  }
  if (WS_STATE.column_probe == 6U && host->phase == SEGA_MOD_PHASE_FRAME_END && f->render != NULL) {
    static const int16_t one = 1;
    WS_STATE.column_status = f->render->scenery_column_scroll(0U, -1, &one, 1U);
    return;
  }
  if (host->phase != SEGA_MOD_PHASE_RENDER) return;
  ++WS_STATE.calls;
  WS_STATE.last_frame = host->frame;
  if (f->render == NULL) return;
  if (WS_STATE.column_probe == 5U) {
    static const int16_t one = 1;
    WS_STATE.column_status = f->render->scenery_column_scroll(0U, -1, &one, 1U);
    return;
  }
  if (WS_STATE.approx_probe == 5U) {
    uint8_t mask[56];
    ws_mask(mask, 0U, 8U);
    WS_STATE.approx_status = f->render->scenery_approximate(0U, mask, 224U, 28U);
    return;
  }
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
    if (WS_STATE.mode == 20) { /* ADR 0405: one word of sub PRG RAM (space 3) and one of sub Word RAM (space 5) from the frame's sub-memory copy */
      uint32_t prg = 0U, word = 0U;
      const int a = host->read(3U, 0x20000U, 2U, &prg), b = host->read(5U, 0x200U, 2U, &word);
      WS_STATE.word_status = a != SEGA_MOD_OK ? a : b;
      WS_STATE.word_value = (prg << 16U) | (word & 0xFFFFU);
    }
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
      ws_words[r * cols + c] = (uint16_t)(cell < 0 ? 2U : cell >= 40 && WS_STATE.both_planes == 0U ? 3U : 0U);
    }
  WS_STATE.scenery_status = (unsigned)f->render->scenery_window(0U, -(int32_t)x0, 0, cols, 32U, ws_words);
  if (WS_STATE.both_planes != 0U) {
    for (r = 0U; r < 32U; ++r)
      for (c = 0U; c < cols; ++c) ws_words[r * cols + c] = (uint16_t)((int32_t)c - (int32_t)x0 >= 40 ? 3U : 0U);
    (void)f->render->scenery_window(1U, -(int32_t)x0, 0, cols, 32U, ws_words);
  }
  {
    uint8_t mask[56];
    uint32_t p;
    if (WS_STATE.generic_b != 0U) {
      ws_mask(mask, 0U, 224U);
      (void)f->render->scenery_generic_rows(1U, mask, 224U, 28U);
    }
    for (p = 0U; p < 2U; ++p)
      if ((WS_STATE.approx_planes & (1U << p)) != 0U) {
        ws_mask(mask, WS_STATE.approx_from[p], WS_STATE.approx_to[p]);
        WS_STATE.approx_status = f->render->scenery_approximate(p, mask, 224U, 28U);
      }
    if (WS_STATE.column_probe != 0U) {
      static int16_t values[SEGA_GEN_COLUMN_SCROLL_COUNT + 1];
      const uint32_t all = SEGA_GEN_COLUMN_SCROLL_COUNT, k = WS_STATE.column_probe;
      for (p = 0U; p < all; ++p) values[p] = (int16_t)(p + 1U);
      if (k == 1U) {
        WS_STATE.column_status = f->render->scenery_column_scroll(0U, SEGA_GEN_COLUMN_SCROLL_FIRST, values, all);
        if (WS_STATE.column_status == SEGA_MOD_OK) WS_STATE.column_status = f->render->scenery_column_scroll(1U, 20, values, 3U);
      } else {
        if (k == 4U) (void)f->render->scenery_column_scroll(0U, -1, values, 1U);
        WS_STATE.column_status = f->render->scenery_column_scroll(k == 3U ? 2U : 0U, k == 7U ? SEGA_GEN_COLUMN_SCROLL_FIRST - 1 : k == 8U ? 20 : -1, k == 2U ? NULL : values, k == 8U ? 11U : k == 9U ? 0U : 1U);
      }
    }
    if (WS_STATE.approx_probe >= 1U && WS_STATE.approx_probe <= 4U) {
      ws_mask(mask, 0U, 8U);
      if (WS_STATE.approx_probe == 1U) WS_STATE.approx_status = f->render->scenery_approximate(0U, NULL, 224U, 28U);
      if (WS_STATE.approx_probe == 2U) WS_STATE.approx_status = f->render->scenery_approximate(2U, mask, 224U, 28U);
      if (WS_STATE.approx_probe == 3U) {
        (void)f->render->scenery_approximate(0U, mask, 224U, 28U);
        WS_STATE.approx_status = f->render->scenery_approximate(0U, mask, 224U, 28U);
      }
      if (WS_STATE.approx_probe == 4U) {
        if (WS_STATE.approx_bytes >= 1U && WS_STATE.approx_bytes <= 56U) mask[WS_STATE.approx_bytes - 1U] = (uint8_t)WS_STATE.approx_last;
        WS_STATE.approx_status = f->render->scenery_approximate(0U, mask, WS_STATE.approx_rows, WS_STATE.approx_bytes);
      }
    }
  }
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
