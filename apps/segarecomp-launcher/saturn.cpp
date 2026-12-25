#include "saturn.hpp"

#include "json_lite.hpp"
#include "recomp_maps.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <fstream>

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

std::string Firmwares::remember(const fs::path &image, const std::string &wanted) {
  const std::string bytes = read_file(image, kFirmwareBytes);
  if (bytes.size() != kFirmwareBytes) return "A Saturn BIOS image is exactly 512 KiB. This file is not one.";
  const std::string digest = segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()});
  if (!wanted.empty() && digest != wanted) return "This is not the BIOS version this game's recompilation map was made for.";
  std::error_code ec;
  const std::string path = utf8(fs::absolute(image, ec));
  known_.erase(std::remove_if(known_.begin(), known_.end(), [&](const Firmware &f) { return f.sha256 == digest; }), known_.end());
  known_.push_back({digest, path});
  return save() ? std::string() : "The library folder cannot be written.";
}

void attach(RomView &view, const fs::path &library) {
  const maps::Installed map = maps::find(library, "saturn", view.sha256);
  view.recomp_map = map.path;
  view.recomp_map_sha256 = map.map_sha256;
  view.firmware_sha256 = map.firmware;
  view.firmware = Firmwares(library).find(map.firmware);
}

fs::path save_file(const fs::path &library, const std::string &disc, const std::string &mod) {
  const fs::path dir = library / "saves" / "saturn" / disc;
  return (mod.empty() ? dir : dir / "mods" / mod) / "backup.sav";
}

} // namespace launcher::saturn
