#pragma once

// Saturn games in the launcher (ADR 0382). A Saturn library entry is an ordinary one-file game: the file is the disc (CHD, CUE or ISO) and its identity is the
// digest of the data track, so one disc is one game in every container. Two more inputs make a program, and neither is a question about formats:
//   * the recompilation map (docs/product/recompilation-map.md) that says which code the disc holds. It is found by the disc's digest: among the installed
//     maps, then beside the disc, then in the official catalog. A map is data: it names code by offset and digest and the build admits every root again;
//   * the player's Saturn BIOS image, referenced by path. The map names the exact image it is for, so a chosen file is right or wrong, never "maybe".
// Everything here is keyed by digests. Nothing is copied except maps.

#include "catalog_client.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace launcher::saturn {

inline constexpr const char *kOfficialMaps = "https://marinocg.github.io/segarecomp-patches/maps/saturn/";   // index.json and <map sha256>.json
inline constexpr std::uint64_t kMaxIndexBytes = 1U << 20U, kMaxMapBytes = 16U << 20U, kFirmwareBytes = 512U * 1024U;

struct Map {
  std::string disc, firmware, sha256;   // 64 hex each: what it is for, and the document itself
  std::filesystem::path file;           // the installed copy
  [[nodiscard]] bool found() const { return !sha256.empty(); }
};

// The installed maps and the remembered BIOS images, one small JSON file in the library folder. Cheap to read; no map is opened.
struct Store {
  explicit Store(std::filesystem::path library);
  // The installed map of a disc. With maps for several BIOS images, one whose BIOS is known wins.
  [[nodiscard]] Map map_for(const std::string &disc) const;
  [[nodiscard]] std::filesystem::path firmware(const std::string &sha256) const;   // the recorded file while it exists, else empty
  // Verifies the document (the product's own strict reader) and installs a copy. Returns a plain-language refusal, "" on success.
  [[nodiscard]] std::string install_map(const std::filesystem::path &document, const std::string &disc);
  // Records a BIOS image after hashing it. `wanted` (optional) is the digest a map requires.
  [[nodiscard]] std::string remember_firmware(const std::filesystem::path &image, const std::string &wanted);

private:
  struct Firmware { std::string sha256, path; };
  std::filesystem::path folder_;
  std::vector<Map> maps_;
  std::vector<Firmware> firmware_;
  [[nodiscard]] bool save() const;
};

// Finds and installs a map for the disc, or a newer one: `*.map.json` beside `disc_file`, else the official catalog, else the installed one. "" when one is installed afterwards; otherwise
// the plain reason. Blocking: call it from a worker.
[[nodiscard]] std::string ensure_map(const std::filesystem::path &library, const std::string &disc, const std::filesystem::path &disc_file, const remote::Transport &transport,
                                     remote::Progress &progress);

// Fills a Saturn view's map and BIOS from the library.
void attach(RomView &view, const std::filesystem::path &library);

// Where the game's backup RAM lives: <library>/saves/saturn/<disc sha256>/backup.sav.
[[nodiscard]] std::filesystem::path save_file(const std::filesystem::path &library, const std::string &disc);

} // namespace launcher::saturn
