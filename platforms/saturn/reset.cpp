#include "segarecomp/sha256.hpp"
#include <charconv>
#include <fstream>
#include <iostream>
#include <vector>
extern "C" {
#include "cd.h"
#include "video.h"
extern const char sat_firmware_digest[];
}

static sh2_stop observe(void *ctx, uint32_t a, unsigned w, int write, uint32_t *x) {
  auto status = sat_bus(ctx, a, w, write, x);
  if (status != SH2_OK)
    std::cerr << "refused address=" << a << " width=" << w << " write=" << write
              << " status=" << status << "\n";
  return status;
}

int main(int argc, char **argv) {
  uint64_t budget = 20000000;
  if (argc == 3) {
    std::string_view input(argv[2]);
    const auto *end = input.data() + input.size();
    auto parsed = std::from_chars(input.data(), end, budget);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !budget)
      return 2;
  } else if (argc != 2)
    return 2;
  std::vector<uint8_t> rom(SAT_ROM_SIZE);
  std::ifstream input(argv[1], std::ios::binary);
  if (!input.read(reinterpret_cast<char *>(rom.data()), SAT_ROM_SIZE) || input.peek() != EOF ||
      input.bad() || segarecomp::sha256_hex(rom) != sat_firmware_digest)
    return 2;
  static sat_machine board;
  static sat_video video;
  // The first generated boundary reads PC and SP from ROM. Neither chip
  // executes the post-firmware entry or receives a guest memory patch.
  const sat_vector vectors[] = {{1, 0x20000000, 0x06100000, SAT_LOW, 0, 0, 0},
                                {1, 0x20000000, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  if (sat_init(&board, vectors, SAT_HZ) != SH2_OK)
    return 2;
  static sat_cd cd;
  sat_cd_power(&cd);
  cd.latency = 16;
  board.cd = &cd;
  board.rom = rom.data();
  board.firmware_image = 1;
  sat_video_init(&video, 0);
  board.video = &video;
  board.chip[0].cpu.bus = observe;
  board.chip[0].cpu.reset = SH2_POWER_ON;
  auto status = sat_run(&board, budget);
  std::cout << "stop=" << status << " tick=" << board.now;
  for (const auto &chip : board.chip)
    std::cout << " chip=" << chip.id << " held=" << chip.held << " pc=" << chip.cpu.pc
              << " sp=" << chip.cpu.r[15] << " vbr=" << chip.cpu.vbr;
  std::cout << " command=" << (cd.cr[0] >> 8) << " index=" << cd.index;
  std::cout << " fields=" << video.frames << " low=" << segarecomp::sha256_hex(board.low)
            << " high=" << segarecomp::sha256_hex(board.high) << '\n';
  return status == SH2_BUDGET ? 0 : 1;
}
