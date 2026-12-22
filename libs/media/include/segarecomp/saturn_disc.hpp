#pragma once

// A Saturn disc in any container (ADR 0381, 0382): a CHD, a CUE sheet or an ISO reduced to its data track as 2048-byte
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
  std::uint32_t frame{}, frames{};   // audio tracks: position and length among the frames passed to the sink
};
struct SaturnAudio {
  std::string error;                // why the disc has no usable audio; empty with no track after the first is a data-only disc
  std::vector<SaturnTrack> tracks;  // all of them, the data track first
  std::uint32_t leadout{};
};
// Passes every audio track, without pregaps, as 2352-byte frames of little-endian stereo samples. A disc whose later tracks are
// not all audio is refused here; its data track stays readable.
[[nodiscard]] SaturnAudio read_saturn_audio(const std::filesystem::path &disc, const SaturnBlockSink &sink);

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
