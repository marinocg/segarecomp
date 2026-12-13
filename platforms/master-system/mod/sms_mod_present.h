#ifndef SEGARECOMP_MASTER_SYSTEM_SMS_MOD_PRESENT_H
#define SEGARECOMP_MASTER_SYSTEM_SMS_MOD_PRESENT_H

/*
 * SEG-147-T006 (ADR 0325): the presentation-only output of a Master System mod and its ONE compositor. This module has no machine, memory or VDP argument anywhere: it reads a finished framebuffer
 * (256 x height CRAM colour values) and writes host RGB, so no presentation request can change guest state, a guest digest, a save state or a replay. Integer only; identical on every host.
 *
 * Each request function validates its arguments and answers SEGA_MOD_OK, SEGA_MOD_E_RANGE or SEGA_MOD_E_BUDGET; phase and capability are the scheduler's checks.
 */
#include <stdint.h>

#include <segarecomp_mod_sms.h>

#include "sms_render.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SMS_MOD_OVERLAY_BYTES (SEGA_SMS_SCREEN_WIDTH * SEGA_SMS_SCREEN_MAX_HEIGHT * 4U)
#define SMS_MOD_RGB_MAX_BYTES (SEGA_SMS_SCREEN_WIDTH * SEGA_SMS_SCREEN_MAX_HEIGHT * 3U)
#define SMS_MOD_COORD_MAX 4096

typedef struct SmsModSprite {
  int32_t x, y;
  uint8_t w, h, flags;
  uint16_t tile;
} SmsModSprite;

/* SEG-147-T013 (ADR 0356): the authored widescreen part of one frame's presentation (SegaSmsWidescreenApi). Bounded, preallocated, validated at submission. */
#define SMS_MOD_LAYERS_MAX 4U
#define SMS_MOD_LAYER_SIDE_MAX 128U
#define SMS_MOD_LAYER_PIXELS 32768U
#define SMS_MOD_BITMAPS_MAX 8U
#define SMS_MOD_SCENE_BYTES 32U
typedef struct SmsModWindow {
  int32_t x0, y0;
  uint32_t cols, rows, first; /* `first`: index of the window's first word in `window_words` */
} SmsModWindow;
typedef struct SmsModLayer {
  uint8_t declared;
  uint8_t with_scenery; /* SEGA_SMS_LAYER_WITH_SCENERY: composed only when the frame's scenery is served */
  uint32_t anchor, reference, z, w, h, first; /* `first`: the layer's first pixel in `layer_rgba` (pixels) */
  int32_t dx, dy;
} SmsModLayer;

typedef struct SmsModPresentation {
  uint32_t draws, sprite_count;          /* accepted requests */
  uint8_t has_overlay, has_palette, has_scroll;
  int32_t dx, dy;
  uint8_t mapped[64];                    /* palette: 1 = `colour[v]` replaces the CRAM colour v */
  uint32_t colour[64];                   /* 0xRRGGBB */
  uint8_t patterns[SEGA_SMS_SPRITE_PATTERNS * 32U];
  uint8_t sprite_colours[16];
  SmsModSprite sprites[SEGA_SMS_SPRITES_MAX];
  uint8_t overlay[SMS_MOD_OVERLAY_BYTES]; /* RGBA; meaningful only while has_overlay */
  /* ---- SEG-147-T013 ---- */
  uint32_t window_count, window_words_used;
  SmsModWindow windows[SEGA_SMS_SCENERY_WINDOWS_MAX];
  uint16_t window_words[SEGA_SMS_SCENERY_WORDS_MAX];
  uint8_t scenery_set[SEGA_SMS_SCENERY_PATTERNS / 8U]; /* bit i: scenery pattern i was submitted this frame (an unsubmitted POOL pattern is an unanswered cell, never stale art) */
  uint8_t scenery_patterns[SEGA_SMS_SCENERY_PATTERNS * 32U];
  uint8_t has_placement;
  uint32_t left_px, margin_px;
  uint32_t vsprite_count;
  SegaSmsVirtualSprite vsprites[SEGA_SMS_VSPRITES_MAX];
  uint32_t layer_pixels_used, bitmaps;
  SmsModLayer layers[SMS_MOD_LAYERS_MAX + 1U]; /* index 1..4 */
  uint8_t layer_rgba[SMS_MOD_LAYER_PIXELS * 4U];
  uint32_t declined, decline_reason;
  char scene[SMS_MOD_SCENE_BYTES + 1U];
} SmsModPresentation;

/* Empties the presentation (the overlay pixels are cleared lazily by the first draw). */
void sms_mod_present_clear(SmsModPresentation *p);
/* 1 when nothing was requested: composing it is the Vanilla picture. */
int sms_mod_present_is_empty(const SmsModPresentation *p);

int sms_mod_present_rect(SmsModPresentation *p, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgba);
int sms_mod_present_text(SmsModPresentation *p, int32_t x, int32_t y, const char *ascii, uint32_t len, uint32_t rgba);
int sms_mod_present_palette(SmsModPresentation *p, uint32_t cram_value, uint32_t rgb);
int sms_mod_present_scroll(SmsModPresentation *p, int32_t dx, int32_t dy);
int sms_mod_present_sprite_pattern(SmsModPresentation *p, uint32_t index, const uint8_t rows[32]);
int sms_mod_present_sprite_colors(SmsModPresentation *p, const uint8_t cram[16]);
int sms_mod_present_sprite_add(SmsModPresentation *p, int32_t x, int32_t y, uint32_t width_cells, uint32_t height_cells, uint32_t tile, uint32_t flags);

/* SEG-147-T013: the SegaSmsWidescreenApi requests (argument rules only; capability and phase are the scheduler's). */
int sms_mod_present_scenery_window(SmsModPresentation *p, int32_t cell_x0, int32_t cell_y0, uint32_t cols, uint32_t rows, const uint16_t *words);
int sms_mod_present_scenery_pattern(SmsModPresentation *p, uint32_t index, const uint8_t rows[32]);
int sms_mod_present_view_left(SmsModPresentation *p, uint32_t left_px, uint32_t margin_px);
int sms_mod_present_vsprite(SmsModPresentation *p, const SegaSmsVirtualSprite *sprite);
int sms_mod_present_layer(SmsModPresentation *p, uint32_t index, uint32_t anchor, uint32_t reference, int32_t dx, int32_t dy, uint32_t w, uint32_t h, uint32_t z);
int sms_mod_present_bitmap(SmsModPresentation *p, uint32_t index, int32_t x, int32_t y, uint32_t w, uint32_t h, const uint8_t *rgba, uint32_t stride_bytes);
int sms_mod_present_decline(SmsModPresentation *p, uint32_t components, uint32_t reason);
int sms_mod_present_scene(SmsModPresentation *p, const char *id, uint32_t len);
/* 1 when the presentation holds any SEG-147-T013 output (windows, placement, virtual sprites, layers or a decline). */
int sms_mod_present_has_widescreen(const SmsModPresentation *p);

/* Writes 256 x height RGB888 into `rgb` from the framebuffer (CRAM colour values, row-major) and `p` (NULL = nothing: the Vanilla expansion). `height` <= 224. */
void sms_mod_present_compose(const SmsModPresentation *p, const uint8_t *framebuffer, uint32_t height, uint8_t *rgb);
/* The same picture written at column `x0` of a wider RGB888 surface whose rows are `pitch_pixels` pixels (SEG-147-T013: the native picture inside an authored widescreen surface). */
void sms_mod_present_compose_at(const SmsModPresentation *p, const uint8_t *framebuffer, uint32_t height, uint8_t *rgb, uint32_t pitch_pixels, uint32_t x0);
/* Only the part drawn over the picture: the mod's legacy authored sprites (clipped to the picture) and the fixed overlay, at column `x0` of the surface. */
void sms_mod_present_draw_top(const SmsModPresentation *p, uint32_t height, uint8_t *rgb, uint32_t pitch_pixels, uint32_t x0);

#ifdef __cplusplus
}
#endif
#endif
