// Resume, play time, the game report, the list of games that have been run and adding a folder. See launcher_extras.hpp for the window-free parts.

#include "app.hpp"
#include "app_helpers.hpp"

namespace launcher {

namespace fs = std::filesystem;
using uih::u8s;

bool App::can_resume(const LibraryEntry &entry, const StatusInfo &info) const {
  if (entry.resume_key.empty() || game_ || !can_play(info)) return false;
  if (entry.resume_key == stop_moment_key(entry)) return true;   // kept when the game stopped on missing code: any build of this version may continue it
  if (entry.platform_id == "sega-cd") return entry.resume_key == "scd-" + entry.sha256.substr(0, 16) + "/" + entry.selected_variant;
  return entry.resume_key == u8s(info.status == GameStatus::ready ? info.entry.filename() : info.older.dir.filename());
}

void App::resume(const std::string &id) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || !can_resume(*entry, status_of(id))) return;
  trace("play=resume title=" + entry->title());
  if (entry->platform_id != "sega-cd") { restarted_this_play_ = false; notices_.erase(id); show_log_ = false; resume_id_ = id; launch(id, false); return; }
  resume_id_ = id;
  scd_play(id, 0);
}

void App::end_session(LibraryEntry &entry, const fs::path &run_log) {
  if (session_started_ != 0) entry.play_seconds += static_cast<long long>((SDL_GetTicks() - session_started_) / 1000U);
  // Whatever ran last decides: a session that left no automatic state (a crash, a replay) leaves nothing to resume, so an older moment can never come back over newer game saves.
  const std::string key = entry.platform_id == "sega-cd" ? ran_key_ + "/" + game_scd_variant_ : ran_key_;
  entry.resume_key = session_started_ != 0 && run_log_saved_auto_state(run_log) ? key : std::string();
  session_started_ = 0;
}

std::string App::stop_moment_key(const LibraryEntry &entry) { return "moment/" + entry.selected_variant; }

GameReport App::report_facts(const LibraryEntry &entry) const {
  GameReport report;
  report.title = entry.title();
  report.console = entry.platform_id == "genesis" ? "Genesis / Mega Drive" : entry.platform_id == "master-system" ? "Master System" : entry.platform_id == "sega-cd" ? "Sega CD" : entry.platform_id == "32x" ? "32X" : entry.platform_id == "dreamcast" ? "Dreamcast" : "Saturn";
  if (entry.platform_id == "genesis") report.region = entry.region;
  report.identity = entry.platform_id == "sega-cd" ? std::string() : entry.sha256;   // a Sega CD identity names the player's BIOS too
  report.version = std::string("v") + SEGARECOMP_LAUNCHER_VERSION;
  report.system = std::string(SDL_GetPlatform());
  report.mode = selected_mode_label(entry);
  if (const InstalledPatch *mod = entry.selected_patch()) report.mods = mod->name + " " + mod->version;
  return report;
}

void App::report_game(const LibraryEntry &entry, const StatusInfo &info) {
  (void)info;
  open_report(game_report_url(report_facts(entry)));
}

void App::open_report(const std::string &url) {
  trace("report=opened");
  if (!script_.empty()) { trace("report_url=" + url); return; }   // a scripted window never opens a browser
  if (!SDL_OpenURL(url.c_str())) { SDL_SetClipboardText(url.c_str()); toast("The browser could not be opened. The link is on your clipboard.", true); }
}

void App::show_working_games() {
  std::vector<std::string> lines = {"Games the project has run. Your copy, region or computer may behave differently."};
  std::string console;
  for (const WorkingGames &g : working_games()) {
    if (g.console != console) lines.push_back(console = g.console);
    lines.push_back("  " + g.how + ": " + g.games);
  }
  lines.push_back("Many more Genesis games reach gameplay. Some mods and maps exist for others: see Mods.");
  show_message("Games that work", lines);
}

void App::browse_folder() {
  SDL_ShowOpenFolderDialog(dialog_trampoline, new DialogCtx{this, "import_folder", ""}, window_, nullptr, false);
}

} // namespace launcher
