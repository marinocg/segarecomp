// ADR 0383: the launcher's recompilation maps without a window: the store, the lookup order (installed, beside the game, official catalog), the refusals, the player's
// choice, and what a map changes in the cache identity. The "server" is an in-memory table; synthetic identities only.

#include "library_catalog.hpp"
#include "recomp_maps.hpp"
#include "segarecomp/sha256.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace launcher;

namespace {
int failures = 0;
void expect(bool condition, const std::string &message) {
  if (!condition) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}
std::string sha(const std::string &s) { return segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(s.data()), s.size()}); }
void put(const fs::path &p, const std::string &s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; }

std::string map_for(const std::string &game, const std::string &roots = R"("0x200")") {
  return R"({"format":"segarecomp-recompilation-map","schema":1,"platform":"genesis","identity":{"cartridge":")" + game +
         R"("},"provenance":{"tool":"test","tool_version":"1","human_reviewed":false,"evidence":"mixed"},"sources":[{"id":"rom","kind":"cartridge","size":"0x4000","sha256":")" + game +
         R"("}],"code":[{"source":"rom","roots":[)" + roots + "]}]}";
}

struct Server {
  std::map<std::string, std::string> files;
  std::vector<std::string> asked;
  remote::Transport transport() {
    return [this](const std::string &url, const fs::path &out, std::uint64_t max, remote::Progress &) {
      asked.push_back(url);
      const auto it = files.find(url);
      if (it == files.end()) return remote::Fetch::unavailable;
      if (it->second.size() > max) return remote::Fetch::too_large;
      put(out, it->second);
      return remote::Fetch::ok;
    };
  }
};
}  // namespace

int main() {
  const fs::path dir = fs::temp_directory_path() / "segarecomp-launcher-maps-test";
  fs::remove_all(dir);
  const fs::path library = dir / "library", rom = dir / "games" / "game.md";
#if defined(_WIN32)
  _putenv_s("SEGARECOMP_LIBRARY_DIR", library.string().c_str());
#else
  setenv("SEGARECOMP_LIBRARY_DIR", library.string().c_str(), 1);
#endif
  const std::string game(64, 'a'), other(64, 'b');
  put(rom, "rom");
  remote::Progress progress;
  const std::string base = maps::catalog_url(*maps::platform("genesis"));
  expect(base == "https://marinocg.github.io/segarecomp-patches/maps/genesis/", "the official folder: " + base);
  expect(maps::platform("master-system") == nullptr && maps::ensure(library, "master-system", game, rom, {}, progress).found == maps::Found::none, "a console without maps has none");
  {   // ADR 0404: a Sega CD map is kept by the digest of the disc's data track, and only for that disc
    const std::string scd = R"({"format":"segarecomp-recompilation-map","schema":1,"platform":"sega-cd","identity":{"disc":")" + game +
                            R"("},"provenance":{"tool":"test","tool_version":"1","human_reviewed":false,"evidence":"mixed"},"sources":[{"id":"f0","kind":"disc-file","size":"0x800","sha256":")" + other +
                            R"("}],"code":[{"source":"f0","ranges":[["0x0","0x100"]]}]})";
    const fs::path file = dir / "disc.map.json";
    put(file, scd);
    expect(!maps::install(library, "sega-cd", other, file, "file").empty(), "a map of another disc is refused");
    expect(maps::install(library, "sega-cd", game, file, "file").empty() && maps::find(library, "sega-cd", game).roots == 1U, "the disc's own map is installed");
    expect(maps::for_disc(library, dir / "missing.cue", {}).empty(), "an unreadable disc has no map");
  }

  // nothing anywhere, without and with a network
  expect(maps::ensure(library, "genesis", game, rom, {}, progress).found == maps::Found::none, "no map and no network: none");
  Server server;
  expect(maps::ensure(library, "genesis", game, rom, server.transport(), progress).found == maps::Found::offline && server.asked.size() == 1, "an unreachable catalog is `offline`");
  server.files[base + "index.json"] = R"({"format":1,"platform":"genesis","maps":[]})";
  expect(maps::ensure(library, "genesis", game, rom, server.transport(), progress).found == maps::Found::none, "a catalog without this game: none");

  // official catalog
  const std::string first = map_for(game), second = map_for(game, R"("0x200","0x300")");
  const auto index = [&](const std::string &map, const std::string &id) {
    return R"({"format":1,"platform":"genesis","maps":[{"game":"g","title":"G","cartridge_sha256":")" + id + R"(","map_sha256":")" + map + R"(","size":1,"path":"g"}]})";
  };
  server.files[base + "index.json"] = index(sha(first), game);
  server.files[base + sha(first) + ".json"] = second;   // wrong bytes under that name
  expect(maps::ensure(library, "genesis", game, rom, server.transport(), progress).found == maps::Found::refused && maps::find(library, "genesis", game).path.empty(), "a digest mismatch installs nothing");
  server.files[base + sha(first) + ".json"] = first;
  expect(maps::ensure(library, "genesis", game, rom, server.transport(), progress).found == maps::Found::catalog, "the official map is installed");
  auto r = maps::find(library, "genesis", game);
  expect(r.map_sha256 == sha(first) && r.origin == "catalog" && r.evidence == "mixed" && r.roots == 1 && r.enabled && fs::is_regular_file(r.path), "its record");
  server.asked.clear();
  expect(maps::ensure(library, "genesis", game, rom, server.transport(), progress).found == maps::Found::installed && server.asked.empty(), "an installed map asks nobody");
  expect(maps::ensure(library, "genesis", game, rom, server.transport(), progress, true).found == maps::Found::installed && server.asked.size() == 1, "an explicit check reads the index only");
  server.files[base + "index.json"] = index(sha(second), game);
  server.files[base + sha(second) + ".json"] = second;
  expect(maps::ensure(library, "genesis", game, rom, server.transport(), progress, true).found == maps::Found::catalog && maps::find(library, "genesis", game).roots == 2, "a newer official map replaces it");
  expect(!fs::exists(library / "maps" / "genesis" / (sha(first) + ".json")), "the replaced file is gone");
  server.files.clear();
  expect(maps::ensure(library, "genesis", game, rom, server.transport(), progress, true).found == maps::Found::offline && maps::find(library, "genesis", game).map_sha256 == sha(second), "a failed check keeps the installed map");

  // a catalog row that leads to the map of another game
  server.files[base + "index.json"] = index(sha(first), other);
  server.files[base + sha(first) + ".json"] = first;
  expect(maps::ensure(library, "genesis", other, rom, server.transport(), progress).found == maps::Found::refused && maps::find(library, "genesis", other).path.empty(), "a map of another image is refused");

  // the view: attached for the original image, with the choice, with any mod, and never for a schema 2 patch, whose image the launcher makes itself
  LibraryEntry entry;
  entry.platform_id = "genesis";
  entry.sha256 = game;
  entry.aot_policy = "optimized";
  Layout layout;
  layout.root = dir / "pkg";
  RomView view = view_from_entry(entry);
  expect(view.uses_map() && view.recomp_map_sha256 == sha(second), "the library view carries the map");
  const auto with_map = entry_dir(view, layout);
  RomView compat = view;
  compat.aot_policy = "compatibility";
  expect(!compat.uses_map(), "Compatibility compiles everything: no map");
  RomView mod = view;
  mod.luau_identity = std::string(64, 'c');
  mod.luau_effective_sha256 = game;
  maps::attach(mod, library);
  expect(mod.uses_map() && entry_dir(mod, layout) != with_map, "a mod that leaves the cartridge unchanged uses the same map, in its own build");
  mod.luau_effective_sha256 = other;
  maps::attach(mod, library);
  expect(mod.uses_map() && maps::applicable(mod), "so does a mod that changes the cartridge: the build compares the two images");
  RomView patched = view;
  patched.patch_identity = std::string(64, 'd');
  patched.patch_target_sha256 = other;
  maps::attach(patched, library);
  expect(!patched.uses_map(), "an image patched by the launcher does not");
  expect(maps::set_enabled(library, "genesis", game, false) && !view_from_entry(entry).uses_map(), "switched off");
  expect(entry_dir(view_from_entry(entry), layout) != with_map, "with and without a map are different builds");
  expect(maps::remove(library, "genesis", game) && !maps::find(library, "genesis", game).enabled, "removing the map keeps the choice");
  expect(maps::set_enabled(library, "genesis", game, true) && !view_from_entry(entry).uses_map(), "on, but nothing is installed");

  // beside the game: ours is found among others, damaged files are skipped
  put(rom.parent_path() / "a.map.json", "damaged");
  put(rom.parent_path() / "b.map.json", map_for(other));
  put(rom.parent_path() / "c.map.json", first);
  server.asked.clear();
  expect(maps::ensure(library, "genesis", game, rom, server.transport(), progress).found == maps::Found::beside && server.asked.empty(), "the file beside the game wins over the catalog");
  expect(view_from_entry(entry).recomp_map_sha256 == sha(first) && entry_dir(view_from_entry(entry), layout) != with_map, "another map is another build");

  // reuse: only the program of exactly this map
  view = view_from_entry(entry);
  const auto status = [&](const std::string &name, const std::string &map) {
    const fs::path e = dir / name;
    put(e / "game", "x");
    put(e / "game.exe", "x");
    put(e / "status.json", R"({"status":"ok","aot_policy":{"requested":"optimized","requested_model":"gen2","effective":"recompilation_map","fallback":false,"reason":"none")" +
                               (map.empty() ? std::string() : R"(,"map_sha256":")" + map + "\"") + R"(,"admitted_ppm":77000,"validator":"accepted"}})");
    return read_policy_report(e);
  };
  const PolicyReport report = status("one", sha(first));
  expect(report.map_sha256 == sha(first) && effective_mode(report) == "optimized" && policy_summary(report) == "Optimized build (recompilation map)", "how the build is described");
  expect(!entry_ready_for(dir / "one", compat, layout), "never reused for Compatibility");

  // the typed Genesis stop of an incomplete map restarts once in Compatibility; any other end does not
  put(dir / "stop.log", R"({"result":"stop","stop_class":"unresolved_indirect_target"})");
  put(dir / "end.log", R"({"result":"stop","stop_class":"unsupported_instruction"})");
  const auto next = decide_after_stop(view, 0, dir / "stop.log", false);   // the viewer exits 0 after a typed stop
  expect(next.restart && !next.next.optimized() && !next.notice.empty(), "restart in Compatibility");
  expect(!decide_after_stop(view, 1, dir / "stop.log", true).restart && !decide_after_stop(view, 1, dir / "end.log", false).restart && !decide_after_stop(view, 0, dir / "end.log", false).restart &&
             !decide_after_stop(compat, 0, dir / "stop.log", false).restart,
         "once, and only for that stop of an Optimized program");

  // a damaged copy of an installed map counts as not installed, and the next lookup replaces it
  put(library / "maps" / "genesis" / (sha(first) + ".json"), "damaged");
  expect(maps::set_enabled(library, "genesis", game, true) && maps::find(library, "genesis", game).path.empty(), "a damaged map is not used");
  expect(maps::ensure(library, "genesis", game, rom, {}, progress).found == maps::Found::beside && maps::find(library, "genesis", game).map_sha256 == sha(first), "and is replaced");

  // a damaged store is an empty one, never a crash
  put(library / "maps" / "genesis" / "index.json", "{");
  expect(maps::find(library, "genesis", game).path.empty(), "a damaged index reads as no map");
  fs::remove_all(dir);
  if (failures != 0) return 1;
  std::cout << "launcher_maps_test passed\n";
  return 0;
}
