// Segarecomp consumer launcher: pick or drop a ROM, recompile it with the packaged toolchain, play it.
// Thin UI over launcher_core; it owns no recompilation logic.

#include "segarecomp/chd.hpp"
#include "launcher_core.hpp"
#include "library_catalog.hpp"
#include "recomp_maps.hpp"
#include "ram_cartridge.hpp"
#include "rom_zip.hpp"
#include "sega_cd.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "sv_input_diag.h"
#if !defined(_WIN32)
#include <dlfcn.h>
#endif

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <functional>
#include <future>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace launcher;

#ifndef SEGARECOMP_LAUNCHER_VERSION
#define SEGARECOMP_LAUNCHER_VERSION "dev"
#endif
#ifndef SEGARECOMP_ZIG_VERSION
#define SEGARECOMP_ZIG_VERSION "unknown"
#endif

namespace {

std::string u8s(const fs::path &path) {
  const auto text = path.u8string();
  return std::string(reinterpret_cast<const char *>(text.data()), text.size());
}

fs::path from_u8(const char *text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text))); }

// ---- non-interactive mode (package smoke test): same core, no window ----

int headless(int argc, char **argv) {
  fs::path rom_path, report_path;
  std::string mapper;                  // an explicit choice. Master System: sega | rom_only (never defaulted). Genesis: lock_on | standard, over the automatic recognition (SEG-122-T009)
  std::string aot_policy = "compatibility";  // compatibility | optimized (Genesis); Compatibility is the default
  std::string aot_model = "v1";              // experimental opt-in of Optimized (v1 | gen2); forwarded verbatim to the product
  std::string map_arg = "local";       // --recompilation-map off|local|online (ADR 0383): local = installed or beside the game
  bool hint_discovery_arg = false;     // --hint-alias-discovery: advanced strict-H-interrupt preparation (default off)
  std::string region_arg;              // --region <usa|japan>: console region (run time, not part of the build identity)
  std::vector<std::string> game_args;  // forwarded to the launched game (automation passes a finite bound)
  std::vector<fs::path> imports;       // --import <rom>: add to the library without building
  fs::path record_arg, replay_arg;     // SEG-146-T006: --record / --replay <file> (Genesis, with --run): the shared session recorder, power-on to Stop recording
  bool allow_variant_arg = false;      // --allow-variant: replay against a different effective image / package
  std::vector<std::pair<std::string, std::string>> net;   // ADR 0427: --host [port] / --join <address> and --net-delay, --net-code (Genesis, with --run)
  bool host_arg = false, join_arg = false;
  bool run = false;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--build" && i + 1 < argc) rom_path = from_u8(argv[++i]);
    else if (arg == "--report" && i + 1 < argc) report_path = from_u8(argv[++i]);
    else if (arg == "--import" && i + 1 < argc) imports.push_back(from_u8(argv[++i]));
    else if (arg == "--run") run = true;
    else if (arg == "--mapper" && i + 1 < argc) mapper = argv[++i];
    else if (arg == "--aot-policy" && i + 1 < argc && (std::string(argv[i + 1]) == "compatibility" || std::string(argv[i + 1]) == "optimized")) aot_policy = argv[++i];
    else if (arg == "--aot-model" && i + 1 < argc && (std::string(argv[i + 1]) == "v1" || std::string(argv[i + 1]) == "gen2")) aot_model = argv[++i];
    else if (arg == "--region" && i + 1 < argc && (std::string(argv[i + 1]) == "usa" || std::string(argv[i + 1]) == "japan" || std::string(argv[i + 1]) == "europe")) region_arg = argv[++i];
    else if (arg == "--hint-alias-discovery") hint_discovery_arg = true;
    else if (arg == "--recompilation-map" && i + 1 < argc && (std::string(argv[i + 1]) == "off" || std::string(argv[i + 1]) == "local" || std::string(argv[i + 1]) == "online")) map_arg = argv[++i];
    else if (arg == "--game-arg" && i + 1 < argc) game_args.emplace_back(argv[++i]);
    else if (arg == "--record" && i + 1 < argc) record_arg = from_u8(argv[++i]);
    else if (arg == "--replay" && i + 1 < argc) replay_arg = from_u8(argv[++i]);
    else if (arg == "--allow-variant") allow_variant_arg = true;
    else if (arg == "--host") {
      const bool port = i + 1 < argc && argv[i + 1][0] >= '0' && argv[i + 1][0] <= '9';
      host_arg = true;
      net.emplace_back("SEGARECOMP_NET_HOST", port ? argv[++i] : "0");
    }
    else if (arg == "--join" && i + 1 < argc) { join_arg = true; net.emplace_back("SEGARECOMP_NET_JOIN", argv[++i]); }
    else if (arg == "--net-delay" && i + 1 < argc) net.emplace_back("SEGARECOMP_NET_DELAY", argv[++i]);
    else if (arg == "--net-code" && i + 1 < argc) net.emplace_back("SEGARECOMP_NET_CODE", argv[++i]);
    else { std::fprintf(stderr, "usage: Segarecomp [--import <rom>]... [--build <rom> [--mapper <sega|rom_only|lock_on|standard>] [--aot-policy <compatibility|optimized> [--aot-model <v1|gen2>]] [--recompilation-map <off|local|online>] [--hint-alias-discovery] [--run [--region <usa|japan|europe>] [--game-arg <arg>]... [--record <file> | --replay <file> [--allow-variant] | (--host [port] | --join <address[:port]>) [--net-code <word>] [--net-delay <frames>]]] [--report <file>]]\n"); return 2; }
  }
  if (!record_arg.empty() && !replay_arg.empty()) { std::fprintf(stderr, "--record and --replay are exclusive\n"); return 2; }
  if (allow_variant_arg && replay_arg.empty()) { std::fprintf(stderr, "--allow-variant applies to --replay\n"); return 2; }
  if (host_arg && join_arg) { std::fprintf(stderr, "--host and --join are exclusive\n"); return 2; }
  if (!net.empty() && !host_arg && !join_arg) { std::fprintf(stderr, "--net-delay and --net-code apply to --host or --join\n"); return 2; }
  if (!net.empty() && !run) { std::fprintf(stderr, "--host and --join apply to --run\n"); return 2; }
  if (!net.empty() && (!record_arg.empty() || !replay_arg.empty())) { std::fprintf(stderr, "--record and --replay are for playing alone\n"); return 2; }
  if ((!record_arg.empty() || !replay_arg.empty()) && !run) { std::fprintf(stderr, "--record/--replay apply to --run\n"); return 2; }
  if (aot_model != "v1" && aot_policy != "optimized") { std::fprintf(stderr, "--aot-model requires --aot-policy optimized\n"); return 2; }
  if (!mapper.empty() && rom_path.empty()) { std::fprintf(stderr, "--mapper applies to --build\n"); return 2; }
  std::string report;
  const auto emit = [&](const std::string &line) { report += line + "\n"; std::puts(line.c_str()); };
  if (!imports.empty()) {
    // Add ROMs to the persistent library without building (never modifies them; a ZIP's ROM is extracted into the library). Same classification as the window.
    const Layout import_layout = locate_layout();
    Catalog catalog(library_root() / "library.json");
    catalog.load();
    int bad = 0;
    for (const auto &path : imports) {
      const RomView view = inspect_rom_or_zip(path, import_layout, library_root() / "roms");
      const auto result = catalog.import_rom(view, static_cast<long long>(std::time(nullptr)));
      if (result.entry == nullptr) { emit("import=failed path=" + u8s(path) + " reason=" + result.error); ++bad; }
      else emit(std::string("import=") + (result.added ? "added" : (result.path_added ? "location" : "duplicate")) + " id=" + result.entry->id() + " title=" + result.entry->title());
    }
    std::string save_error;
    if (!catalog.save(&save_error)) { emit("import=failed reason=" + save_error); bad = 1; }
    if (rom_path.empty()) { if (!report_path.empty()) { std::ofstream(report_path, std::ios::binary) << report; } return bad == 0 ? 0 : 1; }
  }
  int rc = 0;
  const Layout layout = locate_layout();
  emit("layout_root=" + u8s(layout.root));
  emit("compiler=" + u8s(layout.cc));
  if (!layout.problem.empty()) { emit("result=failed problem=" + layout.problem); rc = 1; }
  else {
    RomView rom = inspect_rom_or_zip(rom_path, layout, library_root() / "roms");
    if (rom.platform_id == "master-system" && !mapper.empty()) {
      rom.mapper = mapper;
      if (mapper != "sega" && mapper != "rom_only") { emit("result=failed problem=--mapper " + mapper + " does not apply to Master System (use sega or rom_only)"); rc = 2; }
    }
    if (rom.platform_id == "genesis" && !mapper.empty()) {
      // `standard` is the launcher's own word for "no declaration": it is never forwarded to the product.
      if (mapper == "lock_on" || mapper == "standard") { rom.mapper = mapper == "lock_on" ? mapper : std::string(); rom.cartridge_note.clear(); }
      else { emit("result=failed problem=--mapper " + mapper + " does not apply to Genesis (use lock_on or standard)"); rc = 2; }
    }
    // The product CLI states whether the experimental Master System Optimized policy exists; a request for it is honoured only then.
    if (rom.platform_id == "master-system" && aot_model != "v1") { emit("result=failed problem=--aot-model is a Genesis option"); rc = 2; }
    if (rc == 0 && rom.platform_id == "master-system" && aot_policy == "optimized") rom.sms_optimized_available = sms_optimized_available_blocking(layout);
    if (rom.supports_optimized()) { rom.aot_policy = aot_policy; if (rom.platform_id == "genesis") rom.aot_model = aot_model; }
    else if (aot_policy == "optimized") emit("aot_policy_unavailable=Optimized is not available for this platform (building Compatibility)");
    if (!region_arg.empty() && rom.supports_region()) rom.region = region_arg;
    if (hint_discovery_arg && rom.supports_hint_alias_discovery()) rom.hint_alias_discovery = true;
    if (rc == 0 && rom.error.empty() && rom.optimized() && map_arg != "off") {   // ADR 0383: a map beside the game or installed in the library; `online` also asks the official catalog
      remote::Progress progress;
      const maps::Lookup found = maps::ensure(library_root(), rom.platform_id, rom.sha256, rom_path, map_arg == "online" ? remote::curl_transport() : remote::Transport{}, progress);
      maps::attach(rom, library_root());
      if (maps::platform(rom.platform_id) != nullptr) {
        emit(std::string("recompilation_map=") + (rom.uses_map() ? rom.recomp_map_sha256 : "none") + " source=" + maps::found_code(found.found));
        if (!found.note.empty()) emit("recompilation_map_note=" + found.note);
      }
    }
    if (rc != 0) {}
    else if (!rom.error.empty()) { emit("result=failed problem=" + rom.error); rc = 1; }
    else {
      emit("rom_sha256=" + rom.sha256);
      emit("platform=" + (rom.platform_id.empty() ? std::string("unsupported") : rom.platform_id));
      if (rom.platform_id == "genesis") {
        emit(std::string("cartridge=") + (rom.mapper.empty() ? "standard" : rom.mapper));
        emit(std::string("cartridge_source=") + (mapper.empty() ? "automatic" : "explicit"));
        if (!rom.cartridge_note.empty()) emit("cartridge_note=" + rom.cartridge_note);
      }
      if (rom.platform_id == "master-system")
        emit(std::string("mapper=") + (!rom.mapper.empty() ? rom.mapper : rom.mapper_manifest.empty() ? "undeclared" : "manifest"));
      // Build (or reuse) the entry of `view` and report its machine-readable policy; returns the entry or an empty path on failure.
      const auto prepare = [&](const RomView &view, const char *tag) -> fs::path {
        const fs::path entry = entry_dir(view, layout);
        emit(std::string(tag) + "aot_policy_requested=" + view.aot_policy);
        if (view.optimized() && view.platform_id == "genesis") emit(std::string(tag) + "aot_policy_requested_model=" + view.aot_model);
        const bool cached = entry_ready_for(entry, view, layout);
        emit(std::string(tag) + "cache=" + (cached ? "hit" : "miss"));
        if (view.optimized() && rom_policy_identity(layout, view).empty())
          emit(std::string(tag) + "cache_note=policy_identity_unavailable (cached Optimized builds are not reused; this build is fresh)");
        if (!cached) {
          BuildJob job(view, layout);
          job.wait();
          emit(std::string(tag) + "build=" + (job.succeeded() ? "ok" : "failed"));
          if (!job.succeeded()) {
            emit(std::string(tag) + "message=" + job.message());
            emit(std::string(tag) + "entry=" + u8s(entry));  // as before: the (absent) entry is still reported after a failed build
            return {};
          }
        }
        emit(std::string(tag) + "entry=" + u8s(entry));
        const PolicyReport policy = read_policy_report(entry);
        if (policy.present) {
          emit(std::string(tag) + "aot_policy_effective=" + policy.effective);
          emit(std::string(tag) + "aot_policy_fallback=" + (policy.fallback ? "yes" : "no"));
          emit(std::string(tag) + "aot_policy_reason=" + policy.reason);
          emit(std::string(tag) + "aot_policy_fallback_class=" + policy.fallback_class);
          emit(std::string(tag) + "aot_policy_model_family=" + policy.model_family);
          emit(std::string(tag) + "aot_policy_validator=" + policy.validator);
          emit(std::string(tag) + "aot_policy_selected_ppm=" + std::to_string(policy.selected_ppm));
          emit(std::string(tag) + "aot_policy_admitted_ppm=" + std::to_string(policy.admitted_ppm));
          emit(std::string(tag) + "aot_policy_policy_identity=" + policy.policy_identity);
          emit(std::string(tag) + "aot_policy_identity=" + policy.identity);
        }
        return entry;
      };
      fs::path entry = prepare(rom, "");
      if (entry.empty()) rc = 3;
      if (rom.supports_region()) emit("region=" + rom.region);
      if (rc == 0 && (!record_arg.empty() || !replay_arg.empty()) && rom.platform_id != "genesis") { emit("result=failed problem=--record/--replay apply to Genesis games (this is " + (rom.platform_id.empty() ? std::string("unsupported") : rom.platform_id) + ")"); rc = 2; }
      if (rc == 0 && !net.empty() && rom.platform_id != "genesis") { emit("result=failed problem=--host and --join apply to Genesis games (this is " + (rom.platform_id.empty() ? std::string("unsupported") : rom.platform_id) + ")"); rc = 2; }
      if (rc == 0 && !replay_arg.empty() && !fs::is_regular_file(replay_arg)) { emit("result=failed problem=--replay file not found: " + u8s(replay_arg)); rc = 2; }
      if (rc != 0) {}
      else if (run && !launch_refusal(rom).empty()) { emit("run=refused reason=" + launch_refusal(rom)); rc = 5; }
      else if (run) {
        // Run; a Master System Optimized program that stops on the typed unadmitted_pc outcome restarts ONCE, from reset, in Compatibility.
        RomView current = rom;
        bool restarted = false;
        for (;;) {
          std::vector<std::pair<std::string, std::string>> session_env = net;   // SEG-146-T006
          if (!record_arg.empty()) session_env.emplace_back("SEGARECOMP_RECORD", u8s(fs::absolute(record_arg)));
          if (!replay_arg.empty()) { session_env.emplace_back("SEGARECOMP_REPLAY", u8s(fs::absolute(replay_arg))); if (allow_variant_arg) session_env.emplace_back("SEGARECOMP_ALLOW_VARIANT", "1"); }
          const auto game_run = session_env.empty() ? std::make_unique<GameRun>(current, layout, entry, game_args)
                                                     : std::make_unique<GameRun>(current, layout, entry_executable(entry), entry / "run.log", game_args, session_env, false);
          GameRun &game = *game_run;
          if (!game.started()) { emit("run=failed_to_start"); rc = 4; break; }
          while (!game.poll()) SDL_Delay(50);
          emit("run=exited code=" + std::to_string(game.exit_code()));  // the historical line, unchanged
          const PolicyReport ran = read_policy_report(entry);
          emit("run_requested_mode=" + current.aot_policy);  // what was asked for
          emit("run_mode=" + effective_mode(ran));           // what actually ran (a build-time fallback runs Compatibility)
          const RestartDecision next = decide_after_stop(running_view(current, ran), game.exit_code(), entry / "run.log", restarted);
          if (!next.restart) { if (game.exit_code() != 0) rc = 4; break; }
          emit("run=unadmitted_pc");
          emit("fallback=compatibility_restart");
          emit("notice=" + next.notice);
          restarted = true;
          current = next.next;
          entry = prepare(current, "fallback_");
          if (entry.empty()) { rc = 3; break; }
        }
      }
    }
  }
  if (!report_path.empty()) { std::ofstream(report_path, std::ios::binary) << report; }
  return rc;
}

// ---- SEG-078-T002 (ADR 0204): the Sega CD flow without a window (package smoke test, automation): the same core as the window.
//   Segarecomp --sega-cd (--bios <file> | --firmware native) --cue <file> [--program <viewer program>] [--record <script> | --replay <script>] [--windowless] [--report <file>]
// Adds the game to the library (by reference), verifies the program against the BIOS and disc, and - when a program was given and accepted - runs it.
// Output: `key=value` lines. Exit: 0 ran and closed / finished, 1 usage-level failure, 3 the inputs were refused, 4 the program ended with a failure status,
// 5 the program was refused before launch, 6 the program could not be started.
//   Segarecomp --sega-cd (--bios <file> | --firmware native) --cue <file> --import-saves-from <bios|native> [--replace-saves]
// Copies the in-game saves of the same disc's other version (the one with a BIOS, or with the Segarecomp firmware) to the game named by the first options, and runs nothing. One result line:
// `saves=imported|unchanged|refused reason=<code> files=<n> from=<entry> kept=<file name>`; exit 0 copied or already identical, 5 refused. --replace-saves confirms that the game's own saves are
// replaced (they are kept beside it first). Refused while another Segarecomp is open: it may be running or building one of the two games.
int sega_cd_headless(int argc, char **argv) {
  std::string map_arg = "local";   // ADR 0407: a map beside the CUE or installed in the library; `online` also asks the official catalog
  fs::path bios, cue, program, record, replay, report_path;
  bool native_firmware = false, windowless = false, build = false, experimental_m3 = false, file_first = false, compatibility = false, replace_saves = false;
  std::string saves_from;
  for (int i = 2; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--build") build = true;
    else if (arg == "--aot-policy" && i + 1 < argc && (std::string(argv[i + 1]) == "compatibility" || std::string(argv[i + 1]) == "optimized")) { experimental_m3 = std::string(argv[++i]) == "optimized"; compatibility = !experimental_m3; }
    else if (arg == "--recompilation-map" && i + 1 < argc && (std::string(argv[i + 1]) == "off" || std::string(argv[i + 1]) == "local" || std::string(argv[i + 1]) == "online")) map_arg = argv[++i];
    else if (arg == "--file-first" && i + 1 < argc && std::string(argv[i + 1]) == "structural") { file_first = true; ++i; }   // SEG-103-T007: the product's own option and its only launcher-supported value
    else if (arg == "--bios" && i + 1 < argc) bios = from_u8(argv[++i]);
    else if (arg == "--firmware" && i + 1 < argc && std::string(argv[i + 1]) == "native") { native_firmware = true; ++i; }   // SEG-154-T010 (ADR 0366): no BIOS file
    else if (arg == "--cue" && i + 1 < argc) cue = from_u8(argv[++i]);
    else if (arg == "--program" && i + 1 < argc) program = from_u8(argv[++i]);
    else if (arg == "--record" && i + 1 < argc) record = from_u8(argv[++i]);
    else if (arg == "--replay" && i + 1 < argc) replay = from_u8(argv[++i]);
    else if (arg == "--report" && i + 1 < argc) report_path = from_u8(argv[++i]);
    else if (arg == "--windowless") windowless = true;
    else if (arg == "--import-saves-from" && i + 1 < argc && (std::string(argv[i + 1]) == "bios" || std::string(argv[i + 1]) == "native")) saves_from = argv[++i];
    else if (arg == "--replace-saves") replace_saves = true;
    else { std::fprintf(stderr, "usage: Segarecomp --sega-cd (--bios <file> | --firmware native) --cue <file> [--program <file> | --build [--file-first structural | --aot-policy <compatibility|optimized>] (default: the saved choice, else File-first)] [--record <script> | --replay <script>] [--windowless] [--report <file>]\n       Segarecomp --sega-cd (--bios <file> | --firmware native) --cue <file> --import-saves-from <bios|native> [--replace-saves] [--report <file>]\n"); return 2; }
  }
  if (!record.empty() && !replay.empty()) { std::fprintf(stderr, "--record and --replay are exclusive\n"); return 2; }
  if ((!saves_from.empty() && (build || windowless || !program.empty() || !record.empty() || !replay.empty())) || (replace_saves && saves_from.empty())) { std::fprintf(stderr, "--import-saves-from runs nothing: it takes only the game and --replace-saves\n"); return 2; }
  if (native_firmware && !bios.empty()) { std::fprintf(stderr, "--bios and --firmware native are exclusive: the native firmware needs no BIOS file\n"); return 2; }
  if (file_first && experimental_m3) { std::fprintf(stderr, "--file-first and --aot-policy optimized are exclusive\n"); return 2; }   // the product CLI refuses the same pair
  if (file_first && !build) { std::fprintf(stderr, "--file-first applies to --build\n"); return 2; }
  std::string report;
  const auto emit = [&](const std::string &line) { report += line + "\n"; std::puts(line.c_str()); };
  const auto finish = [&](int rc) { if (!report_path.empty()) std::ofstream(report_path, std::ios::binary) << report; return rc; };
  if (segarecomp::is_chd(cue)) {   // the library keeps the unpacked CUE/BIN, as when a CHD is added in the window
    const segarecomp::ChdUnpacked unpacked = segarecomp::unpack_chd(cue, cache_root() / "discs");
    if (!unpacked.error.empty()) { std::printf("result=refused refusal=chd detail=%s\n", unpacked.error.c_str()); return 3; }
    cue = unpacked.cue;
  }
  Catalog catalog(library_root() / "library.json");
  catalog.load();
  if (catalog.read_only()) { std::puts("result=failed problem=the library was written by a newer release and is read-only"); return 1; }
  scd::ImportRequest request;
  request.bios = bios; request.cue = cue; request.program = program; request.native_firmware = native_firmware;
  const scd::ImportResult imported = scd::import_entry(request);
  if (imported.record.cue_sha256.empty()) {   // measured last: without it the BIOS or the disc was refused
    emit(std::string("result=refused refusal=") + scd::code(imported.refusal) + " detail=" + imported.detail);
    return finish(3);
  }
  if (native_firmware) {   // the same rule as the window's review: only a readable disc whose header names a supported region
    const scd::DiscInspection disc = scd::inspect_disc(cue);
    if (disc.verdict != scd::DiscInspection::Verdict::ready) { emit("result=refused refusal=" + disc.reason + " detail=" + disc.detail); return finish(3); }
    if (!disc.native_offered()) {
      emit(std::string("result=refused refusal=") + scd::code(disc.native_refusal) + " detail=" + scd::message(disc.native_refusal, disc.native_detail));
      return finish(3);
    }
  }
  const auto added = catalog.import_sega_cd(imported.record, imported.title, static_cast<long long>(std::time(nullptr)));
  std::string save_error;
  if (added.entry == nullptr || !catalog.save(&save_error)) { emit("result=failed problem=" + (added.entry == nullptr ? added.error : save_error)); return finish(1); }
  emit("platform=sega-cd");
  emit("entry=" + added.entry->id());
  emit(std::string("added=") + (added.added ? "yes" : "no"));
  emit(std::string("program=") + (imported.program_attached ? "verified" : (program.empty() ? "none" : std::string("refused ") + scd::code(imported.refusal))));
  if (!saves_from.empty()) {
    if (other_launcher_running()) { emit("saves=refused reason=other_instance_running"); return finish(5); }
    const LibraryEntry *source = nullptr;
    std::size_t versions = 0;
    for (const LibraryEntry *e : scd_siblings(catalog.entries(), *added.entry))
      if (e->sega_cd.native() == (saves_from == "native")) { source = e; ++versions; }
    if (versions != 1U) { emit(std::string("saves=refused reason=") + (versions == 0U ? "no_such_version" : "several_bios_versions")); return finish(5); }
    const std::filesystem::path from_dir = scd_variant_dir(library_root(), *source, {}), to_dir = scd_variant_dir(library_root(), *added.entry, {});
    const scd::SaveImportPlan plan = scd::plan_save_import(from_dir / "backup-ram.bin", to_dir / "backup-ram.bin");
    const scd::SaveImportResult result = scd::import_saves(plan, replace_saves);
    const bool unchanged = result.outcome == scd::SaveImport::nothing_to_do, copied = result.outcome == scd::SaveImport::imported;
    emit(std::string("saves=") + (copied ? "imported" : unchanged ? "unchanged" : "refused") + " reason=" + scd::save_import_code(result.outcome) + " files=" + std::to_string(plan.from.files.size()) + " from=" + source->id() +
         (result.kept.empty() ? std::string() : " kept=" + u8s(result.kept.filename())));
    const bool no_saves_there = result.outcome == scd::SaveImport::source_missing || result.outcome == scd::SaveImport::source_empty;
    if (!copied && !unchanged && !no_saves_there) return finish(5); // as in the window: the internal saves were not copied, so the cartridge is left as it is, too
    // ADR 0372: the other version's backup RAM cartridge moves too, under the same rules; a line only when there was one to speak of
    const scd::CartridgeImport step = scd::check_ram_cartridge_import(from_dir, to_dir);
    const scd::CartridgeImportResult cartridge = scd::import_ram_cartridge(from_dir, to_dir, replace_saves);
    const bool moved = cartridge.outcome == scd::CartridgeImport::imported, cartridge_ok = moved || cartridge.outcome == scd::CartridgeImport::nothing_to_do;
    std::error_code ec;
    if (std::filesystem::exists(from_dir / scd::ram_cartridge_file, ec) || step != scd::CartridgeImport::nothing_to_do)
      emit(std::string("cartridge=") + (moved ? "imported" : cartridge_ok ? "unchanged" : "refused") + " reason=" + scd::cartridge_import_code(cartridge.outcome) +
           (cartridge.kept.empty() ? std::string() : " kept=" + u8s(cartridge.kept.filename())));
    if (moved && source->sega_cd.ram_cartridge && !added.entry->sega_cd.ram_cartridge) {
      catalog.find_id(added.entry->id())->sega_cd.ram_cartridge = true;
      if (!catalog.save(&save_error)) { emit("result=failed problem=" + save_error); return finish(1); }
    }
    return finish(cartridge_ok && (copied || unchanged || (moved && no_saves_there)) ? 0 : 5);
  }
  const Layout layout = locate_layout();
  if (build && imported.program_attached) { emit("build=skipped reason=program_already_attached"); build = false; }
  if (build && !program.empty()) { emit("result=failed problem=--build and --program are exclusive"); return finish(2); }
  if (build) {
    // SEG-078-T003: the automatic build, exactly what the window's Build button runs; the built program is then verified like an imported one.
    if (!layout.scd_build_problem.empty() || !layout.problem.empty()) { emit(std::string("build=") + scd::code(scd::Refusal::unsupported_build)); return finish(5); }
    ScdBuildRequest request;
    request.bios = bios; request.cue = cue; request.native_firmware = native_firmware;
    request.out_dir = library_root() / "sega-cd" / added.entry->sha256.substr(0, 16) / "build";
    // the same choice as the window's (ADR 0363): a flag is an explicit choice, else the game's saved choice, else File-first
    const char *choice = file_first ? "file_first" : experimental_m3 ? "optimized" : compatibility ? "compatibility" : nullptr;
    scd::EntryRecord selection = added.entry->sega_cd;
    if (choice != nullptr) scd::select_build_mode(selection, choice);
    const std::string selected = scd::selected_build_mode(selection);
    request.mode = selected == "file_first" ? ScdBuildMode::file_first : selected == "optimized" ? ScdBuildMode::optimized : ScdBuildMode::compatibility;
    request.default_mode = scd::build_mode_is_default(selection);
    experimental_m3 = selected == "optimized";
    if (map_arg != "off")
      request.map = [cue = request.cue, online = map_arg == "online"] { return maps::for_disc(library_root(), cue, online ? remote::curl_transport() : remote::Transport{}); };
    ScdBuildJob job(request, layout);
    job.wait();
    if (job.outcome() != BuildOutcome::succeeded) { emit("build=failed"); emit("message=" + job.message()); return finish(7); }
    emit("build=ok");
    emit("build_summary=" + job.summary());
    emit("build_outcome=" + (job.outcome_class().empty() ? std::string("unrecorded") : job.outcome_class()) + (job.outcome_stop().empty() ? std::string() : " stop=" + job.outcome_stop()));
    emit(std::string("build_policy=") + (experimental_m3 ? "optimized_experimental_requested" : "compatibility") + " effective=" + (job.built_experimental() ? "experimental_optimized" : "compatibility"));
    {   // SEG-103-T007: requested and effective build mode, and the product's own file-first inventory status
      const ScdFileFirstReport inventory = job.file_first_report();
      emit(std::string("build_mode_requested=") + scd_build_mode_code(request.mode));
      emit("build_mode_effective=" + job.built_mode());
      if (inventory.present) emit(std::string("file_first_inventory=") + (inventory.complete ? "complete" : "incomplete") + " files=" + std::to_string(inventory.files) + " images=" + std::to_string(inventory.images));
    }
    const scd::ImportResult attached = scd::attach_program(added.entry->sega_cd, job.program());
    if (!attached.program_attached) { emit(std::string("result=refused refusal=") + scd::code(attached.refusal)); return finish(5); }
    added.entry->sega_cd = attached.record;
    added.entry->sega_cd.experimental_m3 = selection.experimental_m3;
    added.entry->sega_cd.file_first = selection.file_first;
    added.entry->sega_cd.compatibility_chosen = selection.compatibility_chosen;
    added.entry->sega_cd.program_experimental = job.built_experimental();
    added.entry->sega_cd.program_built_mode = job.built_mode();
    added.entry->sega_cd.program_file_first_inventory = job.built_mode() == "file_first" ? (job.file_first_report().complete ? "complete" : "incomplete") : job.file_first_unavailable() ? "unavailable" : "";
    added.entry->sega_cd.program_outcome = job.outcome_class();
    added.entry->sega_cd.program_stop = job.outcome_stop();
    if (job.file_first_unavailable()) emit("file_first_inventory=unavailable");
    emit("program=verified");
    if (!catalog.save(&save_error)) { emit("result=failed problem=" + save_error); return finish(1); }
  }
  const scd::EntryRecord &stored = added.entry->sega_cd;
  const scd::Status quick = scd::quick_status(stored);
  emit(std::string("state=") + scd::state_label(quick.state));
  emit(std::string("refusal=") + scd::code(quick.refusal));
  if (quick.state != scd::State::ready) {
    if (quick.state == scd::State::no_program) emit(layout.scd_build_problem.empty() && layout.problem.empty() ? std::string("build=available") : std::string("build=") + scd::code(scd::Refusal::unsupported_build));
    return finish(quick.state == scd::State::no_program && imported.refusal == scd::Refusal::none ? 0 : 5);
  }
  const scd::Plan plan = scd::prepare_launch(stored, false);
  if (scd::adopt_firmware_statement(added.entry->sega_cd, plan) && !catalog.save(&save_error)) { emit("result=failed problem=" + save_error); return finish(1); }
  if (!plan.status.outdated_firmware.empty()) emit("firmware=outdated program=" + plan.status.outdated_firmware + " current=" + scd::native_firmware_version());
  if (plan.status.state != scd::State::ready) { emit(std::string("result=refused refusal=") + scd::code(plan.status.refusal)); return finish(5); }
  scd::RunOptions options;
  const fs::path dir = library_root() / "sega-cd" / added.entry->sha256.substr(0, 16);
  std::error_code ec;
  fs::create_directories(dir, ec);
  options.report = dir / "last-report.json";
  const scd::BackupStatus save = scd::prepare_backup_ram(options, dir, record.empty() && replay.empty());
  if (save != scd::BackupStatus::ok && save != scd::BackupStatus::created) { emit("run=failed_to_prepare"); emit("save=" + scd::describe_backup(save)); return finish(6); }
  const scd::BackupStatus cartridge = scd::prepare_ram_cartridge(options, dir, stored.ram_cartridge, record.empty() && replay.empty());
  if (cartridge != scd::BackupStatus::ok && cartridge != scd::BackupStatus::created) { emit("run=failed_to_prepare"); emit("cartridge=" + scd::describe_ram_cartridge(cartridge)); return finish(6); }
  // SEG-154 (ADR 0372), as in the window: a recording gets a freshly formatted scratch cartridge of the game's setting, a replay the one its script names.
  if ((!record.empty() && stored.ram_cartridge) || !replay.empty()) {
    std::size_t bytes = 0;
    scd::BackupStatus session = scd::BackupStatus::ok;
    if (replay.empty()) {
      session = scd::recording_ram_cartridge_bytes(dir, bytes);
    } else {
      const scd::ScriptCartridge declared = scd::script_ram_cartridge(replay);
      if (!declared.valid) { emit("run=failed_to_prepare"); emit("cartridge=unknown_declaration"); return finish(6); }
      bytes = declared.bytes;
    }
    if (session == scd::BackupStatus::ok && bytes != 0) session = scd::prepare_session_ram_cartridge(options, dir, bytes);
    if (session != scd::BackupStatus::ok) { emit("run=failed_to_prepare"); emit("cartridge=" + scd::describe_ram_cartridge(session)); return finish(6); }
    if (!options.ram_cartridge.empty() && options.ram_cartridge_out.empty() && !plan.claims.input_script_cartridge) { emit("run=failed_to_prepare"); emit("cartridge=program_predates_recording_cartridges"); return finish(6); }
  }
  options.record_to = record;
  options.replay_from = replay;
  if (windowless && !replay.empty()) options.until_tick = scd::replay_end_tick(replay);
  fs::remove(options.report, ec);
  std::vector<std::pair<std::string, std::string>> environment;
  if (windowless) environment = {{"SDL_VIDEODRIVER", "dummy"}, {"SDL_AUDIODRIVER", "dummy"}, {"SEGARECOMP_VIEWER_UNTHROTTLED", "1"}, {"SEGARECOMP_VIEWER_NO_STOP_SCREEN", "1"}};
  if (added.entry->sha256.size() == 64U) environment.emplace_back("SEGARECOMP_PROFILE_ID", added.entry->sha256);  // SEG-123
  RomView run_view = view_from_entry(*added.entry);
  run_view.sha256.clear();
  GameRun game(run_view, layout, plan.program, dir / "run.log", scd::run_arguments(plan, options), environment, true);
  if (!game.started()) { emit("run=failed_to_start"); return finish(6); }
  while (!game.poll()) SDL_Delay(50);
  const scd::Outcome outcome = scd::read_outcome(options.report, game.exit_code());
  emit("run=exited code=" + std::to_string(game.exit_code()));
  bool save_failed = false;
  switch (scd::finish_backup_ram(options, game.exit_code())) {
    case scd::SaveOutcome::stored: emit("save=stored"); break;
    case scd::SaveOutcome::kept_run_failed: emit("save=kept_previous"); break;
    case scd::SaveOutcome::kept_commit_failed: emit("save=not_stored_previous_kept"); save_failed = true; break;
    case scd::SaveOutcome::not_requested: break;
  }
  if (const scd::SaveOutcome kept = scd::finish_ram_cartridge(options, game.exit_code()); kept != scd::SaveOutcome::not_requested) {
    emit(std::string("cartridge=") + (kept == scd::SaveOutcome::stored ? "stored" : kept == scd::SaveOutcome::kept_run_failed ? "kept_previous" : "not_stored_previous_kept"));
    save_failed = save_failed || kept == scd::SaveOutcome::kept_commit_failed;
  }
  emit("outcome=" + scd::describe_outcome(outcome));
  if (!outcome.stop_class.empty()) emit("stop=" + outcome.stop_class);
  if (!outcome.live_outcome.empty()) emit("live=" + outcome.live_outcome + " frames=" + std::to_string(outcome.frames) + " presented=" + std::to_string(outcome.presented) + " input_events=" + std::to_string(outcome.input_events));
  return finish(!save_failed && (game.exit_code() == 0 || game.exit_code() == 10 || game.exit_code() == 11) ? 0 : 4);
}

// ---- `Segarecomp --input-report`: the input diagnostics without a window (package smoke test, support) ----
// Prints which SDL library this process really loaded, what that build declares about the Switch 2 USB driver, whether libusb can be loaded the way
// SDL loads it, and the same copyable summary the Input diagnostics page shows. It opens no window and never touches a ROM.
int input_report() {
  std::string library = "unknown";
#if defined(_WIN32)
  if (HMODULE module = GetModuleHandleW(L"SDL3.dll")) {
    wchar_t buffer[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(module, buffer, static_cast<DWORD>(sizeof buffer / sizeof buffer[0]));
    if (n > 0 && n < sizeof buffer / sizeof buffer[0]) library = u8s(fs::path(std::wstring(buffer, n)));
  }
#else
  Dl_info info{};
  if (dladdr(reinterpret_cast<void *>(&SDL_Init), &info) != 0 && info.dli_fname != nullptr) library = info.dli_fname;
#endif
  const bool ok = SDL_Init(SDL_INIT_GAMEPAD | SDL_INIT_EVENTS);
  SvDiag *diag = sv_diag_create();
  sv_diag_note_init(diag, 1, ok ? 1 : 0, ok ? nullptr : SDL_GetError());
  if (ok) sv_diag_scan(diag);
  char text[2600];
  (void)sv_diag_summary(diag, text, sizeof text);
  std::printf("sdl_library=%s\nsdl_revision=%s\nswitch2_driver_declared=%s\nlibusb_loadable=%s\n%s", library.c_str(), SDL_GetRevision(),
              sv_diag_switch2_driver_declared() ? "yes" : "no", sv_diag_libusb_available(diag) ? "yes" : "no", text);
  sv_diag_destroy(diag);
  SDL_Quit();
  return ok ? 0 : 1;
}

// ---- GUI: see app.cpp (library, details, import, storage, settings) ----

} // namespace

int gui_main();

#if defined(_WIN32)
namespace {
// Windows creates a window's decorated frame at the real per-monitor DPI regardless of the process's
// declared awareness, but only hands back correct point/pixel sizes -- and paints the whole client area --
// once the process has opted into per-monitor-v2 awareness. Without it, a scaled (e.g. 4K) display can leave
// part of the window unpainted (observed: small, correctly-proportioned content pinned to one corner, the
// rest of the frame showing whatever was behind the window). Resolved dynamically (GetProcAddress) rather
// than through a specific mingw-w64 SDK header vintage, with an older-Windows fallback chain; safe to call
// even when a manifest already declared awareness (the redundant call is simply ignored by Windows).
void enable_dpi_awareness() {
  if (HMODULE user32 = LoadLibraryA("user32.dll")) {
    using SetContextFn = BOOL(WINAPI *)(void *);
    void *per_monitor_v2 = reinterpret_cast<void *>(static_cast<std::intptr_t>(-4));  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    auto *set_context = reinterpret_cast<SetContextFn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
    const bool ok = set_context && set_context(per_monitor_v2);
    FreeLibrary(user32);
    if (ok) return;
  }
  if (HMODULE shcore = LoadLibraryA("shcore.dll")) {
    using SetAwarenessFn = HRESULT(WINAPI *)(int);
    if (auto *set_awareness = reinterpret_cast<SetAwarenessFn>(GetProcAddress(shcore, "SetProcessDpiAwareness")))
      set_awareness(2 /* PROCESS_PER_MONITOR_DPI_AWARE */);
    FreeLibrary(shcore);
    return;
  }
  SetProcessDPIAware();  // last-resort fallback, present since Windows Vista
}

// The GUI-subsystem launcher has no console, so every console-subsystem child it starts (the build driver, the bundled compiler, curl,
// the product tools) would get a NEW visible console window and pop up around the screen. Owning one hidden console makes every child
// inherit it instead. Skipped when the process already has a console (started from a terminal): that console is the user's own.
void hide_child_console_windows() {
  if (GetConsoleWindow() != nullptr) return;
  if (!AllocConsole()) return;
  if (HWND console = GetConsoleWindow()) ShowWindow(console, SW_HIDE);
}
} // namespace
#endif

int main(int argc, char **argv) {
#if defined(_WIN32)
  enable_dpi_awareness();
#endif
  if (argc == 2 && std::string(argv[1]) == "--input-report") return input_report();
  if (argc > 1 && std::string(argv[1]) == "--sega-cd") return sega_cd_headless(argc, argv);
  if (argc > 1) return headless(argc, argv);
#if defined(_WIN32)
  hide_child_console_windows();
#endif
  return gui_main();
}
