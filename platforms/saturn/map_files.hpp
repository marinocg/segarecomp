#pragma once
// A recompilation map with the player's firmware, data track and derivation
// outputs, as every Saturn producer reads it (ADR 0384, 0386, 0387).
#include "headless.h"
#include "machine.h"
#include "segarecomp/recomp_map.hpp"
#include <cstdint>
#include <fstream>
#include <ostream>
#include <span>
#include <string>
#include <vector>

namespace segarecomp::saturn {
struct LoadedMap {
  recomp_map::Map map;
  recomp_map::ResolveResult resolved;
  std::vector<uint8_t> rom;
};

inline bool load_map(const char *map_file, const char *rom_file, const char *track_file,
                     std::span<char *> derived_files, LoadedMap &loaded, std::ostream &error,
                     std::span<const std::string> more_tracks = {}) {
  auto slurp = [](const char *path, size_t limit, std::vector<uint8_t> &bytes) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    auto size = input.tellg();
    if (!input || size < 0 || static_cast<uint64_t>(size) > limit)
      return false;
    bytes.resize(static_cast<size_t>(size));
    input.seekg(0);
    return static_cast<bool>(input.read(reinterpret_cast<char *>(bytes.data()), size));
  };
  std::vector<uint8_t> text, track;
  auto &rom = loaded.rom;
  if (!slurp(map_file, recomp_map::kMaxMapBytes, text) || !slurp(rom_file, SAT_ROM_SIZE, rom) ||
      !slurp(track_file, size_t{SAT_MAX_SECTORS} * 2048, track)) {
    error << "saturn-aot: unreadable or oversized map, firmware or disc track\n";
    return false;
  }
  auto parsed = recomp_map::parse({reinterpret_cast<const char *>(text.data()), text.size()});
  if (!parsed.map) {
    error << "saturn-aot: map refused: " << parsed.error << "\n";
    return false;
  }
  loaded.map = std::move(*parsed.map);
  const auto &map = loaded.map;
  if (rom.size() != SAT_ROM_SIZE) {
    error << "saturn-aot: the firmware is not a 512 KiB image\n";
    return false;
  }
  // `saturn-reset --derive` writes every supplied output; each is found by its digest.
  std::vector<std::vector<uint8_t>> outputs(derived_files.size());
  recomp_map::Media media{track, rom, {}, {}};
  std::vector<std::vector<uint8_t>> discs(more_tracks.size()); // of a game on several (ADR 0433)
  for (size_t i = 0; i < discs.size(); ++i) {
    if (!slurp(more_tracks[i].c_str(), size_t{SAT_MAX_SECTORS} * 2048, discs[i])) {
      error << "saturn-aot: unreadable or oversized disc track\n";
      return false;
    }
    media.discs.push_back(discs[i]);
  }
  for (size_t i = 0; i < derived_files.size(); ++i) {
    std::vector<uint8_t> all;
    if (!slurp(derived_files[i], 64u * SAT_SIZE, all)) {
      error << "saturn-aot: an unreadable derivation output\n";
      return false;
    }
    outputs[i] = std::move(all);
  }
  // A derivation file is the concatenation of the outputs in map order.
  for (const auto &file : outputs) {
    size_t at = 0;
    for (const auto &d : map.derived) {
      if (file.size() - at < d.length)
        break;
      media.derived.push_back(std::span(file).subspan(at, d.length));
      at += d.length;
    }
  }
  loaded.resolved = recomp_map::resolve(map, media);
  const auto &resolved = loaded.resolved;
  if (!resolved.error.empty()) {
    error << "saturn-aot: map refused: " << resolved.error << "\n";
    return false;
  }
  return true;
}
} // namespace segarecomp::saturn
