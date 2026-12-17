// ADR 0372: the launcher's backup RAM cartridge files (ram_cartridge.hpp) and the setting in the library catalog. No window, no program.
#include "ram_cartridge.hpp"

#include "library_catalog.hpp"
#include "storage.hpp"

#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
using namespace launcher;

namespace {
int failures = 0, checks = 0;
void expect(bool ok, const std::string &what) {
  ++checks;
  if (!ok) { ++failures; std::cerr << "FAIL: " << what << "\n"; }
}
std::string slurp(const fs::path &p) { std::ifstream in(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()); }
void spit(const fs::path &p, const std::string &s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; }
std::string text(const std::vector<std::uint8_t> &bytes) { return std::string(bytes.begin(), bytes.end()); }
std::string content(std::size_t size, unsigned seed) { std::string s(size, '\0'); for (std::size_t i = 0; i < size; ++i) s[i] = static_cast<char>((i * 7U + seed) & 0xFFU); return s; }
bool has(const std::vector<std::string> &args, const std::string &name) { return std::find(args.begin(), args.end(), name) != args.end(); }

void test_format() {
  const std::string image = text(scd::formatted_ram_cartridge());
  const std::vector<std::uint8_t> bytes(image.begin(), image.end());
  // tools/sega_cd_backup_ram.py formatted_empty(0x20000)
  expect(image.size() == 0x20000 && segarecomp::sha256_hex(bytes) == "2b8b694d8bd6c237d816efcf12dec0521903f079cfebadde935b02fa18ada35c", "a new cartridge is the documented formatted image of 128 KiB");
  for (std::uintmax_t size = 0x4000; size <= 0x80000; size *= 2) expect(scd::ram_cartridge_size_ok(size) && !scd::ram_cartridge_size_ok(size - 1) && !scd::ram_cartridge_size_ok(size + 1), "a supported size");
  for (const std::uintmax_t size : {std::uintmax_t{0}, std::uintmax_t{0x2000}, std::uintmax_t{0x6000}, std::uintmax_t{0x100000}}) expect(!scd::ram_cartridge_size_ok(size), "no supported size");
}

void test_runs(const fs::path &base) {
  const fs::path dir = base / "game", file = dir / scd::ram_cartridge_file, next = dir / "ram-cartridge.next", prev = dir / "ram-cartridge.bin.prev";
  const std::string fresh = text(scd::formatted_ram_cartridge());
  scd::Plan plan;
  scd::RunOptions o;
  expect(scd::prepare_ram_cartridge(o, dir, false, true) == scd::BackupStatus::ok && o.ram_cartridge.empty() && !fs::exists(dir), "off: no option, no file, no folder");
  expect(!has(scd::run_arguments(plan, o), "--ram-cartridge"), "off: the command line is as before");
  expect(scd::prepare_ram_cartridge(o, dir, true, false) == scd::BackupStatus::ok && o.ram_cartridge.empty() && !fs::exists(file), "a replay or a recording runs without a cartridge");
  expect(scd::finish_ram_cartridge(o, 0) == scd::SaveOutcome::not_requested, "and stores nothing");
  expect(scd::prepare_ram_cartridge(o, dir, true, true) == scd::BackupStatus::created && slurp(file) == fresh && o.ram_cartridge == file && o.ram_cartridge_out == next, "on: a new cartridge is created, formatted");
  const std::vector<std::string> args = scd::run_arguments(plan, o);
  const auto in = std::find(args.begin(), args.end(), "--ram-cartridge"), out = std::find(args.begin(), args.end(), "--ram-cartridge-out");
  expect(in != args.end() && out != args.end() && *(in + 1) == file.string() && *(out + 1) == next.string(), "both options are passed");

  const std::string first = content(0x20000, 1), second = content(0x20000, 2);
  spit(next, first);
  expect(scd::finish_ram_cartridge(o, 0) == scd::SaveOutcome::stored && slurp(file) == first && slurp(prev) == fresh && !fs::exists(next), "a clean run is stored, the previous cartridge kept");
  spit(next, second);
  expect(scd::finish_ram_cartridge(o, 10) == scd::SaveOutcome::kept_run_failed && slurp(file) == first && !fs::exists(next), "a typed stop, a crash: the candidate is discarded");
  expect(scd::finish_ram_cartridge(o, 0) == scd::SaveOutcome::kept_commit_failed && slurp(file) == first, "no candidate: the cartridge is kept, and it is said");
  for (const std::string &bad : {first.substr(1), std::string(), content(0x10000, 3)}) {
    spit(next, bad);
    expect(scd::finish_ram_cartridge(o, 0) == scd::SaveOutcome::kept_commit_failed && slurp(file) == first && slurp(prev) == fresh && !fs::exists(next), "a candidate of another size is refused (" + std::to_string(bad.size()) + " bytes)");
  }
  spit(next, second);
  expect(scd::prepare_ram_cartridge(o, dir, true, true) == scd::BackupStatus::ok && slurp(file) == first && !fs::exists(next), "the next run loads it unchanged; an old candidate is never taken for this run's");
  expect(scd::prepare_ram_cartridge(o, dir, false, true) == scd::BackupStatus::ok && slurp(file) == first, "turning it off leaves the file");

  for (const std::size_t size : {std::size_t{0x4000}, std::size_t{0x80000}}) {   // another program's cartridge file
    spit(file, content(size, 4));
    expect(scd::prepare_ram_cartridge(o, dir, true, true) == scd::BackupStatus::ok && slurp(file) == content(size, 4), "a file of another supported size is taken as it is");
    spit(next, content(size, 5));
    expect(scd::finish_ram_cartridge(o, 0) == scd::SaveOutcome::stored && slurp(file) == content(size, 5), "and stored with its size");
  }
  for (const std::size_t size : {std::size_t{0}, std::size_t{8192}, std::size_t{0x20001}}) {
    spit(file, content(size, 6));
    expect(scd::prepare_ram_cartridge(o, dir, true, true) == scd::BackupStatus::wrong_size && o.ram_cartridge.empty() && slurp(file) == content(size, 6), "a wrong size is reported and never replaced");
  }
  fs::remove(file);
  fs::create_directories(file / "x");
  expect(scd::prepare_ram_cartridge(o, dir, true, true) == scd::BackupStatus::unreadable && fs::is_directory(file / "x"), "something that is no file is untouched");
  spit(base / "afile", "x");
  expect(scd::prepare_ram_cartridge(o, base / "afile" / "sub", true, true) == scd::BackupStatus::not_writable, "an unwritable folder is reported");
  for (const scd::BackupStatus s : {scd::BackupStatus::wrong_size, scd::BackupStatus::unreadable, scd::BackupStatus::not_writable}) expect(!scd::describe_ram_cartridge(s).empty(), "each problem has its text");

  scd::RunOptions with;
  with.ram_cartridge = file;
  expect(scd::ram_cartridge_run_problem(with, 2, scd::SaveOutcome::kept_run_failed).find("Prepare the game again") != std::string::npos && scd::ram_cartridge_run_problem({}, 2, scd::SaveOutcome::not_requested).empty() &&
             scd::ram_cartridge_run_problem(with, 0, scd::SaveOutcome::stored).empty() && !scd::ram_cartridge_run_problem(with, 0, scd::SaveOutcome::kept_commit_failed).empty(),
         "a program of an earlier release is told apart; a stored cartridge needs no word");
}

void test_import(const fs::path &base) {
  using I = scd::CartridgeImport;
  const fs::path from = base / "bios", to = base / "native";
  const fs::path source = from / scd::ram_cartridge_file, destination = to / scd::ram_cartridge_file;
  const std::string a = content(0x20000, 10), b = content(0x10000, 11);
  expect(scd::import_ram_cartridge(from, to, true).outcome == I::nothing_to_do && !fs::exists(destination), "import: no source, nothing happens");
  spit(source, a);
  expect(scd::import_ram_cartridge(from, to, false).outcome == I::imported && slurp(destination) == a && slurp(source) == a, "import: copied byte for byte, the source untouched");
  expect(scd::import_ram_cartridge(from, to, false).outcome == I::nothing_to_do, "import: identical cartridges");
  spit(destination, b);
  expect(scd::import_ram_cartridge(from, to, false).outcome == I::needs_replace && slurp(destination) == b, "import: another cartridge is not replaced without a word");
  spit(to / "ram-cartridge.kept-1.bin", "the user's own file");
  const scd::CartridgeImportResult done = scd::import_ram_cartridge(from, to, true);
  expect(done.outcome == I::imported && done.kept.filename() == "ram-cartridge.kept-2.bin" && slurp(done.kept) == b && slurp(destination) == a && slurp(to / "ram-cartridge.kept-1.bin") == "the user's own file",
         "import: confirmed, the old one is kept under a free name");
  spit(destination, text(scd::formatted_ram_cartridge(0x8000)));
  expect(scd::import_ram_cartridge(from, to, false).outcome == I::imported && slurp(destination) == a, "import: an empty formatted cartridge holds nothing to keep");
  // an empty source is never traded against anything; the check writes nothing
  spit(destination, b);
  spit(source, text(scd::formatted_ram_cartridge(0x20000)));
  expect(scd::check_ram_cartridge_import(from, to) == I::nothing_to_do && scd::import_ram_cartridge(from, to, true).outcome == I::nothing_to_do && slurp(destination) == b, "import: an empty source replaces nothing");
  spit(source, a);
  expect(scd::check_ram_cartridge_import(from, to) == I::needs_replace && slurp(destination) == b, "check: another cartridge, nothing written");
  fs::remove(destination);
  expect(scd::check_ram_cartridge_import(from, to) == I::ready && !fs::exists(destination), "check: ready, nothing written");
  spit(destination, "not a cartridge");
  expect(scd::import_ram_cartridge(from, to, true).outcome == I::destination_unreadable && slurp(destination) == "not a cartridge", "import: a destination of no supported size is never replaced");
  spit(source, "neither");
  expect(scd::import_ram_cartridge(from, to, true).outcome == I::source_unreadable, "import: a source of no supported size is refused");
#if !defined(_WIN32)
  fs::remove(source);
  fs::create_symlink(destination, source);
  expect(scd::import_ram_cartridge(from, to, true).outcome == I::source_unreadable, "import: a link is not followed");
#endif
  spit(to / "ram-cartridge.bin.prev", "p");
  spit(to / "ram-cartridge.next", "n");
  const std::vector<fs::path> owned = scd::ram_cartridge_user_files(to);
  expect(owned.size() == 4 && std::none_of(owned.begin(), owned.end(), [](const fs::path &p) { return p.filename() == "ram-cartridge.next"; }), "the player's files: the cartridge, its previous copy, the kept ones");
  expect(scd::ram_cartridge_user_files(base / "nowhere").empty(), "a missing folder has none");
}

void test_catalog_and_storage(const fs::path &base) {
  const fs::path lib = base / "lib", file = lib / "library.json";
  scd::EntryRecord record;
  record.bios_path = "/none/bios.bin"; record.bios_size = 131072; record.bios_sha256 = std::string(64, 'a');
  record.cue_path = "/none/game.cue"; record.cue_size = 100; record.cue_sha256 = std::string(64, 'b');
  const std::string identity = scd::entry_identity(record.bios_sha256, record.cue_sha256), mod_id(64, 'c');
  std::string id;
  {
    Catalog c(file);
    c.load();
    const auto added = c.import_sega_cd(record, "Game", 1);
    expect(added.entry != nullptr && added.entry->sha256 == identity, "a game");
    if (added.entry == nullptr) return;
    expect(c.save() && slurp(file).find("ram_cartridge") == std::string::npos && !added.entry->sega_cd.ram_cartridge, "off by default, and not written then");
    added.entry->sega_cd.ram_cartridge = true;
    InstalledPatch mod;
    mod.identity = mod_id; mod.id = "fixture"; mod.name = "Fixture"; mod.version = "1.0.0"; mod.author = "tests"; mod.schema3 = true; mod.target_sha256 = mod.effective_sha256 = std::string(64, 'd'); mod.mod_trust = "data";
    added.entry->patches.push_back(mod);
    expect(added.entry->scd_record(mod_id).ram_cartridge, "the choice is the game's, its mods follow it");
    added.entry->store_scd_record(mod_id, added.entry->scd_record(mod_id));
    expect(!added.entry->patches[0].sega_cd.ram_cartridge && added.entry->sega_cd.ram_cartridge, "and it is stored once");
    expect(c.save(), "saved");
    id = added.entry->id();
  }
  Catalog c(file);
  c.load();
  LibraryEntry *entry = c.find_id(id);
  expect(entry != nullptr && entry->sega_cd.ram_cartridge, "the choice survives a restart");
  if (entry == nullptr) return;
  const auto again = c.import_sega_cd(record, "Game", 2);
  expect(!again.added && again.entry != nullptr && again.entry->sega_cd.ram_cartridge, "adding the same game again keeps it");

  const fs::path game = scd_variant_dir(lib, *entry, {}), mod = scd_variant_dir(lib, *entry, mod_id);
  spit(game / "ram-cartridge.bin", content(0x20000, 1));
  spit(game / "ram-cartridge.bin.prev", content(0x20000, 2));
  spit(game / "ram-cartridge.kept-1.bin", content(0x4000, 3));
  spit(game / "ram-cartridge.next", content(1000, 3));
  spit(mod / "ram-cartridge.bin", content(0x8000, 4));
  BusyGuard busy;
  const StorageReport report = scan_storage(c, base / "cache", lib);
  const EntryUsage *usage = report.find(entry->id());
  expect(usage != nullptr && usage->user_data == 2 * 0x20000 + 0x4000 + 0x8000, "storage: every cartridge file is the player's data (a mod's too), the candidate is not");
  Plan forged;
  forged.items = {{game / "ram-cartridge.bin", 0x20000, false}, {game / "ram-cartridge.bin.prev", 0x20000, false}};
  expect(busy.try_begin_maintenance(), "maintenance lock");
  const ExecResult refused = execute_plan(forged, base / "cache", busy, lib);
  busy.end_maintenance();
  expect(refused.removed == 0 && fs::exists(game / "ram-cartridge.bin") && fs::exists(game / "ram-cartridge.bin.prev"), "storage: no cleanup can remove a cartridge");
}

}  // namespace

int main() {
  const fs::path base = fs::temp_directory_path() / ("segarecomp-ram-cartridge-test-" + std::to_string(static_cast<unsigned long long>(std::hash<std::string>{}(fs::current_path().string()) & 0xFFFFFFU)));
  fs::remove_all(base);
  fs::create_directories(base);
  test_format();
  test_runs(base / "runs");
  test_import(base / "import");
  test_catalog_and_storage(base / "catalog");
  fs::remove_all(base);
  std::cout << checks << " checks, " << failures << " failure(s)\n";
  return failures == 0 ? 0 : 1;
}
