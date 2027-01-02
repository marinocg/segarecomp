// SEG-122 (ADR 0266): the actions behind the Patches / Variants card: choose a package, verify it against the original game, install it, select a
// variant, remove a patch. Verification is patch_library.cpp (the same libs/media code `segarecomp patch ...` runs); nothing here edits a ROM.

#include "app.hpp"

#include "app_helpers.hpp"

#include <algorithm>

namespace fs = std::filesystem;
using namespace ui;

namespace launcher {

using namespace uih;

namespace {
fs::path from_u8(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }
std::string short_hash(const std::string &digest) { return digest.size() >= 16 ? digest.substr(0, 16) + "..." : digest; }
}  // namespace

// A refusal keeps the product's typed message and adds the next step; the Mods tab shows it in the error tone until the next outcome.
void App::refuse_patch(const std::string &id, const std::string &error) {
  patch_notices_[id] = error;
  patch_refused_.insert(id);
}

ModStatus App::mod_status_of(const LibraryEntry &entry, const StatusInfo &info, const InstalledPatch &patch) const {
  ModStatusInput in;
  const std::vector<std::string> on = entry.mods_on();
  in.selected = std::find(on.begin(), on.end(), patch.identity) != on.end();
  if (on.size() > 1U && in.selected) { for (const auto &b : info.patches) if (b.identity == entry.selected_variant) in.built = b.built; }   // ADR 0435: what plays is the program of the whole set
  else
  for (const auto &b : info.patches) if (b.identity == patch.identity) in.built = b.built;
  std::error_code ec;
  in.package_present = fs::is_regular_file(library_dir_ / "patches" / (patch.identity + ".segapatch"), ec);
  if (in.selected && info.status == GameStatus::failed) {
    in.failed = true;
    if (const auto f = failures_.find(entry.id()); f != failures_.end()) in.failure = f->second;
  }
  return mod_status(patch, in);
}

std::string App::mod_switch_block(const LibraryEntry &entry) const {
  if (catalog_.read_only()) return "This library was written by a newer Segarecomp, so mods cannot be changed here.";
  if (scd_mod_job_.valid()) return "Wait for the running mod check to finish before switching version or removing a mod.";
  if (is_building(entry.id()) || is_queued(entry.id()) || game_ != nullptr || maintenance_active() || (entry.platform_id == "sega-cd" && (scd_launch_job_.valid() || scd_import_job_.valid()))) return "Wait for the running install or game to finish before switching version or removing a mod.";
  return {};
}

void App::patch_chosen(const std::string &id, const std::string &path) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || (entry->platform_id != "genesis" && entry->platform_id != "sega-cd" && entry->platform_id != "master-system" && entry->platform_id != "saturn")) return;
  if (catalog_.read_only()) { show_message("The library is read-only", {"This library was written by a newer Segarecomp, so patches cannot be installed or changed here."}); return; }
  if (entry->platform_id == "sega-cd") { scd_start_mod_job(*entry, path, false, false); return; }   // the whole disc is hashed: on a worker, then the same sheet
  show_patch_preview(id, path, preview_patch(*entry, from_u8(path), usable_rom_path(*entry)));
}

// The verification result of a chosen package: the refusal, or the install / approval sheet.
void App::show_patch_preview(const std::string &id, const std::string &path, const PatchPreview &preview) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr) return;
  const bool disc = entry->platform_id == "sega-cd";
  if (!preview.ok) {
    refuse_patch(id, preview.error);
    trace("patch=refused");
    show_message("This mod cannot be installed", {preview.error, "Next step: " + mod_refusal_next_step(preview.error), "Nothing was installed or approved."});
    return;
  }
  patch_pending_ = from_u8(path);
  patch_expected_identity_ = preview.info.identity;
  modal_ = Modal{};
  modal_.kind = Modal::Kind::install_patch;
  modal_.title = "Add " + preview.info.name + " " + preview.info.version + "?";
  modal_.ids = {id};
  modal_.target = preview.info.identity;
  const std::string kind = preview.schema3 ? (preview.mod_trust == "native" ? "Schema 3 mod with native C source" : preview.mod_trust == "luau" ? "Schema 3 mod with a Luau script" : disc ? "Schema 3 mod with disc edits" : "Schema 3 mod with ROM data edits")
                                            : (preview.info.has_native ? (preview.info.has_rom ? "Patch package with a patched image and native C source" : "Patch package with native C source") : "Patch package with a patched image");
  const std::string range = preview.info.widescreen_width_max < 0 ? std::string("not stated by the author") : "up to " + std::to_string(preview.info.widescreen_width_max) + " on the Widescreen Width scale";
  // 1. what a player decides on: it fits this game, who made it, what it does. Nothing is installed yet.
  modal_.lines = {std::string("Checked: it is made for your exact copy of ") + entry->title() + (disc ? " and works with this game's BIOS." : "."),
                  "By " + (preview.info.author.empty() ? std::string("an author who is not named") : preview.info.author) + ". " + (preview.info.purpose.empty() ? std::string() : preview.info.purpose)};
  if (preview.already_installed) modal_.lines.push_back("You already have this mod. It will be turned on.");
  if (!preview.already_installed) modal_.carry = plan_save_carry(*entry, preview.info.id, preview.info.version, preview.info.identity, viewer_settings_file_);
  if (disc && preview.edits_disc) modal_.lines.push_back("Your own disc and BIOS files are only read. Installing needs free space for a temporary copy of the disc.");
  // 2. the facts behind it, one press away
  modal_.details = {"Kind: " + kind + (preview.info.license.empty() ? std::string() : ". Licence: " + preview.info.license) + ".",
                    (disc ? "Disc identity " + short_hash(preview.disc_identity) : "Original image SHA-256 " + entry->sha256) + ". Every part of the package was verified."};
  if (!preview.schema3) modal_.details.push_back("Validated width: " + range + ".");
  if (preview.info.has_native) {   // SEG-124 (ADR 0267): this package CARRIES EXECUTABLE SOURCE; the sheet is the user's approval of its exact identity
    std::string caps;
    for (const auto &c : {std::pair<unsigned, const char *>{segarecomp::patch::kCapFrameWorkRam, "work RAM snapshot"}, {segarecomp::patch::kCapFrameVdp, "VDP state"},
                          {segarecomp::patch::kCapSceneryWords, "scenery"}, {segarecomp::patch::kCapOverlayRgba, "overlay"}})
      if ((preview.info.native_caps & c.first) != 0U) caps += (caps.empty() ? "" : ", ") + std::string(c.second);
    modal_.code_bearing = true;
    if (preview.schema3) {   // SEG-143-T008: a schema 3 mod names the capabilities it requires; the sheet lists exactly those
      caps.clear();
      for (const std::string &name : preview.info.requires_capabilities) caps += (caps.empty() ? "" : ", ") + name;
    }
    modal_.lines.push_back("Executable code: this mod contains C code that Segarecomp builds and runs with the full permissions of your user account. It is NOT sandboxed. Approve it only if you trust " + (preview.info.author.empty() ? std::string("where it came from") : preview.info.author) + ".");
    modal_.details.push_back("Reads: " + (caps.empty() ? std::string("nothing stated") : caps) + (preview.schema3 ? ". Native mod ABI " : ". Native patch ABI ") + std::to_string(preview.info.native_abi) + ".");
    modal_.details.push_back("Your approval is for this exact package only, identity " + preview.info.identity + ". A changed package asks again.");
    modal_.details.push_back("Native source SHA-256: " + preview.info.native_sha256);
  } else if (preview.schema3 && preview.mod_trust == "luau") {   // SEG-144-T003: scripts ARE code that runs; confirming this sheet is the player's consent to this exact package
    std::string caps;
    for (const std::string &name : preview.info.requires_capabilities) caps += (caps.empty() ? "" : ", ") + name;
    modal_.lines.push_back("Scripts: this mod includes Luau scripts that run while you play. They get no file, network or process functions, but that is a restriction, not a security boundary. Install it only if you trust " + (preview.info.author.empty() ? std::string("where it came from") : preview.info.author) + ".");
    std::string optional;
    for (const std::string &name : preview.info.optional_capabilities) optional += (optional.empty() ? "" : ", ") + name;
    modal_.details.push_back("Can use: " + (caps.empty() ? std::string("nothing required") : caps) + (optional.empty() ? std::string() : "; also, where available: " + optional) + ".");
    modal_.details.push_back("Package identity " + preview.info.identity + ".");
  } else {
    modal_.details.push_back("Package identity " + preview.info.identity + ". It contains no code.");
  }
  trace("patch=preview_ok" + (modal_.carry.any() ? " carry=" + modal_.carry.version : std::string()));
}

void App::patch_install_confirmed(const std::string &id, const std::string &package, bool trust_native) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || catalog_.read_only()) return;
  if (entry->platform_id == "sega-cd") { scd_start_mod_job(*entry, package, true, trust_native); return; }
  finish_patch_install(id, install_patch(*entry, from_u8(package), usable_rom_path(*entry), library_dir_, now_seconds(), trust_native, patch_expected_identity_));
}

void App::finish_patch_install(const std::string &id, const PatchInstall &result) {
  if (!result.ok) {
    mod_carry_.erase(id);
    refuse_patch(id, result.error);
    trace("patch=install_failed");
    show_message("This mod cannot be installed", {result.error, "Next step: " + mod_refusal_next_step(result.error), "Nothing was installed or approved."});
    return;
  }
  patch_refused_.erase(id);
  save_catalog();
  request_status_refresh();
  trace(result.added ? "patch=installed" : "patch=already_installed");
  // A mod that was just added is wanted: it is turned on, now or as soon as the running build or game lets go.
  LibraryEntry *entry = catalog_.find_id(id);
  const InstalledPatch *mod = entry != nullptr ? entry->find_patch(result.identity) : nullptr;
  if (mod == nullptr) return;
  if (entry->selected_variant != result.identity && !mod_switch_block(*entry).empty()) {
    mod_enable_[id] = result.identity;
    patch_notices_[id] = patch_label(*mod) + " was added. It turns on when the running install or game ends.";
    toast(patch_notices_[id]);
    return;
  }
  const std::string name = patch_label(*mod), carried = carry_saves_now(id, result.identity);
  turn_on_mod(id, result.identity);
  patch_notices_[id] = name + (result.added ? " was added and is on." : " was already added. It is on.") + carried;
  toast(patch_notices_[id]);
}

std::string App::carry_saves_now(const std::string &id, const std::string &identity) {
  const auto wanted = mod_carry_.find(id);
  if (wanted == mod_carry_.end()) return {};
  const std::string from = wanted->second;
  mod_carry_.erase(wanted);
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr) return {};
  const SaveCarryResult result = carry_saves(*entry, from, identity, viewer_settings_file_);
  trace("carry=" + std::string(result.failed ? "failed" : "done") + " battery=" + (result.copied.battery ? "1" : "0") + " states=" + std::to_string(result.copied.states) + " options=" + (result.copied.options ? "1" : "0"));
  std::string text;
  if (result.copied.any()) text = " It has " + save_carry_text(result.copied) + " from version " + result.copied.version + ".";
  if (result.failed) text += " Not everything could be copied" + (result.copied.version.empty() ? std::string(".") : "; version " + result.copied.version + " still has it.");
  return text;
}

void App::receive_files(std::vector<std::string> paths) {
  bool left_out = false;
  const std::size_t given = paths.size();
  paths = expand_import_paths(paths, &left_out);   // a folder becomes the games inside it
  if (left_out) toast("That folder holds more games than can be reviewed at once. Add the rest from its subfolders.");
  if (paths.empty() && given != 0) { toast("No games were found in that folder.", true); return; }
  std::vector<std::string> games;
  for (auto &path : paths) {
    const fs::path file = from_u8(path);
    std::string ext = u8s(file.extension());
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (modal_.kind == Modal::Kind::saturn_bios) { saturn_firmware_chosen(modal_.ids.front(), path); continue; }   // the sheet asks for exactly this file
    if (ext == ".segapatch") { dropped_mods_.push_back(std::move(path)); continue; }
    if (ext == ".bin" || ext == ".rom")
      if (const std::string bios = saturn::firmware_name(saturn::firmware_digest(file)); !bios.empty()) {   // a Saturn BIOS is known by its digest: it is never a game
        const std::string problem = saturn::Firmwares(library_dir_).remember(file, {});
        toast(problem.empty() ? "Saturn BIOS " + bios + " added." : problem, !problem.empty());
        trace(problem.empty() ? "saturn=firmware_added" : "saturn=firmware_refused");
        request_status_refresh();
        continue;
      }
    games.push_back(std::move(path));
  }
  if (games.empty()) return;
  if (modal_.kind != Modal::Kind::none) { toast("Close this window first, then drop the file again."); return; }
  start_import(std::move(games));
}

void App::pump_dropped_mods() {
  for (auto it = mod_enable_.begin(); it != mod_enable_.end();) {
    const LibraryEntry *entry = catalog_.find_id(it->first);
    if (entry != nullptr && !mod_switch_block(*entry).empty()) { ++it; continue; }
    if (entry != nullptr) {
      const std::string carried = carry_saves_now(it->first, it->second);
      turn_on_mod(it->first, it->second);
      patch_notices_[it->first] = "The mod is on." + carried;
    }
    it = mod_enable_.erase(it);
  }
  if (dropped_mods_.empty() || modal_.kind != Modal::Kind::none || picker_.open || scd_mod_job_.valid() || maintenance_active() || quarantine_in_use_) return;
  const std::string path = dropped_mods_.front();
  dropped_mods_.erase(dropped_mods_.begin());
  const PackageTarget target = package_target(from_u8(path));
  if (!target.ok) { trace("patch=refused"); show_message("This mod cannot be added", {target.error}); return; }
  // The game it was made for, by exact identity. The open game goes first: one disc can be in the library with two BIOS choices.
  std::vector<std::string> games, unmeasured;
  for (const auto &entry : catalog_.entries()) {
    if (entry.platform_id != target.platform) continue;
    const std::string &identity = entry.platform_id == "sega-cd" ? entry.sega_cd.disc_identity : entry.sha256;
    if (identity.empty()) unmeasured.push_back(entry.id());
    else if (std::find(target.images.begin(), target.images.end(), identity) != target.images.end()) games.push_back(entry.id());
  }
  if (games.empty() && unmeasured.size() == 1) games = unmeasured;   // its disc is hashed by the check that follows, which decides
  if (games.empty()) {
    trace("patch=no_game");
    show_message("Add the game first", {target.name + " is made for one exact copy of a " + platform_short(target.platform) + " game, and that copy is not in your library.", "Add the game, then drop the mod again.",
                                        "The copy it needs has SHA-256 " + (target.images.empty() ? std::string("(not stated)") : target.images.front()) + "."});
    return;
  }
  const std::string id = std::find(games.begin(), games.end(), detail_id_) != games.end() ? detail_id_ : games.front();
  open_details(id);
  details_tab_ = DetailsTab::mods;
  patch_chosen(id, path);
}

void App::select_variant(const std::string &id, const std::string &identity) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || entry->selected_variant == identity || catalog_.read_only()) return;
  if (!identity.empty() && entry->find_patch(identity) == nullptr) return;   // only an installed patch can be selected
  if (is_building(id) || is_queued(id) || (game_ && game_id_ == id)) { toast("Wait for the running build or game to finish before switching version.", true); return; }
  if (entry->platform_id == "sega-cd") {
    if (scd_launch_job_.valid() || scd_import_job_.valid()) { toast("Wait for the running check to finish before switching version.", true); return; }
    failures_.erase(id);   // what the last run or build of one version said is never shown for another
    diagnostics_.erase(id);
    scd_last_outcome_.erase(id);
    scd_build_notes_.erase(id);
  }
  const InstalledPatch *before = entry->selected_patch();
  const std::string from = before == nullptr ? std::string() : patch_label(*before);
  entry->selected_variant = identity;
  patch_refused_.erase(id);
  if (identity.empty()) patch_notices_[id] = from.empty() ? std::string() : "Original game selected. " + from + " stays installed; select it again whenever you like.";
  else if (!from.empty()) patch_notices_[id] = "Switched from " + from + " to " + patch_label(*entry->find_patch(identity)) + ". Only one mod is used at a time; mods are never combined.";
  else patch_notices_[id].clear();
  save_catalog();
  request_status_refresh();
  trace(identity.empty() ? "variant=vanilla" : "variant=patched");
}

// ADR 0435: a Saturn mod is turned on beside the ones that are on, where they can be used together; elsewhere, and when they cannot, it takes their place and the notice says why.
void App::turn_on_mod(const std::string &id, const std::string &identity) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || catalog_.read_only()) return;
  const InstalledPatch *mod = entry->find_patch(identity);
  const std::vector<std::string> on = entry->mods_on();
  if (mod == nullptr || mod->is_set() || std::find(on.begin(), on.end(), identity) != on.end()) return;
  if (entry->platform_id != "saturn" || on.empty()) { select_variant(id, identity); return; }
  const std::string mod_id = mod->id, name = patch_label(*mod);
  std::vector<std::string> wanted{identity};
  for (const auto &m : on) if (const InstalledPatch *p = entry->find_patch(m); p != nullptr && p->id != mod_id) wanted.push_back(m);   // another version of the same mod is replaced
  change_mods(id, wanted, name + " is on, together with ");
  if (entry = catalog_.find_id(id); entry != nullptr && patch_refused_.count(id) != 0) {
    const std::string why = patch_notices_[id];
    select_variant(id, identity);
    patch_notices_[id] = why + " " + name + " is on by itself.";
  }
}

void App::turn_off_mod(const std::string &id, const std::string &identity) {
  const LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr) return;
  std::vector<std::string> rest = entry->mods_on();
  rest.erase(std::remove(rest.begin(), rest.end(), identity), rest.end());
  if (rest.empty()) select_variant(id, std::string());
  else change_mods(id, rest, {});
}

void App::change_mods(const std::string &id, const std::vector<std::string> &wanted, const std::string &said) {
  LibraryEntry *entry = catalog_.find_id(id);
  if (entry == nullptr || catalog_.read_only()) return;
  if (is_building(id) || is_queued(id) || (game_ && game_id_ == id)) { toast("Wait for the running build or game to finish before switching version.", true); return; }
  const std::string from = entry->selected_variant;
  const InstalledPatch before = entry->selected_patch() != nullptr ? *entry->selected_patch() : InstalledPatch{};
  const ModsOn result = turn_on_mods(*entry, wanted, library_dir_);
  if (!result.ok) { refuse_patch(id, result.error); return; }
  patch_refused_.erase(id);
  // the saves of what was on go along (copied, and only where there are none yet): more or fewer mods is still the same game being played
  std::string carried;
  if (!from.empty() && result.identity != from) {
    const bool gone = entry->find_patch(from) == nullptr;   // the set that was on was replaced by the new one; its saves are still there
    if (gone) entry->patches.push_back(before);
    const SaveCarryResult copied = carry_saves(*entry, from, result.identity, viewer_settings_file_);
    if (gone) entry->patches.pop_back();
    if (copied.copied.any()) carried = " It starts with a copy of " + save_carry_text(copied.copied) + ".";
    if (copied.failed) carried += " Not everything could be copied; it is still there when you go back to the mods that were on.";
  }
  select_variant(id, result.identity);
  entry = catalog_.find_id(id);
  if (entry == nullptr) return;
  std::string others;
  for (std::size_t i = 1; i < wanted.size(); ++i) if (const InstalledPatch *p = entry->find_patch(wanted[i]); p != nullptr) others += (others.empty() ? "" : " and ") + p->name;
  patch_notices_[id] = (said.empty() || others.empty() ? "On: " + entry->selected_patch()->name : said + others) + "." + carried;
  trace("mods_on=" + std::to_string(wanted.size()));
}

void App::ask_remove_patch(const LibraryEntry &entry, const std::string &identity) {
  const InstalledPatch *patch = entry.find_patch(identity);
  if (patch == nullptr) return;
  modal_ = Modal{};
  modal_.kind = Modal::Kind::remove_patch;
  modal_.title = "Remove " + patch_label(*patch) + "?";
  modal_.ids = {entry.id()};
  modal_.target = identity;
  modal_.delete_cache = false;
}

void App::patch_remove_confirmed(const Modal &sheet) {
  if (sheet.ids.empty()) return;
  LibraryEntry *entry = catalog_.find_id(sheet.ids.front());
  if (entry == nullptr || catalog_.read_only()) return;
  if (is_building(entry->id()) || is_queued(entry->id()) || (game_ && game_id_ == entry->id())) { toast("Wait for the running build or game to finish first.", true); return; }
  if (entry->platform_id == "sega-cd") {
    if (const std::string block = mod_switch_block(*entry); !block.empty()) { toast(block, true); return; }
  }
  // The build folder of the patched variant, remembered before the record disappears: only this one folder can be offered for deletion.
  fs::path built_dir;
  std::vector<PlanItem> scd_builds;   // SEG-148-T016: only this mod's generated build folders; its saves, states and recordings stay, like everything of Vanilla
  if (sheet.delete_cache && entry->platform_id == "sega-cd") {
    std::error_code ec;
    for (const char *name : {"build", "build.failed"}) {
      const fs::path dir = scd_variant_dir(library_dir_, *entry, sheet.target) / name;
      if (fs::is_directory(fs::symlink_status(dir, ec))) scd_builds.push_back(PlanItem{dir, 0, true});
    }
  } else if (sheet.delete_cache) {
    const RomView variant = view_for_variant(*entry, sheet.target);
    built_dir = entry_dir(variant, layout_);
  }
  std::string error;
  // The same disc can be in the library with another BIOS: its installed copy of this package is the same file and stays.
  const bool shared = std::any_of(catalog_.entries().begin(), catalog_.entries().end(), [&](const LibraryEntry &o) { return &o != entry && o.find_patch(sheet.target) != nullptr; });
  if (!remove_patch(*entry, sheet.target, library_dir_, &error, shared)) { show_message("The mod could not be removed", {error}); return; }
  patch_refused_.erase(entry->id());
  patch_notices_[entry->id()] = "Mod removed. The original game is unchanged.";
  if (entry->platform_id == "sega-cd") { failures_.erase(entry->id()); diagnostics_.erase(entry->id()); scd_last_outcome_.erase(entry->id()); scd_build_notes_.erase(entry->id()); }
  if (!scd_builds.empty()) {
    Plan plan;
    plan.kind = PlanKind::superseded;
    plan.entry_ids = {entry->id()};
    plan.items = std::move(scd_builds);
    run_plan(plan);
  }
  if (!built_dir.empty()) {
    const std::string key = u8s(built_dir.filename());
    entry->builds.erase(std::remove_if(entry->builds.begin(), entry->builds.end(), [&](const BuildRecord &b) { return b.key == key && !b.variant.empty(); }), entry->builds.end());
    Plan plan;
    plan.kind = PlanKind::superseded;
    plan.entry_ids = {entry->id()};
    plan.items.push_back(PlanItem{built_dir, 0, true});
    run_plan(plan);   // the same validated executor as Storage: it refuses a folder that is busy, a link or anything outside the managed build folders
  }
  save_catalog();
  request_status_refresh();
  request_scan();
  trace("patch=removed");
  toast("Mod removed.");
}

void App::patch_install_from_sheet(const Modal &sheet) {
  if (!sheet.ids.empty()) {
    mod_carry_.erase(sheet.ids.front());
    if (sheet.carry_on && sheet.carry.any()) mod_carry_[sheet.ids.front()] = sheet.carry.from;
  }
  patch_install_confirmed(sheet.ids.empty() ? std::string() : sheet.ids.front(), u8s(patch_pending_), sheet.code_bearing);
}

void App::patch_modal_confirm() {
  const Modal m = modal_;
  if (m.kind == Modal::Kind::install_patch) {
    modal_ = Modal{};
    patch_install_from_sheet(m);
  } else if (m.kind == Modal::Kind::remove_patch) {
    modal_ = Modal{};
    patch_remove_confirmed(m);
  }
}

}  // namespace launcher
