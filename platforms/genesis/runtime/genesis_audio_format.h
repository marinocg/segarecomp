/* SEG-032-T009 (contract section 11): the frozen audio artifact format, dependency-free so the viewer adapter can use it too.
 * Each value appears exactly once in code. */
#ifndef SEGARECOMP_GENESIS_AUDIO_FORMAT_H
#define SEGARECOMP_GENESIS_AUDIO_FORMAT_H

#include <stdint.h>

#define GENESIS_MIXER_RATE_HZ UINT64_C(44100)
#define GENESIS_MIXER_CHANNELS 2U
/* ADR 0408: levels as Genesis Plus GX's defaults have them (itself matched to a Model 1 VA4). All four PSG channels at full volume span
 * 4 x 4,200; one FM channel spans +-8,192, which is the YM2612 library's output x 390/256 (it returns the six channels x 128/6 x 64/65). */
#define GENESIS_MIXER_PSG_SCALED_MAX UINT64_C(16800) /* the PSG's unipolar full scale after decimation */
#define GENESIS_MIXER_YM_GAIN_NUM 195
#define GENESIS_MIXER_YM_GAIN_DEN 128
#define GENESIS_MIXER_DC_SHIFT 9 /* one-pole DC blocker, pole 1 - 2^-9 (about 14 Hz at 44.1 kHz) */
#define GENESIS_PSG_CLOCK_DIVIDER 15U               /* master ticks per PSG input clock (= the Z80 clock) */

#endif
