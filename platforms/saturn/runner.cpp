#include "segarecomp/sha256.hpp"
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <span>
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

// SBR2 extends the odd lanes with the four retained SMEM bytes. A bad image is never
// treated as a fresh battery. Stage in an exclusively created sibling.
static std::string header(const sat_machine &m, bool settings) {
  if (!settings)
    return "SBR1" + segarecomp::sha256_hex(m.backup);
  std::vector<uint8_t> bytes(std::begin(m.backup), std::end(m.backup));
  bytes.insert(bytes.end(), std::begin(m.smpc.settings), std::end(m.smpc.settings));
  return "SBR2" + segarecomp::sha256_hex(bytes);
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
  if (!in.read(stored.data(), 68))
    return false;
  bool extended = stored.starts_with("SBR2");
  if (!extended && !stored.starts_with("SBR1"))
    return false;
  std::vector<uint8_t> bytes(SAT_BACKUP_SIZE + (extended ? 4u : 0u));
  if (!in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())) ||
      in.peek() != EOF || in.bad() || stored.substr(4) != segarecomp::sha256_hex(bytes))
    return false;
  std::copy_n(bytes.begin(), SAT_BACKUP_SIZE, m.backup);
  if (extended)
    std::copy_n(bytes.begin() + SAT_BACKUP_SIZE, 4, m.smpc.settings);
  return true;
}

static bool save_backup(const fs::path &path, const sat_machine &m) {
  auto dir = path;
  dir += ".writing";
  std::error_code ec;
  if (!fs::create_directory(dir, ec))
    return false;
  auto tmp = dir / "lanes";
  std::ofstream out(tmp, std::ios::binary);
  bool extended = std::any_of(std::begin(m.smpc.settings), std::end(m.smpc.settings),
                              [](uint8_t b) { return b != 0; });
  out << header(m, extended);
  out.write(reinterpret_cast<const char *>(m.backup), SAT_BACKUP_SIZE);
  if (extended)
    out.write(reinterpret_cast<const char *>(m.smpc.settings), 4);
  out.close();
  if (out)
    fs::rename(tmp, path, ec);
  bool ok = out && !ec;
  if (!ok)
    fs::remove(tmp, ec);
  fs::remove(dir, ec);
  return ok;
}

// A portable comparison of observable checkpoints, not a save state.
// Encode integers in fixed order and omit host pointers and ABI padding.
static std::string checkpoint(const sat_headless &h) {
  std::vector<uint8_t> bytes;
  auto emit = [&](uint64_t x) {
    for (int bit = 56; bit >= 0; bit -= 8)
      bytes.push_back(static_cast<uint8_t>(x >> bit));
  };
  auto memory = [&](const auto &data) {
    bytes.insert(bytes.end(), std::begin(data), std::end(data));
  };
  const auto &m = h.machine;
  emit(m.now);
  emit(m.ims);
  emit(m.scu_requests);
  emit(m.completed_dma);
  for (const auto &chip : m.chip) {
    const auto &c = chip.cpu;
    for (auto x : c.r)
      emit(x);
    emit(c.pc);
    emit(c.sr);
    emit(c.gbr);
    emit(c.vbr);
    emit(c.pr);
    emit(c.mach);
    emit(c.macl);
    emit(c.image);
    emit(c.cycles);
    emit(c.irq_level);
    emit(c.irq_vector);
    emit(c.sleeping != 0);
    emit(chip.held != 0);
  }
  memory(m.low);
  memory(m.high);
  memory(m.backup);
  memory(m.sound_ram);
  for (const auto &slot : m.sound_slots)
    memory(slot);
  emit(m.sound_keys);
  memory(m.smpc.out);
  memory(m.smpc.connected);
  for (auto buttons : m.smpc.buttons)
    emit(buttons);
  emit(m.smpc.status);
  emit(m.dma.remaining);
  emit(h.cd.hirq);
  emit(h.cd.fad);
  for (auto word : h.cd.cr)
    emit(word);
  const auto &v = h.video;
  emit(v.frames);
  emit(v.field);
  emit(v.front);
  emit(v.pending);
  emit(v.copr);
  emit(v.lopr);
  memory(v.v1);
  memory(v.v2);
  memory(v.reg);
  memory(v.cram);
  memory(v.fb[0]);
  memory(v.fb[1]);
  return segarecomp::sha256_hex(bytes);
}

int main(int argc, char **argv) {
  bool checkpoints = argc > 2 && std::string_view(argv[argc - 1]) == "--checkpoints";
  if (checkpoints)
    --argc;
  bool cdda = argc > 2 && std::string_view(argv[argc - 1]) == "--cdda";
  if (cdda)
    --argc;
  fs::path backup;
  if (argc >= 4 && std::string_view(argv[argc - 2]) == "--backup") {
    backup = argv[argc - 1];
    if (backup.empty())
      return 2;
    argc -= 2;
  }
  std::vector<int> schedule;
  if (argc >= 4 && std::string_view(argv[argc - 2]) == "--inputs") {
    std::ifstream input(argv[argc - 1]);
    std::string token;
    while (input >> token) {
      if (schedule.size() >= 3600)
        return 2;
      if (token == "none") {
        schedule.push_back(-1);
        continue;
      }
      unsigned bits = 0;
      const char *limit = token.data() + token.size();
      auto parsed = std::from_chars(token.data(), limit, bits, 16);
      if (parsed.ec != std::errc{} || parsed.ptr != limit || (bits & ~0xfff8u))
        return 2;
      schedule.push_back(static_cast<int>(bits));
    }
    if (!input.eof() || input.bad() || schedule.empty())
      return 2;
    argc -= 2;
  }
  unsigned buttons = 0;
  bool replay = argc >= 4 && std::string_view(argv[argc - 2]) == "--pad1";
  bool connected = replay && std::string_view(argv[argc - 1]) != "none";
  if (replay && !schedule.empty())
    return 2;
  if (connected) {
    std::string_view mask(argv[argc - 1]);
    const char *limit = mask.data() + mask.size();
    auto result = std::from_chars(mask.data(), limit, buttons, 16);
    if (result.ec != std::errc{} || result.ptr != limit || (buttons & ~0xfff8u))
      return 2;
  }
  if (replay)
    argc -= 2;
  if (sat_compiled.file_count > 99 || argc != 2 + static_cast<int>(sat_compiled.file_count)) {
    std::cerr << "usage: saturn-headless frames [disc.bin ...] [--pad1 hex|none | --inputs file] "
                 "[--backup file] [--cdda] [--checkpoints]\n";
    return 2;
  }
  unsigned frames = 0;
  std::string_view arg(argv[1]);
  auto end = arg.data() + arg.size();
  auto parsed = std::from_chars(arg.data(), end, frames);
  if (parsed.ec != std::errc{} || parsed.ptr != end || !frames || frames > 3600)
    return 2;
  if (!schedule.empty() && schedule.size() != frames)
    return 2;
  const unsigned stride = sat_compiled.sector_bytes;
  if ((stride != 2048 && stride != 2352) || sat_compiled.sectors > SAT_MAX_SECTORS)
    return 2;
  std::vector<uint8_t> raw, disc;
  unsigned total = 0;
  for (unsigned i = 0; i < sat_compiled.file_count; i++) {
    const auto &file = sat_compiled.files[i];
    if (!file.frames || file.frames > SAT_MAX_SECTORS - total ||
        (!i && file.frames < sat_compiled.sectors))
      return 2;
    total += file.frames;
    unsigned width = i ? 2352 : stride;
    auto &buffer = width == 2352 ? raw : disc;
    size_t start = buffer.size(), length = file.frames * width;
    buffer.resize(start + length);
    std::ifstream input(argv[2 + i], std::ios::binary);
    if (!input.read(reinterpret_cast<char *>(buffer.data() + start),
                    static_cast<std::streamsize>(length)) ||
        input.peek() != EOF ||
        segarecomp::sha256_hex(std::span<const uint8_t>(buffer).subspan(start)) != file.sha256)
      return 2;
  }
  if (stride == 2352) {
    disc.resize(sat_compiled.sectors * 2048);
    for (size_t i = 0; i < sat_compiled.sectors; ++i)
      std::copy_n(raw.data() + stride * i + 16, 2048, disc.data() + i * 2048);
  }
  static sat_headless h;
  if (sat_start(&h, &sat_compiled, disc.data(), disc.size()) != SH2_OK)
    return 2;
  if (sat_compiled.track_count > 1) {
    h.cd.raw = raw.data();
    h.cd.raw_frames = static_cast<unsigned>(raw.size() / 2352);
    h.cd.file_frames = sat_compiled.file_frames;
  }
  std::vector<uint8_t> audio;
  if (cdda) {
    h.cd.audio_context = &audio;
    h.cd.audio = [](void *ctx, unsigned, const uint8_t *frame) {
      auto &stream = *static_cast<std::vector<uint8_t> *>(ctx);
      stream.insert(stream.end(), frame, frame + 2352);
    };
  }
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
    if (!display.poll(h.machine, replay || !schedule.empty()))
      break;
#endif
    if (!schedule.empty())
      sat_pad(&h.machine, 0, schedule[i] >= 0, static_cast<uint16_t>(schedule[i]));
    audio.clear();
    auto status = sat_frame(&h, 1000000);
    const auto &cpu = h.machine.chip[0].cpu;
    if (status != SH2_OK) {
      std::cerr << "stop=" << status << " pc=" << cpu.pc << " image=" << cpu.image
                << " tick=" << h.machine.now << " field=" << h.video.frames
                << " line=" << h.video.line << '\n';
      return 1;
    }
#ifdef SATURN_DISPLAY
    if (!display.play(audio) || !display.present(h.video)) {
      std::cerr << SDL_GetError() << '\n';
      return 1;
    }
#endif
    pixels.clear();
    for (unsigned y = 0; y < h.video.output_height; ++y)
      for (unsigned x = 0; x < h.video.width; ++x) {
        auto color = h.video.frame[y][x];
        pixels.push_back(static_cast<uint8_t>(color >> 8));
        pixels.push_back(static_cast<uint8_t>(color));
      }
    std::cout << h.video.frames << " " << cpu.image << " " << cpu.pc << " ";
    if (cdda)
      std::cout << audio.size() / 2352 << " " << segarecomp::sha256_hex(audio) << " ";
    if (checkpoints)
      std::cout << checkpoint(h) << " ";
    std::cout << segarecomp::sha256_hex(pixels) << '\n';
  }
  if (!backup.empty() && !save_backup(backup, h.machine))
    return 2;
}
