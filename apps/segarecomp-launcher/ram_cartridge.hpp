// ADR 0372: the external backup RAM cartridge of a Sega CD game, a file of the player beside the game's internal backup RAM, with the same safety rules (ADR 0252): never reformatted or replaced by
// anything but a clean run's own result, written by rename, one previous copy kept, never an input or output of a replay or a recording. Off by default; one setting per game
// (scd::EntryRecord::ram_cartridge).
//
// SEG-154, recordings: the cartridge is hardware the game sees, so a recording names it. A session recorded with the setting on starts from a freshly formatted cartridge of the
// player's capacity (a scratch file; the player's saves are neither read into the recording nor written), and the script says `ram-cartridge <bytes>`. A replay gets exactly the
// machine its script names, whatever the setting says now; a script that names none (every recording of an earlier release) runs without one, as before.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "sega_cd.hpp"

namespace launcher::scd {

inline constexpr const char *ram_cartridge_file = "ram-cartridge.bin";   // in the game's folder (a mod's own folder for a mod), like backup-ram.bin
inline constexpr std::size_t ram_cartridge_new_bytes = 0x20000;          // a cartridge the launcher creates: 128 KiB, formatted and empty
// The sizes the machine accepts: powers of two from 16 KiB to 512 KiB (a file of another program may have any of them).
[[nodiscard]] bool ram_cartridge_size_ok(std::uintmax_t bytes);
// Formatted, empty: the format trailer of formatted_backup_ram() with this size's free-block count.
[[nodiscard]] std::vector<std::uint8_t> formatted_ram_cartridge(std::size_t bytes = ram_cartridge_new_bytes);

// Fills ram_cartridge / ram_cartridge_out for normal play in `dir`. Not enabled, or not persistent (replay, recording: see below): no cartridge here, whatever files there are. A status other than ok / created means the game
// must not be started; the file is untouched.
[[nodiscard]] BackupStatus prepare_ram_cartridge(RunOptions &options, const std::filesystem::path &dir, bool enabled, bool persistent);
[[nodiscard]] std::string describe_ram_cartridge(BackupStatus status);
// The capacity a new recording uses: that of the game's cartridge file, or of the one the launcher would create. A file of no supported size or one that cannot be read refuses the
// recording (never replaced); nothing is created.
[[nodiscard]] BackupStatus recording_ram_cartridge_bytes(const std::filesystem::path &dir, std::size_t &bytes);
// What a script declares: valid with bytes 0 (none) or a supported capacity; invalid for a declaration this launcher does not understand. An unreadable script declares none (the
// program refuses it).
struct ScriptCartridge {
  bool valid = true;
  std::size_t bytes = 0;
};
[[nodiscard]] ScriptCartridge script_ram_cartridge(const std::filesystem::path &script);
// The cartridge of a recording or a replay: a freshly formatted scratch file of `bytes` in `dir`, rewritten each time, never exported (ram_cartridge_out stays empty).
[[nodiscard]] BackupStatus prepare_session_ram_cartridge(RunOptions &options, const std::filesystem::path &dir, std::size_t bytes);
// After the run: a clean exit commits the candidate (same size as the cartridge); anything else discards it. The previous cartridge is kept as `.prev`.
[[nodiscard]] SaveOutcome finish_ram_cartridge(const RunOptions &options, int exit_code);
// What finish_ram_cartridge means for the player: "" when there is nothing to say. A program of an earlier release refuses the option (exit status 2).
[[nodiscard]] std::string ram_cartridge_run_problem(const RunOptions &options, int exit_code, SaveOutcome outcome);
void append_ram_cartridge_arguments(const RunOptions &options, std::vector<std::string> &args);

// Between two versions of one disc (the user's BIOS and the native firmware): both read the same format, so the cartridge moves whole, byte for byte; the source is only read.
enum class CartridgeImport {
  imported,
  ready,                    // check_ram_cartridge_import only: there is something to copy and nothing to replace
  nothing_to_do,            // the source has none or an empty one, or both are identical
  needs_replace,            // the destination holds another cartridge with something on it: nothing was written; call again with replace = true
  source_unreadable,        // not a plain file of a supported size
  destination_unreadable,   // the same; it is never replaced
  keep_failed,              // the destination could not be kept under another name, so nothing was written
  write_failed,             // the previous destination is in place
};
struct CartridgeImportResult {
  CartridgeImport outcome = CartridgeImport::write_failed;
  std::filesystem::path kept;   // replace: where the destination's bytes are now (ram-cartridge.kept-<n>.bin)
};
// What import_ram_cartridge would do, without writing anything: ready, needs_replace, nothing_to_do, or the file that cannot be read.
[[nodiscard]] CartridgeImport check_ram_cartridge_import(const std::filesystem::path &source_dir, const std::filesystem::path &destination_dir);
[[nodiscard]] const char *cartridge_import_code(CartridgeImport outcome);
// The caller makes sure that neither game is running or building.
[[nodiscard]] CartridgeImportResult import_ram_cartridge(const std::filesystem::path &source_dir, const std::filesystem::path &destination_dir, bool replace);

// The bytes of every cartridge file of a game's folder that is the player's data (the cartridge, its previous copy, kept ones).
[[nodiscard]] std::vector<std::filesystem::path> ram_cartridge_user_files(const std::filesystem::path &dir);

}  // namespace launcher::scd
