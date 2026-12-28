// Storage maintenance contract on fake cache trees: exact reclaim semantics of every action, and fail-closed behaviour for symlink
// escapes, traversal, forged plans, busy entries and read-only trees. No window, no product CLI.

#include "storage.hpp"

#include <chrono>
#include <fstream>
#include <map>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace launcher;

namespace {
int failures = 0;
void expect(bool ok, const std::string &what) {
  if (!ok) { ++failures; std::cerr << "FAIL: " << what << "\n"; }
}
void spit(const fs::path &p, const std::string &s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; }
std::string key32(char c) { return std::string(32, c); }
std::string digest(char c) { return std::string(64, c); }

#if defined(_WIN32)
const char *exe_name = "game.exe";
#else
const char *exe_name = "game";
#endif

void make_build(const fs::path &dir, std::size_t exe_bytes = 1000) {
  spit(dir / exe_name, std::string(exe_bytes, 'x'));
  spit(dir / "status.json", "{\"status\":\"ok\"}");
  spit(dir / "metadata.json", "{}");
  spit(dir / "build.log", std::string(100, 'l'));
  spit(dir / "generated.c", std::string(200, 'c'));
  spit(dir / "generated" / "sms_0.c", std::string(300, 'c'));
  spit(dir / "generated-z80" / "z.c", std::string(50, 'c'));
  spit(dir / "obj" / "0.o", std::string(400, 'o'));
}

LibraryEntry entry(char sha, const std::string &platform = "genesis") {
  LibraryEntry e;
  e.platform_id = platform;
  e.sha256 = digest(sha);
  e.detected_title = std::string("Game ") + sha;
  return e;
}
} // namespace

int main() {
  const fs::path dir = fs::temp_directory_path() / "segarecomp_storage_test";
  fs::remove_all(dir);
  const fs::path cache = dir / "cache", library = dir / "library", outside = dir / "outside";
  fs::create_directories(cache / "games");
  fs::create_directories(library / "covers");
  spit(outside / "precious.rom", "ROM BYTES");
  spit(library / "covers" / "a.png", "cover");
  const std::string rom_path = (outside / "precious.rom").string();

  expect(parse_dir_name(key32('a')).valid && parse_dir_name(key32('a')).kind == DirKind::current, "plain key");
  expect(parse_dir_name(key32('a') + ".partial").kind == DirKind::partial && parse_dir_name(key32('a') + ".failed").kind == DirKind::failed, "suffixes");
  expect(!parse_dir_name("zig-cache").valid && !parse_dir_name(key32('a') + ".bak").valid && !parse_dir_name(std::string(31, 'a')).valid, "non-keys");
  expect(is_within("/a/b", "/a/b/c") && !is_within("/a/b", "/a/b") && !is_within("/a/b", "/a/bc") && !is_within("/a/b", "/a/b/../c"), "is_within is strict and lexical");

  Catalog catalog(library / "library.json");
  catalog.load();
  LibraryEntry a = entry('a'); a.rom_paths = {rom_path}; a.current_build_key = key32('1'); a.builds = {{key32('2'), 1, "compatibility", "", "", ""}, {key32('1'), 2, "compatibility", "", "", ""}};
  LibraryEntry b = entry('b'); b.current_build_key = key32('3'); b.builds = {{key32('3'), 3, "compatibility", "", "", ""}}; b.favorite = true;
  catalog.entries() = {a, b};
  const std::string ida = a.id(), idb = b.id();

  make_build(cache / "games" / key32('1'));
  make_build(cache / "games" / key32('2'), 500);                                   // superseded build of A
  make_build(cache / "games" / key32('3'));
  spit(cache / "games" / (key32('1') + ".failed") / "build.log", std::string(70, 'f'));
  spit(cache / "games" / (key32('1') + ".failed") / "obj" / "x.o", std::string(30, 'f'));
  spit(cache / "games" / (key32('9') + ".partial") / "obj" / "y.o", std::string(40, 'p'));   // unowned partial
  spit(cache / "games" / "mystery" / "keep.me", "unknown");                                 // unrecognized folder
  spit(cache / "games" / key32('1') / "Game.PDB", std::string(70, 'd'));                      // debug symbols beside the executable (an intermediate)
  spit(cache / "zig-cache" / "o" / "blob", std::string(900, 'z'));
  spit(cache / "zig-cache" / "h" / "blob2", std::string(100, 'z'));

  BusyGuard busy;
  StorageReport report = scan_storage(catalog, cache, library);
  expect(report.complete, "scan completes");
  const EntryUsage *ua = report.find(ida);
  expect(ua != nullptr && ua->dirs.size() == 3, "A owns current, superseded and failed folders");
  expect(ua != nullptr && ua->intermediates == (200 + 300 + 50 + 400) * 2 + 70 && report.zig_cache == 1000, "intermediates and zig cache sized exactly");
  expect(report.unlinked.size() == 2 && report.failed_partial == 100 + 40, "unrecognized and unowned partial folders are reported as unlinked; failed/partial sized");
  expect(report.catalog_and_covers >= 5, "library data is accounted separately");

  {  // SEG-067: "delete old builds" and "remove intermediates" together: one non-overlapping plan that executes cleanly (on a copy of the cache)
    const fs::path cache_b = dir / "cache_b";
    fs::remove_all(cache_b);
    fs::create_directories(cache_b);
    fs::copy(cache / "games", cache_b / "games", fs::copy_options::recursive);
    BusyGuard busy_b;
    const StorageReport rep_b = scan_storage(catalog, cache_b, library);
    const Plan sup = plan_superseded(rep_b, {ida}, busy_b), inter = plan_intermediates(rep_b, {ida}, busy_b);
    const Plan merged = merge_plans_non_overlapping(sup, inter);
    bool overlap = false;
    for (const auto &x : merged.items)
      for (const auto &y : merged.items)
        if (&x != &y && y.directory && (x.path == y.path || is_within(y.path, x.path))) overlap = true;
    expect(!sup.items.empty() && inter.items.size() > sup.items.size() && merged.items.size() < sup.items.size() + inter.items.size(), "the intermediates inside the deleted old build are dropped from the merged plan");
    expect(!overlap && merged.items.size() > sup.items.size(), "no item is inside another planned directory; the current build's intermediates stay in the plan");
    expect(busy_b.try_begin_maintenance(), "maintenance lock (merged plan)");
    const ExecResult merged_result = execute_plan(merged, cache_b, busy_b);
    busy_b.end_maintenance();
    expect(merged_result.ok() && merged_result.bytes_freed == merged.bytes, "the combined plan executes without a partial-failure report");
    expect(!fs::exists(cache_b / "games" / key32('2')) && !fs::exists(cache_b / "games" / key32('1') / "obj") && entry_ready(cache_b / "games" / key32('1')), "old build gone, current build keeps its executable");
    fs::remove_all(cache_b);
  }
  {  // intermediates: executable survives, game stays ready
    Plan plan = plan_intermediates(report, {ida}, busy);
    expect(plan.bytes == (200 + 300 + 50 + 400) * 2 + 70, "plan bytes = exactly the generated C, objects and .pdb files of every tracked build");
    expect(busy.try_begin_maintenance(), "maintenance lock");
    ExecResult r = execute_plan(plan, cache, busy);
    busy.end_maintenance();
    expect(r.ok() && r.bytes_freed == plan.bytes, "freed what was planned");
    expect(entry_ready(cache / "games" / key32('1')) && fs::exists(cache / "games" / key32('1') / "build.log") && !fs::exists(cache / "games" / key32('1') / "obj") &&
               !fs::exists(cache / "games" / key32('1') / "generated.c") && !fs::exists(cache / "games" / key32('1') / "generated") && !fs::exists(cache / "games" / key32('1') / "Game.PDB"),
           "executable and status survive, intermediates (including the .pdb) are gone");
    expect(fs::exists(cache / "games" / key32('3') / "obj"), "other games are untouched");
  }
  report = scan_storage(catalog, cache, library);
  {  // superseded
    Plan plan = plan_superseded(report, {ida}, busy);
    expect(plan.items.size() == 1 && plan.items[0].path.filename() == key32('2'), "only the superseded build");
  }
  {  // failed/partial: diagnostics kept on request
    Plan keep = plan_failed_partial(report, true, busy);
    expect(busy.try_begin_maintenance(), "lock");
    ExecResult r = execute_plan(keep, cache, busy);
    busy.end_maintenance();
    expect(r.ok() && fs::exists(cache / "games" / (key32('1') + ".failed") / "build.log") && !fs::exists(cache / "games" / (key32('1') + ".failed") / "obj") &&
               !fs::exists(cache / "games" / (key32('9') + ".partial")),
           "failed build keeps build.log; partial folder removed");
    expect(fs::exists(cache / "games" / "mystery" / "keep.me") && entry_ready(cache / "games" / key32('1')), "unknown folders and finished builds untouched");
    report = scan_storage(catalog, cache, library);
    Plan all = plan_failed_partial(report, false, busy);
    busy.try_begin_maintenance();
    ExecResult r2 = execute_plan(all, cache, busy);
    busy.end_maintenance();
    expect(r2.ok() && !fs::exists(cache / "games" / (key32('1') + ".failed")), "full failed cleanup removes the failed folder");
  }
  report = scan_storage(catalog, cache, library);
  {  // zig cache: refused while a build runs, then cleared; games untouched
    expect(busy.try_begin_build(key32('3')), "build starts");
    Plan blocked = plan_zig_cache(report, cache, busy);
    expect(blocked.items.empty() && !blocked.excluded.empty(), "no plan while a build runs");
    expect(!busy.try_begin_maintenance(), "maintenance refused while a build runs");
    busy.end_build(key32('3'));
    Plan plan = plan_zig_cache(report, cache, busy);
    expect(plan.bytes == 1000, "zig plan sized");
    busy.try_begin_maintenance();
    ExecResult r = execute_plan(plan, cache, busy);
    busy.end_maintenance();
    expect(r.ok() && fs::is_empty(cache / "zig-cache") && entry_ready(cache / "games" / key32('3')), "compiler cache cleared independently");
  }
  {  // busy entry: excluded from planning, and a stale plan is refused at execution
    Plan stale = plan_archive(report, {idb}, busy);
    expect(!stale.items.empty(), "archive plan for B");
    expect(busy.try_begin_run(key32('3')), "game B runs");
    Plan fresh = plan_archive(report, {idb}, busy);
    expect(fresh.items.empty() && !fresh.excluded.empty(), "running game excluded from the plan");
    expect(!busy.try_begin_maintenance(), "no maintenance while a game runs");
    busy.end_run(key32('3'));
    expect(busy.try_begin_maintenance(), "lock");
    busy.end_maintenance();
    ExecResult unlocked = execute_plan(stale, cache, busy);
    expect(!unlocked.ok() && fs::exists(cache / "games" / key32('3')), "execution without the maintenance lock is refused");
  }
  {  // symlink escapes: a link inside a build folder pointing at the user's files
    std::error_code ec;
    fs::create_directory_symlink(outside, cache / "games" / key32('3') / "linked", ec);
    fs::create_symlink(outside / "precious.rom", cache / "games" / key32('3') / "linked.rom", ec);
    if (!ec) {
      report = scan_storage(catalog, cache, library);
      expect(report.find(idb)->dirs[0].has_symlink, "links are reported");
      Plan plan = plan_archive(report, {idb}, busy);
      busy.try_begin_maintenance();
      ExecResult r = execute_plan(plan, cache, busy);
      busy.end_maintenance();
      expect(fs::exists(outside / "precious.rom") && fs::exists(outside), "the target of a link is never deleted or followed");
      expect(!r.ok() && fs::is_symlink(cache / "games" / key32('3') / "linked"), "the link is skipped and reported, not removed");
      fs::remove(cache / "games" / key32('3') / "linked", ec);
      fs::remove(cache / "games" / key32('3') / "linked.rom", ec);
      Plan again = plan_archive(scan_storage(catalog, cache, library), {idb}, busy);
      busy.try_begin_maintenance();
      ExecResult r2 = execute_plan(again, cache, busy);
      busy.end_maintenance();
      expect(r2.ok() && !fs::exists(cache / "games" / key32('3')), "once the link is gone the folder is removed");
    }
    // a symlinked games/ directory and a symlinked entry folder
    const fs::path evil = dir / "evil";
    spit(evil / key32('4') / "precious.txt", "keep");
    fs::create_directory_symlink(evil / key32('4'), cache / "games" / key32('4'), ec);
    if (!ec) {
      Plan forged;
      forged.kind = PlanKind::archive;
      forged.items.push_back({cache / "games" / key32('4'), 4, true});
      busy.try_begin_maintenance();
      ExecResult r = execute_plan(forged, cache, busy);
      busy.end_maintenance();
      expect(!r.ok() && fs::exists(evil / key32('4') / "precious.txt"), "a symlinked entry folder is refused");
    }
  }
  {  // forged plans: traversal, absolute paths, unmanaged names
    const fs::path victim = outside / "precious.rom";
    const std::vector<fs::path> hostile = {
        cache / ".." / "outside" / "precious.rom", outside / "precious.rom", cache / "games" / key32('1') / ".." / ".." / ".." / "outside" / "precious.rom",
        cache / "library.json", cache / "games" / "mystery", cache / "games" / "mystery" / "keep.me", cache / "games", cache, cache / "zig-cache" / "a" / "b" / "c"};
    for (const auto &path : hostile) {
      Plan forged;
      forged.kind = PlanKind::archive;
      forged.items.push_back({path, 1, false});
      forged.items.push_back({path, 1, true});
      busy.try_begin_maintenance();
      ExecResult r = execute_plan(forged, cache, busy);
      busy.end_maintenance();
      expect(!r.ok() && fs::exists(victim) && fs::exists(cache / "games" / "mystery" / "keep.me") && fs::exists(cache / "games"), "forged item refused: " + path.string());
    }
  }
  {  // Legitimate plans become stale: links INTO the cache are not ownership.
    const fs::path protected_dir = cache / "library";
    spit(protected_dir / "generated.c", "protected sentinel");
    spit(protected_dir / "obj" / "keep.rom", "protected ROM");
    const fs::path owned = cache / "games" / key32('1');
    make_build(owned);
    const Plan original = plan_intermediates(scan_storage(catalog, cache, library), {ida}, busy);
    fs::rename(owned, cache / "saved-build");
    std::error_code ec;
    fs::create_directory_symlink(protected_dir, owned, ec);
    if (!ec) {
      busy.try_begin_maintenance();
      const auto r = execute_plan(original, cache, busy);
      busy.end_maintenance();
      expect(!r.ok() && fs::exists(protected_dir / "generated.c") && fs::exists(protected_dir / "obj" / "keep.rom"), "original intermediates plan rejects in-cache ancestor link");
      fs::remove(owned);
    }
    fs::rename(cache / "saved-build", owned);
    // All deletion kinds use the same traversal, including games/ and zig-cache/ ancestors.
    const auto rep = scan_storage(catalog, cache, library);
    spit(cache / "games" / (key32('1') + ".failed") / "generated.c", "failed intermediate");
    const auto failed_report = scan_storage(catalog, cache, library);
    const std::vector<Plan> plans = {plan_intermediates(rep, {ida}, busy), plan_archive(rep, {ida}, busy), plan_superseded(rep, {ida}, busy), plan_remove_from_library(rep, {ida}, true, busy),
                                  plan_failed_partial(failed_report, true, busy), plan_failed_partial(failed_report, false, busy)};
    spit(protected_dir / key32('1') / "generated.c", "protected");
    fs::rename(cache / "games", cache / "saved-games");
    fs::create_directory_symlink(protected_dir, cache / "games", ec);
    if (!ec) {
      for (const auto &plan : plans) {
        busy.try_begin_maintenance(); const auto r = execute_plan(plan, cache, busy); busy.end_maintenance();
        expect(!r.ok() && fs::exists(protected_dir / key32('1') / "generated.c"), "every games deletion kind rejects ancestor link");
      }
      fs::remove(cache / "games");
    }
    fs::rename(cache / "saved-games", cache / "games");
    spit(cache / "zig-cache" / "generated.c", "compiler intermediate");
    const auto zig = plan_zig_cache(rep, cache, busy);
    fs::rename(cache / "zig-cache", cache / "saved-zig");
    fs::create_directory_symlink(protected_dir, cache / "zig-cache", ec);
    if (!ec) {
      busy.try_begin_maintenance(); const auto r = execute_plan(zig, cache, busy); busy.end_maintenance();
      expect(!r.ok() && fs::exists(protected_dir / "generated.c"), "compiler cache rejects ancestor link into library");
      fs::remove(cache / "zig-cache");
    }
    fs::rename(cache / "saved-zig", cache / "zig-cache");
  }
#if !defined(_WIN32)
  {  // Bounded concurrent rename/link replacement of a managed ancestor.
    const fs::path owned = cache / "games" / key32('7'), saved = cache / "racing-build", protected_dir = cache / "library";
    spit(owned / "generated.c", "intermediate");
    Plan plan;
    plan.items.push_back({owned / "generated.c", 12, false});
    std::atomic<bool> started{false};
    std::thread attacker([&] {
      for (int i = 0; i < 300; ++i) {
        fs::rename(owned, saved);
        fs::create_directory_symlink(protected_dir, owned);
        started = true;
        std::this_thread::yield();
        fs::remove(owned);
        fs::rename(saved, owned);
      }
    });
    while (!started.load()) std::this_thread::yield();
    busy.try_begin_maintenance();
    for (int i = 0; i < 300; ++i) (void)execute_plan(plan, cache, busy);
    busy.end_maintenance();
    attacker.join();
    expect(fs::exists(protected_dir / "generated.c") && fs::file_size(protected_dir / "generated.c") == 18, "concurrent ancestor link swaps never delete the protected target");
  }
#endif
  {  // archive + catalog consequence; ROM and cover untouched
    report = scan_storage(catalog, cache, library);
    Plan plan = plan_archive(report, {ida}, busy);
    busy.try_begin_maintenance();
    ExecResult r = execute_plan(plan, cache, busy);
    busy.end_maintenance();
    apply_plan_to_catalog(plan, catalog);
    expect(r.ok() && !fs::exists(cache / "games" / key32('1')) && !fs::exists(cache / "games" / key32('2')), "all of A's build folders are gone");
    LibraryEntry *e = catalog.find_id(ida);
    expect(e != nullptr && e->archived && e->builds.size() == 2 && !e->rom_paths.empty(), "the library entry, history and ROM reference stay");
    expect(fs::exists(outside / "precious.rom") && fs::exists(library / "covers" / "a.png"), "the original ROM and covers are never deleted");
  }
  {  // remove from library, with and without the owned cache
    make_build(cache / "games" / key32('5'));
    LibraryEntry c = entry('c'); c.current_build_key = key32('5'); c.builds = {{key32('5'), 1, "compatibility", "", "", ""}};
    catalog.entries().push_back(c);
    report = scan_storage(catalog, cache, library);
    Plan keep = plan_remove_from_library(report, {c.id()}, false, busy);
    expect(keep.items.empty(), "removing only the entry deletes no files");
    apply_plan_to_catalog(keep, catalog);
    expect(catalog.find_id(c.id()) == nullptr && fs::exists(cache / "games" / key32('5')), "entry gone, cache untouched");
    catalog.entries().push_back(c);
    report = scan_storage(catalog, cache, library);
    Plan owned = plan_remove_from_library(report, {c.id()}, true, busy);
    busy.try_begin_maintenance();
    ExecResult r = execute_plan(owned, cache, busy);
    busy.end_maintenance();
    apply_plan_to_catalog(owned, catalog);
    expect(r.ok() && !fs::exists(cache / "games" / key32('5')) && catalog.find_id(c.id()) == nullptr && fs::exists(outside / "precious.rom"), "owned cache removed with the entry; ROM kept");
  }
#if !defined(_WIN32)
  if (geteuid() != 0) {  // read-only tree: denial is reported, nothing crashes, nothing outside is touched
    make_build(cache / "games" / key32('6'));
    LibraryEntry d = entry('d'); d.current_build_key = key32('6'); d.builds = {{key32('6'), 1, "compatibility", "", "", ""}};
    catalog.entries().push_back(d);
    fs::permissions(cache / "games" / key32('6') / "obj", fs::perms::owner_read | fs::perms::owner_exec);
    report = scan_storage(catalog, cache, library);
    Plan plan = plan_intermediates(report, {d.id()}, busy);
    busy.try_begin_maintenance();
    ExecResult r = execute_plan(plan, cache, busy);
    busy.end_maintenance();
    expect(!r.ok() && fs::exists(cache / "games" / key32('6') / "obj" / "0.o"), "a read-only folder is reported as denied");
    fs::permissions(cache / "games" / key32('6') / "obj", fs::perms::owner_all);
  }
#endif
  {  // SEG-132 (ADR 0279): a Master System game's save states (<library>/saves/master-system/<sha256>/<mapper>/...) are protected exactly like Genesis saves
    const fs::path lib = dir / "sms_library", cch = dir / "sms_cache";
    fs::remove_all(lib);
    fs::remove_all(cch);
    fs::create_directories(cch / "games");
    Catalog c(lib / "library.json");
    c.load();
    LibraryEntry g = entry('b');
    g.platform_id = "master-system";
    c.entries() = {g};
    const fs::path saves = lib / "saves" / "master-system" / digest('b');
    spit(saves / "sega" / "states" / "quick.sgstate", std::string(3000, 'q'));
    spit(saves / "rom_only" / "states" / "slot-1.sgstate", std::string(100, 'r'));
    spit(lib / "saves" / "master-system" / digest('f') / "sega" / "states" / "quick.sgstate", std::string(512, 'x'));   // another game
    BusyGuard bg;
    StorageReport r = scan_storage(c, cch, lib);
    const EntryUsage *u = r.find(g.id());
    expect(u != nullptr && u->user_data == 3100 && u->sms_saves && !u->genesis_saves, "SMS: the states of every mapping of the game are measured as user data");
    expect(u != nullptr && u->total.total() == 0, "SMS: player data is not part of the removable total");
    const Plan removal = plan_remove_from_library(r, {g.id()}, true, bg);
    bool names_saves = false;
    for (const auto &line : removal.remains) names_saves = names_saves || line.find("Save states of 1 Master System game") == 0;
    expect(names_saves, "SMS: removing the game from the library says its states are kept");
    Plan forged;
    forged.items = {{saves / "sega" / "states", 3000, true}, {saves, 0, true}, {lib / "saves", 0, true}};
    expect(bg.try_begin_maintenance(), "maintenance lock");
    const ExecResult refused = execute_plan(forged, cch, bg, lib);
    bg.end_maintenance();
    expect(refused.removed == 0 && fs::exists(saves / "sega" / "states" / "quick.sgstate"), "SMS: no plan can reach the states");
  }
  {  // SEG-131 (ADR 0278): a Genesis game's cartridge saves and save states (<library>/saves/genesis/<sha256>/...) are the player's data: measured as user data,
     // never part of the removable total, never reachable from a plan, and never deleted by build cleanup, archiving or removing the game from the library.
    const fs::path lib = dir / "gen_library", cch = dir / "gen_cache";
    fs::remove_all(lib);
    fs::remove_all(cch);
    fs::create_directories(cch / "games");
    Catalog c(lib / "library.json");
    c.load();
    LibraryEntry g = entry('d');
    c.entries() = {g};
    const fs::path saves = lib / "saves" / "genesis" / digest('d');
    spit(saves / "vanilla" / "cartridge.srm", std::string(512, 's'));
    spit(saves / "vanilla" / "states" / "quick.sgstate", std::string(4000, 'q'));
    spit(saves / "patches" / digest('e') / "cartridge.eep", std::string(128, 'e'));
    spit(lib / "saves" / "genesis" / digest('f') / "vanilla" / "cartridge.srm", std::string(512, 'x'));   // another game: not this entry's data
    BusyGuard bg;
    StorageReport r = scan_storage(c, cch, lib);
    const EntryUsage *u = r.find(g.id());
    expect(u != nullptr && u->user_data == 512 + 4000 + 128 && u->genesis_saves, "Genesis: cartridge saves and states of every version of the game are measured as user data");
    expect(u != nullptr && u->total.total() == 0, "Genesis: player data is not part of the removable total");
    const Plan removal = plan_remove_from_library(r, {g.id()}, true, bg);
    bool names_saves = false;
    for (const auto &line : removal.remains) names_saves = names_saves || line.find("Game saves and save states of 1 Genesis game") == 0;
    expect(names_saves, "Genesis: removing the game from the library says its saves and states are kept");
    {
      Plan forged;
      forged.items = {{saves / "vanilla" / "cartridge.srm", 512, false}, {saves / "vanilla" / "states", 4000, true}, {saves, 0, true}, {lib / "saves", 0, true}};
      expect(bg.try_begin_maintenance(), "maintenance lock");
      const ExecResult refused = execute_plan(forged, cch, bg, lib);
      bg.end_maintenance();
      expect(refused.removed == 0 && fs::exists(saves / "vanilla" / "cartridge.srm") && fs::exists(saves / "vanilla" / "states" / "quick.sgstate") && fs::exists(saves / "patches" / digest('e') / "cartridge.eep"),
             "Genesis: a forged plan naming player data is refused and the files survive");
    }
  }
  {  // SEG-109-T004 (ADR 0253): Sega CD games. Generated build folders are ordinary storage; the player's saves and recordings are protected user data that no
     // plan can contain and that execute_plan refuses by shape, even in a forged plan.
    const fs::path lib = dir / "scd_library", cch = dir / "scd_cache";
    fs::remove_all(lib);
    fs::remove_all(cch);
    fs::create_directories(cch / "games");
    Catalog c(lib / "library.json");
    c.load();
    LibraryEntry g = entry('c', "sega-cd");
    c.entries() = {g};
    const std::string id16 = digest('c').substr(0, 16);
    const fs::path folder = lib / "sega-cd" / id16;
    const char *viewer = "program-viewer";
    const auto lay_out = [&] {
      spit(folder / "build" / viewer, std::string(1000, 'x'));
      spit(folder / "build" / "program", std::string(500, 'x'));
      spit(folder / "build" / "status.json", "{}");
      spit(folder / "build" / "build.log", std::string(100, 'l'));
      spit(folder / "build.failed" / "build.log", std::string(70, 'f'));
      spit(folder / "build.partial" / "obj" / "x.o", std::string(40, 'p'));
      spit(folder / "backup-ram.bin", std::string(8192, 's'));
      spit(folder / "recordings" / "session-1.txt", std::string(300, 'r'));
      spit(folder / "states" / "quick.sgstate", std::string(1000, 'q'));   // SEG-132: the game's save states
      spit(folder / "run.log", std::string(50, 'g'));
      spit(folder / "build-backup-ram.bin", std::string(8192, 'b'));
      spit(cch / "sega-cd-objects" / "o1" / "x.o", std::string(600, 'o'));
    };
    lay_out();
    BusyGuard bg;
    StorageReport r = scan_storage(c, cch, lib);
    const EntryUsage *u = r.find(g.id());
    expect(u != nullptr && u->dirs.size() == 3, "Sega CD: the build, failed and partial folders are the entry's build folders");
    expect(u != nullptr && u->user_data == 8192 + 300 + 1000, "Sega CD: the backup RAM, the recordings and the save states are measured as user data");
    spit(folder / "backup-ram.kept-1.bin", std::string(8192, 'k'));   // saves an import replaced
    {
      const StorageReport with_kept = scan_storage(c, cch, lib);
      expect(with_kept.find(g.id()) != nullptr && with_kept.find(g.id())->user_data == 2 * 8192 + 300 + 1000, "Sega CD: kept saves are user data, too");
    }
    fs::remove(folder / "backup-ram.kept-1.bin");
    expect(u != nullptr && u->total.executable == 1500 && u->total.total() > 1500 && u->total.total() < 1500 + 8192 + 300 + 8192 + 1000, "Sega CD: user data is not part of the removable total");
    expect(u != nullptr && !u->dirs.empty() && u->dirs[0].name == "build" && u->dirs[0].kind == DirKind::current && u->dirs[0].valid_build && u->dirs[0].busy_key == "scd-" + id16, "Sega CD: the build folder is the current valid build, guarded by the entry's key");
    expect(r.scd_object_cache == 600 && r.failed_partial == 70 + 40, "Sega CD: the shared object cache and the failed/partial folders are sized");
    {  // every plan holds generated build folders only
      const std::vector<Plan> plans = {plan_archive(r, {g.id()}, bg), plan_failed_partial(r, false, bg), plan_failed_partial(r, true, bg), plan_remove_from_library(r, {g.id()}, true, bg)};
      bool only_generated = true;
      for (const auto &plan : plans)
        for (const auto &item : plan.items) {
          const std::string name = item.path.filename().string();
          const std::string parent = item.path.parent_path().filename().string();
          only_generated = only_generated && (name == "build" || name == "build.failed" || name == "build.partial" || parent == "build.failed");
        }
      expect(only_generated && !plans[0].items.empty() && plans[1].items.size() == 2, "Sega CD: no plan contains a save, a recording, a log or the game's folder");
      expect(plans[3].remains.size() > 3 && plans[3].remains.back().find("Save data, save states and input recordings") == 0, "Sega CD: removal states that saves and recordings are kept");
    }
    {  // a forged plan naming user data or the game's own folder is refused by shape; the files survive
      Plan forged;
      forged.items = {{folder / "backup-ram.bin", 8192, false}, {folder / "recordings", 300, true}, {folder / "states", 1000, true}, {folder / "run.log", 50, false}, {folder, 0, true}, {folder / "build" / ".." / "backup-ram.bin", 8192, false},
                      {folder / "recordings" / "session-1.txt", 300, false}, {lib / "sega-cd", 0, true}, {lib / "library.json", 0, false}};
      expect(bg.try_begin_maintenance(), "maintenance lock");
      const ExecResult refused = execute_plan(forged, cch, bg, lib);
      bg.end_maintenance();
      expect(refused.problems.size() == forged.items.size() && refused.removed == 0, "Sega CD: every forged item is refused");
      expect(fs::exists(folder / "backup-ram.bin") && fs::exists(folder / "recordings" / "session-1.txt") && fs::exists(folder / "run.log") && fs::exists(folder / "states" / "quick.sgstate"), "Sega CD: the save, the recording, the save states and the log survive a forged plan");
    }
    {  // a symlinked build folder or game folder is never followed; a library root that overlaps the cache root does not stop native cleanup
#if !defined(_WIN32)
      const fs::path outside_dir = dir / "scd_outside";
      spit(outside_dir / "keep.txt", "outside");
      fs::remove_all(folder / "build");
      fs::create_symlink(outside_dir, folder / "build");
      Plan forged;
      forged.items = {{folder / "build", 0, true}, {folder / "build" / "keep.txt", 7, false}};
      expect(bg.try_begin_maintenance(), "maintenance lock for the symlink probe");
      const ExecResult linked = execute_plan(forged, cch, bg, lib);
      bg.end_maintenance();
      expect(fs::exists(outside_dir / "keep.txt") && linked.removed == 0, "Sega CD: a symlinked build folder is refused, the target survives");
      fs::remove(folder / "build");
#endif
      const fs::path same = dir / "overlap";
      fs::remove_all(same);
      spit(same / "games" / key32('7') / "generated.c", "x");
      Plan native;
      native.items = {{same / "games" / key32('7') / "generated.c", 1, false}};
      expect(bg.try_begin_maintenance(), "maintenance lock for the overlap probe");
      const ExecResult overlapped = execute_plan(native, same, bg, same);
      bg.end_maintenance();
      expect(overlapped.ok() && !fs::exists(same / "games" / key32('7') / "generated.c"), "a native item is still removable when the library root equals the cache root");
      lay_out();
    }
    {  // archive: the build folders go, the player's data stays; a running game or build protects its folders
      bg.try_begin_run("scd-" + id16);
      const Plan blocked = plan_archive(r, {g.id()}, bg);
      expect(blocked.items.empty() && !blocked.excluded.empty(), "Sega CD: a running game excludes the entry from cleanup");
      expect(!bg.try_begin_maintenance(), "no maintenance while a game runs");
      bg.end_run("scd-" + id16);
      expect(bg.try_begin_maintenance(), "maintenance lock again");
      const Plan archive = plan_archive(r, {g.id()}, bg);
      const ExecResult done = execute_plan(archive, cch, bg, lib);
      bg.end_maintenance();
      expect(done.ok() && !fs::exists(folder / "build") && !fs::exists(folder / "build.failed") && !fs::exists(folder / "build.partial"), "Sega CD: the archive removes the generated build folders");
      expect(fs::file_size(folder / "backup-ram.bin") == 8192 && fs::exists(folder / "recordings" / "session-1.txt"), "Sega CD: the save and the recordings are untouched by the archive");
      lay_out();
    }
    {  // the cache cleanup also covers the Sega CD object cache, never a save
      r = scan_storage(c, cch, lib);
      const Plan cache_plan = plan_zig_cache(r, cch, bg);
      bool objects = false;
      for (const auto &item : cache_plan.items) objects = objects || item.path.string().find("sega-cd-objects") != std::string::npos;
      expect(objects, "Sega CD: the compiler cache plan includes the shared object cache");
      expect(bg.try_begin_maintenance(), "maintenance lock for the cache plan");
      const ExecResult done = execute_plan(cache_plan, cch, bg, lib);
      bg.end_maintenance();
      expect(done.ok() && !fs::exists(cch / "sega-cd-objects" / "o1") && fs::exists(folder / "backup-ram.bin"), "Sega CD: the object cache is removable, the save is not part of it");
    }
    {  // removal from the library with its build folders keeps the user data
      lay_out();
      r = scan_storage(c, cch, lib);
      const Plan removal = plan_remove_from_library(r, {g.id()}, true, bg);
      expect(bg.try_begin_maintenance(), "maintenance lock for the removal");
      const ExecResult done = execute_plan(removal, cch, bg, lib);
      bg.end_maintenance();
      expect(done.ok() && !fs::exists(folder / "build") && fs::exists(folder / "backup-ram.bin") && fs::exists(folder / "recordings" / "session-1.txt"), "Sega CD: removal deletes the build folders and keeps saves and recordings");
      lay_out();   // the game is no longer in the library: its generated build folders stay reclaimable as unlinked rows, its user data is not reported
      // SEG-148-T016 (ADR 0359): a mod has the same folders under variants/<32 hex>, with the same protection
      const std::string mod = std::string(32, 'a'), gone = std::string(32, 'b');
      const fs::path mdir = folder / "variants" / mod, gdir = folder / "variants" / gone;
      spit(mdir / "build" / "modded" / viewer, std::string(700, 'x'));
      spit(mdir / "build" / "disc" / "Game.bin", std::string(900, 'd'));
      spit(mdir / "build.failed" / "modded.log", std::string(30, 'f'));
      spit(mdir / "backup-ram.bin", std::string(8192, 'm'));
      spit(mdir / "states" / "quick.sgstate", std::string(200, 'q'));
      spit(gdir / "build" / viewer, std::string(10, 'x'));
      spit(gdir / "recordings" / "session-1.txt", std::string(60, 'r'));
      spit(folder / "variants" / "not-a-mod" / "build" / viewer, "x");
      InstalledPatch installed;
      installed.identity = mod + mod;
      c.entries()[0].patches = {installed};
      r = scan_storage(c, cch, lib);
      const EntryUsage *mu = r.entries.empty() ? nullptr : &r.entries.front();
      expect(mu != nullptr && mu->dirs.size() == 6 && mu->user_data == 8192 + 300 + 1000 + 8192 + 200 + 60, "Sega CD mods: every mod's build folders and player data are measured");
      if (mu != nullptr)
        for (const auto &d : mu->dirs) {
          if (d.path == mdir / "build") expect(d.kind == DirKind::current && d.valid_build && d.busy_key == "scd-" + id16, "Sega CD mods: an installed mod's build is current");
          if (d.path == gdir / "build") expect(d.kind == DirKind::superseded, "Sega CD mods: the build of a removed mod is superseded");
        }
      const Plan mod_archive = plan_archive(r, {g.id()}, bg);
      expect(bg.try_begin_maintenance(), "maintenance lock for the mods");
      const ExecResult mod_done = execute_plan(mod_archive, cch, bg, lib);
      Plan mod_forged = mod_archive;
      mod_forged.items = {{mdir / "backup-ram.bin", 8192, false}, {mdir / "states", 200, true}, {mdir, 0, true}, {folder / "variants", 0, true}, {folder / "variants" / "not-a-mod" / "build", 1, true}};
      const ExecResult mod_refused = execute_plan(mod_forged, cch, bg, lib);
      bg.end_maintenance();
      expect(mod_done.ok() && !fs::exists(mdir / "build") && !fs::exists(mdir / "build.failed") && fs::file_size(mdir / "backup-ram.bin") == 8192 && fs::exists(mdir / "states" / "quick.sgstate") && fs::exists(gdir / "recordings" / "session-1.txt"),
             "Sega CD mods: the archive removes the builds and keeps every mod's player data");
      expect(mod_refused.removed == 0 && fs::exists(mdir / "backup-ram.bin") && fs::exists(folder / "variants" / "not-a-mod" / "build" / viewer), "Sega CD mods: a forged plan reaches neither saves nor foreign folders");
      fs::remove_all(folder / "variants");
      lay_out();
      spit(mdir / "build" / viewer, "x");
      c.entries().clear();
      r = scan_storage(c, cch, lib);
      expect(r.unlinked.size() == 4 && plan_failed_partial(r, false, bg).items.size() == 2, "Sega CD mods: a removed game's mod builds are listed as unlinked");
      fs::remove_all(folder / "variants");
      r = scan_storage(c, cch, lib);
      expect(r.unlinked.size() == 3 && plan_failed_partial(r, false, bg).items.size() == 2, "Sega CD: the build folders of a removed game are listed as unlinked, only failed/partial ones are offered");
    }
  }
  {  // policy: keep the newest N, never favorites or active games
    Catalog p(dir / "policy.json");
    p.load();
    StorageReport rep;
    for (int i = 0; i < 5; ++i) {
      LibraryEntry e = entry(static_cast<char>('0' + i));
      e.last_played_at = 100 + i;
      e.favorite = i == 0;
      p.entries().push_back(e);
      EntryUsage u;
      u.id = e.id();
      BuildDirUsage d;
      d.kind = DirKind::current;
      d.valid_build = true;
      u.dirs.push_back(d);
      rep.entries.push_back(u);
    }
    CleanupPolicy policy;
    policy.mode = "keep_last_n";
    policy.keep_last_n = 2;
    const auto candidates = policy_eviction_candidates(p, rep, policy, {entry('1').id()});
    // newest two (4, 3) kept; 2, 1, 0 are older: 1 is active, 0 is a favorite => only 2
    expect(candidates.size() == 1 && candidates[0] == entry('2').id(), "eviction skips favorites and active games");
    policy.mode = "never";
    expect(policy_eviction_candidates(p, rep, policy, {}).empty(), "no eviction unless the policy is on");
    expect(describe_policy(policy).find("Finished builds are not removed to save space") == 0 && describe_policy(policy).find("Updating") != std::string::npos, "policy text states exactly what happens, without contradicting the recompile option");
  }
  {  // SEG-150-T007 (Settings > Storage & Data): EVERY cleanup plan, executed on a library that holds the player's own data, reclaims exactly the bytes its preview named
     // and leaves saves, save states, input recordings, mod approvals, covers, the catalog, settings and the ROM byte-identical.
    const fs::path root = dir / "protected_matrix";
    fs::remove_all(root);
    const fs::path pcache = root / "cache", plibrary = root / "library", prom = root / "roms" / "keep.md";
    fs::create_directories(pcache / "games");
    spit(prom, "ROM BYTES");
    spit(plibrary / "covers" / "c.png", "cover");
    spit(plibrary / "saves" / "genesis" / digest('d') / "vanilla" / "cartridge.srm", std::string(512, 's'));
    spit(plibrary / "saves" / "genesis" / digest('d') / "vanilla" / "states" / "quick.sgstate", std::string(900, 'q'));
    spit(plibrary / "saves" / "master-system" / digest('e') / "sega" / "states" / "slot-1.sgstate", std::string(300, 'm'));
    spit(plibrary / "sega-cd" / std::string(16, 'c') / "backup-ram.bin", std::string(64, 'b'));
    spit(plibrary / "sega-cd" / std::string(16, 'c') / "recordings" / "take1.inputrec", std::string(40, 'r'));
    spit(plibrary / "recordings" / "genesis" / digest('d') / "take2.inputrec", std::string(40, 'r'));
    spit(plibrary / "patches" / digest('p') / "approval.json", "{\"approved\":true}");
    spit(plibrary / "launcher-settings.json", "{\"schema\":1}");
    Catalog pcatalog(plibrary / "library.json");
    pcatalog.load();
    LibraryEntry pa = entry('a'); pa.rom_paths = {prom.string()}; pa.current_build_key = key32('1'); pa.builds = {{key32('2'), 1, "compatibility", "", "", ""}, {key32('1'), 2, "compatibility", "", "", ""}};
    LibraryEntry pb = entry('b'); pb.current_build_key = key32('3'); pb.builds = {{key32('3'), 3, "compatibility", "", "", ""}};
    pcatalog.entries() = {pa, pb};
    make_build(pcache / "games" / key32('1'));
    make_build(pcache / "games" / key32('2'), 500);
    make_build(pcache / "games" / key32('3'));
    spit(pcache / "games" / (key32('1') + ".failed") / "build.log", std::string(70, 'f'));
    spit(pcache / "games" / (key32('9') + ".partial") / "obj" / "y.o", std::string(40, 'p'));
    spit(pcache / "zig-cache" / "o" / "blob", std::string(900, 'z'));
    expect(pcatalog.save(), "the protected-data fixture catalog is saved");
    const auto snapshot = [&](const fs::path &base) {   // every file under `base` with its bytes: what a cleanup must not change
      std::map<std::string, std::string> files;
      std::error_code ec;
      if (fs::exists(base, ec))
        for (const auto &it : fs::recursive_directory_iterator(base, ec))
          if (it.is_regular_file(ec)) { std::ifstream in(it.path(), std::ios::binary); std::ostringstream text; text << in.rdbuf(); files[fs::relative(it.path(), base).string()] = text.str(); }
      return files;
    };
    const auto library_before = snapshot(plibrary), rom_before = snapshot(root / "roms");
    expect(library_before.size() >= 10, "the fixture holds the player's data");
    const std::string ids_a = pa.id(), ids_b = pb.id();
    const auto run_plan = [&](const std::string &name, const std::function<Plan(const StorageReport &, const BusyGuard &, const fs::path &)> &make) {
      const fs::path copy = root / ("run_" + name);
      fs::remove_all(copy);
      fs::create_directories(copy);
      fs::copy(pcache, copy / "cache", fs::copy_options::recursive);
      BusyGuard guard;
      const StorageReport rep = scan_storage(pcatalog, copy / "cache", plibrary);
      const Plan plan = make(rep, guard, copy / "cache");
      std::uintmax_t sum = 0;
      for (const auto &item : plan.items) sum += item.bytes;
      expect(!plan.items.empty() && plan.bytes == sum, name + ": the preview's byte total is the sum of its items");
      for (const auto &item : plan.items)
        expect(is_within(copy / "cache", item.path) && !is_within(plibrary, item.path) && !is_within(root / "roms", item.path), name + ": every planned path is inside the disposable cache");
      expect(guard.try_begin_maintenance(), name + ": maintenance lock");
      const ExecResult result = execute_plan(plan, copy / "cache", guard, plibrary);
      guard.end_maintenance();
      expect(result.ok() && result.bytes_freed == plan.bytes, name + ": exactly the previewed bytes were freed");
      expect(snapshot(plibrary) == library_before && snapshot(root / "roms") == rom_before, name + ": saves, save states, recordings, approvals, covers, catalog, settings and the ROM are untouched");
      fs::remove_all(copy);
    };
    run_plan("zig", [&](const StorageReport &r, const BusyGuard &g, const fs::path &cache_copy) { return plan_zig_cache(r, cache_copy, g); });
    run_plan("intermediates", [&](const StorageReport &r, const BusyGuard &g, const fs::path &) { return plan_intermediates(r, {ids_a, ids_b}, g); });
    run_plan("superseded", [&](const StorageReport &r, const BusyGuard &g, const fs::path &) { return plan_superseded(r, {ids_a}, g); });
    run_plan("failed_keep_logs", [&](const StorageReport &r, const BusyGuard &g, const fs::path &) { return plan_failed_partial(r, true, g); });
    run_plan("failed_all", [&](const StorageReport &r, const BusyGuard &g, const fs::path &) { return plan_failed_partial(r, false, g); });
    run_plan("archive", [&](const StorageReport &r, const BusyGuard &g, const fs::path &) { return plan_archive(r, {ids_a, ids_b}, g); });
    run_plan("remove_with_builds", [&](const StorageReport &r, const BusyGuard &g, const fs::path &) { return plan_remove_from_library(r, {ids_a}, true, g); });
    {   // a forged plan that names the player's data is refused outright
      BusyGuard guard;
      Plan forged;
      forged.kind = PlanKind::intermediates;
      forged.items = {{plibrary / "saves" / "genesis" / digest('d') / "vanilla" / "cartridge.srm", 512, false}, {plibrary / "patches" / digest('p'), 18, true}, {plibrary / "recordings", 40, true}, {prom, 9, false}};
      forged.bytes = 512 + 18 + 40 + 9;
      expect(guard.try_begin_maintenance(), "maintenance lock (forged plan)");
      const ExecResult refused = execute_plan(forged, pcache, guard, plibrary);
      guard.end_maintenance();
      expect(refused.removed == 0 && !refused.ok() && snapshot(plibrary) == library_before && snapshot(root / "roms") == rom_before, "a forged plan naming saves, approvals, recordings or the ROM removes nothing");
    }
    fs::remove_all(root);
  }
#if defined(_WIN32)
  {   // a file that Windows keeps locked for a moment (a program that has just ended, a virus scanner) does not fail a cleanup; a lasting lock is reported
    const fs::path locked = dir / "locked" / "cache";
    Catalog lcatalog(dir / "locked" / "library" / "library.json");
    LibraryEntry e = entry('c');
    e.current_build_key = key32('5');
    e.builds = {{key32('4'), 1, "compatibility", "", "", ""}, {key32('5'), 2, "compatibility", "", "", ""}};
    lcatalog.entries() = {e};
    const auto hold = [&](const fs::path &p) { return CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); };
    const auto clean = [&] {
      BusyGuard guard;
      const Plan plan = plan_superseded(scan_storage(lcatalog, locked, dir / "locked" / "library"), {lcatalog.entries()[0].id()}, guard);
      expect(plan.items.size() == 1 && guard.try_begin_maintenance(), "lock test: one superseded build");
      const ExecResult r = execute_plan(plan, locked, guard);
      guard.end_maintenance();
      return r;
    };
    make_build(locked / "games" / key32('4'));
    make_build(locked / "games" / key32('5'));
    const HANDLE brief = hold(locked / "games" / key32('4') / exe_name);
    expect(brief != INVALID_HANDLE_VALUE, "lock test: the program is held");
    std::thread release([brief] { std::this_thread::sleep_for(std::chrono::milliseconds(400)); CloseHandle(brief); });
    const ExecResult waited = clean();
    release.join();
    expect(waited.ok() && !fs::exists(locked / "games" / key32('4')), "a briefly locked build is removed");
    make_build(locked / "games" / key32('4'));
    const HANDLE lasting = hold(locked / "games" / key32('4') / exe_name);
    const ExecResult refused = clean();
    CloseHandle(lasting);
    expect(!refused.ok() && fs::exists(locked / "games" / key32('4') / exe_name) && entry_ready(locked / "games" / key32('5')), "a lasting lock is reported; the current build stays");
  }
#endif
  fs::remove_all(dir);
  if (failures != 0) return 1;
  std::cout << "storage_test: ok\n";
  return 0;
}
