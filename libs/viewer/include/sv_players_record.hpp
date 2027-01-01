// ADR 0420: the recorder of the native SDK's render.players: the pictures a mod draws for each player, checked in its `render` callback, copied and committed with it. A headless program records the same and shows
// nothing. Header-only and free of any console type: a console's mod host binds it to its own scheduler, as sv_canvas_record.hpp.
#pragma once

#include "sv_players_store.h"

extern "C" {
#include <segarecomp_mod.h>
#include <segarecomp_mod_players.h>
}

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace segarecomp::players {

struct Binding {
  bool (*in_render)() = nullptr;
  void (*fault)(const char *cause) = nullptr;
  bool (*callback_ok)() = nullptr;
  bool (*usable)() = nullptr;
  int (*processor)(std::uint32_t percent) = nullptr;   // ADR 0422: the console's scheduler checks and commits it
};
struct Picture { std::vector<std::uint8_t> rgb; std::uint32_t w = 0, h = 0, flags = 0; };
struct State {
  Binding bind;
  Picture staged[4], shown[4];   // of player 1 and 2, then their small ones
  SvPlayersStore store{};
  std::uint32_t online = 0;
  std::uint64_t pictures[2] = {0, 0}, digest = 14695981039346656037ULL;
};
inline std::unique_ptr<State> &slot() { static std::unique_ptr<State> s; return s; }
inline State &state() { return *slot(); }

inline std::uint32_t api_online() { return slot() ? state().online : 0U; }
inline int api_view(std::uint32_t player, std::uint32_t w, std::uint32_t h, const std::uint8_t *rgba, std::uint32_t flags) {
  if (!slot()) return SEGA_MOD_E_PHASE;
  State &s = state();
  if (!s.bind.in_render()) { s.bind.fault("phase"); return SEGA_MOD_E_PHASE; }
  if (player < 1U || player > 2U || w == 0U || h == 0U || w > SEGA_MOD_PLAYERS_VIEW_MAX_WIDTH || h > SEGA_MOD_PLAYERS_VIEW_MAX_HEIGHT || (w > SEGA_MOD_PLAYERS_VIEW_WIDTH && w % 2U != 0U) || rgba == nullptr || flags > SEGA_MOD_PLAYERS_SMALL || (flags == SEGA_MOD_PLAYERS_SMALL && w > SEGA_MOD_PLAYERS_VIEW_WIDTH)) {
    s.bind.fault("range");
    return SEGA_MOD_E_RANGE;
  }
  Picture &p = s.staged[player - 1U + (flags == SEGA_MOD_PLAYERS_SMALL ? 2U : 0U)];
  const std::size_t n = static_cast<std::size_t>(w) * h;
  p.w = w; p.h = h; p.flags = flags;
  p.rgb.resize(n * 3U);
  for (std::size_t i = 0; i < n; ++i) { p.rgb[3U * i] = rgba[4U * i]; p.rgb[3U * i + 1U] = rgba[4U * i + 1U]; p.rgb[3U * i + 2U] = rgba[4U * i + 2U]; }
  return SEGA_MOD_OK;
}
inline int api_processor(std::uint32_t percent) { return slot() && state().bind.processor != nullptr ? state().bind.processor(percent) : SEGA_MOD_E_PHASE; }
inline const SegaModPlayersApi *api() {
  static const SegaModPlayersApi table = {static_cast<std::uint32_t>(sizeof(SegaModPlayersApi)), 0U, api_online, api_view, api_processor};
  return &table;
}

inline void bind(const Binding &binding) { slot() = std::make_unique<State>(); state().bind = binding; }
inline void set_online(bool online) { if (slot()) state().online = online ? 1U : 0U; }

// Around the drawing mod's `render` callback.
inline void begin() { if (slot()) for (Picture &p : state().staged) p.w = 0; }
inline void finish() {
  if (!slot()) return;
  State &s = state();
  const bool ok = s.bind.callback_ok();
  for (unsigned i = 0; i < 4U; ++i) {
    if (ok && s.staged[i].w != 0U) {
      std::swap(s.shown[i], s.staged[i]);
      if (i < 2U) ++s.pictures[i];
      for (const std::uint8_t b : s.shown[i].rgb) { s.digest ^= b; s.digest *= 1099511628211ULL; }
    } else {
      s.shown[i].w = 0;
    }
    (i < 2U ? s.store.picture[i] : s.store.small[i - 2U]) = SvPlayersPicture{s.shown[i].w != 0U ? s.shown[i].rgb.data() : nullptr, static_cast<int>(s.shown[i].w), static_cast<int>(s.shown[i].h), (s.shown[i].flags & SEGA_MOD_PLAYERS_SECRET) != 0U ? 1 : 0};
  }
}

inline const SvPlayersStore *store() {
  if (!slot()) return nullptr;
  State &s = state();
  if (!s.bind.usable()) for (unsigned i = 0; i < 2U; ++i) s.store.picture[i].rgb = s.store.small[i].rgb = nullptr;   // a faulted mod has no pictures
  return &s.store;
}

inline std::string report() {
  if (!slot()) return {};
  const State &s = state();
  char text[160];
  std::snprintf(text, sizeof text, ",\"players\":{\"pictures\":[%llu,%llu],\"digest\":\"%016llx\"}", static_cast<unsigned long long>(s.pictures[0]), static_cast<unsigned long long>(s.pictures[1]), static_cast<unsigned long long>(s.digest));
  return text;
}

}  // namespace segarecomp::players
