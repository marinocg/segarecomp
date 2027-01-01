#ifndef SEGARECOMP_32X_SOUND_H
#define SEGARECOMP_32X_SOUND_H
// The Genesis sound processor and devices in a 32X, and the mix of both machines' sound.
#include "genesis_audio.h"
#include "machine.h"
#include "z80_machine.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
  GenesisZ80Machine z80;
  GenesisAudio audio;
  GenesisZ80BankView bank;
  s32x_machine *m;
  uint32_t unknown; // uploads the program has no compiled code for
} s32x_sound;
// The sound part has to stay where it is while the machine runs.
void s32x_sound_attach(s32x_sound *, s32x_machine *);
void s32x_sound_detach(s32x_sound *);
// Brings the sound to the machine's time; interleaved stereo at 44.1 kHz, as much as there is.
unsigned s32x_sound_read(s32x_sound *, int16_t *out, unsigned frames);
#ifdef __cplusplus
}
#endif
#endif
