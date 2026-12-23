#ifndef SATURN_DERIVE_H
#define SATURN_DERIVE_H
#include "machine.h"
#include <stddef.h>

// One isolated derivation (ADR 0386): compiled guest code run on a blank master
// SH-2 with the firmware, the declared inputs and its own writes, nothing else.
// A device access, an exception, a read of memory neither declared nor written,
// a write to the firmware, or code no compiled image owns refuses it.
//
// `words` is one record of sat_derivation_words (entry, image, r0-r15, sr, gbr,
// output, length, budget, input count, then address and length per input) and
// `inputs` its concatenated input bytes. On success `out` receives `length`
// bytes and the function returns 0; otherwise `why` names the stop.
int sat_derive(const uint8_t *rom, const sat_dynamic *dynamic, unsigned count,
               const uint32_t *words, const uint8_t *inputs, uint8_t *out, char *why,
               size_t why_size);
// Words and input bytes one record occupies.
size_t sat_derivation_words_size(const uint32_t *words);
size_t sat_derivation_input_size(const uint32_t *words);
#endif
