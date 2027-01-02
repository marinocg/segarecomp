#pragma once
// Save states of the whole program: the machine's (state.h), behind it its mod's (ADR 0403) and,
// for a game on several discs, which of them was in the drive (ADR 0433).
#include "discs.hpp"
extern "C" {
#include "machine.h"
#include "state.h"
#ifdef SATURN_MOD
#include "mod/sat_mod.h"
#endif
}
#include <array>
#include <cstdlib>
#include <cstring>

// The disc's number and "SDSC" end the state of a game on several discs.
inline unsigned state_disc(const Discs &discs, const uint8_t *data, size_t *size) {
  if (discs.count() < 2)
    return discs.number();
  if (*size < 5 || std::memcmp(data + *size - 4, "SDSC", 4))
    return 0;
  *size -= 5;
  return data[*size];
}

// All return null, or why not. A state that is refused has changed nothing.
inline const char *save_state(const sat_machine &m, const Discs &discs,
                              const std::array<uint8_t, 32> &program, unsigned width,
                              unsigned height, const uint8_t *picture, uint8_t **data,
                              uint32_t *size) {
  const char *bad = sat_state_save(&m, program.data(), width, height, picture, data, size);
#ifdef SATURN_MOD
  if (!bad && (bad = sat_mod_save(data, size)))
    std::free(*data), *data = nullptr;
#endif
  if (bad || discs.count() < 2)
    return bad;
  auto *more = static_cast<uint8_t *>(std::realloc(*data, size_t{*size} + 5));
  if (!more) {
    std::free(*data), *data = nullptr;
    return "There is not enough memory.";
  }
  more[*size] = static_cast<uint8_t>(discs.number());
  std::memcpy(more + *size + 1, "SDSC", 4);
  *data = more, *size += 5;
  return nullptr;
}
inline const char *read_state(const Discs &discs, const uint8_t *data, size_t size,
                              sat_state_info *info) {
  if (!state_disc(discs, data, &size) && discs.count() > 1)
    return "The state does not say which disc it is of.";
#ifdef SATURN_MOD
  if (const char *bad = sat_mod_load(data, &size, 0))
    return bad;
#endif
  return sat_state_read(data, size, info);
}
inline const char *load_state(sat_machine &m, Discs &discs, const std::array<uint8_t, 32> &program,
                              const uint8_t *data, size_t size, bool commit) {
  const unsigned disc = state_disc(discs, data, &size);
  if (!disc && discs.count() > 1)
    return "The state does not say which disc it is of.";
  size_t own = size;
#ifdef SATURN_MOD
  if (const char *bad = sat_mod_load(data, &own, 0))
    return bad;
#endif
  const auto check = [&] { return sat_state_load(&m, program.data(), data, own, 0); };
  if (const char *bad = m.cd ? discs.as(disc, *m.cd, check) : check(); bad || !commit)
    return bad;
  if (disc != discs.number() && (!discs.read(disc) || !discs.put(*m.cd)))
    return "The disc this state is of could not be read.";
#ifdef SATURN_MOD
  sat_mod_discs(discs.number(), discs.count());
  if (const char *bad = sat_mod_load(data, &size, 1)) // the mod first: it may still refuse
    return bad;
#endif
  return sat_state_load(&m, program.data(), data, own, 1);
}
