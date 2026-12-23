#ifndef SEGARECOMP_SATURN_STATE_H
#define SEGARECOMP_SATURN_STATE_H
#include "machine.h"
#include <stddef.h>

// A whole machine between two fields (ADR 0393): the structures as they are, packed. A state
// belongs to one program and one layout of the runtime; another build refuses it. Host choices,
// media and code are not in it and stay as they are when one is loaded.
typedef struct {
  uint64_t tick;
  unsigned width, height;
  const uint8_t *picture; // width x height RGB565 pixels inside the state, or NULL
} sat_state_info;

// Whatever tells one program from another, 32 bytes. The state's own bytes are malloc'd. `picture`
// may be NULL. Returns why it cannot be made, or NULL.
const char *sat_state_save(const sat_machine *, const uint8_t program[32], unsigned width,
                           unsigned height, const uint8_t *picture, uint8_t **data, uint32_t *size);
// The header and the checksum only.
const char *sat_state_read(const uint8_t *data, size_t size, sat_state_info *);
// Would it load, and with `commit` loads it. On a refusal the machine is as it was.
const char *sat_state_load(sat_machine *, const uint8_t program[32], const uint8_t *data,
                           size_t size, int commit);
#endif
