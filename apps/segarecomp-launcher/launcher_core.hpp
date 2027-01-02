#pragma once

// Orchestration only: locate the packaged toolchain, derive the per-user cache entry for a ROM, run
// `segarecomp build` and launch the produced native program. No recompilation logic lives here.

#include <SDL3/SDL.h>

#include "process_tree.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace segarecomp::mod { struct Manifest; }

namespace launcher {

struct DataEnvironment;   // data_location.hpp (not included here: that header includes library_catalog.hpp, which needs this one)
struct RecoveryResult;

struct Layout {
  std::filesystem::path root;         // directory holding bin/, toolchain/, runtime/, sdl3/
  std::filesystem::path cli;          // segarecomp build driver
  std::filesystem::path cc;           // bundled zig
  std::filesystem::path runtime;      // runtime/platforms/genesis (runtime/, viewer/, compat/)
  std::filesystem::path runtime_sms;  // runtime/platforms/master-system (runtime/, headless/, viewer/); libs/ are siblings of platforms/
  std::filesystem::path sdl_include;
  std::filesystem::path sdl_lib;
  std::filesystem::path runtime_root; // runtime/ (mirrors the repository: platforms/, libs/); `segarecomp sega-cd build --runtime-dir`
  std::string problem;                // non-empty when the package is incomplete
  std::string scd_build_problem;      // SEG-078-T003: non-empty when this installation cannot build Sega CD games (the Sega CD runtime sources are missing)
};

struct RomView {
  std::filesystem::path path;
  std::string sha256;
  std::string title;
  std::string platform;               // "Genesis / Mega Drive" / "Master System" when supported
  std::string platform_id;            // the console ("genesis", "saturn", "dreamcast", ...) when supported, else empty
  bool supported_platform = false;
  // Master System only. The header never identifies the mapper: it is declared by the user (selection control or the
  // headless --mapper option) or by a sidecar manifest `<rom>.mapper.json`, and never defaulted.
  // Genesis (SEG-122-T009, ADR 0268): "lock_on" when this image is recognized as a lock-on cartridge (or an explicit choice overrides it, see LibraryEntry::mapper_explicit),
  // "" for the standard cartridge. It is a build option of the one ROM: it joins the cache identity and the metadata, and a standard record is byte-for-byte what it was.
  std::string mapper;                 // "sega" / "rom_only" (empty until declared)
  std::string cartridge_note;         // Genesis: why an image that resembles a lock-on cartridge was not recognized as one ("" otherwise)
  std::filesystem::path mapper_manifest;  // sidecar manifest when present
  std::string mapper_manifest_sha256;
  [[nodiscard]] bool needs_mapper() const { return platform_id == "master-system" && mapper.empty() && mapper_manifest.empty(); }
  // AOT optimization policy (ADR 0096), the same two values as `segarecomp build --aot-policy`. Compatibility is the default for every
  // platform. Optimized is Genesis M68K (ADR 0096) and, SEG-057-T002 (ADR 0119), an EXPERIMENTAL Master System policy that is offered only
  // when the product CLI itself states it is available (`sms_optimized_available`, from `aot-policy-identity --platform master-system`):
  // nothing the product does not support is advertised. The launcher never sees a model, threshold or schema.
  std::string aot_policy = "compatibility";
  bool sms_optimized_available = false;
  [[nodiscard]] bool supports_optimized() const { return platform_id == "genesis" || (platform_id == "master-system" && sms_optimized_available); }
  [[nodiscard]] bool optimized() const { return supports_optimized() && aot_policy == "optimized"; }
  // SEG-049: the EXPERIMENTAL model family of Genesis Optimized ("v1" = default, "gen2" = explicit opt-in), forwarded verbatim to `segarecomp
  // build --aot-model`. It is an opaque product option: the launcher knows no model, threshold, schema or compatibility rule. It is a Genesis
  // option only: a Master System request never carries or displays it.
  std::string aot_model = "v1";
  [[nodiscard]] bool optimized_gen2() const { return platform_id == "genesis" && optimized() && aot_model == "gen2"; }
  // ADR 0383: the recompilation map Optimized compiles with (the exact image's code starts; recomp_maps.hpp), empty = none. Filled by maps::attach, independently of any mod.
  std::filesystem::path recomp_map;
  std::string recomp_map_sha256;
  [[nodiscard]] bool uses_map() const { return platform_id == "genesis" && optimized() && !recomp_map_sha256.empty(); }
  // Genesis console region (SEG-055): a RUN-TIME choice exported to the game as SEGARECOMP_GENESIS_REGION; it is not part of the cache
  // identity (one native build serves every region). "usa" (default, the historical console), "japan", or "europe" (PAL: admitted, but the
  // machine runs at 60 Hz; 50 Hz timing is not implemented and the UI says so, see region_note). The initial value is a hint from
  // the header's region field; an intrinsically ambiguous field keeps the default and is flagged (`region_ambiguous`).
  std::string region = "usa";
  bool region_ambiguous = false;
  [[nodiscard]] bool supports_region() const { return platform_id == "genesis"; }
  // Advanced, default OFF (changes the generated program, so it is part of the cache identity): run the build-time preparation passes
  // with a strict VDP H-interrupt policy so a RAM-resident H-interrupt vector stops the pass and its byte-guarded copy alias / RAM thunk
  // can be derived (ADR 0049) instead of the interrupt being counted and dropped. Forwarded as `segarecomp build --hint-alias-discovery 1`.
  bool hint_alias_discovery = false;
  [[nodiscard]] bool supports_hint_alias_discovery() const { return platform_id == "genesis"; }
  // ADR 0291: ask the build for the verified native GEMS sound replacement (`segarecomp build --sound-driver gems`). Default off (the original Z80 driver as generated native
  // code). It changes the generated program, so it is part of the cache identity; the build refuses it unless the game's driver is a verified GEMS image.
  // SEG-122 (ADR 0266): the selected VARIANT of this library game. Vanilla (`patch_identity` empty) behaves exactly as before. For a Patched variant
  // `path` and `sha256` still name the ORIGINAL game (library identity, per-game widescreen preferences; the file is never modified); the build
  // materializes the verified patched image from `patch_package` into its own partial folder and compiles THAT, and the identity of what was compiled
  // is `patch_target_sha256`. Nothing here is a ROM digest of the patched bytes except that field.
  std::string patch_identity;                  // SHA-256 of the installed package's manifest (empty = Vanilla)
  std::filesystem::path patch_package;         // the installed copy of the .segapatch
  std::string patch_target_sha256;             // verified digest of the patched image
  // SEG-124 (ADR 0267): the package's native provider source (a trusted native-source patch; empty = none). The build re-verifies the package itself and compiles the source it carries;
  // the source digest, the ABI version and the required host capabilities are part of the build identity. `patch_native_approved` is the user's approval of this exact package.
  std::string patch_native_source_sha256;
  unsigned patch_native_abi = 0, patch_native_caps = 0;
  bool patch_native_approved = false;
  [[nodiscard]] bool patch_native() const { return !patch_native_source_sha256.empty(); }
  std::string patch_label;                     // "<name> <version>" (UI and logs only)
  std::string patch_options;   // ADR 0381: the package's viewer options (presentation_options_text), handed over like the two below
  std::string patch_widescreen, patch_side_style;   // the verified package's typed presentation defaults ("" = none); handed to the viewer, never provenance
  [[nodiscard]] bool patched() const { return !patch_identity.empty(); }
  // SEG-137-T007 (ADR 0296): a single-mod Luau-only schema 3 package selected as this game's version (mutually exclusive with a schema 1/2 patch). `path` and `sha256` stay the ORIGINAL game; the
  // build (`segarecomp build --luau-package`) derives the package's effective image itself and links the verified scripts into the program. Empty identity = no mod: every Vanilla and schema 1/2 key
  // stays byte-for-byte what it was. Fill it with select_luau_mod; never by hand.
  std::string luau_identity;                   // package identity (64 hex)
  std::filesystem::path luau_package;          // the installed copy of the .segapatch
  struct ModFile { std::string identity; std::filesystem::path package; };
  std::vector<ModFile> luau_members;           // ADR 0435: the packages of a mod set, in its order; `luau_identity` is then the set's and `luau_package` is empty
  std::string luau_effective_sha256;           // digest of the image that is compiled and run
  std::string luau_pin;                        // the pinned Luau compiler (it determines the bytecode, so it is part of the executable identity)
  std::string luau_label;                      // "<name> <version>" (UI and logs only)
  // SEG-143-T008: the same single-mod slot also holds a NATIVE ABI 2 package (`luau_native`; `luau_pin` then names the ABI). Native code runs only with the user's approval of this exact identity.
  bool luau_native = false, luau_approved = true;
  bool luau_data = false;   // a schema 3 DATA-ONLY package: its verified effective image is compiled as a distinct variant (`--data-package`); nothing executes from the package
  [[nodiscard]] bool luau_mod() const { return !luau_identity.empty(); }
  // The identity of the selected variant of the original game: a schema 1/2 patch or a schema 3 mod ("" = Vanilla). Recorded on the build so no build can pass for another variant.
  [[nodiscard]] const std::string &variant_id() const { return patched() ? patch_identity : luau_identity; }
  // The digest of the image that is actually compiled and run: the verified patched image for a Patched variant, else the original.
  [[nodiscard]] const std::string &effective_sha256() const { return patched() ? patch_target_sha256 : luau_mod() ? luau_effective_sha256 : sha256; }
  // ADR 0390: a Saturn disc's two other inputs, filled by saturn::attach from the library: the installed recompilation map of this disc and the BIOS image that map names.
  // `firmware_sha256` is what the map requires; `firmware` is empty until the player has chosen that image. `path` is the disc, `sha256` the digest of its data track.
  std::filesystem::path firmware;
  std::string firmware_sha256;
  std::vector<std::string> disc_digests;            // ADR 0433: the further discs of the game its map names, and
  std::vector<std::filesystem::path> more_discs;    // where they are; a build needs all of them
  bool automatic_map = false;   // ADR 0424: no map is installed, but the build can make one from the disc for this BIOS image; `aot_policy` is then the build mode
  std::filesystem::path found_folder; // ... and where the game leaves programs it unpacked and the build did not know
  std::size_t found_programs = 0;     // how many are there
  bool compat_known = false;          // ROM-hash-bound analysis metadata ships with this release
  std::string error;                  // non-empty: unreadable/too large
};

// The region hint of a Genesis header's region-support field ($1F0-$1FF, 16 bytes). Two encodings exist: old-style letters J/U/E and a
// newer single hexadecimal bitfield digit (bit0 Japan NTSC, bit2 Americas NTSC, bit3 Europe PAL). A lone "E" is valid in BOTH (Europe, or
// the hex digit 0xE = Asia + Americas + Europe), so it is reported as ambiguous and keeps the default; the explicit selection is the override.
struct RegionHint { std::string region = "usa"; bool ambiguous = false; };
[[nodiscard]] std::string clean_title(const std::string &raw);  // printable ASCII, single spaces, trimmed
// Genesis header title (domestic 0x120 / overseas 0x150, 48 bytes each) as clean ASCII: Shift-JIS full-width Latin is decoded, a field
// holding anything else (katakana, stray bytes) is skipped, and the file name (without its (...)/[...] tags) is the last resort.
[[nodiscard]] std::string genesis_header_title(const std::vector<std::uint8_t> &bytes, bool domestic_first, const std::string &file_stem);
[[nodiscard]] std::string region_note(const std::string &region);
// The region the build's Z80 observation ran under (empty for an older/Master System entry) and the note shown when the selected run-time
// region differs from it (Z80 coverage is established for the observed region only).
[[nodiscard]] std::string read_observed_region(const std::filesystem::path &entry);
[[nodiscard]] std::string region_coverage_note(const std::string &observed, const std::string &selected);
[[nodiscard]] RegionHint region_hint_from_header_field(const std::string &field);
// Region profiles the runtime accepts: usa, japan and europe (Europe PAL runs on the 60 Hz schedule; 50 Hz timing is not implemented, see region_note).
[[nodiscard]] bool region_executable(const std::string &region);
// Empty when the game may be launched; otherwise the plain-language reason it must not be (an unknown region name).
struct PresentationDefaults { std::string widescreen, side_style, options; bool operator==(const PresentationDefaults &) const = default; };   // "" = none stated
[[nodiscard]] std::string launch_refusal(const RomView &rom, PresentationDefaults *mod_defaults = nullptr);
// Applies the per-launch environment of the child game to `environment` (never the launcher's own process environment).
void apply_game_environment(SDL_Environment *environment, const RomView &rom);

// SEG-131 (ADR 0278): where a Genesis game's player data lives -- <library>/saves/genesis/<original sha256>/{vanilla | patches/<patch identity>}/ holding
// cartridge.srm / cartridge.eep and states/{quick,slot-1..5}.sgstate. It is keyed on the full, validated identities (never on a title or a build hash), sits in the
// library (never in the cache's disposable build folders), and vanilla and patched versions are separate by default. Empty when the game is not a Genesis cartridge
// or an identity is not a 64-digit hex digest.
[[nodiscard]] std::filesystem::path genesis_save_dir(const RomView &rom);
// SEG-132 (ADR 0279): where a Master System game's save states live -- <library>/saves/master-system/<cartridge sha256>/<mapper>/ holding states/{quick,slot-1..5}.sgstate. The folder is
// keyed on the cartridge digest AND the declared mapper (a sidecar manifest contributes its own digest), so a state of one mapping is never even listed under another; the viewer's
// state container carries the same facts and refuses a mismatch regardless of where a file was copied. No cartridge battery memory is persisted (the board contract cannot identify it).
// Empty when the game is not a Master System cartridge, the digest is not lowercase hex, or no mapper has been declared.
[[nodiscard]] std::filesystem::path sms_save_dir(const RomView &rom);
// A disc that is an ordinary one-file game: a Saturn one in any container, or a Dreamcast GD-ROM in a CHD. Any other belongs to the Sega CD.
[[nodiscard]] bool one_file_disc(const std::filesystem::path &path);

// The file of a 32X cartridge's battery memory (empty for any other console): <library>/saves/32x/<cartridge sha256>/cartridge.srm.
[[nodiscard]] std::filesystem::path s32x_save_file(const RomView &rom);
// The player's data folder of whatever console `rom` is (empty for a game with none): genesis_save_dir or sms_save_dir.
[[nodiscard]] std::filesystem::path game_save_dir(const RomView &rom);
// What the viewer reported about the player's data in the run log of a finished session (the VIEWER_PERSIST lines).
struct SaveOutcome {
  bool load_refused = false;      // the save file was refused before any guest instruction (wrong size / not a regular file / unreadable)
  bool committed = false;         // the session ended cleanly and the new save replaced the old one
  bool not_saved = false;         // the session did not end by the player (typed stop, budget, host error): nothing was written, the previous save was kept
  bool commit_failed = false;     // the session ended cleanly but the previous save was kept
  std::string detail;             // the viewer's reason, for the player
};
[[nodiscard]] SaveOutcome read_save_outcome(const std::filesystem::path &run_log);

[[nodiscard]] Layout locate_layout();
[[nodiscard]] std::filesystem::path cache_root();   // SEGARECOMP_CACHE_DIR, else the data root named by the saved data-location file (data_location.hpp), else default_cache_root()
[[nodiscard]] std::filesystem::path default_cache_root();
[[nodiscard]] std::filesystem::path data_bootstrap_file();
// Another Segarecomp process uses the same data location (data_location.hpp InstanceMarker); always false with SEGARECOMP_CACHE_DIR, which is outside that protocol.
[[nodiscard]] bool other_launcher_running();
// SEG-150-T009: the environment overrides as the data-location core wants them, and what the startup recovery of a pending move did (RecoveryAction::none when
// nothing was pending, or when SEGARECOMP_CACHE_DIR governs the cache so that no recovery runs). Both are read from the same once-per-process state cache_root() uses.
[[nodiscard]] DataEnvironment data_environment();
[[nodiscard]] RecoveryResult startup_recovery();
// Per-user persistent data: the library catalog, covers, viewer settings and screenshots. It lives beside, never inside, the disposable
// build folders (`games/`, `zig-cache/`) that cache maintenance is allowed to touch. SEGARECOMP_LIBRARY_DIR overrides it.
[[nodiscard]] std::filesystem::path library_root();
// SEG-150-T007: where the launcher's three locations come from, for the read-only Settings > Storage & Data explanation. `*_overridden` is true when the
// matching environment variable (SEGARECOMP_CACHE_DIR / SEGARECOMP_LIBRARY_DIR / SEGARECOMP_HOME) is set, which is exactly when cache_root() /
// library_root() / locate_layout() take it instead of the default. The paths are the effective ones (what the launcher really uses).
struct EffectivePaths {
  std::filesystem::path cache, library, home;
  bool cache_overridden = false, library_overridden = false, home_overridden = false;
  // SEG-150-T008: the data root was chosen by the saved data-location file (not the default, not an environment variable); the file's path; why a saved location is
  // not in use (damaged, unavailable, shadowed by an environment variable), "" when nothing needs saying.
  bool relocated = false;
  bool saved_location_unavailable = false;   // a valid saved location whose folder is missing (unplugged drive): the default is used and a move is refused
  std::filesystem::path bootstrap_file;
  std::string data_location_notice;
};
[[nodiscard]] EffectivePaths effective_paths(const Layout &layout);
[[nodiscard]] RomView inspect_rom_file(const std::filesystem::path &path, const Layout &layout);
// SEG-122-T009: the Genesis cartridge declaration a finished build recorded in its metadata ("" = standard, also for a build older than the record).
[[nodiscard]] std::string recorded_cartridge_mapper(const std::filesystem::path &entry);
// The segment of the cache key that names a game's build options (without a product policy identity): what tests pin so an ordinary game's identity can never move.
[[nodiscard]] std::string build_options_key(const RomView &rom);
// SEG-069-T005: the version of the host interface a generated program relies on (environment/arguments the launcher passes, the SDL3 major version, the
// package layout). Recorded in a finished build's metadata.json; bump it only when a change would stop an already-built program from running (older_build.hpp).
inline constexpr int runtime_contract = 1;
// The Master System baseline profile the launcher builds for (mirrors the machine library's one profile name).
inline constexpr const char *sms_profile = "sms2_ntsc_export";
[[nodiscard]] std::filesystem::path entry_dir(const RomView &rom, const Layout &layout);
// The installation's part of that identity: its path, except inside an AppImage (APPIMAGE and APPDIR set), which is mounted somewhere new on every start.
[[nodiscard]] std::string install_identity(const std::filesystem::path &root, const char *appimage, const char *appdir);
[[nodiscard]] bool entry_ready(const std::filesystem::path &entry);
[[nodiscard]] std::filesystem::path entry_executable(const std::filesystem::path &entry);
// The machine-readable `aot_policy` member of a finished build's status.json (a thin read; no human text is parsed).
struct PolicyReport {
  bool present = false;
  std::string requested;        // compatibility | optimized
  std::string requested_model;  // none | v1 | gen2
  std::string effective;        // broad | ml_region | ml_region_gen2 | admission_plan (the producer that actually ran)
  std::string reason;           // stable sanitized code (none, validator_rejected, ...)
  std::string fallback_class;   // stable class (none, producer_incompatible, producer_input, proposal_rejected, ...)
  std::string model_family;     // none | v1 | gen2
  std::string validator;        // accepted | rejected | not_run
  std::string map_sha256;       // ADR 0383: the recompilation map the program was compiled with ("" = none)
  std::string model, rank_policy, policy_identity, identity;  // product-provided identities (diagnostics / staleness only)
  long long selected_ppm = -1, admitted_ppm = -1;             // parts per million; -1 when not reported
  bool fallback = false;        // Optimized was requested but the build is the broad (Compatibility) program
};
[[nodiscard]] PolicyReport read_policy_report(const std::filesystem::path &entry);

// ADR 0291: the machine-readable `audio_implementation` member of a finished build's status.json - the audio implementation the executable Play will launch
// was actually built with. Every value is a recorded build fact; the launcher never infers it from the ROM title, the file name or the current selection, and an
// unrecognised or malformed record is "unknown", never a compatibility claim.
struct AudioReport {
  enum class State { not_recorded, known, unknown };
  State state = State::not_recorded;
  std::string kind;                // native_driver | original_z80_aot
  std::string driver, version, verification;   // native: "gems", "2.5" or "unknown", build_qualified | reference_checked
  std::string audio_status;        // supported | degraded
  std::string observed_fault;      // the first unsupported operation the build's own start-up run met ("none" when none)
  long long commands = -1, sequences = -1, dac_samples = -1, alternative_forms = -1;
  bool rewrites_own_code_known = false, rewrites_own_code = false;
  // ADR 0291 (record schema 2; schema 1 records leave these at their defaults, which read as "not recorded / automatic unknown")
  int schema = 0;
  std::string selection;           // automatic | developer_override | "" (schema 1: explicit)
  std::string reason;              // original_supported | no_verified_replacement | original_aot_failure_verified_replacement | original_with_structural_alternatives | developer_override | explicit_selection
  std::string save_states;         // supported | "" (not recorded: a build from before native save states)
  long long implementation_version = -1;
};
[[nodiscard]] AudioReport read_audio_report(const std::filesystem::path &entry);
// Primary row value and explanatory text of a report (human wording lives here, identifiers stay machine-readable in the record).
[[nodiscard]] std::string audio_headline(const AudioReport &report);
[[nodiscard]] std::string audio_detail(const AudioReport &report);
// User-facing wording of a report (one short line; empty when there is nothing to say).
[[nodiscard]] std::string policy_summary(const PolicyReport &report);
// Advanced diagnostics text (producer, model/identity, fractions, validator, fallback class/reason); sanitized product fields only.
[[nodiscard]] std::string policy_details(const PolicyReport &report);
// The ROM-independent policy identity printed by `segarecomp aot-policy-identity` (empty when the tool cannot be run). The launcher keys its cache on
// it instead of reproducing any model/schema/contract compatibility rule. Memoized per (tool, policy, model).
// Memo only (empty when not resolved yet or the last attempt failed); never runs the tool, so it is cheap enough for every UI frame.
[[nodiscard]] std::string product_policy_identity_memo_lookup(const std::string &key);
[[nodiscard]] std::string product_policy_identity_cached(const Layout &layout, const std::string &policy, const std::string &model,
                                                         const std::string &platform = "genesis");
// Runs the product tool (blocking, up to a few seconds): call it from a worker, never from the UI thread.
[[nodiscard]] std::string product_policy_identity(const Layout &layout, const std::string &policy, const std::string &model,
                                                  const std::string &platform = "genesis");
// Forgets every memoized product identity (test seam: lets a test model a changed shipped model for the same tool path).
void reset_policy_identity_memo_for_tests();
// The identity a ROM's Optimized request is keyed on (platform-aware: Genesis passes its model family, Master System none), blocking / memo-only.
[[nodiscard]] std::string rom_policy_identity(const Layout &layout, const RomView &rom);
[[nodiscard]] std::string rom_policy_identity_cached(const Layout &layout, const RomView &rom);
// The product CLI's statement that the experimental Master System Optimized policy is available (blocking, worker only / memo-only).
[[nodiscard]] bool sms_optimized_available_blocking(const Layout &layout);
[[nodiscard]] bool sms_optimized_available_cached(const Layout &layout);
// A finished entry is reusable only when it exists AND its recorded request/identity still equal the current request (a stale or foreign
// entry that somehow shares a directory is rebuilt, never reused).
[[nodiscard]] bool entry_ready_for(const std::filesystem::path &entry, const RomView &rom, const Layout &layout);

// SEG-137-T007: selects the verified Luau-only package at `package` as the version of `rom` (a Genesis game whose original image is `rom.path`). Everything the product's build re-verifies is checked
// here first so the user gets a plain-language refusal instead of a failed build: a valid schema 3 package, Luau-only, Genesis, only the capabilities the live path grants, no native ABI 2 provider,
// and an original image the package declares. Returns "" on success (fields filled) or the refusal (`rom` untouched). A package never replaces a selected schema 1/2 patch: that is refused too.
[[nodiscard]] std::string select_luau_mod(RomView &rom, const std::filesystem::path &package);
// SEG-143-T008: the build-time reverification of the selected schema 3 mod (`rom.luau_*`): the installed copy parses as a valid package whose identity is the selected one, its effective image for the
// ORIGINAL game file is the recorded one, and native code is approved for exactly this identity. Returns "" or the plain-language refusal; nothing is modified.
// `defaults`, when given and verification passes, receives the presentation defaults of the VERIFIED stored package (explicit, else the geometry-derived fallback).
[[nodiscard]] PresentationDefaults mod_presentation_defaults(const segarecomp::mod::Manifest &manifest);
[[nodiscard]] std::string verify_installed_mod(const RomView &rom, PresentationDefaults *defaults = nullptr);
// SEG-122: the package identity a finished build recorded in metadata.json ("" for a Vanilla build).
[[nodiscard]] std::string read_variant_identity(const std::filesystem::path &entry);
// ---- SEG-057-T002 (ADR 0119): the Optimized -> Compatibility restart contract (shared by the window and the headless `--run`) ----
// A generated Master System program that stops on the typed selective-admission outcome (Z80_ERROR_UNADMITTED_PC) exits with this status
// (platforms/master-system/runtime/sms_machine.h SMS_EXIT_Z80_UNADMITTED_PC; pinned equal by launcher_policy_test). No other end of a run
// produces it: a crash, a signal, any other guest or platform error, a host error and a user quit all have other statuses.
inline constexpr int sms_exit_unadmitted_pc = 7;
enum class RunVerdict { clean, unadmitted_pc, failed };
// `unadmitted_pc` only for a Master System program that was built Optimized and exited with exactly sms_exit_unadmitted_pc.
[[nodiscard]] RunVerdict classify_game_exit(const RomView &rom, int exit_code);
// The same ROM with the Compatibility policy (the one-shot restart target). Never carries a Genesis model.
[[nodiscard]] RomView compatibility_view(RomView rom);
[[nodiscard]] std::string unadmitted_restart_notice();
// REQUESTED vs EFFECTIVE (the entry's status.json is the single source of truth, read through PolicyReport): the program that actually runs is
// Optimized only when the build really applied the selective policy. A build-time fallback (requested optimized, effective broad) runs Compatibility.
[[nodiscard]] bool effective_optimized(const PolicyReport &report);
[[nodiscard]] std::string effective_mode(const PolicyReport &report);  // "optimized" | "compatibility"
// The view whose policy is what RUNS (the restart decision is about the running program, never about the request).
[[nodiscard]] RomView running_view(RomView rom, const PolicyReport &report);
// The Running-screen label: names the effective program, says when an Optimized request fell back at build time, and keeps the restart wording apart.
[[nodiscard]] std::string running_label(const PolicyReport &report, bool restarted);
// What to do when a run ends: the single decision shared by the window and the headless `--run`. `already_restarted` makes the restart
// one-shot per user request (a Compatibility program can never classify as unadmitted_pc, and a second request is never made).
struct RestartDecision { bool restart = false; RomView next; std::string notice; };
[[nodiscard]] RestartDecision decide_after_exit(const RomView &rom, int exit_code, bool already_restarted);
// The same decision for every console: a Genesis program says why it stopped in its run log, and its exit status is 0 then too (ADR 0383). An Optimized Genesis program that reached
// code its map or model left out ends with the typed `unresolved_indirect_target` and restarts once, from reset, in Compatibility.
[[nodiscard]] RestartDecision decide_after_stop(const RomView &rom, int exit_code, const std::filesystem::path &run_log, bool already_restarted);
[[nodiscard]] std::string read_tail(const std::filesystem::path &path, std::size_t max_bytes);
// The window's question after a play ended on code its build does not contain (the headless `--run` keeps decide_after_stop's own one restart).
// `stop_class` is "" for any other ending. Genesis says it in its run log, Master System Optimized with its typed exit status.
[[nodiscard]] std::string missing_code_stop(const RomView &rom, int exit_code, const std::filesystem::path &run_log);
// Sega CD: the typed stop classes that mean code the build left out.
[[nodiscard]] bool scd_missing_code_class(const std::string &stop_class);
// The other builds worth trying: without the recompilation map while Optimized used one, and Compatibility while anything else was running.
struct RetryOffer { bool without_map = false, compatibility = false; };
[[nodiscard]] RetryOffer retry_offer(bool optimized, bool used_map);
[[nodiscard]] std::string host_description();

enum class StageState { pending, running, done };
// How a finished BuildJob ended. `cancelled` is a deliberate user stop (SEG-069-T001): it is neither a failure nor a success, leaves no artifact of
// the attempt behind and never replaces the previously completed entry.
enum class BuildOutcome { running, succeeded, failed, cancelled };

// One asynchronous `segarecomp build`; poll from the UI thread.
class BuildJob {
public:
  static constexpr int stage_count = 4;  // analyze, generate, compile, link
  // `cancelled_at_start` models a cancel acknowledged before the worker began: the job then ends `cancelled` without spawning or touching disk.
  BuildJob(RomView rom, Layout layout, bool cancelled_at_start = false);
  ~BuildJob();
  BuildJob(const BuildJob &) = delete;
  BuildJob &operator=(const BuildJob &) = delete;

  [[nodiscard]] bool finished() const { return finished_.load(); }
  [[nodiscard]] bool succeeded() const { return ok_.load(); }
  [[nodiscard]] BuildOutcome outcome() const;
  // Asks the attempt to stop: terminates `segarecomp build` and everything it started, then removes this attempt's own `<entry>.partial`
  // folder. Returns true when the request was accepted (the job ends as `cancelled`; call again freely: it is idempotent), false when it
  // came too late because the finished build is already being published (or its failure recorded) or has ended (then the outcome is that of the build).
  // The job reports finished() only after the work is quiescent and the cleanup is done.
  bool request_cancel();
  [[nodiscard]] bool cancel_requested() const { return cancel_.load(); }
  [[nodiscard]] StageState stage(int index) const { return static_cast<StageState>(stages_[index].load()); }
  [[nodiscard]] std::string message() const;
  [[nodiscard]] std::filesystem::path entry() const { return entry_; }
  void wait();

private:
  void run();
  RomView rom_;
  Layout layout_;
  std::filesystem::path entry_;
  std::atomic<int> stages_[stage_count]{};
  std::atomic<bool> finished_{false};
  std::atomic<bool> ok_{false};
  std::atomic<bool> cancel_{false};
  std::atomic<bool> cancelled_{false};
  std::atomic<bool> built_experimental_{false};
  bool publishing_ = false;  // guarded by mutex_: the point of no return after which a cancel request is refused
  ProcessTree tree_;
  mutable std::mutex mutex_;
  std::string message_;
  std::thread thread_;
};


// SEG-078-T003 (ADR 0205): one asynchronous `segarecomp sega-cd build` of a Sega CD game (the user's CUE sheet, and BIOS or the native firmware), the self-service build. It runs the
// product CLI (multi-pass: emit, compile with the bundled compiler, run a build pass, admit what the machine itself proves, confirm) in
// `<out_dir>.partial`, parses its `@stage`/`@round`/`@result` lines, and publishes by rename. Cancellation terminates the CLI and everything it started and
// removes the attempt's own folder; a finished build is never replaced by a cancelled or failed attempt. Poll from the UI thread.
// SEG-103-T007: the three build choices. One value, so file-first and Optimized (mutually exclusive in the product CLI) cannot be combined.
enum class ScdBuildMode { compatibility, file_first, optimized };
inline constexpr const char *scd_build_default_budget = "300000000";   // the default --budget of `segarecomp sega-cd build` (a build pass is always bounded)
[[nodiscard]] const char *scd_build_mode_code(ScdBuildMode mode);   // "compatibility" | "file_first" | "optimized"
struct ScdBuildRequest {
  std::filesystem::path bios, cue, out_dir;   // bios: empty with native_firmware; out_dir receives program-viewer[.exe], program[.exe], status.json, build.log
  bool native_firmware = false;   // SEG-154-T010 (ADR 0366): `--firmware native` instead of `--bios`; a mod must declare that it supports it (ADR 0373)
  ScdBuildMode mode = ScdBuildMode::file_first;   // the next build's choice: File-first unless the user chose Compatibility or the EXPERIMENTAL Optimized (ADR 0208, 0363)
  bool default_mode = true;   // the user chose nothing: a disc whose files cannot be listed is then built as Compatibility (and says so) instead of failing
  // SEG-148-T016 (ADR 0359): the Modded build of an installed mod package ("" = Vanilla). A package that edits the disc is built by `segarecomp mod disc-build` (the program and the patched copy of the
  // disc overlay lie in out_dir/modded and out_dir/disc-overlay.bin); any other by the ordinary `sega-cd build` on the user's own disc with the mod linked in. The caller has checked the user's approval.
  std::filesystem::path package;
  std::string package_identity;
  bool edits_disc = false;
  // ADR 0407: the recompilation map of this disc, or "" for none. Asked on the build's own thread (it may reach the official catalog), only for a File-first build of the user's own disc; a
  // disc without a map is built as before.
  std::function<std::filesystem::path()> map;
};
// SEG-148-T016: what a build may be PUBLISHED on. status.json is read as JSON (its layout carries no meaning): a document that does not parse, names a member twice
// or is larger than 16 MiB says nothing. `mod_package_identity` is the top-level `mod.package_identity` the product records for the package it linked ("" = none).
struct ScdBuildStatus { bool ok = false, file_first = false, file_first_unavailable = false; std::string mod_package_identity, outcome, outcome_stop; };   // outcome: status.json `outcome.class` / `outcome.stop.class` ("" = none)
[[nodiscard]] ScdBuildStatus read_scd_build_status(const std::string &status_text);
// The product options that request the mode (empty for Compatibility; `--file-first structural`, or `--file-first auto` for the default, ADR 0363; `--aot-policy optimized --aot-model gen2`). The launcher knows no
// model, threshold, compatibility rule or inventory logic.
[[nodiscard]] std::vector<std::string> scd_build_policy_arguments(ScdBuildMode mode, bool default_mode = false);
// SEG-103-T007: what the product's final emission says about the file-first inventory (status.json `file_first`, null when the build was not file-first). Read
// independently of `aot_policy`: a file-first program is built under the Compatibility AOT policy. Counts only; `complete` false is never presented as complete.
struct ScdFileFirstReport {
  bool present = false, complete = false;
  std::string policy;
  long long files = 0, images = 0, oversize_files = 0, no_structure_files = 0, duplicate_files = 0, compiled_offsets = 0;
};
[[nodiscard]] ScdFileFirstReport read_scd_file_first_report(const std::string &status_text);
[[nodiscard]] std::string scd_file_first_sentence(const ScdFileFirstReport &report);
// The build mode a finished emission actually has, from the product's own structured members (never from what was requested): "file_first" when status.json
// carries a file_first object, "optimized" when the experimental policy was effective, else "compatibility".
[[nodiscard]] std::string scd_effective_build_mode(const std::string &status_text);
// What the product's final emission says about the policy (status.json `aot_policy`; thin typed read, no human text parsed).
struct ScdPolicyReport {
  bool present = false;
  std::string requested, effective, reason, failed_image;
  bool fallback = false;
  long long broad_entries = 0, admitted_entries = 0;
  long long m3_images = 0, m3_broad_entries = 0, m3_admitted_entries = 0;   // the scored game modules only (firmware and boot code are never scored)
};
[[nodiscard]] ScdPolicyReport read_scd_policy_report(const std::string &status_text);
// One plain sentence for the build summary (empty for a Compatibility build).
[[nodiscard]] std::string scd_policy_sentence(const ScdPolicyReport &report);
class ScdBuildJob {
public:
  static constexpr int stage_count = 6;  // generate, compile, link, discovery pass, confirm, viewer
  static const char *stage_label(int index);
  ScdBuildJob(ScdBuildRequest request, Layout layout, bool cancelled_at_start = false);
  ~ScdBuildJob();
  ScdBuildJob(const ScdBuildJob &) = delete;
  ScdBuildJob &operator=(const ScdBuildJob &) = delete;
  [[nodiscard]] bool finished() const { return finished_.load(); }
  [[nodiscard]] BuildOutcome outcome() const;
  bool request_cancel();
  [[nodiscard]] bool cancel_requested() const { return cancel_.load(); }
  [[nodiscard]] StageState stage(int index) const { return static_cast<StageState>(stages_[index].load()); }
  [[nodiscard]] int round() const { return round_.load(); }
  [[nodiscard]] std::string message() const;       // a failure line, or the progress line while running
  [[nodiscard]] std::string summary() const;       // after success: the plain-language outcome of the build (what the program covers)
  [[nodiscard]] bool built_experimental() const { return built_experimental_.load(); }   // the product's EFFECTIVE policy was the experimental one
  [[nodiscard]] std::string built_mode() const;                       // SEG-103-T007: the EFFECTIVE mode of the published build (scd_effective_build_mode), "" before success
  [[nodiscard]] std::string outcome_class() const;                    // the product's `outcome.class` of the published build, "" before success or unrecorded
  [[nodiscard]] std::string outcome_stop() const;                     // and the stop class of an unresolved run
  [[nodiscard]] ScdFileFirstReport file_first_report() const;         // the product's file_first inventory of the published build (present = false otherwise)
  [[nodiscard]] std::filesystem::path program() const;   // the viewer program of a successful build
  [[nodiscard]] std::filesystem::path disc_overlay() const;   // ADR 0363: the overlay the program plays over the user's disc (empty: the disc as it is)
  [[nodiscard]] std::string disc_overlay_sha256() const;
  [[nodiscard]] bool file_first_unavailable() const;          // the default File-first build was made as Compatibility: the disc's files cannot be listed
  // The build log to show: of the running attempt, or (`failed`) of the attempt that failed. A disc-edit build has one log per half (the original disc, then the patched copy).
  [[nodiscard]] std::filesystem::path log_file(bool failed) const;
  [[nodiscard]] const std::filesystem::path &out_dir() const { return request_.out_dir; }
  void wait();

private:
  void run();
  ScdBuildRequest request_;
  Layout layout_;
  std::atomic<int> stages_[stage_count]{};
  std::atomic<int> round_{0};
  std::atomic<bool> finished_{false};
  std::atomic<bool> ok_{false};
  std::atomic<bool> cancel_{false};
  std::atomic<bool> cancelled_{false};
  std::atomic<bool> built_experimental_{false};
  std::string built_mode_;                 // guarded by mutex_ (SEG-103-T007)
  ScdFileFirstReport file_first_;          // guarded by mutex_
  std::string outcome_, outcome_stop_;     // guarded by mutex_
  bool publishing_ = false;  // guarded by mutex_
  ProcessTree tree_;
  mutable std::mutex mutex_;
  std::string message_, summary_;
  std::filesystem::path overlay_;          // guarded by mutex_
  std::string overlay_sha_;                // guarded by mutex_
  bool file_first_unavailable_ = false;    // guarded by mutex_
  std::thread thread_;
};
// The viewer program name inside a build folder.
[[nodiscard]] std::filesystem::path scd_build_program(const std::filesystem::path &out_dir);

// The launcher's own copy of the plain-language reading of a typed refusal / stop class of the build (stable codes of the product CLI).
[[nodiscard]] std::string scd_frontier_text(const std::string &refusal);


// The launched native game; its output goes to <entry>/run.log.
class GameRun {
public:
  // `bind_installed_runtime`: also point the loader at the installed SDL3 (an earlier release's program was linked with the library folder of ITS
  // installation as run-time search path, which may no longer exist). Used only for such older builds.
  GameRun(const RomView &rom, const Layout &layout, const std::filesystem::path &entry,
          const std::vector<std::string> &extra_args = {}, bool bind_installed_runtime = false);
  // SEG-078-T002: an imported Sega CD viewer program. The executable and the log file are given (nothing is derived from a cache entry);
  // `extra_environment` adds per-launch variables of the child only (the launcher's own environment is never touched).
  GameRun(const RomView &rom, const Layout &layout, const std::filesystem::path &executable, const std::filesystem::path &log_file,
          const std::vector<std::string> &args, const std::vector<std::pair<std::string, std::string>> &extra_environment, bool bind_installed_runtime);
  ~GameRun();
  GameRun(const GameRun &) = delete;
  GameRun &operator=(const GameRun &) = delete;
  [[nodiscard]] bool started() const { return process_ != nullptr; }
  // Returns true once the game exited (exit code stored).
  bool poll();
  [[nodiscard]] int exit_code() const { return exit_code_; }

private:
  void start(const RomView &rom, const Layout &layout, const std::string &executable, const std::filesystem::path &log_file,
             const std::vector<std::string> &args, const std::vector<std::pair<std::string, std::string>> &extra_environment, bool bind_installed_runtime);
  SDL_Process *process_ = nullptr;
  int exit_code_ = 0;
};

} // namespace launcher
