#pragma once

// A 32X recompilation map (docs/product/32x-recompilation-map.md, ADR 0421): which bytes of one exact cartridge its three processors execute, and where.
//
// The document holds NO bytes of the game: offsets, lengths, addresses, digests and, for the sound processor, the single values a program writes into its own copy.
// It is data without authority: every entry is checked against the cartridge, and the generated code compares what it runs with what was compiled.

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace segarecomp::s32x_map {

inline constexpr std::uint32_t kMinCartridgeBytes = 0x1000, kMaxCartridgeBytes = 0x400000;

// Cartridge bytes the 68000 executes at `address`, and where control is known to enter them.
struct MainSpace {
  std::uint32_t address = 0, rom = 0, size = 0;
  std::vector<std::uint32_t> roots;  // guest addresses, ascending
};
// Cartridge bytes an SH-2 executes, in place or from a verbatim copy. Every even offset of a range may hold an instruction.
struct SubCode {
  std::uint32_t rom = 0, size = 0;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> ranges;  // offset and length, ascending
  std::vector<std::uint32_t> patched;  // offsets of instructions whose immediate byte the program rewrites, ascending
};
// What the 68000 puts into the sound processor's memory before it starts it.
struct SoundPart {
  std::uint32_t address = 0, length = 0;
  std::optional<std::uint32_t> rom;  // where the bytes come from; otherwise `length` times `value`
  std::uint8_t value = 0;
};
struct Map {
  std::string cartridge;  // SHA-256 of the exact image, 64 lowercase hex
  std::uint32_t size = 0;
  std::string tool, tool_version, evidence;
  bool human_reviewed = false;
  std::vector<MainSpace> main;
  std::vector<std::uint32_t> jumps;  // work RAM addresses of `JMP (xxx).L` whose destination the program changes
  std::vector<SubCode> sub;
  std::vector<std::vector<SoundPart>> sound;
};

struct ParseResult {
  std::optional<Map> map;
  std::string error;  // plain words when `map` is empty
};
// Strict and closed: an unknown member, anything unsorted, non-canonical or out of bounds refuses the document.
[[nodiscard]] ParseResult parse(std::string_view text);

}  // namespace segarecomp::s32x_map
