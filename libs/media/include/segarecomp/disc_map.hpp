#pragma once

// A Sega CD recompilation map (docs/product/sega-cd-recompilation-map.md, ADR 0404): where the code of one exact disc lies, by file digest and offset range.
//
// The document holds NO bytes of the game. It is data without authority: it can only narrow what the file-first build compiles from a file it names. A file
// it does not name is compiled as without a map; code it leaves out stops the program with the typed `entry_not_compiled` family.
//
// Same envelope as the cartridge and Saturn maps (cartridge_map.hpp, recomp_map.hpp); shared field readers in libs/media/src/recomp_map_reader.hpp.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "segarecomp/disc.hpp"

namespace segarecomp::disc_map {

inline constexpr std::size_t kMaxBytes = std::size_t{16} << 20U;   // the shared limit of schema 1

struct File {
  std::string sha256;            // of the file's exact bytes
  std::uint32_t size = 0;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;  // even [begin, end), ascending and disjoint; empty: nothing of this file is code
};

struct Map {
  std::string disc;              // SHA-256 of the user data of track 1
  std::string tool, tool_version, evidence;
  bool human_reviewed = false;
  std::vector<File> files;       // unique digests
};

struct ParseResult {
  std::optional<Map> map;
  std::string error;             // plain words when `map` is empty
};

[[nodiscard]] ParseResult parse(std::string_view text);

// The identity a map names: SHA-256 over the 2048-byte user blocks of track 1, independent of file names and of the audio tracks. Empty on a read error.
[[nodiscard]] std::string data_track_digest(const DiscImage &disc);

}  // namespace segarecomp::disc_map
