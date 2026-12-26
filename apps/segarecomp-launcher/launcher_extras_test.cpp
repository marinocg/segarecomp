// Play time, folder intake, the game report link, the list of games that work and the resume marker.

#include "launcher_extras.hpp"
#include "library_catalog.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using namespace launcher;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

static void write(const fs::path &file, const std::string &text) {
  fs::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary) << text;
}

int main(int argc, char **argv) {
  CHECK(argc == 2);   // the repository's README.md
  const fs::path root = fs::temp_directory_path() / "segarecomp-launcher-extras-test";
  fs::remove_all(root);

  CHECK(play_time_text(0).empty());
  CHECK(play_time_text(59) == "under a minute");
  CHECK(play_time_text(60) == "1 min");
  CHECK(play_time_text(3600 + 5 * 60) == "1 h 05 min");

  write(root / "games" / "b.md", std::string(40000, 'x'));
  write(root / "games" / "a.sms", "x");
  write(root / "games" / "README.md", "text");
  write(root / "games" / "notes.txt", "text");
  write(root / "games" / "disc" / "d.cue", "x");
  write(root / "games" / "disc" / "d (Track 1).bin", "x");
  const auto names = [](const std::vector<std::string> &paths) {
    std::string out;
    for (const auto &p : paths) out += fs::path(p).filename().string() + "|";
    return out;
  };
  bool left_out = true;
  CHECK(names(expand_import_paths({(root / "games").string()}, &left_out)) == "a.sms|b.md|d.cue|");
  CHECK(!left_out);
  CHECK(expand_import_paths({(root / "games").string()}, &left_out, 2).size() == 2 && left_out);
  CHECK(names(expand_import_paths({(root / "games" / "notes.txt").string()})) == "notes.txt|");   // a chosen file is never filtered
  CHECK(expand_import_paths({}).empty());

  GameReport report{"Sonic & Knuckles #1", "Genesis / Mega Drive", "usa", "abc123", "v0.14.0", "Windows", "Optimized", ""};
  const std::string url = game_report_url(report);
  CHECK(url.rfind("https://github.com/marinocg/segarecomp/issues/new?template=game_report.yml&", 0) == 0);
  CHECK(url.find("&game=Sonic%20%26%20Knuckles%20%231&") != std::string::npos);
  CHECK(url.find("&mods=") == std::string::npos);
  CHECK(url.find('#') == std::string::npos);

  std::ifstream readme(argv[argc - 1], std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(readme)), std::istreambuf_iterator<char>());
  CHECK(!text.empty());
  for (const WorkingGames &g : working_games()) {   // every title the launcher names is one the README names
    for (std::size_t from = 0; from < g.games.size();) {
      std::size_t cut = from;
      for (int depth = 0; cut < g.games.size() && !(depth == 0 && g.games[cut] == ','); ++cut) depth += g.games[cut] == '(' ? 1 : g.games[cut] == ')' ? -1 : 0;
      std::string name = g.games.substr(from, cut - from);
      if (const auto paren = name.find(" ("); paren != std::string::npos) name.resize(paren);
      if (text.find(name) == std::string::npos) { std::fprintf(stderr, "FAIL: not in README: %s\n", name.c_str()); ++failures; }
      from = cut + 2;
    }
  }

  const fs::path log = root / "run.log";
  write(log, "VIEWER_STATE {\"event\":\"save\",\"slot\":0,\"status\":\"ok\",\"detail\":\"quick\"}\n");
  CHECK(!run_log_saved_auto_state(log));
  write(log, "x\nVIEWER_STATE {\"event\":\"save\",\"slot\":6,\"status\":\"ok\",\"detail\":\"auto.sgstate\"}\n");
  CHECK(run_log_saved_auto_state(log));
  write(log, "VIEWER_STATE {\"event\":\"save\",\"slot\":6,\"status\":\"failed\",\"detail\":\"x\"}\n");
  CHECK(!run_log_saved_auto_state(log));
  CHECK(!run_log_saved_auto_state(root / "missing.log"));

  // the library keeps play time and the marker, and writes neither for a game that has none
  Catalog catalog(root / "library.json");
  (void)catalog.load();
  LibraryEntry plain;
  plain.platform_id = "genesis";
  plain.sha256 = std::string(64, 'a');
  plain.detected_title = "Plain";
  catalog.entries().push_back(plain);
  CHECK(catalog.save());
  {
    std::ifstream in(root / "library.json", std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(saved.find("play_seconds") == std::string::npos && saved.find("resume_key") == std::string::npos);
  }
  catalog.entries()[0].play_seconds = 125;
  catalog.entries()[0].resume_key = "0123";
  CHECK(catalog.save());
  Catalog again(root / "library.json");
  (void)again.load();
  CHECK(again.entries().size() == 1 && again.entries()[0].play_seconds == 125 && again.entries()[0].resume_key == "0123");

  fs::remove_all(root);
  if (failures == 0) std::puts("launcher_extras_test: ok");
  return failures == 0 ? 0 : 1;
}
