#pragma once
// The tracks the build kept beside the first (`disc.audio`): one frame of header with "SDA1", the
// number of tracks, the lead-out and for each track its pregap, its start and its first stored
// frame (32-bit little-endian; bit 31 of the last marks a further data track), then 2352-byte
// frames: little-endian stereo samples, or raw sectors. Read while they play.
#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
extern "C" {
#include "cd.h"
}

class AudioTracks {
  std::ifstream in;
  std::array<sat_track, 99> tracks{};
  std::array<unsigned, 99> frames{};
  unsigned stored = 0;

  static int read(void *self, unsigned frame, uint8_t *out) {
    auto &in = static_cast<AudioTracks *>(self)->in;
    in.clear();
    in.seekg((static_cast<std::streamoff>(frame) + 1) * 2352);
    return static_cast<bool>(in.read(reinterpret_cast<char *>(out), 2352));
  }

public:
  // True when there is no such file (a disc of data only) or its tracks are now part of the disc.
  bool attach(const std::filesystem::path &path, sat_cd &cd) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec)
      return true;
    std::array<uint8_t, 2352> head{};
    in.open(path, std::ios::binary);
    if (size % 2352 || size / 2352 < 2 || size / 2352 > 450000 ||
        !in.read(reinterpret_cast<char *>(head.data()), 2352))
      return false;
    const auto word = [&](unsigned i) {
      return head[4 * i] | static_cast<unsigned>(head[4 * i + 1]) << 8 |
             static_cast<unsigned>(head[4 * i + 2]) << 16 |
             static_cast<unsigned>(head[4 * i + 3]) << 24;
    };
    const unsigned count = word(1), leadout = word(2);
    if (word(0) != 0x31414453 || count < 2 || count > 99)
      return false;
    stored = static_cast<unsigned>(size / 2352) - 1;
    for (unsigned i = 0; i < count; ++i) {
      tracks[i] = {word(3 + 3 * i), word(4 + 3 * i), word(5 + 3 * i) >> 31};
      frames[i] = word(5 + 3 * i) & 0x7fffffffu;
    }
    if (!sat_cd_tracks(&cd, tracks.data(), count, leadout))
      return false;
    cd.file_frames = frames.data();
    cd.raw_frames = stored;
    cd.frame = read;
    cd.frame_context = this;
    return true;
  }
};
