#pragma once

// The data track of a CHD CD image (ADR 0388). Reads version 5 files with stored, zlib (cdzl), LZMA (cdlz)
// and FLAC (cdfl) hunks; a compressor chooses per hunk, so a data track uses all of them. Zstandard hunks and parent
// (delta) images are refused by name. The input is untrusted: every offset, length and code is bounded and every hunk is checked
// against the CRC-16 of the file's own map. Nothing is written or modified.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace segarecomp {

struct ChdTrack {
  unsigned number{};
  std::string type;         // as recorded: "MODE1", "MODE1_RAW", "AUDIO", ...
  std::uint32_t frames{};   // stored frames
  std::uint32_t first{};    // first stored frame in the image
  std::uint32_t pregap{};   // frames before the track's start
  bool pregap_stored{};     // whether `frames` counts them
};

struct ChdResult {
  std::vector<ChdTrack> tracks;
  std::string error;  // empty on success
};

// Lists the tracks without reading any sector.
[[nodiscard]] ChdResult read_chd_tracks(const std::filesystem::path &path);

// Passes track 1 as consecutive 2048-byte user blocks to `sink`, which returns false to stop. A track 1 that is
// not Mode 1 data is refused.
[[nodiscard]] ChdResult read_chd_data_track(const std::filesystem::path &path,
                                            const std::function<bool(std::span<const std::uint8_t>)> &sink);

// Passes `count` stored frames from `first` (as numbered by ChdTrack::first) as 2352-byte sectors. Audio is big-endian in a CHD.
[[nodiscard]] std::string read_chd_sectors(const std::filesystem::path &path, std::uint32_t first, std::uint32_t count,
                                           const std::function<bool(std::span<const std::uint8_t>)> &sink);

}  // namespace segarecomp
