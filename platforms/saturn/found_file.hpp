#pragma once
// Memory a stopped program leaves for the next build (ADR 0424): one file a stop, in a private
// folder of the player.
#include "machine.h"
#include "segarecomp/recomp_map.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace segarecomp::saturn {
constexpr size_t kFoundFiles = 64;
constexpr std::array<char, 8> kFoundMagic{'S', 'A', 'T', 'F', 'N', 'D', '1', 0};

struct Found {
  bool sound = false;        // the sound processor's memory, else a Work RAM
  uint32_t pc = 0, base = 0; // where execution stood, and the address of the first byte
  std::vector<uint8_t> bytes;
};

// What a build makes of them.
struct FoundModule {
  std::vector<uint8_t> bytes;
  std::vector<uint32_t> roots;
  uint32_t base = 0;
  std::vector<uint32_t> entered; // offsets execution was seen to enter
};
struct FoundPlace { // the same in a file of the disc
  std::string source;
  uint32_t offset;
};
struct FoundSound {
  std::vector<uint8_t> bytes; // the whole sound memory
  uint32_t reach = 0;         // how far its code goes
};
struct FoundCode { // what of it no file of the disc holds
  std::vector<FoundModule> modules;
  std::vector<FoundSound> sound;
  std::vector<FoundPlace> entered;
};

inline std::filesystem::path found_path(const std::filesystem::path &folder, size_t index) {
  std::string name = std::to_string(index);
  return folder / (std::string(4 - std::min<size_t>(name.size(), 4), '0') + name + ".found");
}

inline std::optional<Found> read_found(const std::filesystem::path &path) {
  std::ifstream in(path, std::ios::binary);
  std::array<char, 20> head{};
  if (!in.read(head.data(), head.size()) || std::memcmp(head.data(), kFoundMagic.data(), 8))
    return {};
  uint32_t v[3]{};
  for (unsigned k = 0; k < 12; ++k)
    v[k / 4] |= uint32_t{static_cast<uint8_t>(head[8 + k])} << (k % 4 * 8);
  const size_t size = v[0] ? size_t{recomp_map::kSoundRamBytes} : size_t{SAT_SIZE};
  if (v[0] > 1 || (v[1] & 1) || (v[0] ? v[2] != 0 : v[2] != SAT_LOW && v[2] != SAT_HIGH) ||
      v[1] < v[2] || v[1] - v[2] >= size)
    return {};
  Found out{v[0] == 1, v[1], v[2], std::vector<uint8_t>(size)};
  if (!in.read(reinterpret_cast<char *>(out.bytes.data()), static_cast<std::streamsize>(size)) ||
      in.peek() != EOF)
    return {};
  return out;
}

// One file for each stop, in the order they happened.
inline bool write_found(const std::filesystem::path &folder, bool sound, uint32_t pc, uint32_t base,
                        std::span<const uint8_t> bytes) {
  std::error_code ec;
  std::filesystem::create_directories(folder, ec);
  size_t index = 0;
  for (; index < kFoundFiles && std::filesystem::exists(found_path(folder, index), ec); ++index)
    if (const auto one = read_found(found_path(folder, index));
        one && one->sound == sound && one->pc == pc) {
      const size_t at = pc - base, most = std::min<size_t>(64, bytes.size() - at);
      if (std::equal(one->bytes.begin() + static_cast<std::ptrdiff_t>(at),
                     one->bytes.begin() + static_cast<std::ptrdiff_t>(at + most),
                     bytes.begin() + static_cast<std::ptrdiff_t>(at)))
        return true; // it stopped there before
    }
  if (index == kFoundFiles)
    return false;
  const auto path = found_path(folder, index);
  auto partial = path;
  partial += ".partial";
  {
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    out.write(kFoundMagic.data(), kFoundMagic.size());
    for (uint32_t v : {uint32_t{sound}, pc, base})
      for (unsigned k = 0; k < 4; ++k)
        out.put(static_cast<char>(v >> (8 * k)));
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    if (!out.flush())
      return false;
  }
  std::filesystem::rename(partial, path, ec);
  return !ec;
}

inline std::vector<Found> read_found_folder(const std::filesystem::path &folder) {
  std::vector<Found> out;
  for (size_t k = 0; k < kFoundFiles && !folder.empty(); ++k)
    if (auto one = read_found(found_path(folder, k)))
      out.push_back(std::move(*one));
  return out;
}
} // namespace segarecomp::saturn
