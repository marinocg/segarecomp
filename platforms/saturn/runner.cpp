#include "segarecomp/sha256.hpp"
#include <charconv>
#include <fstream>
#include <iostream>
#include <string_view>
#include <vector>
extern "C" {
#include "headless.h"
}

int main(int argc, char **argv) {
  if (argc != (sat_compiled.sectors ? 3 : 2)) {
    std::cerr << "usage: saturn-headless frames [disc.bin]\n";
    return 2;
  }
  unsigned frames = 0;
  std::string_view arg(argv[1]);
  auto end = arg.data() + arg.size();
  auto parsed = std::from_chars(arg.data(), end, frames);
  if (parsed.ec != std::errc{} || parsed.ptr != end || !frames || frames > 3600)
    return 2;
  std::vector<uint8_t> disc(sat_compiled.sectors * 2048);
  if (!disc.empty()) {
    std::ifstream input(argv[2], std::ios::binary);
    if (!input.read(reinterpret_cast<char *>(disc.data()), static_cast<std::streamsize>(disc.size())) ||
        input.peek() != EOF || segarecomp::sha256_hex(disc) != sat_compiled.sha256)
      return 2;
  }
  static sat_headless h;
  if (sat_start(&h, &sat_compiled, disc.data(), disc.size()) != SH2_OK)
    return 2;
  std::vector<uint8_t> pixels;
  for (unsigned i = 0; i < frames; ++i) {
    auto status = sat_frame(&h, 1000000);
    const auto &cpu = h.machine.chip[0].cpu;
    if (status != SH2_OK) {
      std::cerr << "stop=" << status << " pc=" << cpu.pc << " image=" << cpu.image << '\n';
      return 1;
    }
    pixels.clear();
    for (const auto &row : h.video.frame)
      for (auto color : row) {
        pixels.push_back(static_cast<uint8_t>(color >> 8));
        pixels.push_back(static_cast<uint8_t>(color));
      }
    std::cout << h.video.frames << " " << cpu.image << " " << cpu.pc << " "
              << segarecomp::sha256_hex(pixels) << '\n';
  }
}
