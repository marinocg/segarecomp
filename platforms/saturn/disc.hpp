#pragma once
#include "segarecomp/iso9660.hpp"
#include "segarecomp/recompiler/executable_image.hpp"
#include "segarecomp/sha256.hpp"
#include <algorithm>
#include <array>
#include <utility>

namespace segarecomp::saturn {
// Post-firmware profile. The caller supplies independent executable authority
// in load order. Neither a directory entry nor an IP field grants it.
struct Claim {
  std::string name, digest;
  uint32_t address;
  uint32_t code_size = 0;
};
struct Module {
  Claim claim;
  uint32_t block;
  ExecutableImage image;
};
struct Boot {
  std::string identity;
  uint32_t ip_size, master_stack, slave_stack;
  std::vector<Module> modules;
};

inline std::optional<Boot> inspect(const DiscImage &disc, std::span<const Claim> claims,
                                   bool preload = false) {
  if (disc.tracks().empty() || disc.tracks().size() > 99 || disc.tracks()[0].first_lba ||
      claims.empty())
    return {};
  for (size_t i = 1; i < disc.tracks().size(); ++i)
    if (disc.tracks()[i].type != DiscTrackType::audio)
      return {};
  const auto read = iso9660_track_reader(disc, 0);
  std::array<uint8_t, kIso9660BlockBytes> sector{};
  if (!read(0, sector) ||
      std::string_view(reinterpret_cast<const char *>(sector.data()), 16) != "SEGA SEGASATURN ")
    return {};
  auto field = [&](unsigned offset) {
    uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
      value = (value << 8) | sector[offset + i];
    return value;
  };
  Boot boot{disc.identity(), field(0xe0), field(0xe8), field(0xec), {}};
  if (boot.ip_size < 0x100 || boot.ip_size > 32768 || boot.ip_size % 4 ||
      boot.master_stack != 0x06100000 || boot.slave_stack != 0x060ff000 ||
      field(0xf0) != claims.front().address || field(0xf4))
    return {};
  auto volume = read_iso9660_volume(read, disc.tracks()[0].sector_count).volume;
  if (!volume || volume->root.block < 18)
    return {};
  auto root = list_iso9660_directory(read, *volume, volume->root);
  if (root.error != Iso9660Error::none || root.entries.size() < claims.size())
    return {};
  for (const auto &claim : claims) {
    const auto &entry = root.entries[boot.modules.size()];
    const auto [block, size] = entry.extent;
    bool first = boot.modules.empty() && preload;
    unsigned limit = first ? 0xfe000u : 2048u;
    if (entry.directory || entry.identifier != claim.name || block < 18 || claim.code_size > size ||
        claim.code_size % 2 || !size || size > limit || (size | claim.address) % 4 ||
        claim.address < 0x06000000 || claim.address > 0x060fe000 - size)
      return {};
    auto overlaps = [&](Iso9660Extent other) {
      return other.size && block <= other.block + (other.size - 1) / 2048 &&
             other.block <= block + (size - 1) / 2048;
    };
    if (overlaps(volume->root))
      return {};
    for (const auto &other : root.entries) {
      if (&entry == &other)
        continue;
      if (other.identifier == claim.name || overlaps(other.extent))
        return {};
    }
    std::vector<uint8_t> payload;
    payload.reserve(size);
    for (unsigned off = 0; off < size; off += 2048) {
      if (!read(block + off / 2048, sector))
        return {};
      unsigned chunk = std::min(2048u, size - off);
      payload.insert(payload.end(), sector.begin(), sector.begin() + chunk);
    }
    if (sha256_hex(payload) != claim.digest)
      return {};
    for (const auto &prior : boot.modules)
      if (prior.claim.digest == claim.digest && prior.claim.address == claim.address)
        return {};
    ExecutableImage image;
    image.id.value = static_cast<uint32_t>(boot.modules.size() + 1);
    image.provenance.producer = "saturn.disc";
    image.provenance.evidence = {{"disc", boot.identity},
                                 {"file", claim.name},
                                 {"sha256", claim.digest},
                                 {"block", std::to_string(block)}};
    image.verification = ImageVerification::byte_identity;
    image.bytes = std::move(payload);
    image.mappings.push_back({claim.address, 0, claim.code_size ? claim.code_size : size});
    boot.modules.push_back({claim, block, std::move(image)});
  }
  return boot;
}
} // namespace segarecomp::saturn
