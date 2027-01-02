// SEG-141-T001 (ADR 0326): the launcher library's persisted mod sets: the SHARED definition format and composition engine over really installed packages of one library game. No build, no window.
// Fabricated image and packages only.   launcher_mod_set_test <work-directory>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "library_catalog.hpp"
#include "patch_library.hpp"
#include "segarecomp/mod_set.hpp"
#include "segarecomp/sha256.hpp"

namespace fs = std::filesystem;
namespace mod = segarecomp::mod;
using namespace launcher;

namespace {
int failures = 0;
void expect(bool ok, const std::string &what) {
  if (!ok) { ++failures; std::cerr << "FAIL: " << what << '\n'; }
}
void spit(const fs::path &p, const std::vector<std::uint8_t> &bytes) {
  std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}
std::string slurp(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
// A data-only schema 3 package writing one byte of the all-zero fabricated image.
std::vector<std::uint8_t> package(const std::string &id, const std::string &sha, unsigned offset) {
  char line[64];
  std::snprintf(line, sizeof line, "rev-a u8 0x%08x 0x00 0x01\n", offset);
  const std::string text = line;
  const std::vector<std::uint8_t> edits(text.begin(), text.end());
  mod::Manifest m;
  m.id = id; m.version = "1.0.0"; m.name = id; m.platform = "genesis"; m.source_kind = "cartridge-image";
  m.revisions = {{"rev-a", sha, ""}};
  mod::Payload p;
  p.kind = "rom-edit-set"; p.path = "edits/main.edits"; p.size = edits.size(); p.sha256 = segarecomp::sha256_hex(edits); p.edits = 1;
  m.payloads = {p};
  return mod::pack_package(m, {{p.path, edits}});
}

// ADR 0435: Saturn mods that are on together. One is a data edit of a file of the disc, the others scripts; nothing here reads a disc.
std::vector<std::uint8_t> saturn_package(const std::string &id, const std::string &disc, bool script, std::uint64_t at = 0) {
  const std::string text = "function reset()\nend\n";
  const std::vector<std::uint8_t> bytes(text.begin(), text.end());
  mod::Manifest m;
  m.id = id; m.version = "1.0.0"; m.name = id; m.platform = "saturn"; m.source_kind = "disc-image";
  m.disc_identity = disc; m.bios_requirement = "digest"; m.bios_sha256s = {std::string(64, 'b')};
  mod::Payload p;
  p.size = bytes.size(); p.sha256 = segarecomp::sha256_hex(bytes);
  if (script) {
    p.kind = "luau-source"; p.path = "scripts/main.luau"; p.role = "script";
    m.capabilities = {"host.log"};
  } else {
    p.kind = "disc-extent-edit"; p.path = "disc/new.bin"; p.replacement = "inline"; p.iso_file = "/GAME.BIN;1"; p.disc_start = at; p.disc_length = bytes.size(); p.original_sha256 = std::string(64, 'c');
  }
  m.payloads = {p};
  return mod::pack_package(m, {{p.path, bytes}});
}

void saturn_sets(const fs::path &work, const fs::path &library) {
  Catalog catalog(library / "library.json");
  RomView rom;
  rom.platform_id = "saturn";
  rom.supported_platform = true;
  rom.sha256 = std::string(64, 'a');
  rom.path = work / "game.cue";
  LibraryEntry &entry = *catalog.import_rom(rom, 1).entry;
  std::vector<std::string> ids;
  const std::pair<const char *, std::vector<std::uint8_t>> packages[] = {{"text", saturn_package("text", entry.sha256, false)}, {"hud", saturn_package("hud", entry.sha256, true)},
                                                                         {"second-script", saturn_package("second-script", entry.sha256, true)}, {"same-place", saturn_package("same-place", entry.sha256, false, 4)}};
  for (const auto &[name, bytes] : packages) {
    spit(work / (std::string(name) + ".segapatch"), bytes);
    const PatchInstall installed = install_patch(entry, work / (std::string(name) + ".segapatch"), {}, library, 1);
    expect(installed.ok, std::string(name) + " installs: " + installed.error);
    ids.push_back(installed.identity);
  }
  expect(turn_on_mods(entry, {}, library).identity.empty() && turn_on_mods(entry, {ids[1]}, library).identity == ids[1] && entry.patches.size() == 4, "the original and one mod need no set");
  const ModsOn both = turn_on_mods(entry, {ids[1], ids[0]}, library), again = turn_on_mods(entry, {ids[0], ids[1]}, library);
  expect(both.ok && again.identity == both.identity && entry.patches.size() == 5 && entry.mod_count() == 4, "a set is the same whatever is turned on first: " + both.error);
  entry.selected_variant = both.identity;
  expect(entry.mods_on() == std::vector<std::string>({ids[0], ids[1]}) && entry.selected_patch()->name == "text + hud" && entry.selected_patch()->mod_trust == "luau", "the set says what is on");

  const RomView view = view_for_variant(entry, entry.selected_variant);
  expect(view.luau_mod() && view.luau_package.empty() && view.luau_members.size() == 2 && view.luau_members[0].identity == ids[0] && view.luau_members[1].package == patch_package_path(ids[1]), "the build gets both packages");

  expect(catalog.save(), "the library is stored");
  const std::string stored = slurp(catalog.file());
  expect(stored.find("\"mod_set\"") != std::string::npos, "the set is beside the mods");
  Catalog read(catalog.file());
  (void)read.load();
  const LibraryEntry *back = read.find("saturn", entry.sha256);
  expect(back != nullptr && back->selected_variant == both.identity && back->mods_on() == entry.mods_on(), "a stored set is on again");
  // A set that names a mod the library does not have is dropped, and the original plays.
  std::string broken = stored;
  broken.replace(broken.find(ids[1], broken.find("\"mod_set\"")), 64, std::string(64, 'd'));
  spit(library / "broken.json", {broken.begin(), broken.end()});
  Catalog other(library / "broken.json");
  (void)other.load();
  const LibraryEntry *left = other.find("saturn", entry.sha256);
  expect(left != nullptr && left->mod_count() == 4 && left->patches.size() == 4 && left->mods_on().empty(), "a set without one of its mods is not kept");

  const ModsOn scripts = turn_on_mods(entry, {ids[0], ids[1], ids[2]}, library), clash = turn_on_mods(entry, {ids[0], ids[3]}, library);
  expect(!scripts.ok && scripts.error.find("more than one of them runs") != std::string::npos, "two mods that run are refused: " + scripts.error);
  expect(!clash.ok && clash.error.find("cannot be on together") != std::string::npos, "two mods that edit one place are refused: " + clash.error);
  expect(entry.find_patch(both.identity) != nullptr && entry.patches.size() == 5, "a refusal changes nothing");
  expect(remove_patch(entry, ids[0], library) && entry.patches.size() == 3 && entry.selected_variant == ids[1], "what was on beside a removed mod stays on");
}
}  // namespace

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  const fs::path work = argv[1], library = work / "library", rom_path = work / "game.bin";
  fs::remove_all(work);
  fs::create_directories(library);
  const std::vector<std::uint8_t> rom(0x1000, 0);
  spit(rom_path, rom);
  LibraryEntry entry;
  entry.platform_id = "genesis";
  entry.sha256 = segarecomp::sha256_hex(rom);

  std::vector<std::string> ids;
  for (const auto &[name, offset] : {std::pair<const char *, unsigned>{"first", 0x400U}, {"second", 0x402U}, {"clash", 0x400U}}) {
    spit(work / (std::string(name) + ".segapatch"), package(name, entry.sha256, offset));
    const PatchInstall installed = install_patch(entry, work / (std::string(name) + ".segapatch"), rom_path, library, 1);
    expect(installed.ok, std::string(name) + " installs: " + installed.error);
    ids.push_back(installed.identity);
  }
  if (ids.size() != 3) return 1;

  const fs::path file = library / "mod-sets" / entry.sha256 / "pair.modset";
  const ModSet stored = store_mod_set(entry, "pair", {ids[1], ids[0]}, rom_path, library);
  std::vector<std::uint8_t> want = rom;
  want[0x400] = want[0x402] = 1;
  expect(stored.ok && stored.effective_sha256 == segarecomp::sha256_hex(want), "a disjoint set is stored and composes: " + stored.error);
  expect(slurp(file) == mod::serialize_set_definition({"genesis", {ids[1], ids[0]}}), "the launcher persists the shared definition format, in set order");
  const ModSet loaded = load_mod_set(entry, "pair", rom_path, library);
  expect(loaded.ok && loaded.definition == stored.definition && loaded.effective_sha256 == stored.effective_sha256, "it loads and verifies again: " + loaded.error);

  const std::string before = slurp(file);
  const ModSet clash = store_mod_set(entry, "pair", {ids[0], ids[2]}, rom_path, library);
  expect(!clash.ok && clash.violations.size() == 1 && clash.violations[0].code == "E_SET_EDIT_OVERLAP" && clash.error.find("\"first\"") != std::string::npos && clash.error.find("\"clash\"") != std::string::npos,
         "an overlapping set is refused naming both mods: " + clash.error);
  expect(clash.error.find("Two mods change the same bytes: ") != std::string::npos && clash.error.find("\n  Remove one of the two. Overlapping changes are never merged.") != std::string::npos,
         "the launcher words the class and the next step: " + clash.error);
  {   // SEG-141-T006: every composition class has its own launcher text; only an unknown class gets the generic one
    const launcher::ModSetClassText generic = launcher::mod_set_class_text("E_SOMETHING_ELSE");
    std::set<std::string> titles;
    const char *classes[] = {"E_SET_SIZE", "E_SET_DUPLICATE_MOD", "E_SET_PLATFORM", "E_SET_PLATFORM_UNSUPPORTED", "E_SET_MISSING_DEPENDENCY", "E_SET_VERSION_MISMATCH", "E_SET_INCOMPATIBLE", "E_SET_SOURCE", "E_SET_EDIT_OVERLAP",
                             "E_SET_BPS_CONFLICT", "E_SET_HOOK_SITE", "E_SET_HOOK_OWNER", "E_SET_HOOK_ANCHOR", "E_SET_HOOK_SITE_ID", "E_SET_GUEST_ADMISSION", "E_SET_HEADER_POLICY", "E_HEADER_FIELD_COLLISION", "E_EDIT_EXPECTED_MISMATCH",
                             "E_SET_PRESENTATION_CONFLICT", "E_SET_AUDIO_UNSUPPORTED", "E_SET_GEOMETRY_UNSUPPORTED", "E_SET_NATIVE_LINK", "E_NOT_APPROVED", "E_SET_VERSION", "E_SET_SYNTAX", "E_SET_UNKNOWN"};
    for (const char *code : classes) {
      const auto text = launcher::mod_set_class_text(code);
      expect(!text.title.empty() && !text.next.empty() && text.title != generic.title, std::string("a dedicated launcher text for ") + code);
      titles.insert(text.title);
    }
    expect(titles.size() == std::size(classes), "every class has a distinct title");
  }
  expect(slurp(file) == before, "a refused store leaves the stored definition untouched");
  expect(!store_mod_set(entry, "../escape", {ids[0]}, rom_path, library).ok && !store_mod_set(entry, "none", {}, rom_path, library).ok && !store_mod_set(entry, "twice", {ids[0], ids[0]}, rom_path, library).ok &&
             !store_mod_set(entry, "stranger", {std::string(64, 'f')}, rom_path, library).ok,
         "bad names, empty or repeated members and mods that are not installed are refused");
  expect(!fs::exists(library / "mod-sets" / "escape.modset"), "nothing is written outside the game's set folder");
  LibraryEntry sms = entry;
  sms.platform_id = "master-system";
  expect(!load_mod_set(sms, "pair", rom_path, library).ok, "the launcher offers mods for Genesis games only");

  spit(library / "patches" / (ids[0] + ".segapatch"), package("first", entry.sha256, 0x404));
  expect(!load_mod_set(entry, "pair", rom_path, library).ok, "a replaced stored package is never used");
  expect(remove_patch(entry, ids[0], library) && !load_mod_set(entry, "pair", rom_path, library).ok, "a removed member refuses the set: it never becomes a smaller set");

  saturn_sets(work, library);
  if (failures != 0) return 1;
  std::cout << "launcher_mod_set_test: ok\n";
  return 0;
}
