#pragma once

// A cartridge recompilation map (docs/product/cartridge-recompilation-map.md, ADR 0383): where a cartridge title's code starts, by offset and digest.
//
// The document holds NO bytes of the game: the identity of the image, provenance, and a sorted list of code roots. It is data and has no authority: the build
// admits every root again (platforms/genesis/machine recompilation_map_admission.hpp) and follows all fixed control flow itself.
//
// RECOMP-MAP-SHARED(#337): the document envelope (format, schema 1, platform, identity, provenance, sources, code) is the one the Saturn maps use. Its limits,
// evidence vocabulary and field readers live once, in libs/media/src/recomp_map_reader.hpp; the Saturn reader should use them instead of its own copies.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace segarecomp::cartridge_map {

struct Map {
  std::string platform;          // "genesis"
  std::string cartridge;         // SHA-256 of the exact image, 64 lowercase hex
  std::uint32_t size = 0;        // bytes of that image
  std::string tool, tool_version, evidence;   // evidence: static-proven | runtime-observed | decompiler-proposed | mixed
  bool human_reviewed = false;
  std::vector<std::uint32_t> roots;           // even offsets into the image, ascending and unique
};

struct ParseResult {
  std::optional<Map> map;
  std::string error;             // plain words when `map` is empty
};

// Strict and closed: an unknown member, a repeated or unsorted root, a non-canonical number or anything out of bounds refuses the document.
[[nodiscard]] ParseResult parse(std::string_view text);

}  // namespace segarecomp::cartridge_map
