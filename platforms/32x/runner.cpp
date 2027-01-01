// The `main` of a generated 32X program: a headless run with a report, or the game in a window.
#include "machine.h"
#include "segarecomp/sha256.hpp"
#include "sound.h"
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#ifdef S32X_DISPLAY
#include "display.hpp"
#endif

namespace {
std::vector<uint8_t> read(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

// Lines of a frame number and the buttons held from it on, in hexadecimal: `600 80`.
bool pads(const std::string &path, std::map<uint64_t, uint8_t> &out) {
  std::ifstream in(path);
  std::string line;
  if (!in)
    return false;
  while (std::getline(in, line)) {
    if (line.empty())
      continue;
    std::istringstream words(line);
    uint64_t frame = 0;
    unsigned mask = 0;
    if (!(words >> frame >> std::hex >> mask) || mask > 255)
      return false;
    out[frame] = static_cast<uint8_t>(mask);
  }
  return true;
}

bool write_picture(const std::string &path, const s32x_machine &m) {
  std::ofstream out(path, std::ios::binary);
  out << "P6\n" << S32X_WIDTH << ' ' << S32X_HEIGHT << "\n255\n";
  out.write(reinterpret_cast<const char *>(m.picture), sizeof m.picture);
  return out.good();
}

bool write_wave(const std::string &path, const std::vector<int16_t> &samples) {
  std::ofstream out(path, std::ios::binary);
  const auto put = [&](uint32_t v, unsigned bytes) {
    for (; bytes; --bytes, v >>= 8)
      out.put(static_cast<char>(v & 255));
  };
  const auto size = static_cast<uint32_t>(samples.size() * 2);
  out << "RIFF";
  put(size + 36, 4);
  out << "WAVEfmt ";
  put(16, 4), put(1, 2), put(2, 2), put(S32X_RATE, 4), put(S32X_RATE * 4, 4), put(4, 2), put(16, 2);
  out << "data";
  put(size, 4);
  for (const int16_t v : samples)
    put(static_cast<uint16_t>(v), 2);
  return out.good();
}

// The battery-backed memory, written beside the old file first so that a failure keeps that one.
void keep(const std::string &path, const s32x_machine &m) {
  if (path.empty() || !m.save.storage_bytes)
    return;
  const std::string part = path + ".part";
  {
    std::ofstream out(part, std::ios::binary);
    out.write(reinterpret_cast<const char *>(m.save_bytes), m.save.storage_bytes);
    if (!out.flush()) {
      std::cerr << "32x: the save file cannot be written\n";
      return;
    }
  }
  std::error_code ec;
  std::filesystem::rename(part, path, ec);
  if (ec)
    std::cerr << "32x: the save file cannot be written\n";
}

struct Console {
  std::unique_ptr<s32x_machine> machine = std::make_unique<s32x_machine>();
  std::unique_ptr<GenesisRuntime> genesis = std::make_unique<GenesisRuntime>();
  std::unique_ptr<s32x_sound> sound = std::make_unique<s32x_sound>();
  bool attached = false;

  Console() = default;
  Console(const Console &) = delete;
  Console &operator=(const Console &) = delete;
  ~Console() {
    if (attached)
      s32x_sound_detach(sound.get());
  }
  bool power(const std::vector<uint8_t> &rom, uint64_t budget) {
    if (attached)
      s32x_sound_detach(sound.get());
    attached = false;
    if (!s32x_init(machine.get(), genesis.get(), &s32x_compiled, rom.data(), static_cast<uint32_t>(rom.size())))
      return false;
    machine->budget = budget;
    s32x_sound_attach(sound.get(), machine.get());
    return attached = true;
  }
  void restore(const std::vector<uint8_t> &saved) {
    if (machine->save.storage_bytes && saved.size() == machine->save.storage_bytes)
      std::copy(saved.begin(), saved.end(), machine->save_bytes);
  }
};

int usage() {
  std::cerr << "usage: program CARTRIDGE --instruction-budget N [--frames N] [--pads FILE] [--picture FILE.ppm]\n"
               "       [--picture-every N] [--sound FILE.wav] [--save FILE]\n"
               "The budget counts instructions of the 68000; 0 is none, for playing.\n";
  return 2;
}
} // namespace

int main(int argc, char **argv) {
  if (argc < 2 || argc % 2)
    return usage();
  uint64_t budget = 0, frames = 0, every = 0;
  bool bounded = false;
  std::string picture, wave, save;
  std::map<uint64_t, uint8_t> script;
  for (int i = 2; i + 1 < argc; i += 2) {
    const std::string_view key = argv[i], value = argv[i + 1];
    const auto number = [&](uint64_t &out) {
      const auto r = std::from_chars(value.data(), value.data() + value.size(), out);
      return r.ec == std::errc{} && r.ptr == value.data() + value.size();
    };
    if (key == "--instruction-budget" && number(budget))
      bounded = true;
    else if (key == "--frames" && number(frames))
      ;
    else if (key == "--picture-every" && number(every))
      ;
    else if (key == "--picture")
      picture = value;
    else if (key == "--sound")
      wave = value;
    else if (key == "--save")
      save = value;
    else if (key == "--pads" && pads(std::string(value), script))
      ;
    else
      return usage();
  }
#ifndef S32X_DISPLAY
  if (!bounded || !budget) // a program without a window has to end by itself
    return usage();
#else
  (void)bounded;
#endif
  const std::vector<uint8_t> rom = read(argv[1]);
  if (rom.size() != s32x_compiled.rom_size || segarecomp::sha256_hex(rom) != s32x_compiled.sha256) {
    std::cerr << "32x: this program was built from another cartridge\n";
    return 2;
  }
  Console console;
  if (!console.power(rom, budget)) {
    std::cerr << "32x: the cartridge cannot be started\n";
    return 2;
  }
  s32x_machine &m = *console.machine;
  if (!save.empty())
    console.restore(read(save));
#ifdef S32X_DISPLAY
  Display display;
  if (!display.start(s32x_compiled.sha256)) {
    std::cerr << SDL_GetError() << '\n';
    return 1;
  }
#endif
  std::vector<int16_t> heard, samples(2 * S32X_AUDIO_RING);
  bool left = false;
  for (uint64_t frame = 0; !left && (!frames || frame < frames); ++frame) {
    if (const auto at = script.find(frame); at != script.end())
      genesis_runtime_set_pad1(m.genesis, at->second);
    const s32x_end end = s32x_run_frame(&m);
    const unsigned count = s32x_sound_read(console.sound.get(), samples.data(), S32X_AUDIO_RING);
    if (!wave.empty())
      heard.insert(heard.end(), samples.begin(), samples.begin() + 2 * count);
    if (end)
      break;
#ifdef S32X_DISPLAY
    display.sound(samples.data(), count);
    left = !display.frame(m, !script.empty());
    if (display.reset()) { // the console switched off and on; the battery stays
      const std::vector<uint8_t> kept(m.save_bytes, m.save_bytes + m.save.storage_bytes);
      if (!console.power(rom, budget))
        return 1;
      console.restore(kept);
    }
    display.pace();
#endif
    if (every && !picture.empty() && m.frames % every == 0) {
      std::filesystem::path p(picture);
      p.replace_filename(p.stem().string() + "-" + std::to_string(m.frames) + ".ppm");
      if (!write_picture(p.string(), m))
        return 1;
    }
  }
  keep(save, m);
  if ((!picture.empty() && !write_picture(picture, m)) || (!wave.empty() && !write_wave(wave, heard))) {
    std::cerr << "32x: an output file cannot be written\n";
    return 1;
  }
  uint8_t digest[32];
  s32x_digest(&m, digest);
  std::string hex;
  for (const uint8_t b : digest) {
    char text[3];
    std::snprintf(text, sizeof text, "%02x", b);
    hex += text;
  }
  char where[160];
  std::snprintf(where, sizeof where, "\"pc\":\"0x%x\",\"address\":\"0x%x\",\"detail\":%u,\"processor\":%u", m.end_pc, m.end_address,
                m.end_detail, m.end_cpu);
  std::cout << "{\"schema\":\"segarecomp.32x.run.v1\",\"end\":\"" << (m.end ? s32x_end_name(m.end) : "frames") << "\"," << where
            << ",\"frames\":" << m.frames << ",\"instructions\":" << m.main_instructions << ",\"ignored_accesses\":" << m.ignored
            << ",\"unknown_sound_images\":" << console.sound->unknown
            << ",\"sound_fault\":" << static_cast<unsigned>(console.sound->z80.sound_fault) << ",\"digest\":\"" << hex << "\"}\n";
  const bool stopped = m.end && m.end != S32X_BUDGET;
#ifdef S32X_DISPLAY
  if (stopped) {
    const std::string why = std::string(s32x_end_name(m.end)) + ": this build has no code for what came next.";
    display.stopped(why.c_str());
  }
#endif
  return stopped ? 3 : 0;
}
