#pragma once

// The data track of a CHD CD image (ADR 0388), and the tracks and sectors of a GD-ROM image. Reads version 5 files with stored, zlib (cdzl), LZMA (cdlz)
// and FLAC (cdfl) hunks; a compressor chooses per hunk, so a data track uses all of them. Zstandard hunks and parent
// (delta) images are refused by name. The input is untrusted: every offset, length and code is bounded and every hunk is checked
// against the CRC-16 of the file's own map. Nothing is written or modified.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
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
  std::uint32_t pad{};      // GD-ROM only: frames at the end of `frames` that the disc does not hold
};

struct ChdResult {
  std::vector<ChdTrack> tracks;
  std::string error;  // empty on success
  bool gd{};          // a GD-ROM. Its data track is not track 1, so read_chd_data_track and unpack_chd refuse it
};

// Lists the tracks without reading any sector.
[[nodiscard]] ChdResult read_chd_tracks(const std::filesystem::path &path);

// Passes track 1 as consecutive 2048-byte user blocks to `sink`, which returns false to stop. A track 1 that is
// not Mode 1 data is refused.
[[nodiscard]] ChdResult read_chd_data_track(const std::filesystem::path &path,
                                            const std::function<bool(std::span<const std::uint8_t>)> &sink);

// Sectors of an image that stays open.
class ChdSectors {
 public:
  explicit ChdSectors(const std::filesystem::path &path);
  ChdSectors(ChdSectors &&) noexcept;
  ~ChdSectors();
  // Passes `count` stored frames from `first` (as numbered by ChdTrack::first) as 2352-byte sectors. Audio is big-endian in a CHD. Empty on success.
  [[nodiscard]] std::string read(std::uint32_t first, std::uint32_t count, const std::function<bool(std::span<const std::uint8_t>)> &sink);

 private:
  struct State;
  std::unique_ptr<State> state_;
};

struct ChdUnpacked {
  std::filesystem::path cue;  // the unpacked CUE sheet, beside its BIN
  std::string error;          // empty on success
};

// Unpacks a CD CHD into `<cache>/<header SHA-1>/<name>/<name>.cue` and `<name>.bin`, the layout of a single-file dump,
// with every sector whole. A folder that is already there is reused. The result goes through the ordinary strict CUE
// loader, so a disc from a CHD has the identity of the dump it was made from when the file names agree.
[[nodiscard]] ChdUnpacked unpack_chd(const std::filesystem::path &path, const std::filesystem::path &cache);

[[nodiscard]] bool is_chd(const std::filesystem::path &path);  // by extension, any letter case

// Where the command line keeps unpacked discs: SEGARECOMP_DISC_CACHE, else the user's cache folder. Empty when the
// environment names no home.
[[nodiscard]] std::filesystem::path default_disc_cache();

}  // namespace segarecomp
