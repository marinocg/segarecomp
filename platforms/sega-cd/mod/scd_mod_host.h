#ifndef SEGARECOMP_SEGA_CD_SCD_MOD_HOST_H
#define SEGARECOMP_SEGA_CD_SCD_MOD_HOST_H

/*
 * SEG-148-T005..T007 (ADR 0329): the program side of a Sega CD build with a scheduled mod. `segarecomp sega-cd build --mod-package` compiles the program runtime with SEGARECOMP_SCD_MOD=1 and links this
 * file, the ONE scheduler, the save-state codec, a generated constant artifact (identity, capabilities, declared ranges) and the provider: the package's own C11 units, or the Luau adapter
 * (scd_mod_luau.cpp), which defines the same `segarecomp_mod_provider` entry. A program without a mod links none of this.
 *
 * The driver options (parsed only by a mod program; with `--mod-frames` the program is driven one video frame at a time exactly as the live driver does it):
 *   --mod-frames N              run until N frames are finished (frame-end has run), then report. Needs --instruction-budget as every run does. Excludes --until-tick, --slice-*, --input-script.
 *   --mod-pad F:1:MASK[,...]    the port-1 pad from frame F on (F >= 1, ascending): the mask is sampled at the barrier before frame F begins, as the live driver samples the host pad
 *   --mod-ram OFF:LEN[,...]     work-RAM regions recorded after every finished frame (the first SCD_MOD_OBSERVE_FRAMES); the one option that also observes a live or ordinary run
 *   --mod-checkpoint N --mod-state-save FILE   capture at the barrier after N finished frames, verify the round trip, write the state
 *   --mod-state-load FILE       restore before running
 *   --mod-rewind N:K            capture in memory after N finished frames, run K more, restore, and continue: the rewind path of the same codec
 *   --mod-margin N              SEG-148-T015, a program whose mod draws: present every frame headlessly through the shared Genesis VDP presentation adapter with a per-side margin of N source pixels
 *                               (8..672; 0 = Original) and report each presented frame's extension result in MOD_SUMMARY (`present`). Needs --mod-frames.
 *   --mod-present-dir DIR       with --mod-margin: also write present_<onset>.rgb (RGB24, (width + 2 * margin) x height) and hud_<onset>.rgba for every presented frame, and present.jsonl: one line per
 *                               presented frame (the object of a `present.frames` entry), never truncated. `present.frames` keeps the first 256 frames; `present.totals` aggregates every one.
 * One `MOD_SUMMARY {json}` line goes to stderr.
 */
#include <stdio.h>

#include "scd_runtime.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SCD_MOD_OBSERVE_FRAMES 256U
#define SCD_MOD_OBSERVE_REGIONS 8U
#define SCD_MOD_OBSERVE_BYTES 256U /* all regions together */

/* Consumes one `--mod-*` option and its value. Returns 1 when consumed, 0 when `name` is not a mod option, -1 on a malformed value. */
int scd_mod_host_option(const char *name, const char *value);
/* 1 when the options ask for the frame driver. -1 when they are inconsistent. */
int scd_mod_host_frame_driven(void);
/* Loads the provider and attaches the scheduler. Call once, after the machine and its devices are set up and before its first run. Prints MOD_LOADED, or MOD_REFUSED with a stable class. 0 = ok. */
int scd_mod_host_attach(ScdMachine *machine);
/* The frame driver (only when scd_mod_host_frame_driven() == 1). Returns 0 and the machine's run result, or non-zero: a state operation failed (MOD_REFUSED already printed). */
int scd_mod_host_drive(ScdMachine *machine, ScdRunResult *result);
/* Prints MOD_SUMMARY and detaches. Safe without an attach. */
void scd_mod_host_finish(ScdMachine *machine, FILE *out);

#ifdef __cplusplus
}
#endif
#endif
