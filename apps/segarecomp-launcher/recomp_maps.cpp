#include "recomp_maps.hpp"

#include "json_lite.hpp"
#include "library_catalog.hpp"
#include "segarecomp/cartridge_map.hpp"
#include "segarecomp/dreamcast_map.hpp"
#include "segarecomp/s32x_map.hpp"
#include "segarecomp/disc.hpp"
#include "segarecomp/disc_map.hpp"
#include "segarecomp/recomp_map.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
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
          {}, parsed.map->firmware, roots, parsed.map->discs};
}

Checked check_scd_disc(std::string_view text) {   // ADR 0407: a Sega CD disc, by the digest of its data track; the map names ranges of the disc's files
  const auto parsed = segarecomp::disc_map::parse(text);
  if (!parsed.map) return {{}, {}, parsed.error, {}, 0};
  std::size_t ranges = 0;
  for (const auto &file : parsed.map->files) ranges += file.ranges.size();
  return {parsed.map->disc, parsed.map->evidence, {}, {}, ranges};
}

Checked check_32x(std::string_view text) {   // ADR 0421: a 32X cartridge; roots are the 68000's, and the SH-2 blocks count as one each
  const auto parsed = segarecomp::s32x_map::parse(text);
  if (!parsed.map) return {{}, {}, parsed.error, {}, 0};
  std::size_t roots = parsed.map->sub.size();
  for (const auto &space : parsed.map->main) roots += space.roots.size();
  return {parsed.map->cartridge, parsed.map->evidence, {}, {}, roots};
}

Checked check_dreamcast(std::string_view text) {   // ADR 0431: a Dreamcast disc, by the digest of its boot header and boot program
  const auto parsed = segarecomp::dreamcast_map::parse(text);
  if (!parsed.map) return {{}, {}, parsed.error, {}, 0};
  return {parsed.map->disc, parsed.map->evidence, {}, {}, 1 + parsed.map->roots.size() + parsed.map->copies.size()};
}

constexpr std::array<Platform, 5> kPlatforms{{{"genesis", "cartridge_sha256", check_cartridge, false}, {"saturn", "disc_sha256", check_disc, true}, {"sega-cd", "disc_sha256", check_scd_disc, false},
                                              {"32x", "cartridge_sha256", check_32x, true}, {"dreamcast", "disc_sha256", check_dreamcast, true}}};

fs::path from_u8(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }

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
    for (std::string rest = row.str("discs"); hex64(rest.substr(0, 64)); rest = rest.size() > 65 ? rest.substr(65) : std::string()) r.discs.push_back(rest.substr(0, 64));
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
      if (!r.discs.empty()) {
        std::string all;
        for (const auto &one : r.discs) all += (all.empty() ? "" : ",") + one;
        row.set("discs", json::Value::make_string(all));
      }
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

// The official list of one console, as last read.
struct Official {
  std::map<std::string, std::string> maps;    // game image -> digest of its map
  std::set<std::string> refused;              // digests this release could not use: not offered again
  std::map<std::string, std::string> discs;   // Sega CD: library identity -> data-track digest
};

Official load_official(const fs::path &dir) {
  Official out;
  std::string text;
  if (!read(dir / "official.json", kMaxIndexBytes, text)) return out;
  const auto doc = json::parse(text, nullptr, json::Duplicates::reject, kMaxIndexBytes);
  if (!doc || !doc->is_object() || doc->num("schema") != 1) return out;
  const auto pairs = [&](const char *name, const char *key, const char *value, std::map<std::string, std::string> &into) {
    const json::Value *rows = doc->get(name);
    if (rows == nullptr || !rows->is_array()) return;
    for (const json::Value &row : rows->items)
      if (row.is_object() && hex64(row.str(key)) && hex64(row.str(value))) into[row.str(key)] = row.str(value);
  };
  pairs("maps", "identity", "map_sha256", out.maps);
  pairs("discs", "game", "identity", out.discs);
  if (const json::Value *rows = doc->get("refused"); rows != nullptr && rows->is_array())
    for (const json::Value &row : rows->items)
      if (row.kind == json::Value::Kind::string && hex64(row.string)) out.refused.insert(row.string);
  return out;
}

bool save_official(const fs::path &dir, const Official &official) {
  json::Value doc = json::Value::make_object(), refused = json::Value::make_array();
  doc.set("schema", json::Value::make_int(1));
  const auto pairs = [&](const char *name, const char *key, const char *value, const std::map<std::string, std::string> &from) {
    json::Value rows = json::Value::make_array();
    for (const auto &[k, v] : from) {
      json::Value row = json::Value::make_object();
      row.set(key, json::Value::make_string(k));
      row.set(value, json::Value::make_string(v));
      rows.push(std::move(row));
    }
    doc.set(name, std::move(rows));
  };
  pairs("maps", "identity", "map_sha256", official.maps);
  pairs("discs", "game", "identity", official.discs);
  for (const std::string &sha : official.refused) refused.push(json::Value::make_string(sha));
  doc.set("refused", std::move(refused));
  return write(dir / "official.json", json::dump(doc));
}

template <typename Change> void change_official(const fs::path &dir, Change change) {
  const std::lock_guard<std::mutex> lock(store_mutex());
  Official official = load_official(dir);
  change(official);
  (void)save_official(dir, official);
}

bool fetch(const std::string &url, const fs::path &partial, std::uint64_t max, const remote::Transport &transport, remote::Progress &progress, std::string &text) {
  const bool ok = transport(url, partial, max, progress) == remote::Fetch::ok && read(partial, max, text);
  std::error_code ignored;
  fs::remove(partial, ignored);
  return ok;
}

// Reads the official list and keeps it. `partial` belongs to the caller: a build and the daily look may run at the same time.
Lookup read_list(const Platform &p, const fs::path &dir, const fs::path &partial, const remote::Transport &transport, remote::Progress &progress, std::map<std::string, std::string> &maps) {
  std::error_code ec;
  fs::create_directories(dir, ec);
  std::string text;
  if (!fetch(catalog_url(p) + "index.json", partial, kMaxIndexBytes, transport, progress, text)) return {Found::offline, "The list of official maps could not be downloaded."};
  const auto doc = json::parse(text, nullptr, json::Duplicates::reject, kMaxIndexBytes);
  const json::Value *rows = doc && doc->is_object() && doc->num("format") == 1 && doc->str("platform") == p.id ? doc->get("maps") : nullptr;
  if (rows == nullptr || !rows->is_array()) return {Found::refused, "The list of official maps is not valid."};
  for (const json::Value &row : rows->items)
    if (row.is_object() && hex64(row.str(p.identity_field))) maps[row.str(p.identity_field)] = row.str("map_sha256");
  change_official(dir, [&](Official &official) {
    official.maps.clear();
    for (const auto &[identity, sha] : maps)
      if (hex64(sha)) official.maps[identity] = sha;
  });
  return {};
}

Lookup from_catalog(const Platform &p, const fs::path &library, const std::string &identity, const std::string &installed, const remote::Transport &transport, remote::Progress &progress) {
  const fs::path dir = folder(library, p.id), partial = dir / "download.partial";
  std::map<std::string, std::string> maps;
  if (Lookup problem = read_list(p, dir, partial, transport, progress, maps); !problem.note.empty()) return problem;
  const auto row = maps.find(identity);
  if (row == maps.end() || row->second.empty()) return {Found::none, {}};
  const std::string sha = row->second;
  if (!hex64(sha)) return {Found::refused, "The list of official maps is not valid."};
  if (sha == installed) return {Found::installed, {}};
  std::string text;
  if (!fetch(catalog_url(p) + sha + ".json", partial, kMaxMapBytes, transport, progress, text)) return {Found::offline, "The map of this game could not be downloaded."};
  if (sha_of(text) != sha) return {Found::refused, "The downloaded map does not match the official SHA-256; it was discarded."};
  const fs::path file = dir / (sha + ".download");
  if (!write(file, text)) return {Found::refused, "The map could not be stored."};
  const std::string problem = install(library, p.id, identity, file, "catalog");
  std::error_code ec;
  fs::remove(file, ec);
  if (!problem.empty()) change_official(dir, [&](Official &official) { official.refused.insert(sha); });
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
  r.discs = checked.discs;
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

bool replaceable(const Installed &installed) { return installed.path.empty() || installed.origin != "file"; }

std::optional<Watched> watch(const LibraryEntry &entry) {
  if (platform(entry.platform_id) == nullptr || entry.archived) return std::nullopt;
  if (entry.platform_id == "sega-cd") {
    const bool installed = !entry.sega_cd.program.sha256.empty() || std::any_of(entry.patches.begin(), entry.patches.end(), [](const InstalledPatch &p) { return !p.sega_cd.program.sha256.empty(); });
    if (!installed || std::string_view(scd::selected_build_mode(entry.sega_cd)) == "compatibility") return std::nullopt;
    return Watched{entry.platform_id, entry.sha256, from_u8(entry.sega_cd.cue_path)};
  }
  const RomView view = view_from_entry(entry);
  if (entry.builds.empty() || !applicable(view) || (!platform(entry.platform_id)->required && !view.optimized())) return std::nullopt;
  return Watched{entry.platform_id, entry.sha256, {}};
}

std::string official_update(const fs::path &library, const Watched &game) {
  Official official;
  {
    const std::lock_guard<std::mutex> lock(store_mutex());
    official = load_official(folder(library, game.platform_id));
  }
  std::string identity = game.game;
  if (game.platform_id == "sega-cd") {
    const auto disc = official.discs.find(game.game);
    if (disc == official.discs.end()) return {};
    identity = disc->second;
  }
  const auto row = official.maps.find(identity);
  if (row == official.maps.end() || official.refused.count(row->second) != 0) return {};
  const Installed now = find(library, game.platform_id, identity);
  return now.enabled && replaceable(now) && now.map_sha256 != row->second ? row->second : std::string();
}

std::vector<std::string> refresh_official(const fs::path &library, const std::vector<Watched> &games, const remote::Transport &transport, remote::Progress &progress) {
  std::vector<std::string> fresh;
  for (const Platform &p : kPlatforms) {
    std::map<std::string, std::string> before, maps;   // before: game -> the update already known
    for (const Watched &game : games)
      if (game.platform_id == p.id) before[game.game] = official_update(library, game);
    if (before.empty() || progress.cancel.load()) continue;
    const fs::path dir = folder(library, p.id);
    if (!read_list(p, dir, dir / "list.partial", transport, progress, maps).note.empty()) continue;
    for (const Watched &game : games) {
      if (game.platform_id != p.id || progress.cancel.load()) continue;
      if (!game.cue.empty()) {
        bool known = false;
        {
          const std::lock_guard<std::mutex> lock(store_mutex());
          known = load_official(dir).discs.count(game.game) != 0;
        }
        if (!known)
          if (const std::string disc = disc_identity(game.cue); !disc.empty()) change_official(dir, [&](Official &official) { official.discs[game.game] = disc; });
      }
      if (const std::string now = official_update(library, game); !now.empty() && now != before[game.game]) fresh.push_back(game.game);
    }
  }
  return fresh;
}

std::string disc_identity(const fs::path &cue) {
  const segarecomp::DiscLoadResult loaded = segarecomp::load_cue_disc(cue);
  return loaded.disc ? segarecomp::disc_map::data_track_digest(*loaded.disc) : std::string();
}

fs::path for_disc(const fs::path &library, const fs::path &cue, const remote::Transport &transport) {
  const std::string identity = disc_identity(cue);
  if (identity.empty()) return {};
  remote::Progress progress;
  (void)ensure(library, "sega-cd", identity, cue, transport, progress, replaceable(find(library, "sega-cd", identity)));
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
