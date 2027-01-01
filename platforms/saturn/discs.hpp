#pragma once
// The discs of the program's game (ADR 0433). The build keeps the data track of the first as
// `disc.track` and of the others beside it as `disc2.track`, `disc3.track`, ..., each with its
// later tracks (tracks.hpp). One is in the drive. Another is read and checked when it is put in.
#include "segarecomp/sha256.hpp"
#include "tracks.hpp"
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
extern "C" {
#include "headless.h"
#include "machine.h"
}

extern "C" const char sat_disc_digest[];
extern "C" const char *const sat_more_discs[];

class Discs {
  std::filesystem::path first;
  std::vector<uint8_t> sectors;
  std::unique_ptr<AudioTracks> audio = std::make_unique<AudioTracks>();
  unsigned in = 0, all = 0;

  std::filesystem::path track(unsigned n) const {
    auto path = first;
    if (n > 1)
      path.replace_filename(first.stem().string() + std::to_string(n) + first.extension().string());
    return path;
  }
  static size_t blocks(const std::filesystem::path &path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    return ec || !size || size % 2048 || size > uint64_t{SAT_MAX_SECTORS} * 2048
               ? 0
               : static_cast<size_t>(size / 2048);
  }

public:
  // The disc in the drive, from 1; 0 with none. And how many the game has.
  unsigned number() const { return in; }
  unsigned count() const { return all; }
  std::vector<uint8_t> &bytes() { return sectors; }

  void open(const std::filesystem::path &path) {
    first = path;
    for (all = 1; sat_more_discs[all - 1];)
      ++all;
  }
  // Takes the disc out of the file into memory. False: it is missing or not the one the program was
  // built from, and the one before stays.
  bool read(unsigned n) {
    if (!n || n > all)
      return false;
    if (n == in)
      return true;
    const size_t size = blocks(track(n)) * 2048;
    std::vector<uint8_t> next(size);
    std::ifstream file(track(n), std::ios::binary);
    if (!size || !file.read(reinterpret_cast<char *>(next.data()), std::streamsize(size)) ||
        segarecomp::sha256_hex(next) != (n == 1 ? sat_disc_digest : sat_more_discs[n - 2]))
      return false;
    sectors = std::move(next);
    in = n;
    return true;
  }
  // The drive as it is when the console is switched on with this disc in it.
  bool put(sat_cd &cd) {
    const auto audio_to = cd.audio;
    auto *const context = cd.audio_context;
    sat_cd_power(&cd);
    cd.latency = 16;
    cd.audio = audio_to, cd.audio_context = context;
    if (!in)
      return true;
    cd.disc = sectors.data();
    cd.sectors = sectors.size() / 2048;
    cd.fad = 150;
    cd.report_period = SAT_HZ / 75;
    cd.report_due = cd.report_period;
    cd.reply_pending = 1;
    audio = std::make_unique<AudioTracks>();
    return audio->attach(track(in).replace_extension(".audio"), cd);
  }
  // Calls `look` with the size and the tracks of disc `n` in the drive, for a check of a state that
  // was made with it. Nothing is read from the disc meanwhile.
  template <typename Look> const char *as(unsigned n, sat_cd &cd, Look look) {
    if (n == in)
      return look();
    if (!n || n > all)
      return "The state is of a disc this game does not have.";
    const size_t size = blocks(track(n));
    if (!size)
      return "The disc this state is of is missing.";
    const auto held = std::make_unique<sat_cd>(cd);
    AudioTracks other;
    sat_cd_power(&cd);
    cd.disc = sectors.data(), cd.sectors = size;
    const bool whole = other.attach(track(n).replace_extension(".audio"), cd);
    const char *why =
        whole ? look() : "The audio tracks beside the disc of this state are damaged.";
    cd = *held;
    return why;
  }
};
