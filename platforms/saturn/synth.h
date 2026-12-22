#ifndef SEGARECOMP_SATURN_SYNTH_H
#define SEGARECOMP_SATURN_SYNTH_H
#include "machine.h"

// Turns the state of the SCSP's 32 voices into sound (ADR 0384). It only
// listens: nothing the console can read depends on it, so a machine without
// one runs exactly the same.
enum { SAT_SYNTH_FRAMES = 4096, SAT_SYNTH_CD = 4 * 588 };

typedef struct {
  uint16_t at;       // sample position from the start address
  uint32_t fraction; // of a sample, in 1/16384
  uint16_t level;    // attenuation of the envelope, 0 (full) to 0x3ff (silent)
  uint8_t stage;     // attack, decay 1, decay 2, release
  uint8_t looped, backward, playing;
  uint8_t lfo;
  uint16_t lfo_left;
} sat_voice;

// The effect processor: 128 steps a sample over what the voices send to it.
typedef struct {
  int32_t temp[128], mems[32], mixs[16], input, read_value; // 24 bits, mixs 20
  int32_t shifted;                                          // 26 bits
  int32_t y;
  uint16_t efreg[16], frc, adrs, turn, write_value;
  uint32_t address;
  uint8_t reading, writing;
  unsigned ring;          // the ring registers `echo` was made for
  uint16_t echo[0x10000]; // its delay memory, kept here so the console's own is not touched
} sat_effects;

typedef struct sat_synth {
  sat_voice voice[32];
  sat_effects fx;
  uint64_t sample; // samples made so far, on the console's own clock
  uint32_t noise;
  uint32_t keys; // as last executed; `execute` until the voices have taken them
  int execute;
  int16_t stack[64], delay[4]; // recent voice outputs, which other voices may modulate with
  unsigned position;
  unsigned count; // stereo frames waiting in `out`; the reader sets it to 0
  uint64_t lost;  // frames made while `out` was full
  // CD audio on its way to the chip's two external inputs.
  int16_t cd[SAT_SYNTH_CD][2], external[2];
  unsigned cd_at, cd_count;
  int16_t out[SAT_SYNTH_FRAMES][2];
} sat_synth;

void sat_synth_init(sat_synth *);
// Makes every sample before `sample` from the registers as they are now.
void sat_synth_run(sat_synth *, const sat_machine *, uint64_t sample);
// One 2352-byte frame of a playing audio track: 588 stereo samples, little-endian.
void sat_synth_cd(sat_synth *, const uint8_t *frame);
// At the next sample the voices whose key bit is set start, the others are released.
void sat_synth_keys(sat_synth *, uint32_t keys);
#endif
