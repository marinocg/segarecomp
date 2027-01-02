#include "backup.hpp"
#include "discs.hpp"
#include "found_file.hpp"
#include "segarecomp/sha256.hpp"
#ifdef SATURN_MOD
#include "mod/mods.hpp"
#endif
#include <array>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <vector>
#ifdef SATURN_DISPLAY
#include <SDL3/SDL_main.h>
#endif
extern "C" {
#include "derive.h"
#include "headless.h"
#include "internal.h"
#include "sound.h"
#include "state.h"
#include "synth.h"
extern const unsigned sat_stage_entries[];
extern const char sat_firmware_digest[], sat_disc_digest[];
extern const unsigned sat_dynamic_count;
extern const uint32_t sat_dynamic_ids[], sat_dynamic_sizes[], sat_dynamic_track[];
extern const uint8_t *const sat_dynamic_data[];
extern const unsigned sat_profile[6]; // the map's region, va2_low_mirror, defer_slot_irq,
                                      // analog_pad, side, ram_cartridge
extern const unsigned sat_room[4];    // the layer that shows the room, and where the title has
                                      // its position, left and right ends (ADR 0434)
extern const unsigned sat_wide_edges; // comparisons that `sh2_side` moves
extern const unsigned sat_derivation_count;
extern const uint32_t sat_derivation_words[];
extern const uint8_t sat_derivation_bytes[];
extern const char *const sat_derivation_digests[];
}

// The headless runner's schedule (one pad 1 mask in hex or `none` a field),
// with `MASK*N` repeating a token. The last entry holds after the schedule.
static bool read_inputs(const std::string &path, std::vector<int> &schedule) {
  std::ifstream input(path);
  std::string token;
  while (input >> token) {
    unsigned count = 1;
    if (auto star = token.find('*'); star != std::string::npos) {
      std::string_view n(token.data() + star + 1, token.size() - star - 1);
      auto parsed = std::from_chars(n.data(), n.data() + n.size(), count);
      if (parsed.ec != std::errc{} || parsed.ptr != n.data() + n.size() || !count)
        return false;
      token.resize(star);
    }
    int bits = -1;
    if (token != "none") {
      unsigned value = 0;
      const char *limit = token.data() + token.size();
      auto parsed = std::from_chars(token.data(), limit, value, 16);
      if (token.empty() || parsed.ec != std::errc{} || parsed.ptr != limit || (value & ~0xfff8u))
        return false;
      bits = static_cast<int>(value);
    }
    if (count > (1u << 22) - schedule.size())
      return false;
    schedule.insert(schedule.end(), count, bits);
  }
  return input.eof() && !input.bad() && !schedule.empty();
}

// A local screenshot of the completed field as binary PPM (private output).
static bool write_shot(const std::string &prefix, const sat_video &v, unsigned number) {
  char name[32];
  snprintf(name, sizeof name, "-%06u.ppm", number);
  std::ofstream out(prefix + name, std::ios::binary);
  const unsigned w = v.width ? v.width : unsigned{SAT_WIDTH},
                 h = v.output_height ? v.output_height : unsigned{SAT_HEIGHT};
  out << "P6\n" << w << ' ' << h << "\n255\n";
  for (unsigned y = 0; y < h; ++y)
    for (unsigned x = 0; x < w; ++x) {
      unsigned c = v.frame[y][x];
      const char rgb[3] = {static_cast<char>(c & 255), static_cast<char>(c >> 8 & 255),
                           static_cast<char>(c >> 16 & 255)};
      out.write(rgb, 3);
    }
  return static_cast<bool>(out);
}

// A 44.1 kHz stereo WAV file of what the voices played.
static bool write_wave(const std::string &path, const std::vector<int16_t> &samples) {
  std::ofstream out(path, std::ios::binary);
  const auto put = [&](uint32_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i)
      out.put(static_cast<char>(value >> (8 * i)));
  };
  const auto size = static_cast<uint32_t>(samples.size() * 2);
  out << "RIFF";
  put(36 + size, 4);
  out << "WAVEfmt ";
  for (const auto &[value, bytes] :
       {std::pair{16u, 4u}, {1u, 2u}, {2u, 2u}, {44100u, 4u}, {176400u, 4u}, {4u, 2u}, {16u, 2u}})
    put(value, bytes);
  out << "data";
  put(size, 4);
  for (int16_t sample : samples)
    put(static_cast<uint16_t>(sample), 2);
  return static_cast<bool>(out);
}

#include "keep.hpp"
#ifdef SATURN_DISPLAY
extern "C" {
#include "video.h"
}
#include "display.hpp"
#include "states.hpp"
#endif

// Code without a translation, in memory where a program could be (ADR 0424).
static bool keep_found(const sat_machine &m, sh2_stop status, const std::string &folder) {
  using namespace segarecomp::saturn;
  if (status != SH2_MISSING && status != SH2_MISSING_SLOT && status != SH2_CHANGED)
    return false;
  if (std::string_view(m.unit) == "sound")
    return write_found(folder, true, m.audio.pc & ~1u, 0, m.sound_ram);
  bool kept = false;
  for (const auto &chip : m.chip) {
    const uint32_t pc = chip.cpu.pc & 0x1ffffffeu;
    if (chip.held)
      continue; // which of the two stopped does not matter: the build knows the other's code
    if (pc - SAT_HIGH < SAT_HIGH_WINDOW)
      kept |= write_found(folder, false, SAT_HIGH + (pc & (SAT_SIZE - 1)), SAT_HIGH, m.high);
    else if (pc - SAT_LOW < 2 * SAT_SIZE)
      kept |= write_found(folder, false, SAT_LOW + (pc & (SAT_SIZE - 1)), SAT_LOW, m.low);
  }
  return kept;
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
  if (argc == 2 && std::string_view(argv[1]) == "--describe") {
    // What this program was built from, for whoever launches it (one line of JSON).
#ifdef SATURN_DISPLAY
    const char *viewer = "true";
#else
    const char *viewer = "false";
#endif
    std::cout << "{\"describe\":1,\"platform\":\"saturn\",\"runtime_abi\":1,\"viewer\":" << viewer
              << ",\"disc\":\"" << sat_disc_digest << "\",\"firmware\":\"" << sat_firmware_digest
              << "\",\"derivations\":" << sat_derivation_count << "}\n";
    return 0;
  }
  bool clock_set = false, va2 = false, defer_irq = false, reference = false, lockstep = false;
  unsigned region = 0, fields = 0, disc = 0;
  std::string_view derive;
  std::string inputs, shots, backup, wave, state_in, state_out, found;
  unsigned state_at = 0;
  unsigned shot_every = 60;
  while (argc > 2) {
    std::string_view flag = argv[argc - 1];
    if (flag == "--clock-set" && !clock_set)
      clock_set = true;
    else if (flag == "--va2-low-mirror" && !va2)
      va2 = true;
    else if (flag == "--reference" && !reference)
      reference = true;
    else if (flag == "--lockstep" && !lockstep)
      lockstep = true;
    else if (flag == "--defer-slot-irq" && !defer_irq)
      defer_irq = true;
    else if (flag.starts_with("--derive=") && derive.empty() && flag.size() > 9)
      derive = flag.substr(9);
    else if (flag.starts_with("--inputs=") && inputs.empty() && flag.size() > 9)
      inputs = flag.substr(9);
    else if (flag.starts_with("--shots=") && shots.empty() && flag.size() > 8)
      shots = flag.substr(8);
    else if (flag.starts_with("--wave=") && wave.empty() && flag.size() > 7)
      wave = flag.substr(7);
    else if (flag.starts_with("--backup=") && backup.empty() && flag.size() > 9)
      backup = flag.substr(9);
    else if (flag.starts_with("--found=") && found.empty() && flag.size() > 8)
      found = flag.substr(8);
    else if (flag.starts_with("--load-state=") && state_in.empty() && flag.size() > 13)
      state_in = flag.substr(13);
    else if (flag.starts_with("--save-state=") && state_out.empty() && flag.size() > 13) {
      // N:FILE, at the start of field N
      flag.remove_prefix(13);
      const auto *end = flag.data() + flag.size();
      auto parsed = std::from_chars(flag.data(), end, state_at);
      if (parsed.ec != std::errc{} || parsed.ptr == end || *parsed.ptr != ':' ||
          parsed.ptr + 1 == end)
        return 2;
      state_out = std::string(parsed.ptr + 1, end);
    } else if (flag.starts_with("--shot-every=")) {
      flag.remove_prefix(13);
      const auto *end = flag.data() + flag.size();
      auto parsed = std::from_chars(flag.data(), end, shot_every);
      if (parsed.ec != std::errc{} || parsed.ptr != end || !shot_every)
        return 2;
    } else if (flag.starts_with("--fields=") && !fields) {
      flag.remove_prefix(9);
      const auto *end = flag.data() + flag.size();
      auto parsed = std::from_chars(flag.data(), end, fields);
      if (parsed.ec != std::errc{} || parsed.ptr != end || !fields)
        return 2;
    } else if (flag.starts_with("--disc=") && !disc) {
      // which disc of the game is in the drive at the start
      flag.remove_prefix(7);
      const auto *end = flag.data() + flag.size();
      auto parsed = std::from_chars(flag.data(), end, disc);
      if (parsed.ec != std::errc{} || parsed.ptr != end || !disc)
        return 2;
    } else if (flag.starts_with("--region=") && !region) {
      flag.remove_prefix(9);
      const auto *end = flag.data() + flag.size();
      auto parsed = std::from_chars(flag.data(), end, region);
      if (parsed.ec != std::errc{} || parsed.ptr != end || !region || region > 15)
        return 2;
    } else
      break;
    --argc;
  }
  std::vector<int> schedule;
  if (!inputs.empty() && !read_inputs(inputs, schedule))
    return 2;
  static Discs discs;
  const auto &sectors = discs.bytes();
  std::filesystem::path track;
  if (sat_disc_digest[0]) {
    if (argc < 3)
      return 2;
    track = argv[--argc];
    discs.open(track);
    if (!discs.read(1)) {
      std::cerr << "saturn-reset: disc 1 is missing or another one\n";
      return 2;
    }
  }
  if (disc > std::max(1u, discs.count()))
    return 2;
#ifdef SATURN_DISPLAY
  uint64_t budget = UINT64_MAX; // played until the window is closed
#else
  uint64_t budget = 20000000;
#endif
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
  // Another disc takes the first one's place in memory: its code is kept apart.
  static std::vector<uint8_t> code;
  if (discs.count() > 1)
    for (unsigned pass = 0; pass < 2; ++pass) {
      size_t size = 0;
      for (unsigned i = 0; i < sat_dynamic_count; ++i) {
        const size_t at = sat_dynamic_track[i], length = sat_dynamic_sizes[i];
        if (sat_dynamic_data[i])
          continue;
        if (at > sectors.size() || length > sectors.size() - at)
          return 2;
        if (pass)
          std::copy_n(sectors.begin() + static_cast<std::ptrdiff_t>(at), length,
                      code.begin() + static_cast<std::ptrdiff_t>(size));
        size += length;
      }
      code.resize(size);
    }
  size_t taken = 0;
  for (unsigned i = 0; i < sat_dynamic_count; ++i) {
    // A disc file's bytes are read from the verified disc; the program carries only its code.
    const uint8_t *data = sat_dynamic_data[i];
    if (!data) {
      if (sat_dynamic_track[i] > sectors.size() ||
          sat_dynamic_sizes[i] > sectors.size() - sat_dynamic_track[i])
        return 2;
      data = sectors.data() + sat_dynamic_track[i];
      if (!code.empty())
        data = code.data() + taken, taken += sat_dynamic_sizes[i];
    }
    dynamic.push_back({sat_dynamic_ids[i], sat_dynamic_sizes[i], data});
  }
  // Isolated derivations of a recompilation map (ADR 0386): every output in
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
      int result = sat_derive(rom.data(), dynamic.data(), sat_dynamic_count, words, bytes,
                              output.data(), why, sizeof why);
      if (!result && segarecomp::sha256_hex(output) != sat_derivation_digests[i]) {
        result = 1;
        snprintf(why, sizeof why, "output differs from the map");
      }
      if (result) {
        std::fill(output.begin(), output.end(), 0);
        std::cerr << "saturn-reset: derivation " << i << " refused: " << why << "\n";
        failed = 1;
      }
      out.write(reinterpret_cast<const char *>(output.data()),
                static_cast<std::streamsize>(output.size()));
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
  board.va2_low_mirror = va2 || sat_profile[1];
  board.defer_slot_irq = defer_irq || sat_profile[2];
  static std::vector<uint8_t> expansion(sat_profile[5] ? SAT_EXPANSION_SIZE : 0);
  board.expansion = expansion.empty() ? nullptr : expansion.data();
  board.fast = !reference;
  board.lead = reference || lockstep ? 0 : SAT_LEAD;
  board.field_yield = 1;
  board.intback_ticks = SAT_HZ / 4000; // about a quarter of a millisecond
  board.smpc.time_set = clock_set;
  board.smpc.region = static_cast<uint8_t>(region ? region : sat_profile[0]);
  static sat_cd cd;
  if (disc > 1 && !discs.read(disc)) {
    std::cerr << "saturn-reset: disc " << disc << " is missing or another one\n";
    return 2;
  }
  if (!discs.put(cd)) {
    std::cerr << "saturn-reset: the audio tracks beside the data track are damaged\n";
    return 2;
  }
  board.cd = &cd;
  board.rom = rom.data();
  board.firmware_image = 1;
  board.stage_entries = sat_stage_entries;
  // Position-independent images bound by live bytes (ADR 0385).
  board.dynamic = dynamic.data();
  board.dynamic_count = sat_dynamic_count;
  sat_video_init(&video, 0);
  video.reference = reference;
  board.video = &video;
  board.chip[0].cpu.bus = observe;
  board.chip[0].cpu.reset = SH2_POWER_ON;
  // A new backup file starts formatted (ADR 0384); without one the cold
  // machine keeps unformatted backup RAM.
  if (!backup.empty() && !load_backup(backup, board, true))
    return 2;
  // Inputs and screenshots act between slices, at the first boundary of each
  // field: the run yields there, so it is the same in either scheduler.
  static sat_synth synth;
  sat_synth_init(&synth);
#ifndef SATURN_DISPLAY
  if (!wave.empty())
#endif
    board.synth = &synth;
  if (board.synth) {
    cd.audio_context = &synth;
    cd.audio = [](void *to, unsigned, const uint8_t *frame) {
      sat_synth_cd(static_cast<sat_synth *>(to), frame);
    };
  }
  std::vector<int16_t> heard;
  // What tells this program from another: a state names images by their number in it.
  std::array<uint8_t, 32> program{};
  {
    std::string text = std::string(sat_disc_digest) + sat_firmware_digest;
    for (unsigned i = 0; i < sat_dynamic_count; ++i)
      text += '/' + std::to_string(sat_dynamic_ids[i]) + ',' +
              std::to_string(sat_dynamic_sizes[i]) + ',' + std::to_string(sat_dynamic_track[i]);
#ifdef SATURN_MOD
    text += std::string("/mod ") + sat_mod_identity;
#endif
    for (const char *const *one = sat_more_discs; *one; ++one)
      text += std::string("/disc ") + *one;
    const std::string hex = segarecomp::sha256_hex(std::vector<uint8_t>(text.begin(), text.end()));
    for (unsigned i = 0; i < 32; ++i)
      std::from_chars(hex.data() + 2 * i, hex.data() + 2 * i + 2, program[i], 16);
  }
  // A reset is the console switched off and on: the machine as it is now, with its backup RAM and
  // settings kept.
  uint8_t *cold = nullptr;
  uint32_t cold_size = 0;
#ifdef SATURN_DISPLAY
  const bool again = true;
#else
  const bool again = discs.count() > 1;
#endif
  const char *cannot =
      again ? sat_state_save(&board, program.data(), 0, 0, nullptr, &cold, &cold_size) : nullptr;
  if (cannot) {
    std::cerr << "saturn-reset: " << cannot << "\n";
    return 1;
  }
  [[maybe_unused]] const auto restart = [&] {
    std::vector<uint8_t> kept(std::begin(board.backup), std::end(board.backup));
    const auto smpc = board.smpc;
    const char *why = sat_state_load(&board, program.data(), cold, cold_size, 1);
    std::copy(kept.begin(), kept.end(), board.backup);
    std::copy(std::begin(smpc.settings), std::end(smpc.settings), board.smpc.settings);
#ifdef SATURN_MOD
    sat_mod_reset();
#endif
    return why;
  };
#ifdef SATURN_MOD
  Mods mods;
  if (!mods.start(board, track))
    return 2;
  sat_mod_discs(discs.number(), discs.count());
#ifndef SATURN_DISPLAY
  Recorder recorder; // a list the mod may read
  recorder.wanted = sat_mod_draws();
  recorder.attach(video);
#endif
#endif
  if (!state_in.empty()) {
    std::ifstream in(state_in, std::ios::binary);
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(in), {}};
    if (const char *why = load_state(board, discs, program, bytes.data(), bytes.size(), true)) {
      std::cerr << "saturn-reset: the state was refused: " << why << "\n";
      return 2;
    }
  }
#ifdef SATURN_DISPLAY
  uint64_t begun = board.now;
  Display display;
  Painter painter;
  video.defer = 1;
  if (!display.start(sat_disc_digest)) {
    std::cerr << SDL_GetError() << '\n';
    return 1;
  }
  display.allow_analog(sat_profile[3] != 0);
  display.recorder.attach(video);
  display.allow_wide(sat_wide_edges != 0, static_cast<int>(sat_profile[4]));
#ifdef SATURN_MOD
  display.use(mods.own());
#endif
#endif
#ifdef SATURN_DISPLAY
  States states;
  states.start(board, discs, program, painter, display, backup, !schedule.empty());
#endif
  sh2_stop status = SH2_BUDGET;
  unsigned field = ~0u;
  unsigned earlier = 0; // the fields played before the disc was last changed
  while (budget) {
    if (video.frames != field) {
      field = video.frames;
      if (fields && earlier + field >= fields)
        break;
#ifdef SATURN_DISPLAY
      const bool shown = display.present(painter.last(), &painter);
      int room[4] = {static_cast<int>(sat_room[0])};
      for (int k = 1; sat_room[0] && k < 4; ++k) {
        const uint8_t *at =
            (sat_room[k] >> 24 == 6 ? board.high : board.low) + sat_room[k] % SAT_SIZE;
        room[k] = at[0] << 8 | at[1];
      }
      painter.next(video, &display.recorder, room);
      display.sound(synth.out, synth.count);
      states.field();
      const uint64_t here = board.now;
      if (!shown || !display.poll(board, !schedule.empty()))
        break;
      if (display.reset()) {
        restart();
        display.jumped();
      }
      if (board.now != here) { // restored or reset: another field starts here
        field = video.frames;
        begun = board.now;
#ifdef SATURN_MOD
        mods.jumped();
#endif
        continue;
      }
      display.pace(board.now - begun);
      begun = board.now;
#endif
      if (!state_out.empty() && earlier + field == state_at) {
        uint8_t *data = nullptr;
        uint32_t size = 0;
        const char *why = save_state(board, discs, program, 0, 0, nullptr, &data, &size);
        if (!why && !std::ofstream(state_out, std::ios::binary)
                         .write(reinterpret_cast<const char *>(data), size))
          why = "the file cannot be written";
        std::free(data);
        if (why) {
          std::cerr << "saturn-reset: no state: " << why << "\n";
          return 2;
        }
      }
      if (!wave.empty())
        heard.insert(heard.end(), synth.out[0], synth.out[0] + 2 * synth.count);
      synth.count = 0;
      if (!schedule.empty()) {
        int bits = schedule[std::min<size_t>(size_t{earlier} + field, schedule.size() - 1)];
        sat_pad(&board, 0, bits >= 0, static_cast<uint16_t>(bits < 0 ? 0 : bits));
      }
#ifdef SATURN_MOD
#ifdef SATURN_DISPLAY
      painter.drawing = mods.boundary(field, painter.drawing);
#else
      mods.boundary(field, recorder.wanted ? recorder.shown(video) : nullptr);
#endif
      // The mod changes the disc: the console is switched off and on with the other one in it.
      if (const unsigned next = sat_mod_next_disc()) {
        const char *why = "the disc is missing or another one";
        if (!discs.read(next) || !discs.put(cd) || (why = restart())) {
          std::cerr << "saturn-reset: disc " << next << " cannot be put in: " << why << "\n";
          return 2;
        }
        std::cerr << "saturn-reset: disc " << next << " is in the drive\n";
        sat_mod_discs(discs.number(), discs.count());
        mods.jumped();
        earlier += field;
        field = video.frames;
#ifdef SATURN_DISPLAY
        display.jumped();
        begun = board.now;
#endif
        continue;
      }
#endif
      if (!shots.empty() && field && (earlier + field) % shot_every == 0 &&
          !write_shot(shots, video, earlier + field))
        return 2;
    }
    uint64_t slice = std::min<uint64_t>(budget, 4096);
    budget -= slice;
    status = sat_run(&board, slice);
#ifdef SATURN_DISPLAY
    display.tick();
#endif
    if (status != SH2_BUDGET)
      break;
  }
  if (!shots.empty() && !write_shot(shots, video, earlier + video.frames))
    return 2;
  if (!backup.empty() && !save_backup(backup, board))
    return 2;
  if (!wave.empty() && !write_wave(wave, heard))
    return 2;
  // A stop belongs to one processor or device; the SH-2 PCs alone do not say which.
  if (!found.empty() && keep_found(board, status, found))
    std::cerr << "saturn-reset: unknown code was kept for the next build\n";
  if (status != SH2_BUDGET)
    std::cerr << "saturn-reset: stopped by " << board.unit << " sound_pc=" << board.audio.pc
              << " dsp_pc=" << board.dsp.pc << "\n";
#ifdef SATURN_DISPLAY
  if (status != SH2_BUDGET)
    display.stopped(board.unit);
#endif
  std::free(cold);
#ifdef SATURN_MOD
  mods.end();
#endif
  std::cout << "stop=" << status << " tick=" << board.now;
  for (const auto &chip : board.chip)
    std::cout << " chip=" << chip.id << " held=" << chip.held << " pc=" << chip.cpu.pc
              << " sp=" << chip.cpu.r[15] << " vbr=" << chip.cpu.vbr;
  std::cout << " command=" << (cd.cr[0] >> 8) << " index=" << cd.index;
  std::cout << " fields=" << video.frames << " low=" << segarecomp::sha256_hex(board.low)
            << " high=" << segarecomp::sha256_hex(board.high)
            << " sound=" << segarecomp::sha256_hex(board.sound_ram)
            << " vram=" << segarecomp::sha256_hex(video.v1) << segarecomp::sha256_hex(video.v2)
            << '\n';
  return status == SH2_BUDGET ? 0 : 1;
}
