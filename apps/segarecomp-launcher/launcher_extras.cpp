#include "launcher_extras.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <set>

namespace fs = std::filesystem;

namespace launcher {

namespace {

std::string utf8_of(const fs::path &p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

std::string lower(std::string s) {
  for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool is_game_file(const fs::path &file) {
  static const std::set<std::string> extensions = {".md", ".bin", ".gen", ".smd", ".sms", ".32x", ".zip", ".cue", ".chd", ".iso"};
  const std::string ext = lower(utf8_of(file.extension()));
  if (extensions.count(ext) == 0) return false;
  if (ext != ".md") return true;
  std::error_code ec;   // a .md in a folder is more often a text file than a game
  const auto size = fs::file_size(file, ec);
  return !ec && size >= 32768;
}

std::string percent(const std::string &text, std::size_t most) {
  static const char hex[] = "0123456789ABCDEF";
  std::size_t end = std::min(text.size(), most);
  while (end < text.size() && end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) --end;   // never half a character
  std::string out;
  for (std::size_t i = 0; i < end; ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<char>(c);
    else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
  }
  return out;
}

} // namespace

std::string play_time_text(long long seconds) {
  if (seconds <= 0) return {};
  if (seconds < 60) return "under a minute";
  const long long minutes = seconds / 60;
  if (minutes < 60) return std::to_string(minutes) + " min";
  const long long rest = minutes % 60;
  return std::to_string(minutes / 60) + " h " + (rest < 10 ? "0" : "") + std::to_string(rest) + " min";
}

std::vector<std::string> expand_import_paths(const std::vector<std::string> &paths, bool *left_out, std::size_t limit) {
  if (left_out != nullptr) *left_out = false;
  std::vector<std::string> out;
  for (const std::string &path : paths) {
    const fs::path root(std::u8string(path.begin(), path.end()));
    std::error_code ec;
    if (!fs::is_directory(root, ec)) { out.push_back(path); continue; }
    std::vector<fs::path> found;
    std::set<fs::path> disc_folders;
    std::size_t looked_at = 0;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
    for (; !ec && it != end && looked_at < 20000; it.increment(ec), ++looked_at) {
      std::error_code entry_error;
      if (it.depth() >= 6 && it->is_directory(entry_error)) it.disable_recursion_pending();
      if (!it->is_regular_file(entry_error) || !is_game_file(it->path())) continue;
      if (lower(utf8_of(it->path().extension())) == ".cue") disc_folders.insert(it->path().parent_path());
      found.push_back(it->path());
    }
    std::sort(found.begin(), found.end());
    std::size_t taken = 0;
    for (const fs::path &file : found) {
      const std::string ext = lower(utf8_of(file.extension()));
      if ((ext == ".bin" || ext == ".iso") && disc_folders.count(file.parent_path()) != 0) continue;
      if (taken == limit) { if (left_out != nullptr) *left_out = true; break; }
      out.push_back(utf8_of(file));
      ++taken;
    }
  }
  return out;
}

std::string game_report_url(const GameReport &r) {
  std::string url = "https://github.com/marinocg/segarecomp/issues/new?template=game_report.yml";
  const auto add = [&url](const char *field, const std::string &value, std::size_t most) {
    if (!value.empty()) url += std::string("&") + field + "=" + percent(value, most);
  };
  add("title", "[Game report] " + r.title, 120);
  add("game", r.title, 100);
  add("console", r.console + (r.region.empty() ? std::string() : ", " + r.region), 80);
  add("identity", r.identity, 64);
  add("version", r.version, 40);
  add("system", r.system, 40);
  add("mode", r.mode, 60);
  add("mods", r.mods, 100);
  return url;
}

std::string bug_report_url(const GameReport &r, const std::string &problem) {
  std::string url = "https://github.com/marinocg/segarecomp/issues/new?template=bug_report.yml";
  const auto add = [&url](const char *field, const std::string &value, std::size_t most) {
    if (!value.empty()) url += std::string("&") + field + "=" + percent(value, most);
  };
  add("title", "Game stopped on missing code: " + r.title, 120);
  add("problem", problem, 600);
  add("version", r.version, 40);
  add("system", r.system, 40);
  add("game", r.title + ", " + r.console + (r.region.empty() ? std::string() : ", " + r.region) + (r.identity.empty() ? std::string() : " (SHA-256 " + r.identity + ")"), 200);
  add("mods", r.mode + (r.mods.empty() ? std::string() : ", " + r.mods), 160);
  return url;
}

const std::vector<WorkingGames> &working_games() {
  static const std::vector<WorkingGames> list = {
      {"Genesis / Mega Drive", "Sonic the Hedgehog", "completed"},
      {"Genesis / Mega Drive", "Sonic the Hedgehog 2, Sonic the Hedgehog 3, Streets of Rage, Streets of Rage 3", "fully playable"},
      {"Genesis / Mega Drive", "Shinobi III, Gunstar Heroes, Thunder Force IV (Japan), Aladdin, Flicky, Dynamite Headdy, Beyond Oasis", "reach gameplay"},
      {"Master System", "Sonic the Hedgehog, Sonic the Hedgehog 2, Wonder Boy III: The Dragon's Trap, Alex Kidd in Miracle World", "run well"},
      {"Sega CD (experimental)", "Sonic CD (USA), Earthworm Jim Special Edition", "completed"},
      {"Saturn (experimental)", "Magical Night Dreams: Cotton 2 (Japan), NiGHTS into Dreams... (USA, Brazil), Panzer Dragoon (Japan)", "reach gameplay"},
      {"32X (experimental)", "After Burner Complete, Knuckles' Chaotix, Pitfall: The Mayan Adventure (USA), Star Wars Arcade (USA)", "reach gameplay"},
      {"Dreamcast (experimental)", "Ikaruga (Japan), Namco Museum (USA)", "reach gameplay"},
  };
  return list;
}

bool run_log_saved_auto_state(const fs::path &run_log) {
  std::ifstream in(run_log, std::ios::binary);
  std::string line;
  std::size_t scanned = 0;
  bool saved = false;
  while (in && std::getline(in, line) && ++scanned < 200000)
    if (line.rfind("VIEWER_STATE {\"event\":\"save\",\"slot\":6,", 0) == 0) saved = line.find("\"status\":\"ok\"") != std::string::npos;
  return saved;
}

} // namespace launcher
