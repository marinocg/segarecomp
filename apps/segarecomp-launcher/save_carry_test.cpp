// ADR 0414: copying a player's saves, save states and options from an older version of a mod to a newer one. Synthetic identities and files only.
#include "save_carry.hpp"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

#include "launcher_core.hpp"
#include "ram_cartridge.hpp"
#include "saturn.hpp"
#include "sega_cd.hpp"
#include "sv_settings.h"
#include "sv_state_store.h"
extern "C" {
#include "scd_native_bram.h"
}

using namespace launcher;
namespace fs = std::filesystem;

static int failures = 0;
static void expect(bool ok, const std::string &what) {
  if (!ok) { ++failures; std::printf("FAIL %s\n", what.c_str()); }
}
static void spit(const fs::path &p, const std::string &text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}
static std::string slurp(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
static InstalledPatch version(char digit, const std::string &number, const std::string &id = "mod") {
  InstalledPatch p;
  p.identity = std::string(64, digit);
  p.id = id;
  p.version = number;
  p.name = "Mod";
  p.schema3 = true;
  p.mod_trust = "native";
  return p;
}
static std::string id_of(char digit) { return std::string(64, digit); }

int main() {
  const fs::path base = fs::temp_directory_path() / ("segarecomp-carry-" + std::to_string(std::random_device{}())), library = base / "library", settings = library / "viewer-settings.cfg";
#ifdef _WIN32
  _putenv_s("SEGARECOMP_LIBRARY_DIR", library.string().c_str());
#else
  setenv("SEGARECOMP_LIBRARY_DIR", library.string().c_str(), 1);
#endif
  const auto options = [&](const LibraryEntry &e, char digit) {
    char path[1200];
    expect(sv_patch_profile_path(settings.string().c_str(), e.platform_id.c_str(), e.sha256.c_str(), id_of(digit).c_str(), path, sizeof path) == 0, "the options file has a name");
    return fs::path(path);
  };

  // ---- Genesis: everything there is ----
  LibraryEntry game;
  game.platform_id = "genesis";
  game.sha256 = std::string(64, 'e');
  game.patches = {version('1', "1.0.0"), version('2', "1.1.0"), version('9', "9.0.0", "another-mod")};
  const auto dir = [&](char digit) { return game_save_dir(view_for_variant(game, id_of(digit))); };
  expect(dir('1') != dir('2') && dir('1').filename() == id_of('1'), "each version has its own folder");
  expect(!plan_save_carry(game, "mod", "1.1.0", id_of('2'), settings).any(), "nothing saved: nothing to offer");
  spit(dir('1') / "cartridge.srm", "battery");
  spit(dir('1') / "cartridge.srm.prev", "older battery");
  spit(dir('1') / "states" / "quick.sgstate", "quick");
  spit(dir('1') / "states" / "slot-3.sgstate", "three");
  spit(dir('1') / "states" / "auto.sgstate", "auto");
  spit(options(game, '1'), "widescreen = 1\n");
  SaveCarry plan = plan_save_carry(game, "mod", "1.1.0", id_of('2'), settings);
  expect(plan.any() && plan.from == id_of('1') && plan.version == "1.0.0" && plan.battery && plan.states == 2 && plan.options, "the older version's saves are found");
  expect(save_carry_text(plan) == "your saves, 2 save states and options", save_carry_text(plan));
  expect(!plan_save_carry(game, "mod", "0.9.0", id_of('3'), settings).any(), "going back to an older version offers nothing");
  expect(!plan_save_carry(game, "yet-another", "1.1.0", id_of('3'), settings).any(), "another mod's saves are never offered");
  expect(!plan_save_carry(game, "mod", "1.0.0", id_of('1'), settings).any(), "the same package offers nothing");

  SaveCarryResult done = carry_saves(game, id_of('1'), id_of('2'), settings);
  expect(!done.failed && done.copied.battery && done.copied.states == 2 && done.copied.options && done.copied.version == "1.0.0", "everything is copied");
  expect(slurp(dir('2') / "cartridge.srm") == "battery" && slurp(dir('2') / "states" / "quick.sgstate") == "quick" && slurp(dir('2') / "states" / "slot-3.sgstate") == "three" &&
             slurp(options(game, '2')) == "widescreen = 1\n", "byte for byte");
  expect(!fs::exists(dir('2') / "states" / "auto.sgstate") && !fs::exists(dir('2') / "cartridge.srm.prev"), "Resume and the previous generation stay with their version");
  expect(slurp(dir('1') / "cartridge.srm") == "battery" && slurp(dir('1') / "states" / "auto.sgstate") == "auto" && !fs::exists(dir('1') / "states" / SV_CARRIED_FILE), "the older version is only read");
  uint8_t from[SV_CARRIED_MAX][32];
  expect(sv_store_read_carried((dir('2') / "states").string().c_str(), from) == 1 && from[0][0] == 0x11, "the program can read where the states came from");
  for (const auto &f : fs::recursive_directory_iterator(library)) expect(f.path().extension() != ".carry", "no partial file is left: " + f.path().string());

  // nothing the newer version has is replaced
  spit(dir('2') / "cartridge.srm", "newer battery");
  spit(dir('2') / "states" / "quick.sgstate", "newer quick");
  fs::remove(dir('2') / "states" / "slot-3.sgstate");
  done = carry_saves(game, id_of('1'), id_of('2'), settings);
  expect(!done.failed && !done.copied.battery && done.copied.states == 1 && !done.copied.options, "only what is missing is copied");
  expect(slurp(dir('2') / "cartridge.srm") == "newer battery" && slurp(dir('2') / "states" / "quick.sgstate") == "newer quick", "newer saves stay");

  // the next update: the version that is on is offered, and the list names every version its states can come from
  game.patches.push_back(version('3', "1.2.0"));
  expect(plan_save_carry(game, "mod", "1.2.0", id_of('3'), settings).from == id_of('2'), "without a choice the newest version is offered");
  game.selected_variant = id_of('1');
  expect(plan_save_carry(game, "mod", "1.2.0", id_of('3'), settings).from == id_of('1'), "the version that is on comes first");
  done = carry_saves(game, id_of('2'), id_of('3'), settings);
  expect(done.copied.states == 2 && sv_store_read_carried((dir('3') / "states").string().c_str(), from) == 2 && from[0][0] == 0x22 && from[1][0] == 0x11, "the list goes back to the first version");
  done = carry_saves(game, id_of('3'), id_of('1'), settings);
  expect(slurp(dir('1') / "states" / SV_CARRIED_FILE).find(id_of('1')) == std::string::npos, "a version is never in its own list");
  expect(carry_saves(game, id_of('7'), id_of('3'), settings).failed && carry_saves(game, id_of('1'), id_of('7'), settings).failed, "a version that is not installed is refused");

  // what cannot be written is reported, and the rest is still copied
  game.patches.push_back(version('4', "1.3.0"));
  spit(dir('4') / "states", "a file where the folder must be");
  done = carry_saves(game, id_of('2'), id_of('4'), settings);
  expect(done.failed && done.copied.battery && done.copied.states == 0 && slurp(dir('4') / "cartridge.srm") == "newer battery", "a failure is reported");
#ifndef _WIN32
  spit(base / "secret", "elsewhere");
  game.patches.push_back(version('5', "1.0.5"));
  fs::create_directories(dir('5'));
  fs::create_symlink(base / "secret", dir('5') / "cartridge.srm");
  expect(!plan_save_carry(game, "mod", "1.0.6", id_of('6'), settings).from.empty() && !carry_saves(game, id_of('5'), id_of('3'), settings).copied.battery, "a link is not a save");
#endif

  // ---- a Sega CD game: both memories by their own rules ----
  LibraryEntry disc;
  disc.platform_id = "sega-cd";
  disc.sha256 = std::string(64, 'd');
  disc.patches = {version('1', "1.0.0"), version('2', "1.1.0")};
  const auto scd_dir = [&](char digit) { return scd_variant_dir(library, disc, id_of(digit)); };
  std::vector<std::uint8_t> medium = scd::formatted_backup_ram(), dirty(SCD_BRAM_MAX_BLOCKS);
  const std::string empty(medium.begin(), medium.end());
  spit(scd_dir('1') / "backup-ram.bin", empty);
  expect(!plan_save_carry(disc, "mod", "1.1.0", id_of('2'), settings).any(), "an empty memory is nothing to offer");
  ScdBramImage image{medium.data(), dirty.data(), SCD_BRAM_MAX_BLOCKS};
  const std::vector<std::uint8_t> payload(SCD_BRAM_BLOCK, 7);
  scd_bram_store(&image, scd_bram_append_start(&image), SCD_BRAM_MODE_PLAIN, payload.data());
  expect(scd_bram_append(&image, reinterpret_cast<const std::uint8_t *>("SAVE_ONE___"), SCD_BRAM_MODE_PLAIN, 1) == SCD_BRAM_OK, "fixture medium");
  const std::string saved(medium.begin(), medium.end());
  spit(scd_dir('1') / "backup-ram.bin", saved);
  spit(scd_dir('1') / "states" / "slot-1.sgstate", "one");
  spit(scd_dir('2') / "backup-ram.bin", empty);   // a memory the launcher formatted holds nothing to keep
  plan = plan_save_carry(disc, "mod", "1.1.0", id_of('2'), settings);
  expect(plan.battery && plan.states == 1 && !plan.options && save_carry_text(plan) == "your saves and save state", save_carry_text(plan));
  done = carry_saves(disc, id_of('1'), id_of('2'), settings);
  expect(!done.failed && done.copied.battery && done.copied.states == 1 && slurp(scd_dir('2') / "backup-ram.bin") == saved && slurp(scd_dir('2') / "states" / "slot-1.sgstate") == "one", "Sega CD saves are copied");

  // ---- Saturn: the backup memory; a state belongs to one build ----
  LibraryEntry saturn_game;
  saturn_game.platform_id = "saturn";
  saturn_game.sha256 = std::string(64, 'c');
  saturn_game.patches = {version('1', "1.0.0"), version('2', "1.1.0")};
  const fs::path sat = saturn::save_file(library, saturn_game.sha256, id_of('1'));
  spit(sat, "saturn");
  spit(sat.parent_path() / "states" / "slot-1.sgstate", "one");
  plan = plan_save_carry(saturn_game, "mod", "1.1.0", id_of('2'), settings);
  expect(plan.battery && plan.states == 0, "a Saturn state is not offered");
  expect(carry_saves(saturn_game, id_of('1'), id_of('2'), settings).copied.battery && slurp(saturn::save_file(library, saturn_game.sha256, id_of('2'))) == "saturn", "a Saturn save is copied");

  std::error_code ec;
  fs::remove_all(base, ec);
  if (failures == 0) std::printf("launcher_save_carry_test: ok\n");
  return failures == 0 ? 0 : 1;
}
