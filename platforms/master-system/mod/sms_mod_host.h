#ifndef SEGARECOMP_MASTER_SYSTEM_SMS_MOD_HOST_H
#define SEGARECOMP_MASTER_SYSTEM_SMS_MOD_HOST_H

/*
 * SEG-147-T004/T006 (ADR 0325): the program side of a Master System build with a scheduled mod. `segarecomp build --luau-package` / `--native-package` links this file, the ONE scheduler, the presentation
 * compositor, a generated constant artifact (identity, capabilities, declared ranges) and the provider: the package's own C11 units, or the Luau adapter (sms_mod_luau.cpp), which defines the same
 * `segarecomp_mod_provider` entry. Both drivers (headless and viewer) use only this interface.
 */
#include <stdint.h>
#include <stdio.h>

#include "sms_machine.h"
#include "sms_mod_state.h"
#include "sms_pad.h"
#include "sms_render.h"
#include "sms_vdp.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SMS_MOD_OBSERVE_FRAMES 64U   /* per-frame observations kept (frames 0..63) */
#define SMS_MOD_OBSERVE_REGIONS 8U
#define SMS_MOD_OBSERVE_BYTES 1024U  /* all regions together */

/* Loads the provider and attaches the scheduler. Call once, after the devices are attached and before `sms_machine_reset`. Prints MOD_LOADED, or MOD_REFUSED with a stable class, to stderr. 0 = ok. */
int sms_mod_host_attach(SmsMachine *machine, SmsPad *pad, SmsVdp *vdp, SmsRenderer *renderer);
const SmsModState *sms_mod_host_state(void);
/* The identity a save state of this program is bound to: the effective cartridge image it was built from, and the package (variant) identity. */
void sms_mod_host_identity(uint8_t source_sha256[32], uint8_t variant_sha256[32]);
/* Composes the picture of the frame `framebuffer` with the mod's committed presentation. Returns 1 and writes 256 x height RGB888 when there is something to present; 0 (nothing written) for the
 * Vanilla picture: no render output, an empty one, or a faulted mod. */
int sms_mod_host_compose(const uint8_t *framebuffer, uint32_t height, uint8_t *rgb);

/* SEG-147-T013 (ADR 0356): authored widescreen. When the drawing mod was granted frame.sms_vdp the host owns an exact-frame raster journal attached to the renderer (otherwise there is none and the renderer is
 * the unchanged native one). `sms_mod_host_journal` returns it (NULL = none) so a driver can re-attach it after a renderer re-initialisation; `sms_mod_host_set_plan` sets the per-side margin the host plans
 * for 192- and 224-line frames (0 = Original), between guest frames only. */
SmsRasterJournal *sms_mod_host_journal(void);
void sms_mod_host_set_plan(uint32_t side_192, uint32_t side_224);
/* Plans both margins from "N:M" (TV 4:3 pixels) or "N:M:square" with the shared planner and sets them. 0 = planned (`json` gets the plan object), 1 = malformed or unplannable aspect, 2 = no journal
 * (the mod is not an authored widescreen mod). */
int sms_mod_host_plan_aspect(const char *text, char *json, size_t json_size);
/* Composes the authored widescreen surface of the presented frame (`sequence` = SmsRenderer::frames_completed after it). Writes res->width x height RGB888 into `rgb` (SMS_WIDE_MAX_BYTES) and fills `res`
 * and up to 4 overlay layers (borrowing the committed presentation's pixels, valid until the next frame). Returns 1 when something authored is to be presented, 0 for the Vanilla picture. */
struct SmsWideResult;
struct SvOverlayLayer;
int sms_mod_host_compose_wide(const uint8_t *framebuffer, uint32_t height, uint64_t sequence, uint8_t *rgb, struct SmsWideResult *res, struct SvOverlayLayer *layers, int *layer_count);

/* The viewer's authored presentation of the frame: 0 = nothing authored (present as before); 1 = `out` is an AUTHORED extended surface (genuine scenery served) and `native_rgb` (256 x height) the picture;
 * 2 = no genuine scenery: `native_rgb` holds the composed picture and `out` only the layers and the actor report (status Partial, no side) for the caller to attach to its own generic surface or offer as is. */
struct SvExtendedSurface;
int sms_mod_host_wide_surface(const uint8_t *framebuffer, uint32_t height, uint64_t sequence, uint8_t *native_rgb, struct SvExtendedSurface *out);

/* Headless evidence (never used by the viewer): after every finished frame, hash the presented picture; for frames 0..63 also keep its digest and the requested work-RAM samples.
 * `regions` is "<offset>:<length>[,...]" decimal, inside the 8 KiB work RAM, or NULL. Returns 0 on a malformed list. */
int sms_mod_host_observe(const char *regions);
/* 1 when any attached Luau mod hit a watchdog or memory fault: the run (or the refusal it caused) depends on host timing and is not replay-verifiable. 0 for native-only programs. */
int sms_mod_host_nondeterministic(void);
/* One `MOD_SUMMARY {json}` line. `extra` is "" or further JSON members starting with a comma. */
void sms_mod_host_summary(FILE *out, const char *extra);
/* SEG-147-T013: the last composed authored surface (*width x *height RGB888, layers included), or NULL without a journal. */
const uint8_t *sms_mod_host_last_wide(uint32_t *width, uint32_t *height);
/* Headless evidence (SEG-147-T013): one record per composed authored frame, in order (bounded; frames past the bound are counted in *dropped, never silently lost). Each record is the frame's
 * identity, the host's scenery decision (SmsWideReason; 0 = served), the produced surface's left columns and width, and whether a layer was composed. NULL without a journal. */
typedef struct SmsModWideTrace {
  uint64_t sequence;
  uint8_t scenery_reason, hud_served;
  uint16_t left, width;
} SmsModWideTrace;
#define SMS_MOD_WIDE_TRACE_MAX 262144U
const SmsModWideTrace *sms_mod_host_wide_trace(uint32_t *count, uint64_t *dropped);
/* The last presented picture (256 x *height RGB888), or NULL before the first finished frame. */
const uint8_t *sms_mod_host_last_presented(uint32_t *height);

#ifdef __cplusplus
}
#endif
#endif
