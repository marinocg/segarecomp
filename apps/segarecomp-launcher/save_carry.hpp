#pragma once
// ADR 0414: a newer version of a mod is a separate package with its own saves. When a player adds one, the launcher can copy what they have in the version it
// replaces: battery saves, save states (not the automatic one behind Resume) and the viewer options changed for that version. The older version is only read, nothing
// the newer version already has is replaced, and `carried-from` in its states folder tells the program which versions its states may come from (sv_state_store.h).
#include <filesystem>
#include <string>

#include "library_catalog.hpp"

namespace launcher {

struct SaveCarry {
  std::string from;      // the package identity of the version to copy from; "" = nothing to offer
  std::string version;   // its version, for the player
  bool battery = false, options = false;
  int states = 0;
  [[nodiscard]] bool any() const { return battery || options || states != 0; }
};

// What the package `id` `version` (`identity`) could take over from a version of the same mod this game already has: the one that is on, else the newest, that is not newer than
// this one and has something to copy. Reads only.
[[nodiscard]] SaveCarry plan_save_carry(const LibraryEntry &entry, const std::string &id, const std::string &version, const std::string &identity, const std::filesystem::path &viewer_settings);
// "your saves, 3 save states and options": what the plan found, for a sentence.
[[nodiscard]] std::string save_carry_text(const SaveCarry &carry);

struct SaveCarryResult {
  SaveCarry copied;      // what was written (`from` and `version` are those asked for)
  bool failed = false;   // something could not be read or written; the older version still has it
};
// Copies from the installed version `from` to the installed version `to`. The caller makes sure that neither runs.
[[nodiscard]] SaveCarryResult carry_saves(const LibraryEntry &entry, const std::string &from, const std::string &to, const std::filesystem::path &viewer_settings);

} // namespace launcher
