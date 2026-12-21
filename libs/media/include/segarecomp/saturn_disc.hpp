#pragma once

// A Saturn disc in any container (ADR 0381, 0382): a CHD, a CUE sheet or an ISO reduced to its data track as 2048-byte
// user blocks. The digest of those blocks is the disc's identity in a recompilation map, so the same disc is the same
// game whatever it is stored as.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>

namespace segarecomp {

inline constexpr std::uint64_t kSaturnMaxTrackBytes = std::uint64_t{360000} * 2048U;

using SaturnBlockSink = std::function<bool(std::span<const std::uint8_t>)>;  // false stops the reading

// Passes the data track to `sink` in order. Returns a readable refusal, empty on success.
[[nodiscard]] std::string read_saturn_data_track(const std::filesystem::path &disc, const SaturnBlockSink &sink);

struct SaturnDisc {
  std::string error;   // empty when `disc` is a readable Saturn disc
  std::string sha256;  // of the data track
  std::uint64_t size{};
  std::string product, version, area, title;  // printable header fields; information only, never an identity
};
// Reads and hashes the whole track. `stop` (optional) is asked between blocks.
[[nodiscard]] SaturnDisc identify_saturn_disc(const std::filesystem::path &disc, const std::function<bool()> &stop = {});

// Whether the first sector says "SEGA SEGASATURN": a cheap look that tells it from another console's disc.
[[nodiscard]] bool looks_like_saturn_disc(const std::filesystem::path &disc);

}  // namespace segarecomp
