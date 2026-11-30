#pragma once

// A minimal classic-ZIP writer for fuzz inputs and limit tests: it writes exactly what it is told (any name, method, declared size and CRC), so a test can build an archive the product's
// canonical packer never would.

#include "segarecomp/patch.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace segarecomp::fuzz {

struct RawEntry {
  std::string name;
  std::vector<std::uint8_t> stored;   // the bytes as they are in the archive (compressed when method is 8)
  std::uint16_t method = 0;
  std::uint32_t usize = 0, crc = 0;
};

inline std::vector<std::uint8_t> raw_zip(const std::vector<RawEntry> &entries) {
  std::vector<std::uint8_t> out, directory;
  const auto u16 = [](std::vector<std::uint8_t> &to, std::uint32_t v) { to.push_back(static_cast<std::uint8_t>(v)); to.push_back(static_cast<std::uint8_t>(v >> 8U)); };
  const auto u32 = [&u16](std::vector<std::uint8_t> &to, std::uint32_t v) { u16(to, v); u16(to, v >> 16U); };
  for (const RawEntry &e : entries) {
    const auto local = static_cast<std::uint32_t>(out.size());
    const auto csize = static_cast<std::uint32_t>(e.stored.size()), nlen = static_cast<std::uint32_t>(e.name.size());
    u32(out, 0x04034B50U); u16(out, 20); u16(out, 0); u16(out, e.method); u32(out, 0x00210000U); u32(out, e.crc); u32(out, csize); u32(out, e.usize); u16(out, nlen); u16(out, 0);
    out.insert(out.end(), e.name.begin(), e.name.end());
    out.insert(out.end(), e.stored.begin(), e.stored.end());
    u32(directory, 0x02014B50U); u16(directory, 20); u16(directory, 20); u16(directory, 0); u16(directory, e.method); u32(directory, 0x00210000U); u32(directory, e.crc); u32(directory, csize); u32(directory, e.usize);
    u16(directory, nlen); u16(directory, 0); u16(directory, 0); u16(directory, 0); u16(directory, 0); u32(directory, 0); u32(directory, local);
    directory.insert(directory.end(), e.name.begin(), e.name.end());
  }
  const auto at = static_cast<std::uint32_t>(out.size()), size = static_cast<std::uint32_t>(directory.size()), count = static_cast<std::uint32_t>(entries.size());
  out.insert(out.end(), directory.begin(), directory.end());
  u32(out, 0x06054B50U); u16(out, 0); u16(out, 0); u16(out, count); u16(out, count); u32(out, size); u32(out, at); u16(out, 0);
  return out;
}

inline std::vector<std::uint8_t> stored_zip(const std::vector<std::pair<std::string, std::vector<std::uint8_t>>> &files) {
  std::vector<RawEntry> entries;
  for (const auto &[name, bytes] : files) entries.push_back({name, bytes, 0, static_cast<std::uint32_t>(bytes.size()), patch::crc32(bytes)});
  return raw_zip(entries);
}

}  // namespace segarecomp::fuzz
