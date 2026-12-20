#ifndef SEGARECOMP_SATURN_SOUND_H
#define SEGARECOMP_SATURN_SOUND_H
#include "machine.h"

int sat_audio_return(sat_machine *, int, uint32_t *);
int sat_audio_read(sat_machine *, uint32_t, unsigned, uint32_t *);
int sat_audio_write(sat_machine *, uint32_t, unsigned, uint32_t);
sh2_stop sat_audio_step(sat_machine *, unsigned *);
static inline int m68k_indirect_target_member(const uint32_t *set, unsigned count, uint32_t pc) {
  for (unsigned i = 0; i < count; ++i)
    if (set[i] == pc)
      return 1;
  return 0;
}
#endif
