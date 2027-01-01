#include "save_carry.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "catalog_client.hpp"
#include "launcher_core.hpp"
#include "private_file.hpp"
#include "ram_cartridge.hpp"
#include "saturn.hpp"
#include "sega_cd.hpp"
#include "sv_settings.h"
#include "sv_state_store.h"

namespace launcher {
namespace fs = std::filesystem;
namespace {

constexpr std::array<const char *, 6> state_files = {"quick.sgstate", "slot-1.sgstate", "slot-2.sgstate", "slot-3.sgstate", "slot-4.sgstate", "slot-5.sgstate"};
constexpr std::uintmax_t largest_file = std::uintmax_t{64} << 20;

std::string utf8(const fs::path &p) {
  const std::u8string s = p.u8string();
  return {reinterpret_cast<const char *>(s.data()), s.size()};
}

bool plain_file(const fs::path &p) {
  std::error_code ec;
  return fs::is_regular_file(fs::symlink_status(p, ec));
}
bool taken(const fs::path &p) {
  std::error_code ec;
  return fs::exists(fs::symlink_status(p, ec));
}

std::optional<std::vector<char>> read(const fs::path &file) {
  std::error_code ec;
  const std::uintmax_t size = plain_file(file) ? fs::file_size(file, ec) : largest_file + 1;
  if (ec || size > largest_file) return std::nullopt;
  std::vector<char> bytes(static_cast<std::size_t>(size));
  std::FILE *in = open_private_file(file, FileMode::read);
  if (in == nullptr) return std::nullopt;
  const bool ok = std::fread(bytes.data(), 1, bytes.size(), in) == bytes.size() && std::fgetc(in) == EOF;
  std::fclose(in);
  return ok ? std::optional(std::move(bytes)) : std::nullopt;
}

// Written beside the target and renamed, so a crash never leaves half a save.
bool write(const fs::path &file, const void *data, std::size_t size) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  fs::path partial = file;
  partial += ".carry";
  if (write_private_file(partial, data, size)) {
    fs::rename(partial, file, ec);
    if (!ec) return true;
  }
  fs::remove(partial, ec);
  return false;
}

enum class Copy { done, none, failed };
Copy copy_new(const fs::path &from, const fs::path &to) {
  if (!plain_file(from) || taken(to)) return Copy::none;
  const auto bytes = read(from);
  return bytes && write(to, bytes->data(), bytes->size()) ? Copy::done : Copy::failed;
}

// The folder a version keeps its saves in; its save states are in `states` there.
fs::path folder(const LibraryEntry &entry, const std::string &identity) {
  if (entry.platform_id == "sega-cd") return scd_variant_dir(library_root(), entry, identity);
  if (entry.platform_id == "saturn") return saturn::save_file(library_root(), entry.sha256, identity).parent_path();
  return game_save_dir(view_for_variant(entry, identity));
}
// The files of a battery save that are copied as they are. A Sega CD's own two memories go through their import rules instead.
std::vector<const char *> battery_files(const std::string &platform) {
  if (platform == "genesis") return {"cartridge.srm", "cartridge.eep"};
  if (platform == "saturn") return {"backup.sav"};
  return {};
}
// A Saturn state belongs to one build of one program (ADR 0393): a copy could never open.
// A 32X or Dreamcast program has none to copy (ADR 0421, 0432).
bool carries_states(const std::string &platform) { return platform != "saturn" && platform != "32x" && platform != "dreamcast"; }

fs::path options_file(const LibraryEntry &entry, const std::string &identity, const fs::path &viewer_settings) {
  std::array<char, 1200> path{};
  if (sv_patch_profile_path(utf8(viewer_settings).c_str(), entry.platform_id.c_str(), entry.sha256.c_str(), identity.c_str(), path.data(), path.size()) != 0) return {};
  return {std::u8string(reinterpret_cast<const char8_t *>(path.data()))};
}

SaveCarry found(const LibraryEntry &entry, const InstalledPatch &patch, const fs::path &viewer_settings) {
  SaveCarry carry;
  const fs::path dir = folder(entry, patch.identity), options = options_file(entry, patch.identity, viewer_settings);
  if (dir.empty()) return carry;
  carry.from = patch.identity;
  carry.version = patch.version;
  for (const char *name : battery_files(entry.platform_id)) carry.battery = carry.battery || plain_file(dir / name);
  if (entry.platform_id == "sega-cd") {
    const fs::path nowhere = dir / "no-such-version";
    carry.battery = scd::plan_save_import(dir / "backup-ram.bin", nowhere / "backup-ram.bin").possible() || scd::check_ram_cartridge_import(dir, nowhere) == scd::CartridgeImport::ready;
  }
  if (carries_states(entry.platform_id))
    for (const char *name : state_files) carry.states += plain_file(dir / "states" / name) ? 1 : 0;
  carry.options = !options.empty() && plain_file(options);
  return carry;
}

bool lowercase_hex(const std::string &s) {
  return s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}
void read_list(const fs::path &states, std::vector<std::string> &names) {
  const auto bytes = read(states / SV_CARRIED_FILE);
  if (!bytes) return;
  for (std::size_t at = 0; at + 64 <= bytes->size(); at += 65) {
    const std::string name(bytes->data() + at, 64);
    if (lowercase_hex(name)) names.push_back(name);
  }
}
// The version itself, everything its folder was carried from, and what the list already said.
bool write_list(const fs::path &from_states, const std::string &from, const fs::path &to_states, const std::string &to) {
  std::vector<std::string> names = {from}, unique;
  read_list(from_states, names);
  read_list(to_states, names);
  std::string text;
  for (const std::string &name : names) {
    if (name == to || unique.size() == SV_CARRIED_MAX || std::find(unique.begin(), unique.end(), name) != unique.end()) continue;
    unique.push_back(name);
    text += name + "\n";
  }
  return write(to_states / SV_CARRIED_FILE, text.data(), text.size());
}

} // namespace

SaveCarry plan_save_carry(const LibraryEntry &entry, const std::string &id, const std::string &version, const std::string &identity, const fs::path &viewer_settings) {
  std::vector<const InstalledPatch *> versions;
  for (const InstalledPatch &p : entry.patches)
    if (p.id == id && p.identity != identity && remote::compare_versions(p.version, version) <= 0) versions.push_back(&p);
  std::stable_sort(versions.begin(), versions.end(), [&](const InstalledPatch *a, const InstalledPatch *b) {
    const bool a_on = a->identity == entry.selected_variant, b_on = b->identity == entry.selected_variant;
    if (a_on != b_on) return a_on;
    const int order = remote::compare_versions(a->version, b->version);
    return order != 0 ? order > 0 : a->installed_at > b->installed_at;
  });
  for (const InstalledPatch *p : versions)
    if (SaveCarry carry = found(entry, *p, viewer_settings); carry.any()) return carry;
  return {};
}

std::string save_carry_text(const SaveCarry &carry) {
  std::vector<std::string> parts;
  if (carry.battery) parts.emplace_back("saves");
  if (carry.states != 0) parts.push_back(carry.states == 1 ? "save state" : std::to_string(carry.states) + " save states");
  if (carry.options) parts.emplace_back("options");
  std::string text = "your ";
  for (std::size_t i = 0; i < parts.size(); ++i) text += (i == 0 ? "" : i + 1 == parts.size() ? " and " : ", ") + parts[i];
  return text;
}

SaveCarryResult carry_saves(const LibraryEntry &entry, const std::string &from, const std::string &to, const fs::path &viewer_settings) {
  SaveCarryResult result;
  const InstalledPatch *older = entry.find_patch(from);
  if (older == nullptr || entry.find_patch(to) == nullptr || from == to) { result.failed = true; return result; }
  result.copied.from = from;
  result.copied.version = older->version;
  const fs::path source = folder(entry, from), target = folder(entry, to);
  if (source.empty() || target.empty()) { result.failed = true; return result; }
  const auto took = [&](Copy outcome) { result.failed = result.failed || outcome == Copy::failed; return outcome == Copy::done; };
  for (const char *name : battery_files(entry.platform_id)) if (took(copy_new(source / name, target / name))) result.copied.battery = true;
  if (entry.platform_id == "sega-cd") {
    std::error_code ec;
    fs::create_directories(target, ec);
    if (const scd::SaveImportPlan plan = scd::plan_save_import(source / "backup-ram.bin", target / "backup-ram.bin"); plan.step == scd::SaveImport::ready) {
      const bool ok = scd::import_saves(plan, false).outcome == scd::SaveImport::imported;
      took(ok ? Copy::done : Copy::failed);
      result.copied.battery = ok;
    }
    if (scd::check_ram_cartridge_import(source, target) == scd::CartridgeImport::ready) {
      const bool ok = scd::import_ram_cartridge(source, target, false).outcome == scd::CartridgeImport::imported;
      took(ok ? Copy::done : Copy::failed);
      result.copied.battery = result.copied.battery || ok;
    }
  }
  if (carries_states(entry.platform_id)) {
    for (const char *name : state_files) if (took(copy_new(source / "states" / name, target / "states" / name))) ++result.copied.states;
    if (result.copied.states != 0 && !write_list(source / "states", from, target / "states", to)) result.failed = true;
  }
  const fs::path options = options_file(entry, from, viewer_settings), new_options = options_file(entry, to, viewer_settings);
  if (!options.empty() && !new_options.empty() && took(copy_new(options, new_options))) result.copied.options = true;
  return result;
}

} // namespace launcher
