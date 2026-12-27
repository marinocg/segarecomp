#pragma once

// Recompilation maps in the launcher (docs/product/cartridge-recompilation-map.md, ADR 0383).
//
// A map says where a game's code starts (offsets and digests, no game bytes), so Prepare compiles that code instead of everything that could be code. It belongs to the
// game's exact image, not to any mod: the launcher finds, keeps and switches maps separately from patches, and either works without the other.
//
// Kept under <library>/maps/<platform>/: `index.json` (what is installed, where it came from, whether the player uses it) and `<map sha256>.json`.
// Looked for, in order: installed; a `*.map.json` beside the game file; the official catalog.
//
// One row per platform in recomp_maps.cpp is all a console needs here: Genesis (optional, for Optimized), Saturn (every build needs one) and Sega CD (optional, for File-first).

#include "catalog_client.hpp"
#include "launcher_core.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace launcher::maps {

inline constexpr std::uint64_t kMaxIndexBytes = std::uint64_t{1} << 20U;
inline constexpr std::uint64_t kMaxMapBytes = std::uint64_t{16} << 20U;
inline constexpr int kMaxBesideFiles = 64;

struct Checked {                       // what a strict parse of a map document says
  std::string identity, evidence, error;   // `error` non-empty: refused
  std::string firmware;                    // SHA-256 of the BIOS image the map is for ("" = a console without one)
  std::size_t roots = 0;
};

struct Platform {
  const char *id;                      // folder and catalog name
  const char *identity_field;          // the member of a catalog index row that names the exact game image
  Checked (*check)(std::string_view text);
  bool required;                       // nothing can be built without a map: it is looked for again before every build, and there is no switch
};
[[nodiscard]] const Platform *platform(std::string_view id);   // null: this console has no maps
[[nodiscard]] std::string catalog_url(const Platform &platform);

struct Installed {
  std::string identity, map_sha256, evidence, origin;   // origin: file | catalog
  std::string firmware;                // see Checked
  std::uint64_t roots = 0;
  bool enabled = true;                 // the player's choice for this game; it outlives the map file
  std::filesystem::path path;          // empty: only the choice is recorded, no map is installed
};

// The record of one game, or a default (enabled, no map). Cheap: the index is re-read only when it changed on disk.
[[nodiscard]] Installed find(const std::filesystem::path &library, const std::string &platform_id, const std::string &identity);
bool set_enabled(const std::filesystem::path &library, const std::string &platform_id, const std::string &identity, bool enabled);
bool remove(const std::filesystem::path &library, const std::string &platform_id, const std::string &identity);   // the map only; the choice is kept
// Checks a map file strictly against this exact game and installs it. "" on success, else the plain-language reason.
[[nodiscard]] std::string install(const std::filesystem::path &library, const std::string &platform_id, const std::string &identity, const std::filesystem::path &file, const char *origin);

enum class Found { installed, beside, catalog, none, offline, refused };
[[nodiscard]] const char *found_code(Found found);
struct Lookup {
  Found found = Found::none;
  std::string note;                    // plain words for `offline` and `refused`
};
// `transport` empty: no network. `again`: look past the installed map for another one (an explicit request of the player); the installed one stays when nothing newer is found.
[[nodiscard]] Lookup ensure(const std::filesystem::path &library, const std::string &platform_id, const std::string &identity, const std::filesystem::path &game_file,
                            const remote::Transport &transport, remote::Progress &progress, bool again = false);

// The map of the Sega CD disc behind `cue`, looked up as `ensure` does, when the player has not switched it off; "" = none (also when the disc cannot be read).
[[nodiscard]] std::string disc_identity(const std::filesystem::path &cue);   // the data-track digest a Sega CD map names; "" when the disc cannot be read
[[nodiscard]] std::filesystem::path for_disc(const std::filesystem::path &library, const std::filesystem::path &cue, const remote::Transport &transport);

// Whether a map can describe what this view builds: a console with maps, and the player's own cartridge, with or without
// a mod (the build compiles what a mod changes in the cartridge besides the map's code). A schema 2 patch is applied by the launcher itself, so its build never sees the original.
[[nodiscard]] bool applicable(const RomView &rom);
// Fills `recomp_map` / `recomp_map_sha256` of the view from the store (cleared when there is no map, it is switched off, or it does not apply).
void attach(RomView &rom, const std::filesystem::path &library);

}  // namespace launcher::maps
