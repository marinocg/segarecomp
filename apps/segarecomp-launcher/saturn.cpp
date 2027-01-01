#include "saturn.hpp"

#include "json_lite.hpp"
#include "recomp_maps.hpp"
#include "segarecomp/saturn_disc.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <fstream>
#include <map>
#include <mutex>

namespace fs = std::filesystem;

namespace launcher::saturn {
namespace {

constexpr std::uint64_t kMaxIndexBytes = 1U << 20U;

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

// The areas of the disc with this identity: read once, because pages ask every second.
std::string disc_areas(const fs::path &disc, const std::string &identity) {
  static std::mutex lock;
  static std::map<std::string, std::string> known;
  const std::lock_guard hold(lock);
  if (const auto it = known.find(identity); it != known.end()) return it->second;
  std::error_code ec;
  if (!fs::is_regular_file(disc, ec)) return {};
  return known[identity] = segarecomp::saturn_disc_area(disc);
}

}  // namespace

Firmwares::Firmwares(fs::path library) : folder_(std::move(library) / "saturn") {
  const auto root = json::parse(read_file(folder_ / "index.json", kMaxIndexBytes));
  if (!root || !root->is_object()) return;
  if (const auto *images = root->get("firmware"); images != nullptr && images->is_array())
    for (const auto &f : images->items)
      if (is_hex_digest(f.str("sha256"), 64) && !f.str("path").empty()) known_.push_back({f.str("sha256"), f.str("path")});
}

bool Firmwares::save() const {   // beside the target and renamed, so a crash never leaves half a file
  json::Value root = json::Value::make_object(), images = json::Value::make_array();
  root.set("schema", json::Value::make_int(1));
  for (const auto &f : known_) {
    json::Value v = json::Value::make_object();
    v.set("sha256", json::Value::make_string(f.sha256));
    v.set("path", json::Value::make_string(f.path));
    images.push(std::move(v));
  }
  root.set("firmware", std::move(images));
  std::error_code ec;
  fs::create_directories(folder_, ec);
  const fs::path partial = folder_ / "index.json.partial";
  {
    std::ofstream out(partial, std::ios::binary | std::ios::trunc);
    out << json::dump(root);
    if (!out.flush()) return false;
  }
  fs::rename(partial, folder_ / "index.json", ec);
  if (ec) { std::error_code ignored; fs::remove(partial, ignored); }
  return !ec;
}

fs::path Firmwares::find(const std::string &sha256) const {
  std::error_code ec;
  for (const auto &f : known_)
    if (f.sha256 == sha256 && fs::file_size(from_utf8(f.path), ec) == kFirmwareBytes && !ec) return from_utf8(f.path);
  return {};
}

std::string firmware_name(const std::string &sha256) {
  static constexpr std::pair<std::string_view, std::string_view> names[] = {
      {"cc1e1b7f88f1c6e6fc35994bae2c2292e06fdae258c79eb26a1f1391e72914a8", "1.003 (Japan)"}, {"ae4058627bb5db9be6d8d83c6be95a4aa981acc8a89042e517e73317886c8bc2", "1.00 (Japan)"},
      {"dcfef4b99605f872b6c3b6d05c045385cdea3d1b702906a0ed930df7bcb7deac", "1.01 (Japan)"}, {"87293093fad802fcff31fcab427a16caff1acbc5184899b8383b360fd58efb73", "1.00a (US and Europe)"},
      {"96e106f740ab448cf89f0dd49dfbac7fe5391cb6bd6e14ad5e3061c13330266f", "for US and European consoles"}};
  for (const auto &[digest, name] : names) if (sha256 == digest) return std::string(name);
  return {};
}

std::string firmware_digest(const fs::path &image) {
  std::error_code ec;
  if (fs::file_size(image, ec) != kFirmwareBytes || ec) return {};
  const std::string bytes = read_file(image, kFirmwareBytes);
  return bytes.size() == kFirmwareBytes ? segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()}) : std::string();
}

std::string Firmwares::remember(const fs::path &image, const std::string &wanted) {
  const std::string digest = firmware_digest(image);
  if (digest.empty()) return "This is not a Saturn BIOS file. A BIOS file is exactly 512 KiB (524,288 bytes).";
  if (!wanted.empty() && digest != wanted) {
    const std::string is = firmware_name(digest), needs = firmware_name(wanted);
    return (is.empty() ? "This is not the BIOS version this game needs." : "This is BIOS " + is + ".") + (needs.empty() ? "" : " This game needs " + needs + ".");
  }
  std::error_code ec;
  const std::string path = utf8(fs::absolute(image, ec));
  known_.erase(std::remove_if(known_.begin(), known_.end(), [&](const Firmware &f) { return f.sha256 == digest; }), known_.end());
  known_.push_back({digest, path});
  return save() ? std::string() : "The library folder cannot be written.";
}

std::string automatic_firmware(const std::string &areas, const Firmwares &known) {
  // One line for each file in platforms/saturn/firmware: its image and the area letter of the console it is from.
  static constexpr std::pair<char, std::string_view> profiled[] = {{'J', "ae4058627bb5db9be6d8d83c6be95a4aa981acc8a89042e517e73317886c8bc2"},
                                                                   {'U', "96e106f740ab448cf89f0dd49dfbac7fe5391cb6bd6e14ad5e3061c13330266f"}};
  std::string first;
  for (const auto &[area, digest] : profiled) {
    if (areas.find(area) == std::string::npos) continue;
    if (!known.find(std::string(digest)).empty()) return std::string(digest);
    if (first.empty()) first = digest;
  }
  return first;
}

std::size_t found_programs(const fs::path &folder) {
  std::error_code ec;
  std::size_t count = 0;
  for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) count += it->path().extension() == ".found";
  return count;
}

void attach(RomView &view, const fs::path &library) {
  const maps::Installed map = maps::find(library, "saturn", view.sha256);
  view.recomp_map = map.path;
  view.recomp_map_sha256 = map.map_sha256;
  view.firmware_sha256 = map.firmware;
  view.disc_digests = map.discs;
  const Firmwares known(library);
  if (map.path.empty()) {
    view.firmware_sha256 = automatic_firmware(disc_areas(view.path, view.sha256), known);
    view.automatic_map = !view.firmware_sha256.empty();
    if (view.aot_policy != "optimized") view.aot_policy = "compatibility";
    view.found_folder = library / "saturn-found" / view.sha256;
    view.found_programs = found_programs(view.found_folder);
  }
  view.firmware = known.find(view.firmware_sha256);
}

fs::path save_file(const fs::path &library, const std::string &disc, const std::string &mod) {
  const fs::path dir = library / "saves" / "saturn" / disc;
  return (mod.empty() ? dir : dir / "mods" / mod) / "backup.sav";
}

} // namespace launcher::saturn
