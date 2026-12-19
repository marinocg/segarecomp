#include "segarecomp/sha256.hpp"
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>
extern "C" {
#include "headless.h"
}

#ifdef SATURN_DISPLAY
#include "display.hpp"
#endif

namespace fs = std::filesystem;

// A save contains only the connected odd lanes. A bad image is never
// treated as a fresh battery. Stage in an exclusively created sibling.
static std::string header(const sat_machine &m) {
  return "SBR1" + segarecomp::sha256_hex(m.backup);
}

static bool load_backup(const fs::path &path, sat_machine &m) {
  std::error_code ec;
  auto type = fs::symlink_status(path, ec).type();
  if (type == fs::file_type::not_found)
    return true;
  if (ec || type != fs::file_type::regular)
    return false;
  std::ifstream in(path, std::ios::binary);
  std::string stored(68, ' ');
  return in.read(stored.data(), 68) &&
         in.read(reinterpret_cast<char *>(m.backup), SAT_BACKUP_SIZE) && in.peek() == EOF &&
         !in.bad() && stored == header(m);
}

static bool save_backup(const fs::path &path, const sat_machine &m) {
  auto dir = path;
  dir += ".writing";
  std::error_code ec;
  if (!fs::create_directory(dir, ec))
    return false;
  auto tmp = dir / "lanes";
  std::ofstream out(tmp, std::ios::binary);
  out << header(m);
  out.write(reinterpret_cast<const char *>(m.backup), SAT_BACKUP_SIZE);
  out.close();
  if (out)
    fs::rename(tmp, path, ec);
  bool ok = out && !ec;
  if (!ok)
    fs::remove(tmp, ec);
  fs::remove(dir, ec);
  return ok;
}

int main(int argc, char **argv) {
  fs::path backup;
  if (argc >= 4 && std::string_view(argv[argc - 2]) == "--backup") {
    backup = argv[argc - 1];
    if (backup.empty())
      return 2;
    argc -= 2;
  }
  unsigned buttons = 0;
  bool replay = argc >= 4 && std::string_view(argv[argc - 2]) == "--pad1";
  bool connected = replay && std::string_view(argv[argc - 1]) != "none";
  if (connected) {
    std::string_view mask(argv[argc - 1]);
    const char *limit = mask.data() + mask.size();
    auto result = std::from_chars(mask.data(), limit, buttons, 16);
    if (result.ec != std::errc{} || result.ptr != limit || (buttons & ~0xfff8u))
      return 2;
  }
  if (replay)
    argc -= 2;
  if (argc != (sat_compiled.sectors ? 3 : 2)) {
    std::cerr << "usage: saturn-headless frames [disc.bin] [--pad1 hex|none] [--backup file]\n";
    return 2;
  }
  unsigned frames = 0;
  std::string_view arg(argv[1]);
  auto end = arg.data() + arg.size();
  auto parsed = std::from_chars(arg.data(), end, frames);
  if (parsed.ec != std::errc{} || parsed.ptr != end || !frames || frames > 3600)
    return 2;
  const unsigned stride = sat_compiled.sector_bytes;
  if ((stride != 2048 && stride != 2352) || sat_compiled.sectors > SAT_MAX_SECTORS)
    return 2;
  std::vector<uint8_t> disc(sat_compiled.sectors * stride);
  if (!disc.empty()) {
    std::ifstream input(argv[2], std::ios::binary);
    if (!input.read(reinterpret_cast<char *>(disc.data()),
                    static_cast<std::streamsize>(disc.size())) ||
        input.peek() != EOF || segarecomp::sha256_hex(disc) != sat_compiled.sha256)
      return 2;
    // AOT checked every Mode 1 header. Bind the entire raw file before
    // normalizing, including bytes outside the payload and claimed images.
    if (stride == 2352) {
      std::vector<uint8_t> payload(sat_compiled.sectors * 2048);
      for (size_t i = 0; i < sat_compiled.sectors; ++i)
        std::copy_n(disc.data() + stride * i + 16, 2048, payload.data() + i * 2048);
      disc.swap(payload);
    }
  }
  static sat_headless h;
  if (sat_start(&h, &sat_compiled, disc.data(), disc.size()) != SH2_OK)
    return 2;
  if (!backup.empty() && !load_backup(backup, h.machine))
    return 2;
#ifdef SATURN_DSP_IMAGE
  h.machine.dsp.image = &sat_compiled_dsp;
#endif
  if (replay)
    sat_pad(&h.machine, 0, connected, static_cast<uint16_t>(buttons));
#ifdef SATURN_DISPLAY
  Display display;
  if (!display.start()) {
    std::cerr << SDL_GetError() << '\n';
    return 1;
  }
#endif
  std::vector<uint8_t> pixels;
  for (unsigned i = 0; i < frames; ++i) {
#ifdef SATURN_DISPLAY
    if (!display.poll(h.machine, replay))
      break;
#endif
    auto status = sat_frame(&h, 1000000);
    const auto &cpu = h.machine.chip[0].cpu;
    if (status != SH2_OK) {
      std::cerr << "stop=" << status << " pc=" << cpu.pc << " image=" << cpu.image << '\n';
      return 1;
    }
#ifdef SATURN_DISPLAY
    if (!display.present(h.video)) {
      std::cerr << SDL_GetError() << '\n';
      return 1;
    }
#endif
    pixels.clear();
    for (const auto &row : h.video.frame)
      for (auto color : row) {
        pixels.push_back(static_cast<uint8_t>(color >> 8));
        pixels.push_back(static_cast<uint8_t>(color));
      }
    std::cout << h.video.frames << " " << cpu.image << " " << cpu.pc << " "
              << segarecomp::sha256_hex(pixels) << '\n';
  }
  if (!backup.empty() && !save_backup(backup, h.machine))
    return 2;
}
