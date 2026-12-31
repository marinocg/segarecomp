#include "build_command.hpp"
#include "luau_build.hpp"
#include "mod_set_build.hpp"
#include "sega_cd_mod.hpp"
#include "output_guard.hpp"
#include "segarecomp/luau_api.hpp"
#include "segarecomp/mod.hpp"
#include "segarecomp/mod_set.hpp"
#include "build_profile.hpp"
#include "process_run.hpp"
#include "sdl3_link.hpp"

#include "segarecomp/machine/master_system/cartridge.hpp"
#include "segarecomp/machine/genesis/frontend.hpp"
#include "segarecomp/machine/genesis/hybrid_admission.hpp"
#include "segarecomp/machine/genesis/ml_admission.hpp"
#include "segarecomp/machine/genesis/recompilation_map_admission.hpp"
#include "segarecomp/cartridge_map.hpp"
#include "segarecomp/machine/genesis/m68k_copy_alias.hpp"
#include "segarecomp/machine/genesis/z80_materialization.hpp"
#include "segarecomp/machine/genesis/z80_static_producer.hpp"
#include "segarecomp/machine/master_system/emit.hpp"
#include "segarecomp/machine/master_system/ml_region_z80_producer.hpp"
#include "segarecomp/machine/master_system/z80_guest_admission.hpp"
#include "segarecomp/patch.hpp"
#include "segarecomp/rom.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <exception>
#include <filesystem>
#include <functional>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
extern char **environ;
#endif

namespace fs = std::filesystem;
namespace sms = segarecomp::machine::master_system;
namespace gz80 = segarecomp::machine::genesis::z80;
namespace m68k_alias = segarecomp::machine::genesis::m68k_alias;

namespace {

// SEG-058 (ADR 0120): the shared SDL3 viewer foundation, one list for the Genesis and the Master System recipes (settings, layout/CRT math, menu
// model, input state and diagnostics, host and pause pages), compiled as strict C11 next to the console adapter.
constexpr const char *kViewerFoundationSources[] = {"sv_settings.c", "sv_layout.c", "sv_menu.c", "sv_rewind.c", "sv_state_store.c", "sv_state_service.c", "sv_input_state.c", "sv_input_diag.c", "sv_font.c", "sv_font_data.c", "sv_ui.c", "sv_host.c", "sv_pages.c", "sv_draw.c", "sv_canvas.c", "sv_canvas_view.c"};

using segarecomp_cli::Environment;
using segarecomp_cli::kProcessTimedOut;
using segarecomp_cli::run_process;

// ---- build ----

struct Options {
  fs::path rom;
  fs::path output;
  std::string cc;
  std::vector<std::string> cc_args;
  std::string cxx;  // C++ compiler for the vendored YM2612 core (SEG-032-T008); derived from --cc when absent
  std::vector<std::string> cxx_args;
  bool cxx_args_given = false;
  bool keep_work = false;  // Genesis: retain obj/ (objects, pass program, pass report) for falsification tooling
  std::vector<std::string> link_args;
  fs::path runtime_dir;  // contains runtime/, viewer/ and (optional) compat/
  std::optional<fs::path> sdl3_include;
  std::optional<fs::path> sdl3_lib;
  // 0, 1 or 2 for every unit. -O2 stays the default: after the Z80 owner grouping and shared bodies (SEG-033) -O1 saved at most
  // 4% of compile time on real images for a 4% slower generated program, so no split generated/handwritten policy exists.
  std::string optimize = "2";
  // Genesis only: optimization of the stable set (generated M68K units, handwritten runtime, PSG, vendored YM2612) when it should differ
  // from the generated Z80 image units. The Z80 image units are megabytes of machine-formatted C whose compile time dominates a build,
  // while the stable set is small but is what the build-time materialization pass spends its run time in; `--optimize 0
  // --runtime-optimize 1` keeps the first cheap and speeds the second up. Empty: same as --optimize. Output C is unaffected.
  std::string runtime_optimize;
  unsigned jobs = 0;
  // Master System routing (SEG-009-T010). `platform` empty: classify the image; the mapper is never inferred.
  std::string platform;                 // "", "genesis" or "master-system"
  std::string mapper;                   // explicit mapper family declaration (build option), e.g. "sega"
  std::optional<fs::path> mapper_manifest;
  // SEG-031 (ADR 0080): explicit Genesis M68K hybrid admission candidate (a plan from an exact-map plan builder). Parsed once,
  // strictly; each M68K emission applies it only when its alias set equals the emission's (otherwise that emission is broad).
  std::optional<fs::path> admission_plan;
  std::optional<segarecomp::GenesisHybridAdmissionPlan> admission;
  // ADR 0383: a cartridge recompilation map (`--recompilation-map`). It is the Optimized policy's most authoritative producer, so it selects that policy. Verified once
  // in the analyze stage (a refusal is typed); independent of any mod.
  std::optional<fs::path> recompilation_map;
  std::string recompilation_map_sha256;
  fs::path recompilation_map_original;   // the player's own cartridge, when a mod changed the image that is compiled (the map names the original)
  // SEG-047 (ADR 0096): the user-visible AOT optimization policy. `compatibility` (default): the broad immutable-ROM universe.
  // `optimized`: Genesis M68K selective admission proposed by the native frozen region model (never a user-configurable model);
  // any producer failure falls back to the broad universe (visible in status.json), and an explicit --admission-plan (exact map)
  // outranks it.
  std::string aot_policy = "compatibility";
  // SEG-049-T004 (ADR 0103): the EXPERIMENTAL model family requested for `optimized`. `v1` (default) is the SEG-047 route and is never
  // silently replaced; `gen2` is an explicit opt-in (M3 + B35). It has no meaning for `compatibility`.
  std::string aot_model = "v1";
  // SEG-055: run the build-time preparation passes with the strict VDP H-interrupt policy (`SEGARECOMP_GENESIS_HINT=strict`), so an enabled
  // H-interrupt whose RAM-resident vector has no compiled handler STOPS the pass and ADR 0049 can derive its copy alias / RAM thunk.
  // Default off: the default policy counts and drops such an interrupt. Genesis only; it changes the generated program.
  bool hint_alias_discovery = false;
  // ADR 0277: reconstruct the Z80 executable images that are provable from the immutable cartridge bytes BEFORE the first Z80 compilation
  // (static-first). Whatever the producer cannot establish, and any disagreement with the verification run, is left to / retried by the
  // unchanged build-time materialization fixed point. Genesis only. See z80_static_producer.hpp.
  bool z80_static = false;
  // Compile the statically justified structural alternatives of RAM-backed Z80 images (ADR 0259 mechanism, Genesis opt-in).
  bool z80_alternatives = false;
  // ADR 0291: the sound implementation of the Genesis build. "auto" (default) = the generated-native Z80 of the game's own driver, unless the build's own bounded evidence
  // shows that the original AOT cannot serve a driver whose activation signature is a verified GEMS image (runtime/gems_driver_catalog.inc): then, and only then, a second
  // deterministic pass builds the same program with the native replacement. "original" and "gems" are developer overrides (never offered by the launcher): "original" never
  // selects the replacement, "gems" requires it and fails when the uploaded image is not a verified GEMS image. There is no runtime fallback in any mode.
  std::string sound_driver = "auto";
  std::string sound_retry_driver;       // set by the first pass of the automatic policy: the native family its evidence selected ("gems" | "krisalis")
  bool sound_auto_second_pass = false;   // set by the build itself when the automatic policy re-runs as "gems" (the evidence below is why)
  // ADR 0291 Decision 6: set by the build itself when the automatic policy re-runs the ORIGINAL driver with its compiled structural alternatives (first pass: the original AOT isolated
  // the sound CPU and no verified replacement applies). A failure of that pass is the build's failure (typed, propagated): it is never retried or replaced by another configuration.
  bool sound_alt_second_pass = false;
  bool sound_alt_skipped = false;   // the first pass's own emitter reported zero admissible alternative forms for every registered image: the second pass would be identical, so it is not made
  struct AutoEvidence {
    bool present = false;
    std::string original_outcome;         // "structural_code_mismatch"
    std::uint64_t fault_frame = 0;        // virtual frame at which the original AOT's sound CPU was isolated
    std::size_t static_candidates = 0;    // exact static code-write candidates of the verified image
  } sound_auto_evidence;
  // SEG-124 (ADR 0267): a trusted native-source package. The build takes a REFERENCE to the package (never source text, paths of source or capability strings from the caller): it reads the
  // package itself, re-verifies it (archive, manifest, source digest, that its identity is the one the user approved, that the image being built is the one it declares), extracts the
  // provider source into a private area of this build and compiles it against the public SDK only. Empty = Vanilla / BPS-only build: no provider code at all.
  fs::path patch_package;
  std::string patch_identity;
  // SEG-137-T007 (ADR 0296): a verified single-mod schema 3 LUAU-ONLY package linked into the played program. `--rom` stays the ORIGINAL image: the build derives the package's effective image itself
  // (typed edits / injected guest code / BPS), compiles THAT, compiles the scripts with the pinned trusted compiler in the bounded child and links the verified result into the program as a constant.
  fs::path luau_package;
  fs::path data_package;   // SEG-143-T008: a schema 3 DATA-ONLY package: the build compiles its verified effective image as a distinct variant (no provider, no scripts)
  std::string data_identity;
  std::string luau_identity;
  // SEG-138-T011 (ADR 0305): a verified single-mod schema 3 NATIVE ABI 2 package (trust class native) linked into the program: its `native-c11` units are compiled by the host with the SDK-only strict C11 flags
  // and driven by the same scheduler. `--native-identity` is the exact identity the user approved; a package whose identity differs is refused (`NATIVE_IDENTITY_CHANGED`). Native code is host code: approval is the boundary.
  fs::path native_package;
  std::string native_identity;
  // SEG-141 (ADR 0327): an ordered mod set. `--set-package` / `--set-identity` are repeated in SET ORDER; each identity is the exact package the user selected (and, for native code, approved). `--rom` stays
  // the original image. Exclusive with every other package option.
  std::vector<fs::path> set_packages;
  std::vector<std::string> set_identities;
  bool frame_seam = false;   // `--test-frame-seam`: compiles the final-frame automation seam into the viewer program (tests only; never set by the launcher)
  // resolved by the verification step
  bool luau = false;
  bool mod_set = false;              // a program that runs a mod set (at least one member has a provider)
  struct SetUnit { fs::path source; std::string digest; unsigned abi_minor; std::size_t member; fs::path include; };
  std::vector<SetUnit> set_units;    // every native member's staged .c units
  fs::path set_artifact;             // the generated member table
  std::string set_status;            // its status.json member
  std::string set_save_identity;     // the composite identity of ANY set build (with or without a provider): the played program's save namespace (SEG-141-T005)
  bool native_mod = false;           // SEG-138-T011: the scheduled mod is a native ABI 2 provider (no Luau VM)
  bool native_frame_state = false;   // W04 gap B: the provider was granted frame.work_ram (the producer then verifies the frame's state epoch and may admit game-art virtual sprites)
  bool native_frame_vdp = false;     // SEG-152-T003 (ADR 0320): the provider REQUIRED frame.vdp: its render callback runs at the producer seam with an immutable frame view
  unsigned native_abi_minor = 0;     // ADR 0320 decision 10: the manifest's declared minimum ABI minor, passed to the source compile as SEGA_MOD_TARGET_ABI_MINOR
  bool native_scenery = false;       // SEG-140-T011: the provider was granted scenery.words (the played program's producer then also serves the SCENERY component)
  std::vector<std::pair<fs::path, std::string>> native_mod_units;   // the staged native-c11 files (path, sha256 of the verified package payload); every .c is a compile unit
  fs::path native_mod_dir;           // <output>/native-mod: staged sources and the constant artifact
  // SEG-138-T012 (ADR 0308): the function hooks of the native package, resolved against the exact source image. `hook_plan_file` is the plan the emitter classifies (empty = no hooks: the exact unhooked program);
  // `hook_bindings` are the (site id, hook id the provider's `hook` entry receives) pairs the scheduler is attached with; `hook_phase_mask` the hook phases the provider registers.
  fs::path hook_plan_file;
  std::vector<std::pair<std::string, std::uint32_t>> hook_bindings;
  std::uint32_t hook_phase_mask = 0;
  std::string test_hook_binding;     // `--test-hook-binding <id>`: tests only; adds a binding that names no generated site, which the cross-check must refuse
  bool luau_scheduled = false;       // SEG-138-T009/T010: the scheduled-mod path (phases, memory ranges): always headless; in a viewer build when the package needs more than the HUD-only ABI 1 seam
  std::string luau_ranges_c;         // the declared ranges of the exact source revision, as C constants
  std::string luau_original_sha256, luau_effective_sha256, luau_bytecode_digest, luau_mod_id, luau_capabilities;
  std::string geometry_declaration;  // SEG-139-T004 (ADR 0302): the verified package's geometry claim as the compact text the viewer host reads; "" = none declared
  fs::path luau_artifact_source;     // <output>/luau/luau_artifact.c
  bool sms_mod = false;              // SEG-147-T004 (ADR 0325): a Master System program with a scheduled mod (Luau or native)
  bool sms_mod_native = false;
  std::string sms_mod_status;        // its status.json member
  bool mod_assets = false;           // SEG-153-T085: the native artifact declares data asset rows (the scheduled-mod seam is compiled with SEGARECOMP_MOD_ASSETS)
  bool mod_audio = false;            // SEG-145-T008: the artifact declares audio mapping rows (the scheduled-mod seam is compiled with SEGARECOMP_MOD_AUDIO)
  // SEG-125 (ADR 0273): write a versioned build performance report here (empty = profiling off: no collector is enabled and nothing changes).
  fs::path performance_report;
  // resolved by the verification step
  fs::path native_source;            // <output>/native/provider.c, re-hashed after extraction
  unsigned native_caps = 0;
  std::string native_source_sha256;
};

enum class Target { genesis, master_system };

struct Log {
  std::ofstream file;
  bool plan_applied = false;   // the last emission applied the explicit --admission-plan (alias set matched)
  std::string hook_rejection;  // SEG-138-T012: the stable E_HOOK_* class of the last emission's classification failure ("" = none)
  std::string admission_line;  // SEG-047: the last emission's sanitized `m68k admission: requested=optimized ...` report
  segarecomp::machine::master_system::AdmissionReport sms_admission;  // SEG-057-T002: the SMS Optimized request's resolution
  void line(const std::string &text) { file << text << '\n'; file.flush(); }
  void append_file(const fs::path &path) {
    // Not `file << in.rdbuf()`: that sets failbit on an empty source and silently drops every later line.
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    if (in) text << in.rdbuf();
    file << text.str();
    file.flush();
  }
};

std::string json_escape(const std::string &text) {
  std::string out;
  for (const char ch : text) {
    const auto c = static_cast<unsigned char>(ch);
    if (c == '"' || c == '\\') { out.push_back('\\'); out.push_back(ch); }
    else if (c == '\n') out += "\\n";
    else if (c < 0x20U) out += ' ';
    else out.push_back(static_cast<char>(c));
  }
  return out;
}

// `extra` is a pre-formatted JSON member list (leading comma included) appended after rom_sha256: Master System
// provenance, the executable-image provenance counts and the typed diagnostic.
void write_status(const Options &options, const std::string &sha, const std::string &status,
                  const std::string &stage, const std::string &message, const std::string &extra = "") {
  std::ofstream out(options.output / "status.json", std::ios::binary | std::ios::trunc);
  out << "{\"status\":\"" << status << "\",\"stage\":\"" << stage << "\",\"message\":\"" << json_escape(message)
      << "\",\"rom_sha256\":\"" << sha << "\"" << extra << "}\n";
}

int fail(const Options &options, Log &log, const std::string &sha, const std::string &stage, int code,
         const std::string &message, const std::string &diagnostic = "") {
  log.line("FAILED (" + stage + "): " + message);
  write_status(options, sha, "failed", stage, message, diagnostic.empty() ? "" : ",\"diagnostic\":\"" + json_escape(diagnostic) + "\"");
  std::cout << "@result failed stage=" << stage << " message=" << message << std::endl;
  return code;
}

// SEG-125: the build's optional profiler (disabled unless --performance-report was given). The existing stage markers are its stage boundaries.
segarecomp_cli::BuildProfile g_profile;

void stage(const char *name, const char *state) {
  std::cout << "@stage " << name << ' ' << state << std::endl;
  if (g_profile.enabled()) {
    if (std::string_view(state) == "begin") g_profile.begin(name, true);
    else g_profile.end(name);
  }
}

std::optional<Options> parse_options(int argc, char **argv) {
  Options options;
  bool have_rom = false, have_output = false, have_runtime = false, aot_model_given = false, aot_policy_given = false;
  for (int i = 2; i < argc; i += 2) {
    const std::string_view key = argv[i];
    if (i + 1 >= argc) return std::nullopt;
    const std::string value = argv[i + 1];
    if (key == "--rom") { options.rom = fs::path(value); have_rom = true; }
    else if (key == "--output") { options.output = fs::path(value); have_output = true; }
    else if (key == "--cc") options.cc = value;
    else if (key == "--cc-arg") options.cc_args.push_back(value);
    else if (key == "--keep-work") options.keep_work = value == "1";
    else if (key == "--cxx") options.cxx = value;
    else if (key == "--cxx-arg") { options.cxx_args.push_back(value); options.cxx_args_given = true; }
    else if (key == "--link-arg") options.link_args.push_back(value);
    else if (key == "--runtime-dir") { options.runtime_dir = fs::path(value); have_runtime = true; }
    else if (key == "--sdl3-include") options.sdl3_include = fs::path(value);
    else if (key == "--sdl3-lib") options.sdl3_lib = fs::path(value);
    else if (key == "--platform") options.platform = value;
    else if (key == "--mapper") options.mapper = value;
    else if (key == "--mapper-manifest") options.mapper_manifest = fs::path(value);
    else if (key == "--optimize") options.optimize = value;
    else if (key == "--runtime-optimize") options.runtime_optimize = value;
    else if (key == "--jobs") options.jobs = static_cast<unsigned>(std::max(0, std::atoi(value.c_str())));
    else if (key == "--admission-plan" && !options.admission_plan) options.admission_plan = fs::path(value);
    else if (key == "--aot-policy" && (value == "compatibility" || value == "optimized")) { options.aot_policy = value; aot_policy_given = true; }
    else if (key == "--recompilation-map" && !options.recompilation_map && !value.empty()) options.recompilation_map = fs::path(value);
    else if (key == "--hint-alias-discovery" && (value == "0" || value == "1")) options.hint_alias_discovery = value == "1";
    else if (key == "--z80-static" && (value == "0" || value == "1")) options.z80_static = value == "1";
    else if (key == "--z80-alternatives" && (value == "0" || value == "1")) options.z80_alternatives = value == "1";
    else if (key == "--sound-driver" && (value == "auto" || value == "original" || value == "gems" || value == "krisalis")) options.sound_driver = value;
    else if (key == "--patch-package") { if (!options.patch_package.empty()) return std::nullopt; options.patch_package = fs::path(value); }
    else if (key == "--patch-identity") { if (!options.patch_identity.empty()) return std::nullopt; options.patch_identity = value; }
    else if (key == "--test-frame-seam" && value == "1") options.frame_seam = true;
    else if (key == "--test-hook-binding") options.test_hook_binding = value;
    else if (key == "--data-package") { if (!options.data_package.empty()) return std::nullopt; options.data_package = fs::path(value); }
    else if (key == "--data-identity") { if (!options.data_identity.empty()) return std::nullopt; options.data_identity = value; }
    else if (key == "--set-package" && options.set_packages.size() < 16) options.set_packages.emplace_back(value);
    else if (key == "--set-identity" && options.set_identities.size() < 16) options.set_identities.push_back(value);
    else if (key == "--luau-package") { if (!options.luau_package.empty()) return std::nullopt; options.luau_package = fs::path(value); }
    else if (key == "--luau-identity") { if (!options.luau_identity.empty()) return std::nullopt; options.luau_identity = value; }
    else if (key == "--native-package") { if (!options.native_package.empty()) return std::nullopt; options.native_package = fs::path(value); }
    else if (key == "--native-identity") { if (!options.native_identity.empty()) return std::nullopt; options.native_identity = value; }
    else if (key == "--performance-report") { if (!options.performance_report.empty() || value.empty()) return std::nullopt; options.performance_report = fs::path(value); }
    else if (key == "--aot-model" && !aot_model_given && (value == "v1" || value == "gen2")) { options.aot_model = value; aot_model_given = true; }
    else return std::nullopt;
  }
  if (!have_rom || !have_output || !have_runtime || options.cc.empty()) return std::nullopt;
  if (options.optimize != "0" && options.optimize != "1" && options.optimize != "2") return std::nullopt;
  if (!options.runtime_optimize.empty() && options.runtime_optimize != "0" && options.runtime_optimize != "1" && options.runtime_optimize != "2") return std::nullopt;
  if (options.sdl3_include.has_value() != options.sdl3_lib.has_value()) return std::nullopt;
  if (options.recompilation_map) {   // Compatibility means "everything": a map contradicts it, and a plan file is another explicit authority
    if (options.admission_plan || (aot_policy_given && options.aot_policy != "optimized") || options.platform == "master-system") return std::nullopt;
    options.aot_policy = "optimized";
  }
  if (options.aot_model == "gen2" && options.aot_policy != "optimized") return std::nullopt;  // gen2 is an opt-in of Optimized, never a policy
  if (!options.platform.empty() && options.platform != "genesis" && options.platform != "master-system") return std::nullopt;
  if ((options.sound_driver == "gems" || options.sound_driver == "krisalis") && options.platform == "master-system") return std::nullopt;   // a Genesis sound driver
  if (options.patch_package.empty() != options.patch_identity.empty()) return std::nullopt;   // a package reference and the identity the user approved travel together
  if (!options.patch_package.empty()) {
    const auto hex64 = [](const std::string &v) { return v.size() == 64 && std::all_of(v.begin(), v.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }); };
    if (!hex64(options.patch_identity) || options.platform == "master-system" || !options.sdl3_include.has_value()) return std::nullopt;   // a presentation provider needs the Genesis viewer build
  }
  if (options.set_packages.size() != options.set_identities.size()) return std::nullopt;
  if (!options.set_packages.empty()) {
    const auto hex64 = [](const std::string &v) { return v.size() == 64 && std::all_of(v.begin(), v.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }); };
    if (!std::all_of(options.set_identities.begin(), options.set_identities.end(), hex64) || !options.data_package.empty() || !options.luau_package.empty() || !options.native_package.empty() || !options.patch_package.empty() ||
        !options.test_hook_binding.empty() || options.mapper_manifest) return std::nullopt;
  }
  if (options.data_package.empty() != options.data_identity.empty()) return std::nullopt;   // a package reference and its identity travel together
  if (!options.data_package.empty()) {
    const auto hex64 = [](const std::string &v) { return v.size() == 64 && std::all_of(v.begin(), v.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }); };
    if (!hex64(options.data_identity) || !options.luau_package.empty() || !options.native_package.empty() || !options.patch_package.empty()) return std::nullopt;   // one mod; the package's own platform selects the route
  }
  if (options.luau_package.empty() != options.luau_identity.empty()) return std::nullopt;   // a package reference and its identity travel together
  if (!options.luau_package.empty()) {
    const auto hex64 = [](const std::string &v) { return v.size() == 64 && std::all_of(v.begin(), v.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }); };
    if (!hex64(options.luau_identity) || !options.patch_package.empty()) return std::nullopt;   // one mod; the verified package's platform selects the route (Genesis, or Master System: ADR 0325)
  }
  if (options.native_package.empty() != options.native_identity.empty()) return std::nullopt;   // a native package reference and the identity the user approved travel together
  if (!options.native_package.empty()) {
    const auto hex64 = [](const std::string &v) { return v.size() == 64 && std::all_of(v.begin(), v.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }); };
    if (!hex64(options.native_identity) || !options.luau_package.empty() || !options.patch_package.empty()) return std::nullopt;   // one mod; the verified package's platform selects the route
  }
  return options;
}

// ADR 0327: E_SET_NATIVE_LINK names ONE cause: two native members define the same symbol. Any other link failure keeps the ordinary diagnostic.
bool set_symbol_collision(const Options &options, const fs::path &link_log) {
  std::set<std::size_t> native_members;
  for (const auto &unit : options.set_units) native_members.insert(unit.member);
  if (!options.mod_set || native_members.size() < 2U) return false;
  std::ifstream in(link_log, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return text.find("multiple definition") != std::string::npos || text.find("duplicate symbol") != std::string::npos || text.find("already defined") != std::string::npos;
}

// Runs every compile job with a small worker pool; returns the first failing job index or -1.
struct JobTiming { bool started = false; double wall_ms = 0; segarecomp_cli::ProcessUsage usage; };

int run_compiles(const std::vector<std::vector<std::string>> &commands, const std::vector<fs::path> &logs,
                 unsigned jobs, std::vector<int> &codes, std::vector<JobTiming> *timings = nullptr) {
  codes.assign(commands.size(), 0);
  if (timings != nullptr) timings->assign(commands.size(), JobTiming{});
  std::atomic<std::size_t> next{0};
  std::atomic<bool> stop{false};
  const auto worker = [&] {
    for (;;) {
      const std::size_t index = next.fetch_add(1);
      if (index >= commands.size() || stop.load()) return;
      const auto started = std::chrono::steady_clock::now();
      segarecomp_cli::ProcessUsage usage;
      codes[index] = run_process(commands[index], logs[index], {}, 0, timings != nullptr ? &usage : nullptr);
      if (timings != nullptr) (*timings)[index] = {true, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count(), usage};  // each worker owns its index: no lock
      if (codes[index] != 0) stop.store(true);
    }
  };
  std::vector<std::thread> pool;
  for (unsigned n = 1; n < jobs; ++n) pool.emplace_back(worker);
  worker();
  for (auto &thread : pool) thread.join();
  for (std::size_t i = 0; i < codes.size(); ++i)
    if (codes[i] != 0) return static_cast<int>(i);
  return -1;
}

// ---- Genesis native program with sound (SEG-032-T008; ADR 0073) ----
//
// One link set: the generated M68K units, the Genesis runtime, the Z80 machine and the sound devices (shared PSG, vendored ymfm
// YM2612 + its C++-runtime shim), the generated Z80 image units and registry, and ONE hook object. The build-time materialization
// pass links the pass hook, the final program the sound hook (or the viewer hook); everything else is the same objects.

using Clock = std::chrono::steady_clock;

std::uint64_t millis_since(Clock::time_point start) {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
}

struct CompileJob {
  fs::path source;
  fs::path object;
  std::vector<std::string> extra;
  bool cxx = false;
  bool native_mod = false;           // SEG-138-T011: a native ABI 2 package unit: compiled with c_native_mod (the SDK headers and the host-owned strict flags ONLY)
  std::string verify_sha256;         // re-hashed immediately before the compile (a staged source must still be the verified payload)
  bool isolated = false;   // a package's provider source: compiled with the SDK include directory ONLY (never the runtime's or the viewer's private headers)
};

// Derives the C++ driver from the C driver when `--cxx` was not given: `<zig> cc ...` -> `<zig> c++ ...`; `cc`, `gcc`, `clang`
// (optionally versioned or `.exe`) -> `c++`, `g++`, `clang++`; any other driver is asked to compile the C++ sources with `-x c++`.
void resolve_cxx(Options &options) {
  if (!options.cxx.empty()) return;
  if (!options.cxx_args_given) options.cxx_args = options.cc_args;
  if (!options.cc_args.empty() && options.cc_args.front() == "cc" && !options.cxx_args_given) {
    options.cxx = options.cc;
    options.cxx_args.front() = "c++";
    return;
  }
  const fs::path cc(options.cc);
  std::string name = cc.filename().string();
  std::string suffix;
  if (name.size() > 4 && name.compare(name.size() - 4, 4, ".exe") == 0) { suffix = ".exe"; name.resize(name.size() - 4); }
  std::string derived;
  if (name == "cc") derived = "c++";
  else if (name == "gcc") derived = "g++";
  else if (name == "clang") derived = "clang++";
  else if (name.size() > 4 && name.compare(0, 4, "gcc-") == 0) derived = "g++" + name.substr(3);
  else if (name.size() > 6 && name.compare(0, 6, "clang-") == 0) derived = "clang++" + name.substr(5);
  else if (name.size() > 4 && name.compare(name.size() - 4, 4, "-gcc") == 0) derived = name.substr(0, name.size() - 3) + "g++";
  else if (name.size() > 3 && name.compare(name.size() - 3, 3, "-cc") == 0) derived = name.substr(0, name.size() - 2) + "c++";
  if (derived.empty()) {  // an unknown driver name: ask the C driver itself to compile the sources as C++
    options.cxx = options.cc;
    if (!options.cxx_args_given) options.cxx_args.insert(options.cxx_args.end(), {"-x", "c++"});
    return;
  }
  options.cxx = (cc.has_parent_path() ? (cc.parent_path() / (derived + suffix)).string() : derived + suffix);
}

// The link driver: the C compiler, or (a program with C++ units: the Luau VM, SEG-137-T007) the C++ driver. `stdcxx_after_objects` is set by the custom C driver fallback, where the C++ runtime library must
// FOLLOW the objects that need it (GNU-style one-pass link order).
std::vector<std::string> link_driver(const Options &options, bool cxx_link, bool &stdcxx_after_objects) {
  std::vector<std::string> command{options.cc};
  command.insert(command.end(), options.cc_args.begin(), options.cc_args.end());
  stdcxx_after_objects = false;
  if (!cxx_link) return command;
  command = {options.cxx};
  for (std::size_t i = 0; i < options.cxx_args.size(); ++i) {
    if (options.cxx_args[i] == "-x" && i + 1 < options.cxx_args.size() && options.cxx_args[i + 1] == "c++") { ++i; command = {options.cc}; command.insert(command.end(), options.cc_args.begin(), options.cc_args.end()); stdcxx_after_objects = true; continue; }
    if (command.front() == options.cxx) command.push_back(options.cxx_args[i]);
  }
  return command;
}

std::optional<std::vector<std::uint8_t>> read_exact(const fs::path &path, std::size_t size) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return std::nullopt;
  std::vector<std::uint8_t> bytes(size + 1);
  in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  if (static_cast<std::size_t>(in.gcount()) != size) return std::nullopt;
  bytes.resize(size);
  return bytes;
}

// GCC's -Wmisleading-indentation is super-linear in the size of a translation unit: on a generated ~800 KB Z80 owner unit it
// costs 4-5x the whole -O0 compile (measured under GCC 13). The generated C is machine-formatted, so the warning cannot say
// anything about it; every other -Wall/-Wextra/-pedantic diagnostic stays enabled. Unknown -Wno- options are ignored by GCC/Clang.
inline const char *const kGeneratedUnitFlag = "-Wno-misleading-indentation";

// SEG-055: the console region the build-time Z80 observation pass runs under. The generated M68K program and the cache identity are
// region-independent and the region is a run-time choice, but the Z80 images (and the M68K path that reaches them) are only OBSERVABLE
// under one console configuration: a Japan-only title observed as the default USA console stops at its own region lockout and never uploads
// its sound driver, so the product would later fail with z80_unknown_image. The pass therefore uses the shared header-region policy
// (segarecomp::genesis_region_hint, the same one the launcher uses for its default selection). Only that ONE region is observed: the
// status JSON names it (`z80.observed_region`) so a consumer can tell when a run-time region differs and Z80 coverage is not established.
std::string genesis_pass_region(const std::vector<std::uint8_t> &rom) { return segarecomp::genesis_region_hint(rom).profile; }

struct GenesisSoundBuild {
  GenesisSoundBuild(const Options &opts, Log &lg) : options(opts), log(lg) {}
  const Options &options;
  Log &log;
  std::string pass_region = "usa";  // SEGARECOMP_GENESIS_REGION of every observation pass (genesis_pass_region)
  fs::path root, runtime, viewer, psg, ym, object_dir, pass_dir, z80_dir;
  std::vector<std::string> c_base, cxx_base, c_isolated, c_native_mod;   // c_isolated: the compiler and the SDK-only flags of a package provider
  unsigned jobs = 1;
  bool play = false;
  // Aggregates (sanitized): the Z80 part of the build.
  std::uint64_t z80_emit_ms = 0, z80_compile_ms = 0, z80_units = 0, z80_generated_bytes = 0, z80_object_bytes = 0;
  std::uint64_t z80_compiled_units = 0, z80_reused_units = 0;
  std::uint64_t z80_prepares = 0;  // Z80 compilation generations (calls of prepare), over every fixed point of the build
  // ADR 0291: what the most recent observation pass reported about the native sound replacement (aggregates only), and the structural-alternative
  // statistics of the most recent Z80 emission.
  struct NativeObservation {
    bool present = false;
    std::string driver, version, fault = "none";
    std::uint64_t commands = 0, sequences = 0, dac_samples = 0, ticks = 0, missed_ticks = 0;
    unsigned activations = 0;
  } native;
  std::size_t alt_images = 0, alt_bytes = 0, alt_entries = 0, alt_forms = 0, alt_dropped = 0;
  std::map<std::string, fs::path> z80_objects;  // unit content hash -> object (reused across iterations)
  std::vector<fs::path> z80_current;            // objects of the most recent preparation
  fs::path pass_executable;
  // The generated M68K units (SEG-028-T005): compiled by content key so an ADR 0049 alias preparation round recompiles only the
  // units its re-emission changed (the same reuse as the Z80 units). The key covers the compile flags, the non-unit files of the
  // shard directory (the shared header and manifest every unit may include) and the unit text.
  std::string runtime_optimize_flag;              // "-O<n>" from --runtime-optimize, or empty
  std::map<std::string, fs::path> m68k_objects;   // content key -> object
  std::vector<fs::path> m68k_pass, m68k_final;    // objects of the current emission: the pass program's and the final program's
  std::uint64_t m68k_compiled_units = 0, m68k_reused_units = 0;
  std::vector<fs::path> pass_runtime;             // pass link set without any generated unit (runtime, devices, pass hook)
  std::string failure_detail;
  std::string failure_stage;       // operation of prepare() that failed: emit, unit-compile, pass-link
  std::string failure_diagnostic;  // bounded tail of the failing compiler/link log

  // The last bounded part of a tool log (diagnostics trail the first error lines; the full text stays in build.log).
  static std::string bounded_log_text(const fs::path &path) {
    constexpr std::size_t kLimit = 600;
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    if (in) text << in.rdbuf();
    std::string out = text.str();
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    if (out.size() > kLimit) out = "..." + out.substr(out.size() - kLimit);
    return out;
  }

  // Runs a batch of compile jobs with the worker pool; logs every command; returns the first failing index or -1.
  int compile(const std::vector<CompileJob> &batch) {
    std::vector<std::vector<std::string>> commands;
    std::vector<fs::path> logs;
    for (const CompileJob &job : batch) {
      if (job.isolated) {   // the provider source is re-hashed immediately before it is compiled (it lives in this build's own folder; nothing may have replaced it since extraction)
        std::ifstream check(job.source, std::ios::binary);
        std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(check)), std::istreambuf_iterator<char>());
        if (segarecomp::sha256_hex(bytes) != options.native_source_sha256) {
          failure_detail = "The provider source changed after it was verified.";
          failure_diagnostic = "PATCH_SOURCE_DIGEST";
          return static_cast<int>(&job - batch.data());
        }
      }
      if (job.native_mod) {   // every staged file of the package (headers included, they are on the include path) must still be the verified payload
        for (const auto &[path, digest] : options.native_mod_units) {
          std::ifstream staged(path, std::ios::binary);
          const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(staged)), std::istreambuf_iterator<char>());
          if (segarecomp::sha256_hex(bytes) != digest) {
            failure_detail = "A native source changed after it was verified.";
            failure_diagnostic = "NATIVE_SOURCE_DIGEST";
            return static_cast<int>(&job - batch.data());
          }
        }
      }
      if (!job.verify_sha256.empty()) {
        std::ifstream check(job.source, std::ios::binary);
        std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(check)), std::istreambuf_iterator<char>());
        if (segarecomp::sha256_hex(bytes) != job.verify_sha256) {
          failure_detail = "A native source changed after it was verified.";
          failure_diagnostic = "NATIVE_SOURCE_DIGEST";
          return static_cast<int>(&job - batch.data());
        }
      }
      auto command = job.native_mod ? c_native_mod : job.isolated ? c_isolated : (job.cxx ? cxx_base : c_base);
      command.insert(command.end(), job.extra.begin(), job.extra.end());
      command.insert(command.end(), {"-c", "-o", job.object.string(), job.source.string()});
      commands.push_back(std::move(command));
      logs.push_back(job.object.string() + ".log");
    }
    std::vector<int> codes;
    std::vector<JobTiming> timings;
    int failed;
    {
      segarecomp_cli::ProfileSpan span(&g_profile, "compile_batch");   // the batch's WALL time; the jobs' own times (concurrent) are recorded below
      const auto batch_started = Clock::now();
      failed = run_compiles(commands, logs, jobs, codes, g_profile.enabled() ? &timings : nullptr);
      if (g_profile.enabled()) {
        g_profile.record_batch_wall(std::chrono::duration<double, std::milli>(Clock::now() - batch_started).count(), jobs, batch.size());
        std::error_code size_ec;
        for (std::size_t i = 0; i < batch.size() && i < timings.size(); ++i) {   // every planned job is recorded: ok, failed, or never started (the batch stopped early)
          segarecomp_cli::BuildProfile::JobResult result;
          result.object = batch[i].object.string();
          result.label = batch[i].source.filename().string();
          result.outcome = (!timings[i].started || codes[i] < 0) ? segarecomp_cli::BuildProfile::JobResult::Outcome::not_started
                           : codes[i] == 0     ? segarecomp_cli::BuildProfile::JobResult::Outcome::compiled
                                               : segarecomp_cli::BuildProfile::JobResult::Outcome::failed;
          result.wall_ms = timings[i].wall_ms;
          result.usage = timings[i].usage;
          result.source_bytes = fs::file_size(batch[i].source, size_ec);
          if (size_ec) result.source_bytes = 0;
          result.object_bytes = result.outcome == segarecomp_cli::BuildProfile::JobResult::Outcome::compiled ? fs::file_size(batch[i].object, size_ec) : 0;
          if (size_ec) result.object_bytes = 0;
          g_profile.record_job(std::move(result));
        }
      }
    }
    for (std::size_t i = 0; i < commands.size(); ++i) {
      std::string joined;
      for (const auto &arg : commands[i]) joined += arg + ' ';
      log.line("$ " + joined);
      log.append_file(logs[i]);
    }
    if (failed >= 0) failure_diagnostic = bounded_log_text(logs[static_cast<std::size_t>(failed)]);
    if (failed >= 0) failure_detail = codes[static_cast<std::size_t>(failed)] < 0 ? "The bundled C compiler could not be started." : "The bundled C compiler reported errors.";
    return failed;
  }

  bool cxx_link = false;   // SEG-137-T007: a program with the Luau VM links with the C++ driver (the platform's C++ runtime; exceptions)
  bool link(const fs::path &executable, const std::vector<fs::path> &objects, bool with_sdl) {
    bool stdcxx_after_objects = false;
    std::vector<std::string> command = link_driver(options, cxx_link, stdcxx_after_objects);
    command.insert(command.end(), {"-o", executable.string()});
    for (const auto &object : objects) command.push_back(object.string());
    if (with_sdl) { const auto sdl3 = segarecomp_cli::sdl3_link_arguments(*options.sdl3_lib, options.output); command.insert(command.end(), sdl3.begin(), sdl3.end()); }
    if (stdcxx_after_objects) command.push_back("-lstdc++");
    command.insert(command.end(), options.link_args.begin(), options.link_args.end());
    const fs::path link_log = object_dir / (executable.filename().string() + ".link.log");
    segarecomp_cli::ProcessUsage link_usage;
    segarecomp_cli::ProfileSpan link_span(&g_profile, "link_exec");
    const auto link_started = Clock::now();
    const int rc = run_process(command, link_log, {}, 0, g_profile.enabled() ? &link_usage : nullptr);
    if (g_profile.enabled()) g_profile.record_link(link_usage, std::chrono::duration<double, std::milli>(Clock::now() - link_started).count());
    log.line("$ (link)");
    log.line("# link target=" + executable.filename().string());
    log.append_file(link_log);
    if (rc != 0) failure_diagnostic = bounded_log_text(link_log);
    return rc == 0;
  }

  static std::string read_text(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    if (in) text << in.rdbuf();
    return text.str();
  }

  // Plans the compile of the generated M68K units of one emission: fills m68k_pass / m68k_final and returns the jobs of the units
  // whose content key is not compiled yet (`fresh` receives their keys). units[0] is the main TU (the only one whose main() calls
  // genesis_runtime_run); the pass program links it with the sound-hook entry, a viewer build's final program with the viewer one.
  std::vector<CompileJob> plan_m68k(const std::vector<fs::path> &units, const fs::path &shard_dir,
                                    std::vector<std::pair<std::string, fs::path>> &fresh) {
    std::error_code ec;
    std::vector<std::string> shard_include;
    if (units.size() > 1 || fs::is_directory(shard_dir, ec)) shard_include = {"-I", shard_dir.string()};
    std::string context;
    if (fs::is_directory(shard_dir, ec)) {
      std::vector<fs::path> shared;
      for (const auto &entry : fs::directory_iterator(shard_dir, ec))
        if (entry.is_regular_file() && entry.path().extension() != ".c") shared.push_back(entry.path());
      std::sort(shared.begin(), shared.end());
      for (const fs::path &file : shared) context += file.filename().string() + '\0' + read_text(file) + '\0';
    }
    m68k_pass.clear();
    m68k_final.clear();
    std::vector<CompileJob> batch;
    const auto plan = [&](const fs::path &source, std::vector<std::string> extra, bool in_pass, bool in_final) {
      extra.push_back(kGeneratedUnitFlag);
      extra.insert(extra.end(), shard_include.begin(), shard_include.end());
      if (!runtime_optimize_flag.empty()) extra.push_back(runtime_optimize_flag);  // the last -O wins over the base flags
      std::string material;
      for (const auto &arg : extra) material += arg + '\0';
      material += context + '\0' + read_text(source);
      const std::string key = segarecomp::sha256_hex(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(material.data()), material.size()));
      const fs::path object = object_dir / ("m68k-" + key.substr(0, 20) + ".o");
      const bool pending = std::any_of(fresh.begin(), fresh.end(), [&](const auto &entry) { return entry.first == key; });
      if (m68k_objects.count(key) != 0 || pending) {
        ++m68k_reused_units;
        if (g_profile.enabled()) { segarecomp_cli::BuildProfile::JobResult reuse; reuse.object = object.string(); reuse.label = source.filename().string(); reuse.outcome = segarecomp_cli::BuildProfile::JobResult::Outcome::reused; g_profile.record_job(std::move(reuse)); }
      } else {
        CompileJob job;
        job.source = source;
        job.object = object;
        job.extra = std::move(extra);
        batch.push_back(std::move(job));
        fresh.emplace_back(key, object);
        ++m68k_compiled_units;
      }
      if (in_pass) m68k_pass.push_back(object);
      if (in_final) m68k_final.push_back(object);
    };
    plan(units[0], {"-Dgenesis_runtime_run=genesis_sound_hook_run"}, true, !play);
    if (play) plan(units[0], {"-Dgenesis_runtime_run=genesis_viewer_hook_run"}, false, true);
    for (std::size_t i = 1; i < units.size(); ++i) plan(units[i], {"-I", units[0].parent_path().string()}, true, true);
    return batch;
  }

  // Removes the M68K objects of superseded emissions (kept-work object directories hold only the final program's objects).
  void prune_m68k() {
    std::error_code ec;
    for (auto it = m68k_objects.begin(); it != m68k_objects.end();) {
      const bool used = std::find(m68k_pass.begin(), m68k_pass.end(), it->second) != m68k_pass.end() ||
                        std::find(m68k_final.begin(), m68k_final.end(), it->second) != m68k_final.end();
      if (used) { ++it; continue; }
      fs::remove(it->second, ec);
      fs::remove(it->second.string() + ".log", ec);
      it = m68k_objects.erase(it);
    }
  }

  // Emits the registry's Z80 C into a fresh directory, compiles only the units not compiled before, relinks the pass program.
  bool prepare(const gz80::Registry &registry) {
    std::error_code ec;
    fs::remove_all(z80_dir, ec);
    gz80::EmitRequest request;
    request.directory = z80_dir;
    request.structural_alternatives = options.z80_alternatives;
    g_profile.count("z80_prepare_iterations");
    ++z80_prepares;
    const auto emit_started = Clock::now();
    const gz80::EmitOutcome emitted = [&] { segarecomp_cli::ProfileSpan span(&g_profile, "z80_emit"); return gz80::emit_registry(registry, request); }();
    z80_emit_ms += millis_since(emit_started);
    alt_images = emitted.alternatives.images_with; alt_bytes = emitted.alternatives.bytes;
    alt_entries = emitted.stats.alternative_entries; alt_forms = emitted.stats.alternative_forms; alt_dropped = emitted.stats.alternative_images_dropped;
    if (!emitted.ok()) { log.line("z80 emit diagnostic: " + emitted.error); failure_detail = "The Z80 image code could not be generated."; failure_stage = "emit"; failure_diagnostic = emitted.error; return false; }
    std::vector<fs::path> sources;
    {
      std::ifstream list(z80_dir / "genesis_z80.units");
      for (std::string line; std::getline(list, line);)
        if (!line.empty()) sources.push_back(z80_dir / line);
    }
    z80_current.clear();
    z80_units = sources.size();
    z80_generated_bytes = 0;
    std::vector<CompileJob> batch;
    std::vector<std::pair<std::string, fs::path>> fresh;
    for (const fs::path &source : sources) {
      std::ifstream in(source, std::ios::binary);
      std::ostringstream text;
      text << in.rdbuf();
      const std::string bytes = text.str();
      z80_generated_bytes += bytes.size();
      const std::string key = segarecomp::sha256_hex(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()));
      const auto known = z80_objects.find(key);
      if (known != z80_objects.end()) {
        z80_current.push_back(known->second);
        ++z80_reused_units;
        if (g_profile.enabled()) { segarecomp_cli::BuildProfile::JobResult reuse; reuse.object = known->second.string(); reuse.label = source.filename().string(); reuse.outcome = segarecomp_cli::BuildProfile::JobResult::Outcome::reused; g_profile.record_job(std::move(reuse)); }
        continue;
      }
      const fs::path object = object_dir / ("z80-" + key.substr(0, 20) + ".o");
      CompileJob job;
      job.source = source;
      job.object = object;
      job.extra = {"-I", z80_dir.string(), kGeneratedUnitFlag};
      batch.push_back(job);
      fresh.emplace_back(key, object);
      z80_current.push_back(object);
    }
    const auto compile_started = Clock::now();
    if (!batch.empty() && compile(batch) >= 0) { failure_stage = "unit-compile"; return false; }
    z80_compile_ms += millis_since(compile_started);
    z80_compiled_units += batch.size();
    for (auto &entry : fresh) z80_objects.emplace(entry.first, entry.second);
    z80_object_bytes = 0;
    for (const fs::path &object : z80_current) z80_object_bytes += fs::file_size(object, ec);
    std::vector<fs::path> objects = m68k_pass;
    objects.insert(objects.end(), pass_runtime.begin(), pass_runtime.end());
    objects.insert(objects.end(), z80_current.begin(), z80_current.end());
    if (!link(pass_executable, objects, false)) { failure_detail = "The native program could not be linked."; failure_stage = "pass-link"; return false; }
    return true;
  }
};

class ProcessPassRunner final : public gz80::PassRunner {
 public:
  explicit ProcessPassRunner(GenesisSoundBuild &build) : build_(build) {}
  bool prepare(const gz80::Registry &registry) override {
    build_.failure_stage.clear();
    build_.failure_diagnostic.clear();
    return build_.prepare(registry);
  }
  bool keep_isolated() override { return keep_isolated_ = true; }
  gz80::PrepareFailure prepare_failure() const override { return {build_.failure_stage, build_.failure_diagnostic}; }

  gz80::PassObservation run() override {
    gz80::PassObservation observed;
    std::error_code ec;
    build_.native = GenesisSoundBuild::NativeObservation{};
    for (const char *name : {"pass.report", "unknown.ram", "unknown.written", "stop.ram"}) fs::remove(build_.pass_dir / name, ec);
    Environment environment{{"SEGARECOMP_MATERIALIZE_DIR", build_.pass_dir.string()},
                            {"SEGARECOMP_MATERIALIZE_FRAMES", std::to_string(gz80::kObservationFrames)}};
    environment.emplace_back("SEGARECOMP_GENESIS_REGION", build_.pass_region);
    if (keep_isolated_) environment.emplace_back("SEGARECOMP_MATERIALIZE_KEEP_ISOLATED", "1");
    if (build_.options.hint_alias_discovery) environment.emplace_back("SEGARECOMP_GENESIS_HINT", "strict");
    const fs::path pass_log = build_.pass_dir / "pass.log";
    const int rc = run_process({build_.pass_executable.string(), "--instruction-budget", std::to_string(gz80::kPassInstructionBudget)},
                               pass_log, environment, gz80::kPassWallSeconds);
    if (rc == kProcessTimedOut) { observed.outcome = gz80::PassOutcome::wall_timeout; return observed; }
    std::ifstream report(build_.pass_dir / "pass.report");
    if (!report) return observed;  // failed: no report
    std::string outcome;
    bool well_formed = true;
    for (std::string line; std::getline(report, line);) {
      std::istringstream in(line);
      std::string key;
      in >> key;
      if (key == "outcome") in >> outcome;
      else if (key == "frames") in >> observed.frames;
      else if (key == "sound_fault") {
        std::string kind;
        gz80::SoundFault fault;
        in >> kind >> fault.epochs >> fault.master_ticks;
        if (!in || (kind != "z80_code_mismatch" && kind != "z80_native_driver_fault") || observed.sound_fault) { well_formed = false; break; }
        fault.native_driver = kind == "z80_native_driver_fault";
        observed.sound_fault = fault;
      }
      else if (key == "sound_recovered") {   // ADR 0376
        std::uint32_t recoveries = 0;
        gz80::SoundFault fault;
        in >> recoveries >> fault.epochs >> fault.master_ticks;
        if (!in || recoveries == 0 || observed.recovered_fault) { well_formed = false; break; }
        observed.recovered_fault = fault;
      }
      else if (key == "native") {   // ADR 0291: aggregates of the native replacement (counts and stable names only)
        GenesisSoundBuild::NativeObservation seen;
        in >> seen.driver >> seen.version >> seen.fault >> seen.commands >> seen.sequences >> seen.dac_samples >> seen.ticks >> seen.missed_ticks >> seen.activations;
        if (!in || build_.native.present) { well_formed = false; break; }
        seen.present = true;
        build_.native = seen;
      }
      else if (key == "epoch") {
        unsigned ordinal = 0;
        std::string hex;
        gz80::PassEpoch epoch;
        in >> ordinal >> hex >> epoch.extents;
        if (!in || hex.size() != 64 || ordinal != observed.epochs.size() + 1) { well_formed = false; break; }
        for (std::size_t i = 0; i < 32; ++i) epoch.signature[i] = static_cast<std::uint8_t>(std::stoul(hex.substr(i * 2, 2), nullptr, 16));
        observed.epochs.push_back(epoch);
      }
    }
    if (!well_formed) { observed.epochs.clear(); return observed; }
    static const std::pair<const char *, gz80::PassOutcome> kNames[] = {
        {"window_complete", gz80::PassOutcome::window_complete}, {"guest_stop", gz80::PassOutcome::guest_stop},
        {"guest_complete", gz80::PassOutcome::guest_complete}, {"unknown_image", gz80::PassOutcome::unknown_image},
        {"budget_exhausted", gz80::PassOutcome::budget_exhausted}, {"z80_code_mismatch", gz80::PassOutcome::z80_code_mismatch},
        {"z80_stop", gz80::PassOutcome::z80_stop}};
    for (const auto &entry : kNames)
      if (outcome == entry.first) observed.outcome = entry.second;
    if (observed.outcome == gz80::PassOutcome::unknown_image) {
      const auto ram = read_exact(build_.pass_dir / "unknown.ram", gz80::kRamBytes);
      const auto written = read_exact(build_.pass_dir / "unknown.written", gz80::kBitmapBytes);
      if (!ram || !written) { observed.outcome = gz80::PassOutcome::failed; return observed; }
      gz80::Epoch snapshot;
      std::copy(ram->begin(), ram->end(), snapshot.ram.begin());
      std::copy(written->begin(), written->end(), snapshot.written.begin());
      observed.unknown = snapshot;
    }
    if (observed.outcome == gz80::PassOutcome::guest_stop) {
      // SEG-028-T005: the private M68K stop record (absent or malformed: the alias preparation reports tool_failure).
      if (const auto record = read_exact(build_.pass_dir / "stop.ram", m68k_alias::kStopRecordBytes))
        observed.guest_stop = m68k_alias::parse_stop_record(*record);
      fs::remove(build_.pass_dir / "stop.ram", ec);
    }
    return observed;
  }

 private:
  GenesisSoundBuild &build_;
  bool keep_isolated_ = false;  // ADR 0376
};

// The Genesis M68K side of one build: the image and its reset analysis, and where the generated M68K C is emitted.
struct GenesisM68kRoute {
  const std::vector<std::uint8_t> *rom = nullptr;
  const segarecomp::GenesisResetImageReport *reset = nullptr;
  fs::path source;     // generated.c (single-file emission)
  fs::path shard_dir;  // generated/ (sharded emission)
};

// SEG-031 (ADR 0080): a hybrid plan applies to an emission only when it names exactly that emission's ADR 0049 alias set.
bool admission_applies(const segarecomp::GenesisHybridAdmissionPlan &plan, const std::vector<m68k_alias::CopyAlias> &aliases) {
  if (plan.aliases.size() != aliases.size()) return false;
  for (std::size_t i = 0; i < aliases.size(); ++i)
    if (plan.aliases[i].execution_base != aliases[i].execution || plan.aliases[i].source_base != aliases[i].source ||
        plan.aliases[i].length != aliases[i].length)
      return false;
  return true;
}

// SEG-047 (ADR 0096): the machine-readable `aot_policy` status member: requested policy, effective producer, fallback and a stable
// sanitized reason, plus (when the native producer ran) the model identity and aggregate candidate/admitted metrics. No address, byte or
// per-window datum. Always present, so a consumer never parses text.
std::string sms_aot_policy_json(const Options &options, const Log &log, const std::string &rom_sha256) {
  namespace sms_ml = segarecomp::machine::master_system;
  const sms_ml::AdmissionReport &r = log.sms_admission;
  const bool optimized = options.aot_policy == "optimized";
  const auto ppm = [](unsigned long long n, unsigned long long d) { return d == 0U ? 0ULL : n * 1000000ULL / d; };
  // The launcher reads this flat object without a JSON parser (it ends the object at the first '}'): every string is reduced to a safe alphabet.
  const auto safe = [](const std::string &value) {
    std::string out;
    for (const char c : value)
      out.push_back((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == ':' || c == '/' || c == '(' || c == ')' || c == ',' || c == '+' ? c : '_');
    return out;
  };
  const std::string effective = optimized ? r.effective : std::string("broad");
  std::string json = ",\"aot_policy\":{\"requested\":\"" + options.aot_policy + "\",\"requested_model\":\"" + (optimized ? "d512hp" : "none") +
                     "\",\"effective\":\"" + effective + "\",\"fallback\":" + (optimized && r.fallback ? "true" : "false") + ",\"reason\":\"" +
                     (optimized ? r.reason : std::string("none")) + "\",\"fallback_class\":\"" + (optimized ? std::string(sms_ml::ml_fallback_class(r.reason)) : std::string("none")) +
                     "\",\"model_family\":\"" + (effective == "ml_region_z80" ? "sms_z80_d512hp" : "none") + "\",\"analysis_contract\":\"" +
                     std::string(sms_ml::ml_identity().contract) + "\"";
  if (effective == "ml_region_z80") {
    const sms_ml::MlIdentity &id = sms_ml::ml_identity();
    json += ",\"model\":\"" + std::string(id.ensemble_sha256) + "\",\"artifact_sha256\":\"" + std::string(id.artifact_sha256) +
            "\",\"architecture\":\"" + safe(std::string(id.architecture)) + "\",\"rank_policy\":\"" + safe(std::string(id.rank_policy)) +
            "\",\"schema\":\"" + safe(std::string(id.schema)) + "\",\"cells\":" + std::to_string(r.cells) + ",\"ml_selected\":" +
            std::to_string(r.selected_cells) + ",\"image_offsets\":" + std::to_string(r.image_offsets) + ",\"admitted_offsets\":" +
            std::to_string(r.admitted_offsets) + ",\"selected_ppm\":" + std::to_string(ppm(r.selected_cells, r.cells)) + ",\"admitted_ppm\":" +
            std::to_string(ppm(r.admitted_offsets, r.image_offsets)) + ",\"inference_ms\":" + std::to_string(static_cast<long long>(r.inference_seconds * 1000.0)) +
            ",\"plan_sha256\":\"" + r.plan_sha256 + "\"";
  }
  json += std::string(",\"validator\":\"") + (effective == "ml_region_z80" ? "accepted" : "not_run") + "\"";
  json += ",\"policy_identity\":\"" + sms_ml::sms_aot_policy_identity(options.aot_policy) + "\",\"identity\":\"" +
          sms_ml::sms_aot_build_identity(rom_sha256, options.aot_policy, effective, r.plan_sha256) + "\",\"cache_reuse\":\"none\"";
  return json + "}";
}

std::string aot_policy_json(const Options &options, const Log &log, const std::string &rom_sha256, bool genesis) {
  if (!genesis) return sms_aot_policy_json(options, log, rom_sha256);
  std::map<std::string, std::string> kv;
  {
    std::istringstream tokens(log.admission_line);
    for (std::string token; tokens >> token;) {
      const auto eq = token.find('=');
      if (eq != std::string::npos) kv[token.substr(0, eq)] = token.substr(eq + 1);
    }
  }
  std::string effective = "broad", reason = "none";
  bool fallback = false;
  if (options.aot_policy == "optimized") {
    if (options.admission) {
      effective = log.plan_applied ? "admission_plan" : "broad";
      reason = log.plan_applied ? "exact_plan_precedence" : "plan_alias_set_mismatch";
      fallback = !log.plan_applied;
    }
    else if (kv.count("producer") == 0U) { fallback = true; reason = "no_report"; }
    else { effective = kv["producer"]; fallback = kv["fallback"] == "1"; reason = kv["reason"]; }
  }
  const auto safe = [](const std::string &value) {
    std::string out;
    for (const char c : value) out.push_back((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ? c : '_');
    return out;
  };
  const bool gen2_request = options.aot_policy == "optimized" && options.aot_model == "gen2";
  const auto requested_family = gen2_request ? segarecomp::GenesisMlModelFamily::gen2 : segarecomp::GenesisMlModelFamily::v1;
  const bool ml_effective = effective == "ml_region" || effective == "ml_region_gen2";
  const bool map_effective = effective == segarecomp::genesis_recompilation_map_producer;
  const std::string fallback_class(segarecomp::genesis_ml_fallback_class(reason));
  std::string json = ",\"aot_policy\":{\"requested\":\"" + options.aot_policy + "\",\"requested_model\":\"" +
                     (options.aot_policy == "optimized" ? options.aot_model : std::string("none")) + "\",\"effective\":\"" + safe(effective) +
                     "\",\"fallback\":" + (fallback ? "true" : "false") + ",\"reason\":\"" + safe(reason) + "\",\"fallback_class\":\"" +
                     fallback_class + "\",\"model_family\":\"" + (ml_effective ? (effective == "ml_region_gen2" ? "gen2" : "v1") : "none") +
                     "\",\"analysis_contract\":\"" + std::string(segarecomp::genesis_admission_analysis_contract) + "\"";
  if (ml_effective) {
    const auto number = [&kv, &safe](const char *key) { return kv.count(key) != 0U ? safe(kv[key]) : std::string("0"); };
    const bool v1 = effective == "ml_region";
    json += ",\"model\":\"" + safe(kv["model"]) + "\",\"schema_sha256\":\"" + safe(kv["schema"]) + "\"";
    if (!v1)
      json += ",\"token_contract_sha256\":\"" + safe(kv["token_contract"]) + "\",\"rank_policy\":\"" + safe(kv["rank_policy"]) +
              "\",\"rank_plan_sha256\":\"" + safe(kv["rank_plan"]) + "\",\"weight_table_sha256\":\"" + safe(kv["weights"]) + "\"";
    const char *unit_keys_v1[] = {"windows", "ml_selected", "seed_windows", "universe", "k0", "k", "pruned", "rounds"};
    const char *unit_keys_gen2[] = {"cells", "ml_selected", "seed_cells", "universe", "k0", "k", "pruned", "rounds"};
    for (const char *key : v1 ? unit_keys_v1 : unit_keys_gen2) json += std::string(",\"") + key + "\":" + number(key);
    // Selected fraction of the decision units and admitted fraction of the broad universe, in parts per million (integers: no float text).
    const auto ppm = [&kv](const char *num, const char *den) {
      const unsigned long long n = std::strtoull(kv[num].c_str(), nullptr, 10), d = std::strtoull(kv[den].c_str(), nullptr, 10);
      return d == 0U ? 0ULL : n * 1000000ULL / d;
    };
    json += ",\"selected_ppm\":" + std::to_string(ppm("ml_selected", v1 ? "windows" : "cells")) + ",\"admitted_ppm\":" + std::to_string(ppm("k", "universe"));
    json += ",\"k_sha256\":\"" + safe(kv["k_sha256"]) + "\"";
    if (kv.count("closure") != 0U)  // SEG-122-T010: K is the closure of the proposal (RAM-thunk emission); aggregates only
      json += ",\"region_closure\":\"" + safe(kv["closure"]) + "\",\"added\":" + number("added") + ",\"roots_added\":" + number("roots_added") + ",\"ram_thunks\":" + number("thunks");
  }
  if (map_effective) {   // ADR 0383: counts and digests only
    for (const auto &[key, name] : {std::pair{"map", "map_sha256"}, std::pair{"k_sha256", "k_sha256"}}) json += std::string(",\"") + name + "\":\"" + safe(kv[key]) + "\"";
    for (const char *key : {"roots", "hook_roots", "open_ends", "changed_roots", "universe", "k0", "k", "added", "rounds"}) json += std::string(",\"") + key + "\":" + safe(kv[key]);
    const unsigned long long k = std::strtoull(kv["k"].c_str(), nullptr, 10), all = std::strtoull(kv["universe"].c_str(), nullptr, 10);
    json += ",\"admitted_ppm\":" + std::to_string(all == 0U ? 0ULL : k * 1000000ULL / all);
  }
  json += ",\"validator\":\"" + (ml_effective ? safe(kv["validator"]) : (kv.count("validator") != 0U ? safe(kv["validator"]) : std::string("not_run"))) + "\"";
  // Stable compatibility identity (ADR 0103): a pure function of the image, the requested policy/model, the effective producer and the admitted set.
  // Compatibility and Optimized builds never share an identity, a gen2 request never aliases a v1 one, and a fallback never aliases an ML build.
  const std::string identity = segarecomp::genesis_aot_build_identity(
      {rom_sha256, options.aot_policy, requested_family, safe(effective), ml_effective || map_effective ? safe(kv["k_sha256"]) : std::string()});
  json += ",\"policy_identity\":\"" + segarecomp::genesis_aot_policy_identity(options.aot_policy, requested_family) + "\",\"identity\":\"" + identity +
          "\",\"cache_reuse\":\"none\"";
  return json + "}";
}

// The existing M68K emit route, in-process (`emit-general-startup-bridge-c --reset-entry --immutable-rom-aot`), plus one
// `--immutable-copy-alias` per ADR 0049 descriptor. Replaces the previous emission; fills `units` from the emitted manifest. False:
// the emitter rejected the request.
bool emit_genesis_m68k(const Options &options, Log &log, const std::string &sha, const GenesisM68kRoute &route,
                       const std::vector<m68k_alias::CopyAlias> &aliases, const std::vector<m68k_alias::RamThunk> &thunks,
                       std::vector<fs::path> &units) {
  segarecomp_cli::ProfileSpan profile_span(&g_profile, "m68k_emit");
  g_profile.count("m68k_emissions");
  std::error_code ec;
  fs::remove(route.source, ec);
  fs::remove_all(route.shard_dir, ec);
  units.clear();
  const fs::path hints = options.runtime_dir / "compat" / (sha + ".json");
  std::vector<std::string> emit_args{"segarecomp", "emit-general-startup-bridge-c", "--rom", options.rom.string(),
                                     "--reset-entry", "--rom-sha256", sha, "--immutable-rom-aot"};
  if (options.mapper == "lock_on") emit_args.push_back("--genesis-lock-on");  // ADR 0268 (validated in the analyze stage)
  if (!options.hook_plan_file.empty()) emit_args.insert(emit_args.end(), {"--function-hooks", options.hook_plan_file.string()});   // SEG-138-T012
  log.hook_rejection.clear();
  for (const m68k_alias::CopyAlias &alias : aliases) {
    char text[32];
    std::snprintf(text, sizeof(text), "%08x:%08x:%08x", static_cast<unsigned>(alias.execution), static_cast<unsigned>(alias.source),
                  static_cast<unsigned>(alias.length));
    emit_args.insert(emit_args.end(), {"--immutable-copy-alias", text});
  }
  for (const m68k_alias::RamThunk &thunk : thunks) {
    char text[32];
    std::snprintf(text, sizeof(text), "%08x:", static_cast<unsigned>(thunk.execution));
    std::string arg = text;
    for (const std::uint8_t byte : thunk.bytes) { std::snprintf(text, sizeof(text), "%02x", static_cast<unsigned>(byte)); arg += text; }
    emit_args.insert(emit_args.end(), {"--ram-thunk", arg});
  }
  if (fs::is_regular_file(hints, ec)) { emit_args.push_back("--external-hints"); emit_args.push_back(hints.string()); }
  log.plan_applied = false;
  if (options.admission) {
    if (thunks.empty() && admission_applies(*options.admission, aliases)) {
      log.plan_applied = true;
      emit_args.insert(emit_args.end(), {"--immutable-rom-aot-admission", options.admission_plan->string()});
    } else {
      log.line("m68k admission: broad for this emission (the plan's alias set differs)");
    }
  }
  if (options.recompilation_map) {
    emit_args.insert(emit_args.end(), {"--immutable-rom-aot-recompilation-map", options.recompilation_map->string()});
    if (!options.recompilation_map_original.empty()) emit_args.insert(emit_args.end(), {"--immutable-rom-aot-recompilation-map-original", options.recompilation_map_original.string()});
  } else if (options.aot_policy == "optimized" && !options.admission)
    emit_args.push_back(options.aot_model == "gen2" ? "--immutable-rom-aot-ml-gen2-admission" : "--immutable-rom-aot-ml-admission");
  log.admission_line.clear();
  emit_args.insert(emit_args.end(), {"--generated-c-output", route.source.string(), "--generated-c-shard-dir", route.shard_dir.string()});
  std::vector<char *> emit_argv;
  for (auto &arg : emit_args) emit_argv.push_back(arg.data());
  std::ostringstream captured_out, captured_err;
  auto *old_out = std::cout.rdbuf(captured_out.rdbuf());
  auto *old_err = std::cerr.rdbuf(captured_err.rdbuf());
  const int emit_rc = run_cli(static_cast<int>(emit_argv.size()), emit_argv.data());
  std::cout.rdbuf(old_out);
  std::cerr.rdbuf(old_err);
  log.line(captured_out.str().substr(0, 4096));
  log.line(captured_err.str());
  {
    std::istringstream lines(captured_err.str());
    for (std::string line; std::getline(lines, line);)
      if (line.rfind("segarecomp: m68k admission: requested=optimized", 0) == 0) log.admission_line = line;
  }
  if (emit_rc != 0) {
    const std::string err = captured_err.str();   // `/* translation rejected: E_HOOK_...: ... (hook <id>) */`: the stable class survives to the build's diagnostic
    if (const std::size_t at = err.find("translation rejected: E_HOOK_"); at != std::string::npos) {
      std::size_t end = at + 22U;
      while (end < err.size() && (std::isupper(static_cast<unsigned char>(err[end])) != 0 || err[end] == '_')) ++end;
      log.hook_rejection = err.substr(at + 22U, end - at - 22U);
    }
    fs::remove(route.source, ec);
    fs::remove_all(route.shard_dir, ec);
    return false;
  }
  const fs::path manifest = route.shard_dir / "bridge_generated.units";
  if (fs::is_regular_file(manifest, ec)) {
    std::ifstream in(manifest);
    for (std::string line; std::getline(in, line);)
      if (!line.empty()) units.push_back(route.shard_dir / line);
  } else if (fs::is_regular_file(route.source, ec)) {
    units.push_back(route.source);
  }
  return true;
}

bool units_complete(const std::vector<fs::path> &units) {
  return !units.empty() && std::all_of(units.begin(), units.end(), [](const fs::path &p) { return fs::is_regular_file(p); });
}

// Sanitized provenance JSON of the M68K executable images of the program built with `aliases` (counts only). nullopt: the program
// or one descriptor is not accepted.
std::optional<std::string> genesis_m68k_images_json(const GenesisM68kRoute &route, const std::vector<m68k_alias::CopyAlias> &aliases,
                         const std::vector<m68k_alias::RamThunk> &thunks) {
  auto program = segarecomp::make_genesis_reset_bridge_startup_program(*route.rom, *route.reset, std::nullopt);
  if (!program || !segarecomp::apply_genesis_immutable_rom_aot(*program)) return std::nullopt;
  for (const m68k_alias::CopyAlias &alias : aliases)
    if (!segarecomp::apply_genesis_immutable_copy_alias(*program, alias.execution, alias.source, alias.length)) return std::nullopt;
  for (const m68k_alias::RamThunk &thunk : thunks)
    if (!segarecomp::apply_genesis_materialized_ram_thunk(*program, thunk.execution, thunk.bytes)) return std::nullopt;
  const auto images = segarecomp::genesis_m68k_executable_images(*program);
  if (!images) return std::nullopt;
  return segarecomp::format_image_provenance_json(segarecomp::count_image_provenance(images->set));
}

std::string alias_preparation_json(const m68k_alias::Summary &prep) {
  std::uint64_t thunk_bytes = 0;
  for (const m68k_alias::RamThunk &thunk : prep.thunks) thunk_bytes += thunk.bytes.size();
  return "{\"rounds\":" + std::to_string(prep.rounds) + ",\"aliases\":" + std::to_string(prep.aliases.size()) + ",\"alias_bytes\":" +
         std::to_string(prep.alias_bytes()) +
         (prep.thunks.empty() ? std::string() : ",\"ram_thunks\":" + std::to_string(prep.thunks.size()) + ",\"ram_thunk_bytes\":" +
                                                    std::to_string(thunk_bytes)) + ",\"termination\":\"" + m68k_alias::termination_name(prep.termination) + "\"}";
}

// ---- ADR 0291: the verified native sound replacement -------------------------------------------------------------------------------------
// The catalog (runtime/gems_driver_catalog.inc) is the single source of truth shared with the C runtime: this reads the same macro lines.
struct VerifiedImage {
  std::string driver, version, verification, signature;
};

// One native replacement family: its catalog, the header that carries its implementation version, its source and the compile-time selector. The automatic policy
// consults the families in this order (GEMS first: its precedence is unchanged); only one replacement may serve a program.
struct NativeFamily {
  const char *name, *catalog, *header, *source, *define, *image_macro, *revision_macro, *version_macro, *object;
};
constexpr NativeFamily kNativeFamilies[] = {
    {"gems", "gems_driver_catalog.inc", "gems_native.h", "gems_native.c", "-DSEGARECOMP_NATIVE_SOUND_GEMS=1", "GEMS_VERIFIED_IMAGE(", "GEMS_CATALOG_REVISION(",
     "#define GEMS_NATIVE_IMPLEMENTATION_VERSION ", "rt-gems_native"},
    {"krisalis", "krisalis_driver_catalog.inc", "krisalis_native.h", "krisalis_native.c", "-DSEGARECOMP_NATIVE_SOUND_KRISALIS=1", "KRISALIS_VERIFIED_IMAGE(",
     "KRISALIS_CATALOG_REVISION(", "#define KRISALIS_NATIVE_IMPLEMENTATION_VERSION ", "rt-krisalis_native"},
};

const NativeFamily *native_family(const std::string &name) {
  for (const NativeFamily &family : kNativeFamilies)
    if (name == family.name) return &family;
  return nullptr;
}

std::vector<VerifiedImage> read_verified_images(const fs::path &catalog, const NativeFamily &family) {
  std::vector<VerifiedImage> images;
  std::ifstream in(catalog);
  for (std::string line; std::getline(in, line);) {
    if (line.rfind(family.image_macro, 0) != 0) continue;
    std::vector<std::string> fields;
    for (std::size_t at = 0; (at = line.find('"', at)) != std::string::npos;) {
      const std::size_t end = line.find('"', at + 1);
      if (end == std::string::npos) break;
      fields.push_back(line.substr(at + 1, end - at - 1));
      at = end + 1;
    }
    if (fields.size() == 4 && fields[3].size() == 64) images.push_back({fields[0], fields[1], fields[2], fields[3]});
  }
  return images;
}

// The catalog's revision (<FAMILY>_CATALOG_REVISION(n)): part of the build's audio identity, so a changed set of verified images or of their evidence can never be mistaken for the old one.
unsigned read_catalog_revision(const fs::path &catalog, const NativeFamily &family) {
  std::ifstream in(catalog);
  for (std::string line; std::getline(in, line);) {
    const std::string key = family.revision_macro;
    if (line.rfind(key, 0) == 0) return static_cast<unsigned>(std::strtoul(line.c_str() + key.size(), nullptr, 10));
  }
  return 0;
}

unsigned read_native_implementation_version(const fs::path &header, const NativeFamily &family) {
  std::ifstream in(header);
  for (std::string line; std::getline(in, line);) {
    const std::string key = family.version_macro;
    if (line.rfind(key, 0) == 0) return static_cast<unsigned>(std::strtoul(line.c_str() + key.size(), nullptr, 10));
  }
  return 0;
}

// Returned by build_genesis_program in the automatic mode when its first pass produced the evidence that selects the native replacement; the caller runs the one second pass.
constexpr int kRetryWithNativeSound = 1000;
// Returned in the automatic mode when the first pass isolated the sound CPU by a structural code mismatch, no verified replacement applies, and the structural alternatives were not yet compiled.
constexpr int kRetryWithStructuralAlternatives = 1001;

// The machine-readable record of the audio implementation of THIS executable (status.json `audio_implementation`). Every value is a build fact:
// what was requested, what was compiled in, how the driver identity was established, what the build's own start-up run observed. It never says
// that a play session sounded right.
struct AudioRecord {
  std::string requested = "auto", kind = "original_z80_aot";
  std::string reason = "original_supported";   // why this implementation: original_supported | no_verified_replacement | original_aot_failure_verified_replacement | developer_override
  bool automatic = true;                       // false for a developer override (--sound-driver original|gems)
  unsigned catalog_revision = 0;
  bool replacement_available = false;          // a verified replacement exists for an uploaded image (whether or not it was selected)
  std::string driver, version, verification, signature_prefix;
  unsigned implementation_version = 0;
  std::size_t native_images = 0, original_images = 0;
  std::size_t structural_candidates = 0;   // exact static code-write candidates of the replaced image
  bool analysed = false;
};

std::string audio_implementation_json(const Options &options, const GenesisSoundBuild &build, const AudioRecord &record, const std::optional<gz80::SoundFault> &fault) {
  std::ostringstream out;
  const bool native = record.kind == "native_driver";
  out << ",\"audio_implementation\":{\"schema\":2,\"requested\":\"" << record.requested << "\",\"kind\":\"" << record.kind << "\",\"selection\":\""
      << (record.automatic ? "automatic" : "developer_override") << "\",\"reason\":\"" << record.reason << "\",\"catalog_revision\":" << record.catalog_revision
      << ",\"native_implementation_version\":" << record.implementation_version << ",\"replacement_available\":" << (record.replacement_available ? "true" : "false")
      << ",\"save_states\":\"supported\"";
  if (native) {
    out << ",\"driver\":\"" << record.driver << "\",\"version\":\"" << (record.version.empty() ? "unknown" : record.version)
        << "\",\"version_evidence\":\"" << (record.driver == "krisalis" ? "published_code_identity" : "address_map_and_tables") << "\",\"implementation_version\":" << record.implementation_version
        << ",\"coverage\":\"complete\",\"verification\":\"" << record.verification << "\",\"identity\":\"" << record.signature_prefix
        << "\",\"native_images\":" << record.native_images << ",\"original_images\":" << record.original_images;
    if (record.analysed) out << ",\"original_driver_rewrites_own_code\":" << (record.structural_candidates > 0 ? "true" : "false") << ",\"static_code_write_candidates\":" << record.structural_candidates;
    if (options.sound_auto_evidence.present)
      out << ",\"original_aot\":{\"outcome\":\"" << options.sound_auto_evidence.original_outcome << "\",\"fault_frame\":" << options.sound_auto_evidence.fault_frame << "}";
    out << ",\"audio_status\":\"" << (fault ? "degraded" : "supported") << "\"";
    out << ",\"observed\":{\"window_frames\":" << gz80::kObservationFrames << ",\"fault\":\"" << (build.native.present ? build.native.fault : "none")
        << "\",\"commands\":" << build.native.commands << ",\"sequences\":" << build.native.sequences << ",\"dac_samples\":" << build.native.dac_samples
        << ",\"ticks\":" << build.native.ticks << "}";
  } else {
    out << ",\"audio_status\":\"" << (fault ? "degraded" : "supported") << "\"";
    if (fault) out << ",\"degraded_reason\":\"structural_code_mismatch\"";
    if ((options.sound_alt_second_pass || options.sound_alt_skipped) && options.sound_auto_evidence.present)   // the first pass's failure that selected the alternatives (a build whose second pass failed to build has none)
      out << ",\"original_aot\":{\"outcome\":\"" << options.sound_auto_evidence.original_outcome << "\",\"fault_frame\":" << options.sound_auto_evidence.fault_frame << "}";
    out << ",\"structural_alternatives\":{\"requested\":" << (options.z80_alternatives ? "true" : "false") << ",\"images\":" << build.alt_images << ",\"bytes\":" << build.alt_bytes
        << ",\"entries\":" << build.alt_entries << ",\"forms\":" << build.alt_forms << ",\"images_dropped\":" << build.alt_dropped
        << (options.sound_alt_skipped ? ",\"second_pass\":\"skipped_no_admissible_forms\"" : "") << "}";
  }
  out << "}";
  return out.str();
}

// Builds the Genesis program. Returns 0 and fills `executable`, or the process exit code after recording the failure.
// `units` is the generate stage's (alias-less) M68K emission; `m68k_images` the sanitized provenance JSON of its executable images.
//
// SEG-028-T005 (ADR 0077, ADR 0049, ADR 0076): after the Z80 fixed point converges, the build-time ADR 0049 alias preparation runs.
// SEG-145-T008: the declared command/event mappings of the granted audio capabilities, one row per (mapping, value) (kind 1 command, 2 event: GENESIS_MOD_AUDIO_*). Names are validated manifest tokens. A package
// without such rows writes nothing, so its artifact is unchanged.
void write_audio_rows(Options &options, std::ostringstream &c, const segarecomp::mod::Manifest &manifest, const std::vector<std::string> &granted) {
  const auto has = [&](const char *name) { return std::find(granted.begin(), granted.end(), name) != granted.end(); };
  std::ostringstream rows;
  std::size_t count = 0;
  for (const segarecomp::mod::Mapping &mapping : manifest.mappings) {
    const bool command = mapping.kind == "command" && has("audio.command.send"), event = mapping.kind == "event" && has("audio.event.read");
    if ((!command && !event) || !segarecomp::mod::audio_mapping_servable(*segarecomp::mod::find_adapter("genesis"), mapping)) continue;   // a row carries no space: an unservable mapping must never reach the runtime
    for (const auto &value : mapping.values)
      ++count, rows << "\n  {\"" << mapping.id << "\", \"" << value.first << "\", " << (command ? 1 : 2) << "UL, " << mapping.offset << "UL, " << mapping.width << "UL, " << value.second << "UL},";
  }
  options.mod_audio = count != 0;
  if (count == 0) return;
  c << "struct segarecomp_mod_audio_row { const char *mapping; const char *name; unsigned long kind, offset, width, value; };\n";
  c << "const unsigned long segarecomp_mod_audio_count = " << count << "UL;\nconst struct segarecomp_mod_audio_row segarecomp_mod_audio[] = {" << rows.str() << "\n  {0, 0, 0, 0, 0, 0}};\n";
}

// SEG-137-T007: `luau_artifact.c`, the verified compiled scripts as constants of the played program, bound to the package identity, the bytecode digest and the capabilities the live path grants.
bool write_luau_artifact(Options &options, const std::vector<std::uint8_t> &stored, const segarecomp::mod::Manifest &manifest, const std::vector<std::string> &granted,
                         const std::vector<segarecomp::mod::MemoryRange> &ranges = {}) {
  std::error_code ec;
  const fs::path dir = options.output / "luau";
  fs::create_directories(dir, ec);
  if (ec) return false;
  std::string caps;
  for (const std::string &c : granted) caps += (caps.empty() ? "" : ",") + c;
  std::ostringstream c;
  c << "/* GENERATED by `segarecomp build --luau-package` (SEG-137-T007) from a verified package; do not edit. */\n#include <stddef.h>\n\n";
  if (options.luau_scheduled) c << "#define SEGARECOMP_GEN_SPACE_WORK_RAM 1UL   /* SEGA_GEN_SPACE_M68K_WORK_RAM (platforms/genesis/sdk/segarecomp_mod_genesis.h) */\n\n";
  c << "const unsigned long segarecomp_luau_artifact_size = " << stored.size() << "UL;\nconst unsigned char segarecomp_luau_artifact[] = {";
  for (std::size_t i = 0; i < stored.size(); ++i) c << (i % 24 == 0 ? "\n  " : "") << static_cast<unsigned>(stored[i]) << ",";
  c << "0};\n";
  c << "const char segarecomp_luau_identity[] = \"" << options.luau_identity << "\";\nconst char segarecomp_luau_bytecode_digest[] = \"" << options.luau_bytecode_digest << "\";\n";
  c << "const char segarecomp_luau_capabilities[] = \"" << caps << "\";\nconst char segarecomp_luau_mod_id[] = \"" << manifest.id << "\";\n";
  c << "const unsigned long segarecomp_luau_memory_bytes = " << manifest.luau_memory_bytes << "UL, segarecomp_luau_budget_units = " << manifest.luau_budget_units << "UL;\n";
  if (options.luau_scheduled) {   // SEG-138-T009 (ADR 0300): what the scheduler needs besides the scripts; the ranges are the manifest's declaration for the EXACT source revision (space 1 = SEGA_GEN_SPACE_M68K_WORK_RAM, modes 1 read 2 write)
    c << "const char segarecomp_mod_effective_sha256[] = \"" << options.luau_effective_sha256 << "\";\nconst unsigned long segarecomp_mod_state_schema = " << manifest.state_schema << "UL;\n";
    c << "const unsigned long segarecomp_mod_range_count = " << ranges.size() << "UL;\nconst unsigned long segarecomp_mod_ranges[][4] = {";
    for (const auto &r : ranges) c << "\n  {SEGARECOMP_GEN_SPACE_WORK_RAM, " << r.offset << "UL, " << r.length << "UL, " << (r.access == "read" ? 1 : r.access == "write" ? 2 : 3) << "UL},";
    c << "\n  {0, 0, 0, 0}};\n";
    write_audio_rows(options, c, manifest, granted);
  }
  options.luau_artifact_source = dir / "luau_artifact.c";
  std::ofstream out(options.luau_artifact_source, std::ios::binary | std::ios::trunc);
  out << c.str();
  out.flush();
  options.luau_capabilities = caps;
  return static_cast<bool>(out);
}

// SEG-138-T011 (ADR 0305): `native_artifact.c`, the constants the native scheduled-mod seam needs (the Luau artifact's counterpart without scripts): identity, capabilities (names and the required/optional bitsets by catalogue id),
// state schema and the declared ranges of the exact source revision.
bool write_native_artifact(Options &options, const segarecomp::mod::Package &package, const segarecomp::mod::Manifest &manifest, const std::vector<std::string> &granted, const std::vector<segarecomp::mod::MemoryRange> &ranges,
                           const std::vector<std::uint8_t> &effective_image) {
  std::error_code ec;
  fs::create_directories(options.native_mod_dir, ec);
  if (ec) return false;
  std::string caps;
  for (const std::string &c : granted) caps += (caps.empty() ? "" : ",") + c;
  unsigned long long required[2] = {0, 0}, optional[2] = {0, 0};
  const auto in = [&](const std::vector<std::string> &names, const std::string &name) { return std::find(names.begin(), names.end(), name) != names.end(); };
  for (const std::string &name : granted) {
    const segarecomp::mod::CapabilityInfo *info = segarecomp::mod::find_capability(name);
    if (info == nullptr) return false;
    (in(manifest.capabilities, name) ? required : optional)[info->id / 64U] |= 1ULL << (info->id % 64U);
  }
  std::ostringstream c;
  c << "/* GENERATED by `segarecomp build --native-package` (SEG-138-T011) from a verified package; do not edit. */\n#include <stddef.h>\n\n#define SEGARECOMP_GEN_SPACE_WORK_RAM 1UL   /* SEGA_GEN_SPACE_M68K_WORK_RAM */\n#define SEGARECOMP_GEN_SPACE_ROM 2UL   /* SEGA_GEN_SPACE_M68K_ROM (ADR 0321) */\n\n";
  c << "const char segarecomp_mod_identity[] = \"" << options.native_identity << "\";\nconst char segarecomp_mod_capabilities[] = \"" << caps << "\";\nconst char segarecomp_mod_id[] = \"" << manifest.id << "\";\n";
  c << "const unsigned long long segarecomp_mod_caps_required[2] = {" << required[0] << "ULL, " << required[1] << "ULL}, segarecomp_mod_caps_optional[2] = {" << optional[0] << "ULL, " << optional[1] << "ULL};\n";
  c << "const char segarecomp_mod_effective_sha256[] = \"" << options.luau_effective_sha256 << "\";\nconst unsigned long segarecomp_mod_state_schema = " << manifest.state_schema << "UL;\n";
  c << "const unsigned long segarecomp_mod_range_count = " << ranges.size() << "UL;\nconst unsigned long segarecomp_mod_ranges[][4] = {";
  for (const auto &r : ranges) c << "\n  {" << (r.space == "m68k.rom" ? "SEGARECOMP_GEN_SPACE_ROM" : "SEGARECOMP_GEN_SPACE_WORK_RAM") << ", " << r.offset << "UL, " << r.length << "UL, " << (r.access == "read" ? 1 : r.access == "write" ? 2 : 3) << "UL},";
  c << "\n  {0, 0, 0, 0}};\n";
  {   // ADR 0321: exactly the declared m68k.rom ranges of the EFFECTIVE image, concatenated in range order (a byte outside every range is not emitted). The caller has verified every range lies inside the image.
    std::size_t total = 0;
    std::ostringstream data;
    for (const auto &r : ranges) {
      if (r.space != "m68k.rom") continue;
      for (std::uint32_t i = 0; i < r.length; ++i, ++total) data << (total % 24 == 0 ? "\n  " : "") << static_cast<unsigned>(effective_image.at(static_cast<std::size_t>(r.offset) + i)) << ",";
    }
    c << "const unsigned long segarecomp_mod_rom_data_size = " << total << "UL;\nconst unsigned char segarecomp_mod_rom_data[] = {" << data.str() << "0};\n";
  }
  // SEG-138-T012: the function hooks the provider implements for THIS revision: the generated site id and the hook id its `hook` entry receives (the declaration's index in the canonical, id-sorted manifest order),
  // and the hook phases it registers (bit per SegaModPhase).
  c << "const unsigned long segarecomp_mod_hook_count = " << options.hook_bindings.size() << "UL, segarecomp_mod_hook_phases = " << options.hook_phase_mask << "UL;\n";
  c << "struct segarecomp_mod_hook_binding { const char *id; unsigned long hook_id; };\nconst struct segarecomp_mod_hook_binding segarecomp_mod_hooks[] = {";
  for (const auto &binding : options.hook_bindings) c << "\n  {\"" << binding.first << "\", " << binding.second << "UL},";
  c << "\n  {0, 0}};\n";
  write_audio_rows(options, c, manifest, granted);
  {   // SEG-153-T085 (ADR 0355): the package's declared data assets, served by SegaGenesisFeatures::asset: installed as files under <output>/mod-assets/m0/, described here (never embedded)
    std::size_t count = 0;
    std::error_code ec;
    fs::remove_all(options.output / "mod-assets", ec);
    if (ec || !segarecomp_cli::write_data_assets(package, options.output, "m0")) return false;
    const std::string rows = segarecomp_cli::data_asset_rows(package, "m0", count);
    options.mod_assets = count != 0;
    if (count != 0)
      c << "struct segarecomp_mod_asset_row { const char *path, *file; unsigned long size; const char *sha256; };\nconst unsigned long segarecomp_mod_asset_count = " << count
        << "UL;\nconst struct segarecomp_mod_asset_row segarecomp_mod_assets[] = {" << rows << "\n  {0, 0, 0, 0}};\n";
  }
  options.luau_artifact_source = options.native_mod_dir / "native_artifact.c";
  std::ofstream out(options.luau_artifact_source, std::ios::binary | std::ios::trunc);
  out << c.str();
  out.flush();
  options.luau_capabilities = caps;
  return static_cast<bool>(out);
}

// When the confirmed run ended with an M68K guest stop that a verbatim cartridge copy in work RAM explains, the M68K C is re-emitted
// with the merged immutable-copy aliases, only the changed M68K units are recompiled, the pass program is relinked and the fixed
// point runs again (the Z80 registry is kept: its images are activation-keyed facts already proven by an observed run, and the new
// fixed point re-confirms the program it builds), at most m68k_alias::kMaxRounds times. The final program links the last round's
// M68K units; the last fixed point is its confirming run. Without such a stop no extra round runs and nothing changes.
int build_genesis_program(Options &options, Log &log, const std::string &sha, const GenesisM68kRoute &route, std::vector<fs::path> units,
                          std::string m68k_images, fs::path &executable, std::string &status_extra, bool &sound_degraded, std::string &sound_result) {
  std::error_code ec;
  fs::path platform_dir = options.runtime_dir;
  if (!platform_dir.has_filename()) platform_dir = platform_dir.parent_path();  // tolerate a trailing separator
  GenesisSoundBuild build(options, log);
  const NativeFamily *const native_selected = native_family(options.sound_driver);   // ADR 0291 / 0317: the replacement this pass compiles in (nullptr: the original)
  build.pass_region = genesis_pass_region(*route.rom);
  build.root = platform_dir.parent_path().parent_path();
  build.runtime = options.runtime_dir / "runtime";
  build.viewer = options.runtime_dir / "viewer";
  build.psg = build.root / "libs" / "device" / "sega" / "psg";
  build.ym = build.root / "libs" / "device" / "sega" / "ym2612";
  build.play = options.sdl3_include.has_value();
  build.object_dir = options.output / "obj";
  build.pass_dir = build.object_dir / "pass";
  build.z80_dir = options.output / "generated-z80";
  fs::remove_all(build.object_dir, ec);
  fs::create_directories(build.pass_dir, ec);
  build.jobs = options.jobs != 0 ? options.jobs : std::min(8U, std::max(1U, std::thread::hardware_concurrency()));
  log.line("# compile jobs: " + std::to_string(build.jobs));
  resolve_cxx(options);
  if (!options.runtime_optimize.empty()) build.runtime_optimize_flag = "-O" + options.runtime_optimize;

  const std::string opt = "-O" + options.optimize;
  build.c_base = {options.cc};
  build.c_base.insert(build.c_base.end(), options.cc_args.begin(), options.cc_args.end());
  build.c_base.insert(build.c_base.end(), {"-std=c11", "-Wall", "-Wextra", "-pedantic", opt, "-I", build.runtime.string(),
                                           "-I", build.viewer.string(),
                                           "-I", (build.root / "libs" / "codegen" / "c11" / "include").string(),
                                           "-I", (build.psg / "include").string(), "-I", (build.ym / "include").string(),
                                           "-I", (build.root / "libs" / "viewer" / "include").string()});   // SEG-125: the header-only performance collector (sv_perf.h), used by the headless hook too
  if (build.play)
    build.c_base.insert(build.c_base.end(), {"-I", build.viewer.string(), "-I", (build.root / "libs" / "viewer" / "include").string(), "-I",
                                             (build.root / "libs" / "viewer" / "src").string(), "-I", options.sdl3_include->string()});
  if (!options.set_save_identity.empty()) build.c_base.push_back("-DSEGARECOMP_SET_IDENTITY=\"" + options.set_save_identity + "\"");
  if (!options.native_source.empty()) {
    build.c_isolated = {options.cc};
    build.c_isolated.insert(build.c_isolated.end(), options.cc_args.begin(), options.cc_args.end());
    build.c_isolated.insert(build.c_isolated.end(), {"-std=c11", "-Wall", "-Wextra", "-pedantic", opt, "-I", (options.runtime_dir / "sdk").string()});
  }
  // ADR 0417: a program compiles its mods at its own optimization level (the last -O wins), as the Master System and Sega CD builds do; signed overflow and aliasing keep the meaning the -O0 check gives them.
  if (options.mod_set) {   // ADR 0327: the same host-owned flags; the ABI minor and the include path are each member's own (per job)
    build.c_native_mod = {options.cc};
    build.c_native_mod.insert(build.c_native_mod.end(), options.cc_args.begin(), options.cc_args.end());
    for (const std::string_view flag : segarecomp::mod::kNativeCompileFlags)
      if (flag != "-c") build.c_native_mod.emplace_back(flag);
    build.c_native_mod.insert(build.c_native_mod.end(), {opt, "-fwrapv", "-fno-strict-aliasing", "-DSEGA_MOD_TARGET_PLATFORM=1", "-DSEGA_MOD_TARGET_ABI_MAJOR=2U", "-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()});
  }
  if (options.native_mod) {   // SEG-138-T011: the SAME host-owned flags `mod check` / `mod build` validate with (-c is added per job), the target defines of the package's platform, the SDK headers and the package's own tree
    build.c_native_mod = {options.cc};
    build.c_native_mod.insert(build.c_native_mod.end(), options.cc_args.begin(), options.cc_args.end());
    for (const std::string_view flag : segarecomp::mod::kNativeCompileFlags)
      if (flag != "-c") build.c_native_mod.emplace_back(flag);
    build.c_native_mod.insert(build.c_native_mod.end(), {opt, "-fwrapv", "-fno-strict-aliasing", "-DSEGA_MOD_TARGET_PLATFORM=1", "-DSEGA_MOD_TARGET_ABI_MAJOR=2U", "-DSEGA_MOD_TARGET_ABI_MINOR=" + std::to_string(options.native_abi_minor) + "U", "-I", (options.runtime_dir / "sdk").string(),
                                                         "-I", (build.root / "platforms" / "sdk").string(), "-I", (options.native_mod_dir / "src").string()});
  }
  build.cxx_base = {options.cxx};
  build.cxx_base.insert(build.cxx_base.end(), options.cxx_args.begin(), options.cxx_args.end());
  build.cxx_base.insert(build.cxx_base.end(), {"-std=c++14", "-fno-exceptions", "-fno-rtti", opt, "-I", (build.ym / "include").string()});

  // ---- the stable compile set (compiled once) and the generated M68K units of the generate stage's emission ----
  const fs::path vendor = build.ym / "third_party" / "ymfm";
  std::vector<CompileJob> stable;
  std::vector<fs::path> common, final_only, pass_only;
  const auto add = [&](std::vector<fs::path> &set, const fs::path &source, const std::string &name, std::vector<std::string> extra = {},
                       bool cxx = false) {
    CompileJob job;
    job.source = source;
    job.object = build.object_dir / (name + ".o");
    job.extra = std::move(extra);
    if (!build.runtime_optimize_flag.empty()) job.extra.push_back(build.runtime_optimize_flag);  // the last -O wins over the base flags
    job.cxx = cxx;
    stable.push_back(job);
    set.push_back(job.object);
  };
  const auto seam_flags = [&](std::vector<std::string> flags) {
    if (options.frame_seam) flags.push_back("-DSEGARECOMP_VIEWER_FINAL_FRAME_SEAM=1");
    return flags;
  };
  for (const char *name : {"runtime.c", "z80_machine.c", "genesis_audio.c", "genesis_mixer.c", "genesis_audio_present.c", "genesis_sound.c"})
    add(common, build.runtime / name, std::string("rt-") + std::string(name).substr(0, std::string(name).size() - 2),
        native_selected != nullptr && std::string_view(name) == "genesis_sound.c" ? std::vector<std::string>{native_selected->define} : std::vector<std::string>{});
  if (native_selected != nullptr) add(common, build.runtime / native_selected->source, native_selected->object);   // the replacement exists only in a program that selected it
  add(common, build.psg / "src" / "sn76489.c", "psg");
  add(common, build.ym / "src" / "cxx_runtime_shim.c", "ym-shim");
  for (const char *name : {"ymfm_opn.cpp", "ymfm_adpcm.cpp", "ymfm_ssg.cpp"})
    add(common, vendor / name, std::string("ymfm-") + std::string(name).substr(5, std::string(name).size() - 9),
        {"-w", "-I", vendor.string()}, true);
  add(common, build.ym / "src" / "ym2612.cpp", "ym2612", {"-isystem", vendor.string()}, true);
  add(pass_only, build.runtime / "genesis_materialize_hook.c", "hook-materialize");
  // SEG-137-T007 / SEG-138-T009: the Luau VM, its host API and the stored-artifact reader, compiled as C++20 with exceptions (the VM raises script errors with them) and linked with the platform's C++ runtime.
  const auto add_luau_runtime = [&]() {
    const fs::path luau = build.root / "third_party" / "luau", host = build.root / "libs" / "luau_host" / "src";
    std::vector<std::string> flags{"-std=c++20", "-fexceptions", "-frtti", "-DSEGARECOMP_LUAU_CODEGEN=0", "-DSEGARECOMP_LUAU_PIN=\"" + std::string(segarecomp::luau::compiler_pin()) + "\"",
                                   "-I", (luau / "Common" / "include").string(), "-I", (luau / "Ast" / "include").string(), "-I", (luau / "Bytecode" / "include").string(), "-I", (luau / "Compiler" / "include").string(),
                                   "-I", (luau / "VM" / "include").string(), "-I", (build.root / "libs" / "luau_host" / "include").string(), "-I", host.string(), "-I", (build.root / "libs" / "media" / "include").string(),
                                   "-I", (build.root / "libs" / "core" / "include").string(), "-I", (build.root / "libs" / "viewer" / "include").string(), "-I", (options.runtime_dir / "sdk").string(),
                                   "-I", (build.root / "platforms" / "sdk").string()};
    std::vector<std::string> vm_flags = flags;
    vm_flags.insert(vm_flags.end(), {"-w", "-I", (luau / "VM" / "src").string(), "-I", (luau / "Bytecode" / "src").string()});
    std::vector<fs::path> vm_sources;
    for (const auto &entry : fs::directory_iterator(luau / "VM" / "src", ec)) {
      const std::string name = entry.path().filename().string();
      if (entry.path().extension() == ".cpp" && name != "linit.cpp" && name != "loslib.cpp" && name != "ldblib.cpp" && name != "lcorolib.cpp") vm_sources.push_back(entry.path());   // the libraries the policy does not allow are not compiled
    }
    std::sort(vm_sources.begin(), vm_sources.end());
    for (const fs::path &source : vm_sources) add(final_only, source, "luau-vm-" + source.stem().string(), vm_flags, true);
    for (const char *name : {"luau_vm.cpp", "luau_api.cpp", "luau_stored.cpp"}) add(final_only, host / name, std::string("luau-host-") + std::string(name).substr(0, std::string(name).size() - 4), flags, true);
    add(final_only, build.root / "libs" / "media" / "src" / "sha256.cpp", "luau-sha256", flags, true);
    return flags;
  };
  // SEG-138-T011: what a native-provider program links besides the scheduler: the overlay rules and rasterizer (luau_api.cpp, no VM), the font they draw with, the host adapter, the verified artifact and the package's own units.
  const auto native_mod_cxx_flags = [&]() {
    const fs::path host = build.root / "libs" / "luau_host" / "src";
    return std::vector<std::string>{"-std=c++20", "-fexceptions", "-frtti", "-I", (build.root / "libs" / "luau_host" / "include").string(), "-I", host.string(), "-I", (build.root / "libs" / "media" / "include").string(),
                                    "-I", (build.root / "libs" / "core" / "include").string(), "-I", (build.root / "libs" / "viewer" / "include").string(), "-I", (options.runtime_dir / "sdk").string(),
                                    "-I", (build.root / "platforms" / "sdk").string(), "-I", (build.root / "third_party" / "luau" / "Common" / "include").string(), "-I", (build.root / "third_party" / "luau" / "VM" / "include").string(),
                                    "-I", (build.root / "third_party" / "luau" / "Compiler" / "include").string(), "-I", (build.root / "third_party" / "luau" / "Ast" / "include").string(),
                                    "-I", (build.root / "third_party" / "luau" / "Bytecode" / "include").string(), "-DSEGARECOMP_LUAU_CODEGEN=0", "-DSEGARECOMP_LUAU_PIN=\"" + std::string(segarecomp::luau::compiler_pin()) + "\""};
  };
  const auto add_native_mod_common = [&](const std::vector<std::string> &flags, const std::string &extra_define) {
    add(final_only, build.root / "libs" / "luau_host" / "src" / "luau_api.cpp", "mod-overlay-rules", flags, true);
    add(final_only, build.root / "libs" / "media" / "src" / "sha256.cpp", "mod-sha256", flags, true);
    for (const char *name : {"sv_font.c", "sv_font_data.c"}) {
      if (build.play) continue;   // the viewer foundation already links them
      add(final_only, build.root / "libs" / "viewer" / "src" / name, std::string("sv-") + name, {"-I", (build.root / "libs" / "viewer" / "src").string()});
    }
    add(final_only, build.viewer / "mod_capture.cpp", "mod-native-host", [&] { auto f = flags; f.insert(f.end(), {"-DSEGARECOMP_MOD_NATIVE=1", "-I", build.runtime.string(), "-I", build.viewer.string()}); if (!extra_define.empty()) f.push_back(extra_define); if (!options.hook_plan_file.empty()) f.push_back("-DSEGARECOMP_MOD_HOOKS=1"); if (options.mod_audio) f.push_back("-DSEGARECOMP_MOD_AUDIO=1"); if (options.mod_assets) f.push_back("-DSEGARECOMP_MOD_ASSETS=1"); return f; }(), true);
    add(final_only, build.runtime / "mod_scheduler.c", "mod-scheduler", {"-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()});
    if (!build.play) add(final_only, build.runtime / "genesis_snapshot.c", "genesis-snapshot", {"-DSEGARECOMP_GENESIS_SOUND"});
    add(final_only, options.luau_artifact_source, "mod-native-artifact");
    std::size_t index = 0;
    for (const auto &[path, digest] : options.native_mod_units) {   // every .c unit, in package-path order (the staging order), compiled by the host with its own flags
      if (path.extension() != ".c") continue;
      CompileJob job;
      job.source = path;
      job.object = build.object_dir / ("native-mod-unit" + std::to_string(index++) + ".o");
      job.native_mod = true;
      job.verify_sha256 = digest;
      stable.push_back(job);
      final_only.push_back(job.object);
    }
  };
  // ADR 0327: what a mod-set program links: the Luau VM and phase adapter, the ONE scheduler and the multi-member host adapter, the generated member table and every native member's own units, each compiled with
  // its entry symbol renamed to the member's (two members whose other external symbols collide do not link).
  const auto add_mod_set = [&](const std::string &viewer_define) {
    const std::vector<std::string> flags = add_luau_runtime();
    add(final_only, build.root / "libs" / "luau_host" / "src" / "luau_phase_provider.cpp", "luau-phase-provider", flags, true);
    add(final_only, build.root / "libs" / "media" / "src" / "mod_adapter.cpp", "luau-mod-adapter", flags, true);
    add(final_only, build.viewer / "mod_capture.cpp", "mod-set-host", [&] {
      auto f = flags;
      f.insert(f.end(), {"-DSEGARECOMP_MOD_SET=1", "-I", build.runtime.string(), "-I", build.viewer.string(), "-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()});
      if (!viewer_define.empty()) f.push_back(viewer_define);
      if (!options.hook_plan_file.empty()) f.push_back("-DSEGARECOMP_MOD_HOOKS=1");
      return f;
    }(), true);
    add(final_only, build.runtime / "mod_scheduler.c", "mod-scheduler", {"-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()});
    add(final_only, options.set_artifact, "mod-set-artifact", {"-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()});
    std::size_t index = 0;
    for (const auto &unit : options.set_units) {
      CompileJob job;
      job.source = unit.source;
      job.object = build.object_dir / ("set-mod-unit" + std::to_string(index++) + ".o");
      job.native_mod = true;
      job.verify_sha256 = unit.digest;
      job.extra = {"-DSEGA_MOD_TARGET_ABI_MINOR=" + std::to_string(unit.abi_minor) + "U", "-I", unit.include.string(), "-Dsegarecomp_mod_provider=segarecomp_mod_provider_m" + std::to_string(unit.member)};
      stable.push_back(job);
      final_only.push_back(job.object);
    }
  };
  if (build.play) {
    add(final_only, build.runtime / "vdp_render.c", "vdp-render");
    add(final_only, build.runtime / "virtual_sprite.c", "virtual-sprite");   // SEG-140-T008: the F14 compositor the played program's viewer adapter runs for a provider's virtual sprites
    for (const char *name : {"viewer.c", "viewer_sdl3.c"})
      add(final_only, build.viewer / name, std::string("viewer-") + name,
          [&] {
            std::vector<std::string> f;
            if (std::string_view(name) != "viewer_sdl3.c") return f;
            if (!options.geometry_declaration.empty()) f.push_back("-DSEGARECOMP_GEOMETRY_DECLARATION=\"" + options.geometry_declaration + "\"");
            if (options.mod_set || options.native_mod || (options.luau && options.luau_scheduled)) f.push_back("-DSEGARECOMP_MOD_VIEWER=1");   // ADR 0419: it asks the scheduler's host whether a mod draws on the canvas
            return f;
          }());
    for (const char *name : {"sv_net.c", "sv_rollback.c"})   // ADR 0420: online play
      add(final_only, build.root / "libs" / "viewer" / "src" / name, std::string("sv-") + name);
    add(final_only, build.runtime / "genesis_persistence.c", "genesis-persistence");  // SEG-131: SRAM / EEPROM persistence (plain C11), loaded and committed by the viewer hook
    add(final_only, build.runtime / "genesis_snapshot.c", "genesis-snapshot", {"-DSEGARECOMP_GENESIS_SOUND"});  // SEG-131: whole-machine snapshots (sound build: Z80, PSG, YM2612, mixer)
    add(final_only, build.viewer / "genesis_viewer_state.c", "viewer-state", {"-DSEGARECOMP_GENESIS_SOUND"});  // SEG-131: slot files / rewind behind the shared viewer's state provider
    // SEG-058 (ADR 0120): the shared SDL3 viewer foundation (settings, layout/CRT math, menu model, host, pause pages), strict C11 like the rest.
    for (const char *name : kViewerFoundationSources)
      add(final_only, build.root / "libs" / "viewer" / "src" / name, std::string("sv-") + name);
    if (options.mod_set) {
      add_mod_set("-DSEGARECOMP_MOD_VIEWER=1");
      add(final_only, build.viewer / "viewer_main_hook.c", "viewer-main-hook", seam_flags({"-DSEGARECOMP_GENESIS_SOUND", "-DSEGARECOMP_NATIVE_PROVIDER_CAPS=" + std::to_string(8U | (options.native_frame_state ? 1U : 0U) | (options.native_frame_vdp ? 2U : 0U) | (options.native_scenery ? 4U : 0U)) + "U", "-DSEGARECOMP_MOD_VIEWER=1", "-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()}));
    } else if (options.native_mod) {
      // SEG-138-T011 (ADR 0305): the played program drives a native ABI 2 provider through the SAME scheduler and presenter seam; no Luau VM is linked, only the overlay rasterizer and rules it shares.
      const std::vector<std::string> flags = native_mod_cxx_flags();
      add_native_mod_common(flags, "-DSEGARECOMP_MOD_VIEWER=1");
      add(final_only, build.viewer / "viewer_main_hook.c", "viewer-main-hook", seam_flags({"-DSEGARECOMP_GENESIS_SOUND", "-DSEGARECOMP_NATIVE_PROVIDER_CAPS=" + std::to_string(8U | (options.native_frame_state ? 1U : 0U) | (options.native_frame_vdp ? 2U : 0U) | (options.native_scenery ? 4U : 0U)) + "U", "-DSEGARECOMP_MOD_VIEWER=1", "-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()}));
    } else if (options.luau && options.luau_scheduled) {
      // SEG-138-T010 (ADR 0305): the played program runs the ONE mod scheduler (the headless program's adapter, compiled for the viewer) and presents its render output through the existing provider seam.
      const std::vector<std::string> flags = add_luau_runtime();
      add(final_only, build.root / "libs" / "luau_host" / "src" / "luau_phase_provider.cpp", "luau-phase-provider", flags, true);
      add(final_only, build.root / "libs" / "media" / "src" / "mod_adapter.cpp", "luau-mod-adapter", flags, true);
      add(final_only, build.viewer / "mod_capture.cpp", "mod-viewer", [&] { auto f = flags; f.insert(f.end(), {"-DSEGARECOMP_MOD_VIEWER=1", "-I", build.runtime.string(), "-I", build.viewer.string(), "-I", (options.runtime_dir / "sdk").string()}); if (options.mod_audio) f.push_back("-DSEGARECOMP_MOD_AUDIO=1"); if (options.mod_assets) f.push_back("-DSEGARECOMP_MOD_ASSETS=1"); return f; }(), true);
      add(final_only, build.runtime / "mod_scheduler.c", "mod-scheduler", {"-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()});
      add(final_only, options.luau_artifact_source, "luau-artifact");
      add(final_only, build.viewer / "viewer_main_hook.c", "viewer-main-hook", seam_flags({"-DSEGARECOMP_GENESIS_SOUND", "-DSEGARECOMP_NATIVE_PROVIDER_CAPS=" + std::string(options.native_scenery ? (options.native_frame_state ? "13U" : "12U") : (options.native_frame_state ? "9U" : "8U")), "-DSEGARECOMP_MOD_VIEWER=1", "-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()}));
    } else if (options.luau) {
      // The viewer's existing provider seam (ADR 0267) calls the provider; only the HUD overlay component is requested.
      const std::vector<std::string> flags = add_luau_runtime();
      add(final_only, build.viewer / "luau_provider.cpp", "luau-provider", flags, true);
      add(final_only, options.luau_artifact_source, "luau-artifact");
      add(final_only, build.viewer / "viewer_main_hook.c", "viewer-main-hook", seam_flags({"-DSEGARECOMP_GENESIS_SOUND", "-DSEGARECOMP_NATIVE_PROVIDER_CAPS=8U", "-I", (options.runtime_dir / "sdk").string()}));
    } else if (!options.native_source.empty()) {
      // SEG-124: the provider of the verified package, compiled from the private copy extracted for THIS build and linked into this program only.
      add(final_only, options.native_source, "native-provider");
      stable.back().isolated = true;
      add(final_only, build.viewer / "viewer_main_hook.c", "viewer-main-hook", seam_flags({"-DSEGARECOMP_GENESIS_SOUND", "-DSEGARECOMP_NATIVE_PROVIDER_CAPS=" + std::to_string(options.native_caps) + "U"}));
    } else {
      add(final_only, build.viewer / "viewer_main_hook.c", "viewer-main-hook", seam_flags({"-DSEGARECOMP_GENESIS_SOUND"}));
    }
  } else {
    // SEG-146-T006: --record/--replay checkpoints hash the whole machine (the snapshot container, which also carries a scheduled mod's state when one is attached).
    add(final_only, build.runtime / "genesis_sound_hook.c", "hook-sound",
        options.native_mod || options.luau || options.mod_set ? std::vector<std::string>{"-DSEGARECOMP_SESSION_MACHINE_DIGEST", "-DSEGARECOMP_SESSION_MACHINE_MOD"} : std::vector<std::string>{"-DSEGARECOMP_SESSION_MACHINE_DIGEST"});
    // SEG-068-T007: the sound hook delegates its run loop to the existing headless frame capture when SEGARECOMP_CAPTURE_DIR is
    // set (one guest execution for frames and the sound summary), so the existing renderer/exporter/capture objects are linked.
    add(final_only, build.runtime / "vdp_render.c", "vdp-render");
    add(final_only, build.runtime / "frame_export.c", "frame-export");
    if (options.mod_set) {
      add_mod_set("");
      for (const char *name : {"sv_font.c", "sv_font_data.c"})
        add(final_only, build.root / "libs" / "viewer" / "src" / name, std::string("sv-") + name, {"-I", (build.root / "libs" / "viewer" / "src").string()});
      add(final_only, build.runtime / "genesis_snapshot.c", "genesis-snapshot", {"-DSEGARECOMP_GENESIS_SOUND"});
      add(final_only, build.viewer / "frame_capture.c", "frame-capture", {"-DSEGARECOMP_CAPTURE_MOD=1"});
    } else if (options.native_mod) {
      // SEG-138-T011: the headless program drives the native provider through the same capture seam as a Luau mod.
      const std::vector<std::string> flags = native_mod_cxx_flags();
      add_native_mod_common(flags, "");
      add(final_only, build.viewer / "frame_capture.c", "frame-capture", {"-DSEGARECOMP_CAPTURE_MOD=1"});
    } else if (options.luau) {
      // SEG-138-T009 (ADR 0300): the headless scheduled-mod path. The ONE mod scheduler, the Luau phase adapter, the artifact with the declared ranges and the capture seam that drives them.
      const std::vector<std::string> flags = add_luau_runtime();
      add(final_only, build.root / "libs" / "luau_host" / "src" / "luau_phase_provider.cpp", "luau-phase-provider", flags, true);
      add(final_only, build.root / "libs" / "media" / "src" / "mod_adapter.cpp", "luau-mod-adapter", flags, true);   // the capability catalogue the phase adapter consults
      for (const char *name : {"sv_font.c", "sv_font_data.c"})   // the overlay text font (the rasterizer's only viewer dependency)
        add(final_only, build.root / "libs" / "viewer" / "src" / name, std::string("sv-") + name, {"-I", (build.root / "libs" / "viewer" / "src").string()});
      add(final_only, build.viewer / "mod_capture.cpp", "mod-capture", [&] { auto f = flags; f.insert(f.end(), {"-I", build.runtime.string(), "-I", build.viewer.string()}); if (options.mod_audio) f.push_back("-DSEGARECOMP_MOD_AUDIO=1"); if (options.mod_assets) f.push_back("-DSEGARECOMP_MOD_ASSETS=1"); return f; }(), true);
      add(final_only, build.runtime / "mod_scheduler.c", "mod-scheduler", {"-I", (options.runtime_dir / "sdk").string(), "-I", (build.root / "platforms" / "sdk").string()});
      add(final_only, build.runtime / "genesis_snapshot.c", "genesis-snapshot", {"-DSEGARECOMP_GENESIS_SOUND"});
      add(final_only, options.luau_artifact_source, "luau-artifact");
      add(final_only, build.viewer / "frame_capture.c", "frame-capture", {"-DSEGARECOMP_CAPTURE_MOD=1"});
    } else {
      add(final_only, build.runtime / "genesis_snapshot.c", "genesis-snapshot", {"-DSEGARECOMP_GENESIS_SOUND"});   // SEG-146-T006: the session checkpoint digest
      add(final_only, build.viewer / "frame_capture.c", "frame-capture");
    }
  }
  for (const auto &job : stable)
    if (!fs::is_regular_file(job.source, ec))
      return fail(options, log, sha, "compile", 2, "The Segarecomp runtime files are missing: " + job.source.string());
  std::vector<std::pair<std::string, fs::path>> fresh;
  std::vector<CompileJob> first = build.plan_m68k(units, route.shard_dir, fresh);
  first.insert(first.end(), stable.begin(), stable.end());  // one batch: the generated units first, as before
  if (build.compile(first) >= 0) return fail(options, log, sha, "compile", 3, build.failure_detail);
  for (auto &entry : fresh) build.m68k_objects.emplace(entry.first, entry.second);

  // ---- build-time Z80 image materialization (fixed point) ----
  stage("z80-materialize", "begin");
  build.pass_runtime = common;
  build.pass_runtime.insert(build.pass_runtime.end(), pass_only.begin(), pass_only.end());
  build.pass_executable = build.object_dir / "materialize-pass";
  gz80::Registry registry;
  // ---- ADR 0277: static-first Z80 image production (opt-in). The produced epochs enter the SAME registry before the first emission. ----
  gz80::StaticProduction static_production;
  std::size_t static_images = 0;
  std::uint64_t static_ms = 0;
  if (options.z80_static) {
    segarecomp_cli::ProfileSpan span(&g_profile, "z80_static_produce");
    const auto started = Clock::now();
    static_production = gz80::produce_static_epochs(*route.rom);
    static_images = gz80::preload_registry(registry, static_production);
    static_ms = millis_since(started);
    std::string refusals;
    for (const auto &[refusal, count] : static_production.refusals) refusals += std::string(refusals.empty() ? "" : ",") + gz80::static_refusal_name(refusal) + "=" + std::to_string(count);
    log.line("z80 static: outcome=" + std::string(gz80::static_outcome_name(static_production.outcome)) + " epochs=" + std::to_string(static_production.epochs.size()) +
             " images=" + std::to_string(static_images) + " copy_loops=" + std::to_string(static_production.copy_loops) + " decoder_calls=" +
             std::to_string(static_production.decoder_calls) + " steps=" + std::to_string(static_production.steps) + " ms=" + std::to_string(static_ms) +
             (refusals.empty() ? std::string() : " refusals=" + refusals));
  }
  ProcessPassRunner runner(build);
  std::uint64_t materialize_ms = 0;
  const auto fixed_point = [&] {
    segarecomp_cli::ProfileSpan span(&g_profile, "z80_materialize");   // exclusive time = running the observation programs; its prepare() work is the nested spans
    g_profile.count("materialize_rounds");
    const auto started = Clock::now();
    gz80::MaterializationSummary result = gz80::materialize(registry, runner);
    const std::uint64_t ms = millis_since(started);
    materialize_ms += ms;
    log.line("z80 materialization: outcome=" + std::string(gz80::failure_name(result.failure)) + " images=" +
             std::to_string(registry.images().size()) + " discovery_runs=" + std::to_string(result.discovery_runs) + " runs=" +
             std::to_string(result.total_runs) + " ms=" + std::to_string(ms) +
             (result.ok() ? " end=" + std::string(gz80::pass_outcome_name(result.end)) : std::string()));
    return result;
  };
  // A failed fixed point (of the generate stage's program or of an alias preparation round): typed z80-materialize failure.
  const auto materialize_failed = [&](const gz80::MaterializationSummary &failed, const std::string &prep_extra) {
    const std::string extra = ",\"z80\":{\"outcome\":\"" + std::string(gz80::failure_name(failed.failure)) + "\",\"images\":" +
                              std::to_string(registry.images().size()) + ",\"discovery_runs\":" + std::to_string(failed.discovery_runs) +
                              ",\"runs\":" + std::to_string(failed.total_runs) + "}" + prep_extra;
    const bool compile_failed = failed.failure == gz80::Failure::z80_image_compile_failed;
    const std::string operation = compile_failed && !failed.prepare_failure.stage.empty() ? " stage=" + failed.prepare_failure.stage : "";
    log.line("FAILED (z80-materialize): " + std::string(gz80::failure_name(failed.failure)) + operation);
    if (compile_failed) log.line("z80 prepare failure: stage=" + failed.prepare_failure.stage + " detail=" + failed.prepare_failure.detail);
    write_status(options, sha, "failed", "z80-materialize",
                 compile_failed ? build.failure_detail + (operation.empty() ? "" : " (" + failed.prepare_failure.stage + ")") : "The Z80 sound program could not be materialized.",
                 extra + ",\"diagnostic\":\"" + gz80::failure_name(failed.failure) + "\"");
    std::cout << "@result failed stage=z80-materialize message=" << gz80::failure_name(failed.failure) << operation << std::endl;
    return 4;
  };
  log.line("z80 observation region: " + build.pass_region);  // the single console region the Z80 images are observed under
  gz80::MaterializationSummary summary = fixed_point();
  // ADR 0277: a statically produced registry is a PREDICTION until the bounded verification run agrees with it. The run must activate exactly the
  // produced images, in the produced (first-activation) order; any disagreement - a failed pass, an unactivated image, a different order - discards
  // the whole static registry and the build proceeds with the unchanged fixed point. A contradiction is never relabelled as proof.
  std::string static_fallback = "none";
  std::size_t static_images_kept = static_images;
  if (static_images > 0) {
    std::string contradiction;
    if (!summary.ok()) {
      if (summary.failure != gz80::Failure::z80_image_compile_failed && summary.failure != gz80::Failure::materialization_budget_exhausted)
        contradiction = std::string("pass_failed:") + gz80::failure_name(summary.failure);
    } else if (summary.activation_order.size() != registry.images().size()) {
      contradiction = summary.activation_order.size() < registry.images().size() ? "image_never_activated" : "image_unregistered";
    } else {
      for (std::size_t i = 0; i < registry.images().size(); ++i)
        if (summary.activation_order[i] != registry.images()[i].signature) { contradiction = "activation_order_differs"; break; }
      // An isolated sound CPU (structural mutation) is not verified: the static snapshot differs from the observed one only outside the written
      // extents, which the activation signature cannot see; the RAM-backed guard may then fault on carry-over bytes the Z80 itself wrote, or a
      // static image may be one the legacy fixed point never registers. The legacy registry is the only reference for such a run.
      if (contradiction.empty() && (summary.sound_fault || summary.recovered_fault)) contradiction = "sound_fault_requires_observed_registry";
    }
    if (!contradiction.empty()) {
      log.line("z80 static CONTRADICTED by the verification run (" + contradiction + "): discarding the static registry, running the unchanged fixed point");
      static_fallback = contradiction;
      static_images_kept = 0;
      registry = gz80::Registry{};
      summary = fixed_point();
    }
  }
  if (!summary.ok()) return materialize_failed(summary, "");
  stage("z80-materialize", "done");

  // ---- ADR 0291: the sound implementation. The native replacement is used only when a verified GEMS identity is established by the build itself:
  // "auto": the original AOT's own evidence (its sound CPU isolated by a structural code mismatch) plus a verified catalog identity of an uploaded image selects a second,
  // deterministic pass with the replacement; any other outcome keeps the original and records why. "gems" (developer override) requires the identity; "original" never selects it. ----
  AudioRecord audio_record;
  audio_record.requested = options.sound_auto_second_pass ? "auto" : options.sound_driver;
  audio_record.automatic = options.sound_auto_second_pass || options.sound_driver == "auto";
  // ADR 0317: the record describes the compiled-in replacement; before a replacement is selected it carries GEMS's (the legacy identity, so existing cache keys and records are unchanged).
  const NativeFamily &record_family = native_selected != nullptr ? *native_selected : kNativeFamilies[0];
  audio_record.implementation_version = read_native_implementation_version(build.runtime / record_family.header, record_family);
  audio_record.catalog_revision = read_catalog_revision(build.runtime / record_family.catalog, record_family);
  if (options.sound_driver != "original") {
    // The families this pass may bind: every family in the automatic first pass (GEMS first), only the selected one afterwards or under a developer override.
    struct FamilyMatch {
      const NativeFamily *family = nullptr;
      std::vector<VerifiedImage> catalog;
      const VerifiedImage *first_verified = nullptr;
      const gz80::Image *first_image = nullptr;
      std::size_t native_images = 0, original_images = 0;
      std::string signature_prefix;
    };
    std::vector<FamilyMatch> matches;
    for (const NativeFamily &family : kNativeFamilies) {
      if (native_selected != nullptr && &family != native_selected) continue;
      FamilyMatch match;
      match.family = &family;
      match.catalog = read_verified_images(build.runtime / family.catalog, family);
      for (const auto &image : registry.images()) {
        const std::string hex = gz80::to_hex(image.signature);
        const auto verified = std::find_if(match.catalog.begin(), match.catalog.end(), [&](const VerifiedImage &entry) { return entry.signature == hex; });
        if (verified == match.catalog.end()) { ++match.original_images; continue; }
        if (match.native_images++ == 0) { match.first_verified = &*verified; match.first_image = &image; match.signature_prefix = hex.substr(0, 16); }
      }
      matches.push_back(std::move(match));
    }
    // The family reported for the record and the one a faulting verified image selects: the first (in precedence order) with a verified image.
    FamilyMatch *chosen = &matches.front();
    for (auto &match : matches)
      if (match.native_images != 0) { chosen = &match; break; }
        const VerifiedImage *first_verified = chosen->first_verified;
    const gz80::Image *first_image = chosen->first_image;
    audio_record.native_images = chosen->native_images;
    audio_record.original_images = chosen->original_images;
    audio_record.signature_prefix = chosen->signature_prefix;
    // ADR 0376: a fault that a later upload recovered is no degraded result, but it still selects a replacement when the image it isolated is a verified one.
    std::optional<gz80::SoundFault> selecting_fault = summary.sound_fault;
    std::optional<gz80::Digest> selecting_image = summary.sound_fault_image;
    if (!selecting_fault && summary.recovered_fault && summary.recovered_fault_image &&
        std::any_of(matches.begin(), matches.end(), [&](const FamilyMatch &match) {
          return std::any_of(match.catalog.begin(), match.catalog.end(), [&](const VerifiedImage &entry) { return entry.signature == gz80::to_hex(*summary.recovered_fault_image); });
        })) {
      selecting_fault = summary.recovered_fault;
      selecting_image = summary.recovered_fault_image;
    }
    if (selecting_image && options.sound_driver == "auto") {   // describe (and later analyse) the image that actually faulted when it is a verified one
      const std::string faulting = gz80::to_hex(*selecting_image);
      bool found = false;
      for (auto &match : matches) {
        for (const auto &image : registry.images()) {
          const auto verified = std::find_if(match.catalog.begin(), match.catalog.end(), [&](const VerifiedImage &entry) { return entry.signature == faulting; });
          if (verified != match.catalog.end() && gz80::to_hex(image.signature) == faulting) {
            first_verified = &*verified; first_image = &image; audio_record.signature_prefix = faulting.substr(0, 16); chosen = &match;
            audio_record.native_images = match.native_images; audio_record.original_images = match.original_images;
            found = true;
            break;
          }
        }
        if (found) break;
      }
    }
    audio_record.replacement_available = audio_record.native_images != 0;
    if (first_verified != nullptr) {
      audio_record.driver = first_verified->driver;
      audio_record.version = first_verified->version;
      audio_record.verification = first_verified->verification;
      audio_record.analysed = true;
      audio_record.structural_candidates = gz80::structural_code_write_candidates(*first_image);
      audio_record.implementation_version = read_native_implementation_version(build.runtime / chosen->family->header, *chosen->family);
      audio_record.catalog_revision = read_catalog_revision(build.runtime / chosen->family->catalog, *chosen->family);
    }
    if (options.sound_driver == "auto") {
      // The fault must come from the catalog-qualified image itself: a program with several Z80 images, one of them verified and a different one faulting, is not evidence for it.
      const bool fault_from_verified_image = selecting_image.has_value() && std::any_of(chosen->catalog.begin(), chosen->catalog.end(), [&](const VerifiedImage &entry) {
        return entry.signature == gz80::to_hex(*selecting_image);
      });
      if (selecting_fault && !selecting_fault->native_driver && first_verified != nullptr && fault_from_verified_image) {
        // The evidence: the original AOT of this very game isolated its sound CPU (a structural code mismatch), and the uploaded image is a verified GEMS image.
        options.sound_auto_evidence.present = true;
        options.sound_auto_evidence.original_outcome = "structural_code_mismatch";
        options.sound_auto_evidence.fault_frame = selecting_fault->master_ticks / (3420U * 262U /* NTSC master ticks per frame */);
        options.sound_auto_evidence.static_candidates = audio_record.structural_candidates;
        options.sound_retry_driver = chosen->family->name;
        log.line("sound driver: the original AOT isolated the sound CPU (structural_code_mismatch) and the uploaded image is a verified " + audio_record.driver + " " + audio_record.version +
                 " image: second pass with the native replacement");
        return kRetryWithNativeSound;
      }
      if (summary.sound_fault && !summary.sound_fault->native_driver && !options.z80_alternatives && !options.sound_alt_second_pass && !options.sound_alt_skipped) {
        // ADR 0291 Decision 6: no verified replacement serves the faulting driver. The original driver's own compiled structural alternatives (ADR 0259, static analysis only) may close its
        // self-modification; whether they do is decided by one more deterministic pass whose own start-up run must meet no fault.
        options.sound_auto_evidence.present = true;
        options.sound_auto_evidence.original_outcome = "structural_code_mismatch";
        options.sound_auto_evidence.fault_frame = summary.sound_fault->master_ticks / (3420U * 262U /* NTSC master ticks per frame */);
        // Authoritative pre-check (no new analysis): the very emitter a second pass would use, run on this pass's final registry. Alternatives are decided per image, so zero admissible
        // forms for every registered image means the second pass would emit, compile and observe exactly what this pass did: it is skipped and the degraded result stands.
        // An emitter failure or any form at all is not a reason to skip.
        gz80::EmitRequest probe;
        probe.directory = options.output / "obj" / "z80-alternatives-probe";
        probe.structural_alternatives = true;
        std::error_code probe_ec;
        fs::remove_all(probe.directory, probe_ec);
        const gz80::EmitOutcome probed = gz80::emit_registry(registry, probe);
        fs::remove_all(probe.directory, probe_ec);
        if (probed.ok() && probed.stats.alternative_forms == 0 && probed.stats.alternative_entries == 0 && probed.stats.alternative_images_dropped == 0) {
          options.sound_alt_skipped = true;
          log.line("sound driver: the original AOT isolated the sound CPU (structural_code_mismatch), no verified replacement applies and the structural alternatives of its images are empty: no second pass");
        } else {
          log.line("sound driver: the original AOT isolated the sound CPU (structural_code_mismatch) and no verified replacement applies: second pass with the compiled structural alternatives");
          return kRetryWithStructuralAlternatives;
        }
      }
      if (options.sound_alt_second_pass && !summary.sound_fault) audio_record.reason = "original_with_structural_alternatives";
      else audio_record.reason = summary.sound_fault ? "no_verified_replacement" : "original_supported";
    } else if (native_selected != nullptr) {
      if (audio_record.native_images == 0 || (options.sound_auto_second_pass && !options.sound_auto_evidence.present)) {
        log.line("sound driver: the native replacement was required but no uploaded Z80 image is a verified " + std::string(chosen->family->name) + " image");
        write_status(options, sha, "failed", "sound-driver", "The Z80 sound driver of this game is not a verified " + std::string(chosen->family->name) + " image, so the native replacement was not used.",
                     std::string(",\"audio_implementation\":{\"schema\":2,\"requested\":\"") + audio_record.requested + "\",\"kind\":\"none\",\"selection\":\"" +
                         (audio_record.automatic ? "automatic" : "developer_override") + "\",\"reason\":\"sound_driver_unverified\",\"original_images\":" +
                         std::to_string(audio_record.original_images) + "},\"diagnostic\":\"sound_driver_unverified\"");
        std::cout << "@result failed stage=sound-driver message=sound_driver_unverified" << std::endl;
        return 6;
      }
      audio_record.kind = "native_driver";
      audio_record.reason = options.sound_auto_second_pass ? "original_aot_failure_verified_replacement" : "developer_override";
      log.line("sound driver: native " + audio_record.driver + " " + audio_record.version + " bound to " + std::to_string(audio_record.native_images) + " image(s) (" + audio_record.verification + ")");
    }
  } else {
    audio_record.reason = "developer_override";
  }

  // ---- build-time ADR 0049 alias preparation (SEG-028-T005) ----
  stage("m68k-alias-prepare", "begin");
  const auto observe = [](const gz80::MaterializationSummary &converged) {
    m68k_alias::RoundObservation observed;
    observed.guest_stop = converged.end == gz80::PassOutcome::guest_stop;
    observed.record = converged.guest_stop;
    return observed;
  };
  class Rounds final : public m68k_alias::RoundRunner {
   public:
    std::function<m68k_alias::RoundObservation(const std::vector<m68k_alias::CopyAlias> &, const std::vector<m68k_alias::RamThunk> &, bool &)> body;
    m68k_alias::RoundObservation run_round(const std::vector<m68k_alias::CopyAlias> &aliases, bool &abort) override { return body(aliases, {}, abort); }
    m68k_alias::RoundObservation run_round(const std::vector<m68k_alias::CopyAlias> &aliases, const std::vector<m68k_alias::RamThunk> &thunks,
                                           bool &abort) override { return body(aliases, thunks, abort); }
  } rounds;
  rounds.body = [&](const std::vector<m68k_alias::CopyAlias> &aliases, const std::vector<m68k_alias::RamThunk> &thunks, bool &abort) {
    segarecomp_cli::ProfileSpan round_span(&g_profile, "alias_round");
    g_profile.next_round();   // units compiled from here on belong to a preparation round (repeated work), not the initial build
    g_profile.count("alias_rounds");
    m68k_alias::RoundObservation observed;
    log.line("m68k alias preparation round: aliases=" + std::to_string(aliases.size()) + (thunks.empty() ? std::string() : " ram_thunks=" + std::to_string(thunks.size())));
    if (!emit_genesis_m68k(options, log, sha, route, aliases, thunks, units) || !units_complete(units)) { observed.tool_failure = true; return observed; }
    std::vector<std::pair<std::string, fs::path>> changed;
    const std::vector<CompileJob> batch = build.plan_m68k(units, route.shard_dir, changed);
    if (!batch.empty() && build.compile(batch) >= 0) { observed.tool_failure = true; return observed; }
    for (auto &entry : changed) build.m68k_objects.emplace(entry.first, entry.second);
    gz80::MaterializationSummary next = fixed_point();
    if (!next.ok()) { summary = std::move(next); abort = true; return observed; }
    summary = std::move(next);
    return observe(summary);
  };
  const m68k_alias::Summary prep = m68k_alias::prepare(*route.rom, observe(summary), rounds, m68k_alias::kMaxRounds, segarecomp::genesis_ram_jump_thunk_bytes);
  const std::string prep_json = alias_preparation_json(prep);
  const std::string prep_extra = ",\"m68k_alias_preparation\":" + prep_json;
  log.line("m68k alias preparation: rounds=" + std::to_string(prep.rounds) + " aliases=" + std::to_string(prep.aliases.size()) + (prep.thunks.empty() ? std::string() : " ram_thunks=" + std::to_string(prep.thunks.size())) +
           " alias_bytes=" + std::to_string(prep.alias_bytes()) + " termination=" + m68k_alias::termination_name(prep.termination) +
           (prep.aborted ? " (round fixed point failed)" : ""));
  if (prep.aborted) return materialize_failed(summary, prep_extra);
  std::optional<std::string> alias_images;
  if (!m68k_alias::incomplete(prep.termination) && (!prep.aliases.empty() || !prep.thunks.empty())) {
    alias_images = genesis_m68k_images_json(route, prep.aliases, prep.thunks);
    if (!alias_images) log.line("m68k alias preparation: the accepted aliases do not form a valid executable-image set");
  }
  if (m68k_alias::incomplete(prep.termination) || ((!prep.aliases.empty() || !prep.thunks.empty()) && !alias_images)) {
    log.line("FAILED (m68k-alias-prepare): alias_preparation_incomplete");
    write_status(options, sha, "failed", "m68k-alias-prepare", "The work-RAM code of this game could not be prepared.",
                 prep_extra + ",\"diagnostic\":\"alias_preparation_incomplete\"");
    std::cout << "@result failed stage=m68k-alias-prepare message=alias_preparation_incomplete" << std::endl;
    return 5;
  }
  if (alias_images) m68k_images = *alias_images;
  build.prune_m68k();
  stage("m68k-alias-prepare", "done");

  // ---- link the final program: the same generated units and registry, the production hook ----
  std::vector<fs::path> objects = build.m68k_final;
  objects.insert(objects.end(), common.begin(), common.end());
  objects.insert(objects.end(), final_only.begin(), final_only.end());
  objects.insert(objects.end(), build.z80_current.begin(), build.z80_current.end());
  if (options.luau || options.native_mod || options.mod_set)   // the final program links the platform's C++ runtime (the Luau VM needs it), which defines operator new itself: the shim of the C-driver pass links must not be there too
    objects.erase(std::remove(objects.begin(), objects.end(), build.object_dir / "ym-shim.o"), objects.end());
  stage("compile", "done");
  stage("link", "begin");
#if defined(_WIN32)
  executable = options.output / "game.exe";
#else
  executable = options.output / "game";
#endif
  build.cxx_link = options.luau || options.native_mod || options.mod_set;
  if (!build.link(executable, objects, build.play))
    return set_symbol_collision(options, build.object_dir / (executable.filename().string() + ".link.log"))
               ? fail(options, log, sha, "link", 3, "The mod set program could not be linked: two native mods may define the same external symbol (see build.log).", "E_SET_NATIVE_LINK")
               : fail(options, log, sha, "link", 3, "The native program could not be linked.");
  const std::uint64_t exe_bytes = fs::file_size(executable, ec);
  if (g_profile.enabled()) {
    std::vector<std::string> final_set, pass_set;
    for (const fs::path &o : objects) final_set.push_back(o.string());
    for (const fs::path &o : build.m68k_pass) pass_set.push_back(o.string());
    for (const fs::path &o : build.pass_runtime) pass_set.push_back(o.string());
    g_profile.mark_final(final_set, pass_set);   // pass-only = used by the observation program, not by the executable (needed, not wasted)
    std::uint64_t m68k_c = 0;
    for (const fs::path &u : units) { std::error_code size_ec; const auto n = fs::file_size(u, size_ec); if (!size_ec) m68k_c += n; }
    g_profile.set_size("generated_c_m68k", m68k_c);
    g_profile.set_size("generated_c_z80", build.z80_generated_bytes);
    g_profile.set_size("generated_c", m68k_c + build.z80_generated_bytes);
    g_profile.set_size("executable", exe_bytes);
  }
  // Machine-readable audio capability: a structural Z80 code mutation isolates the sound CPU (contract section 18) and the build
  // still succeeds; every other Z80 failure already failed the build above.
  const bool native_fault = summary.sound_fault && summary.sound_fault->native_driver;
  const char *audio_state = audio_record.kind == "native_driver" ? (summary.sound_fault ? "degraded" : "native") : (summary.sound_fault ? "degraded" : "supported");
  status_extra = std::string(",\"genesis_audio\":\"") + audio_state + "\"";
  if (summary.sound_fault) status_extra += std::string(",\"z80_audio_outcome\":\"") + (native_fault ? "native_driver_unsupported_operation" : "structural_code_mismatch") + "\"";
  status_extra += audio_implementation_json(options, build, audio_record, summary.sound_fault);
  sound_result = std::string(" genesis_audio=") + audio_state + (summary.sound_fault ? std::string(" z80_audio_outcome=") + (native_fault ? "native_driver_unsupported_operation" : "structural_code_mismatch") : std::string());
  if (audio_record.kind == "native_driver") sound_result += " sound_driver=" + audio_record.driver;
  status_extra += ",\"z80\":{\"outcome\":\"converged\",\"end\":\"" + std::string(gz80::pass_outcome_name(summary.end)) +
                 "\",\"observed_region\":\"" + build.pass_region + "\",\"images\":" + std::to_string(summary.images) + ",\"discovery_runs\":" + std::to_string(summary.discovery_runs) +
                 ",\"runs\":" + std::to_string(summary.total_runs) + ",\"epochs\":" + std::to_string(summary.epochs) +
                 ",\"window_frames\":" + std::to_string(gz80::kObservationFrames) + ",\"frames_reached\":" + std::to_string(summary.frames) +
                 ",\"units\":" + std::to_string(build.z80_units) + ",\"units_compiled\":" + std::to_string(build.z80_compiled_units) +
                 ",\"units_reused\":" + std::to_string(build.z80_reused_units) + ",\"generated_bytes\":" + std::to_string(build.z80_generated_bytes) +
                 ",\"object_bytes\":" + std::to_string(build.z80_object_bytes) + ",\"emit_ms\":" + std::to_string(build.z80_emit_ms) +
                 ",\"compile_ms\":" + std::to_string(build.z80_compile_ms) + ",\"materialize_ms\":" + std::to_string(materialize_ms) +
                 ",\"executable_bytes\":" + std::to_string(exe_bytes) +
                 (summary.sound_fault ? ",\"sound_fault_epochs\":" + std::to_string(summary.sound_fault->epochs) +
                                            ",\"sound_fault_frame\":" + std::to_string(summary.sound_fault->master_ticks / (3420U * 262U /* NTSC master ticks per frame */))
                                      : std::string()) +
                 (summary.recovered_fault ? ",\"sound_recovered_epochs\":" + std::to_string(summary.recovered_fault->epochs) +
                                                ",\"sound_recovered_frame\":" + std::to_string(summary.recovered_fault->master_ticks / (3420U * 262U))
                                          : std::string()) +
                 ",\"prepare_generations\":" + std::to_string(build.z80_prepares) + ",\"verification_runs\":" + std::to_string(summary.total_runs - summary.discovery_runs) + "}";
  if (options.z80_static) {
    // ADR 0277: sanitized aggregates of the static producer (counts and typed classes only; no byte, address or hash).
    status_extra.pop_back();  // reopen the "z80" object
    std::string refusals;
    for (const auto &[refusal, count] : static_production.refusals) refusals += std::string(refusals.empty() ? "" : ",") + "\"" + gz80::static_refusal_name(refusal) + "\":" + std::to_string(count);
    status_extra += ",\"static\":{\"outcome\":\"" + std::string(gz80::static_outcome_name(static_production.outcome)) + "\",\"epochs\":" + std::to_string(static_production.epochs.size()) +
                    ",\"images_proven\":" + std::to_string(static_images) + ",\"images_kept\":" + std::to_string(static_images_kept) + ",\"images_final\":" + std::to_string(summary.images) +
                    ",\"verified\":" + (static_images_kept > 0 ? "true" : "false") + ",\"fallback\":\"" + static_fallback + "\",\"candidates\":" + std::to_string(static_production.candidates) +
                    ",\"copy_loops\":" + std::to_string(static_production.copy_loops) + ",\"decoder_calls\":" + std::to_string(static_production.decoder_calls) + ",\"staged_decodes\":" + std::to_string(static_production.staged_decodes) +
                    ",\"steps\":" + std::to_string(static_production.steps) + ",\"nodes\":" + std::to_string(static_production.nodes) + ",\"contexts\":" + std::to_string(static_production.contexts) +
                    ",\"horizon_paths\":" + std::to_string(static_production.horizon_paths) + ",\"ms\":" + std::to_string(static_ms) + ",\"refusals\":{" + refusals + "}}}";
  }
  status_extra += prep_extra;  // SEG-028-T005: sanitized aggregates of the alias preparation (counts and the termination only)
  if (options.admission) {
    // SEG-031 (ADR 0080): which admission the final M68K emission used (sanitized: the strategy only).
    const bool hybrid = options.admission->strategy == segarecomp::GenesisAdmissionStrategy::hybrid &&
                        prep.thunks.empty() && admission_applies(*options.admission, prep.aliases);
    status_extra += std::string(",\"m68k_admission\":\"") + (hybrid ? "hybrid" : "broad") + "\"";
    log.line(std::string("m68k admission: final=") + (hybrid ? "hybrid" : "broad"));
  }
  status_extra += aot_policy_json(options, log, sha, true);
  // SEG-028 (ADR 0077): the producer boundary, recorded as sanitized provenance counts only (no address, byte or hash).
  const std::string images = "{\"m68k\":" + m68k_images + ",\"z80\":" +
                             segarecomp::format_image_provenance_json(segarecomp::count_image_provenance(gz80::executable_images(registry))) + "}";
  log.line("executable_images: " + images);
  status_extra += ",\"executable_images\":" + images;
  sound_degraded = summary.sound_fault.has_value();
  return 0;
}

} // namespace

namespace {
int run_build(Options options);

// The first line of `<cc> --version`: the compiler identity of the report (local diagnostic text only).
std::string compiler_version_line(const Options &options) {
  std::error_code ec;
  const fs::path log = options.output / "compiler-version.tmp";
  std::string line;
  if (run_process({options.cc, "--version"}, log) == 0) { std::ifstream in(log); std::getline(in, line); }
  fs::remove(log, ec);
  return line;
}
}  // namespace

int segarecomp_build_command(int argc, char **argv) {
  const auto parsed = parse_options(argc, argv);
  if (!parsed) { std::cerr << "usage:\n" << segarecomp_build_usage; return 2; }
  Options options = *parsed;
  if (!options.set_packages.empty() || !options.data_package.empty() || !options.luau_package.empty() || !options.native_package.empty()) {
    // A package route writes <out>/input/effective.rom (and removes a stale one before anything else): no output of this build may be the original image or a package file. Nothing has been written yet,
    // and nothing is written on a refusal (not even build.log or status.json, which may be the very file at risk).
    std::vector<fs::path> inputs{options.rom, options.data_package, options.luau_package, options.native_package, options.patch_package};
    inputs.insert(inputs.end(), options.set_packages.begin(), options.set_packages.end());
    if (options.mapper_manifest) inputs.push_back(*options.mapper_manifest);
    if (options.admission_plan) inputs.push_back(*options.admission_plan);
    if (options.recompilation_map) inputs.push_back(*options.recompilation_map);
    std::vector<fs::path> extra;
    if (!options.performance_report.empty()) extra.push_back(options.performance_report);
    if (const auto conflict = segarecomp_cli::build_output_conflict(options.output, inputs, extra)) {
      std::cerr << "segarecomp: E_OUTPUT_IS_INPUT: " << *conflict << '\n';
      std::cout << "@result failed stage=analyze class=E_OUTPUT_IS_INPUT message=" << *conflict << std::endl;
      return 1;
    }
  }
  if (options.performance_report.empty()) return run_build(std::move(options));   // profiling off: exactly the unprofiled pipeline
  // SEG-125: profiling on. The report is written on every exit of the pipeline, marked complete / failed; a report that could not be written never changes the build's result.
  std::error_code mkdir_ec;
  fs::create_directories(options.output, mkdir_ec);
  g_profile.enable(options.performance_report);
  {
    segarecomp_cli::BuildProfile::Config config;
    config.platform = options.platform == "master-system" ? "master_system" : (options.platform.empty() ? "auto" : options.platform);
    config.optimize = options.optimize;
    config.runtime_optimize = options.runtime_optimize;
    config.aot_policy = options.aot_policy;
    config.jobs = options.jobs != 0 ? options.jobs : std::min(8U, std::max(1U, std::thread::hardware_concurrency()));
    config.viewer = options.sdl3_include.has_value();
    config.compiler_name = fs::path(options.cc).filename().string();
    config.compiler_version = compiler_version_line(options);
    g_profile.set_config(std::move(config));
  }
  const int rc = run_build(options);
  const std::string failed_stage = rc == 0 ? std::string() : g_profile.innermost_stage();
  if (!g_profile.finish(rc == 0 ? "complete" : "failed", failed_stage)) std::cerr << "segarecomp: the performance report could not be written\n";
  return rc;
}

namespace {
// SEG-147-T004 (ADR 0325): a Master System package with scripts or native units: the same verification chain as the Genesis scheduled routes (identity, support, exact image, Z80 admission of injected code,
// declared ranges of the exact revision, trusted Luau compile), then the generated artifact and the staged sources. `--rom` is replaced by the effective image; the mapper comes from the verified package.
struct SmsModRefusal {
  std::string message, diagnostic;
};
std::optional<SmsModRefusal> prepare_sms_mod(Options &options, Log &log, const segarecomp::mod::Package &package, const std::vector<std::uint8_t> &original, const std::string &original_sha, bool native) {
  const std::string prefix = native ? "NATIVE" : "LUAU";
  if (!options.platform.empty() && options.platform != "master-system") return SmsModRefusal{"The mod package targets another platform than --platform names.", prefix + "_PLATFORM_MISMATCH"};
  if (const auto refusal = segarecomp::mod::check_standalone(package.manifest)) return SmsModRefusal{"The mod cannot be built alone: " + refusal->message, refusal->code};   // ADR 0326: a single mod is a one-member set; a declared requirement is never silently ignored
  if (const auto refusal = segarecomp::luau::sms_scheduled_support(package, native)) return SmsModRefusal{refusal->message, refusal->code};
  const auto effective = segarecomp::mod::effective_image(package, original, &sms::admit_z80_guest);
  if (!effective.ok) {
    const bool own_class = effective.rejection.code != "E_IMAGE_MISMATCH";
    return SmsModRefusal{(own_class ? "The mod package cannot be applied: " : "The image is not the one the package declares: ") + effective.rejection.message, own_class ? effective.rejection.code : prefix + "_IMAGE_MISMATCH"};
  }
  std::string label, mapper;
  for (const auto &revision : package.manifest.revisions)
    if (revision.sha256 == original_sha) { label = revision.label; mapper = revision.mapper; }
  if (label.empty()) return SmsModRefusal{"The image is not a revision the package declares.", prefix + "_IMAGE_MISMATCH"};
  if (options.mapper_manifest || (!options.mapper.empty() && options.mapper != mapper))
    return SmsModRefusal{"The mod package declares the cartridge mapper \"" + mapper + "\" for this image; another mapper declaration conflicts with it.", "MOD_MAPPER_MISMATCH"};
  const std::vector<segarecomp::mod::MemoryRange> ranges = segarecomp::mod::memory_for_revision(package.manifest, label);
  const segarecomp::luau::HostConfig host = segarecomp::luau::sms_scheduled_host_config(package.manifest);
  const auto granted = [&](const std::string &name) { return std::find(host.capabilities.begin(), host.capabilities.end(), name) != host.capabilities.end(); };
  for (const auto &r : ranges)   // ADR 0357: z80.rom offsets are bytes of the EFFECTIVE image the program is compiled from
    if (r.space == "z80.rom" && static_cast<std::uint64_t>(r.offset) + r.length > effective.image.size())
      return SmsModRefusal{"A declared z80.rom range lies outside the effective image of revision " + label + ".", "E_MEMORY_RANGE"};
  for (const char *space : {"z80.work_ram", "z80.cart_ram", "z80.rom"}) {   // a memory capability alone never authorizes an offset
    bool reads = false, writes = false;
    for (const auto &r : ranges)
      if (r.space == space) { reads = reads || r.access != "write"; writes = writes || r.access != "read"; }
    if ((granted(std::string("memory.read.") + space) && !reads) || (granted(std::string("memory.write.") + space) && !writes))
      return SmsModRefusal{"The package declares a memory capability but no memory range with that access for this revision.", "E_RANGE_DECLARATION"};
  }
  std::optional<segarecomp_cli::LuauBuild> compiled;
  if (!native) {
    if (const auto issues = segarecomp::luau::analyze_mod(package); !issues.empty()) return SmsModRefusal{"The Luau scripts use the API wrongly: " + issues.front().where.text(), issues.front().cls};
    std::ifstream package_in(options.luau_package, std::ios::binary);
    const std::vector<std::uint8_t> package_bytes((std::istreambuf_iterator<char>(package_in)), std::istreambuf_iterator<char>());
    compiled = segarecomp_cli::build_luau(package, package_bytes);
    if (!compiled->ok) return SmsModRefusal{"The Luau scripts do not compile: " + compiled->rejection.message, compiled->rejection.code};
    options.luau_bytecode_digest = compiled->compiled.digest();
  }
  options.sms_mod = true;
  options.sms_mod_native = native;
  options.geometry_declaration = segarecomp::mod::geometry_declaration_text(package.manifest);   // SEG-147-T016: compiled into the played viewer below (the Genesis rule, ADR 0302); the environment cannot loosen it
  options.native_abi_minor = package.manifest.abi_minor;
  const std::string identity = native ? options.native_identity : options.luau_identity;
  const fs::path dir = options.output / "sms-mod";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "src", ec);
  if (ec) return SmsModRefusal{"The mod artifact could not be written.", prefix + "_ARTIFACT_WRITE"};
  options.native_mod_dir = dir;
  options.native_mod_units.clear();
  if (native)
    for (const auto &payload : package.manifest.payloads) {   // staged under the package path, private to this build; every file is re-hashed immediately before the compile
      if (payload.kind != "native-c11") continue;
      const auto found = package.files.find(payload.path);
      if (found == package.files.end() || payload.path.empty() || payload.path.front() == '/' || payload.path.find("..") != std::string::npos)
        return SmsModRefusal{"A native source of the package is missing or has an unsafe path.", "NATIVE_PACKAGE_INVALID"};
      const fs::path at = dir / "src" / payload.path;
      fs::create_directories(at.parent_path(), ec);
      std::ofstream staged(at, std::ios::binary | std::ios::trunc);
      staged.write(reinterpret_cast<const char *>(found->second.data()), static_cast<std::streamsize>(found->second.size()));
      staged.close();
      if (ec || !staged) return SmsModRefusal{"The native sources could not be staged.", "NATIVE_ARTIFACT_WRITE"};
      options.native_mod_units.emplace_back(at, segarecomp::sha256_hex(found->second));
    }
  std::string capability_names;
  unsigned long long required[2] = {0, 0}, optional[2] = {0, 0};
  for (const std::string &name : host.capabilities) {
    const segarecomp::mod::CapabilityInfo *info = segarecomp::mod::find_capability(name);
    if (info == nullptr) return SmsModRefusal{"The mod artifact could not be written.", prefix + "_ARTIFACT_WRITE"};
    capability_names += (capability_names.empty() ? "" : ",") + name;
    const bool is_required = std::find(package.manifest.capabilities.begin(), package.manifest.capabilities.end(), name) != package.manifest.capabilities.end();
    (is_required ? required : optional)[info->id / 64U] |= 1ULL << (info->id % 64U);
  }
  std::ostringstream c;
  c << "/* GENERATED by `segarecomp build` (ADR 0325) from a verified Master System mod package; do not edit. */\n#include <stdint.h>\n\n";
  c << "const char segarecomp_sms_mod_identity[] = \"" << identity << "\";\nconst char segarecomp_sms_mod_effective_sha256[] = \"" << effective.effective_sha256 << "\";\n";
  c << "const char segarecomp_sms_mod_id[] = \"" << package.manifest.id << "\";\nconst char segarecomp_sms_mod_capabilities[] = \"" << capability_names << "\";\n";
  c << "const unsigned long long segarecomp_sms_mod_caps_required[2] = {" << required[0] << "ULL, " << required[1] << "ULL}, segarecomp_sms_mod_caps_optional[2] = {" << optional[0] << "ULL, " << optional[1] << "ULL};\n";
  c << "const unsigned long segarecomp_sms_mod_state_schema = " << package.manifest.state_schema << "UL;\n";
  c << "const unsigned long segarecomp_sms_mod_range_count = " << ranges.size() << "UL;\nconst unsigned long segarecomp_sms_mod_ranges[][4] = {";
  for (const auto &r : ranges) c << "\n  {" << (r.space == "z80.cart_ram" ? 2 : r.space == "z80.rom" ? 3 : 1) << "UL, " << r.offset << "UL, " << r.length << "UL, " << (r.access == "read" ? 1 : r.access == "write" ? 2 : 3) << "UL},";
  c << "\n  {0, 0, 0, 0}};\n";
  c << segarecomp_cli::scheduled_audio_rows(package.manifest, host.capabilities, "segarecomp_sms_mod", 1U);   // 1 = SEGA_SMS_SPACE_Z80_WORK_RAM
  if (native) {   // a native provider is called in every phase (it switches on host->phase)
    c << "uint32_t segarecomp_sms_mod_phase_mask(void) { return (1U << 1) | (1U << 2) | (1U << 3) | (1U << 4) | (1U << 7) | (1U << 8); }\nint segarecomp_sms_mod_nondeterministic(void) { return 0; }\n";
  } else {
    const std::vector<std::uint8_t> stored = compiled->compiled.serialize();
    c << "const unsigned long segarecomp_luau_artifact_size = " << stored.size() << "UL;\nconst unsigned char segarecomp_luau_artifact[] = {";
    for (std::size_t i = 0; i < stored.size(); ++i) c << (i % 24 == 0 ? "\n  " : "") << static_cast<unsigned>(stored[i]) << ",";
    c << "0};\nconst char segarecomp_luau_bytecode_digest[] = \"" << options.luau_bytecode_digest << "\";\n";
    c << "const unsigned long segarecomp_luau_memory_bytes = " << package.manifest.luau_memory_bytes << "UL, segarecomp_luau_budget_units = " << package.manifest.luau_budget_units << "UL;\n";
  }
  std::ofstream artifact(dir / "sms_mod_artifact.c", std::ios::binary | std::ios::trunc);
  artifact << c.str();
  artifact.close();
  const fs::path input = options.output / "input";
  fs::create_directories(input, ec);
  std::ofstream image_out(input / "effective.rom", std::ios::binary | std::ios::trunc);
  image_out.write(reinterpret_cast<const char *>(effective.image.data()), static_cast<std::streamsize>(effective.image.size()));
  image_out.close();
  if (!artifact || ec || !image_out) return SmsModRefusal{"The mod artifact could not be written.", prefix + "_ARTIFACT_WRITE"};
  options.rom = input / "effective.rom";
  options.platform = "master-system";
  options.mapper = mapper;
  options.sms_mod_status = std::string(",\"") + (native ? "native_mod" : "luau") + "\":{\"package_identity\":\"" + identity + "\",\"original_sha256\":\"" + original_sha + "\",\"effective_sha256\":\"" + effective.effective_sha256 +
                           "\",\"capabilities\":\"" + capability_names + "\"" +
                           (native ? std::string(",\"abi\":2") : ",\"bytecode_digest\":\"" + options.luau_bytecode_digest + "\",\"compiler\":\"luau-" + std::string(segarecomp::luau::compiler_pin()) + "\"") +
                           (options.geometry_declaration.empty() ? std::string() : ",\"geometry_declaration\":\"" + options.geometry_declaration + "\"") + "}";   // SEG-147-T016: the claim the played viewer enforces
  log.line("sms mod: package=" + identity + " original_sha256=" + original_sha + " effective_sha256=" + effective.effective_sha256 + " capabilities=" + capability_names);
  return std::nullopt;
}

// ADR 0327: verifies and prepares a mod set; `--rom` becomes the composed image. A set without any provider is an ordinary program of the composed image.
std::optional<SmsModRefusal> prepare_set_route(Options &options, Log &log, const std::vector<std::uint8_t> &original, const std::string &original_sha) {
  segarecomp_cli::SetBuild set = segarecomp_cli::prepare_mod_set(options.set_packages, options.set_identities, original);
  if (!set.ok) {
    for (const auto &v : set.violations) log.line("mod set violation: " + v.code + " " + v.message);
    return SmsModRefusal{"The mod set cannot be built: " + set.message, set.code};
  }
  if (!options.platform.empty() && options.platform != set.platform) return SmsModRefusal{"The mod set targets another platform than --platform names.", "E_SET_PLATFORM"};
  const bool sms_set = set.platform == "master-system";
  if (sms_set && options.recompilation_map) return SmsModRefusal{"A cartridge recompilation map applies only to Genesis images.", "MAP_NOT_APPLICABLE"};
  if (sms_set && (options.admission_plan || (!options.mapper.empty() && options.mapper != set.mapper)))
    return SmsModRefusal{"The mod set declares the cartridge mapper \"" + set.mapper + "\" for this image; another declaration conflicts with it.", "E_SET_SOURCE"};
  std::error_code ec;
  const fs::path input = options.output / "input";
  fs::create_directories(input, ec);
  std::ofstream image_out(input / "effective.rom", std::ios::binary | std::ios::trunc);
  image_out.write(reinterpret_cast<const char *>(set.image.data()), static_cast<std::streamsize>(set.image.size()));
  image_out.close();
  if (ec || !image_out) return SmsModRefusal{"The composed image could not be written.", "E_SET_ARTIFACT_WRITE"};
  options.rom = input / "effective.rom";
  if (sms_set) { options.platform = "master-system"; options.mapper = set.mapper; }
  options.set_status = segarecomp_cli::set_status_json(set);
  options.set_save_identity = set.identity;
  log.line("mod set: identity=" + set.identity + " original_sha256=" + original_sha + " effective_sha256=" + set.effective_sha256 + " members=" + std::to_string(set.packages.size()) + " running=" + std::to_string(set.runtime.size()));
  if (set.runtime.empty()) return std::nullopt;
  for (const auto &r : set.runtime)
    if (r.native && std::find(r.granted.begin(), r.granted.end(), "frame.vdp") != r.granted.end() && set.packages[r.index].manifest.abi_minor < (sms_set ? 0U : 1U))
      return SmsModRefusal{"A package that requires frame.vdp must declare abi.minor 1.", "E_CAPABILITY_INCONSISTENT"};
  const fs::path dir = options.output / "set-mod";
  if (!segarecomp_cli::stage_set_sources(set, dir))
    return SmsModRefusal{"The native sources could not be staged: the output folder may already hold a set-mod folder this build did not create (it is never deleted), or it cannot be written.", "E_SET_ARTIFACT_WRITE"};
  if (!segarecomp_cli::stage_set_assets(set, options.output))   // SEG-153-T085 (ADR 0355): the members' data assets, installed beside the program
    return SmsModRefusal{"The mods' data assets could not be installed in the output folder.", "E_SET_ARTIFACT_WRITE"};
  options.mod_set = true;
  options.set_units.clear();
  options.native_mod_units.clear();
  for (const auto &r : set.runtime)
    for (const auto &[path, digest] : r.units) {
      options.native_mod_units.emplace_back(path, digest);   // every staged file is re-hashed immediately before the compiles
      if (path.extension() == ".c") options.set_units.push_back({path, digest, static_cast<unsigned>(set.packages[r.index].manifest.abi_minor), r.index, r.source_dir});
    }
  options.set_artifact = dir / (sms_set ? "sms_mod_set_artifact.c" : "mod_set_artifact.c");
  std::ofstream artifact(options.set_artifact, std::ios::binary | std::ios::trunc);
  artifact << segarecomp_cli::set_artifact_source(set);
  artifact.close();
  if (!artifact) return SmsModRefusal{"The mod artifact could not be written.", "E_SET_ARTIFACT_WRITE"};
  if (sms_set) {
    options.sms_mod = true;
    options.native_mod_dir = dir;
  } else {
    options.luau_scheduled = true;
    if (set.drawing >= 0) {
      const auto &r = set.runtime[static_cast<std::size_t>(set.drawing)];
      const auto granted = [&](const char *name) { return std::find(r.granted.begin(), r.granted.end(), name) != r.granted.end(); };
      options.native_scenery = granted("scenery.words");
      options.native_frame_state = granted("frame.work_ram");
      options.native_frame_vdp = granted("frame.vdp");
      options.geometry_declaration = segarecomp::mod::geometry_declaration_text(set.packages[r.index].manifest);
    }
    if (!set.hook_plan.empty()) {
      fs::create_directories(options.output / "hooks", ec);
      options.hook_plan_file = options.output / "hooks" / "function_hooks.plan";
      std::ofstream plan_out(options.hook_plan_file, std::ios::binary | std::ios::trunc);
      plan_out << set.hook_plan;
      plan_out.close();
      if (ec || !plan_out) return SmsModRefusal{"The function-hook plan could not be written.", "E_SET_ARTIFACT_WRITE"};
      for (const auto &r : set.runtime)
        for (const auto &h : r.hooks) options.hook_bindings.emplace_back(h.id, h.hook_id);   // cross-checked against the generated site table
    }
  }
  return std::nullopt;
}

int run_build(Options options) {
  std::error_code ec;
  fs::create_directories(options.output, ec);
  if (ec) { std::cerr << "segarecomp: cannot create output directory\n"; return 2; }
  Log log;
  log.file.open(options.output / "build.log", std::ios::binary | std::ios::trunc);
  // The effective image is derivative game data: removed when the build ends (and a stale one of a killed attempt is removed at the start). Only the file this build writes is removed, then the folder if empty.
  struct InputCleanup { fs::path file; ~InputCleanup() { if (file.empty()) return; std::error_code e; fs::remove(file, e); fs::remove(file.parent_path(), e); } } input_cleanup{options.luau_package.empty() && options.native_package.empty() && options.data_package.empty() && options.set_packages.empty() ? fs::path() : options.output / "input" / "effective.rom"};
  if (!input_cleanup.file.empty()) { std::error_code stale; fs::remove(input_cleanup.file, stale); }
  if (options.admission_plan) {
    std::ifstream in(*options.admission_plan, std::ios::binary);
    std::string text;
    if (in) {
      text.resize(segarecomp::genesis_hybrid_admission_plan_max_bytes + 1U);
      in.read(text.data(), static_cast<std::streamsize>(text.size()));
      text.resize(static_cast<std::size_t>(in.gcount()));
    }
    std::string error = "plan_unreadable";
    if (in || in.eof()) options.admission = segarecomp::parse_genesis_hybrid_admission_plan(text, &error);
    if (!options.admission) {
      std::cerr << "segarecomp: hybrid admission plan rejected: " << error << '\n';
      return 2;
    }
  }
  std::string sha;
  std::string sms_provenance;  // status.json members recording the SMS identity, or a Genesis board declaration (ADR 0268); empty otherwise
  std::string sms_images;      // SMS: the status.json executable_images member
  std::string data_status;     // SMS: the status.json data_mod member of a patched variant
  std::string m68k_images;     // Genesis: sanitized provenance JSON of the M68K executable images
  std::optional<segarecomp::GenesisResetImageReport> genesis_reset;  // Genesis: the accepted reset analysis
  const fs::path given_rom = options.rom;   // a mod route below replaces `options.rom` by the image it composes
  try {
    // ---- analyze ----
    stage("analyze", "begin");
    if (!options.set_packages.empty()) {
      const auto original = segarecomp::read_binary(options.rom);
      const std::string original_sha = segarecomp::sha256_hex(original);
      if (const auto refusal = prepare_set_route(options, log, original, original_sha)) return fail(options, log, original_sha, "analyze", 1, refusal->message, refusal->diagnostic);
    }
    if (!options.native_package.empty() || !options.luau_package.empty()) {   // SEG-147-T004: the verified package's platform selects the Master System route; Genesis packages continue below unchanged
      const bool native = !options.native_package.empty();
      const auto original = segarecomp::read_binary(options.rom);
      const std::string original_sha = segarecomp::sha256_hex(original);
      const auto package = segarecomp::mod::read_package_file(native ? options.native_package : options.luau_package);
      if (package.ok && package.manifest.platform == "master-system") {
        if (package.identity != (native ? options.native_identity : options.luau_identity))
          return fail(options, log, original_sha, "analyze", 1, "The mod package is not the one that was approved.", native ? "NATIVE_IDENTITY_CHANGED" : "LUAU_IDENTITY_CHANGED");
        if (const auto refusal = prepare_sms_mod(options, log, package, original, original_sha, native)) return fail(options, log, original_sha, "analyze", 1, refusal->message, refusal->diagnostic);
      } else if (options.platform == "master-system") {
        return fail(options, log, original_sha, "analyze", 1, "The mod package is not a valid Master System package.", native ? "NATIVE_PLATFORM_MISMATCH" : "LUAU_PLATFORM_MISMATCH");
      }
    }
    if (!options.native_package.empty() && !options.sms_mod) {   // SEG-138-T011 (ADR 0305): a native ABI 2 package: the same verification chain as a Luau mod, then its native-c11 units are staged for the host's own compile
      const auto original = segarecomp::read_binary(options.rom);
      const std::string original_sha = segarecomp::sha256_hex(original);
      const auto package = segarecomp::mod::read_package_file(options.native_package);
      if (!package.ok)   // SEG-138-T012: a declaration-level hook rejection keeps its stable E_HOOK_* class
        return fail(options, log, original_sha, "analyze", 1, "The native package is not valid: " + package.rejection.message, package.rejection.code.rfind("E_HOOK_", 0) == 0 ? package.rejection.code : "NATIVE_PACKAGE_INVALID");
      if (package.identity != options.native_identity) return fail(options, log, original_sha, "analyze", 1, "The native package is not the one that was approved.", "NATIVE_IDENTITY_CHANGED");
      if (const auto refusal = segarecomp::mod::check_standalone(package.manifest)) return fail(options, log, original_sha, "analyze", 1, "The mod cannot be built alone: " + refusal->message, refusal->code);   // ADR 0326: a single mod is a one-member set; a declared requirement is never silently ignored
      if (const auto refusal = segarecomp::luau::native_scheduled_support(package)) return fail(options, log, original_sha, "analyze", 1, refusal->message, refusal->code);
      const auto effective = segarecomp::mod::effective_image(package, original);
      if (!effective.ok) {
        const bool declared = std::any_of(package.manifest.revisions.begin(), package.manifest.revisions.end(), [&](const auto &revision) { return revision.sha256 == original_sha; });
        return fail(options, log, original_sha, "analyze", 1, "The image is not the one the native package declares: " + effective.rejection.message, package.manifest.has_hooks && !declared ? "E_HOOK_DIGEST" : "NATIVE_IMAGE_MISMATCH");   // hooks are resolved against the exact image digest
      }
      std::string label;
      for (const auto &revision : package.manifest.revisions) if (revision.sha256 == original_sha) label = revision.label;
      if (label.empty()) return fail(options, log, original_sha, "analyze", 1, "The image is not a revision the package declares.", "NATIVE_IMAGE_MISMATCH");
      const std::vector<segarecomp::mod::MemoryRange> ranges = segarecomp::mod::memory_for_revision(package.manifest, label);
      for (const auto &r : ranges)   // ADR 0321: a ROM range lies inside the effective image (the image is only known here)
        if (r.space == "m68k.rom" && static_cast<std::uint64_t>(r.offset) + r.length > effective.image.size())
          return fail(options, log, original_sha, "analyze", 1, "A declared m68k.rom range lies outside the effective image of revision " + label + ".", "E_MEMORY_RANGE");
      const auto granted_caps = segarecomp::luau::native_scheduled_host_config(package.manifest).capabilities;   // required + supported optional names, restricted to the scheduled set (+ hook.function for a native provider)
      const auto granted = [&](const char *name) { return std::find(granted_caps.begin(), granted_caps.end(), name) != granted_caps.end(); };
      if (package.manifest.has_hooks) {   // SEG-138-T012 (ADR 0308): resolve the declarations against the EXACT source image (verified symbols, E_HOOK_DIGEST) and give the emitter the plan; the vectors come from the effective image's header
        const auto resolved = segarecomp::mod::resolve_hooks_for_image(package.manifest, original);
        if (!resolved.ok) return fail(options, log, original_sha, "analyze", 1, "The function hooks do not resolve for this image: " + resolved.rejection.message, resolved.rejection.code);
        std::ostringstream plan;
        std::set<std::uint32_t> vectors;
        for (std::size_t vector = 2; vector < 64 && vector * 4 + 4 <= effective.image.size(); ++vector) {   // vector 0 is the stack pointer and 1 the reset entry; every other nonzero long is an exception/interrupt target
          const std::uint32_t target = (std::uint32_t{effective.image[vector * 4]} << 24U) | (std::uint32_t{effective.image[vector * 4 + 1]} << 16U) | (std::uint32_t{effective.image[vector * 4 + 2]} << 8U) | effective.image[vector * 4 + 3];
          if (target != 0U) vectors.insert(target);
        }
        for (const std::uint32_t target : vectors) { char text[24]; std::snprintf(text, sizeof text, "vector %08x\n", static_cast<unsigned>(target)); plan << text; }
        std::uint32_t phases = 0;
        std::uint32_t index = 0;
        std::vector<std::pair<std::string, std::uint32_t>> bindings;
        for (const auto &hook : package.manifest.hooks) {   // hook ids are the manifest (id-sorted) index; a hook scoped to another revision has no site here and is not bound
          const auto site = std::find_if(resolved.hooks.begin(), resolved.hooks.end(), [&](const segarecomp::mod::ResolvedHook &r) { return r.id == hook.id; });
          if (site != resolved.hooks.end()) {
            char text[160];
            std::snprintf(text, sizeof text, "site %s %08x %s %08x %08x %d %d %u\n", site->id.c_str(), static_cast<unsigned>(site->entry), site->mode.c_str(), static_cast<unsigned>(site->reads), static_cast<unsigned>(site->writes),
                          site->replace_declared ? 1 : 0, site->flags_written ? 1 : 0, static_cast<unsigned>(site->cost));
            plan << text;
            if (site->has_anchor) { char atext[96]; std::snprintf(atext, sizeof atext, "anchor %s %08x\n", site->id.c_str(), static_cast<unsigned>(site->anchor)); plan << atext; }
            bindings.emplace_back(site->id, index);
            phases |= (site->mode == "after" ? 0U : 1U << 5U) | (site->mode == "after" || site->mode == "before-after" ? 1U << 6U : 0U);   // SEGA_MOD_PHASE_HOOK_ENTRY (5) serves before/replace, HOOK_EXIT (6) serves after
          }
          ++index;
        }
        if (bindings.empty()) return fail(options, log, original_sha, "analyze", 1, "The package declares function hooks but none applies to this revision.", "E_HOOK_REVISION");
        std::error_code plan_ec;
        fs::create_directories(options.output / "hooks", plan_ec);
        options.hook_plan_file = options.output / "hooks" / "function_hooks.plan";
        std::ofstream plan_out(options.hook_plan_file, std::ios::binary | std::ios::trunc);
        plan_out << plan.str();
        plan_out.close();
        if (plan_ec || !plan_out) return fail(options, log, original_sha, "analyze", 1, "The function-hook plan could not be written.", "NATIVE_ARTIFACT_WRITE");
        options.hook_bindings = std::move(bindings);
        options.hook_phase_mask = phases;
      }
      bool reads = false, writes = false;
      for (const auto &r : ranges) { reads = reads || r.access != "write"; writes = writes || r.access != "read"; }
      if ((granted("memory.read.m68k.work_ram") && !reads) || (granted("memory.write.m68k.work_ram") && !writes))
        return fail(options, log, original_sha, "analyze", 1, "The package declares a memory capability but no memory range with that access for this revision.", "E_RANGE_DECLARATION");
      options.native_mod = true;
      options.native_scenery = granted("scenery.words");
      options.native_frame_state = granted("frame.work_ram");
      options.native_frame_vdp = granted("frame.vdp");
      options.native_abi_minor = package.manifest.abi_minor;
      if (options.native_frame_vdp && options.native_abi_minor < 1U)   // ADR 0320 decision 10: the manifest, the source's header view and the provider table must agree
        return fail(options, log, original_sha, "analyze", 1, "A package that requires frame.vdp must declare abi.minor 1 (the exact-frame view is a minor-1 member of the Genesis table).", "E_CAPABILITY_INCONSISTENT");
      options.luau_identity = options.native_identity;
      options.luau_original_sha256 = original_sha;
      options.luau_effective_sha256 = effective.effective_sha256;
      options.luau_mod_id = package.manifest.id;
      options.native_mod_dir = options.output / "native-mod";
      options.geometry_declaration = segarecomp::mod::geometry_declaration_text(package.manifest);
      std::error_code stage_ec;
      fs::remove_all(options.native_mod_dir, stage_ec);
      for (const auto &payload : package.manifest.payloads) {   // stage every native-c11 file under its package path (private to this build); the re-hash happens immediately before each compile
        if (payload.kind != "native-c11") continue;
        const auto found = package.files.find(payload.path);
        if (found == package.files.end() || payload.path.empty() || payload.path.front() == '/' || payload.path.find("..") != std::string::npos)
          return fail(options, log, original_sha, "analyze", 1, "A native source of the package is missing or has an unsafe path.", "NATIVE_PACKAGE_INVALID");
        const fs::path at = options.native_mod_dir / "src" / payload.path;
        fs::create_directories(at.parent_path(), stage_ec);
        std::ofstream staged(at, std::ios::binary | std::ios::trunc);
        staged.write(reinterpret_cast<const char *>(found->second.data()), static_cast<std::streamsize>(found->second.size()));
        staged.close();
        if (stage_ec || !staged) return fail(options, log, original_sha, "analyze", 1, "The native sources could not be staged.", "NATIVE_ARTIFACT_WRITE");
        options.native_mod_units.emplace_back(at, segarecomp::sha256_hex(found->second));
      }
      if (!write_native_artifact(options, package, package.manifest, granted_caps, ranges, effective.image)) return fail(options, log, original_sha, "analyze", 1, "The native artifact could not be written.", "NATIVE_ARTIFACT_WRITE");
      const fs::path input = options.output / "input";
      std::error_code input_ec;
      fs::create_directories(input, input_ec);
      std::ofstream image_out(input / "effective.rom", std::ios::binary | std::ios::trunc);
      image_out.write(reinterpret_cast<const char *>(effective.image.data()), static_cast<std::streamsize>(effective.image.size()));
      image_out.close();
      if (input_ec || !image_out) return fail(options, log, original_sha, "analyze", 1, "The effective image could not be written.", "NATIVE_ARTIFACT_WRITE");
      options.rom = input / "effective.rom";
      log.line("native mod: package=" + options.native_identity + " original_sha256=" + original_sha + " effective_sha256=" + effective.effective_sha256 + " capabilities=" + options.luau_capabilities);
    }
    if (!options.data_package.empty()) {   // SEG-143-T008: a schema 3 data-only package: verify it, derive the effective image and compile THAT as the variant (no provider, no scripts, no scheduler)
      const auto original = segarecomp::read_binary(options.rom);
      const std::string original_sha = segarecomp::sha256_hex(original);
      const auto package = segarecomp::mod::read_package_file(options.data_package);
      if (!package.ok) return fail(options, log, original_sha, "analyze", 1, "The mod package is not valid: " + package.rejection.message, "DATA_PACKAGE_INVALID");
      if (package.identity != options.data_identity) return fail(options, log, original_sha, "analyze", 1, "The mod package changed after it was selected.", "DATA_IDENTITY_CHANGED");
      if (const auto refusal = segarecomp::mod::check_standalone(package.manifest)) return fail(options, log, original_sha, "analyze", 1, "The mod cannot be built alone: " + refusal->message, refusal->code);   // ADR 0326: a single mod is a one-member set; a declared requirement is never silently ignored
      const bool sms_data = package.manifest.platform == "master-system";
      if (segarecomp::mod::trust_class(package.manifest) != "data" || (package.manifest.platform != "genesis" && !sms_data))
        return fail(options, log, original_sha, "analyze", 1, "Only a Genesis or Master System data-only package builds through this route.", "DATA_TRUST");
      if (!options.platform.empty() && options.platform != package.manifest.platform)
        return fail(options, log, original_sha, "analyze", 1, "The mod package targets another platform than --platform names.", "DATA_PLATFORM_MISMATCH");
      const auto effective = segarecomp::mod::effective_image(package, original, &sms::admit_z80_guest);
      if (!effective.ok) {   // Master System keeps the stable class of an admission, mapper or header refusal; another image stays DATA_IMAGE_MISMATCH
        const bool own_class = sms_data && effective.rejection.code != "E_IMAGE_MISMATCH";
        return fail(options, log, original_sha, "analyze", 1, (own_class ? "The mod package cannot be applied: " : "The image is not the one the package declares: ") + effective.rejection.message,
                    own_class ? effective.rejection.code : std::string("DATA_IMAGE_MISMATCH"));
      }
      const fs::path input = options.output / "input";
      std::error_code input_ec;
      fs::create_directories(input, input_ec);
      std::ofstream image_out(input / "effective.rom", std::ios::binary | std::ios::trunc);
      image_out.write(reinterpret_cast<const char *>(effective.image.data()), static_cast<std::streamsize>(effective.image.size()));
      image_out.close();
      if (input_ec || !image_out) return fail(options, log, original_sha, "analyze", 1, "The effective image could not be written.", "DATA_ARTIFACT_WRITE");
      options.rom = input / "effective.rom";
      log.line("data mod: package=" + options.data_identity + " original_sha256=" + original_sha + " effective_sha256=" + effective.effective_sha256);
      if (sms_data) {   // SEG-147-T001 (ADR 0324): platform and mapper come from the verified package (declared for this exact original image), never from the image; a different declaration is a conflict
        std::string mapper;
        for (const auto &revision : package.manifest.revisions) if (revision.sha256 == original_sha) mapper = revision.mapper;
        if (options.mapper_manifest || (!options.mapper.empty() && options.mapper != mapper))
          return fail(options, log, original_sha, "analyze", 1, "The mod package declares the cartridge mapper \"" + mapper + "\" for this image; another mapper declaration conflicts with it.", "DATA_MAPPER_MISMATCH");
        options.platform = "master-system";
        options.mapper = mapper;
        data_status = ",\"data_mod\":{\"package_identity\":\"" + options.data_identity + "\",\"original_sha256\":\"" + original_sha + "\",\"effective_sha256\":\"" + effective.effective_sha256 + "\"}";
      }
    }
    if (!options.luau_package.empty() && !options.sms_mod) {   // SEG-137-T007: verify the package, derive its effective image, compile its scripts; `--rom` is replaced by the effective image for the rest of the build
      const auto original = segarecomp::read_binary(options.rom);
      const std::string original_sha = segarecomp::sha256_hex(original);
      const auto package = segarecomp::mod::read_package_file(options.luau_package);
      if (!package.ok) return fail(options, log, original_sha, "analyze", 1, "The Luau package is not valid: " + package.rejection.message, "LUAU_PACKAGE_INVALID");
      if (package.identity != options.luau_identity) return fail(options, log, original_sha, "analyze", 1, "The Luau package changed after it was selected.", "LUAU_IDENTITY_CHANGED");
      if (const auto refusal = segarecomp::mod::check_standalone(package.manifest)) return fail(options, log, original_sha, "analyze", 1, "The mod cannot be built alone: " + refusal->message, refusal->code);   // ADR 0326: a single mod is a one-member set; a declared requirement is never silently ignored
      // ADR 0300/0305: the headless build runs the scheduler's phases; a viewer build keeps the HUD-only ABI 1 seam for a package that stays inside it and runs the SAME scheduler (one scheduler, no second Luau runner)
      // for a package that needs more (phases, bounded work-RAM, input, mod state).
      options.luau_scheduled = !options.sdl3_include.has_value() || segarecomp::luau::live_support(package).has_value();
      if (const auto refusal = options.luau_scheduled ? segarecomp::luau::scheduled_support(package) : segarecomp::luau::live_support(package)) return fail(options, log, original_sha, "analyze", 1, refusal->message, refusal->code);
      const auto effective = segarecomp::mod::effective_image(package, original);
      if (!effective.ok) return fail(options, log, original_sha, "analyze", 1, "The image is not the one the Luau package declares: " + effective.rejection.message, "LUAU_IMAGE_MISMATCH");
      if (const auto issues = segarecomp::luau::analyze_mod(package); !issues.empty())
        return fail(options, log, original_sha, "analyze", 1, "The Luau scripts use the API wrongly: " + issues.front().where.text(), issues.front().cls);
      std::ifstream package_in(options.luau_package, std::ios::binary);
      const std::vector<std::uint8_t> package_bytes((std::istreambuf_iterator<char>(package_in)), std::istreambuf_iterator<char>());
      const segarecomp_cli::LuauBuild compiled = segarecomp_cli::build_luau(package, package_bytes);
      if (!compiled.ok) return fail(options, log, original_sha, "analyze", 1, "The Luau scripts do not compile: " + compiled.rejection.message, compiled.rejection.code);
      options.luau_bytecode_digest = compiled.compiled.digest();
      options.luau_original_sha256 = original_sha;
      options.luau_effective_sha256 = effective.effective_sha256;
      options.luau_mod_id = package.manifest.id;
      options.geometry_declaration = segarecomp::mod::geometry_declaration_text(package.manifest);   // from the same verified manifest as the scripts; compiled into the viewer, never read from the environment
      std::vector<segarecomp::mod::MemoryRange> ranges;
      if (options.luau_scheduled) {   // ADR 0297/0300: the ranges come ONLY from the package's declaration for the exact image digest being run; a memory capability without one for this revision is refused here
        std::string label;
        for (const auto &revision : package.manifest.revisions) if (revision.sha256 == original_sha) label = revision.label;
        if (label.empty()) return fail(options, log, original_sha, "analyze", 1, "The image is not a revision the package declares.", "LUAU_IMAGE_MISMATCH");
        ranges = segarecomp::mod::memory_for_revision(package.manifest, label);
        const auto granted_caps = segarecomp::luau::scheduled_host_config(package.manifest).capabilities;
        const auto granted = [&](const char *name) { return std::find(granted_caps.begin(), granted_caps.end(), name) != granted_caps.end(); };
        bool reads = false, writes = false;
        for (const auto &r : ranges) { reads = reads || r.access != "write"; writes = writes || r.access != "read"; }
        if ((granted("memory.read.m68k.work_ram") && !reads) || (granted("memory.write.m68k.work_ram") && !writes))
          return fail(options, log, original_sha, "analyze", 1, "The package declares a memory capability but no memory range with that access for this revision.", "E_RANGE_DECLARATION");
      }
      if (!write_luau_artifact(options, compiled.compiled.serialize(), package.manifest,
                               options.luau_scheduled ? segarecomp::luau::scheduled_host_config(package.manifest).capabilities : segarecomp::luau::live_host_config(package.manifest).capabilities, ranges))
        return fail(options, log, original_sha, "analyze", 1, "The Luau artifact could not be written.", "LUAU_ARTIFACT_WRITE");
      const fs::path input = options.output / "input";
      std::error_code input_ec;
      fs::create_directories(input, input_ec);
      std::ofstream image_out(input / "effective.rom", std::ios::binary | std::ios::trunc);
      image_out.write(reinterpret_cast<const char *>(effective.image.data()), static_cast<std::streamsize>(effective.image.size()));
      image_out.close();
      if (input_ec || !image_out) return fail(options, log, original_sha, "analyze", 1, "The effective image could not be written.", "LUAU_ARTIFACT_WRITE");
      options.rom = input / "effective.rom";
      options.luau = true;
      log.line("luau mod: package=" + options.luau_identity + " original_sha256=" + original_sha + " effective_sha256=" + effective.effective_sha256 + " bytecode_digest=" + options.luau_bytecode_digest + " capabilities=" + options.luau_capabilities);
    }
    const auto bytes = segarecomp::read_binary(options.rom);
    sha = segarecomp::sha256_hex(bytes);
    log.line("rom_sha256=" + sha);
    log.line("cc=" + options.cc);
    // Platform routing: an explicit --platform wins; otherwise only a recognized Master System header selects the SMS
    // route. Header absence or ambiguity never selects it implicitly (an unclassified image keeps the Genesis route and
    // its existing rejection), and a Game Gear header is rejected rather than guessed.
    Target target = Target::genesis;
    if (options.platform == "master-system") {
      target = Target::master_system;
    } else if (options.platform.empty()) {
      const auto info = segarecomp::inspect_rom(bytes);
      if (info.outcome == segarecomp::ClassificationOutcome::recognized && info.platform == segarecomp::Platform::master_system)
        target = Target::master_system;
      else if (info.outcome == segarecomp::ClassificationOutcome::recognized && info.platform == segarecomp::Platform::game_gear)
        return fail(options, log, sha, "analyze", 1, "Game Gear images are not supported.", "PLATFORM_UNSUPPORTED");
    }
    g_profile.set_platform(target == Target::master_system ? "master_system" : "genesis");
    if (!options.patch_package.empty()) {   // SEG-124: independent re-verification of the package reference (a preview in the launcher is not enough: files may change before compilation)
      if (target != Target::genesis) return fail(options, log, sha, "analyze", 1, "A native compatibility provider applies only to Genesis images.", "NATIVE_NOT_APPLICABLE");
      const auto package = segarecomp::patch::read_package_file(options.patch_package);
      if (!package.ok) return fail(options, log, sha, "analyze", 1, "The patch package is not valid: " + package.error, "PATCH_PACKAGE_INVALID");
      if (!package.info.has_native) return fail(options, log, sha, "analyze", 1, "The patch package carries no native provider.", "PATCH_NO_PROVIDER");
      if (package.info.identity != options.patch_identity) return fail(options, log, sha, "analyze", 1, "The patch package changed after it was approved.", "PATCH_IDENTITY_CHANGED");
      const std::string expected_image = package.info.has_rom ? package.info.target_sha256 : package.info.source_sha256;
      if (sha != expected_image) return fail(options, log, sha, "analyze", 1, "The image being built is not the one the patch package declares.", "PATCH_IMAGE_MISMATCH");
      std::error_code native_ec;
      const fs::path native_dir = options.output / "native";
      fs::create_directories(native_dir, native_ec);
      if (native_ec) return fail(options, log, sha, "analyze", 1, "The provider folder could not be created.", "PATCH_EXTRACT_FAILED");
      { std::error_code rm_ec; fs::remove(native_dir / segarecomp::patch::kProviderFileName, rm_ec); }   // never write through a pre-existing file or link
      options.native_source = native_dir / segarecomp::patch::kProviderFileName;
      {
        std::ofstream out(options.native_source, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(package.native.data()), static_cast<std::streamsize>(package.native.size()));
        if (!out) return fail(options, log, sha, "analyze", 1, "The provider source could not be written.", "PATCH_EXTRACT_FAILED");
      }
      std::ifstream check(options.native_source, std::ios::binary);
      std::vector<std::uint8_t> written((std::istreambuf_iterator<char>(check)), std::istreambuf_iterator<char>());
      if (segarecomp::sha256_hex(written) != package.info.native_sha256) return fail(options, log, sha, "analyze", 1, "The extracted provider source does not match its digest.", "PATCH_SOURCE_DIGEST");
      options.native_caps = package.info.native_caps;
      options.native_source_sha256 = package.info.native_sha256;
      log.line("native provider: package=" + package.info.identity + " source_sha256=" + package.info.native_sha256 + " abi=" + std::to_string(package.info.native_abi) + " capabilities=" + std::to_string(package.info.native_caps));
    }
    sms::IngestOptions ingest_options;
    if (target == Target::master_system && options.admission)
      return fail(options, log, sha, "analyze", 1, "A hybrid admission plan applies only to Genesis images.", "ADMISSION_NOT_APPLICABLE");
    if (options.recompilation_map) {   // ADR 0383: verified here, so a wrong file is a typed refusal before anything is generated; the emitter re-reads and admits it
      if (target == Target::master_system) return fail(options, log, sha, "analyze", 1, "A cartridge recompilation map applies only to Genesis images.", "MAP_NOT_APPLICABLE");
      std::ifstream in(*options.recompilation_map, std::ios::binary);
      const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      const auto parsed = segarecomp::cartridge_map::parse(text);
      if (!parsed.map) return fail(options, log, sha, "analyze", 1, "The recompilation map is not valid: " + parsed.error + ".", "MAP_INVALID");
      if (parsed.map->cartridge != sha) {   // the map of the original cartridge also serves a build whose mods changed it; the emitter compares the two images
        if (given_rom == options.rom || parsed.map->cartridge != segarecomp::sha256_hex(segarecomp::read_binary(given_rom)))
          return fail(options, log, sha, "analyze", 1, "The recompilation map is for another cartridge image.", "MAP_OTHER_CARTRIDGE");
        options.recompilation_map_original = given_rom;
      }
      options.recompilation_map_sha256 = segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
      log.line("recompilation map: sha256=" + options.recompilation_map_sha256 + " roots=" + std::to_string(parsed.map->roots.size()) + " evidence=" + parsed.map->evidence);
    }
    // SEG-057-T002: the Genesis model families (v1, gen2) are not Z80 model names; the SMS Optimized policy has exactly one frozen model.
    if (target == Target::master_system && options.aot_model != "v1")
      return fail(options, log, sha, "analyze", 1, "--aot-model applies only to Genesis images.", "MODEL_NOT_APPLICABLE");
    if (target == Target::master_system) {
      log.line("platform=master-system");
      ingest_options.explicit_profile = options.platform == "master-system";
      if (!options.mapper.empty()) ingest_options.declarations.push_back({options.mapper, sms::DeclarationSource::build_option});
      if (options.mapper_manifest) {
        std::ifstream manifest(*options.mapper_manifest, std::ios::binary);
        std::ostringstream text;
        if (manifest) text << manifest.rdbuf();
        sms::ManifestResult parsed;
        if (manifest) parsed = sms::parse_mapper_manifest(text.str(), sha);
        else { parsed.error = SMS_ERROR_MAPPER_UNDECLARED; parsed.detail = "cannot read the mapper manifest"; }
        if (parsed.error != SMS_OK) {
          log.line("analyze diagnostic: " + parsed.detail);
          return fail(options, log, sha, "analyze", 1, "The Master System mapper manifest is not usable: " + parsed.detail,
                      sms_error_name(parsed.error));
        }
        ingest_options.declarations.push_back(parsed.declaration);
      }
      const sms::IngestResult cartridge = sms::ingest_cartridge(bytes, ingest_options);
      if (!cartridge.ok()) {
        log.line("analyze diagnostic: " + cartridge.detail);
        const std::string message = cartridge.error == SMS_ERROR_MAPPER_UNDECLARED
            ? "The Master System cartridge mapper must be declared (--mapper sega|rom_only or --mapper-manifest); Segarecomp never guesses it: " + cartridge.detail
            : "This Master System image is not supported: " + cartridge.detail;
        return fail(options, log, sha, "analyze", 1, message, sms_error_name(cartridge.error));
      }
      const auto &id = cartridge.identity;
      log.line("profile=" + id.profile);
      log.line(std::string("mapper=") + sms::mapper_family_name(id.mapper));
      log.line(std::string("mapper_declaration_source=") + sms::declaration_source_name(id.declaration_source));
      sms_provenance = ",\"platform\":\"master-system\",\"profile\":\"" + json_escape(id.profile) + "\",\"mapper\":\"" +
                       sms::mapper_family_name(id.mapper) + "\",\"mapper_source\":\"" +
                       sms::declaration_source_name(id.declaration_source) + "\",\"toolchain\":\"" + json_escape(options.cc) + "\"";
    } else {
      // ADR 0268: the one Genesis board declaration is `lock_on` (a lock-on pass-through cartridge: a 2 MiB base image, alone or
      // followed by the attached cartridge's 2 MiB image). It is never inferred; every other declaration is Master System only.
      if (options.mapper_manifest || (!options.mapper.empty() && options.mapper != "lock_on"))
        return fail(options, log, sha, "analyze", 1, "A mapper declaration applies only to Master System images.", "MAPPER_NOT_APPLICABLE");
      if (options.mapper == "lock_on") {
        if (bytes.size() != segarecomp::genesis_lock_on_slot_bytes && bytes.size() != 2U * segarecomp::genesis_lock_on_slot_bytes)
          return fail(options, log, sha, "analyze", 1,
                      "A lock-on cartridge image is a 2 MiB base cartridge, optionally followed by the 2 MiB attached cartridge.",
                      "LOCK_ON_IMAGE_SIZE");
        log.line("mapper=lock_on");
        log.line(std::string("lock_on_slot=") + (bytes.size() == segarecomp::genesis_lock_on_slot_bytes ? "empty" : "attached"));
        sms_provenance = std::string(",\"mapper\":\"lock_on\",\"lock_on_slot\":\"") +
                         (bytes.size() == segarecomp::genesis_lock_on_slot_bytes ? "empty" : "attached") + "\"";
      }
      genesis_reset = segarecomp::analyze_genesis_reset_image(bytes);
      const auto &reset = *genesis_reset;
      if (reset.outcome != segarecomp::ResetOutcome::accepted) {
        log.line(std::string("analyze diagnostic: ") + segarecomp::reset_diagnostic_name(reset.diagnostic));
        return fail(options, log, sha, "analyze", 1, "This file is not a supported Genesis / Mega Drive ROM.");
      }
      // The M68K executable images of the program the generate stage builds (--reset-entry --immutable-rom-aot, no aliases).
      auto program = segarecomp::make_genesis_reset_bridge_startup_program(bytes, reset, std::nullopt);
      if (!program || !segarecomp::apply_genesis_immutable_rom_aot(*program))
        return fail(options, log, sha, "analyze", 1, "This file is not a supported Genesis / Mega Drive ROM.");
      const auto images = segarecomp::genesis_m68k_executable_images(*program);
      if (!images) return fail(options, log, sha, "analyze", 1, "This file is not a supported Genesis / Mega Drive ROM.");
      m68k_images = segarecomp::format_image_provenance_json(segarecomp::count_image_provenance(images->set));
    }
    stage("analyze", "done");

    // ---- generate: the existing emit route, in-process ----
    stage("generate", "begin");
    const fs::path source = options.output / "generated.c";
    const fs::path shard_dir = options.output / "generated";
    fs::remove(source, ec);
    fs::remove_all(shard_dir, ec);
    std::vector<fs::path> units;
    if (target == Target::master_system) {
      // The one SMS generation route (ingest -> ImageSet -> Z80 emitter, plus the embedded cartridge), in-process.
      sms::EmitRequest request;
      request.directory = shard_dir;
      request.stem = "sms";
      request.propose_admission = options.aot_policy == "optimized";  // SEG-057-T002: experimental; any failure emits the broad AOT
      const auto outcome = [&] { segarecomp_cli::ProfileSpan span(&g_profile, "sms_emit"); return sms::emit_cartridge(bytes, ingest_options, request); }();
      if (!outcome.ok()) {
        log.line("emit diagnostic: " + outcome.error);
        fs::remove_all(shard_dir, ec);
        return fail(options, log, sha, "generate", 1,
                    "Segarecomp could not translate this Master System game yet (compatibility is experimental).",
                    outcome.sms_error != SMS_OK ? sms_error_name(outcome.sms_error) : "");
      }
      log.line("emitted units=" + std::to_string(outcome.stats.translation_units) + " full_owners=" +
               std::to_string(outcome.stats.full_owners));
      log.sms_admission = outcome.admission;
      if (outcome.admission.requested)
        log.line("sms admission: requested=optimized effective=" + outcome.admission.effective + " fallback=" + (outcome.admission.fallback ? "1" : "0") +
                 " reason=" + outcome.admission.reason + " cells=" + std::to_string(outcome.admission.cells) + " selected=" +
                 std::to_string(outcome.admission.selected_cells) + " admitted_offsets=" + std::to_string(outcome.admission.admitted_offsets));
      // SEG-028 (ADR 0077): sanitized executable-image provenance counts only (no address, byte or hash).
      const std::string images = "{\"z80\":" + segarecomp::format_image_provenance_json(outcome.provenance) + "}";
      log.line("executable_images: " + images);
      sms_images = ",\"executable_images\":" + images;
      std::ifstream in(shard_dir / "sms.units");
      for (std::string line; std::getline(in, line);)
        if (!line.empty()) units.push_back(shard_dir / line);
    } else {
      // The existing emit route, in-process; no ADR 0049 alias yet (the build-time preparation adds them, SEG-028-T005).
      if (!emit_genesis_m68k(options, log, sha, GenesisM68kRoute{&bytes, &*genesis_reset, source, shard_dir}, {}, {}, units)) {
        if (!log.hook_rejection.empty())   // SEG-138-T012: a hook the compiled program cannot carry: stable class, no executable
          return fail(options, log, sha, "generate", 1, "A function hook of the package cannot be linked into this program: " + log.hook_rejection + ".", log.hook_rejection);
        return fail(options, log, sha, "generate", 1,
                    "Segarecomp could not translate this game yet (compatibility is experimental).");
      }
      if (!options.hook_plan_file.empty()) {   // SEG-138-T012: the scheduler's bindings are cross-checked against the generated site table; a binding that names no generated site is refused here
        std::set<std::string> generated;
        for (const fs::path &unit : units) {
          std::ifstream text(unit);
          for (std::string line; std::getline(text, line);) {
            const std::size_t quote = line.find(", \"");
            if (line.rfind("  { UINT32_C(", 0) != 0 || quote == std::string::npos) continue;
            const std::size_t end = line.find('"', quote + 3U);
            if (end != std::string::npos) generated.insert(line.substr(quote + 3U, end - quote - 3U));
          }
        }
        std::vector<std::string> wanted;
        for (const auto &binding : options.hook_bindings) wanted.push_back(binding.first);
        if (!options.test_hook_binding.empty()) wanted.push_back(options.test_hook_binding);
        for (const std::string &id : wanted)
          if (generated.count(id) == 0U) {
            fs::remove_all(shard_dir, ec);
            fs::remove(source, ec);
            return fail(options, log, sha, "generate", 1, "The hook binding " + id + " names no generated hook site.", "E_HOOK_BINDING");
          }
      }
    }
    if (!units_complete(units)) return fail(options, log, sha, "generate", 1, "Generated code is incomplete.");
    stage("generate", "done");

    // ---- compile ----
    stage("compile", "begin");
    if (target == Target::genesis) {
      // Genesis: M68K units + Z80 image materialization fixed point + sound devices + final link (SEG-032-T008).
      fs::path executable;
      std::string status_extra, sound_result;
      bool sound_degraded = false;
      int rc = build_genesis_program(options, log, sha, GenesisM68kRoute{&bytes, &*genesis_reset, source, shard_dir}, units,
                                     m68k_images, executable, status_extra, sound_degraded, sound_result);
      if (rc == kRetryWithNativeSound) {   // the bounded, deterministic second pass: the same program with the replacement the first pass's evidence selected
        options.sound_driver = options.sound_retry_driver;
        options.sound_auto_second_pass = true;
        status_extra.clear(); sound_result.clear(); sound_degraded = false;
        rc = build_genesis_program(options, log, sha, GenesisM68kRoute{&bytes, &*genesis_reset, source, shard_dir}, units,
                                   m68k_images, executable, status_extra, sound_degraded, sound_result);
      }
      if (rc == kRetryWithStructuralAlternatives) {   // the bounded, deterministic second pass: the original driver with its compiled structural alternatives
        options.z80_alternatives = true;
        options.sound_alt_second_pass = true;
        status_extra.clear(); sound_result.clear(); sound_degraded = false;
        rc = build_genesis_program(options, log, sha, GenesisM68kRoute{&bytes, &*genesis_reset, source, shard_dir}, units,
                                   m68k_images, executable, status_extra, sound_degraded, sound_result);
      }
      if (rc != 0) return rc;
      if (!options.native_source.empty())
        status_extra += ",\"native\":{\"package_identity\":\"" + options.patch_identity + "\",\"provider_sha256\":\"" + options.native_source_sha256 + "\",\"abi\":" + std::to_string(segarecomp::patch::kNativeAbiVersion) +
                        ",\"capabilities\":" + std::to_string(options.native_caps) + "}";
      if (options.native_mod) {
        status_extra += ",\"native_mod\":{\"package_identity\":\"" + options.native_identity + "\",\"original_sha256\":\"" + options.luau_original_sha256 + "\",\"effective_sha256\":\"" + options.luau_effective_sha256 +
                        "\",\"abi\":2,\"capabilities\":\"" + options.luau_capabilities + "\",\"sources\":[";
        bool first_unit = true;
        for (const auto &[path, digest] : options.native_mod_units) {
          status_extra += std::string(first_unit ? "" : ",") + "{\"path\":\"" + fs::relative(path, options.native_mod_dir / "src").generic_string() + "\",\"sha256\":\"" + digest + "\"}";
          first_unit = false;
        }
        status_extra += "]" + (options.geometry_declaration.empty() ? std::string() : ",\"geometry_declaration\":\"" + options.geometry_declaration + "\"") + "}";
      }
      status_extra += options.set_status;
      if (options.luau)
        status_extra += ",\"luau\":{\"package_identity\":\"" + options.luau_identity + "\",\"original_sha256\":\"" + options.luau_original_sha256 + "\",\"effective_sha256\":\"" + options.luau_effective_sha256 +
                        "\",\"bytecode_digest\":\"" + options.luau_bytecode_digest + "\",\"compiler\":\"luau-" + std::string(segarecomp::luau::compiler_pin()) + "\",\"capabilities\":\"" + options.luau_capabilities + "\"" + (options.geometry_declaration.empty() ? std::string() : ",\"geometry_declaration\":\"" + options.geometry_declaration + "\"") + "}";
      if (!options.keep_work) fs::remove_all(options.output / "obj", ec);
      stage("link", "done");
      write_status(options, sha, "ok", "done", "", sms_provenance + status_extra);   // ADR 0268: a Genesis board declaration (lock_on) is recorded too
      std::cout << "@result ok executable=" << executable.string()
                << (sound_degraded || sound_result.find("sound_driver=") != std::string::npos ? sound_result : std::string()) << std::endl;
      return 0;
    }
    const fs::path runtime = options.runtime_dir / "runtime";
    const fs::path viewer = options.runtime_dir / "viewer";
    const bool play = options.sdl3_include.has_value();
    std::vector<std::string> base{options.cc};
    base.insert(base.end(), options.cc_args.begin(), options.cc_args.end());
    struct Unit {
      fs::path source;
      std::vector<std::string> extra;
      std::vector<std::string> driver = {};   // non-empty: the WHOLE command prefix of this unit (a C++ unit of the Luau VM, or an isolated native package unit) instead of `base`
      std::string verify_sha256 = {};         // re-hashed immediately before the compile (a staged package source must still be the verified payload)
    };
    std::vector<Unit> compile;
    bool sms_cxx_link = false;
    bool sms_needs_libm = false;
    if (target == Target::master_system) {
      // SMS link set (T008 headless / T009 viewer recipes): generated units + runtime + PSG device, then either the
      // headless driver and its VDP/audio wiring or the viewer core, its SDL3 adapter and its `main`. The platform
      // directory is <root>/platforms/master-system; the shared libraries sit at the same <root>.
      fs::path platform_dir = options.runtime_dir;
      if (!platform_dir.has_filename()) platform_dir = platform_dir.parent_path();  // tolerate a trailing separator
      const fs::path root = platform_dir.parent_path().parent_path();
      const fs::path headless = options.runtime_dir / "headless";
      const fs::path psg = root / "libs" / "device" / "sega" / "psg";
      base.insert(base.end(), {"-std=c11", "-Wall", "-Wextra", "-pedantic", "-O" + options.optimize, "-D_CRT_SECURE_NO_WARNINGS",
                               "-I", (root / "libs" / "codegen" / "c11" / "include").string(), "-I", runtime.string(),
                               "-I", (psg / "include").string(), "-I", shard_dir.string()});
      for (const auto &unit : units) compile.push_back({unit, {kGeneratedUnitFlag}});
      for (const char *name : {"sms_memory.c", "sms_sha256.c", "sms_input.c", "sms_machine.c", "sms_psg.c", "sms_pad.c",
                               "sms_vdp.c", "sms_render.c"})
        compile.push_back({runtime / name, {}});
      compile.push_back({psg / "src" / "sn76489.c", {}});
      if (play) {
        const fs::path viewer_lib = root / "libs" / "viewer";
        base.insert(base.end(), {"-I", viewer.string(), "-I", (viewer_lib / "include").string(), "-I", (viewer_lib / "src").string(), "-I",
                                 options.sdl3_include->string()});
        if (!options.set_save_identity.empty()) base.push_back("-DSEGARECOMP_SET_IDENTITY=\"" + options.set_save_identity + "\"");
        for (const char *name : {"sms_viewer.c", "sms_snapshot.c", "sms_viewer_state.c", "sms_viewer_sdl3.c", "sms_viewer_main.c"})
          compile.push_back({viewer / name, options.geometry_declaration.empty() || std::string_view(name) != "sms_viewer_sdl3.c" ? std::vector<std::string>{}
                                                                                                                              : std::vector<std::string>{"-DSEGARECOMP_GEOMETRY_DECLARATION=\"" + options.geometry_declaration + "\""}});   // SEG-147-T016
        // SEG-058 (ADR 0120): the shared SDL3 viewer foundation, compiled with the game exactly like the console adapter above.
        for (const char *name : kViewerFoundationSources) compile.push_back({viewer_lib / "src" / name, {}});
      } else {
        base.insert(base.end(), {"-I", headless.string()});
        for (const char *name : {"sms_audio.c", "sms_headless.c", "sms_devices_vdp.c"}) compile.push_back({headless / name, {}});
      }
      if (options.sms_mod) {   // SEG-147-T004..T006 (ADR 0325): the ONE Master System mod scheduler, its host and compositor, the verified artifact and the provider (the package's C11 units, or the Luau adapter)
        const fs::path viewer_lib = root / "libs" / "viewer", sdk = options.runtime_dir / "sdk", core_sdk = root / "platforms" / "sdk";
        const fs::path mod_dir = options.runtime_dir / "mod";
        base.insert(base.end(), {"-DSEGARECOMP_SMS_MOD=1", "-I", mod_dir.string(), "-I", sdk.string(), "-I", core_sdk.string(), "-I", (viewer_lib / "include").string(), "-I", (viewer_lib / "src").string(), "-I", viewer.string()});
        for (const char *name : {"sms_mod_scheduler.c", "sms_mod_present.c", "sms_mod_widescreen.c", "sms_mod_host.c"}) compile.push_back({mod_dir / name, {}});
        compile.push_back({options.mod_set ? options.set_artifact : options.native_mod_dir / "sms_mod_artifact.c", {}});
        if (options.mod_set) base.push_back("-DSEGARECOMP_SMS_MOD_SET=1");
        if (!play) {   // the viewer foundation already links the font and the viewer the snapshot codec
          compile.push_back({options.runtime_dir / "headless" / "sms_headless_mod.c", {}});
          compile.push_back({viewer / "sms_snapshot.c", {}});
          for (const char *name : {"sv_font.c", "sv_font_data.c", "sv_settings.c", "sv_layout.c"}) compile.push_back({viewer_lib / "src" / name, {}});   // SEG-147-T013: the shared planner and overlay placement
          sms_needs_libm = true;   // the shared planner uses <math.h>
        }
        if (options.mod_set)   // ADR 0327: every native member's units, each with its own ABI minor, include path and renamed entry symbol; the Luau VM below is always linked into a set program
          for (const auto &unit : options.set_units) {
            std::vector<std::string> isolated{options.cc};
            isolated.insert(isolated.end(), options.cc_args.begin(), options.cc_args.end());
            for (const std::string_view flag : segarecomp::mod::kNativeCompileFlags)
              if (flag != "-c") isolated.emplace_back(flag);
            isolated.insert(isolated.end(), {"-O" + options.optimize, "-DSEGA_MOD_TARGET_PLATFORM=2", "-DSEGA_MOD_TARGET_ABI_MAJOR=2U", "-DSEGA_MOD_TARGET_ABI_MINOR=" + std::to_string(unit.abi_minor) + "U", "-I", sdk.string(),
                                             "-I", core_sdk.string(), "-I", unit.include.string(), "-Dsegarecomp_mod_provider=segarecomp_mod_provider_m" + std::to_string(unit.member)});
            compile.push_back({unit.source, {}, isolated, unit.digest});
          }
        if (options.sms_mod_native) {   // the SAME host-owned flags `mod check` / `mod build` validate with, the Master System target defines, the SDK headers and the package's own tree only
          std::vector<std::string> isolated{options.cc};
          isolated.insert(isolated.end(), options.cc_args.begin(), options.cc_args.end());
          for (const std::string_view flag : segarecomp::mod::kNativeCompileFlags)
            if (flag != "-c") isolated.emplace_back(flag);
          isolated.insert(isolated.end(), {"-O" + options.optimize, "-DSEGA_MOD_TARGET_PLATFORM=2", "-DSEGA_MOD_TARGET_ABI_MAJOR=2U", "-DSEGA_MOD_TARGET_ABI_MINOR=" + std::to_string(options.native_abi_minor) + "U", "-I", sdk.string(),
                                           "-I", core_sdk.string(), "-I", (options.native_mod_dir / "src").string()});
          for (const auto &[path, digest] : options.native_mod_units)
            if (path.extension() == ".c") compile.push_back({path, {}, isolated, digest});
        } else {   // the Luau VM, its host API, the phase adapter and the Master System provider: C++20 with exceptions
          resolve_cxx(options);
          sms_cxx_link = true;
          const fs::path luau = root / "third_party" / "luau", host = root / "libs" / "luau_host" / "src", media = root / "libs" / "media";
          std::vector<std::string> flags{options.cxx};
          flags.insert(flags.end(), options.cxx_args.begin(), options.cxx_args.end());
          flags.insert(flags.end(), {"-std=c++20", "-fexceptions", "-frtti", "-O" + options.optimize, "-DSEGARECOMP_LUAU_CODEGEN=0", "-DSEGARECOMP_LUAU_PIN=\"" + std::string(segarecomp::luau::compiler_pin()) + "\"",
                                     "-I", (luau / "Common" / "include").string(), "-I", (luau / "Ast" / "include").string(), "-I", (luau / "Bytecode" / "include").string(), "-I", (luau / "Compiler" / "include").string(),
                                     "-I", (luau / "VM" / "include").string(), "-I", (root / "libs" / "luau_host" / "include").string(), "-I", host.string(), "-I", (media / "include").string(),
                                     "-I", (root / "libs" / "core" / "include").string(), "-I", (viewer_lib / "include").string(), "-I", mod_dir.string(), "-I", runtime.string(), "-I", sdk.string(), "-I", core_sdk.string(),
                                     "-I", (root / "platforms" / "genesis" / "sdk").string()});   // the shared phase adapter also knows the Genesis feature table (its audio services)
          std::vector<std::string> vm_flags = flags;
          vm_flags.insert(vm_flags.end(), {"-w", "-I", (luau / "VM" / "src").string(), "-I", (luau / "Bytecode" / "src").string()});
          std::vector<fs::path> vm_sources;
          for (const auto &entry : fs::directory_iterator(luau / "VM" / "src", ec)) {
            const std::string name = entry.path().filename().string();
            if (entry.path().extension() == ".cpp" && name != "linit.cpp" && name != "loslib.cpp" && name != "ldblib.cpp" && name != "lcorolib.cpp") vm_sources.push_back(entry.path());   // the libraries the policy does not allow are not compiled
          }
          std::sort(vm_sources.begin(), vm_sources.end());
          for (const fs::path &source : vm_sources) compile.push_back({source, {}, vm_flags});
          for (const char *name : {"luau_vm.cpp", "luau_api.cpp", "luau_stored.cpp", "luau_phase_provider.cpp"}) compile.push_back({host / name, {}, flags});
          for (const char *name : {"sha256.cpp", "mod_adapter.cpp"}) compile.push_back({media / "src" / name, {}, flags});
          std::vector<std::string> adapter_flags = flags;
          if (options.mod_set) adapter_flags.push_back("-DSEGARECOMP_SMS_MOD_SET=1");
          compile.push_back({mod_dir / "sms_mod_luau.cpp", {}, adapter_flags});
        }
      }
    }
    for (const auto &unit : compile)
      if (!fs::is_regular_file(unit.source, ec))
        return fail(options, log, sha, "compile", 2, "The Segarecomp runtime files are missing: " + unit.source.string());
    const fs::path object_dir = options.output / "obj";
    fs::remove_all(object_dir, ec);
    fs::create_directories(object_dir, ec);
    std::vector<std::vector<std::string>> commands;
    std::vector<fs::path> logs, objects;
    for (std::size_t i = 0; i < compile.size(); ++i) {
      const fs::path object = object_dir / (std::to_string(i) + ".o");
      if (!compile[i].verify_sha256.empty()) {   // every staged file of the package (headers included, they are on the include path) must still be the verified payload
        for (const auto &[path, digest] : options.native_mod_units) {
          std::ifstream staged(path, std::ios::binary);
          const std::vector<std::uint8_t> staged_bytes((std::istreambuf_iterator<char>(staged)), std::istreambuf_iterator<char>());
          if (segarecomp::sha256_hex(staged_bytes) != digest) return fail(options, log, sha, "compile", 3, "A native source changed after it was verified.", "NATIVE_SOURCE_DIGEST");
        }
      }
      auto command = compile[i].driver.empty() ? base : compile[i].driver;
      command.insert(command.end(), compile[i].extra.begin(), compile[i].extra.end());
      command.insert(command.end(), {"-c", "-o", object.string(), compile[i].source.string()});
      commands.push_back(command);
      logs.push_back(object_dir / (std::to_string(i) + ".log"));
      objects.push_back(object);
    }
    // One bounded default (SEG-033-T004): the host's concurrency capped at 8; --jobs overrides it.
    unsigned jobs = options.jobs != 0 ? options.jobs : std::min(8U, std::max(1U, std::thread::hardware_concurrency()));
    log.line("# compile jobs: " + std::to_string(jobs));
    std::vector<int> codes;
    std::vector<JobTiming> timings;
    int failed;
    {
      segarecomp_cli::ProfileSpan span(&g_profile, "compile_batch");
      const auto batch_started = Clock::now();
      failed = run_compiles(commands, logs, jobs, codes, g_profile.enabled() ? &timings : nullptr);
      if (g_profile.enabled()) {
        g_profile.record_batch_wall(std::chrono::duration<double, std::milli>(Clock::now() - batch_started).count(), jobs, compile.size());
        std::error_code size_ec;
        for (std::size_t i = 0; i < compile.size() && i < timings.size(); ++i) {
          segarecomp_cli::BuildProfile::JobResult result;
          result.object = objects[i].string();
          result.label = compile[i].source.filename().string();
          result.category = compile[i].source.parent_path() == shard_dir ? "sms_generated" : "runtime";
          result.outcome = (!timings[i].started || codes[i] < 0) ? segarecomp_cli::BuildProfile::JobResult::Outcome::not_started
                           : codes[i] == 0     ? segarecomp_cli::BuildProfile::JobResult::Outcome::compiled
                                               : segarecomp_cli::BuildProfile::JobResult::Outcome::failed;
          result.wall_ms = timings[i].wall_ms;
          result.usage = timings[i].usage;
          result.source_bytes = fs::file_size(compile[i].source, size_ec);
          if (size_ec) result.source_bytes = 0;
          result.object_bytes = result.outcome == segarecomp_cli::BuildProfile::JobResult::Outcome::compiled ? fs::file_size(objects[i], size_ec) : 0;
          if (size_ec) result.object_bytes = 0;
          g_profile.record_job(std::move(result));
        }
      }
    }
    for (std::size_t i = 0; i < commands.size(); ++i) {
      std::string joined;
      for (const auto &arg : commands[i]) joined += arg + ' ';
      log.line("$ " + joined);
      log.append_file(logs[i]);
    }
    if (failed >= 0)
      return fail(options, log, sha, "compile", 3,
                  codes[static_cast<std::size_t>(failed)] < 0 ? "The bundled C compiler could not be started."
                                                              : "The bundled C compiler reported errors.");
    stage("compile", "done");

    // ---- link ----
    stage("link", "begin");
#if defined(_WIN32)
    const fs::path executable = options.output / "game.exe";
#else
    const fs::path executable = options.output / "game";
#endif
    bool stdcxx_after_objects = false;
    std::vector<std::string> link = link_driver(options, sms_cxx_link, stdcxx_after_objects);
    link.insert(link.end(), {"-o", executable.string()});
    for (const auto &object : objects) link.push_back(object.string());
    if (play) { const auto sdl3 = segarecomp_cli::sdl3_link_arguments(*options.sdl3_lib, options.output); link.insert(link.end(), sdl3.begin(), sdl3.end()); }
    if (stdcxx_after_objects) link.push_back("-lstdc++");
#if !defined(_WIN32)
    if (sms_needs_libm && !play) link.push_back("-lm");
#else
    (void)sms_needs_libm;   // the Windows C runtime carries <math.h>: no separate libm
#endif
    link.insert(link.end(), options.link_args.begin(), options.link_args.end());
    const fs::path link_log = object_dir / "link.log";
    segarecomp_cli::ProcessUsage link_usage;
    const auto link_started = Clock::now();
    int link_rc;
    {
      segarecomp_cli::ProfileSpan span(&g_profile, "link_exec");
      link_rc = run_process(link, link_log, {}, 0, g_profile.enabled() ? &link_usage : nullptr);
    }
    if (g_profile.enabled()) g_profile.record_link(link_usage, std::chrono::duration<double, std::milli>(Clock::now() - link_started).count());
    log.line("$ (link)");
    log.line("# link target=" + executable.filename().string());
    log.append_file(link_log);
    if (link_rc != 0)
      return set_symbol_collision(options, link_log)
                 ? fail(options, log, sha, "link", 3, "The mod set program could not be linked: two native mods may define the same external symbol (see build.log).", "E_SET_NATIVE_LINK")
                 : fail(options, log, sha, "link", 3, "The native program could not be linked.");
    if (g_profile.enabled()) {
      std::vector<std::string> final_set;
      std::uint64_t generated_c = 0;
      for (const auto &object : objects) final_set.push_back(object.string());
      for (const auto &unit : units) { std::error_code size_ec; const auto n = fs::file_size(unit, size_ec); if (!size_ec) generated_c += n; }
      g_profile.mark_final(final_set, {});
      g_profile.set_size("generated_c", generated_c);
      g_profile.set_size("executable", fs::file_size(executable, ec));
    }
    fs::remove_all(object_dir, ec);
    stage("link", "done");
    write_status(options, sha, "ok", "done", "", sms_provenance + data_status + options.sms_mod_status + options.set_status + sms_images + aot_policy_json(options, log, sha, false));
    std::cout << "@result ok executable=" << executable.string() << std::endl;
    return 0;
  } catch (const std::exception &error) {
    return fail(options, log, sha, "analyze", 1, std::string("Cannot read the ROM: ") + error.what());
  }
}
}  // namespace
