#pragma once

// A Saturn disc in any container (ADR 0389, 0390): a CHD, a CUE sheet or an ISO reduced to its data track as 2048-byte
// user blocks. The digest of those blocks is the disc's identity in a recompilation map, so the same disc is the same
// game whatever it is stored as.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace segarecomp {

inline constexpr std::uint64_t kSaturnMaxTrackBytes = std::uint64_t{360000} * 2048U;

using SaturnBlockSink = std::function<bool(std::span<const std::uint8_t>)>;  // false stops the reading

// Passes the data track to `sink` in order. Returns a readable refusal, empty on success.
[[nodiscard]] std::string read_saturn_data_track(const std::filesystem::path &disc, const SaturnBlockSink &sink);

// The tracks of a disc in absolute frame addresses (the first data sector is 150).
struct SaturnTrack {
  std::uint32_t index0{}, index1{};  // where its pregap and the track itself start
  std::uint32_t frame{}, frames{};   // later tracks: position and length among the frames passed to the sink
  bool data{};                       // raw sectors with their own header, not samples
};
struct SaturnTracks {
  std::string error;                // why the later tracks are unusable; empty with no track after the first is a one-track disc
  std::vector<SaturnTrack> tracks;  // all of them, the first data track first
  std::uint32_t leadout{};
};
// Passes every track after the first, without pregaps, as 2352-byte frames: little-endian stereo samples, or raw sectors of a
// further data track (Mode 2 movies, say). A disc with a later data track that is not stored raw is refused here; its first
// track stays readable.
[[nodiscard]] SaturnTracks read_saturn_tracks(const std::filesystem::path &disc, const SaturnBlockSink &sink);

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

// The letters of the areas a Saturn disc is for ("JTU"), read from its first sector alone; empty for anything else.
[[nodiscard]] std::string saturn_disc_area(const std::filesystem::path &disc);

}  // namespace segarecomp
