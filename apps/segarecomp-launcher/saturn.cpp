#include "saturn.hpp"

#include "json_lite.hpp"
#include "segarecomp/recomp_map.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace launcher::saturn {
namespace {

std::string utf8(const fs::path &path) {
  const auto text = path.u8string();
  return {text.begin(), text.end()};
}
fs::path from_utf8(const std::string &text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string read_file(const fs::path &path, std::uint64_t limit) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  if (ec || size > limit) return {};
  std::ifstream in(path, std::ios::binary);
  std::string text(static_cast<std::size_t>(size), '\0');
  if (!in.read(text.data(), static_cast<std::streamsize>(size))) return {};
  return text;
}

std::string sha_of(const std::string &text) { return segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()}); }

// Writes beside the target and renames, so a crash never leaves half a file.
bool write_file(const fs::path &path, const std::string &text) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  const fs::path partial = fs::path(path).concat(".partial");
  {
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out.flush()) return false;
  }
  fs::rename(partial, path, ec);
  if (ec) fs::remove(partial, ec);
  return !ec;
}

bool ends_with(const std::string &text, const std::string &tail) { return text.size() >= tail.size() && text.compare(text.size() - tail.size(), tail.size(), tail) == 0; }

}  // namespace

Store::Store(fs::path library) : folder_(std::move(library) / "saturn") {
  const auto root = json::parse(read_file(folder_ / "index.json", kMaxIndexBytes));
  if (!root || !root->is_object()) return;
  if (const auto *maps = root->get("maps"); maps != nullptr && maps->is_array())
    for (const auto &m : maps->items) {
      Map map{m.str("disc"), m.str("firmware"), m.str("sha256"), {}};
      if (!is_hex_digest(map.disc, 64) || !is_hex_digest(map.firmware, 64) || !is_hex_digest(map.sha256, 64)) continue;
      map.file = folder_ / "maps" / (map.sha256 + ".json");   // never a stored path
      maps_.push_back(std::move(map));
    }
  if (const auto *images = root->get("firmware"); images != nullptr && images->is_array())
    for (const auto &f : images->items)
      if (is_hex_digest(f.str("sha256"), 64) && !f.str("path").empty()) firmware_.push_back({f.str("sha256"), f.str("path")});
}

bool Store::save() const {
  json::Value root = json::Value::make_object(), maps = json::Value::make_array(), images = json::Value::make_array();
  root.set("schema", json::Value::make_int(1));
  for (const auto &m : maps_) {
    json::Value v = json::Value::make_object();
    v.set("disc", json::Value::make_string(m.disc));
    v.set("firmware", json::Value::make_string(m.firmware));
    v.set("sha256", json::Value::make_string(m.sha256));
    maps.push(std::move(v));
  }
  for (const auto &f : firmware_) {
    json::Value v = json::Value::make_object();
    v.set("sha256", json::Value::make_string(f.sha256));
    v.set("path", json::Value::make_string(f.path));
    images.push(std::move(v));
  }
  root.set("maps", std::move(maps));
  root.set("firmware", std::move(images));
  return write_file(folder_ / "index.json", json::dump(root));
}

Map Store::map_for(const std::string &disc) const {
  Map found;
  std::error_code ec;
  for (const auto &m : maps_) {   // oldest first: the newest installed map of equal standing wins
    if (m.disc != disc || !fs::is_regular_file(m.file, ec)) continue;
    if (!found.found() || !firmware(m.firmware).empty() || firmware(found.firmware).empty()) found = m;
  }
  return found;
}

fs::path Store::firmware(const std::string &sha256) const {
  std::error_code ec;
  for (const auto &f : firmware_)
    if (f.sha256 == sha256 && fs::file_size(from_utf8(f.path), ec) == kFirmwareBytes && !ec) return from_utf8(f.path);
  return {};
}

std::string Store::install_map(const fs::path &document, const std::string &disc) {
  const std::string text = read_file(document, kMaxMapBytes);
  if (text.empty()) return "The recompilation map cannot be read.";
  const auto parsed = segarecomp::recomp_map::parse(text);
  if (!parsed.map) return "The recompilation map is not valid: " + parsed.error + ".";
  if (parsed.map->disc != disc) return "The recompilation map is for another disc.";
  Map map{parsed.map->disc, parsed.map->firmware, sha_of(text), {}};
  map.file = folder_ / "maps" / (map.sha256 + ".json");
  if (!write_file(map.file, text)) return "The recompilation map cannot be stored in the library.";
  maps_.erase(std::remove_if(maps_.begin(), maps_.end(), [&](const Map &m) { return m.disc == map.disc && m.firmware == map.firmware; }), maps_.end());
  maps_.push_back(std::move(map));
  return save() ? std::string() : "The library folder cannot be written.";
}

std::string Store::remember_firmware(const fs::path &image, const std::string &wanted) {
  const std::string bytes = read_file(image, kFirmwareBytes);
  if (bytes.size() != kFirmwareBytes) return "A Saturn BIOS image is exactly 512 KiB. This file is not one.";
  const std::string digest = sha_of(bytes);
  if (!wanted.empty() && digest != wanted) return "This is not the BIOS version this game's recompilation map was made for.";
  std::error_code ec;
  const std::string path = utf8(fs::absolute(image, ec));
  firmware_.erase(std::remove_if(firmware_.begin(), firmware_.end(), [&](const Firmware &f) { return f.sha256 == digest; }), firmware_.end());
  firmware_.push_back({digest, path});
  return save() ? std::string() : "The library folder cannot be written.";
}

std::string ensure_map(const fs::path &library, const std::string &disc, const fs::path &disc_file, const remote::Transport &transport, remote::Progress &progress) {
  Store store(library);
  const Map installed = store.map_for(disc);
  // Beside the disc: any `*.map.json`, judged by its content. A map for another disc in the same folder is simply not it.
  // It is the player's own choice, so it goes before the catalog and an installed one.
  std::error_code ec;
  unsigned seen = 0;
  for (fs::directory_iterator it(disc_file.parent_path(), ec), end; !ec && it != end && seen < 64; it.increment(ec)) {
    if (!it->is_regular_file(ec) || !ends_with(utf8(it->path().filename()), ".map.json")) continue;
    ++seen;
    if (store.install_map(it->path(), disc).empty()) return {};
  }
  const fs::path work = library / "saturn" / "download";
  fs::create_directories(work, ec);
  const fs::path file = work / "index.json";
  const auto finish = [&](std::string text) {
    std::error_code ignored;
    fs::remove_all(work, ignored);
    return installed.found() ? std::string() : text;   // the installed map stays good when there is no news
  };
  if (transport(std::string(kOfficialMaps) + "index.json", file, kMaxIndexBytes, progress) != remote::Fetch::ok)
    return finish("There is no recompilation map for this disc on this computer, and the official catalog could not be reached.");
  const auto root = json::parse(read_file(file, kMaxIndexBytes));
  const auto *maps = root && root->is_object() && root->num("format", -1) == 1 && root->str("platform") == "saturn" ? root->get("maps") : nullptr;
  if (maps == nullptr || !maps->is_array()) return finish("The official catalog of recompilation maps could not be read.");
  std::string problem;
  for (const auto &m : maps->items) {
    const std::string sha = m.str("map_sha256");
    if (m.str("disc_sha256") != disc || !is_hex_digest(sha, 64) || sha == installed.sha256) continue;
    const fs::path map = work / (sha + ".json");
    if (transport(std::string(kOfficialMaps) + sha + ".json", map, kMaxMapBytes, progress) != remote::Fetch::ok) problem = "The recompilation map could not be downloaded.";
    else if (sha_of(read_file(map, kMaxMapBytes)) != sha) problem = "The downloaded recompilation map does not match the catalog.";
    else problem = store.install_map(map, disc);
  }
  if (store.map_for(disc).found()) return finish({});
  return finish(problem.empty() ? "No recompilation map exists for this disc yet, so it cannot be prepared." : problem);
}

void attach(RomView &view, const fs::path &library) {
  const Store store(library);
  const Map map = store.map_for(view.sha256);
  view.disc_map = map.file;
  view.disc_map_sha256 = map.sha256;
  view.firmware_sha256 = map.firmware;
  view.firmware = store.firmware(map.firmware);
}

fs::path save_file(const fs::path &library, const std::string &disc) { return library / "saves" / "saturn" / disc / "backup.sav"; }

} // namespace launcher::saturn
