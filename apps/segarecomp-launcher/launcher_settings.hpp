#pragma once

// The launcher's own preferences (view, sort, cleanup policy, ...). Per-user, tiny, atomically written. The viewer's video/audio/control
// settings are a different file (libs/viewer sv_settings) that the Settings screen edits through the same shared code.

#include "storage.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace launcher {

struct LauncherSettings {
  std::string view = "grid";            // grid | list
  std::string sort = "last_played";     // last_played | title | last_built | added | size
  bool compact = false;
  bool keep_old_artifacts = false;      // a recompile deletes the game's older build folders unless this is on
  bool adopt_cache_on_start = true;     // read the product-owned cache folder once at start and adopt verifiable finished builds
  CleanupPolicy cleanup;
  // LEGACY marker. SEG-069-T003 asked a one-time "keep or remove build intermediates" question and recorded it here. Since SEG-150 no such question exists:
  // a fresh profile simply has the non-deleting default policy (`cleanup.mode` "never"; Settings > General > Preparation changes it). The member is only
  // kept so a profile written by an earlier release round-trips byte-for-byte: it is loaded and saved verbatim and never read to decide anything.
  // The cleanup policy of an upgraded profile (answered or never asked) is whatever its file stored; nothing here changes it.
  bool intermediates_choice_made = false;
  std::vector<std::string> preferred_regions = {"USA", "Europe", "Japan"};
  bool provider_opt_in = false;         // reserved: no provider is packaged, the toggle is shown disabled
  // SEG-153-T058 (ADR 0348 supersedes ADR 0332's opt-in): the official mod catalog is ON by default. Only this explicit opt-out (Settings > General) turns it
  // off, and off means no request is ever made for it. Missing or false = on. The legacy SEG-143-T004 `online_catalog` key is neither read nor written.
  bool online_catalog_disabled = false;
  // ADR 0404: once a day the launcher asks whether a newer release exists and says so. Missing or false = on; the opt-out is stored like the catalog's.
  bool update_check_disabled = false;
};

[[nodiscard]] LauncherSettings load_launcher_settings(const std::filesystem::path &file);
// Atomic (temporary file + rename). Returns false when the file cannot be written.
[[nodiscard]] bool save_launcher_settings(const LauncherSettings &settings, const std::filesystem::path &file);
[[nodiscard]] LauncherSettings default_launcher_settings();

} // namespace launcher
