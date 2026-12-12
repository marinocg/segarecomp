#ifndef SEGARECOMP_SEGA_CD_SCD_MOD_RENDER_H
#define SEGARECOMP_SEGA_CD_SCD_MOD_RENDER_H

/*
 * SEG-148-T015: the Sega CD side of the ONE Genesis VDP presentation adapter (platforms/genesis/viewer/mod_render_adapter.hpp). A Sega CD program whose mod draws (it was granted overlay.rgba,
 * scenery.words or frame.vdp) links scd_mod_render.cpp and is compiled with SEGARECOMP_SCD_MOD_RENDER=1; every other program links none of it.
 *
 * The adapter is bound to the ONE Sega CD mod scheduler: the render API calls are checked against that scheduler's phase and grants, a callback that did not fault commits its output, and the producer of
 * the presented frame (scd_present_frame -> genesis_frame_extension_run -> genesis_vdp_produce_extension) asks the compatibility table for it exactly as on the Genesis. An exact-frame provider (it
 * REQUIRES frame.vdp) has its render callback run inside that producer call, once per presented frame. An ordinary provider's output is served only for the frame presented at the onset whose render
 * phase produced it. The work-RAM copy the producer hands out is the main work RAM after that onset's frame-end. Nothing here advances a processor or touches Word RAM ownership, communication flags,
 * DMA or interrupts.
 */
#include <stdint.h>
#include <stdio.h>

#include "scd_mod_scheduler.h"

#ifdef __cplusplus
extern "C" {
#endif

struct GenesisFrameExtension;
struct GenesisNativeCompat;

/* Before scd_mod_scheduler_attach: binds the adapter to `scheduler`, replaces `config->provider` with a copy whose `phase` is wrapped (`config->provider` must stay valid for the session) and sets
 * `config->render_api` / `config->vdp_helpers`. */
void scd_mod_render_prepare(ScdModScheduler *scheduler, ScdModConfig *config);
/* After a successful attach: publishes the compatibility table and the grants on the machine (ScdMachine::mod_present_compat / mod_present_caps) for a presentation target the program's viewer attaches.
 * 0 = the mod draws, 1 = it was granted nothing to present (no table is published). */
int scd_mod_render_attached(ScdMachine *machine);
/* The scheduler's frame observer: frame `frame` is finished (frame-end and render have run). Copies the main work RAM into the attached target's compatibility buffer, stamped with the onset that presents it. */
void scd_mod_render_frame_done(ScdMachine *machine, uint64_t frame);

/* ---- the headless observation of tests and tools (the program's `--mod-margin` / `--mod-present-dir`) ---- */
/* Attaches a presentation target with a fixed per-side margin (0 = Original: nothing of the extension is shown, the provider's HUD and in-picture sprites are still served) and enables presentation.
 * `dir` (may be NULL) receives one file per presented frame: present_<onset>.rgb (RGB24, (width + 2 * side) x height; with virtual sprites composed when they drew) and hud_<onset>.rgba (the fixed overlay,
 * overlay_w x overlay_h RGBA) when there is one, and present.jsonl (one JSON line per presented frame, streamed). Returns 0, or 1 when the margin is out of range or present.jsonl cannot be created. */
int scd_mod_render_headless(ScdMachine *machine, uint32_t margin, const char *dir);
/* After every run slice of the headless driver: records the frame presented since the previous call (if any). */
void scd_mod_render_headless_collect(ScdMachine *machine);
/* Appends `,"present":{...}` (the margin, the exact-frame callbacks, one entry per recorded frame (the first 256), and `totals`: the whole-run aggregates of every presented frame) to MOD_SUMMARY.
 * Nothing when no headless target was attached. */
void scd_mod_render_summary(FILE *out);

#ifdef __cplusplus
}
#endif
#endif
