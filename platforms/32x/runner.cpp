// The `main` of a generated 32X program: a headless run with a report, or the game in a window.
#include "machine.h"
#include "segarecomp/sha256.hpp"
#include "sound.h"
#include "state.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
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
#include "states.hpp"
#endif

namespace {
std::vector<uint8_t> read(const std::string &path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

// Lines of a frame number and the buttons held from it on, in hexadecimal: `600 80`.
bool pads(const std::string &path, std::map<uint64_t, uint16_t> &out) {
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
    if (!(words >> frame >> std::hex >> mask) || mask > GENESIS_PAD_ALL_MASK)
      return false;
    out[frame] = static_cast<uint16_t>(mask);
  }
  return true;
}

// ADR 0426: SEGARECOMP_GENESIS_PADS plugs the pads in without asking the viewer; false when it says nothing.
bool plug_from_environment(s32x_machine &m) {
  const char *text = std::getenv("SEGARECOMP_GENESIS_PADS");
  GenesisPadChoice choice[2];
  if (!text || !*text)
    return false;
  if (genesis_pad_choice_parse(text, choice)) {
    std::cerr << "32x: SEGARECOMP_GENESIS_PADS is auto, 3 or 6, or one for each port: 6,3\n";
    return false;
  }
  const GenesisPadType game = genesis_pad_type_from_support_field(m.rom + 0x190);
  for (unsigned port = 0; port < 2; ++port)
    genesis_runtime_set_pad_type(m.genesis, port, choice[port] == GENESIS_PAD_CHOICE_AUTO  ? game
                                                  : choice[port] == GENESIS_PAD_CHOICE_SIX ? GENESIS_PAD_SIX_BUTTON
                                                                                           : GENESIS_PAD_THREE_BUTTON);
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

// The battery-backed memory, written beside the old file first so that a failure keeps that one. The
// old one stays as `.prev`: after an earlier state was loaded it may be the newer save.
void keep(const std::string &path, const s32x_machine &m) {
  if (path.empty() || !m.save.storage_bytes)
    return;
  const std::vector<uint8_t> old = read(path);
  if (old.size() == m.save.storage_bytes && std::equal(old.begin(), old.end(), m.save_bytes))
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
  if (!old.empty())
    std::filesystem::copy_file(path, path + ".prev", std::filesystem::copy_options::overwrite_existing, ec);
  std::filesystem::rename(part, path, ec);
  if (ec)
    std::cerr << "32x: the save file cannot be written\n";
}

struct Console {
  std::unique_ptr<s32x_machine> machine = std::make_unique<s32x_machine>();
  std::unique_ptr<GenesisRuntime> genesis = std::make_unique<GenesisRuntime>();
  std::unique_ptr<s32x_sound> sound = std::make_unique<s32x_sound>();
  bool attached = false, plugged = false; // plugged: the environment says which pads there are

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
    plugged = plug_from_environment(*machine);
    s32x_sound_attach(sound.get(), machine.get());
    return attached = true;
  }
  void restore(const std::vector<uint8_t> &saved) {
    if (machine->save.storage_bytes && saved.size() == machine->save.storage_bytes)
      std::copy(saved.begin(), saved.end(), machine->save_bytes);
  }
};

// What tells this program from another: a state names code by its number in it.
std::array<uint8_t, 32> program_identity() {
  std::string text = s32x_compiled.sha256;
  for (unsigned i = 0; i < s32x_compiled.code_count; ++i) {
    const s32x_code &c = s32x_compiled.code[i];
    text += '/' + std::to_string(c.id) + ',' + std::to_string(c.size) + ',' + std::to_string(c.rom);
  }
  for (unsigned i = 0; i < s32x_compiled.space_count; ++i) {
    const s32x_space &s = s32x_compiled.spaces[i];
    text += '+' + std::to_string(s.address) + ',' + std::to_string(s.size) + ',' + std::to_string(s.rom);
  }
  const std::string hex = segarecomp::sha256_hex(std::vector<uint8_t>(text.begin(), text.end()));
  std::array<uint8_t, 32> out{};
  for (size_t i = 0; i < out.size(); ++i)
    std::from_chars(hex.data() + 2 * i, hex.data() + 2 * i + 2, out[i], 16);
  return out;
}

bool write_state(const std::string &path, s32x_sound &sound, const std::array<uint8_t, 32> &program) {
  uint8_t *data = nullptr;
  uint32_t size = 0;
  if (const char *why = s32x_state_save(&sound, program.data(), 0, 0, nullptr, &data, &size)) {
    std::cerr << "32x: the state was not saved: " << why << '\n';
    return false;
  }
  std::ofstream out(path, std::ios::binary);
  out.write(reinterpret_cast<const char *>(data), size);
  std::free(data);
  return static_cast<bool>(out.flush());
}

int usage() {
  std::cerr << "usage: program CARTRIDGE --instruction-budget N [--frames N] [--pads FILE] [--picture FILE.ppm]\n"
               "       [--picture-every N] [--sound FILE.wav] [--save FILE]\n"
               "       [--save-state FRAME:FILE] [--load-state FILE]\n"
               "The budget counts instructions of the 68000; 0 is none, for playing.\n"
               "After a loaded state frames are counted, and pads read, from where it was made.\n";
  return 2;
}
} // namespace

int main(int argc, char **argv) {
  if (argc < 2 || argc % 2)
    return usage();
  uint64_t budget = 0, frames = 0, every = 0, state_at = 0;
  bool bounded = false;
  std::string picture, wave, save, state_out, state_in;
  std::map<uint64_t, uint16_t> script;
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
    else if (key == "--load-state")
      state_in = value;
    else if (const size_t colon = value.find(':'); key == "--save-state" && colon != value.npos) {
      const auto r = std::from_chars(value.data(), value.data() + colon, state_at);
      if (r.ec != std::errc{} || r.ptr != value.data() + colon || !state_at || colon + 1 == value.size())
        return usage();
      state_out = value.substr(colon + 1);
    } else if (key == "--pads" && pads(std::string(value), script))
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
  const std::array<uint8_t, 32> program = program_identity();
  uint64_t frame = 0;
  if (!state_in.empty()) {
    const std::vector<uint8_t> bytes = read(state_in);
    if (const char *why = s32x_state_load(console.sound.get(), program.data(), bytes.data(), bytes.size(), 1)) {
      std::cerr << "32x: the state was refused: " << why << '\n';
      return 2;
    }
    frame = m.frames;
    if (const auto after = script.lower_bound(frame); after != script.begin()) // what is held since before
      genesis_runtime_set_pad1(m.genesis, std::prev(after)->second);
  }
#ifdef S32X_DISPLAY
  Display display;
  if (!display.start(s32x_compiled.sha256)) {
    std::cerr << SDL_GetError() << '\n';
    return 1;
  }
  States states;
  states.start(*console.sound, program, display, save, !script.empty());
#endif
  std::vector<int16_t> heard, samples(2 * S32X_AUDIO_RING);
  bool left = false;
  for (; !left && (!frames || frame < frames); ++frame) {
#ifdef S32X_DISPLAY
    if (!console.plugged && script.empty()) // a replay is played with the pads it was made for
      display.plug(m);
#endif
    if (const auto at = script.find(frame); at != script.end())
      genesis_runtime_set_pad1(m.genesis, at->second);
    const s32x_end end = s32x_run_frame(&m);
    const unsigned count = s32x_sound_read(console.sound.get(), samples.data(), S32X_AUDIO_RING);
    if (!wave.empty())
      heard.insert(heard.end(), samples.begin(), samples.begin() + 2 * count);
    if (end)
      break;
    if (!state_out.empty() && m.frames == state_at && !write_state(state_out, *console.sound, program))
      return 1;
#ifdef S32X_DISPLAY
    display.sound(samples.data(), count);
    states.frame(); // before the pause menu, which may load one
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
