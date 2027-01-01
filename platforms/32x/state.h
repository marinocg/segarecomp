#ifndef SEGARECOMP_32X_STATE_H
#define SEGARECOMP_32X_STATE_H
// A whole 32X between two frames (ADR 0425): the Genesis part as its own snapshot container, the rest
// as the structures it is kept in, packed. A state belongs to one program and one layout of the
// runtime; another build refuses it. Code, the cartridge and host choices are not in it.
#include "sound.h"
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
  uint64_t master; // the guest's time, in Genesis master clocks
  unsigned width, height;
  const uint8_t *picture; // width x height RGB565 pixels inside the state, or 0
} s32x_state_info;

// Whatever tells one program from another, 32 bytes. The state's own bytes are malloc'd. `picture`
// may be 0. Returns why it cannot be made, or 0.
const char *s32x_state_save(s32x_sound *, const uint8_t program[32], unsigned width, unsigned height, const uint8_t *picture,
                            uint8_t **data, uint32_t *size);
// The header and the checksum only.
const char *s32x_state_read(const uint8_t *data, size_t size, s32x_state_info *);
// Would it load, and with `commit` loads it. On a refusal the machine is as it was.
const char *s32x_state_load(s32x_sound *, const uint8_t program[32], const uint8_t *data, size_t size, int commit);
#ifdef __cplusplus
}
#endif
#endif
