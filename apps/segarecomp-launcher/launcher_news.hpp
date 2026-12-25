#pragma once

// ADR 0404: what the launcher tells the player about by itself: a newer Segarecomp, and mods that are new for the games in the library. No UI here and nothing is
// ever downloaded or installed: the check reads one small public document, and what was already seen or dismissed is remembered in <library>/news.json.

#include "catalog_client.hpp"

#include <filesystem>
#include <set>
#include <string>
#include <string_view>

namespace launcher::news {

inline constexpr long long kCheckInterval = 24LL * 60 * 60;   // seconds between two automatic checks
inline constexpr const char *kLatestReleaseUrl = "https://api.github.com/repos/marinocg/segarecomp/releases/latest";
inline constexpr const char *kReleasesPage = "https://github.com/marinocg/segarecomp/releases";

struct State {
  long long version_checked = 0, mods_checked = 0;   // unix seconds of the last completed attempt (also a failed one: an offline computer is not asked every minute)
  std::string latest;                                // the newest release seen, "MAJOR.MINOR.PATCH" ("" = none yet)
  std::string dismissed;                             // the release whose notice the player closed
  bool mods_known = false;                           // `seen` is a real baseline: before the first catalog everything would look new
  std::set<std::string> seen;                        // package identities already shown to the player
};
[[nodiscard]] State load(const std::filesystem::path &file);   // damaged or missing: a fresh state
bool save(const State &state, const std::filesystem::path &file);

// Whether an automatic check is due. A clock set back (a time in the future) counts as due.
[[nodiscard]] bool due(long long last, long long now);

// The version of the release document of GitHub's API ("tag_name": "v1.2.3"), or "" when it is not a plain published release.
[[nodiscard]] std::string release_version_of(std::string_view document);
// The newest release's version, or "" when it could not be learned.
[[nodiscard]] std::string fetch_latest(const std::filesystem::path &work_dir, const remote::Transport &transport, remote::Progress &progress);

// Whether `state` holds a release newer than `running` that the player has not dismissed. A build whose version does not parse is never told to update.
[[nodiscard]] bool version_notice(const State &state, std::string_view running);
[[nodiscard]] bool newer_known(const State &state, std::string_view running);   // the same without the dismissal (Settings)
[[nodiscard]] std::string release_page(const std::string &version);             // built here from the validated version, never taken from the document

}  // namespace launcher::news
