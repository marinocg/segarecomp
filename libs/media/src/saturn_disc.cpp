#include "segarecomp/saturn_disc.hpp"

#include "segarecomp/chd.hpp"
#include "segarecomp/disc.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <string_view>
#include <vector>

namespace segarecomp {
namespace {

constexpr std::string_view kSystem = "SEGA SEGASATURN ";
constexpr std::size_t kHeaderBytes = 0x100;

std::string extension(const std::filesystem::path &path) {
  std::string ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return ext;
}

bool saturn_header(std::span<const std::uint8_t> sector) { return sector.size() >= kSystem.size() && std::equal(kSystem.begin(), kSystem.end(), sector.begin()); }

std::string field(std::span<const std::uint8_t> header, std::size_t at, std::size_t length) {
  std::string text;
  for (std::uint8_t c : header.subspan(at, length)) text += c >= 0x20 && c < 0x7f ? static_cast<char>(c) : ' ';
  text.erase(std::find_if(text.rbegin(), text.rend(), [](char c) { return c != ' '; }).base(), text.end());
  return text;
}

// The first file a CUE sheet names, when that is a plain name beside the sheet. Only for the cheap look: a disc is always
// read through the strict CUE reader.
std::filesystem::path first_cue_file(const std::filesystem::path &cue) {
  std::ifstream in(cue, std::ios::binary);
  std::string text(kCueMaxBytes, '\0');
  in.read(text.data(), static_cast<std::streamsize>(text.size()));
  text.resize(static_cast<std::size_t>(in.gcount()));
  const auto open = text.find('"'), close = open == std::string::npos ? open : text.find('"', open + 1);
  if (close == std::string::npos) return {};
  const std::string name = text.substr(open + 1, close - open - 1);
  if (name.empty() || name.find_first_of("/\\:") != std::string::npos || name == "..") return {};
  return cue.parent_path() / std::filesystem::path(std::u8string(name.begin(), name.end()));
}

}  // namespace

std::string read_saturn_data_track(const std::filesystem::path &disc, const SaturnBlockSink &sink) {
  const std::string ext = extension(disc);
  if (ext == ".chd") return read_chd_data_track(disc, sink).error;
  std::array<std::uint8_t, kDiscUserBytes> block{};
  if (ext == ".cue") {
    const auto loaded = load_cue_disc(disc);
    if (!loaded.disc) return std::string("the CUE sheet was refused: ") + disc_error_name(loaded.error);
    const auto &track = loaded.disc->tracks().front();
    if (track.type == DiscTrackType::audio) return "track 1 is not a data track";
    for (std::uint32_t i = 0; i < track.sector_count; ++i) {
      if (loaded.disc->read_user_data(track.first_lba + i, block) != DiscError::none) return "the data track cannot be read";
      if (!sink(block)) return "reading the disc was stopped";
    }
    return {};
  }
  if (ext == ".iso") {
    std::error_code ec;
    const auto size = std::filesystem::file_size(disc, ec);
    if (ec || size == 0 || size % kDiscUserBytes != 0 || size > kSaturnMaxTrackBytes) return "the ISO is not a whole number of 2048-byte blocks";
    std::ifstream in(disc, std::ios::binary);
    for (std::uintmax_t at = 0; at < size; at += block.size()) {
      if (!in.read(reinterpret_cast<char *>(block.data()), static_cast<std::streamsize>(block.size()))) return "the ISO cannot be read";
      if (!sink(block)) return "reading the disc was stopped";
    }
    return {};
  }
  return "a Saturn disc is a .chd, .cue or .iso file";
}

SaturnTracks read_saturn_tracks(const std::filesystem::path &disc, const SaturnBlockSink &sink) {
  constexpr std::uint32_t kLastFrame = 449999;
  SaturnTracks result;
  const std::string ext = extension(disc);
  const auto refuse = [&](std::string why) {
    result.tracks.clear();
    result.error = std::move(why);
    return result;
  };
  std::uint32_t stored = 0;
  if (ext == ".chd") {
    const ChdResult chd = read_chd_tracks(disc);
    if (!chd.error.empty()) return refuse(chd.error);
    std::uint32_t at = kDiscMsfLeadIn;
    ChdSectors image(disc);
    std::vector<std::uint8_t> frame(kDiscRawBytes);
    for (const ChdTrack &track : chd.tracks) {
      const bool data = track.number == 1, raw = track.type == "MODE1_RAW" || track.type == "MODE2_RAW";
      if (!data && !raw && track.type != "AUDIO") return refuse("a track after the first is neither audio nor raw data");
      if (data && track.pregap_stored) return refuse("the data track has a stored pregap");
      const std::uint32_t gap = data ? 0 : track.pregap, length = track.frames - (track.pregap_stored ? gap : 0);
      result.tracks.push_back({at, at + gap, data ? 0 : stored, data ? 0 : length, data || raw});
      at += gap + length;
      if (at > kLastFrame) return refuse("the disc is too long");
      if (data) continue;
      const std::string error = image.read(track.first + (track.pregap_stored ? gap : 0), length, [&](std::span<const std::uint8_t> sector) {
        if (raw) return sink(sector);
        for (std::size_t i = 0; i < frame.size(); i += 2) frame[i] = sector[i + 1], frame[i + 1] = sector[i];
        return sink(frame);
      });
      if (!error.empty()) return refuse(error);
      stored += length;
    }
    result.leadout = at;
  } else if (ext == ".cue") {
    const auto loaded = load_cue_disc(disc);
    if (!loaded.disc) return refuse(std::string("the CUE sheet was refused: ") + disc_error_name(loaded.error));
    std::array<std::uint8_t, kDiscRawBytes> frame{};
    for (const auto &track : loaded.disc->tracks()) {
      const bool data = track.number == 1, raw = track.type != DiscTrackType::audio;
      if (data && !raw) return refuse("track 1 is not a data track");
      if (!data && track.sector_size != kDiscRawBytes) return refuse("a track after the first is neither audio nor raw data");
      const std::uint32_t start = track.first_lba + kDiscMsfLeadIn;
      result.tracks.push_back({data ? start : start - track.pregap - track.index0_sectors, start, data ? 0 : stored, data ? 0 : track.sector_count, raw});
      result.leadout = start + track.sector_count;
      if (result.leadout > kLastFrame) return refuse("the disc is too long");
      if (data) continue;
      std::ifstream in(loaded.disc->files()[track.file_index].path, std::ios::binary);
      in.seekg(static_cast<std::streamoff>(track.file_offset));
      for (std::uint32_t i = 0; i < track.sector_count; ++i) {
        if (!in.read(reinterpret_cast<char *>(frame.data()), static_cast<std::streamsize>(frame.size()))) return refuse("a later track cannot be read");
        if (!sink(frame)) return refuse("reading the disc was stopped");
      }
      stored += track.sector_count;
    }
  } else if (ext != ".iso")
    return refuse("a Saturn disc is a .chd, .cue or .iso file");
  return result;
}

SaturnDisc identify_saturn_disc(const std::filesystem::path &disc, const std::function<bool()> &stop) {
  SaturnDisc result;
  Sha256Stream digest;
  std::vector<std::uint8_t> header;
  bool saturn = true;
  result.error = read_saturn_data_track(disc, [&](std::span<const std::uint8_t> block) {
    if (header.empty()) {
      header.assign(block.begin(), block.end());
      saturn = saturn_header(header);
    }
    digest.update(block);
    result.size += block.size();
    return saturn && result.size <= kSaturnMaxTrackBytes && !(stop && stop());
  });
  if (!saturn) result.error = "not a Saturn disc";
  if (!result.error.empty()) return result;
  if (header.size() < kHeaderBytes) {
    result.error = "not a Saturn disc";
    return result;
  }
  result.sha256 = digest.finish_hex();
  result.product = field(header, 0x20, 10);
  result.version = field(header, 0x2a, 6);
  result.area = field(header, 0x40, 10);
  result.title = field(header, 0x60, 112);
  return result;
}

namespace {
// The start of the data track's first sector, or nothing for another console's disc.
std::vector<std::uint8_t> saturn_start(const std::filesystem::path &disc) {
  const std::string ext = extension(disc);
  std::vector<std::uint8_t> start;
  if (ext == ".chd") {
    (void)read_chd_data_track(disc, [&](std::span<const std::uint8_t> block) {
      start.assign(block.begin(), block.end());
      return false;
    });
    return saturn_header(start) ? start : std::vector<std::uint8_t>{};
  }
  const std::filesystem::path data = ext == ".cue" ? first_cue_file(disc) : ext == ".iso" ? disc : std::filesystem::path();
  if (data.empty()) return {};
  start.resize(16 + kHeaderBytes);
  std::ifstream in(data, std::ios::binary);
  in.read(reinterpret_cast<char *>(start.data()), static_cast<std::streamsize>(start.size()));
  start.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));
  if (saturn_header(start)) return start;
  if (start.size() < 16) return {};
  start.erase(start.begin(), start.begin() + 16);  // raw: after sync and header
  return saturn_header(start) ? start : std::vector<std::uint8_t>{};
}
}  // namespace

bool looks_like_saturn_disc(const std::filesystem::path &disc) { return !saturn_start(disc).empty(); }

std::string saturn_disc_area(const std::filesystem::path &disc) {
  const auto start = saturn_start(disc);
  return start.size() < kHeaderBytes ? std::string() : field(start, 0x40, 10);
}

}  // namespace segarecomp
