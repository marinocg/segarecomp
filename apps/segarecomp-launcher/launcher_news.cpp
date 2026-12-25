#include "launcher_news.hpp"

#include "json_lite.hpp"
#include "private_file.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace launcher::news {

namespace {

constexpr std::size_t kMaxDocument = 1U << 20U, kMaxSeen = 4096;

// MAJOR.MINOR.PATCH, digits only.
bool plain_version(const std::string &s) {
  int parts = 1;
  std::size_t digits = 0;
  for (const char c : s) {
    if (c == '.') { if (digits == 0) return false; ++parts; digits = 0; }
    else if (c >= '0' && c <= '9') { if (++digits > 9) return false; }
    else return false;
  }
  return parts == 3 && digits != 0;
}

bool identity(const std::string &s) {
  return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string read_text(const fs::path &file) {
  std::error_code ec;
  const std::uintmax_t size = fs::file_size(file, ec);
  if (ec || size > kMaxDocument) return {};
  std::ifstream in(file, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return in ? text.str() : std::string();
}

}  // namespace

State load(const fs::path &file) {
  State s;
  const auto root = json::parse(read_text(file));
  if (!root || !root->is_object()) return s;
  s.version_checked = root->num("version_checked", 0);
  s.mods_checked = root->num("mods_checked", 0);
  if (const std::string v = root->str("latest"); plain_version(v)) s.latest = v;
  if (const std::string v = root->str("dismissed"); plain_version(v)) s.dismissed = v;
  s.mods_known = root->flag("mods_known", false);
  if (const json::Value *seen = root->get("seen"); seen != nullptr && seen->is_array())
    for (const auto &item : seen->items)
      if (item.kind == json::Value::Kind::string && identity(item.string) && s.seen.size() < kMaxSeen) s.seen.insert(item.string);
  return s;
}

bool save(const State &s, const fs::path &file) {
  json::Value root = json::Value::make_object();
  root.set("schema", json::Value::make_int(1));
  root.set("version_checked", json::Value::make_int(s.version_checked));
  root.set("mods_checked", json::Value::make_int(s.mods_checked));
  root.set("latest", json::Value::make_string(s.latest));
  root.set("dismissed", json::Value::make_string(s.dismissed));
  root.set("mods_known", json::Value::make_bool(s.mods_known));
  json::Value seen = json::Value::make_array();
  for (const auto &id : s.seen) seen.push(json::Value::make_string(id));
  root.set("seen", std::move(seen));
  const std::string text = json::dump(root);
  const fs::path tmp = fs::path(file).concat(".tmp");
  std::error_code ec;
  if (write_private_file(tmp, text.data(), text.size())) fs::rename(tmp, file, ec);
  else ec = std::make_error_code(std::errc::io_error);
  const bool ok = !ec;
  if (!ok) fs::remove(tmp, ec);
  return ok;
}

bool due(long long last, long long now) { return last > now || now - last >= kCheckInterval; }

std::string release_version_of(std::string_view document) {
  if (document.size() > kMaxDocument) return {};
  const auto root = json::parse(std::string(document));
  if (!root || !root->is_object() || root->flag("draft", false) || root->flag("prerelease", false)) return {};
  const std::string tag = root->str("tag_name");
  if (tag.empty() || tag[0] != 'v' || !plain_version(tag.substr(1))) return {};
  return tag.substr(1);
}

std::string fetch_latest(const fs::path &work_dir, const remote::Transport &transport, remote::Progress &progress) {
  std::error_code ec;
  fs::create_directories(work_dir, ec);
  const fs::path file = work_dir / "latest-release.json";
  const bool ok = transport(kLatestReleaseUrl, file, kMaxDocument, progress) == remote::Fetch::ok;
  const std::string version = ok ? release_version_of(read_text(file)) : std::string();
  fs::remove(file, ec);
  return version;
}

bool newer_known(const State &state, std::string_view running) {
  // A running version that does not parse meets no requirement either: only a comparable one is ever called outdated.
  return !state.latest.empty() && remote::product_meets("0.0.0", running) && !remote::product_meets(state.latest, running);
}

bool version_notice(const State &state, std::string_view running) { return newer_known(state, running) && state.dismissed != state.latest; }

std::string release_page(const std::string &version) { return version.empty() ? std::string(kReleasesPage) : std::string(kReleasesPage) + "/tag/v" + version; }

}  // namespace launcher::news
