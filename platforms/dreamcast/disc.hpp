#pragma once

// A Dreamcast GD-ROM from a CHD: sectors by their frame address, the boot header, and files of the high-density area.

#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "segarecomp/chd.hpp"
#include "segarecomp/iso9660.hpp"
#include "segarecomp/sha256.hpp"

namespace segarecomp::dreamcast {

inline constexpr std::uint32_t kHighDensity = 45000;  // the logical block where the second session starts
inline constexpr std::uint32_t kProgramBase = 0x8c010000, kLargestProgram = 0xff0000;  // where the boot program is loaded
inline constexpr std::uint32_t kLargestFile = 0x1000000;

class Disc {
 public:
  struct Track {
    unsigned number{};
    std::uint32_t start{}, end{};  // logical blocks
    std::uint32_t stored{};        // first frame in the image
    bool data{}, raw{};
  };

  explicit Disc(const std::filesystem::path &path) : image_(path) {
    const ChdResult chd = read_chd_tracks(path);
    if (!chd.error.empty()) { error = chd.error; return; }
    if (!chd.gd || chd.tracks.size() < 3) { error = "not a GD-ROM image"; return; }
    std::uint32_t at = 0;
    for (const ChdTrack &t : chd.tracks) {
      if (t.type != "AUDIO" && t.type != "MODE1" && t.type != "MODE1_RAW") { error = "a track mode this product does not read (" + t.type.substr(0, 16) + ")"; return; }
      tracks.push_back({t.number, at, at + t.frames - t.pad, t.first, t.type != "AUDIO", t.type != "MODE1"});
      at += t.frames;
    }
    if (tracks[2].start != kHighDensity) { error = "the high-density area does not start at block 45000"; return; }
    const Iso9660VolumeResult volume = read_iso9660_volume(reader(), at);  // some masters count the size from the start of the disc too
    if (!volume.volume) { error = std::string("the disc's file system: ") + iso9660_error_name(volume.error); return; }
    volume_ = *volume.volume;
    volume_.volume_space += kHighDensity;  // extents count from the start of the disc, the size from that of the volume
  }

  [[nodiscard]] const Track *track(std::uint32_t block) const {
    for (const Track &t : tracks) if (block >= t.start && block < t.end) return &t;
    return nullptr;
  }

  // User data of Mode 1 blocks, 2048 bytes each.
  bool read(std::uint32_t block, std::uint32_t count, std::uint8_t *out) const {
    while (count) {
      const Track *t = track(block);
      if (!t || !t->data) return false;
      const std::uint32_t n = std::min(count, t->end - block);
      const std::size_t skip = t->raw ? 16 : 0;
      if (!image_.read(t->stored + block - t->start, n, [&](std::span<const std::uint8_t> sector) {
             std::copy_n(sector.begin() + static_cast<std::ptrdiff_t>(skip), 2048, out);
             out += 2048;
             return true;
           }).empty()) return false;
      block += n, count -= n;
    }
    return true;
  }

  // `path` as ISO 9660 records it: "/1ST_READ.BIN;1".
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> file(std::string_view path) const {
    const Iso9660LookupResult found = lookup_iso9660_file(reader(), volume_, path);
    if (!found.extent) return {};
    std::vector<std::uint8_t> bytes((std::size_t{found.extent->size} + 2047) / 2048 * 2048);
    if (bytes.size() > kLargestFile || !read(found.extent->block, static_cast<std::uint32_t>(bytes.size() / 2048), bytes.data())) return {};
    bytes.resize(found.extent->size);
    return bytes;
  }
  // The recorded paths of the files in the root directory, with their sizes.
  [[nodiscard]] std::vector<std::pair<std::string, std::uint32_t>> root_files() const {
    std::vector<std::pair<std::string, std::uint32_t>> files;
    for (const Iso9660Entry &e : list_iso9660_directory(reader(), volume_, volume_.root).entries)
      if (!e.directory && !e.interleaved) files.emplace_back("/" + e.identifier, e.extent.size);
    return files;
  }

  // The program the boot header names, and the 16 blocks that hold that header.
  struct Boot {
    std::vector<std::uint8_t> header, program;
    std::string path, error;
    std::string identity;  // SHA-256 of both: what a recompilation map is for
  };
  [[nodiscard]] Boot boot() const {
    Boot b;
    b.header.resize(0x8000);
    if (!read(kHighDensity, 16, b.header.data())) { b.error = "the boot header cannot be read"; return b; }
    if (std::string(b.header.begin(), b.header.begin() + 15) != "SEGA SEGAKATANA") { b.error = "no Dreamcast boot header"; return b; }
    std::string name(b.header.begin() + 0x60, b.header.begin() + 0x70);
    name.erase(name.find_last_not_of(std::string_view(" \0", 2)) + 1);
    for (const auto &[path, size] : root_files())
      if (path.substr(1, path.find(';') - 1) == name) b.path = path;
    auto bytes = b.path.empty() ? std::nullopt : file(b.path);
    if (!bytes || bytes->empty() || bytes->size() > kLargestProgram) { b.error = "the boot program is missing or has no valid size"; return b; }
    b.program = std::move(*bytes);
    std::vector<std::uint8_t> both = b.header;
    both.insert(both.end(), b.program.begin(), b.program.end());
    b.identity = sha256_hex(both);
    return b;
  }

  std::string error;  // empty when the disc can be used
  std::vector<Track> tracks;

 private:
  // The volume starts with the high-density area, but its directories name blocks of the whole disc.
  [[nodiscard]] Iso9660BlockReader reader() const {
    return [this](std::uint32_t block, std::span<std::uint8_t, kIso9660BlockBytes> out) { return read(block < kHighDensity ? block + kHighDensity : block, 1, out.data()); };
  }
  mutable ChdSectors image_;
  Iso9660Volume volume_;
};

}  // namespace segarecomp::dreamcast
