#pragma once

// Small window-free pieces of the launcher: play time, adding a folder of games, the "how does this game run" report link, the list of games that have been run,
// and reading from a finished run whether the game left an automatic state to resume. Unit-tested by launcher_extras_test.cpp.

#include <filesystem>
#include <string>
#include <vector>

namespace launcher {

// "under a minute", "12 min", "3 h 05 min"; "" for nothing.
[[nodiscard]] std::string play_time_text(long long seconds);

// Replaces every folder in `paths` by the games found inside it (up to six levels down, sorted, linked folders not followed); files are kept as they are.
// In a folder that holds a .cue, its .bin / .iso files are that disc's tracks and are left out. `*left_out` (optional) is set when there were more than `limit`.
inline constexpr std::size_t kFolderImportLimit = 400;
[[nodiscard]] std::vector<std::string> expand_import_paths(const std::vector<std::string> &paths, bool *left_out = nullptr, std::size_t limit = kFolderImportLimit);

struct GameReport {
  std::string title, console, region, identity, version, system, mode, mods;
};
// The GitHub form (.github/ISSUE_TEMPLATE/game_report.yml) with the facts filled in. Nothing is sent: the browser shows the form and the player submits it.
[[nodiscard]] std::string game_report_url(const GameReport &report);
// The bug form (.github/ISSUE_TEMPLATE/bug_report.yml) for a game that stopped, `problem` in its "What happened" box. Nothing is sent either.
[[nodiscard]] std::string bug_report_url(const GameReport &report, const std::string &problem);

// Games the project has run, from the table in README.md, as lines of text.
struct WorkingGames { std::string console, games, how; };
[[nodiscard]] const std::vector<WorkingGames> &working_games();

// Whether the run log says the automatic state was written when the player quit.
[[nodiscard]] bool run_log_saved_auto_state(const std::filesystem::path &run_log);

} // namespace launcher
