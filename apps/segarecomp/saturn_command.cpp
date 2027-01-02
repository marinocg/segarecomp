// ADR 0389: `segarecomp saturn build` - the self-service Saturn build. The disc (CHD, CUE/BIN or ISO) is reduced to its data track, the map (ADR 0384-0387)
// says which code to generate from it, and two passes produce the program: the first runs the map's isolated derivations, the second uses their outputs.
// With a map the title is never run by the build and no memory capture is an input. Without one (ADR 0424) the build runs it for a bounded time, to
// meet the programs it unpacks in memory.
#include "saturn_command.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "automap.hpp"
#include "dsp.hpp"
#include "firmware.hpp"
#include "process_run.hpp"
#include "saturn_mod.hpp"
#include "sdl3_link.hpp"
#include "segarecomp/mod_disc.hpp"
#include "segarecomp/recomp_map.hpp"
#include "segarecomp/saturn_disc.hpp"
#include "segarecomp/sha256.hpp"
#include "sound_aot.hpp"

namespace fs = std::filesystem;
using segarecomp_cli::kProcessTimedOut;
using segarecomp_cli::run_process;

namespace {

constexpr unsigned kExploreFields = 2400;   // forty seconds of the console: logos, titles and the first demonstration
constexpr const char *kCacheVersion = "segarecomp.saturn_build.objects.v1";
constexpr const char *kViewerFoundation[] = {"sv_settings.c", "sv_layout.c", "sv_menu.c", "sv_rewind.c", "sv_state_store.c", "sv_state_service.c", "sv_input_state.c", "sv_input_diag.c", "sv_font.c", "sv_font_data.c", "sv_ui.c", "sv_host.c", "sv_pages.c", "sv_draw.c", "sv_canvas.c", "sv_canvas_view.c"};
static_assert(segarecomp::kSaturnMaxTrackBytes == std::uint64_t{SAT_MAX_SECTORS} * 2048U);

struct Failure {
  std::string stage, message;
};
using Result = std::optional<Failure>;

std::string read_text(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

std::string sha_of(const std::string &text) {
  return segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
}

std::string json_escape(const std::string &text) {
  std::string out;
  for (const char c : text) {
    const auto u = static_cast<unsigned char>(c);
    if (c == '"' || c == '\\') (out += '\\') += c;
    else out += u < 0x20 || u > 0x7e ? '?' : c;
  }
  return out;
}

int identify(const fs::path &path) {
  const segarecomp::SaturnDisc disc = segarecomp::identify_saturn_disc(path);
  if (!disc.error.empty()) {
    std::cout << "{\"ok\":false,\"error\":\"" << json_escape(disc.error) << "\"}" << std::endl;
    return 8;
  }
  std::cout << "{\"ok\":true,\"platform\":\"saturn\",\"disc\":\"" << disc.sha256 << "\",\"product\":\"" << json_escape(disc.product) << "\",\"version\":\""
            << json_escape(disc.version) << "\",\"area\":\"" << json_escape(disc.area) << "\",\"title\":\"" << json_escape(disc.title) << "\"}" << std::endl;
  return 0;
}

int map_info(const fs::path &path) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  const auto parsed = ec || size > segarecomp::recomp_map::kMaxMapBytes ? segarecomp::recomp_map::ParseResult{std::nullopt, "the map cannot be read or is too large"}
                                                                       : segarecomp::recomp_map::parse(read_text(path));
  if (!parsed.map) {
    std::cout << "{\"ok\":false,\"error\":\"" << json_escape(parsed.error) << "\"}" << std::endl;
    return 8;
  }
  std::cout << "{\"ok\":true,\"platform\":\"" << parsed.map->platform << "\",\"disc\":\"" << parsed.map->disc << "\",\"firmware\":\"" << parsed.map->firmware << "\"}" << std::endl;
  return 0;
}

struct Options {
  std::vector<fs::path> more_discs;   // the second and later discs of the game, in order (ADR 0433)
  fs::path disc, firmware, map, output, runtime_dir, cache_dir, sdl3_include, sdl3_lib;
  std::vector<segarecomp_cli::SaturnModFile> mods;   // in set order
  std::string cc, cxx, optimize = "2";
  std::string mode;   // "optimized" or "compatibility"; empty: what the map says and no more (ADR 0424)
  std::vector<std::string> cc_args, cxx_args, link_args;
  bool viewer = false;
  unsigned jobs = 0;
  fs::path found;         // where stopped programs left the code they did not know
  unsigned explore = 12;  // how often the build may run the title to meet such code
};

// The C++ driver that goes with a C driver: `<zig> cc` -> `<zig> c++`, cc/gcc/clang -> c++/g++/clang++.
void resolve_cxx(Options &o) {
  if (!o.cxx.empty()) return;
  o.cxx_args = o.cc_args;
  o.cxx = o.cc;
  if (!o.cc_args.empty() && o.cc_args.front() == "cc") {
    o.cxx_args.front() = "c++";
    return;
  }
  const fs::path cc(o.cc);
  std::string name = cc.filename().string();
  for (const auto &[from, to] : {std::pair{"clang", "clang++"}, std::pair{"gcc", "g++"}, std::pair{"cc", "c++"}})
    if (const auto at = name.find(from); at != std::string::npos) {
      name.replace(at, std::string_view(from).size(), to);
      o.cxx = cc.has_parent_path() ? (cc.parent_path() / name).string() : name;
      return;
    }
}

#if defined(_WIN32)
constexpr const char *kExe = ".exe";
#else
constexpr const char *kExe = "";
#endif

class Builder {
 public:
  explicit Builder(Options o) : o_(std::move(o)) {}

  int run() {
    std::error_code ec;
    fs::create_directories(o_.output, ec);
    if (o_.cache_dir.empty()) o_.cache_dir = o_.output / "objects";
    fs::create_directories(o_.cache_dir, ec);
    log_.open(o_.output / "build.log", std::ios::trunc);
    fs::remove(o_.output / "status.json", ec);
    const Result failure = ec || !log_ ? Failure{"setup", "cannot write to the output folder"} : build();
    std::ofstream status(o_.output / "status.json", std::ios::trunc);
    status << "{\"schema\":\"segarecomp.saturn.build.v1\",\"status\":\"" << (failure ? "failed" : "ok") << "\"";
    if (failure) status << ",\"stage\":\"" << failure->stage << "\",\"message\":\"" << json_escape(failure->message) << "\"";
    else status << ",\"disc\":\"" << disc_sha_ << "\",\"firmware\":\"" << firmware_sha_ << "\",\"map\":\"" << map_sha_ << "\",\"map_origin\":\"" << (automatic_ ? "automatic" : "file") << "\",\"mode\":\"" << (o_.mode.empty() ? "map" : o_.mode) << "\",\"found\":" << found_.modules.size() + found_.sound.size() << ",\"viewer\":" << (o_.viewer ? "true" : "false") << (mod_.ok ? ",\"mod\":" + mod_.status_json : std::string()) << (members_.empty() ? std::string() : ",\"mods\":[" + members_ + "]");
    status << "}\n";
    if (failure) {
      log_ << failure->stage << ": " << failure->message << std::endl;
      std::cout << "@result failed stage=" << failure->stage << " message=" << failure->message << std::endl;
      return 3;
    }
    std::cout << "@result ok" << std::endl;
    return 0;
  }

 private:
  static void stage(const char *name, const char *state) { std::cout << "@stage " << name << ' ' << state << std::endl; }

  Result build() {
    stage("analyze", "start");
    if (auto f = inputs()) return f;
    if (auto f = mod_part()) return f;
    if (auto f = map_part()) return f;
    if (auto f = key_base()) return f;
    stage("analyze", "done");
    std::vector<fs::path> runtime;
    // First pass: the program that runs the derivations. A map without any needs no first pass.
    const fs::path derived = o_.output / "derived.bin";
    std::vector<std::string> derived_files;
    if (derivations_) {
      if (auto f = pass(derived_files, o_.output / ("derive" + std::string(kExe)), false)) return f;
      stage("pass", "start");
      if (run_process({(o_.output / ("derive" + std::string(kExe))).string(), o_.firmware.string(), "1", track_.string(), "--derive=" + derived.string()},
                      o_.output / "derive.log", {}, 900) != 0) {
        log_ << read_text(o_.output / "derive.log") << std::endl;
        return Failure{"pass", "the map's code could not be derived from this disc and firmware"};
      }
      derived_files.push_back(derived.string());
      stage("pass", "done");
    }
    if (automatic_)
      if (auto f = explore(derived_files)) return f;
    if (auto f = pass(derived_files, o_.output / ("program" + std::string(o_.viewer ? "-viewer" : "") + kExe), true)) return f;
    std::error_code ec;
    for (const char *name : {"derive", "derive.exe", "derive.rsp", "derive.exe.rsp", "derived.bin", "derive.log", "explore", "explore.exe", "explore.log", "explore.save", "explore.inputs"}) fs::remove(o_.output / name, ec);
    fs::remove_all(o_.output / "src", ec);
    fs::remove_all(o_.output / "mod", ec);
    return std::nullopt;
  }

  // What the disc packs has no translation until its program has unpacked it (ADR 0424). The title runs without a
  // window or a player for a bounded time; a stop on unknown code leaves that code in the folder of found programs,
  // and it is compiled before the next run. Once a run ends without one, the buttons that lead into a game are
  // pressed too. The last run ends without a stop, or with one nothing can be made of.
  Result explore(const std::vector<std::string> &derived_files) {
    const fs::path exe = o_.output / ("explore" + std::string(kExe)), save = o_.output / "explore.save";
    std::error_code ec;
    const fs::path inputs = o_.output / "explore.inputs";
    {
      std::ofstream out(inputs);   // a pad mask and its fields: Start, A and C in turn once the logos are over
      out << "0*900";
      for (unsigned field = 900; field < 2 * kExploreFields; field += 244) out << " 800*8 0*100 400*8 0*60 200*8 0*60";
      out << "\n";
      if (!out.flush()) return Failure{"explore", "the run's buttons cannot be stored"};
    }
    bool played = false, built = false;
    for (unsigned round = 0; round < o_.explore; ++round) {
      if (!built)
        if (auto f = pass(derived_files, exe, true, false)) return f;
      stage("explore", "start");
      fs::remove(save, ec);
      // The instruction budget, the fields and the time each bound the run on their own.
      std::vector<std::string> run = {exe.string(), o_.firmware.string(), "12000000000", track_.string(), "--clock-set", "--backup=" + save.string(),
                                      "--found=" + met_folder().string(), "--fields=" + std::to_string(played ? 2 * kExploreFields : kExploreFields)};
      if (played) run.push_back("--inputs=" + inputs.string());
      const int code = run_process(run, o_.output / "explore.log", {}, 600);
      const std::string made = map_sha_ + found_key();
      log_ << "run " << round + 1 << (played ? " with buttons: " : ": ") << (code == 0 ? "no stop" : code == kProcessTimedOut ? "out of time" : read_text(o_.output / "explore.log")) << std::endl;
      stage("explore", "done");
      if (code == 0 || code == kProcessTimedOut) {
        if (played) break;
        played = built = true;
        continue;
      }
      built = false;
      if (auto f = automatic_map()) return f;
      map_sha_ = sha_of(read_text(o_.map));
      if (map_sha_ + found_key() == made) break;
    }
    return std::nullopt;
  }

  fs::path met_folder() const { return o_.output / "found"; }

  // The programs no file of the disc holds, as one digest.
  std::string found_key() const {
    std::string text;
    const auto add = [&](const std::vector<std::uint8_t> &b) { text += segarecomp::sha256_hex(b); };
    for (const auto &m : found_.modules) {
      add(m.bytes);
      for (auto root : m.roots) text += " " + std::to_string(root);
      for (auto at : m.entered) text += "+" + std::to_string(at);
    }
    for (const auto &p : found_.entered) text += p.source + "+" + std::to_string(p.offset);
    for (const auto &s : found_.sound) add(s.bytes), text += " " + std::to_string(s.reach);
    return sha_of(text);
  }

  // The approved mod, if there is one: refused here, before anything is compiled.
  Result mod_part() {
    std::error_code ec;
    fs::remove(o_.output / "disc.images", ec);
    if (o_.mods.empty()) return std::nullopt;
    const auto set = segarecomp_cli::open_saturn_mods(o_.mods, disc_sha_, firmware_sha_);
    if (!set.cls.empty()) return Failure{"mod", set.cls + ": " + set.message};
    for (const auto &m : set.members)
      members_ += std::string(members_.empty() ? "" : ",") + "{\"package_identity\":\"" + m.identity + "\",\"id\":\"" + m.manifest.id + "\"}";
    if (auto f = edit_disc(set)) return f;
    if (!set.runtime) return std::nullopt;
    const auto &runs = o_.mods[*set.runtime];
    mod_ = segarecomp_cli::prepare_saturn_mod({runs.package, o_.output / "mod", o_.runtime_dir, runs.identity, disc_sha_});
    if (!mod_.ok) return Failure{"mod", mod_.cls + ": " + mod_.message};
    if (!mod_.images.empty()) {
      fs::rename(mod_.images, o_.output / "disc.images", ec);
      if (ec) return Failure{"mod", "the mod's images cannot be stored"};
    }
    return std::nullopt;
  }

  // ADR 0435: what the mods change on the disc is written into this build's copy of the track, once the original bytes of every range have been verified. The user's disc is only read.
  Result edit_disc(const segarecomp_cli::SaturnModSet &set) {
    std::vector<const segarecomp::mod::Package *> members;
    for (const auto &m : set.members) members.push_back(&m);
    const auto plan = segarecomp::mod::plan_saturn_edits(members, track_);
    if (!plan.ok) return Failure{"mod", plan.rejection.code + ": " + plan.rejection.message};
    if (plan.writes.empty()) return std::nullopt;
    original_ = read_text(track_);
    {
      std::fstream out(track_, std::ios::binary | std::ios::in | std::ios::out);
      for (const auto &w : plan.writes) out.seekp(static_cast<std::streamoff>(w.offset)).write(reinterpret_cast<const char *>(w.bytes.data()), static_cast<std::streamsize>(w.bytes.size()));
      if (!out.flush()) return Failure{"mod", "the disc edits cannot be stored"};
    }
    log_ << plan.edits_applied << " disc edit(s), " << plan.bytes_written << " bytes" << std::endl;
    return std::nullopt;
  }

  // The later tracks beside the first, for the program to read as it plays: one frame of header (the format is in
  // platforms/saturn/tracks.hpp), then samples or raw sectors. A disc without them has no such file.
  std::string audio_tracks(const fs::path &disc, const fs::path &path) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    std::array<char, 2352> head{};
    out.write(head.data(), head.size());
    const auto audio = segarecomp::read_saturn_tracks(disc, [&](std::span<const std::uint8_t> frame) {
      return static_cast<bool>(out.write(reinterpret_cast<const char *>(frame.data()), static_cast<std::streamsize>(frame.size())));
    });
    std::size_t at = 0;
    const auto put = [&](std::uint32_t value) {
      for (unsigned i = 0; i < 4; ++i) head[at++] = static_cast<char>(value >> (8 * i));
    };
    put(0x31414453);   // "SDA1"
    put(static_cast<std::uint32_t>(audio.tracks.size()));
    put(audio.leadout);
    for (const auto &track : audio.tracks) put(track.index0), put(track.index1), put(track.frame | (track.data && track.index1 != 150 ? 0x80000000U : 0U));
    out.seekp(0).write(head.data(), head.size());
    out.close();
    std::string why = audio.error;
    if (why.empty() && !out) why = "they cannot be stored";
    if (!why.empty() || audio.tracks.size() < 2) {
      std::error_code ec;
      fs::remove(path, ec);
    }
    return why;
  }

  Result inputs() {
    for (std::size_t i = 0; i <= o_.more_discs.size(); ++i) {
      const fs::path &disc = i ? o_.more_discs[i - 1] : o_.disc;
      const std::string name = i ? "disc" + std::to_string(i + 1) : "disc";
      const fs::path track = o_.output / (name + ".track");
      segarecomp::Sha256Stream digest;
      std::ofstream out(track, std::ios::binary | std::ios::trunc);
      const std::string error = segarecomp::read_saturn_data_track(disc, [&](std::span<const std::uint8_t> block) {
        digest.update(block);
        return static_cast<bool>(out.write(reinterpret_cast<const char *>(block.data()), static_cast<std::streamsize>(block.size())));
      });
      out.close();
      if (!error.empty() || !out) return Failure{"analyze", error.empty() ? "cannot store the data track" : error};
      if (const auto why = audio_tracks(disc, o_.output / (name + ".audio")); !why.empty()) log_ << "the tracks after the first are not available: " << why << std::endl;
      if (i) more_tracks_.push_back(track.string()), more_shas_.push_back(digest.finish_hex());
      else track_ = track, disc_sha_ = digest.finish_hex();
    }
    firmware_sha_ = sha_of(read_text(o_.firmware));
    return std::nullopt;
  }

  // The map the disc is compiled by: the given one, or one made from the disc as the program will read it.
  Result map_part() {
    if (o_.map.empty()) {
      std::error_code ec;
      fs::remove_all(met_folder(), ec);   // of an earlier build
      if (auto f = automatic_map()) return f;
    }
    const std::string text = read_text(o_.map);
    map_sha_ = sha_of(text);
    const auto parsed = segarecomp::recomp_map::parse(text);
    if (!parsed.map) return Failure{"analyze", "the recompilation map was refused: " + parsed.error};
    if (!automatic_ && parsed.map->disc != disc_sha_) return Failure{"analyze", "the recompilation map is for another disc"};
    if (parsed.map->discs.size() > more_shas_.size()) return Failure{"analyze", "the game is on " + std::to_string(parsed.map->discs.size() + 1) + " discs and the recompilation map needs all of them"};
    if (parsed.map->discs != more_shas_) return Failure{"analyze", parsed.map->discs.empty() ? "the recompilation map is for the first disc alone" : "the further discs are not those of the recompilation map, in its order"};
    if (parsed.map->firmware != firmware_sha_) return Failure{"analyze", "the recompilation map is for another firmware version"};
    derivations_ = !parsed.map->derived.empty();
    has_sound_ = !parsed.map->sound.empty();
    has_dsp_ = !parsed.map->dsp.empty();
    if (original_.empty() || automatic_) return std::nullopt;
    const auto bytes = [](const std::string &s) { return std::span(reinterpret_cast<const std::uint8_t *>(s.data()), s.size()); };
    const std::string firmware = read_text(o_.firmware), edited = read_text(track_);
    std::vector<std::string> discs;
    for (const auto &track : more_tracks_) discs.push_back(read_text(track));
    segarecomp::recomp_map::Media media{bytes(original_), bytes(firmware), {}, {}};
    for (const auto &disc : discs) media.discs.push_back(bytes(disc));
    const auto moved = segarecomp::recomp_map::retarget(text, *parsed.map, media, bytes(edited));
    if (!moved.error.empty()) return Failure{"analyze", "the recompilation map does not fit the edited disc: " + moved.error};
    original_.clear();
    o_.map = o_.output / "edited.map.json";
    std::ofstream out(o_.map, std::ios::binary | std::ios::trunc);
    out << moved.text;
    if (!out.flush()) return Failure{"analyze", "the map of the edited disc cannot be stored"};
    return std::nullopt;
  }

  // No map: one is made from the disc and the profile of its firmware (ADR 0424).
  Result automatic_map() {
    std::optional<segarecomp::recomp_map::Map> profile;
    std::error_code ec;
    for (const auto &entry : fs::directory_iterator(o_.runtime_dir / "platforms/saturn/firmware", ec))
      if (auto parsed = segarecomp::recomp_map::parse(read_text(entry.path())); parsed.map && parsed.map->firmware == firmware_sha_) profile = std::move(parsed.map);
    if (!profile) return Failure{"analyze", "this BIOS version cannot be used without a recompilation map"};
    const std::string rom = read_text(o_.firmware);
    const auto bytes = [](const std::string &s) { return std::span(reinterpret_cast<const std::uint8_t *>(s.data()), s.size()); };
    std::string error;
    found_ = {};
    // The player's first: they stay the same while this build adds its own.
    auto met = segarecomp::saturn::read_found_folder(o_.found);
    for (auto &one : segarecomp::saturn::read_found_folder(met_folder())) met.push_back(std::move(one));
    std::vector<std::string> maps;
    std::vector<segarecomp::saturn::FoundCode> extra;
    for (std::size_t i = 0; i <= more_tracks_.size(); ++i) {
      const auto one = segarecomp::saturn::automatic_map(bytes(read_text(i ? fs::path(more_tracks_[i - 1]) : track_)), bytes(rom), *profile, error, log_, met, &extra.emplace_back());
      if (!one) return Failure{"analyze", error};
      maps.push_back(*one);
    }
    std::optional<std::string> made = maps.front();
    if (more_tracks_.empty()) found_ = std::move(extra.front());
    else made = segarecomp::saturn::join_maps(maps, extra, error, &found_);
    if (!made) return Failure{"analyze", error};
    o_.map = o_.output / "automatic.map.json";
    std::ofstream out(o_.map, std::ios::binary | std::ios::trunc);
    out << *made;
    out.close();
    if (!out) return Failure{"analyze", "cannot store the automatic map"};
    automatic_ = true;
    if (o_.mode.empty()) o_.mode = "compatibility";
    return std::nullopt;
  }

  // Generates, compiles and links one program. The first pass has no sound or DSP program: it runs isolated calls only.
  Result pass(const std::vector<std::string> &derived_files, const fs::path &exe, bool final, bool shown = true) {
    stage("generate", "start");
    const fs::path src = o_.output / "src";
    std::error_code ec;
    fs::remove_all(src, ec);
    fs::create_directories(src, ec);
    const std::string map = o_.map.string(), firmware = o_.firmware.string(), track = track_.string();
    std::vector<std::string> names = derived_files;
    std::vector<char *> files;
    for (auto &name : names) files.push_back(name.data());
    std::ostringstream why;
    std::vector<fs::path> units;
    {
      segarecomp::TranslationUnitSharder sharder(src, "saturn", {{"sh2", 96, 0}});
      const bool made = segarecomp::saturn::firmware_map(map.c_str(), firmware.c_str(), track.c_str(), files, sharder.stream(), why,
                                                                 o_.mode == "compatibility" ? segarecomp::saturn::Breadth::everything
                                                                 : o_.mode == "optimized"   ? segarecomp::saturn::Breadth::boot
                                                                                            : segarecomp::saturn::Breadth::roots,
                                                                 found_, more_tracks_);
      const std::string error = made ? sharder.finish() : "the map was not admitted";
      log_ << why.str() << std::endl;
      if (!error.empty()) return Failure{"generate", error};
    }
    std::vector<std::string> defines;
    if (final && (has_sound_ || has_dsp_)) {
      segarecomp::saturn::LoadedMap loaded;
      if (!segarecomp::saturn::load_map(map.c_str(), firmware.c_str(), track.c_str(), files, loaded, why, more_tracks_)) return Failure{"generate", "the map was not admitted"};
      std::ofstream sound, dsp;
      if (has_sound_) {
        sound.open(src / "sound_program.c", std::ios::binary);
        defines.push_back("-DSATURN_SOUND_PROGRAM");
      }
      if (has_dsp_) {
        dsp.open(src / "dsp_program.c", std::ios::binary);
        defines.push_back("-DSATURN_DSP_IMAGE");
      }
      std::vector<std::string> pages;
      const bool made = (!has_sound_ || segarecomp::saturn::sound::mapped_program(loaded, sound, why, !o_.mode.empty(), &pages, found_.sound)) &&
                        (!has_dsp_ || segarecomp::saturn::dsp_programs(loaded.map.dsp, loaded.resolved.dsp, dsp, why));
      log_ << why.str() << std::endl;
      for (std::size_t k = 0; k < pages.size(); ++k) std::ofstream(src / ("sound_pages_" + std::to_string(k) + ".c"), std::ios::binary) << pages[k];
      if (!made) return Failure{"generate", "a sound or DSP program was not admitted"};
    }
    for (const auto &entry : fs::directory_iterator(src))
      if (entry.path().extension() == ".c") units.push_back(entry.path());
    stage("generate", "done");

    stage("compile", "start");
    const fs::path saturn = o_.runtime_dir / "platforms/saturn";
    for (const auto &entry : fs::directory_iterator(saturn, ec))
      if (entry.path().extension() == ".c") units.push_back(entry.path());
    const bool viewer = final && shown && o_.viewer;
    if (viewer) {
      defines.push_back("-DSATURN_DISPLAY");
      for (const char *name : kViewerFoundation) units.push_back(o_.runtime_dir / "libs/viewer/src" / name);
    }
    if (final && mod_.ok) {
      defines.push_back("-DSATURN_MOD");
      for (const auto &unit : mod_.units) units.push_back(unit.source);
      if (!viewer)   // the script host's font; a viewer has it already
        for (const char *name : {"sv_font.c", "sv_font_data.c"}) units.push_back(o_.runtime_dir / "libs/viewer/src" / name);
    }
    units.push_back(saturn / "reset.cpp");
    units.push_back(o_.runtime_dir / "libs/media/src/sha256.cpp");
    std::sort(units.begin(), units.end());
    std::vector<fs::path> objects;
    if (auto f = compile(units, defines, objects)) return f;
    stage("compile", "done");

    stage("link", "start");
    if (auto f = link(objects, exe, viewer)) return f;
    stage("link", "done");
    return std::nullopt;
  }

  // Compiler identity, flags and every runtime header: what an object depends on besides its own bytes.
  Result key_base() {
    std::string material = std::string(kCacheVersion) + "\n" + o_.cc + "\n" + o_.cxx + "\n" + o_.optimize + "\n";
    std::vector<std::string> version{o_.cc};
    if (!o_.cc_args.empty() && o_.cc_args.front() == "cc") version.push_back("cc");
    version.push_back("--version");
    if (run_process(version, o_.output / "cc-version.txt", {}, 60) != 0) return Failure{"setup", "the C compiler cannot be run"};
    material += read_text(o_.output / "cc-version.txt");
    for (const auto &a : o_.cc_args) material += "arg " + a + "\n";
    for (const auto &a : o_.cxx_args) material += "cxxarg " + a + "\n";
    const auto digests = [&](std::initializer_list<const char *> dirs) {
      std::vector<fs::path> headers;
      for (const char *dir : dirs) {
        std::error_code ec;
        for (fs::recursive_directory_iterator it(o_.runtime_dir / dir, ec), end; !ec && it != end; it.increment(ec))
          if (it->is_regular_file() && (it->path().extension() == ".h" || it->path().extension() == ".hpp")) headers.push_back(it->path());
      }
      std::sort(headers.begin(), headers.end());
      std::string text;
      for (const auto &h : headers) text += fs::relative(h, o_.runtime_dir).generic_string() + " " + sha_of(read_text(h)) + "\n";
      return text;
    };
    const std::string runtime = digests({"platforms/saturn", "libs/codegen/c11/include", "libs/cpu/m68k/include", "libs/media/include", "platforms/sdk"});
    if (runtime.empty() || !fs::exists(o_.runtime_dir / "platforms/saturn/reset.cpp")) return Failure{"setup", "the Saturn runtime sources were not found under the runtime folder"};
    material += runtime;
    if (mod_.ok) luau_key_ = digests({"third_party/luau", "libs/luau_host"});
    viewer_key_ = digests({"libs/viewer/include", "libs/viewer/src"});   // only the program's own unit and the viewer's depend on these
    key_base_ = sha_of(material);
    return std::nullopt;
  }

  Result compile(const std::vector<fs::path> &units, const std::vector<std::string> &defines, std::vector<fs::path> &objects) {
    objects.assign(units.size(), {});
    const std::string shared = sha_of(read_text(o_.output / "src/saturn.h"));   // the generated header every generated unit includes
    std::atomic<std::size_t> next{0};
    std::mutex mutex;
    Result failure;
    const auto worker = [&] {
      for (std::size_t i; (i = next.fetch_add(1)) < units.size();) {
        const fs::path &unit = units[i];
        const bool cxx = unit.extension() == ".cpp", generated = unit.parent_path() == o_.output / "src";
        std::string material = key_base_ + "\n" + unit.filename().string() + "\n" + sha_of(read_text(unit)) + "\n" + (generated ? shared : "");
        std::vector<std::string> command{cxx ? o_.cxx : o_.cc};
        const auto &driver = cxx ? o_.cxx_args : o_.cc_args;
        command.insert(command.end(), driver.begin(), driver.end());
        command.insert(command.end(), {cxx ? "-std=c++20" : "-std=c11", "-w", "-O" + o_.optimize});
        if (!cxx) command.insert(command.end(), {"-fno-stack-protector", "-fno-asynchronous-unwind-tables"});  // two fifths of a generated program otherwise
        for (const char *dir : {"platforms/saturn", "libs/codegen/c11/include", "libs/cpu/m68k/include", "libs/media/include"}) command.push_back("-I" + (o_.runtime_dir / dir).string());
        const bool host = unit.parent_path() == o_.runtime_dir / "libs/viewer/src";   // the shared in-game viewer (ADR 0120)
        if (cxx || host) material += "\n" + viewer_key_;
        const auto *of_mod = mod_unit(unit);
        if (of_mod != nullptr) {
          if (of_mod->host_flags) command.assign({o_.cc}), command.insert(command.end(), o_.cc_args.begin(), o_.cc_args.end()), command.push_back("-O" + o_.optimize);
          for (const auto &flag : of_mod->flags) command.push_back(flag), material += "\n" + flag;
          if (cxx) material += "\n" + luau_key_;
        }
        if ((cxx || host) && of_mod == nullptr)
          for (const char *dir : {"libs/viewer/include", "libs/viewer/src"}) command.push_back("-I" + (o_.runtime_dir / dir).string());
        if (host && !o_.sdl3_include.empty()) command.push_back("-I" + o_.sdl3_include.string());
        if (cxx && of_mod == nullptr) {
          for (const auto &d : defines) command.push_back(d), material += "\n" + d;
          if (!o_.sdl3_include.empty()) command.push_back("-I" + o_.sdl3_include.string());
        }
        objects[i] = o_.cache_dir / (sha_of(material) + ".o");
        std::error_code ec;
        if (fs::exists(objects[i], ec)) continue;
        const fs::path partial = objects[i].string() + ".part" + std::to_string(i), log = partial.string() + ".log";
        command.insert(command.end(), {"-c", unit.string(), "-o", partial.string()});
        const int code = run_process(command, log, {}, 1800);
        if (code == 0) fs::rename(partial, objects[i], ec);
        const std::string text = code == 0 ? std::string() : read_text(log);
        std::error_code ignored;
        fs::remove(log, ignored);
        if (code != 0 || ec) {
          std::lock_guard<std::mutex> lock(mutex);
          log_ << text << std::endl;
          if (!failure) failure = Failure{"compile", "compiling " + unit.filename().string() + (code == kProcessTimedOut ? " timed out" : " failed")};
          next.store(units.size());
        }
      }
    };
    std::vector<std::thread> pool;
    for (unsigned n = 1; n < o_.jobs; ++n) pool.emplace_back(worker);
    worker();
    for (auto &t : pool) t.join();
    return failure;
  }

  Result link(const std::vector<fs::path> &objects, const fs::path &exe, bool viewer) {
    std::vector<std::string> command{o_.cxx};
    command.insert(command.end(), o_.cxx_args.begin(), o_.cxx_args.end());
    const fs::path list = exe.string() + ".rsp";   // a response file: a Windows command line is limited to 32,767 characters
    {
      std::ofstream out(list, std::ios::trunc);
      for (const auto &object : objects) out << '"' << object.generic_string() << "\"\n";
    }
    command.insert(command.end(), {"@" + list.generic_string(), "-o", exe.string()});
    if (viewer) {
#if defined(_WIN32)
      if (!o_.sdl3_lib.empty()) command.push_back("-L" + o_.sdl3_lib.string());
      command.push_back("-lSDL3");
#else
      if (o_.sdl3_lib.empty()) command.push_back("-lSDL3");
      else
        for (auto &arg : segarecomp_cli::sdl3_link_arguments(o_.sdl3_lib, o_.output)) command.push_back(arg);
#endif
      command.insert(command.end(), o_.link_args.begin(), o_.link_args.end());
    }
#if !defined(_WIN32)
    command.push_back("-lm");
#endif
    const int code = run_process(command, o_.output / "link.log", {}, 900);
    std::error_code ec;
    fs::remove(list, ec);
    if (code != 0) {
      log_ << read_text(o_.output / "link.log") << std::endl;
      return Failure{"link", "linking the program failed"};
    }
    fs::remove(o_.output / "link.log", ec);
    return std::nullopt;
  }

  const segarecomp_cli::SaturnModUnit *mod_unit(const fs::path &source) const {
    for (const auto &unit : mod_.units)
      if (unit.source == source) return &unit;
    return nullptr;
  }

  Options o_;
  segarecomp_cli::SaturnModBuild mod_;
  std::string members_;    // of the mod set, for the status
  std::string original_;   // the data track before the mods edited it
  std::ofstream log_;
  fs::path track_;
  std::vector<std::string> more_tracks_, more_shas_;   // of the further discs
  segarecomp::saturn::FoundCode found_;
  std::string disc_sha_, firmware_sha_, map_sha_, key_base_, viewer_key_, luau_key_;
  bool automatic_ = false, derivations_ = false, has_sound_ = false, has_dsp_ = false;
};

int usage() {
  std::cerr << "usage:\n" << segarecomp_saturn_usage;
  return 2;
}

}  // namespace

int segarecomp_saturn_command(int argc, char **argv) {
  const std::string_view verb = argc >= 3 ? argv[2] : "";
  if (argc == 5 && verb == "identify" && std::string_view(argv[3]) == "--disc") return identify(argv[4]);
  if (argc == 5 && verb == "map-info" && std::string_view(argv[3]) == "--map") return map_info(argv[4]);
  if (verb != "build" || argc % 2 == 0) return usage();
  Options o;
  for (int i = 3; i + 1 < argc; i += 2) {
    const std::string_view key = argv[i];
    const std::string value = argv[i + 1];
    if (key == "--disc" && o.disc.empty()) o.disc = value;
    else if (key == "--disc") o.more_discs.push_back(value);
    else if (key == "--firmware") o.firmware = value;
    else if (key == "--map") o.map = value;
    else if (key == "--output") o.output = fs::absolute(value);
    else if (key == "--runtime-dir") o.runtime_dir = value;
    else if (key == "--cache-dir") o.cache_dir = value;
    else if (key == "--cc") o.cc = value;
    else if (key == "--cc-arg") o.cc_args.push_back(value);
    else if (key == "--cxx") o.cxx = value;
    else if (key == "--cxx-arg") o.cxx_args.push_back(value);
    else if (key == "--link-arg") o.link_args.push_back(value);
    else if (key == "--sdl3-include") o.sdl3_include = value;
    else if (key == "--sdl3-lib") o.sdl3_lib = value;
    else if (key == "--viewer" && (value == "0" || value == "1")) o.viewer = value == "1";
    else if (key == "--jobs") o.jobs = static_cast<unsigned>(std::clamp(std::atoi(value.c_str()), 0, 256));
    else if (key == "--mode" && (value == "optimized" || value == "compatibility")) o.mode = value;
    else if (key == "--found") o.found = fs::absolute(value);
    else if (key == "--explore") o.explore = static_cast<unsigned>(std::clamp(std::atoi(value.c_str()), 0, 32));
    else if (key == "--mod-package" && (o.mods.empty() || !o.mods.back().identity.empty())) o.mods.push_back({value, {}});
    else if (key == "--mod-identity" && !o.mods.empty() && o.mods.back().identity.empty()) o.mods.back().identity = value;
    else if (key == "--optimize" && value.size() == 1 && value[0] >= '0' && value[0] <= '3') o.optimize = value;
    else return usage();
  }
  if (o.more_discs.size() >= segarecomp::recomp_map::kMaxDiscs || o.disc.empty() || o.firmware.empty() || o.output.empty() || o.runtime_dir.empty() || o.cc.empty() || (!o.mods.empty() && o.mods.back().identity.empty())) return usage();
  // Nothing the build writes may be one of its inputs.
  std::error_code ec;
  std::vector<fs::path> inputs{o.disc, o.firmware, o.map};
  inputs.insert(inputs.end(), o.more_discs.begin(), o.more_discs.end());
  for (const auto &m : o.mods) inputs.push_back(m.package);
  std::vector<std::string> outputs{"derived.bin", "status.json", "build.log", "automatic.map.json", "edited.map.json", "disc.track", "disc.track.cue", "disc.images", "disc.audio"};
  for (std::size_t i = 0; i < o.more_discs.size(); ++i)
    for (const char *end : {".track", ".audio"}) outputs.push_back("disc" + std::to_string(i + 2) + end);
  for (const fs::path &input : inputs)
    for (const std::string &name : outputs)
      if (fs::equivalent(input, o.output / name, ec)) {
        std::cout << "@result failed stage=setup message=an input file lies among the build's outputs" << std::endl;
        return 3;
      }
  if (o.jobs == 0) o.jobs = std::max(1U, std::thread::hardware_concurrency());
  resolve_cxx(o);
  try {
    return Builder(std::move(o)).run();
  } catch (const std::exception &e) {
    std::cout << "@result failed stage=build message=internal_error" << std::endl;
    std::cerr << "internal error: " << e.what() << '\n';
    return 3;
  }
}
