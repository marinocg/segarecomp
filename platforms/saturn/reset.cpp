#include "segarecomp/sha256.hpp"
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <vector>
extern "C" {
#include "headless.h"
#include "sound.h"
#include "internal.h"
#include "derive.h"
extern const unsigned sat_stage_entries[];
extern const char sat_firmware_digest[], sat_disc_digest[];
extern const unsigned sat_dynamic_count;
extern const uint32_t sat_dynamic_ids[], sat_dynamic_sizes[];
extern const uint8_t *const sat_dynamic_data[];
extern const unsigned sat_derivation_count;
extern const uint32_t sat_derivation_words[];
extern const uint8_t sat_derivation_bytes[];
extern const char *const sat_derivation_digests[];
}

static sh2_stop observe(void *ctx, uint32_t a, unsigned w, int write, uint32_t *x) {
  auto status = sat_bus(ctx, a, w, write, x);
  const auto *attempt = static_cast<sat_chip *>(ctx)->attempt;
  if (status != SH2_OK && !(attempt && attempt->video_retry))
    std::cerr << "refused address=" << a << " width=" << w << " write=" << write
              << " status=" << status << "\n";
  return status;
}

int main(int argc, char **argv) {
  // Optional retained clock and physical area inputs. Leave a cold machine
  // unconfigured unless the caller explicitly supplies them.
  bool clock_set = false, va2 = false, defer_irq = false;
  unsigned region = 0;
  std::string_view derive;
  while (argc > 2) {
    std::string_view flag = argv[argc - 1];
    if (flag == "--clock-set" && !clock_set)
      clock_set = true;
    else if (flag == "--va2-low-mirror" && !va2)
      va2 = true;
    else if (flag == "--defer-slot-irq" && !defer_irq)
      defer_irq = true;
    else if (flag.starts_with("--derive=") && derive.empty() && flag.size() > 9)
      derive = flag.substr(9);
    else if (flag.starts_with("--region=") && !region) {
      flag.remove_prefix(9);
      const auto *end = flag.data() + flag.size();
      auto parsed = std::from_chars(flag.data(), end, region);
      if (parsed.ec != std::errc{} || parsed.ptr != end || !region || region > 15)
        return 2;
    } else
      break;
    --argc;
  }
  std::vector<uint8_t> sectors;
  if (sat_disc_digest[0]) {
    if (argc < 3)
      return 2;
    std::ifstream media(argv[--argc], std::ios::binary | std::ios::ate);
    std::streamoff size = media.tellg();
    if (size <= 0 || size % 2048 || size > SAT_MAX_SECTORS * 2048)
      return 2;
    sectors.resize(static_cast<size_t>(size));
    if (!media.seekg(0).read(reinterpret_cast<char *>(sectors.data()), size) ||
        media.peek() != EOF || media.bad() || segarecomp::sha256_hex(sectors) != sat_disc_digest)
      return 2;
  }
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
  static std::vector<sat_dynamic> dynamic;
  for (unsigned i = 0; i < sat_dynamic_count; ++i)
    dynamic.push_back({sat_dynamic_ids[i], sat_dynamic_sizes[i], sat_dynamic_data[i]});
  // Isolated derivations of a recompilation map (ADR 0378): every output in
  // map order, a failed one as zeros so the others keep their place. Local
  // build input only, never published.
  if (!derive.empty()) {
    std::ofstream out(std::string(derive), std::ios::binary | std::ios::trunc);
    const uint32_t *words = sat_derivation_words;
    const uint8_t *bytes = sat_derivation_bytes;
    int failed = 0;
    for (unsigned i = 0; i < sat_derivation_count; ++i) {
      std::vector<uint8_t> output(words[21]);
      char why[160] = "";
      int result = sat_derive(rom.data(), dynamic.data(), sat_dynamic_count,
                              words, bytes, output.data(), why, sizeof why);
      if (!result && segarecomp::sha256_hex(output) != sat_derivation_digests[i]) {
        result = 1;
        snprintf(why, sizeof why, "output differs from the map");
      }
      if (result) {
        std::fill(output.begin(), output.end(), 0);
        std::cerr << "saturn-reset: derivation " << i << " refused: " << why << "\n";
        failed = 1;
      }
      out.write(reinterpret_cast<const char *>(output.data()), static_cast<std::streamsize>(output.size()));
      bytes += sat_derivation_input_size(words);
      words += sat_derivation_words_size(words);
    }
    return out.flush() && !failed ? 0 : 2;
  }
  static sat_machine board;
  static sat_video video;
  // The first generated boundary reads PC and SP from ROM. Neither chip
  // executes the post-firmware entry or receives a guest memory patch.
  const sat_vector vectors[] = {{1, 0x20000000, 0x06100000, SAT_LOW, 0, 0, 0},
                                {1, 0x20000000, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  if (sat_init(&board, vectors, SAT_HZ) != SH2_OK)
    return 2;
#ifdef SATURN_DSP_IMAGE
  board.dsp.image = &sat_compiled_dsp;
#endif
#ifdef SATURN_SOUND_PROGRAM
  board.audio.step = sat_audio_step;
#endif
  board.va2_low_mirror = va2;
  board.defer_slot_irq = defer_irq;
  board.smpc.time_set = clock_set;
  board.smpc.region = static_cast<uint8_t>(region);
  static sat_cd cd;
  sat_cd_power(&cd);
  if (!sectors.empty()) {
    cd.disc = sectors.data();
    cd.sectors = sectors.size() / 2048;
    cd.fad = 150;
    cd.report_period = SAT_HZ / 75;
    cd.report_due = cd.report_period;
    cd.reply_pending = 1;
  }
  cd.latency = 16;
  board.cd = &cd;
  board.rom = rom.data();
  board.firmware_image = 1;
  board.stage_entries = sat_stage_entries;
  // Position-independent images bound by live bytes (ADR 0377).
  board.dynamic = dynamic.data();
  board.dynamic_count = sat_dynamic_count;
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
