#ifndef SEGARECOMP_DREAMCAST_SOUND_H
#define SEGARECOMP_DREAMCAST_SOUND_H
// The AICA: 64 voices, an effect processor, timers and interrupts, next to the ARM7DI and its 2 MiB of memory. Between sound.c (registers,
// time, the processor) and synth.c (everything that makes samples).
#include "machine.h"

enum { DC_VOICES = 64, DC_ATTACK = 0, DC_DECAY1, DC_DECAY2, DC_RELEASE, DC_SILENT = 0x3ff };

typedef struct {
  uint16_t at, ahead;            // the sample that plays and the one after it, which the output lies between
  uint32_t fraction;             // of a sample, in 1/1024
  int16_t current, next;
  uint8_t playing, ending, looping;  // ending: nothing comes after `at`. looping: `ahead` is back at the loop's start
  uint8_t looped;                // the loop's end was passed since this was last asked
  int32_t signal, quant, loop_signal, loop_quant;  // the ADPCM decoder, and what it was at the loop's start
  uint8_t stage, filter_stage;
  uint16_t level;                // attenuation of the envelope: 0 to 0x3ff, 64 is 6 dB
  uint32_t clock, filter_clock;  // toward the next step
  uint16_t cutoff;
  int32_t before[2];             // the filter's last outputs
  uint8_t lfo;
  uint16_t lfo_left;
} dc_voice;

typedef struct {
  int32_t temp[128], mems[32], mixs[16];  // 24 bits, mixs 20
  int16_t efreg[16], exts[2];
  uint32_t turn;                          // counts down once a sample
} dc_effects;

extern uint32_t dc_sound_registers[0x2000];  // 16 bits in every 4 bytes
extern dc_voice dc_voices[DC_VOICES];
extern dc_effects dc_effect;

void dc_synth_start(void);
void dc_synth_keys(void);   // KYONEX: every voice takes its key bit
void dc_synth_sample(void);
#endif
