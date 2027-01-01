// The program around generated Dreamcast code. With DREAMCAST_DISPLAY it is played in a window, until that is closed if the budget is 0.
//   PROGRAM DISC.chd --instruction-budget N [--fields N] [--pad FIELD:BUTTONS]... [--picture FIELD:FILE.ppm]... [--sound FILE.wav] [--memory FILE] [--profile FIELD] [--measure FIELD]
// --measure gives the processor time of the fields from that one on. A picture is drawn only if it is looked at: for --picture, or by the program. --profile lists where the processor was most from that field on. --memory writes main and sound memory as it is at the end. BUTTONS: letters of A B X Y S(tart) U D L R, or - for none; held until the next --pad.

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <optional>

#include "disc.hpp"
#include "machine.h"
#ifdef DREAMCAST_DISPLAY
#include "display.hpp"
#endif

namespace {

int fail(const std::string &text) {
  std::fprintf(stderr, "%s\n", text.c_str());
  return 1;
}

std::uint32_t buttons(std::string_view text) {
  std::uint32_t b = 0;
  for (const char c : text) {
    switch (c) {
      case 'A': b |= DC_A; break;
      case 'B': b |= DC_B; break;
      case 'X': b |= DC_X; break;
      case 'Y': b |= DC_Y; break;
      case 'S': b |= DC_START; break;
      case 'U': b |= DC_UP; break;
      case 'D': b |= DC_DOWN; break;
      case 'L': b |= DC_LEFT; break;
      case 'R': b |= DC_RIGHT; break;
      default: break;
    }
  }
  return b;
}

void save_picture(const std::string &path) {
  static std::uint32_t pixels[1280 * 1024];
  unsigned w = 0, h = 0;
  if (!dc_picture(pixels, sizeof pixels / 4, &w, &h)) {
    std::printf("%s: the display is off\n", path.c_str());
    return;
  }
  std::ofstream out(path, std::ios::binary);
  out << "P6\n" << w << " " << h << "\n255\n";
  for (std::size_t k = 0; k < std::size_t{w} * h; ++k) out.put(static_cast<char>(pixels[k] >> 16)).put(static_cast<char>(pixels[k] >> 8)).put(static_cast<char>(pixels[k]));
}

// What the run sounded like.
class Wave {
 public:
  explicit Wave(const std::string &path) : file_(path, std::ios::binary) { header(); }
  void take() {
    for (unsigned k = 0; k < dc_audio_count; ++k)
      for (const std::int16_t s : dc_audio[k]) number(static_cast<std::uint16_t>(s), 2);
    frames_ += dc_audio_count;
  }
  bool finish() {
    file_.seekp(0);
    header();
    return static_cast<bool>(file_.flush());
  }

 private:
  void number(std::uint32_t v, unsigned bytes) { while (bytes--) file_.put(static_cast<char>(v)), v >>= 8U; }
  void header() {
    file_ << "RIFF", number(36 + 4 * frames_, 4), file_ << "WAVEfmt ", number(16, 4), number(1, 2), number(2, 2), number(DC_SAMPLE_RATE, 4), number(4 * DC_SAMPLE_RATE, 4), number(4, 2), number(16, 2);
    file_ << "data", number(4 * frames_, 4);
  }
  std::ofstream file_;
  std::uint32_t frames_ = 0;
};

}  // namespace

int main(int argc, char **argv) {
  if (argc < 2 || argc % 2 != 0) return fail("usage: PROGRAM DISC.chd --instruction-budget N [--fields N] [--pad FIELD:BUTTONS]... [--picture FIELD:FILE.ppm]...");
  std::uint64_t budget = 0, fields = ~std::uint64_t{0}, profile_from = ~std::uint64_t{0}, measure_from = ~std::uint64_t{0};
  std::vector<double> times;
  std::vector<std::uint32_t> profile;
  std::string memory, sound;
  std::map<std::uint64_t, std::uint32_t> pad;
  std::multimap<std::uint64_t, std::string> pictures;
  for (int i = 2; i + 1 < argc; i += 2) {
    const std::string option = argv[i], value = argv[i + 1];
    const std::uint64_t n = std::strtoull(value.c_str(), nullptr, 10);
    const std::string rest = value.find(':') == std::string::npos ? "" : value.substr(value.find(':') + 1);
    if (option == "--instruction-budget") budget = n;
    else if (option == "--fields") fields = n;
    else if (option == "--pad") pad[n] = buttons(rest);
    else if (option == "--picture") pictures.emplace(n, rest);
    else if (option == "--profile") profile_from = n;
    else if (option == "--measure") measure_from = n;
    else if (option == "--memory") memory = value;
    else if (option == "--sound") sound = value;
    else return fail("an unknown option: " + option);
  }
#ifdef DREAMCAST_DISPLAY
  if (!budget) budget = ~std::uint64_t{0};
#else
  if (!budget) return fail("--instruction-budget is needed");  // without a window nobody could end it
#endif

  static segarecomp::dreamcast::Disc disc(argv[1]);
  if (!disc.error.empty()) return fail(disc.error);
  const auto boot = disc.boot();
  if (!boot.error.empty()) return fail(boot.error);
  if (segarecomp::sha256_hex(boot.program) != sh4_image.sha256) return fail("this program was made from another disc");

  std::vector<std::uint8_t> driver;
  if (arm7_image.size) {
    auto file = disc.file(arm7_image.path);
    if (!file || segarecomp::sha256_hex(*file) != arm7_image.sha256 || arm7_image.offset > file->size() || arm7_image.size > file->size() - arm7_image.offset) return fail("the sound driver is not the one this program was made with");
    driver.assign(file->begin() + arm7_image.offset, file->begin() + arm7_image.offset + arm7_image.size);
  }

  dc_disc calls{};
  calls.read = [](void *, std::uint32_t frame, std::uint32_t count, std::uint8_t *out) { return frame >= 150 && disc.read(frame - 150, count, out) ? 1 : 0; };
  for (unsigned area = 0; area < 2; ++area) {
    std::uint32_t *toc = calls.toc[area];
    std::fill_n(toc, 102, 0xffffffffU);
    const std::size_t from = area ? 2 : 0, to = area ? disc.tracks.size() : 2;
    for (std::size_t k = from; k < to; ++k) toc[disc.tracks[k].number - 1] = (disc.tracks[k].data ? 0x41000000U : 0x01000000U) | (disc.tracks[k].start + 150);
    toc[99] = (disc.tracks[from].data ? 0x41000000U : 0x01000000U) | disc.tracks[from].number << 16U;
    toc[100] = (disc.tracks[to - 1].data ? 0x41000000U : 0x01000000U) | disc.tracks[to - 1].number << 16U;
    toc[101] = (disc.tracks[to - 1].data ? 0x41000000U : 0x01000000U) | (disc.tracks[to - 1].end + 150);
  }
  const auto power = [&] { return dc_start(boot.program.data(), boot.program.size(), boot.header.data(), driver.data(), &calls) != 0; };
  if (!power()) return fail("the program does not fit its image");
#ifdef DREAMCAST_DISPLAY
  static std::optional<Display> display;
  display.emplace();
  if (!display->start(sh4_image.sha256)) return fail(std::string("no window: ") + SDL_GetError());
  dc_between = [] { display->tick(); };
  std::uint64_t begun = dc_statistics.cycles;
#endif

  std::optional<Wave> wave;
  if (!sound.empty()) wave.emplace(sound);
  dc_stop stop{};
  for (std::uint64_t field = 0; field < fields && dc_statistics.cycles < budget; ++field) {
    if (const auto p = pad.find(field); p != pad.end()) dc_pads[0].buttons = static_cast<std::uint16_t>(p->second);
    if (field == profile_from) profile.resize(SH4_RAM_BYTES / 2), dc_profile = profile.data();
#ifdef DREAMCAST_DISPLAY
    if (!display->poll(!pad.empty())) break;  // a script is played without the player's own pad
    if (display->reset()) {
      if (!power()) return fail("the program does not fit its image");
      display->restarted();
      begun = 0;
    }
#endif
    const double before = dc_statistics.cpu_seconds;
    dc_audio_count = 0;
    stop = dc_run_field();
    if (wave) wave->take();
    if (field >= measure_from) times.push_back((dc_statistics.cpu_seconds - before) * 1000);
#ifdef DREAMCAST_DISPLAY
    if (stop.why == SH4_OK) {
      display->sound(dc_audio, dc_audio_count);
      if (!display->present()) return fail(std::string("the picture cannot be shown: ") + SDL_GetError());
      display->pace(dc_statistics.cycles - begun);
      begun = dc_statistics.cycles;
    }
#endif
    for (auto [at, end] = pictures.equal_range(field); at != end; ++at) save_picture(at->second);
    if (stop.why != SH4_OK) break;
  }
  if (wave && !wave->finish()) return fail("the sound cannot be written");
  if (!memory.empty()) {
    std::ofstream file(memory, std::ios::binary);
    file.write(reinterpret_cast<const char *>(sh4_ram), sizeof sh4_ram).write(reinterpret_cast<const char *>(dc_sound_ram), sizeof dc_sound_ram);
  }
  const dc_counts &n = dc_statistics;
  std::printf("fields %u, cycles %llu, dispatches %llu, renders %u, polygons %u, textures %u, cpu %.3f s, render %.3f s\n", n.fields, static_cast<unsigned long long>(n.cycles),
              static_cast<unsigned long long>(n.dispatches), n.renders, n.polygons, n.textures, n.cpu_seconds, n.render_seconds);
  if (!times.empty()) {
    std::sort(times.begin(), times.end());
    std::printf("processor ms a field: median %.2f, 99%% %.2f, most %.2f\n", times[times.size() / 2], times[times.size() * 99 / 100], times.back());
  }
  std::multimap<std::uint32_t, std::size_t, std::greater<>> busiest;
  for (std::size_t k = 0; k < profile.size(); ++k) if (profile[k]) busiest.emplace(profile[k], k);
  unsigned shown = 0;
  for (const auto &[count, k] : busiest) if (shown++ < 40) std::printf("%u x 0x8c%06zx\n", count, 2 * k);
#ifdef DREAMCAST_DISPLAY
  if (stop.why == SH4_OK) display.reset();
#endif
  if (stop.why == SH4_OK) return 0;
  static constexpr const char *kNames[] = {"ok", "missing code", "illegal instruction", "bus error", "changed code", "unsupported device use", "deadline"};
#ifdef DREAMCAST_DISPLAY
  display->stopped(kNames[stop.why]);
  display.reset();
#endif
  if (stop.sound) {
    std::printf("stop: sound processor: %s 0x%08x at 0x%08x\n", kNames[stop.why], stop.detail, stop.pc);
    return stop.why == SH4_MISSING ? 3 : 4;
  }
  std::printf("stop: %s 0x%08x at 0x%08x, called from 0x%08x\ntrail:", kNames[stop.why], stop.detail, stop.pc, stop.pr);
  for (const std::uint32_t pc : stop.trail) std::printf(" %08x", pc);
  std::printf("\n");
  if (const std::uint32_t at = stop.detail & 0xfffffcU; stop.why == SH4_MISSING && (at < (sh4_image.base & 0xffffffU) || at >= (sh4_image.base & 0xffffffU) + sh4_image.size)) {
    // Perhaps a piece of the program that it copied there: the longest equal one.
    std::size_t best = 0, from = 0;
    for (std::size_t k = 0; k + 4 <= boot.program.size(); k += 4) {
      std::size_t n = 0;
      while (k + n < boot.program.size() && at + n < sizeof sh4_ram && n < 0x10000 && sh4_ram[at + n] == boot.program[k + n]) ++n;
      if (n > best) best = n, from = k;
    }
    if (best >= 16) std::printf("copy 0x%08x 0x%08x 0x%zx\n", 0x8c000000U | at, static_cast<unsigned>(sh4_image.base + from), best & ~std::size_t{3});
  }
  return stop.why == SH4_MISSING ? 3 : 4;
}
