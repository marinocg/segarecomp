#pragma once

// Saturn games in the launcher (ADR 0390). A Saturn library entry is an ordinary one-file game: the file is the disc (CHD, CUE or ISO) and its identity is the
// digest of the data track, so one disc is one game in every container. Two more inputs make a program, and neither is a question about formats:
//   * the recompilation map (docs/product/recompilation-map.md) that says which code the disc holds, found by the disc's digest: launcher::maps, as for any console;
//   * the player's Saturn BIOS image, referenced by path. The map names the exact image it is for, so a chosen file is right or wrong, never "maybe".

#include "launcher_core.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace launcher::saturn {

inline constexpr std::uint64_t kFirmwareBytes = 512U * 1024U;

// The remembered BIOS images, one small JSON file in the library folder: digests and paths. Nothing is copied.
struct Firmwares {
  explicit Firmwares(std::filesystem::path library);
  [[nodiscard]] std::filesystem::path find(const std::string &sha256) const;   // the recorded file while it exists, else empty
  [[nodiscard]] bool empty() const { return known_.empty(); }
  // Records a BIOS image after hashing it. `wanted` (optional) is the digest a map requires. "" on success, else the plain reason.
  [[nodiscard]] std::string remember(const std::filesystem::path &image, const std::string &wanted);

private:
  struct Firmware { std::string sha256, path; };
  std::filesystem::path folder_;
  std::vector<Firmware> known_;
  [[nodiscard]] bool save() const;
};

// The BIOS version with this digest ("1.00 (Japan)"), or "" for one that is not a known Saturn BIOS.
[[nodiscard]] std::string firmware_name(const std::string &sha256);
// The digest of a file that has a Saturn BIOS's size, else "".
[[nodiscard]] std::string firmware_digest(const std::filesystem::path &image);

// Fills a Saturn view's map (from launcher::maps) and the BIOS that map names.
void attach(RomView &view, const std::filesystem::path &library);

// Where the game's backup RAM lives: <library>/saves/saturn/<disc sha256>/backup.sav, and for a mod (its package identity) in mods/<identity> below that folder: a mod never shares the original's saves.
[[nodiscard]] std::filesystem::path save_file(const std::filesystem::path &library, const std::string &disc, const std::string &mod = {});

} // namespace launcher::saturn
