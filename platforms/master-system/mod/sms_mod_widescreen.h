#ifndef SEGARECOMP_MASTER_SYSTEM_SMS_MOD_WIDESCREEN_H
#define SEGARECOMP_MASTER_SYSTEM_SMS_MOD_WIDESCREEN_H

/*
 * SEG-147-T013 (ADR 0356): the ONE authored widescreen composer of the Master System. It turns a mod's committed presentation (scenery windows, placement, virtual sprites) and the exact-frame raster
 * journal of the native frame being presented into a presented surface of `left + 256 + right` columns. It reads only: the finished framebuffer, the published SmsRasterFrame and the presentation. It never
 * touches a machine, VRAM, CRAM, a register, a digest or a save state, so Vanilla guest execution and the native framebuffer cannot depend on it.
 *
 * Truthfulness (fail closed). The authored scenery of a frame is SERVED only when every planned outside column of every line (and columns 0..7 of a line with the left-column blank) is answered by a provider
 * window with a usable word, the journal describes exactly that frame, VRAM was stable through the active display, no line has the vertical-scroll lock, the provider's placement was computed for the frame's
 * margin, and the provider did not decline scenery. Otherwise nothing of the scenery is used (never a partial or invented column) and `scenery_reason` says why; the host then presents generically. Virtual
 * sprites marked VERIFIED are drawn only from the frame's own journaled VRAM; anything else is AUTHORED decoration. Pure integer code; identical on every host; bounded by the static surface below.
 */
#include <stddef.h>
#include <stdint.h>

#include <segarecomp_mod_sms.h>

#include "sms_mod_present.h"
#include "sms_render.h"
#include "sv_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SMS_WIDE_MAX_WIDTH (SMS_FB_WIDTH + 2U * SEGA_SMS_MARGIN_MAX)
#define SMS_WIDE_MAX_BYTES ((size_t)SMS_WIDE_MAX_WIDTH * SMS_FB_MAX_HEIGHT * 3U)

typedef enum SmsWideReason {
  SMS_WIDE_OK = 0,
  SMS_WIDE_NO_PRESENTATION, /* no committed presentation for the frame (no render output, faulted mod) */
  SMS_WIDE_STALE,           /* the presentation or journal belongs to another frame (restore, reset, rewind, skipped callback) */
  SMS_WIDE_NO_FRAME,        /* no journaled frame for the presented one */
  SMS_WIDE_NO_PLAN,         /* the host planned no margin (Original, 4:3) */
  SMS_WIDE_NO_WINDOW,       /* the provider submitted no scenery window */
  SMS_WIDE_MISSING_CELL,    /* a planned cell lies outside every window */
  SMS_WIDE_UNAVAILABLE_CELL,/* the provider marked a needed cell SEGA_SMS_CELL_UNAVAILABLE */
  SMS_WIDE_POOL_PATTERN,    /* a POOL cell names a pattern not submitted this frame */
  SMS_WIDE_VSCROLL_LOCK,    /* R0 bit 7 on a displayed line: the right columns have no defined vertical scroll */
  SMS_WIDE_VRAM_UNSTABLE,   /* VRAM changed during the active display: one snapshot cannot describe every line */
  SMS_WIDE_PLACEMENT,       /* the placement was computed for another margin (aspect change) */
  SMS_WIDE_DECLINED,        /* the provider declined the component */
  SMS_WIDE_UNVERIFIED       /* a VERIFIED virtual sprite without the frame's own VRAM */
} SmsWideReason;
const char *sms_wide_reason_name(SmsWideReason reason);

typedef struct SmsWideResult {
  uint64_t sequence;
  uint32_t height, side;     /* the planned per-side margin of the frame */
  uint32_t width, left, right; /* the produced surface: `left` columns, the picture, `right` columns (width = 256 when nothing extends) */
  uint8_t scenery_served;    /* 1: the extension columns are genuine provider-answered world cells */
  SmsWideReason scenery_reason;
  uint32_t scenery_pixels;   /* produced outside pixels (and masked-column pixels) answered by windows */
  uint32_t scenery_pool_pixels; /* of those, pixels whose pattern is provider-owned art (SEGA_SMS_CELL_POOL), not the frame's VRAM */
  uint32_t hardware_spill_pixels;
  uint8_t sprites_served;
  SmsWideReason sprite_reason;
  uint32_t vs_verified_picture, vs_verified_left, vs_verified_right; /* drawn pixels of SEGA_SMS_ACTOR_VERIFIED sprites: the ART is checked to be this frame's VRAM; the actor's existence and
                                                                      * position are the provider's claim (the host never verifies gameplay state) */
  uint32_t vs_authored_picture, vs_authored_left, vs_authored_right;
  uint32_t declined, decline_reason;
  uint8_t hud_served;        /* 1: at least one overlay layer of the frame is composed (independent, or geometry-dependent with served scenery) */
  uint32_t layers_composed, layers_dropped; /* declared layers composed; SEGA_SMS_LAYER_WITH_SCENERY layers dropped because the scenery was not served */
  char scene[SMS_MOD_SCENE_BYTES + 1U];
} SmsWideResult;

/* Composes the presented surface of the native frame `framebuffer` (256 x height CRAM values, identity `sequence`). `p` is the mod's committed presentation and `p_sequence` the journal sequence its render
 * callback described (0 = none); `frame` the journal's published frame (NULL = none). Writes width x height RGB888 (pitch width * 3) into `rgb` (at least SMS_WIDE_MAX_BYTES) and fills `out`. Returns 1 when
 * the surface differs from the plain native picture (anything authored was drawn or the scenery was served), else 0 (the caller presents Vanilla). */
int sms_mod_widescreen_compose(const SmsModPresentation *p, uint64_t p_sequence, const SmsRasterFrame *frame, const uint8_t *framebuffer, uint32_t height, uint64_t sequence, uint8_t *rgb,
                               SmsWideResult *out);
/* The shared overlay layers of the presentation (index order 1..4), borrowing its pixels; 0 when there are none, the presentation is not bound to `sequence`, or HUD was declined. A layer declared with
 * SEGA_SMS_LAYER_WITH_SCENERY is returned only when `scenery_served` (the frame's compose result) is 1: geometry-dependent output is never composed against other geometry. */
int sms_mod_widescreen_layers(const SmsModPresentation *p, uint64_t p_sequence, uint64_t sequence, int scenery_served, SvOverlayLayer out[SMS_MOD_LAYERS_MAX]);
/* Headless evidence: blends the layers over a composed surface exactly as the shared host plans them for a view of `left` + 256 + `right` visible columns. */
void sms_mod_widescreen_blend_layers(const SvOverlayLayer *layers, int count, uint8_t *rgb, const SmsWideResult *res);

#ifdef __cplusplus
}
#endif
#endif
