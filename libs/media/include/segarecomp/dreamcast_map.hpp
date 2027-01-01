#pragma once

// A Dreamcast recompilation map (docs/product/dreamcast-recompilation-map.md, ADR 0431): what of one exact disc is code, and where it runs.
//
// The document holds NO bytes of the game: offsets, lengths, addresses and digests. It is data without authority: every entry is checked against the disc, and
// the generated code compares what it runs with what was compiled.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace segarecomp::dreamcast_map {

inline constexpr std::uint32_t kProgramAddress = 0x8c010000U;

// A file of the disc's file system.
struct File {
  std::string id, path;  // the path as recorded: "/1ST_READ.BIN;1"
  std::uint32_t size = 0;
  std::string sha256;
};
// Program bytes the program itself moves to another address before it runs them.
struct Copy {
  std::uint32_t address = 0, offset = 0, length = 0;
};
// The program of the sound processor: part of a file, as it lies in sound memory.
struct Sound {
  File file;
  std::uint32_t offset = 0, length = 0, address = 0;
};
struct Map {
  std::string disc;  // SHA-256 of the 16 blocks of the boot header followed by the boot program
  std::string tool, tool_version, evidence;
  bool human_reviewed = false;
  File program;
  std::vector<std::uint32_t> roots;  // where control enters besides the start, ascending
  std::vector<Copy> copies;          // by address
  std::optional<Sound> sound;
};

struct ParseResult {
  std::optional<Map> map;
  std::string error;  // plain words when `map` is empty
};
// Strict and closed: an unknown member, anything unsorted, non-canonical or out of bounds refuses the document.
[[nodiscard]] ParseResult parse(std::string_view text);
// The document of a map, as `parse` reads it.
[[nodiscard]] std::string write(const Map &map);

}  // namespace segarecomp::dreamcast_map
