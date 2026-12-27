#include "recomp_maps.hpp"

#include "json_lite.hpp"
#include "segarecomp/cartridge_map.hpp"
#include "segarecomp/disc.hpp"
#include "segarecomp/disc_map.hpp"
#include "segarecomp/recomp_map.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <mutex>
#include <vector>

namespace launcher::maps {
namespace {

namespace fs = std::filesystem;

Checked check_cartridge(std::string_view text) {
  const auto parsed = segarecomp::cartridge_map::parse(text);
  if (!parsed.map) return {{}, {}, parsed.error, {}, 0};
  return {parsed.map->cartridge, parsed.map->evidence, {}, {}, parsed.map->roots.size()};
}

Checked check_disc(std::string_view text) {   // ADR 0384: a Saturn disc, by the digest of its data track
  const auto parsed = segarecomp::recomp_map::parse(text);
  if (!parsed.map) return {{}, {}, parsed.error, {}, 0};
  using segarecomp::recomp_map::Evidence;
  const Evidence e = parsed.map->evidence;
  std::size_t roots = 0;
  for (const auto &stage : parsed.map->stages) roots += stage.roots.size();
  for (const auto &code : parsed.map->code) roots += code.roots.size();
  for (const auto &program : parsed.map->sound) roots += program.roots.size();
  return {parsed.map->disc, e == Evidence::static_proven ? "static-proven" : e == Evidence::runtime_observed ? "runtime-observed" : e == Evidence::decompiler_proposed ? "decompiler-proposed" : "mixed",
          {}, parsed.map->firmware, roots};
}

Checked check_scd_disc(std::string_view text) {   // ADR 0407: a Sega CD disc, by the digest of its data track; the map names ranges of the disc's files
  const auto parsed = segarecomp::disc_map::parse(text);
  if (!parsed.map) return {{}, {}, parsed.error, {}, 0};
  std::size_t ranges = 0;
  for (const auto &file : parsed.map->files) ranges += file.ranges.size();
  return {parsed.map->disc, parsed.map->evidence, {}, {}, ranges};
}

constexpr std::array<Platform, 3> kPlatforms{{{"genesis", "cartridge_sha256", check_cartridge, false}, {"saturn", "disc_sha256", check_disc, true}, {"sega-cd", "disc_sha256", check_scd_disc, false}}};

bool hex64(const std::string &s) { return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos; }

std::string sha_of(const std::string &bytes) { return segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()}); }

bool read(const fs::path &path, std::uint64_t max, std::string &out) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) return false;
  const auto size = fs::file_size(path, ec);
  if (ec || size > max) return false;
  std::ifstream in(path, std::ios::binary);
  out.resize(static_cast<std::size_t>(size));
  in.read(out.data(), static_cast<std::streamsize>(out.size()));
  return static_cast<bool>(in) || (size == 0 && !in.bad());
}

bool write(const fs::path &path, const std::string &bytes) {   // whole or not at all
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  const fs::path partial = fs::path(path).concat(".partial");
  {
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) { fs::remove(partial, ec); return false; }
  }
  fs::rename(partial, path, ec);
  if (ec) { std::error_code ignored; fs::remove(partial, ignored); }
  return !ec;
}

fs::path folder(const fs::path &library, const std::string &platform_id) { return library / "maps" / platform_id; }

using Records = std::map<std::string, Installed>;   // by identity

Records load(const fs::path &dir) {
  Records records;
  std::string text;
  if (!read(dir / "index.json", kMaxIndexBytes, text)) return records;
  const auto doc = json::parse(text, nullptr, json::Duplicates::reject, kMaxIndexBytes);
  const json::Value *rows = doc && doc->is_object() && doc->num("schema") == 1 ? doc->get("maps") : nullptr;
  if (rows == nullptr || !rows->is_array()) return records;
  for (const json::Value &row : rows->items) {
    if (!row.is_object()) continue;
    Installed r;
    r.identity = row.str("identity");
    r.map_sha256 = row.str("map_sha256");
    r.evidence = row.str("evidence");
    r.origin = row.str("origin");
    r.firmware = row.str("firmware");
    r.roots = static_cast<std::uint64_t>(std::max(0LL, row.num("roots")));
    r.enabled = row.flag("enabled", true);
    if (!hex64(r.identity)) continue;
    std::string stored;   // a damaged copy counts as not installed, so the next lookup replaces it
    if (hex64(r.map_sha256) && read(dir / (r.map_sha256 + ".json"), kMaxMapBytes, stored) && sha_of(stored) == r.map_sha256) r.path = dir / (r.map_sha256 + ".json");
    else r.map_sha256.clear();
    records[r.identity] = std::move(r);
  }
  return records;
}

struct Cache {
  fs::file_time_type time{};
  std::uintmax_t size = 0;
  Records records;
  bool valid = false;
};
std::mutex &store_mutex() { static std::mutex m; return m; }
std::map<std::string, Cache> &caches() { static std::map<std::string, Cache> c; return c; }

// Callers hold store_mutex().
Records &records_of(const fs::path &dir) {
  Cache &cache = caches()[dir.string()];
  std::error_code ec;
  const auto time = fs::last_write_time(dir / "index.json", ec);
  const auto size = ec ? 0U : fs::file_size(dir / "index.json", ec);
  if (!cache.valid || cache.time != time || cache.size != size) {
    cache.records = load(dir);
    cache.time = time;
    cache.size = size;
    cache.valid = true;
  }
  return cache.records;
}

bool save(const fs::path &dir, const Records &records) {
  json::Value doc = json::Value::make_object(), rows = json::Value::make_array();
  doc.set("schema", json::Value::make_int(1));
  for (const auto &[identity, r] : records) {
    json::Value row = json::Value::make_object();
    row.set("identity", json::Value::make_string(identity));
    if (!r.map_sha256.empty()) {
      row.set("map_sha256", json::Value::make_string(r.map_sha256));
      row.set("evidence", json::Value::make_string(r.evidence));
      row.set("origin", json::Value::make_string(r.origin));
      if (!r.firmware.empty()) row.set("firmware", json::Value::make_string(r.firmware));
      row.set("roots", json::Value::make_int(static_cast<long long>(r.roots)));
    }
    row.set("enabled", json::Value::make_bool(r.enabled));
    rows.push(std::move(row));
  }
  doc.set("maps", std::move(rows));
  const bool ok = write(dir / "index.json", json::dump(doc));
  caches()[dir.string()].valid = false;
  return ok;
}

Lookup from_catalog(const Platform &p, const fs::path &library, const std::string &identity, const std::string &installed, const remote::Transport &transport, remote::Progress &progress) {
  const fs::path dir = folder(library, p.id), partial = dir / "download.partial";
  std::error_code ec;
  fs::create_directories(dir, ec);
  std::string text;
  const auto fetch = [&](const std::string &url, std::uint64_t max) {
    const bool ok = transport(url, partial, max, progress) == remote::Fetch::ok && read(partial, max, text);
    std::error_code ignored;
    fs::remove(partial, ignored);
    return ok;
  };
  if (!fetch(catalog_url(p) + "index.json", kMaxIndexBytes)) return {Found::offline, "The list of official maps could not be downloaded."};
  const auto doc = json::parse(text, nullptr, json::Duplicates::reject, kMaxIndexBytes);
  const json::Value *rows = doc && doc->is_object() && doc->num("format") == 1 && doc->str("platform") == p.id ? doc->get("maps") : nullptr;
  if (rows == nullptr || !rows->is_array()) return {Found::refused, "The list of official maps is not valid."};
  std::string sha;
  for (const json::Value &row : rows->items)
    if (row.is_object() && row.str(p.identity_field) == identity) sha = row.str("map_sha256");
  if (sha.empty()) return {Found::none, {}};
  if (!hex64(sha)) return {Found::refused, "The list of official maps is not valid."};
  if (sha == installed) return {Found::installed, {}};
  if (!fetch(catalog_url(p) + sha + ".json", kMaxMapBytes)) return {Found::offline, "The map of this game could not be downloaded."};
  if (sha_of(text) != sha) return {Found::refused, "The downloaded map does not match the official SHA-256; it was discarded."};
  const fs::path file = dir / (sha + ".download");
  if (!write(file, text)) return {Found::refused, "The map could not be stored."};
  const std::string problem = install(library, p.id, identity, file, "catalog");
  fs::remove(file, ec);
  return problem.empty() ? Lookup{Found::catalog, {}} : Lookup{Found::refused, problem};
}

}  // namespace

const Platform *platform(std::string_view id) {
  const auto it = std::find_if(kPlatforms.begin(), kPlatforms.end(), [&](const Platform &p) { return id == p.id; });
  return it == kPlatforms.end() ? nullptr : &*it;
}

std::string catalog_url(const Platform &p) { return std::string("https://marinocg.github.io/segarecomp-patches/maps/") + p.id + "/"; }

Installed find(const fs::path &library, const std::string &platform_id, const std::string &identity) {
  const std::lock_guard<std::mutex> lock(store_mutex());
  const fs::path dir = folder(library, platform_id);
  const Records &records = records_of(dir);
  const auto it = records.find(identity);
  Installed out;
  if (it != records.end()) out = it->second;
  out.identity = identity;
  std::error_code ec;
  if (!out.path.empty() && !fs::is_regular_file(out.path, ec)) { out.path.clear(); out.map_sha256.clear(); }   // removed behind our back: looked for again
  return out;
}

bool set_enabled(const fs::path &library, const std::string &platform_id, const std::string &identity, bool enabled) {
  if (platform(platform_id) == nullptr || !hex64(identity)) return false;
  const std::lock_guard<std::mutex> lock(store_mutex());
  const fs::path dir = folder(library, platform_id);
  Records records = records_of(dir);
  records[identity].enabled = enabled;
  return save(dir, records);
}

bool remove(const fs::path &library, const std::string &platform_id, const std::string &identity) {
  const std::lock_guard<std::mutex> lock(store_mutex());
  const fs::path dir = folder(library, platform_id);
  Records records = records_of(dir);
  const auto it = records.find(identity);
  if (it == records.end() || it->second.map_sha256.empty()) return false;
  const fs::path file = it->second.path;
  const bool enabled = it->second.enabled;
  it->second = {};
  it->second.enabled = enabled;
  if (!save(dir, records)) return false;
  std::error_code ec;
  fs::remove(file, ec);
  return true;
}

std::string install(const fs::path &library, const std::string &platform_id, const std::string &identity, const fs::path &file, const char *origin) {
  const Platform *p = platform(platform_id);
  if (p == nullptr) return "This console has no recompilation maps.";
  std::string text;
  if (!read(file, kMaxMapBytes, text)) return "The map file cannot be read.";
  const Checked checked = p->check(text);
  if (!checked.error.empty()) return "The map is not valid: " + checked.error + ".";
  if (checked.identity != identity) return "The map is for another game image.";
  const std::string sha = sha_of(text);
  const std::lock_guard<std::mutex> lock(store_mutex());
  const fs::path dir = folder(library, platform_id);
  if (!write(dir / (sha + ".json"), text)) return "The map could not be stored.";
  Records records = records_of(dir);
  Installed &r = records[identity];
  const fs::path old = r.map_sha256 != sha ? r.path : fs::path();
  r.identity = identity;
  r.map_sha256 = sha;
  r.evidence = checked.evidence;
  r.origin = origin;
  r.firmware = checked.firmware;
  r.roots = checked.roots;
  r.path = dir / (sha + ".json");
  if (!save(dir, records)) return "The map could not be stored.";
  std::error_code ec;
  if (!old.empty()) fs::remove(old, ec);
  return {};
}

const char *found_code(Found found) {
  switch (found) {
    case Found::installed: return "installed";
    case Found::beside: return "beside";
    case Found::catalog: return "catalog";
    case Found::offline: return "offline";
    case Found::refused: return "refused";
    default: return "none";
  }
}

Lookup ensure(const fs::path &library, const std::string &platform_id, const std::string &identity, const fs::path &game_file, const remote::Transport &transport,
              remote::Progress &progress, bool again) {
  const Platform *p = platform(platform_id);
  if (p == nullptr || !hex64(identity)) return {Found::none, {}};
  const std::string installed = find(library, platform_id, identity).map_sha256;
  if (!installed.empty() && !again) return {Found::installed, {}};
  // Beside the game: any `*.map.json` there, at most 64 of them; one for another game is simply not ours.
  std::error_code ec;
  std::vector<fs::path> beside;
  int seen = 0;
  for (fs::directory_iterator it(game_file.parent_path(), ec), end; !ec && it != end && seen < kMaxBesideFiles; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (name.size() < 10 || name.compare(name.size() - 9, 9, ".map.json") != 0) continue;
    ++seen;
    beside.push_back(it->path());
  }
  std::sort(beside.begin(), beside.end());
  for (const fs::path &file : beside)
    if (install(library, platform_id, identity, file, "file").empty()) return {find(library, platform_id, identity).map_sha256 == installed ? Found::installed : Found::beside, {}};
  Lookup online{installed.empty() ? Found::none : Found::installed, {}};
  if (transport) online = from_catalog(*p, library, identity, installed, transport, progress);
  if (online.found == Found::none && !installed.empty()) online.found = Found::installed;
  return online;
}

std::string disc_identity(const fs::path &cue) {
  const segarecomp::DiscLoadResult loaded = segarecomp::load_cue_disc(cue);
  return loaded.disc ? segarecomp::disc_map::data_track_digest(*loaded.disc) : std::string();
}

fs::path for_disc(const fs::path &library, const fs::path &cue, const remote::Transport &transport) {
  const std::string identity = disc_identity(cue);
  if (identity.empty()) return {};
  remote::Progress progress;
  (void)ensure(library, "sega-cd", identity, cue, transport, progress);
  const Installed r = find(library, "sega-cd", identity);
  return r.enabled ? r.path : fs::path();
}

bool applicable(const RomView &rom) { return platform(rom.platform_id) != nullptr && !rom.sha256.empty() && !rom.patched(); }

void attach(RomView &rom, const fs::path &library) {
  rom.recomp_map.clear();
  rom.recomp_map_sha256.clear();
  if (!applicable(rom)) return;
  const Installed r = find(library, rom.platform_id, rom.sha256);
  if (!r.enabled || r.path.empty()) return;
  rom.recomp_map = r.path;
  rom.recomp_map_sha256 = r.map_sha256;
}

}  // namespace launcher::maps
