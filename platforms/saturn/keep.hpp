#pragma once
// Save states of the whole program: the machine's (state.h) and, behind it, its mod's (ADR 0403).
extern "C" {
#include "machine.h"
#include "state.h"
#ifdef SATURN_MOD
#include "mod/sat_mod.h"
#endif
}
#include <array>
#include <cstdlib>

// All return null, or why not. A state that is refused has changed nothing.
inline const char *save_state(const sat_machine &m, const std::array<uint8_t, 32> &program,
                              unsigned width, unsigned height, const uint8_t *picture,
                              uint8_t **data, uint32_t *size) {
  const char *bad = sat_state_save(&m, program.data(), width, height, picture, data, size);
#ifdef SATURN_MOD
  if (!bad && (bad = sat_mod_save(data, size)))
    std::free(*data), *data = nullptr;
#endif
  return bad;
}
inline const char *read_state(const uint8_t *data, size_t size, sat_state_info *info) {
#ifdef SATURN_MOD
  if (const char *bad = sat_mod_load(data, &size, 0))
    return bad;
#endif
  return sat_state_read(data, size, info);
}
inline const char *load_state(sat_machine &m, const std::array<uint8_t, 32> &program,
                              const uint8_t *data, size_t size, bool commit) {
#ifdef SATURN_MOD
  size_t own = size;
  if (const char *bad = sat_mod_load(data, &own, 0))
    return bad;
  if (const char *bad = sat_state_load(&m, program.data(), data, own, 0); bad || !commit)
    return bad;
  if (const char *bad = sat_mod_load(data, &size, 1)) // the mod first: it may still refuse
    return bad;
#endif
  return sat_state_load(&m, program.data(), data, size, commit);
}
