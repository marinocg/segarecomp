#pragma once

// SEG-078-T002 (ADR 0204): Sega CD in the launcher, without a compiler. A Sega CD library entry is the user's BIOS image plus the user's disc
// (a CUE sheet), both referenced by path - never copied, never stored beyond path, size and SHA-256 - and, optionally, an IMPORTED generated-native
// viewer program: either BUILT on this computer by `segarecomp sega-cd build` (SEG-078-T003, ADR 0205: the launcher runs the product CLI with the bundled
// compiler; see ScdBuildJob in launcher_core.hpp) or IMPORTED from a developer build (platforms/sega-cd/README.md). Both paths end in the same
// verification below: a built program is imported through `attach_program` like any other, so it is bound to exactly these two files.
//
// SEG-154-T010 (ADR 0366): an entry can use the runtime's native firmware instead of a BIOS image (`firmware` "native"): no BIOS file is named, measured or passed, and its
// program must state `firmware.kind` native. Everything about the disc and the program below is the same.
//
// What the launcher can verify - and nothing more is claimed:
//   * the BIOS image: size (<= 128 KiB) and SHA-256, measured here;
//   * the disc: the program's own table names every disc file with its size and SHA-256; those files are looked up NEXT TO the CUE sheet (the CUE is
//     never parsed here) and measured. Sizes are checked at every status refresh, digests when a program is imported or re-verified; the generated
//     program itself re-verifies every file before the first guest instruction and answers with a typed refusal;
//   * the program: its file is hashed at import (SHA-256, size, modification time) and again before every launch; what it says about itself comes
//     from `<program> --describe` (runtime ABI, viewer or headless-only, the BIOS and disc it was built from). The claims are compared with the
//     measured files. A program whose claims cannot be obtained is `unverifiable`, never trusted. There is no manifest to edit.
//   * NOT verifiable here: that the program faithfully implements the disc - that is what the build-time evidence of the developer procedure is for.
//     "Verified" therefore means: unchanged since import, built for exactly these two files, and speaking this launcher's contract.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace launcher::scd {

// The contract version of the generated program (platforms/sega-cd/runtime/scd_runtime.h SCD_RUNTIME_ABI) this launcher speaks.
inline constexpr int supported_runtime_abi = 1;
inline constexpr std::uintmax_t max_bios_bytes = 0x20000U;           // the program refuses a larger image
inline constexpr std::uintmax_t max_cue_bytes = 64U * 1024U;         // a CUE sheet is a short text file; only its digest is taken
inline constexpr std::uintmax_t max_program_bytes = 3ULL << 30U;     // a generated program is far smaller; larger is refused before hashing
inline constexpr std::uintmax_t max_overlay_bytes = 1ULL << 30U;   // a disc overlay holds the changed bytes only, at most whole replaced tracks
inline constexpr std::size_t max_disc_files = 8;                     // the runtime's limit
inline constexpr int identity_version = 1;                           // the entry identity layout below

struct FileFact {
  std::string name;         // disc files: the name in the program's table (a plain file name, no directory)
  std::uint64_t size = 0;
  std::string sha256;
};

// The entry identity: SHA-256 of "segarecomp-sega-cd-entry-1\nbios <bios sha256>\ncue <cue sha256>\n". It is the `sha256` of the library entry
// (platform "sega-cd"), so a different BIOS or a different CUE sheet is a different game; the disc files and the program are bound to the entry, not
// part of its identity.
[[nodiscard]] std::string entry_identity(const std::string &bios_sha256, const std::string &cue_sha256);
// SEG-154-T010: the identity of an entry that uses the native firmware: SHA-256 of "segarecomp-sega-cd-entry-1\nfirmware native\ncue <cue sha256>\n" (another game than the same disc with a BIOS).
[[nodiscard]] std::string native_entry_identity(const std::string &cue_sha256);

// Why a launch or an import is refused. Every class has a stable code (`code()`) and a plain-language line (`message()`).
enum class Refusal {
  none,
  inputs_missing,          // no BIOS and/or no disc reference configured
  bios_missing,            // the BIOS file is not at its recorded place
  bios_unreadable,
  bios_too_large,
  bios_changed,            // size/SHA-256 differ from the recorded ones
  cue_missing,
  cue_changed,
  program_missing,         // no program imported
  program_file_missing,    // the imported program is not at its recorded place
  program_changed,         // size/time/SHA-256 differ from the import
  program_unverifiable,    // `--describe` could not be run or did not answer a well-formed statement
  program_abi_unsupported, // built for another runtime contract
  program_headless_only,   // not a viewer variant
  program_bios_mismatch,   // built for another BIOS image, or for the native firmware instead of a BIOS (or the reverse)
  program_disc_mismatch,   // built for another disc (no table file matches)
  disc_file_missing,
  disc_file_size_mismatch,
  disc_file_changed,       // SHA-256 differs
  unsupported_build,       // this installation cannot build Sega CD games (its Sega CD runtime sources are missing)
  // SEG-148-T016 (ADR 0359): the selected mod itself. None of these ever falls back to the original game.
  mod_package_missing,     // the installed package file is gone
  mod_package_changed,     // the stored package is no longer the package that was installed and approved
  mod_not_approved,        // it carries native code this user has not approved
  // SEG-154-T010: the limits of the native firmware
  firmware_region_unrecognized, // the disc's header names no region (ADR 0366 2.13; the codes are the contract's)
  firmware_region_unsupported,  // it names regions, none of which the native firmware supports
  program_firmware_stale,    // the program's native firmware has another ABI, or another console profile than this disc's
  program_firmware_invalid,  // what the program states about its native firmware does not add up
  native_mod_unsupported,    // the mod does not say that it supports it
};
[[nodiscard]] const char *code(Refusal r);
[[nodiscard]] std::string message(Refusal r, const std::string &detail = {});

// What a native program states about the firmware built into it (ADR 0366 2.13). Judged only by segarecomp::machine::sega_cd::judge_native_firmware.
struct FirmwareStatement {
  std::string version, profile, identity;
  std::uint32_t abi = 0;
  [[nodiscard]] bool stated() const { return !identity.empty(); }
  friend bool operator==(const FirmwareStatement &, const FirmwareStatement &) = default;
};
// The native firmware version this release builds into a program.
[[nodiscard]] std::string native_firmware_version();

// What a program claims about itself (`<program> --describe`).
struct Claims {
  Refusal refusal = Refusal::none;    // program_unverifiable when the statement was not obtained
  std::string detail;                 // sanitized reason
  int runtime_abi = 0;
  bool viewer = false;
  bool input_script_cartridge = false;   // SEG-154: its input scripts name the backup RAM cartridge (`ram-cartridge <bytes>`); absent in older programs
  std::string profile;                // "bios_image" | "synthetic"
  std::string program_identity;       // the program's build identity
  std::string disc_identity;
  std::uint64_t bios_size = 0;
  std::string bios_sha256;
  bool native_firmware = false;       // `firmware.kind` is native: the program has no BIOS (and refuses one)
  FirmwareStatement firmware;         // native only
  std::vector<FileFact> disc_files;
};
// Parses the one-line statement. Strict: unknown shapes, missing members, oversized text, non-hex digests, path-like file names, more than
// max_disc_files files, or a duplicate name are `program_unverifiable`.
[[nodiscard]] Claims parse_claims(const std::string &text);
// Runs `program --describe` (blocking; worker only), at most `timeout_ms`, and parses the statement.
[[nodiscard]] Claims describe_program(const std::filesystem::path &program, unsigned timeout_ms = 15000);

struct Digest {
  bool ok = false;
  std::string error;                  // "missing" | "unreadable" | "too_large" | "cancelled"
  std::uint64_t size = 0;
  std::string sha256;
};
// Streams a file through SHA-256. `limit` refuses a larger file before reading. `done` (optional) accumulates bytes read, `cancel` stops early.
[[nodiscard]] Digest hash_file(const std::filesystem::path &path, std::uintmax_t limit, std::atomic<std::uint64_t> *done = nullptr,
                               const std::atomic<bool> *cancel = nullptr);

// The imported program, as recorded in the library.
struct ProgramRecord {
  std::string path;                   // UTF-8, a reference; the program stays where the user (or the developer procedure) put it
  std::uint64_t size = 0;
  long long mtime = 0;                // unix seconds at import
  std::string sha256;                 // of the file at import
  std::string program_identity, disc_identity;
  int runtime_abi = 0;
  bool viewer = false;
  long long verified_at = 0;
  FirmwareStatement firmware;         // native only: what it stated when it was verified, so a status check can judge it without running it. Absent in older records (judged at the next full verification).
};

// Everything the library stores about a Sega CD entry.
struct EntryRecord {
  int identity_version = scd::identity_version;
  std::string firmware;               // SEG-154-T010: "" = the user's BIOS image below; "native" = the runtime's native firmware (then no BIOS field is set). Written only when "native".
  [[nodiscard]] bool native() const { return firmware == "native"; }
  std::string bios_path;              // UTF-8 reference
  std::uint64_t bios_size = 0;
  std::string bios_sha256;
  std::string cue_path;               // UTF-8 reference
  std::uint64_t cue_size = 0;
  std::string cue_sha256;
  std::vector<FileFact> disc_files;   // from the imported program's table, measured at import (empty before)
  bool disc_verified = false;         // the digests above were measured and matched
  ProgramRecord program;              // path empty = none imported
  std::string last_stop;              // the typed stop class of the last run ("" none)
  // SEG-097-T003 (ADR 0208): the EXPERIMENTAL Sega CD build option. `experimental_m3` is the user's choice for the next build (off by default);
  // `program_experimental` is what the stored program was actually built with (the product's own effective policy). Both are written only when true.
  bool experimental_m3 = false;
  bool program_experimental = false;
  // SEG-103-T007: the file-first (structural) build choice. SELECTED (what the next Build requests) is `experimental_m3` (Optimized), `file_first`, or neither
  // (Compatibility); never both: use select_build_mode. BUILT (what the attached program was actually produced with, from the product's structured status.json,
  // never from the selection) is `program_built_mode`: "" when unknown (an imported or older program: nothing is invented), else "compatibility" | "file_first" |
  // "optimized"; `program_file_first_inventory` is "complete" | "incomplete" for a file-first program, and "unavailable" for a Compatibility build of a disc whose files could not be listed. Written only when set, so older records stay byte-identical.
  bool file_first = false;
  std::string program_built_mode;
  std::string program_file_first_inventory;
  // SEG-154 stabilization: the product's own `outcome` of the build that made the attached program ("" = not recorded: imported or earlier): its class, and the stop class of
  // an unresolved run ("" = none). "executable_unresolved_frontier" means a program that is known to stop; it is never worded as a success. Written only when set.
  std::string program_outcome;
  std::string program_stop;
  // SEG-148-T016: the canonical disc identity (segarecomp.disc.v1) of the CUE's layout and every track file, measured from the opened disc ("" = not measured yet). Only a key for matching mod
  // packages and catalog entries: installing a mod opens and hashes the disc again. Written only when set.
  std::string disc_identity;
  // ADR 0363: File-first is the default build mode (no choice flag set). `compatibility_chosen` records an explicit Compatibility choice. A record of an earlier release has neither: nothing is
  // rebuilt, its program stays playable and is labelled with how it was built; its next build takes the default. Written only when set.
  bool compatibility_chosen = false;
  // ADR 0363: a mod that edits the disc plays the user's own disc with this overlay laid over it (both empty otherwise; an earlier release's build has its own patched disc copy in `cue_path` instead).
  std::string overlay_path, overlay_sha256;
  // ADR 0372: the game's backup RAM cartridge is in the slot (ram_cartridge.hpp). The user's choice for the game and all its mods; off by default, written only when on.
  bool ram_cartridge = false;
};
// The selected mode as a stable code ("compatibility" | "file_first" | "optimized"; no explicit choice selects "file_first", ADR 0363), and its setter (an explicit choice; an unknown code selects Compatibility). A record that
// somehow holds both flags (hand-edited) reads as Optimized, the choice that existed first.
[[nodiscard]] const char *selected_build_mode(const EntryRecord &record);
void select_build_mode(EntryRecord &record, std::string_view code);
// True when the user never chose a build mode for this record.
[[nodiscard]] bool build_mode_is_default(const EntryRecord &record);
// Whether the attached program is what the selected mode would build. A default File-first build of a disc whose files cannot be listed is made as Compatibility, which then matches.
[[nodiscard]] bool build_matches_selection(const EntryRecord &record);
// One honest sentence about a build's `outcome` class and stop class ("" for an unrecorded or unknown class).
[[nodiscard]] std::string outcome_sentence(const std::string &outcome, const std::string &stop);

// How the entry stands. Order matters for the library badge: the first failing check names the state.
enum class State {
  inputs_not_configured,   // BIOS and/or disc reference missing
  no_program,              // inputs fine, no program yet: build one (Segarecomp) or import a verified one
  headless_only,           // the imported program has no viewer
  stale,                   // changed since import, or an older runtime contract
  mismatched,              // built for other inputs than the ones configured
  ready,                   // checks passed
};
[[nodiscard]] const char *state_label(State s);
// The typed execution stops that mean "the program reached code it was not built to run" - for an experimental build, the code the selective policy
// omitted. Product-defined class names (platforms/sega-cd/runtime/scd_runtime.h); the launcher decides nothing else from them.
[[nodiscard]] bool is_uncompiled_entry_stop(std::string_view stop_class);

struct Status {
  State state = State::inputs_not_configured;
  Refusal refusal = Refusal::none;
  std::string detail;
  bool bios_ok = false, disc_ok = false, program_ok = false;
  std::string outdated_firmware;      // ready only: the program carries this other version of the native firmware; it plays, a rebuild updates it
};

// The one text for a program that plays with another version of the native firmware.
[[nodiscard]] std::string outdated_firmware_message(const std::string &program_version);

// Cheap, no program execution: BIOS full hash (<= 128 KiB), CUE existence, disc file sizes (stat), program file size and modification time against
// the import stamp. Safe on every status refresh (worker).
[[nodiscard]] Status quick_status(const EntryRecord &record);

// What a launch needs, established in full: BIOS and CUE digests, the program file hash and `--describe`, the claims against the measured files,
// the disc files' sizes (and digests when `check_disc_digests`). Blocking (seconds on a disc); run it on a worker.
struct Plan {
  Status status;
  std::filesystem::path program, bios, disc_dir;   // bios is empty for the native firmware
  std::filesystem::path overlay;      // --disc-overlay (empty: the disc in disc_dir is read as it is)
  Claims claims;
  long long program_mtime = 0;        // the program file's current modification time: the hash matched, so the caller refreshes the import stamp
};
[[nodiscard]] Plan prepare_launch(const EntryRecord &record, bool check_disc_digests, std::atomic<std::uint64_t> *done = nullptr,
                                  const std::atomic<bool> *cancel = nullptr);

// Keeps what the program of `plan` stated about its firmware in the entry's record (a record of an earlier release has none). True when the record changed.
bool adopt_firmware_statement(EntryRecord &record, const Plan &plan);

// ---- import ----
struct ImportRequest {
  std::filesystem::path bios, cue, program;   // program may be empty (the entry is created without one)
  bool native_firmware = false;               // the native firmware instead of `bios`, which must then be empty
};
struct ImportResult {
  Refusal refusal = Refusal::none;
  std::string detail;
  EntryRecord record;
  std::string title;                          // from the CUE file name
  bool program_attached = false;
};
// Measures the BIOS and CUE, and when a program is given verifies it against them (describe, claims, disc digests). A BIOS or CUE problem
// refuses the whole import; a program problem refuses only the program (the entry is still created, with the reason in `refusal`/`detail`).
[[nodiscard]] ImportResult import_entry(const ImportRequest &request, std::atomic<std::uint64_t> *done = nullptr, const std::atomic<bool> *cancel = nullptr);
// Attaches (or re-verifies) a program for an existing record. `record` is changed only on success.
[[nodiscard]] ImportResult attach_program(const EntryRecord &record, const std::filesystem::path &program, std::atomic<std::uint64_t> *done = nullptr,
                                          const std::atomic<bool> *cancel = nullptr);

// ---- running ----
// The command line of a verified program: --disc-dir, --bios (never for the native firmware), --instruction-budget, --report and the recording / replay choice. The budget is
// large but finite (a viewer session is bounded by the user; the program never runs unbounded).
struct RunOptions {
  std::filesystem::path backup_ram;    // --backup-ram: the formatted, empty internal backup RAM image (see ensure_backup_ram)
  std::filesystem::path backup_ram_out; // --backup-ram-out: the candidate the program exports at the end (empty = none; never the canonical save)
  std::filesystem::path ram_cartridge, ram_cartridge_out;   // --ram-cartridge / --ram-cartridge-out (ram_cartridge.hpp; empty = no cartridge)
  std::filesystem::path report;
  std::filesystem::path record_to;     // --record-input
  std::filesystem::path replay_from;   // --input-script (replay in the viewer)
  std::uint64_t instruction_budget = 1ULL << 50U;
  std::uint64_t until_tick = 0;        // --until-tick (0 = none): the end of a replay without a window, which has no one to close it
};
// The machine tick at which a replay of `script` ends: its last event plus `margin_frames` frames (the first onset plus the margin for an empty script).
[[nodiscard]] std::uint64_t replay_end_tick(const std::filesystem::path &script, unsigned margin_frames = 120);
[[nodiscard]] std::vector<std::string> run_arguments(const Plan &plan, const RunOptions &options);
// The BIOS reads the console's internal backup RAM, and the program stops with a typed stop when no image is supplied. A new game starts from the state
// of a new console: 8 KiB, zero except for the public 64-byte format trailer (ADR 0147; identical to tools/sega_cd_backup_ram.py). It holds no
// software-derived byte. Saves persist (ADR 0252): `<game folder>/backup-ram.bin` is the player's data and is never reformatted.
[[nodiscard]] std::vector<std::uint8_t> formatted_backup_ram();
enum class BackupStatus { ok, created, wrong_size, unreadable, not_writable };
// An existing regular file of exactly 8 KiB is accepted unchanged whatever it contains; a missing one is created formatted; a wrong-size or unreadable
// one is reported and never replaced.
[[nodiscard]] BackupStatus ensure_backup_ram(const std::filesystem::path &path);
// Writes `bytes` through a temporary file and one rename, so the previous file survives any failure. False when it could not be written.
[[nodiscard]] bool write_file_atomic(const std::filesystem::path &path, const std::vector<std::uint8_t> &bytes);
// The scratch image of a build pass or replay: always the formatted one, rewritten each time (not user data).
[[nodiscard]] bool write_pristine_backup_ram(const std::filesystem::path &path);
// Fills backup_ram / backup_ram_out for a run in `dir`. persistent: the canonical save is the input and a candidate the output; otherwise (replay,
// recording) a pristine scratch image is the input and nothing is exported. A status other than ok/created means the game must not be started.
[[nodiscard]] BackupStatus prepare_backup_ram(RunOptions &options, const std::filesystem::path &dir, bool persistent);
[[nodiscard]] std::string describe_backup(BackupStatus status);
enum class CommitStatus { committed, no_candidate, invalid_candidate, replace_failed };
// After a successful run: validates the candidate (a regular file of exactly 8 KiB) and replaces the canonical save by rename, keeping one `.prev`
// generation. On any failure the canonical save is untouched. The candidate is consumed in every case.
[[nodiscard]] CommitStatus commit_backup_ram(const std::filesystem::path &canonical, const std::filesystem::path &candidate);
// What to do with the candidate when a run has ended: only a clean exit (status 0) is committed; any other end (typed stop, budget, refusal, crash, kill)
// discards the candidate and keeps the previous save. `not_requested` for a replay or recording.
enum class SaveOutcome { not_requested, stored, kept_run_failed, kept_commit_failed };
[[nodiscard]] SaveOutcome finish_backup_ram(const RunOptions &options, int exit_code);

// ---- moving in-game saves between two versions of one disc (the user's BIOS and the Segarecomp firmware, ADR 0366 2.10) ----
// The backup RAM is the one thing the two share: both read and write the console's own on-media format. Save states, rewind data and recordings belong to the firmware they were made with
// and are never copied. The medium is judged by the runtime's own codec (scd_native_bram.c), moved whole and byte for byte; the source is only ever read.
enum class MediumState {
  missing,
  unreadable,     // not a plain file (a symbolic link included), not exactly 8 KiB, or it cannot be read
  unformatted,
  inconsistent,   // formatted, and its directory, names or counters contradict each other
  empty,          // formatted, no file
  files,
};
struct MediumFile { std::string name; std::uint32_t blocks = 0; };   // the name's printable characters; blocks as the console counts them
struct SaveMedium {
  MediumState state = MediumState::missing;
  std::vector<MediumFile> files;
  std::string sha256;             // of the 8 KiB, when they could be read
};
[[nodiscard]] SaveMedium inspect_backup_ram(const std::filesystem::path &file);
// "2 files: GAME_DATA_1 (3 blocks), GAME_DATA_2 (1 block)"
[[nodiscard]] std::string describe_medium(const SaveMedium &medium);

enum class SaveImport {
  ready,          // plan: the destination holds no save (missing or empty), so it is written directly
  needs_replace,  // plan: it holds something, which is kept and replaced only when confirmed. Result: it was not confirmed, nothing was written
  nothing_to_do,  // both media are identical
  source_missing, source_unreadable, source_unformatted, source_inconsistent, source_empty,   // nothing that can be imported
  destination_unreadable,   // never replaced: see describe_backup
  imported,
  changed,        // one of the media is not what the plan saw
  keep_failed,    // the destination's bytes could not be kept, so nothing was written
  write_failed,   // the previous destination is in place
};
[[nodiscard]] const char *save_import_code(SaveImport outcome);
[[nodiscard]] std::string save_import_message(SaveImport outcome);
struct SaveImportPlan {
  SaveImport step = SaveImport::source_missing;
  std::filesystem::path source, destination;
  SaveMedium from, to;
  std::filesystem::path keep_as;  // needs_replace: where the destination's bytes go (the next free name; another one if it is taken meanwhile)
  [[nodiscard]] bool possible() const { return step == SaveImport::ready || step == SaveImport::needs_replace; }
};
// Reads both files and decides; writes nothing.
[[nodiscard]] SaveImportPlan plan_save_import(const std::filesystem::path &source, const std::filesystem::path &destination);
struct SaveImportResult { SaveImport outcome = SaveImport::write_failed; std::filesystem::path kept; };
// Carries the plan out, after reading both files again. `replace`: the user confirmed a needs_replace plan. The caller makes sure that neither game is running or building.
[[nodiscard]] SaveImportResult import_saves(const SaveImportPlan &plan, bool replace);

// The outcome of a finished run, from the program's exit status and its --report file (a stable, sanitized subset).
struct Outcome {
  bool report_read = false;
  std::string result;                  // idle | stopped | budget_exhausted | deadline | ...
  std::string stop_class;              // typed stop class when result == stopped
  std::string live_outcome;            // quit | machine_stop | host_error | recording_capacity | ...
  std::uint64_t frames = 0, presented = 0;
  std::uint64_t input_events = 0;
  int exit_code = 0;
};
[[nodiscard]] Outcome read_outcome(const std::filesystem::path &report, int exit_code);
// One line for the user: "Closed", "Stopped by a typed execution stop: entry_not_compiled", "The BIOS does not match this program", ...
[[nodiscard]] std::string describe_outcome(const Outcome &outcome);
// True when the exit status is one of the program's typed host/refusal statuses (20 disc, 21 BIOS, 22 backup RAM, 23 input script, 24 host, 25 recording).
[[nodiscard]] bool is_refusal_exit(int exit_code);

// ---- SEG-150-T005: a CUE in the Add game review, and the remembered BIOS profiles ----
// What the review shows about a disc BEFORE anything is added. The one CUE parser of the project (segarecomp/disc.hpp) decides what a layout is; this adds only the
// names of the files the CUE references (so a missing track can be named) and a typed, plain-language verdict. Blocking (reads and hashes the disc files; worker only).
struct TrackFile {
  std::string name;                   // as written in the CUE (a plain file name); never a path
  bool found = false;                 // a regular file of that name sits beside the CUE sheet
  std::uint64_t size = 0;
};
struct DiscInspection {
  enum class Verdict { ready, tracks_missing, unsupported, unreadable, cancelled } verdict = Verdict::unreadable;
  std::string reason;                 // stable code: "ok", "tracks_missing", "too_many_files", the product's disc error name, its boot error name, "cue_unreadable", "cancelled"
  std::string detail;                 // one plain sentence naming file names only
  std::string next_action;
  std::vector<TrackFile> files;       // in CUE order, each name once
  unsigned tracks = 0;                // tracks the CUE declares (ready: the validated table)
  std::string cue_sha256;
  std::string title;                  // from the CUE file name
  std::string region;                 // as the disc's own header declares it ("" when unknown)
  std::string disc_identity;          // ready: the canonical disc identity (segarecomp.disc.v1)
  // ready: whether the native firmware can serve this disc (select_firmware_profile, ADR 0366 2.13): none, or firmware_region_* with the rule's own sentence.
  Refusal native_refusal = Refusal::firmware_region_unrecognized;
  std::string native_detail;
  [[nodiscard]] bool native_offered() const { return native_refusal == Refusal::none; }
};
[[nodiscard]] DiscInspection inspect_disc(const std::filesystem::path &cue, const std::atomic<bool> *cancel = nullptr);

// A BIOS the user chose and the launcher verified: identity = SHA-256 of the whole file (<= 128 KiB). The location is a REFERENCE, never trust: a profile is used
// only after `check_bios_profile` has measured the file at that location again.
struct BiosProfile {
  std::string sha256;                 // the identity (the key)
  std::uint64_t size = 0;
  std::string region;                 // "USA" | "Japan" | "Europe" | "" - what the image's own header declares, never inferred from the name
  std::string path;                   // UTF-8 reference
  long long verified_at = 0;
};
// The region the BIOS image's header declares (the Genesis-style header at $100, region field at $1F0), "" when the header is absent or says nothing usable.
[[nodiscard]] std::string bios_region_of_image(const std::vector<std::uint8_t> &image);
[[nodiscard]] std::string bios_region_of_file(const std::filesystem::path &file);
enum class BiosCheckState { ok, missing, unreadable, too_large, changed };
struct BiosCheck {
  BiosCheckState state = BiosCheckState::missing;
  std::string sha256, region;         // measured now (state ok / changed)
  std::uint64_t size = 0;
};
// Measures the file at `path` now. `expected_sha256` empty: just verify it is a usable BIOS-sized file; otherwise a different digest is `changed`.
[[nodiscard]] BiosCheck check_bios_file(const std::filesystem::path &path, const std::string &expected_sha256 = {});
[[nodiscard]] const char *bios_check_code(BiosCheckState state);
[[nodiscard]] std::string bios_check_message(BiosCheckState state);
// The profile store: `<library>/sega-cd-bios.json` ({"schema":1,"profiles":[...]}), atomic like the other stores. A missing, damaged or newer file reads as
// empty (never fatal); entries with a malformed digest are dropped; at most `max_bios_profiles` are kept (newest first).
inline constexpr std::size_t max_bios_profiles = 16;
[[nodiscard]] std::vector<BiosProfile> load_bios_profiles(const std::filesystem::path &file);
[[nodiscard]] bool save_bios_profiles(const std::vector<BiosProfile> &profiles, const std::filesystem::path &file);
// Inserts or refreshes the profile with this digest (location and region are updated, the digest is the key) and moves it to the front.
void remember_bios_profile(std::vector<BiosProfile> &profiles, BiosProfile profile);

} // namespace launcher::scd
