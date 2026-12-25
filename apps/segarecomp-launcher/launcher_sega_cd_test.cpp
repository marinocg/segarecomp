// SEG-078-T002 (ADR 0204): the launcher's Sega CD core - identity, the program's statement, verification, typed refusals, import, run arguments
// and outcomes - and the library catalog's Sega CD record (schema, byte-compatibility of existing libraries). No window, no product CLI, no
// compiler: a program double stands in for the generated viewer program. Every expected digest is computed in this file from the bytes it writes.
//
// usage: launcher_sega_cd_test <fake_scd_program>

#include "json_lite.hpp"
#include "launcher_core.hpp"
#include "library_catalog.hpp"
#include "patch_library.hpp"
#include "sega_cd.hpp"

#include "segarecomp/machine/sega_cd/firmware_profiles.hpp"
#include "segarecomp/mod_disc.hpp"
#include "segarecomp/mod.hpp"
#include "segarecomp/sha256.hpp"

extern "C" {
#include "scd_native_bram.h"
}

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>

namespace fs = std::filesystem;
using namespace launcher;

namespace {
int failures = 0;
void expect(bool ok, const std::string &what) {
  if (!ok) { ++failures; std::cerr << "FAIL: " << what << "\n"; }
}
std::string slurp(const fs::path &p) { std::ifstream in(p, std::ios::binary); std::ostringstream o; o << in.rdbuf(); return o.str(); }
void spit(const fs::path &p, const std::string &s) { fs::create_directories(p.parent_path()); std::ofstream(p, std::ios::binary) << s; }
std::string sha(const std::string &bytes) { return segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()}); }
std::string u8(const fs::path &p) { const auto t = p.u8string(); return std::string(reinterpret_cast<const char *>(t.data()), t.size()); }

// Project-authored bytes: stand-ins for a BIOS image and two disc files. They are NOT console data.
const std::string bios_bytes = std::string("SYNTHETIC BIOS-LIKE IMAGE FOR THE LAUNCHER TEST ") + std::string(4000, 'x');
std::string first_track(const std::string &region) {   // 3 characters at $1F0: the region field of a disc header
  std::string t = std::string("SYNTHETIC TRACK ONE ") + std::string(3000, '1');
  return t.replace(0x1F0, 3, region);
}
const std::string track1 = first_track("U  ");
const std::string track2 = std::string("SYNTHETIC TRACK TWO ") + std::string(5000, '2');

std::string statement(bool viewer, int abi, const std::string &bios_digest, std::uint64_t bios_size, const std::string &name1 = "Game (Track 1).bin",
                      const std::string &digest1 = {}, const std::string &profile = "bios_image") {
  std::ostringstream o;
  o << "{\"describe\":1,\"runtime_abi\":" << abi << ",\"profile\":\"" << profile << "\",\"viewer\":" << (viewer ? "true" : "false")
    << ",\"program_identity\":\"" << std::string(64, '7') << "\",\"disc_identity\":\"" << std::string(64, '8') << "\",\"bios\":{\"size\":" << bios_size
    << ",\"sha256\":\"" << bios_digest << "\"},\"disc_files\":[{\"name\":\"" << name1 << "\",\"size\":" << track1.size() << ",\"sha256\":\""
    << (digest1.empty() ? sha(track1) : digest1) << "\"},{\"name\":\"Game (Track 2).bin\",\"size\":" << track2.size() << ",\"sha256\":\"" << sha(track2)
    << "\"}]}\n";
  return o.str();
}

// A path as it appears inside a JSON string (a Windows path has backslashes to escape).
std::string json_escaped(const std::string &text) {
  std::string out;
  for (const char c : text) {
    if (c == '\\' || c == '"') out.push_back('\\');
    out.push_back(c);
  }
  return out;
}

struct Fixture {
  fs::path dir, bios, cue, program;
  explicit Fixture(const fs::path &base, const fs::path &fake_program, const std::string &name = "fx") {
    dir = base / name;
    fs::remove_all(dir);
    fs::create_directories(dir / "disc");
    bios = dir / "bios.bin";
    cue = dir / "disc" / "Game.cue";
    #if defined(_WIN32)
    program = dir / "prog" / "game-viewer.exe";  // a program double must be an executable name to be started
#else
    program = dir / "prog" / "game-viewer";
#endif
    spit(bios, bios_bytes);
    spit(cue, "FILE \"Game (Track 1).bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\nFILE \"Game (Track 2).bin\" BINARY\n  TRACK 02 AUDIO\n    INDEX 01 00:00:00\n");
    spit(dir / "disc" / "Game (Track 1).bin", track1);
    spit(dir / "disc" / "Game (Track 2).bin", track2);
    fs::create_directories(program.parent_path());
    fs::copy_file(fake_program, program, fs::copy_options::overwrite_existing);
    describe(statement(true, scd::supported_runtime_abi, sha(bios_bytes), bios_bytes.size()));
  }
  void describe(const std::string &text) const { spit(fs::path(program).concat(".describe"), text); }
};

std::string library_fixture() {  // a library written by the release BEFORE Sega CD existed (Genesis + Master System), byte for byte
  return R"JSON({
  "schema": 1,
  "games": [
    {
      "platform": "genesis",
      "sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
      "detected_title": "Fictional Genesis Game",
      "display_title": "Renamed Genesis",
      "rom_paths": [
        "/roms/Sonic Fictional.md"
      ],
      "rom_path_unknown": false,
      "mapper": "",
      "mapper_manifest_sha256": "",
      "aot_policy": "compatibility",
      "aot_model": "gen2",
      "hint_alias_discovery": true,
      "region": "japan",
      "cover": "",
      "favorite": true,
      "archived": false,
      "added_at": 1700000000,
      "last_built_at": 1700000100,
      "last_played_at": 1700000200,
      "last_run": "clean",
      "last_exit_code": 0,
      "current_build_key": "cccccccccccccccccccccccccccccccc",
      "builds": [
        {
          "key": "cccccccccccccccccccccccccccccccc",
          "built_at": 1700000100,
          "mode": "compatibility",
          "version": "0.9.0",
          "toolchain": "zig 0.15.2"
        }
      ]
    },
    {
      "platform": "master-system",
      "sha256": "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb",
      "detected_title": "Fictional SMS Game",
      "display_title": "",
      "rom_paths": [
        "/roms/Fictional.sms",
        "/other/Fictional.sms"
      ],
      "rom_path_unknown": false,
      "mapper": "sega",
      "mapper_manifest_sha256": "",
      "aot_policy": "optimized",
      "aot_model": "v1",
      "hint_alias_discovery": false,
      "region": "usa",
      "cover": "",
      "favorite": false,
      "archived": false,
      "added_at": 1700000300,
      "last_built_at": 0,
      "last_played_at": 0,
      "last_run": "",
      "last_exit_code": 0,
      "current_build_key": "",
      "builds": []
    }
  ]
}
)JSON";
}

void test_identity_and_hash(const fs::path &base) {
  // printf 'segarecomp-sega-cd-entry-1\nbios aaaa...\ncue bbbb...\n' | sha256sum
  expect(scd::entry_identity(std::string(64, 'a'), std::string(64, 'b')) == "5fc131bcc07e42dbfc45af306036dca12adbb7c906ed2e48ce10ee864a57a83d", "entry identity is the documented digest");
  expect(scd::entry_identity(std::string(64, 'a'), std::string(64, 'c')) != scd::entry_identity(std::string(64, 'a'), std::string(64, 'b')), "a different CUE is a different game");
  expect(scd::entry_identity(std::string(64, 'c'), std::string(64, 'b')) != scd::entry_identity(std::string(64, 'a'), std::string(64, 'b')), "a different BIOS is a different game");
  spit(base / "abc.bin", "abc");
  const scd::Digest d = scd::hash_file(base / "abc.bin", 100);
  expect(d.ok && d.size == 3 && d.sha256 == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "SHA-256 of 'abc' (FIPS 180-4 vector)");
  expect(!scd::hash_file(base / "abc.bin", 2).ok && scd::hash_file(base / "abc.bin", 2).error == "too_large", "a file above the limit is refused before reading");
  expect(scd::hash_file(base / "none.bin", 100).error == "missing", "a missing file is reported as missing");
  std::atomic<std::uint64_t> done{0};
  std::atomic<bool> cancel{true};
  expect(scd::hash_file(base / "abc.bin", 100, &done, &cancel).error == "cancelled", "a cancelled hash stops before reading");
}

void test_claims() {
  const std::string good = statement(true, 1, std::string(64, 'a'), 128);
  const scd::Claims c = scd::parse_claims(good);
  expect(c.refusal == scd::Refusal::none && c.viewer && c.runtime_abi == 1 && c.disc_files.size() == 2 && c.disc_files[0].name == "Game (Track 1).bin" && c.bios_size == 128,
         "a well-formed statement parses");
  const auto bad = [&](const std::string &text, const std::string &why) { expect(scd::parse_claims(text).refusal == scd::Refusal::program_unverifiable, "unverifiable: " + why); };
  bad("", "empty");
  bad("not json", "not json");
  bad(std::string(9000, ' '), "oversized");
  bad("{\"describe\":2}", "unknown statement version");
  bad("[]", "not an object");
  std::string t = good;
  t.replace(t.find("\"viewer\":true,"), 14, "");
  bad(t, "missing viewer flag");
  t = good; t.replace(t.find(std::string(64, '7')), 64, "xyz");
  bad(t, "malformed program identity");
  t = good; t.replace(t.find("Game (Track 1).bin"), 18, "../Game (Track 1)");
  bad(t, "a directory in a file name");
  t = good; t.replace(t.find("Game (Track 1).bin"), 18, "Game (Track 2).bin");
  bad(t, "a duplicate file name");
  t = good; t.replace(t.find("\"bios_image\""), 11, "\"synthetic\"");
  expect(scd::parse_claims(t).refusal == scd::Refusal::program_unverifiable, "a BIOS-image statement without profile bios_image is not accepted as BIOS-less synthetic");
  bad(statement(true, 1, std::string(64, 'a'), 0), "a zero-size BIOS");
  bad(statement(true, 1, std::string(63, 'a'), 128), "a short BIOS digest");
  bad(statement(true, 1, std::string(64, 'a'), 0x20001), "a BIOS larger than the limit");
  std::string many = "{\"describe\":1,\"runtime_abi\":1,\"profile\":\"bios_image\",\"viewer\":true,\"program_identity\":\"" + std::string(64, '7') + "\",\"disc_identity\":\"" +
                     std::string(64, '8') + "\",\"bios\":{\"size\":4,\"sha256\":\"" + std::string(64, 'a') + "\"},\"disc_files\":[";
  for (int i = 0; i < 9; ++i) many += std::string(i ? "," : "") + "{\"name\":\"f" + std::to_string(i) + "\",\"size\":1,\"sha256\":\"" + std::string(64, 'b') + "\"}";
  many += "]}";
  bad(many, "more than eight disc files");
}

scd::EntryRecord imported(const Fixture &f, scd::ImportResult *out = nullptr) {
  scd::ImportRequest req;
  req.bios = f.bios;
  req.cue = f.cue;
  req.program = f.program;
  scd::ImportResult r = scd::import_entry(req);
  if (out != nullptr) *out = r;
  return r.record;
}

void test_import_and_status(const fs::path &base, const fs::path &fake) {
  Fixture f(base, fake);
  scd::ImportResult res;
  const scd::EntryRecord rec = imported(f, &res);
  expect(res.refusal == scd::Refusal::none && res.program_attached && res.title == "Game", "import: a coherent BIOS, disc and program are accepted (" + res.detail + ")");
  expect(rec.bios_sha256 == sha(bios_bytes) && rec.bios_size == bios_bytes.size() && rec.cue_sha256 == sha(slurp(f.cue)), "import: the BIOS and CUE digests are the measured ones");
  expect(rec.disc_verified && rec.disc_files.size() == 2 && rec.program.sha256 == sha(slurp(f.program)) && rec.program.viewer, "import: disc digests measured, program hashed, viewer variant");
  expect(scd::quick_status(rec).state == scd::State::ready, "status: ready to play");

  // no program: the entry exists, the automatic build is unsupported
  scd::ImportRequest only;
  only.bios = f.bios; only.cue = f.cue;
  const scd::ImportResult bare = scd::import_entry(only);
  expect(bare.refusal == scd::Refusal::none && !bare.program_attached && scd::quick_status(bare.record).state == scd::State::no_program, "no program: state no_program");
  expect(std::string(scd::code(scd::Refusal::unsupported_build)) == "unsupported_build" && scd::message(scd::Refusal::unsupported_build).find("Import a verified program") != std::string::npos,
         "the unsupported automatic build is a stable typed state with an actionable message");

  // inputs not configured
  scd::EntryRecord blank;
  expect(scd::quick_status(blank).state == scd::State::inputs_not_configured && scd::quick_status(blank).refusal == scd::Refusal::inputs_missing, "inputs not configured");
  scd::ImportRequest no_bios;
  no_bios.cue = f.cue;
  expect(scd::import_entry(no_bios).refusal == scd::Refusal::inputs_missing, "import without a BIOS is refused");
  scd::ImportRequest missing;
  missing.bios = f.dir / "nope.bin"; missing.cue = f.cue;
  expect(scd::import_entry(missing).refusal == scd::Refusal::bios_missing, "import with a missing BIOS file is refused");
  spit(f.dir / "huge.bin", std::string(0x20001, 'h'));
  missing.bios = f.dir / "huge.bin";
  expect(scd::import_entry(missing).refusal == scd::Refusal::bios_too_large, "import with an oversized BIOS is refused before hashing");
  scd::ImportRequest bad_cue;
  bad_cue.bios = f.bios; bad_cue.cue = f.dir / "nope.cue";
  expect(scd::import_entry(bad_cue).refusal == scd::Refusal::cue_missing, "import with a missing CUE is refused");
  spit(f.dir / "big.cue", std::string(70000, 'c'));
  bad_cue.cue = f.dir / "big.cue";
  expect(scd::import_entry(bad_cue).refusal == scd::Refusal::cue_changed, "a CUE file above 64 KiB is not a CUE sheet");

  {  // the BIOS file changed (mismatched), then missing (inputs not configured)
    scd::EntryRecord r = rec;
    spit(f.bios, bios_bytes + "!");
    expect(scd::quick_status(r).state == scd::State::mismatched && scd::quick_status(r).refusal == scd::Refusal::bios_changed, "a changed BIOS file is mismatched");
    fs::remove(f.bios);
    expect(scd::quick_status(r).state == scd::State::inputs_not_configured && scd::quick_status(r).refusal == scd::Refusal::bios_missing, "a moved BIOS file is inputs not configured");
    spit(f.bios, bios_bytes);
  }
  {  // disc files
    scd::EntryRecord r = rec;
    fs::rename(f.dir / "disc" / "Game (Track 2).bin", f.dir / "disc" / "moved.bin");
    expect(scd::quick_status(r).state == scd::State::inputs_not_configured && scd::quick_status(r).refusal == scd::Refusal::disc_file_missing, "a missing disc file is inputs not configured");
    fs::rename(f.dir / "disc" / "moved.bin", f.dir / "disc" / "Game (Track 2).bin");
    spit(f.dir / "disc" / "Game (Track 2).bin", track2 + "x");
    expect(scd::quick_status(r).state == scd::State::mismatched && scd::quick_status(r).refusal == scd::Refusal::disc_file_size_mismatch, "a disc file of another size is mismatched");
    std::string same_size = track2;
    same_size[100] = '!';
    spit(f.dir / "disc" / "Game (Track 2).bin", same_size);
    expect(scd::quick_status(r).state == scd::State::ready, "status: a same-size change is not seen by the quick check ...");
    const scd::Plan plan = scd::prepare_launch(r, true);
    expect(plan.status.state == scd::State::mismatched && plan.status.refusal == scd::Refusal::disc_file_changed, "... but the full check measures the digest: disc_file_changed");
    expect(scd::prepare_launch(r, false).status.state == scd::State::ready, "the launch check without digests still passes (the program re-verifies every file itself)");
    spit(f.dir / "disc" / "Game (Track 2).bin", track2);
    expect(scd::prepare_launch(r, true).status.state == scd::State::ready, "the restored disc passes the full check");
  }
  {  // the program: changed bytes, touched, missing
    scd::EntryRecord r = rec;
    const std::string original = slurp(f.program);
    const auto old_time = fs::last_write_time(f.program);
    spit(f.program, original + " ");
    expect(scd::quick_status(r).state == scd::State::stale && scd::quick_status(r).refusal == scd::Refusal::program_changed, "a changed program is stale");
    expect(scd::prepare_launch(r, false).status.refusal == scd::Refusal::program_changed, "the full check refuses a program whose SHA-256 differs");
    spit(f.program, original);
    fs::last_write_time(f.program, old_time + std::chrono::hours(5));
    expect(scd::quick_status(r).state == scd::State::stale, "a touched program is stale at the quick check ...");
    const scd::Plan plan = scd::prepare_launch(r, false);
    expect(plan.status.state == scd::State::ready && plan.program_mtime != r.program.mtime, "... and ready after the full check: the hash is the authority, the new stamp is handed back");
    fs::remove(f.program);
    expect(scd::quick_status(r).refusal == scd::Refusal::program_file_missing && scd::quick_status(r).state == scd::State::stale, "a removed program is stale");
    fs::copy_file(fake, f.program, fs::copy_options::overwrite_existing);
    fs::last_write_time(f.program, old_time);
  }
}

void test_claims_against_files(const fs::path &base, const fs::path &fake) {
  Fixture f(base, fake, "claims");
  const scd::EntryRecord rec = imported(f);
  const std::string bios_digest = sha(bios_bytes);
  const auto try_statement = [&](const std::string &text, const std::string &what, scd::Refusal want) {
    f.describe(text);
    const scd::Plan plan = scd::prepare_launch(rec, true);
    expect(plan.status.refusal == want, what + " (got " + scd::code(plan.status.refusal) + ")");
    scd::ImportRequest req;
    req.bios = f.bios; req.cue = f.cue; req.program = f.program;
    const scd::ImportResult res = scd::import_entry(req);
    expect(!res.program_attached && res.refusal == want, what + ": the same refusal at import, the entry itself is still created");
    return plan;
  };
  try_statement(statement(false, 1, bios_digest, bios_bytes.size()), "a headless-only program", scd::Refusal::program_headless_only);
  expect(scd::prepare_launch(rec, false).status.state == scd::State::headless_only, "headless-only state");
  try_statement(statement(true, 2, bios_digest, bios_bytes.size()), "another runtime contract", scd::Refusal::program_abi_unsupported);
  try_statement(statement(true, 1, std::string(64, 'e'), bios_bytes.size()), "built for another BIOS", scd::Refusal::program_bios_mismatch);
  expect(scd::prepare_launch(rec, false).status.state == scd::State::mismatched, "other-BIOS state is mismatched");
  try_statement(statement(true, 1, bios_digest, bios_bytes.size() + 1), "another BIOS size", scd::Refusal::program_bios_mismatch);
  try_statement(statement(true, 1, bios_digest, bios_bytes.size(), "Other (Track 1).bin"), "a disc file not next to the CUE", scd::Refusal::disc_file_missing);
  try_statement(statement(true, 1, bios_digest, bios_bytes.size(), "Game (Track 1).bin", std::string(64, 'd')), "a disc file with another digest", scd::Refusal::disc_file_changed);
  try_statement(statement(true, 1, bios_digest, bios_bytes.size(), "Game (Track 1).bin", {}, "synthetic"), "a synthetic-profile program", scd::Refusal::program_bios_mismatch);
  try_statement("garbage that is not a statement", "an unparsable statement", scd::Refusal::program_unverifiable);
  fs::remove(fs::path(f.program).concat(".describe"));
  try_statement("", "an older program that rejects --describe", scd::Refusal::program_unverifiable);
  expect(!scd::prepare_launch(rec, false).status.detail.empty(), "an unverifiable program says why");
  f.describe(statement(true, 1, bios_digest, bios_bytes.size()));
  // identity drift: the same file now states a different build identity than the one verified at import
  scd::EntryRecord drift = rec;
  drift.program.program_identity = std::string(64, '1');
  expect(scd::prepare_launch(drift, false).status.refusal == scd::Refusal::program_changed, "a program whose identity differs from the verified one is refused");
  // describe that never answers, and garbage on stdout
  SDL_setenv_unsafe("FAKE_SCD_MODE", "garbage", 1);
  expect(scd::describe_program(f.program).refusal == scd::Refusal::program_unverifiable, "a program printing nonsense is unverifiable");
  SDL_setenv_unsafe("FAKE_SCD_MODE", "hang", 1);
  const Uint64 started = SDL_GetTicks();
  const scd::Claims hung = scd::describe_program(f.program, 400);
  expect(hung.refusal == scd::Refusal::program_unverifiable && SDL_GetTicks() - started < 10000, "a program that never answers is cut off by the time limit and unverifiable");
  SDL_unsetenv_unsafe("FAKE_SCD_MODE");

  {  // replacing the program of a verified disc by one built for different files
    scd::EntryRecord r = rec;
    Fixture g(base, fake, "other");
    g.describe(statement(true, 1, bios_digest, bios_bytes.size()));
    // the other disc's table (renamed track) is checked against r's verified table before any file is read
    const std::string text = statement(true, 1, bios_digest, bios_bytes.size(), "Game (Track 1).bin", sha("different"));
    g.describe(text);
    r.cue_path = u8(g.cue); r.bios_path = u8(g.bios);
    const scd::ImportResult res = scd::attach_program(r, g.program);
    expect(!res.program_attached && res.refusal == scd::Refusal::program_disc_mismatch, "a program built for another disc than the verified one is program_disc_mismatch");
  }
}

void test_run_arguments_and_outcomes(const fs::path &base, const fs::path &fake) {
  Fixture f(base, fake, "run");
  const scd::EntryRecord rec = imported(f);
  const scd::Plan plan = scd::prepare_launch(rec, true);
  expect(plan.status.state == scd::State::ready, "run: ready");
  scd::RunOptions opt;
  opt.report = base / "r.json";
  opt.backup_ram = base / "bram.bin";
  auto args = scd::run_arguments(plan, opt);
  expect(args.size() == 10 && args[6] == "--backup-ram" && args[7] == u8(opt.backup_ram) && args[8] == "--report" && args[9] == u8(opt.report), "run arguments: the formatted backup RAM is passed");
  opt.until_tick = 12345;
  args = scd::run_arguments(plan, opt);
  expect(std::find(args.begin(), args.end(), "--until-tick") != args.end() && *(std::find(args.begin(), args.end(), "--until-tick") + 1) == "12345", "a replay without a window is given its end tick");
  opt.until_tick = 0;
  spit(base / "end.txt", "segarecomp-input-script 1\n1000000 1 press UP\n2000000 1 release UP\n");
  expect(scd::replay_end_tick(base / "end.txt", 10) == 2000000 + 10 * UINT64_C(448020000000) && scd::replay_end_tick(base / "none.txt", 1) == UINT64_C(55929000000) + UINT64_C(448020000000),
         "the end tick of a replay is its last event plus the margin (the first onset plus the margin without events)");
  opt.backup_ram.clear();
  args = scd::run_arguments(plan, opt);
  expect(args.size() == 8 && args[0] == "--disc-dir" && args[1] == u8(f.dir / "disc") && args[2] == "--bios" && args[3] == u8(f.bios) && args[4] == "--instruction-budget" &&
             args[5] == std::to_string(1ULL << 50U) && args[6] == "--report" && args[7] == u8(opt.report),
         "run arguments: disc directory beside the CUE, BIOS, a finite budget, the report");
  opt.record_to = base / "rec.txt";
  args = scd::run_arguments(plan, opt);
  expect(args.size() == 10 && args[8] == "--record-input" && args[9] == u8(opt.record_to), "recording adds --record-input");
  opt.record_to.clear();
  opt.replay_from = base / "rec.txt";
  args = scd::run_arguments(plan, opt);
  expect(args.size() == 10 && args[8] == "--input-script" && args[9] == u8(opt.replay_from), "replay adds --input-script and no recording");
  opt.record_to = base / "other.txt";
  args = scd::run_arguments(plan, opt);
  expect(args.size() == 10 && args[8] == "--record-input", "recording wins when both are given (never a replay that records)");

  spit(base / "stop.json", R"({"result":"stopped","stop":{"class":"entry_not_compiled","cpu":0,"pc":1},"input":{"events":3},"live":{"outcome":"machine_stop","frames":120,"presented":119}})");
  scd::Outcome o = scd::read_outcome(base / "stop.json", 10);
  expect(o.report_read && o.stop_class == "entry_not_compiled" && o.frames == 120 && o.presented == 119 && o.input_events == 3, "outcome: the typed stop class and the counters are read from the report");
  expect(scd::describe_outcome(o).find("entry_not_compiled") != std::string::npos && scd::describe_outcome(o).find("Typed execution stop") != std::string::npos, "outcome text names the typed stop");
  spit(base / "quit.json", R"({"result":"deadline","live":{"outcome":"quit","frames":9,"presented":8}})");
  o = scd::read_outcome(base / "quit.json", 0);
  expect(scd::describe_outcome(o) == "Closed." && !scd::is_refusal_exit(0), "outcome: the user closing the viewer is Closed");
  for (int code : {20, 21, 22, 23, 24, 25, 26, 27, 28}) expect(scd::is_refusal_exit(code) && !scd::describe_outcome(scd::read_outcome({}, code)).empty(), "typed exit " + std::to_string(code) + " has a plain message");
  expect(!scd::is_refusal_exit(10) && !scd::is_refusal_exit(11) && !scd::is_refusal_exit(19) && !scd::is_refusal_exit(29), "stops and budgets are not refusals");
  expect(scd::describe_outcome(scd::read_outcome({}, 139)).find("139") != std::string::npos, "an unknown status is shown as it is");
  spit(base / "bad.json", "{{{");
  expect(!scd::read_outcome(base / "bad.json", 0).report_read, "a damaged report is not trusted");
}

void test_backup_ram(const fs::path &base) {
  const std::vector<std::uint8_t> image = scd::formatted_backup_ram();
  const std::string text(image.begin(), image.end());
  // tools/sega_cd_backup_ram.py formatted_empty(): SHA-256 of the 8 KiB image, computed there from the same published layout
  expect(image.size() == 8192 && sha(text) == "92e9da5c5773baa515ca0f87742eaa8ba8f89167e2d83da4e06fde8dbedf5652", "the formatted backup RAM image is the documented one (8 KiB, SHA-256 of tools/sega_cd_backup_ram.py's image)");
  expect(std::all_of(image.begin(), image.end() - 64, [](std::uint8_t b) { return b == 0; }) && text.substr(8192 - 16) == "RAM_CARTRIDGE___" && text.substr(8192 - 64, 11) == std::string(11, '_'),
         "it is zero except its last 64 bytes: the volume name, the free-block counts and the format signatures");
  const fs::path file = base / "bram" / "backup-ram.bin";
  expect(scd::ensure_backup_ram(file) == scd::BackupStatus::created && slurp(file) == text, "ensure_backup_ram creates the formatted image for a new game (and its folder)");
  expect(!fs::exists(fs::path(file).concat(".tmp")), "no temporary file is left behind");
  expect(scd::ensure_backup_ram(file) == scd::BackupStatus::ok && slurp(file) == text, "an existing formatted image is accepted as it is");
}

std::string save_bytes(unsigned seed) {  // 8 KiB of project-authored bytes, not a valid-looking format
  std::string s(8192, '\0');
  for (std::size_t i = 0; i < s.size(); ++i) s[i] = static_cast<char>((i * 31U + seed * 17U + (i >> 7)) & 0xFFU);
  return s;
}

void test_backup_persistence(const fs::path &base, const fs::path &fake) {
  const std::vector<std::uint8_t> formatted_image = scd::formatted_backup_ram();
  const std::string formatted(formatted_image.begin(), formatted_image.end());
  const fs::path dir = base / "save" / "gameA";
  // 1-3. an existing valid-length save is loaded unchanged whatever it contains (including all zero and not formatted); the contract's save is never reformatted
  for (const std::string &content : {save_bytes(1), std::string(8192, '\0'), std::string(8192, '\xFF')}) {
    spit(dir / "backup-ram.bin", content);
    scd::RunOptions o;
    expect(scd::prepare_backup_ram(o, dir, true) == scd::BackupStatus::ok && slurp(dir / "backup-ram.bin") == content, "an existing 8 KiB save is loaded unchanged");
    expect(o.backup_ram == dir / "backup-ram.bin" && o.backup_ram_out == dir / "backup-ram.next", "a persistent run reads the save and exports to a candidate beside it");
  }
  // 4. invalid length / unreadable: an error, never a silent replacement, and no candidate is requested
  for (const std::string &content : {std::string("changed"), std::string(), save_bytes(2) + "x", save_bytes(2).substr(0, 8191)}) {
    spit(dir / "backup-ram.bin", content);
    scd::RunOptions o;
    expect(scd::prepare_backup_ram(o, dir, true) == scd::BackupStatus::wrong_size && slurp(dir / "backup-ram.bin") == content && o.backup_ram_out.empty(),
           "a save of the wrong length is reported and kept byte for byte");
    expect(!scd::describe_backup(scd::BackupStatus::wrong_size).empty(), "the wrong-length error has a message");
  }
  fs::remove(dir / "backup-ram.bin");
  fs::create_directories(dir / "backup-ram.bin");
  { scd::RunOptions o; expect(scd::prepare_backup_ram(o, dir, true) == scd::BackupStatus::unreadable && fs::is_directory(dir / "backup-ram.bin"), "a save that is not a regular file is unreadable and untouched"); }
  fs::remove(dir / "backup-ram.bin");
  spit(base / "save" / "afile", "x");
  { scd::RunOptions o; expect(scd::prepare_backup_ram(o, base / "save" / "afile" / "sub", true) == scd::BackupStatus::not_writable, "an unwritable destination is reported (a missing save cannot be created)"); }
  // 3. a missing save is created with the formatter
  { scd::RunOptions o; expect(scd::prepare_backup_ram(o, dir, true) == scd::BackupStatus::created && slurp(dir / "backup-ram.bin") == formatted, "a new game starts from the formatted image"); }

  // run arguments: the candidate is passed only with an input
  {
    Fixture f(base, fake, "savearg");
    const scd::EntryRecord rec = imported(f);
    const scd::Plan plan = scd::prepare_launch(rec, true);
    scd::RunOptions o;
    expect(scd::prepare_backup_ram(o, dir, true) == scd::BackupStatus::ok, "prepare for the arguments");
    const auto args = scd::run_arguments(plan, o);
    const auto at = std::find(args.begin(), args.end(), "--backup-ram-out");
    expect(at != args.end() && *(at + 1) == u8(dir / "backup-ram.next") && std::find(args.begin(), args.end(), "--backup-ram") < at, "a persistent run requests --backup-ram-out beside --backup-ram");
    scd::RunOptions r;
    expect(scd::prepare_backup_ram(r, dir, false) == scd::BackupStatus::created, "a replay prepares its scratch image");
    const auto rargs = scd::run_arguments(plan, r);
    expect(std::find(rargs.begin(), rargs.end(), "--backup-ram-out") == rargs.end() && r.backup_ram == dir / "replay-backup-ram.bin", "a replay never exports and never reads the save");
  }

  // 5-7. normal play persists; repeated cycles; the previous generation is kept
  const std::string first = save_bytes(3), second = save_bytes(4);
  { scd::RunOptions o; expect(scd::prepare_backup_ram(o, dir, true) == scd::BackupStatus::ok, "cycle 1: the canonical save exists"); spit(o.backup_ram_out, first);
    expect(scd::commit_backup_ram(o.backup_ram, o.backup_ram_out) == scd::CommitStatus::committed && slurp(dir / "backup-ram.bin") == first && !fs::exists(o.backup_ram_out), "cycle 1: the candidate replaces the save and is consumed");
    expect(slurp(fs::path(dir / "backup-ram.bin").concat(".prev")) == formatted, "the previous generation is kept"); }
  { scd::RunOptions o; expect(scd::prepare_backup_ram(o, dir, true) == scd::BackupStatus::ok && slurp(dir / "backup-ram.bin") == first, "cycle 2 starts from the persisted save"); spit(o.backup_ram_out, second);
    expect(scd::commit_backup_ram(o.backup_ram, o.backup_ram_out) == scd::CommitStatus::committed && slurp(dir / "backup-ram.bin") == second && slurp(fs::path(dir / "backup-ram.bin").concat(".prev")) == first, "cycle 2: committed, one generation behind"); }
  // 7. failed candidate validation / no candidate / failed replacement: the last valid save survives
  { scd::RunOptions o; (void)scd::prepare_backup_ram(o, dir, true);
    expect(scd::commit_backup_ram(o.backup_ram, o.backup_ram_out) == scd::CommitStatus::no_candidate && slurp(dir / "backup-ram.bin") == second, "no candidate: the save is untouched");
    spit(o.backup_ram_out, second.substr(0, 4000));
    expect(scd::commit_backup_ram(o.backup_ram, o.backup_ram_out) == scd::CommitStatus::invalid_candidate && slurp(dir / "backup-ram.bin") == second && !fs::exists(o.backup_ram_out), "a truncated candidate is refused, discarded, and the save survives");
    spit(o.backup_ram_out, std::string());
    expect(scd::commit_backup_ram(o.backup_ram, o.backup_ram_out) == scd::CommitStatus::invalid_candidate && slurp(dir / "backup-ram.bin") == second, "an empty candidate is refused");
    fs::create_directories(o.backup_ram_out);
    expect(scd::commit_backup_ram(o.backup_ram, o.backup_ram_out) == scd::CommitStatus::no_candidate && slurp(dir / "backup-ram.bin") == second, "a candidate that is not a regular file is refused");
    fs::remove_all(o.backup_ram_out); }
  { const fs::path blocked = base / "save" / "blocked";  // the replacement itself fails: the target is a non-empty directory
    fs::create_directories(blocked / "backup-ram.bin" / "x");
    spit(blocked / "backup-ram.next", save_bytes(5));
    expect(scd::commit_backup_ram(blocked / "backup-ram.bin", blocked / "backup-ram.next") == scd::CommitStatus::replace_failed && fs::is_directory(blocked / "backup-ram.bin" / "x"), "a failed replacement is reported and changes nothing"); }
  // a stale candidate from a crashed earlier run is never taken for this run's
  { spit(dir / "backup-ram.next", save_bytes(6)); scd::RunOptions o; (void)scd::prepare_backup_ram(o, dir, true); expect(!fs::exists(dir / "backup-ram.next") && slurp(dir / "backup-ram.bin") == second, "a stale candidate is removed before the run"); }
  // atomic writer: failing leaves the previous file
  { const fs::path f = base / "save" / "atomic.bin"; spit(f, "old"); fs::create_directories(fs::path(f).concat(".tmp"));
    expect(!scd::write_file_atomic(f, {1, 2, 3}) && slurp(f) == "old", "a write that cannot start leaves the previous file"); fs::remove_all(fs::path(f).concat(".tmp"));
    expect(scd::write_file_atomic(f, {1, 2, 3}) && slurp(f) == std::string("\1\2\3") && !fs::exists(fs::path(f).concat(".tmp")), "the atomic write replaces the file"); }
  // 6/8. replays and recordings never touch the player's save; the scratch input is the same defined image every time; games are independent
  {
    const fs::path other = base / "save" / "gameB";
    scd::RunOptions o1, o2, r1, r2;
    expect(scd::prepare_backup_ram(r1, dir, false) == scd::BackupStatus::created && slurp(r1.backup_ram) == formatted && r1.backup_ram_out.empty(), "a replay starts from the formatted image");
    spit(r1.backup_ram, "scribbled by a previous replay");
    expect(scd::prepare_backup_ram(r2, dir, false) == scd::BackupStatus::created && slurp(r2.backup_ram) == formatted, "and again: a defined input every time");
    expect(slurp(dir / "backup-ram.bin") == second, "the player's save is unchanged by replays");
    expect(scd::prepare_backup_ram(o1, other, true) == scd::BackupStatus::created && slurp(other / "backup-ram.bin") == formatted && slurp(dir / "backup-ram.bin") == second, "another game has its own, independent save");
    spit(o1.backup_ram_out, save_bytes(7));
    expect(scd::commit_backup_ram(o1.backup_ram, o1.backup_ram_out) == scd::CommitStatus::committed && slurp(other / "backup-ram.bin") == save_bytes(7) && slurp(dir / "backup-ram.bin") == second, "saving one game does not touch the other");
    (void)o2;
  }
  // 8. a legacy pristine image left by an earlier launcher is a valid save
  { const fs::path legacy = base / "save" / "legacy"; spit(legacy / "backup-ram.bin", formatted); scd::RunOptions o; expect(scd::prepare_backup_ram(o, legacy, true) == scd::BackupStatus::ok && slurp(legacy / "backup-ram.bin") == formatted, "a legacy pristine image is loaded as the save"); }
  // build pass scratch: always the pristine image
  { const fs::path scratch = base / "save" / "build-backup-ram.bin"; spit(scratch, "stale"); expect(scd::write_pristine_backup_ram(scratch) && slurp(scratch) == formatted, "a build pass always starts from the formatted image"); }
  // exit 28
  expect(scd::is_refusal_exit(28) && !scd::is_refusal_exit(29), "status 28 is a typed program status");
}

void test_catalog(const fs::path &base, const fs::path &fake) {
  const fs::path file = base / "cat" / "library.json";
  fs::create_directories(file.parent_path());
  // 1. a library from before Sega CD loads and re-saves byte for byte (schema 1, no new members)
  spit(file, library_fixture());
  {
    Catalog c(file);
    expect(c.load() == CatalogLoad::loaded && c.entries().size() == 2 && !c.read_only(), "a pre-Sega CD library loads");
    expect(c.save(), "it saves");
    expect(slurp(file) == library_fixture(), "a Genesis + Master System library is re-saved byte for byte (schema 1, no Sega CD members)");
  }
  // 2. adding a Sega CD game raises the schema to 2 and leaves the other records byte-identical
  Fixture f(base, fake, "catfx");
  scd::ImportResult imp;
  const scd::EntryRecord rec = imported(f, &imp);
  {
    Catalog c(file);
    c.load();
    const auto added = c.import_sega_cd(rec, imp.title, 1800000000);
    expect(added.added && added.entry != nullptr && added.entry->platform_id == "sega-cd" && added.entry->sha256 == scd::entry_identity(rec.bios_sha256, rec.cue_sha256), "a Sega CD game is added under its identity");
    expect(added.entry->id() == "sega-cd:" + scd::entry_identity(rec.bios_sha256, rec.cue_sha256) && added.entry->title() == "Game", "entry id and title");
    expect(c.save(), "save with a Sega CD game");
    const std::string text = slurp(file);
    expect(text.find("\"schema\": 2") != std::string::npos, "schema 2 once a Sega CD game exists");
    const std::string head = library_fixture().substr(library_fixture().find("\"games\""));
    const std::string old_games = head.substr(0, head.rfind("\n  ]") );
    expect(text.find(old_games.substr(0, old_games.size())) != std::string::npos, "the Genesis and Master System records are written exactly as before");
    expect(text.find("\"sega_cd\"") != std::string::npos && text.find(json_escaped(u8(f.program))) != std::string::npos, "the Sega CD member holds the references");
    // nothing but references and digests: no file bytes
    expect(text.find("SYNTHETIC") == std::string::npos, "no BIOS, disc or program content is stored");
  }
  {
    Catalog c(file);
    expect(c.load() == CatalogLoad::loaded && c.entries().size() == 3, "reload keeps all three games");
    LibraryEntry *e = c.find("sega-cd", scd::entry_identity(rec.bios_sha256, rec.cue_sha256));
    expect(e != nullptr && e->sega_cd.program.sha256 == rec.program.sha256 && e->sega_cd.disc_verified && e->sega_cd.disc_files.size() == 2 && e->rom_paths.size() == 1 && e->rom_paths[0] == rec.cue_path,
           "the Sega CD record round-trips (references, table, program stamp)");
    const auto again = c.import_sega_cd(scd::import_entry({f.bios, f.cue, {}}).record, "Game", 1800000100);
    expect(!again.added && c.entries().size() == 3 && !again.entry->sega_cd.program.path.empty() && again.entry->sega_cd.disc_verified, "adding the same game again keeps the imported program");
    expect(c.find("genesis", std::string(64, 'a')) != nullptr && c.find("master-system", std::string(64, 'b')) != nullptr, "the earlier games are untouched");
    // a record whose key is not the identity of its digests is dropped, the rest survives
    std::string text = slurp(file);
    const std::string key = scd::entry_identity(rec.bios_sha256, rec.cue_sha256);
    text.replace(text.find(key), key.size(), std::string(64, '9'));
    spit(base / "cat" / "damaged.json", text);
    Catalog d(base / "cat" / "damaged.json");
    expect(d.load() == CatalogLoad::loaded && d.entries().size() == 2, "a Sega CD record with an inconsistent identity is dropped, the library survives");
    // an unknown identity layout is not guessed at
    text = slurp(file);
    text.replace(text.find("\"identity_version\": 1"), 21, "\"identity_version\": 9");
    spit(base / "cat" / "future.json", text);
    Catalog g(base / "cat" / "future.json");
    expect(g.load() == CatalogLoad::loaded && g.entries().size() == 2, "a Sega CD record with an unknown identity layout is dropped");
    // a library from a newer release stays read-only
    text = slurp(file);
    text.replace(text.find("\"schema\": 2"), 11, "\"schema\": 7");  // one past the newest schema this release writes (5: a library with a native-firmware Sega CD game)
    spit(base / "cat" / "newer.json", text);
    Catalog n(base / "cat" / "newer.json");
    expect(n.load() == CatalogLoad::read_only_newer && n.read_only() && !n.save(), "a newer schema is opened read-only");
    // removing the Sega CD game returns to schema 1, and the file is the pre-change one again
    expect(c.remove("sega-cd:" + key) && c.save() && slurp(file) == library_fixture(), "without a Sega CD game the library is again byte-identical to the pre-change file");
  }
  {  // a record with no program yet
    Catalog c(base / "cat" / "bare.json");
    c.load();
    const auto bare = c.import_sega_cd(scd::import_entry({f.bios, f.cue, {}}).record, "Game", 5);
    expect(bare.added && bare.entry->sega_cd.program.path.empty() && scd::quick_status(bare.entry->sega_cd).state == scd::State::no_program, "an entry without a program is stored and shows no_program");
    expect(!c.import_sega_cd(scd::EntryRecord{}, "x", 1).entry && !c.import_sega_cd(scd::EntryRecord{}, "x", 1).error.empty(), "an entry without BIOS and CUE digests is refused");
  }
}

// ADR 0363: an explicit Compatibility choice persists, and a mod that edits the disc is bound to the user's disc plus the build's overlay; an earlier release's patched-copy record keeps working.
void test_default_mode_and_overlay_records(const fs::path &base, const fs::path &fake) {
  Fixture f(base, fake, "overlayfx");
  scd::ImportResult imp;
  const scd::EntryRecord rec = imported(f, &imp);
  const fs::path lib = base / "overlaylib", file = lib / "library.json";
  const std::string mod_id(64, 'b'), identity(64, 'd');
  Catalog c(file);
  c.load();
  LibraryEntry *e = c.import_sega_cd(rec, imp.title, 1800000000).entry;
  expect(e != nullptr, "the game is added");
  if (e == nullptr) return;
  e->sega_cd.disc_identity = identity;
  InstalledPatch p;
  p.identity = mod_id; p.id = "fixture"; p.name = "Fixture"; p.version = "1.0.0"; p.author = "tests"; p.schema3 = true; p.target_sha256 = p.effective_sha256 = identity;
  p.mod_trust = "data"; p.edits_disc = true;
  e->patches.push_back(p);
  scd::select_build_mode(e->sega_cd, "compatibility");
  const fs::path overlay = scd_variant_dir(lib, *e, mod_id) / "build" / "disc-overlay.bin";
  scd::EntryRecord built = e->scd_record(mod_id);
  built.program = rec.program; built.disc_files = rec.disc_files; built.disc_verified = true;
  built.overlay_path = u8(overlay); built.overlay_sha256 = std::string(64, '7');
  e->store_scd_record(mod_id, built);
  expect(c.save() && slurp(file).find("\"compatibility_chosen\": true") != std::string::npos && slurp(file).find("\"overlay_sha256\"") != std::string::npos, "the choice and the overlay are stored");
  Catalog d(file);
  d.load();
  LibraryEntry *r = d.find("sega-cd", e->sha256);
  expect(r != nullptr && r->patches.size() == 1, "reload");
  if (r == nullptr || r->patches.size() != 1) return;
  const scd::EntryRecord back = r->scd_record(mod_id);
  expect(std::string(scd::selected_build_mode(r->sega_cd)) == "compatibility" && std::string(scd::selected_build_mode(back)) == "compatibility", "the explicit Compatibility choice is respected after a reload");
  expect(back.overlay_path == u8(overlay) && back.overlay_sha256 == built.overlay_sha256 && back.cue_path == rec.cue_path && r->patches[0].sega_cd.cue_path.empty(),
         "a mod that edits the disc reads the user's own disc, with its overlay; no disc copy is recorded");
  spit(lib / "patches" / (mod_id + ".segapatch"), "x");
  expect(scd_variant_status(*r, mod_id, lib).refusal == scd::Refusal::program_file_missing, "without its overlay the mod must be prepared again");
  spit(overlay, "not the recorded overlay");
  const scd::Plan plan = scd::prepare_launch(back, false);
  expect(plan.status.state != scd::State::ready && plan.overlay.empty(), "another overlay is never passed to the program");
}

// SEG-097-T003 (ADR 0208): the EXPERIMENTAL Sega CD policy at the launcher - an explicit choice that is off by default, passed to the product as its own
// option, read back from the product's own report, and persisted without touching any record that never chose it.
// SEG-148-T016 (ADR 0359): the records of a game's mods and the gate every launch passes. The packages here are only names: verification of real ones is launcher_sega_cd_mods_gui_test.
void test_mod_variants(const fs::path &base, const fs::path &fake) {
  Fixture f(base, fake, "modfx");
  scd::ImportResult imp;
  const scd::EntryRecord rec = imported(f, &imp);
  const fs::path lib = base / "modlib", file = lib / "library.json";
  const std::string plain(64, 'a'), disc_edit(64, 'b'), identity(64, 'd');
  Catalog c(file);
  c.load();
  LibraryEntry *e = c.import_sega_cd(rec, imp.title, 1800000000).entry;
  expect(e != nullptr, "the game is added");
  if (e == nullptr) return;
  e->sega_cd.disc_identity = identity;
  expect(c.save() && slurp(file).find("\"schema\": 2") != std::string::npos, "a Sega CD game without a mod keeps schema 2");
  for (const std::string &id : {plain, disc_edit}) {
    InstalledPatch p;
    p.identity = id; p.id = "fixture"; p.name = "Fixture"; p.version = "1.0.0"; p.author = "tests"; p.schema3 = true;
    p.target_sha256 = p.effective_sha256 = identity;
    p.mod_trust = "native"; p.native_abi = 2; p.native_source_sha256 = std::string(64, 'c'); p.native_approved = 1800000001;
    p.edits_disc = id == disc_edit;
    e->patches.push_back(p);
  }
  // Vanilla is ready; neither mod is, and no record of theirs shows Vanilla's program
  expect(scd_variant_status(*e, "", lib).state == scd::State::ready, "Vanilla is ready");
  expect(e->scd_record(plain).program.path.empty() && e->scd_record(disc_edit).program.path.empty() && e->scd_record(std::string(64, 'e')).program.path.empty() && e->scd_record(std::string(64, 'e')).cue_path.empty(), "a mod without a build has no program, an unknown one not even a disc");
  expect(scd_variant_status(*e, plain, lib).refusal == scd::Refusal::mod_package_missing, "a mod whose package file is gone is refused");
  for (const std::string &id : {plain, disc_edit}) spit(lib / "patches" / (id + ".segapatch"), "not a package");
  expect(scd_variant_status(*e, plain, lib).refusal == scd::Refusal::program_missing, "an installed mod without a build needs one");
  expect(prepare_scd_variant_launch(*e, plain, lib).status.state != scd::State::ready, "a mod without a build is not launched, although Vanilla is ready");
  // a program of its own: only the mod's record changes
  scd::EntryRecord built = e->scd_record(plain);
  built.program = rec.program; built.disc_files = rec.disc_files; built.disc_verified = true; built.last_stop = "clean";
  e->store_scd_record(plain, built);
  built = e->scd_record(disc_edit);
  built.program = rec.program; built.disc_files = rec.disc_files; built.disc_verified = true;
  built.cue_path = u8(scd_variant_dir(lib, *e, disc_edit) / "build" / "disc" / "Game.cue"); built.cue_size = 1; built.cue_sha256 = std::string(64, '4');
  e->store_scd_record(disc_edit, built);
  expect(e->scd_record(plain).cue_path == rec.cue_path && e->scd_record(disc_edit).cue_path == built.cue_path && e->sega_cd.cue_path == rec.cue_path, "only a mod that edits the disc runs from its own copy");
  expect(scd_variant_status(*e, disc_edit, lib).refusal == scd::Refusal::program_file_missing, "a missing patched copy means the mod must be prepared again");
  expect(prepare_scd_variant_launch(*e, plain, lib).status.refusal == scd::Refusal::mod_package_changed, "a stored file that is not the approved package is refused before anything runs");
  e->find_patch(plain)->native_approved = 0;
  expect(scd_variant_status(*e, plain, lib).refusal == scd::Refusal::mod_not_approved && check_installed_scd_mod(*e, plain, lib) == scd::Refusal::mod_not_approved, "an approval that is missing from the record blocks the mod");
  e->find_patch(plain)->native_approved = 1800000001;
  // separate folders
  const std::set<fs::path> folders{scd_variant_dir(lib, *e, ""), scd_variant_dir(lib, *e, plain), scd_variant_dir(lib, *e, disc_edit)};
  expect(folders.size() == 3 && scd_variant_dir(lib, *e, "") == lib / "sega-cd" / e->sha256.substr(0, 16), "every variant has its own folder, and Vanilla's is the one it always had");
  // the catalog round trip (schema 4) and the way back
  expect(c.save() && slurp(file).find("\"schema\": 4") != std::string::npos, "a library with a Sega CD mod is schema 4");
  Catalog d(file);
  d.load();
  LibraryEntry *r = d.find("sega-cd", e->sha256);
  expect(r != nullptr && r->patches.size() == 2 && r->sega_cd.disc_identity == identity && r->sega_cd.program.sha256 == rec.program.sha256, "the mods and the measured identity reload");
  if (r == nullptr || r->patches.size() != 2) return;
  expect(!r->patches[0].edits_disc && r->patches[1].edits_disc && r->patches[0].sega_cd.last_stop == "clean" && r->scd_record(plain).program.sha256 == rec.program.sha256 && r->scd_record(disc_edit).cue_path == built.cue_path,
         "each mod's own record reloads");
  const std::string saved = slurp(file);
  expect(d.save() && slurp(file) == saved, "the saved library is stable");
  // removing one mod leaves the game, the other mod and a package file another game still uses
  std::string error;
  expect(remove_patch(*r, plain, lib, &error, true) && r->patches.size() == 1 && fs::exists(lib / "patches" / (plain + ".segapatch")), "a shared package file stays");
  expect(remove_patch(*r, disc_edit, lib, &error) && r->patches.empty() && !fs::exists(lib / "patches" / (disc_edit + ".segapatch")) && r->sega_cd.program.sha256 == rec.program.sha256, "removal deletes the package and keeps Vanilla's program");
  expect(d.save() && slurp(file).find("\"schema\": 2") != std::string::npos, "without a mod the library is schema 2 again");
}

// SEG-148-T016: the publication facts are read from the parsed document, never from its spelling.
void test_build_status() {
  const std::string id(64, 'd'), other(64, 'e');
  const auto real = read_scd_build_status("{\"status\":\"ok\",\"program\":\"program\",\"file_first\":null,\"mod\":{\"package_identity\":\"" + id + "\",\"runtime\":\"native-c11\",\"abi\":2},\"history\":[]}\n");
  expect(real.ok && !real.file_first && real.mod_package_identity == id, "status: the product's own compact record names the package");
  const auto spaced = read_scd_build_status("{\r\n  \"history\": [],\r\n  \"mod\": {\r\n    \"abi\": 2,\r\n    \"package_identity\" : \"" + id + "\"\r\n  },\r\n  \"file_first\": { \"files\": 1 },\r\n  \"status\" : \"ok\"\r\n}\r\n");
  expect(spaced.ok && spaced.file_first && spaced.mod_package_identity == id, "status: another layout and member order read the same");
  const auto names = [&](const std::string &text) { return read_scd_build_status(text).mod_package_identity; };
  expect(names("{\"status\":\"ok\",\"package_identity\":\"" + id + "\"}").empty() && names("{\"status\":\"ok\",\"inventory\":{\"mod\":{\"package_identity\":\"" + id + "\"}}}").empty(),
         "status: the identity counts only in the top-level mod member");
  expect(names("{\"status\":\"ok\",\"mod\":{\"identity\":\"" + id + "\"}}").empty() && names("{\"status\":\"ok\",\"mod\":{\"package_identity\":1}}").empty() &&
             names("{\"status\":\"ok\",\"mod\":\"" + id + "\"}").empty() && names("{\"status\":\"ok\",\"message\":\"\\\"mod\\\":{\\\"package_identity\\\":\\\"" + id + "\\\"\"}").empty() &&
             names("{\"status\":\"ok\",\"mod\":{\"package_identity\":\"" + other + "\"}}") == other,
         "status: a wrong field, type, quoted look-alike or another package never names this one");
  expect(!read_scd_build_status("{\"status\":\"failed\",\"inventory\":{\"status\":\"ok\"}}").ok && !read_scd_build_status("{\"status\":\"ok\"").ok && !read_scd_build_status("").ok &&
             !read_scd_build_status("{\"status\":\"ok\"} trailing").ok && !read_scd_build_status("{\"status\":\"failed\",\"status\":\"ok\"}").ok,
         "status: a nested ok, a truncated, padded or doubled document is not a successful build");
  const std::string large = "{\"status\":\"ok\",\"filler\":\"" + std::string(std::size_t{3} << 20U, 'x') + "\"}";
  expect(read_scd_build_status(large).ok, "status: a record above the launcher's own 1 MiB limit is still read");
}

// SEG-148-T016: the asynchronous build and its publication, without a window or a compiler (the product CLI double), on every host: folders with spaces and
// non-ASCII names, a failed, cancelled or wrongly reporting replacement keeps the previous program, and a mod is published only for the approved package.
void test_build_job(const fs::path &base, const fs::path &fake_scd, const fs::path &fake_cli) {
  const fs::path root = base / fs::path(std::u8string(u8"build job \u00e9 \u00fc"));
  Fixture f(root, fake_scd, "inputs");
  const fs::path game = root / "game folder", out = game / "build", partial = game / "build.partial";
  const fs::path plain = base / "job-doubles", args_log = plain / "args.log", status = plain / "status.json", heartbeat = plain / "heartbeat";   // what the doubles read from their environment stays ASCII
  fs::remove_all(plain);
  fs::create_directories(plain);
  Layout layout;
  layout.root = root; layout.cli = fake_cli; layout.cc = root / "zig"; layout.runtime_root = root / "runtime"; layout.sdl_include = root / "sdl include"; layout.sdl_lib = root / "sdl lib";
  SDL_setenv_unsafe("SEGARECOMP_CACHE_DIR", u8(plain / "cache").c_str(), 1);
  SDL_setenv_unsafe("FAKE_SCD_PROGRAM", u8(fake_scd).c_str(), 1);
  SDL_setenv_unsafe("FAKE_BUILD_ARGS_LOG", u8(args_log).c_str(), 1);
  const auto builds = [&] { const std::string text = fs::exists(args_log) ? slurp(args_log) : std::string(); return std::count(text.begin(), text.end(), '\n'); };
  const auto run = [&](const ScdBuildRequest &request) {
    ScdBuildJob job(request, layout);
    for (int waited = 0; !job.finished() && waited < 60000; waited += 10) SDL_Delay(10);
    return std::pair<BuildOutcome, std::string>{job.outcome(), job.message()};
  };
  ScdBuildRequest vanilla;
  vanilla.bios = f.bios; vanilla.cue = f.cue; vanilla.out_dir = out;
  const auto first = run(vanilla);
  const fs::path program = scd_build_program(out);
  expect(first.first == BuildOutcome::succeeded && fs::exists(program) && !fs::exists(partial), "build job: published from a folder with spaces and non-ASCII names (" + first.second + ")");
  spit(out / "previous.marker", "previous");
  const auto previous_kept = [&] { return fs::exists(out / "previous.marker") && fs::exists(program) && !fs::exists(partial); };

  SDL_setenv_unsafe("FAKE_BUILD_FAIL", "sega-cd", 1);
  expect(run(vanilla).first == BuildOutcome::failed && previous_kept() && fs::exists(game / "build.failed" / "build.log"), "build job: a failed replacement keeps the previous build, and only the attempt's log beside it");
  SDL_unsetenv_unsafe("FAKE_BUILD_FAIL");

  SDL_setenv_unsafe("FAKE_BUILD_HOLD", u8(heartbeat).c_str(), 1);
  {
    ScdBuildJob job(vanilla, layout);
    for (int waited = 0; !fs::exists(fs::path(heartbeat).concat(".started")) && waited < 30000; waited += 10) SDL_Delay(10);   // the build is inside its compile
    expect(fs::exists(fs::path(heartbeat).concat(".started")) && job.request_cancel(), "build job: a running build accepts a cancel");
    for (int waited = 0; !job.finished() && waited < 30000; waited += 10) SDL_Delay(10);
    expect(job.outcome() == BuildOutcome::cancelled && previous_kept(), "build job: a cancelled replacement keeps the previous build and removes its own folder");
  }
  SDL_unsetenv_unsafe("FAKE_BUILD_HOLD");

  // ---- a mod: the approved package and nothing else ----
  const fs::path project = root / "mod project";
  spit(project / "main.luau", "return {}\n");
  spit(project / "mod.toml", "[mod]\nauthor = \"tests\"\nid = \"scd-build-job\"\nversion = \"1.0.0\"\nname = \"Build job\"\nlicense = \"CC0-1.0\"\n[target]\nplatform = \"sega-cd\"\ndisc_identity = \"" +
                               std::string(64, 'a') + "\"\n[bios]\nrequirement = \"digest\"\nsha256s = [\"" + sha(bios_bytes) + "\"]\n[[source]]\nkind = \"luau-source\"\npath = \"main.luau\"\n");
  const auto loaded = segarecomp::mod::load_project(project);
  expect(loaded.ok, "build job: the synthetic package packs (" + loaded.rejection.message + ")");
  if (!loaded.ok) return;
  const std::vector<std::uint8_t> bytes = segarecomp::mod::pack_package(loaded.manifest, loaded.files);
  const segarecomp::mod::Package package = segarecomp::mod::read_package(bytes);
  expect(package.ok, "build job: the synthetic package reads back (" + package.rejection.message + ")");
  if (!package.ok) return;
  const fs::path file = root / "patches" / (package.identity + ".segapatch");
  spit(file, std::string(bytes.begin(), bytes.end()));
  ScdBuildRequest modded = vanilla;
  modded.package = file;
  modded.package_identity = package.identity;
  modded.mode = ScdBuildMode::compatibility;   // the statuses below report no file-first inventory
  SDL_setenv_unsafe("FAKE_SCD_STATUS", u8(status).c_str(), 1);
  const auto reports = [&](const std::string &text) { spit(status, text); return run(modded); };
  for (const std::string &wrong : {std::string("{\"status\":\"ok\"}"), "{\"status\":\"ok\",\"mod\":{\"package_identity\":\"" + std::string(64, 'e') + "\"}}",
                                   "{\"status\":\"ok\",\"package_identity\":\"" + package.identity + "\"}", "{\"status\":\"ok\",\"mod\":{\"package_identity\":\"" + package.identity + "\"}"}) {
    const auto got = reports(wrong);
    expect(got.first == BuildOutcome::failed && previous_kept(), "build job: a build that does not report this package is never published as the mod: " + wrong);
  }
  const auto named = reports("{\n  \"rounds\" : 1,\n  \"mod\" : { \"runtime\" : \"luau-source\", \"package_identity\" : \"" + package.identity + "\" },\n  \"status\" : \"ok\"\n}\n");
  expect(named.first == BuildOutcome::succeeded && fs::exists(program) && !fs::exists(out / "previous.marker") && !fs::exists(game / "build.old"),
         "build job: a successful replacement takes the previous build's place (" + named.second + ")");
  {   // ADR 0363: the default File-first of a disc that cannot be listed publishes the Compatibility program and says so; an explicit File-first never does
    spit(status, "{\"status\":\"ok\",\"file_first\":null,\"file_first_unavailable\":\"iso9660\",\"mod\":{\"package_identity\":\"" + package.identity + "\"}}");
    ScdBuildRequest defaulted = modded;
    defaulted.mode = ScdBuildMode::file_first;
    ScdBuildJob job(defaulted, layout);
    for (int waited = 0; !job.finished() && waited < 60000; waited += 10) SDL_Delay(10);
    expect(job.outcome() == BuildOutcome::succeeded && job.file_first_unavailable() && job.built_mode() == "compatibility" && job.summary().find("built as Compatibility") != std::string::npos,
           "build job: an unchosen File-first that cannot be used publishes Compatibility and says so (" + job.message() + ")");
    defaulted.default_mode = false;
    expect(run(defaulted).first == BuildOutcome::failed, "build job: a chosen File-first is never published as Compatibility");
    spit(out / "previous.marker", "previous");
  }
  {   // SEG-154 stabilization: a produced program with an unresolved stop is published, and worded as what it is
    spit(status, "{\"status\":\"ok\",\"mod\":{\"package_identity\":\"" + package.identity + "\"},\"outcome\":{\"class\":\"executable_unresolved_frontier\",\"stop\":{\"class\":\"firmware_fault\"}}}");
    ScdBuildJob job(modded, layout);
    for (int waited = 0; !job.finished() && waited < 60000; waited += 10) SDL_Delay(10);
    expect(job.outcome() == BuildOutcome::succeeded && job.outcome_class() == "executable_unresolved_frontier" && job.outcome_stop() == "firmware_fault" &&
               job.summary().find("stopped (firmware_fault): expect the game to stop there") != std::string::npos,
           "build job: an unresolved start-up run is named in the summary, never worded as a success (" + job.summary() + ")");
    spit(out / "previous.marker", "previous");
    const ScdBuildStatus parsed = read_scd_build_status("{\"status\":\"ok\",\"outcome\":{\"class\":\"executable_qualified\",\"stop\":null}}");
    expect(parsed.ok && parsed.outcome == "executable_qualified" && parsed.outcome_stop.empty() && read_scd_build_status("{\"status\":\"ok\"}").outcome.empty(), "build status: the outcome is read, and an older status records none");
    expect(scd::outcome_sentence("executable_qualified", "").find("does not show the game is playable") != std::string::npos &&
               scd::outcome_sentence("executable_qualification_unavailable", "").find("not run") != std::string::npos && scd::outcome_sentence("", "").empty() && scd::outcome_sentence("ok", "").empty(),
           "outcome wording: a clean run is not a playability claim; an unrecorded class says nothing");
  }
  const auto before = builds();
  modded.package_identity = std::string(64, 'e');
  expect(run(modded).first == BuildOutcome::failed, "build job: a stored package that is not the approved one is not built");
  modded.package_identity = package.identity;
  fs::remove(file);
  expect(run(modded).first == BuildOutcome::failed && builds() == before && fs::exists(program), "build job: a missing package is not built, and the product is not even started");
  SDL_unsetenv_unsafe("FAKE_SCD_STATUS");
  SDL_unsetenv_unsafe("FAKE_SCD_PROGRAM");
  SDL_unsetenv_unsafe("FAKE_BUILD_ARGS_LOG");
  SDL_unsetenv_unsafe("SEGARECOMP_CACHE_DIR");
}

// SEG-154-T010 (ADR 0366): a Sega CD game on the runtime's native firmware: no BIOS file anywhere - identity, record, claims, launch, build request - and its typed limits.
void test_native_firmware(const fs::path &base, const fs::path &fake_scd, const fs::path &fake_cli) {
  // printf 'segarecomp-sega-cd-entry-1\nfirmware native\ncue bbbb...\n' | sha256sum
  expect(scd::native_entry_identity(std::string(64, 'b')) == "7942b9ea092565a249d760fed041b5314e382b93ecb49c0b474fae856f8ffaa1", "native: the entry identity is the documented digest");
  expect(scd::native_entry_identity(std::string(64, 'b')) != scd::entry_identity(std::string(64, 'a'), std::string(64, 'b')) && scd::native_entry_identity(std::string(64, 'b')) != scd::entry_identity("", std::string(64, 'b')),
         "native: the same disc with a BIOS is another game");

  const std::string with_bios = statement(true, 1, sha(bios_bytes), bios_bytes.size());
  const std::string bios_member = with_bios.substr(with_bios.find("\"bios\":"), with_bios.find("\"disc_files\"") - with_bios.find("\"bios\":"));
  const auto state_firmware = [&](const std::string &members) { std::string t = with_bios; return t.replace(t.find(bios_member), bios_member.size(), members); };
  namespace fw = segarecomp::machine::sega_cd;
  const auto member_of = [](const fw::NativeFirmwareStatement &s) {
    return "\"firmware\":{\"kind\":\"native\",\"implementation_version\":\"" + s.implementation_version + "\",\"abi_version\":" + std::to_string(s.abi_version) + ",\"compatibility_profile\":\"" + s.profile + "\",\"identity\":\"" + s.identity + "\"},";
  };
  const auto genuine = [](std::uint32_t abi, const std::string &version, const std::string &profile) { return fw::NativeFirmwareStatement{version, profile, fw::native_firmware_identity_of(abi, version, profile), abi}; };
  const fw::NativeFirmwareStatement now = fw::current_native_firmware("us-model1");
  const std::string native_member = member_of(now);
  const std::string native_statement = state_firmware("\"bios\":null," + native_member);
  {
    const scd::Claims c = scd::parse_claims(native_statement);
    expect(c.refusal == scd::Refusal::none && c.native_firmware && c.bios_sha256.empty() && c.bios_size == 0 && c.disc_files.size() == 2, "native claims: a native statement names no BIOS (" + c.detail + ")");
    const scd::Claims original = scd::parse_claims(state_firmware(bios_member + "\"firmware\":{\"kind\":\"original\",\"size\":1,\"sha256\":\"" + std::string(64, 'a') + "\"},"));
    expect(original.refusal == scd::Refusal::none && !original.native_firmware && original.bios_sha256 == sha(bios_bytes), "native claims: kind original is a BIOS program");
    const auto bad = [&](const std::string &members, const std::string &why) { expect(scd::parse_claims(state_firmware(members)).refusal == scd::Refusal::program_unverifiable, "native claims, unverifiable: " + why); };
    bad(bios_member + native_member, "native and a BIOS at once");
    bad("\"bios\":null,", "a BIOS-image program with neither");
    bad("\"bios\":null,\"firmware\":{\"kind\":\"native\",\"identity\":\"xyz\"},", "a malformed firmware identity");
    bad("\"bios\":null,\"firmware\":{\"kind\":\"other\"},", "an unknown firmware kind");
    bad("\"bios\":null,\"firmware\":\"native\",", "a firmware member that is not an object");
    bad("\"bios\":null,\"firmware\":{\"kind\":\"original\",\"size\":1,\"sha256\":\"" + std::string(64, 'a') + "\"},", "kind original without a BIOS");
    std::string synthetic = native_statement;
    synthetic.replace(synthetic.find("\"bios_image\""), 12, "\"synthetic\"");
    expect(scd::parse_claims(synthetic).refusal == scd::Refusal::program_unverifiable, "native claims: a synthetic-profile program has no console firmware");
  }

  Fixture f(base, fake_scd, "nativefx");
  fs::remove(f.bios);   // there is no BIOS on this computer
  f.describe(native_statement);
  scd::ImportRequest request;
  request.cue = f.cue; request.program = f.program; request.native_firmware = true;
  const scd::ImportResult res = scd::import_entry(request);
  const scd::EntryRecord rec = res.record;
  expect(res.refusal == scd::Refusal::none && res.program_attached && rec.native() && rec.bios_path.empty() && rec.bios_sha256.empty() && rec.bios_size == 0 && rec.disc_verified,
         "native import: the disc and the program are verified without a BIOS (" + std::string(scd::code(res.refusal)) + " " + res.detail + ")");
  scd::ImportRequest both = request;
  both.bios = f.cue;
  expect(scd::import_entry(both).refusal == scd::Refusal::inputs_missing, "native import: a BIOS and the native firmware are never mixed");
  expect(scd::quick_status(rec).state == scd::State::ready, "native status: ready with no BIOS file");
  const scd::Plan plan = scd::prepare_launch(rec, true);
  expect(plan.status.state == scd::State::ready && plan.bios.empty(), "native launch: prepared without a BIOS");
  scd::RunOptions options;
  options.report = base / "native-report.json";
  const auto args = scd::run_arguments(plan, options);
  expect(args.size() == 6 && args[0] == "--disc-dir" && args[2] == "--instruction-budget" && args[4] == "--report" && std::find(args.begin(), args.end(), "--bios") == args.end(), "native launch: the command line has a finite budget and no --bios");
  {   // the same disc rules
    const fs::path track = f.dir / "disc" / "Game (Track 2).bin";
    std::string other = track2;
    other[7] = '!';
    spit(track, other);
    expect(scd::prepare_launch(rec, true).status.refusal == scd::Refusal::disc_file_changed, "native launch: a changed disc file is refused as for a BIOS game");
    fs::remove(track);
    expect(scd::quick_status(rec).refusal == scd::Refusal::disc_file_missing, "native status: a missing disc file is reported as for a BIOS game");
    spit(track, track2);
  }
  // ---- the program's firmware statement (ADR 0366 2.13): at import, at launch, and in the cheap status check from the stored record ----
  expect(rec.program.firmware.stated() && rec.program.firmware.version == scd::native_firmware_version() && rec.program.firmware.profile == "us-model1" && plan.status.outdated_firmware.empty() && scd::quick_status(rec).outdated_firmware.empty(),
         "firmware statement: recorded at import; the current one is not labelled");
  {
    f.describe(state_firmware("\"bios\":null," + member_of(genuine(now.abi_version, "0.0.9", "us-model1"))));
    const scd::ImportResult older = scd::import_entry(request);
    const scd::Status quick = scd::quick_status(older.record);
    const scd::Plan launch = scd::prepare_launch(older.record, true);
    expect(older.program_attached && quick.state == scd::State::ready && quick.outdated_firmware == "0.0.9" && launch.status.state == scd::State::ready && launch.status.outdated_firmware == "0.0.9",
           "firmware statement: another version is attached, plays and is labelled outdated");
    const std::string said = scd::outdated_firmware_message("0.0.9");
    expect(said == "Built with Segarecomp firmware 0.0.9; this version has " + now.implementation_version + ". It still plays. Update the game to bring it up to date: your in-game saves stay, save states made with 0.0.9 will not load afterwards.",
           "firmware statement: the outdated text (" + said + ")");
    scd::EntryRecord earlier = older.record;   // a record of an earlier release has no statement: it keeps working, and the next launch records it
    earlier.program.firmware = {};
    expect(scd::quick_status(earlier).state == scd::State::ready && scd::quick_status(earlier).outdated_firmware.empty(), "firmware statement: a record without one keeps working");
    const scd::Plan again = scd::prepare_launch(earlier, false);
    expect(again.status.outdated_firmware == "0.0.9" && scd::adopt_firmware_statement(earlier, again) && !scd::adopt_firmware_statement(earlier, again) && scd::quick_status(earlier).outdated_firmware == "0.0.9",
           "firmware statement: the full verification judges it and the record learns it");

    const auto refused = [&](const fw::NativeFirmwareStatement &s, scd::Refusal want, const std::string &detail, const std::string &what) {
      f.describe(state_firmware("\"bios\":null," + member_of(s)));
      const scd::ImportResult r = scd::import_entry(request);
      expect(!r.program_attached && r.refusal == want && r.detail.find(detail) != std::string::npos, "firmware statement, not attached: " + what + " (" + scd::code(r.refusal) + " " + r.detail + ")");
      scd::EntryRecord stored = rec;   // attached by an earlier release that did not judge it
      stored.program.firmware = {};
      const scd::Plan p = scd::prepare_launch(stored, false);
      expect(p.status.state == scd::State::stale && p.status.refusal == want, "firmware statement, not played: " + what);
      expect(scd::adopt_firmware_statement(stored, p) && scd::quick_status(stored).state == scd::State::stale && scd::quick_status(stored).refusal == want, "firmware statement: the refusal is kept for the status check: " + what);
    };
    refused(genuine(now.abi_version + 1U, now.implementation_version, "us-model1"), scd::Refusal::program_firmware_stale, "interface " + std::to_string(now.abi_version + 1U), "another ABI");
    refused(genuine(now.abi_version, now.implementation_version, "jp-model1"), scd::Refusal::program_firmware_stale, "jp-model1", "another console profile");
    fw::NativeFirmwareStatement forged = now;
    forged.implementation_version = "9.9.9";
    refused(forged, scd::Refusal::program_firmware_invalid, "", "a version under another version's identity");
    refused({"0.1", "us-model1", std::string(64, '6'), 1}, scd::Refusal::program_firmware_invalid, "", "a malformed version and a made-up identity");
    expect(std::string(scd::code(scd::Refusal::program_firmware_stale)) == "program_firmware_stale" && std::string(scd::code(scd::Refusal::program_firmware_invalid)) == "program_firmware_invalid", "firmware statement: the refusal codes");
    f.describe(native_statement);
  }
  {   // the one regional rule: the disc's own header decides, and the message is the rule's
    Fixture g(base, fake_scd, "nativeregion");
    const auto with_region = [&](const std::string &region) {
      const std::string t = first_track(region);
      spit(g.dir / "disc" / "Game (Track 1).bin", t);
      std::string text = native_statement;
      g.describe(text.replace(text.find(sha(track1)), 64, sha(t)));
      scd::ImportRequest q;
      q.cue = g.cue; q.program = g.program; q.native_firmware = true;
      return scd::import_entry(q);
    };
    for (const char *region : {"JUE", "u  ", "4  ", "F  "}) expect(with_region(region).program_attached, std::string("region rule: accepted: '") + region + "'");
    for (const char *region : {"   ", "0  ", "xyz"}) {
      const auto r = with_region(region);
      expect(r.refusal == scd::Refusal::firmware_region_unrecognized && std::string(scd::code(r.refusal)) == "firmware_region_unrecognized" && r.detail == fw::select_firmware_profile("").message, std::string("region rule: no region named: '") + region + "'");
    }
    // ADR 0371: Japan and Europe have their own profiles, so a program built for the US console is refused as one for another console, never as an unsupported region
    for (const auto &[region, profile] : {std::pair<const char *, const char *>{"J  ", "jp-model1"}, {"E  ", "eu-model1"}, {"8  ", "eu-model1"}}) {
      const auto r = with_region(region);
      expect(!r.program_attached && r.refusal != scd::Refusal::firmware_region_unsupported && r.refusal != scd::Refusal::firmware_region_unrecognized && r.detail.find(std::string("this disc needs ") + profile) != std::string::npos,
             std::string("region rule: another console's disc: '") + region + "'");
    }
  }
  {   // the wrong kind of program, both ways
    f.describe(with_bios);
    const scd::Plan mixed = scd::prepare_launch(rec, false);
    expect(mixed.status.refusal == scd::Refusal::program_bios_mismatch && mixed.status.state == scd::State::mismatched && scd::message(mixed.status.refusal, mixed.status.detail).find("needs a BIOS image") != std::string::npos,
           "native: a program built with a BIOS is refused, and the message says why");
    expect(scd::import_entry(request).refusal == scd::Refusal::program_bios_mismatch, "native import: a program built with a BIOS is refused");
    Fixture g(base, fake_scd, "nativeother");
    const scd::EntryRecord bios_record = imported(g);
    g.describe(native_statement);
    const scd::ImportResult attached = scd::attach_program(bios_record, g.program);
    expect(!attached.program_attached && attached.refusal == scd::Refusal::program_bios_mismatch && attached.detail.find("Segarecomp firmware") != std::string::npos, "native: a native program is refused for a game with a BIOS");
    f.describe(native_statement);
  }

  // ---- the library record ----
  const fs::path lib = base / "nativelib", file = lib / "library.json";
  fs::remove_all(lib);
  Catalog c(file);
  c.load();
  LibraryEntry *e = c.import_sega_cd(rec, res.title, 1800000000).entry;
  expect(e != nullptr && e->sha256 == scd::native_entry_identity(rec.cue_sha256), "native catalog: added under its own identity");
  if (e == nullptr) return;
  e->sega_cd.compatibility_chosen = true;   // so the round trip below has a choice to keep
  expect(c.save(), "native catalog: saves");
  const std::string text = slurp(file);
  expect(text.find("\"schema\": 5") != std::string::npos && text.find("\"firmware\": \"native\"") != std::string::npos && text.find("bios") == std::string::npos, "native catalog: schema 5, the firmware member and no BIOS member");
  expect(text.find("\"compatibility_profile\": \"us-model1\"") != std::string::npos, "native catalog: the program's firmware statement is stored");
  {
    Catalog d(file);
    expect(d.load() == CatalogLoad::loaded && d.entries().size() == 1 && d.entries()[0].sega_cd.native() && d.entries()[0].sega_cd.bios_path.empty() && d.entries()[0].sega_cd.program.firmware == rec.program.firmware && d.entries()[0].sega_cd.compatibility_chosen &&
               scd::quick_status(d.entries()[0].sega_cd).state == scd::State::ready && d.save() && slurp(file) == text, "native catalog: the record round-trips byte for byte");
    spit(f.bios, bios_bytes);
    const auto with = d.import_sega_cd(scd::import_entry({f.bios, f.cue, {}}).record, "Game", 5);
    expect(with.added && d.entries().size() == 2 && !with.entry->sega_cd.native(), "native catalog: the same disc with a BIOS is added beside it");
    const auto siblings = [&] { const LibraryEntry *native = d.find("sega-cd", e->sha256); return scd_siblings(d.entries(), *native); };
    expect(siblings().size() == 1U && siblings()[0]->id() == with.entry->id() && scd_firmware_name(*with.entry) == "BIOS (bios.bin)" && scd_firmware_name(*e) == "Segarecomp firmware", "siblings: the same disc with a BIOS, and how each version is named");
    d.find("sega-cd", e->sha256)->sega_cd.disc_identity = std::string(64, '1');
    expect(siblings().size() == 1U, "siblings: a disc that was not measured yet still counts by its CUE sheet");
    with.entry->sega_cd.disc_identity = std::string(64, '2');
    expect(siblings().empty(), "siblings: two different discs under the same CUE text are not versions of one game");
    const std::string bios_text = [&] { (void)d.remove("sega-cd:" + e->sha256); (void)d.save(); return slurp(file); }();
    expect(bios_text.find("\"schema\": 2") != std::string::npos && bios_text.find("firmware") == std::string::npos, "native catalog: without the native game the library is schema 2 with no new member");
  }
  const auto dropped = [&](const std::string &from, const std::string &to, const std::string &what) {
    std::string t = text;
    if (t.find(from) == std::string::npos) { expect(false, "native catalog: fixture text for " + what); return; }
    spit(lib / "damaged.json", t.replace(t.find(from), from.size(), to));
    Catalog d(lib / "damaged.json");
    expect(d.load() == CatalogLoad::loaded && d.entries().empty(), "native catalog: dropped: " + what);
  };
  dropped("\"firmware\": \"native\"", "\"firmware\": \"other\"", "an unknown firmware value");
  dropped("\"firmware\": \"native\"", "\"firmware\": \"\"", "an empty firmware value");
  dropped("\"firmware\": \"native\"", "\"firmware\": 1", "a firmware value that is not text");
  dropped("\"firmware\": \"native\"", "\"firmware\": \"native\", \"bios_sha256\": \"" + std::string(64, 'a') + "\"", "a native record that also carries a BIOS digest");
  dropped("\"firmware\": \"native\"", "\"firmware\": \"native\", \"bios_path\": \"/bios.bin\"", "a native record that also carries a BIOS path");
  dropped(rec.cue_sha256, std::string(64, '3'), "a native record whose key is not its identity");
  scd::EntryRecord mixed_record = rec;
  mixed_record.bios_sha256 = std::string(64, 'a');
  expect(c.import_sega_cd(mixed_record, "x", 1).entry == nullptr, "native catalog: a record with both is never stored");

  // ---- the build request, and mods refused before anything starts ----
  const fs::path plain = base / "native-doubles", args_log = plain / "args.log";
  fs::remove_all(plain);
  fs::create_directories(plain);
  Layout layout;
  layout.root = plain; layout.cli = fake_cli; layout.cc = plain / "zig"; layout.runtime_root = plain / "runtime"; layout.sdl_include = plain / "include"; layout.sdl_lib = plain / "lib";
  SDL_setenv_unsafe("SEGARECOMP_CACHE_DIR", u8(plain / "cache").c_str(), 1);
  SDL_setenv_unsafe("FAKE_SCD_PROGRAM", u8(fake_scd).c_str(), 1);
  SDL_setenv_unsafe("FAKE_BUILD_ARGS_LOG", u8(args_log).c_str(), 1);
  const auto run = [&](const ScdBuildRequest &r) {
    fs::remove(args_log);
    ScdBuildJob job(r, layout);
    for (int waited = 0; !job.finished() && waited < 60000; waited += 10) SDL_Delay(10);
    return std::pair<BuildOutcome, std::string>{job.outcome(), job.message()};
  };
  const auto logged = [&] { return fs::exists(args_log) ? slurp(args_log) : std::string(); };
  ScdBuildRequest build;
  build.native_firmware = true; build.cue = f.cue; build.out_dir = plain / "game" / "build";
  const auto built = run(build);
  expect(built.first == BuildOutcome::succeeded && logged().find(" --firmware native ") != std::string::npos && logged().find("--bios") == std::string::npos && logged().find(" --file-first auto") != std::string::npos,
         "native build: --firmware native instead of --bios, File-first by default (" + built.second + ") " + logged());
  build.mode = ScdBuildMode::compatibility; build.default_mode = false;
  expect(run(build).first == BuildOutcome::succeeded && logged().find(" --file-first off") != std::string::npos, "native build: an explicit Compatibility turns the product's native File-first default off");
  // ADR 0373: a mod is built with the native firmware only when its package says that it supports it
  std::string track(32U * 2048U, '\0');   // a disc that loads: the fixture's files are not sectors
  track.replace(0, 16, "SEGADISCSYSTEM  ");
  track.replace(0x1F0, 3, "U  ");
  spit(plain / "loads" / "track01.bin", track);
  spit(plain / "loads" / "disc.cue", "FILE \"track01.bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n");
  const fs::path loads = plain / "loads" / "disc.cue";
  const segarecomp::mod::DiscOpened opened = segarecomp::mod::open_disc(loads);
  expect(opened.disc.has_value(), "native mod: the synthetic disc loads (" + opened.rejection.message + ")");
  const std::string disc_identity = opened.disc ? opened.disc->identity() : std::string(64, 'a');
  const auto package_with = [&](const std::string &name, const std::string &bios) {
    spit(plain / name / "main.luau", "return {}\n");
    spit(plain / name / "mod.toml", "[mod]\nauthor = \"tests\"\nid = \"native-mod\"\nversion = \"1.0.0\"\nname = \"Native mod\"\nlicense = \"CC0-1.0\"\n[target]\nplatform = \"sega-cd\"\ndisc_identity = \"" + disc_identity +
                                        "\"\n[bios]\n" + bios + "[[source]]\nkind = \"luau-source\"\npath = \"main.luau\"\n");
    const auto loaded = segarecomp::mod::load_project(plain / name);
    expect(loaded.ok, "native mod: the synthetic package packs (" + loaded.rejection.message + ")");
    const std::vector<std::uint8_t> bytes = segarecomp::mod::pack_package(loaded.manifest, loaded.files);
    spit(plain / (name + ".segapatch"), std::string(bytes.begin(), bytes.end()));
    return segarecomp::mod::read_package_file(plain / (name + ".segapatch")).identity;
  };
  const std::string digest = "requirement = \"digest\"\nsha256s = [\"" + sha(bios_bytes) + "\"]\n";
  const std::string bios_only = package_with("mod", digest), native_too = package_with("mod-native", digest + "native_firmware = \"supported\"\n");
  const char *const not_declared = "does not say that it works with the Segarecomp firmware";
  for (const bool edits : {false, true}) {
    build.package = plain / "mod.segapatch"; build.package_identity = bios_only; build.edits_disc = edits;
    const auto refused = run(build);
    expect(refused.first == BuildOutcome::failed && logged().empty() && refused.second.find(not_declared) != std::string::npos, "native build: a mod that only names a BIOS is refused before the product starts (" + refused.second + ")");
  }
  build.package = plain / "mod-native.segapatch"; build.package_identity = native_too; build.edits_disc = false; build.cue = loads;
  (void)run(build);   // the product double reports no mod, so the result is not accepted; the request is what is checked
  expect(logged().find(" --firmware native ") != std::string::npos && logged().find("--bios") == std::string::npos && logged().find(" --mod-identity " + native_too + " --variant-identity ") != std::string::npos,
         "native build: a mod that supports it is built with the native firmware " + logged());
  SDL_unsetenv_unsafe("FAKE_SCD_PROGRAM");
  SDL_unsetenv_unsafe("FAKE_BUILD_ARGS_LOG");
  SDL_unsetenv_unsafe("SEGARECOMP_CACHE_DIR");
  {   // a package is refused when it is chosen, and a hand-edited record with a mod never runs or builds it
    const PatchPreview preview = preview_patch(*e, plain / "mod.segapatch", f.cue);
    expect(!preview.ok && preview.error.find(not_declared) != std::string::npos, "native mod: choosing a package that does not support it says so (" + preview.error + ")");
    LibraryEntry real = *e;
    real.sega_cd.cue_path = loads.string(); real.sega_cd.cue_sha256 = scd::hash_file(loads, scd::max_cue_bytes).sha256; real.sega_cd.disc_identity.clear();
    const PatchPreview accepted = preview_patch(real, plain / "mod-native.segapatch", loads);
    expect(accepted.ok && accepted.fits_game, "native mod: a package that supports it verifies without any BIOS (" + accepted.error + ")");
    const auto install = [&](const std::string &identity, const char *file) {
      InstalledPatch p;
      p.identity = identity; p.mod_trust = "luau"; p.effective_sha256 = disc_identity;
      fs::create_directories(lib / "patches");
      fs::copy_file(plain / file, lib / "patches" / (identity + ".segapatch"), fs::copy_options::overwrite_existing);
      e->patches.push_back(p);
      return check_installed_scd_mod(*e, identity, lib);
    };
    expect(install(bios_only, "mod.segapatch") == scd::Refusal::native_mod_unsupported, "native mod: one that a hand-edited library claims is refused at play");
    expect(install(native_too, "mod-native.segapatch") == scd::Refusal::none && scd_variant_status(*e, native_too, lib).refusal == scd::Refusal::program_missing, "native mod: an installed one waits for its own program");
  }
  fs::remove(f.cue);
  expect(scd::quick_status(rec).refusal == scd::Refusal::cue_missing, "native status: a moved disc asks for the disc, never for a BIOS");
}

// Moving in-game saves between two versions of one disc: what a medium is, what may be replaced, what is kept, and that nothing else is ever written.
std::string medium_with(const std::vector<std::pair<std::string, unsigned>> &files, char fill = 'd') {   // names (11 characters) and block counts, through the runtime's codec (checked elsewhere against an independent model)
  std::vector<std::uint8_t> bytes = scd::formatted_backup_ram(), dirty(SCD_BRAM_MAX_BLOCKS);
  ScdBramImage image{bytes.data(), dirty.data(), SCD_BRAM_MAX_BLOCKS};
  for (const auto &f : files) {
    const std::vector<std::uint8_t> payload(SCD_BRAM_BLOCK, static_cast<std::uint8_t>(fill));
    const std::uint32_t start = scd_bram_append_start(&image);
    for (unsigned b = 0; b < f.second; ++b) scd_bram_store(&image, start + b, SCD_BRAM_MODE_PLAIN, payload.data());
    expect(scd_bram_append(&image, reinterpret_cast<const std::uint8_t *>(f.first.data()), SCD_BRAM_MODE_PLAIN, f.second) == SCD_BRAM_OK, "save import: fixture medium");
  }
  return std::string(bytes.begin(), bytes.end());
}

void test_save_import(const fs::path &base) {
  const fs::path dir = base / "saves", from = dir / "a" / "backup-ram.bin", to = dir / "b" / "backup-ram.bin";
  fs::remove_all(dir);
  const std::string two = medium_with({{"SAVE_ONE___", 3}, {"SAVE_TWO   ", 1}}), other = medium_with({{"OLD_SAVE___", 2}}, 'o');
  const auto empty_bytes = scd::formatted_backup_ram();
  const std::string empty(empty_bytes.begin(), empty_bytes.end());
  std::string wrong_counters = two;   // the free counter (a repeat code at $1FD0) says one block too many; every block is correctly encoded
  scd_bram_repeat_put(reinterpret_cast<std::uint8_t *>(wrong_counters.data()) + 0x2000U - SCD_BRAM_BLOCK + 0x10U, 125U);
  using M = scd::MediumState;
  using S = scd::SaveImport;

  // ---- the states of a medium ----
  expect(scd::inspect_backup_ram(from).state == M::missing, "medium: missing");
  const auto state_of = [&](const std::string &bytes) { spit(from, bytes); return scd::inspect_backup_ram(from).state; };
  expect(state_of(std::string(100, 'x')) == M::unreadable && state_of(two + "x") == M::unreadable && state_of("") == M::unreadable, "medium: another size than 8 KiB");
  expect(state_of(std::string(0x2000, '\0')) == M::unformatted && state_of(std::string(0x2000, '\x5a')) == M::unformatted, "medium: unformatted");
  expect(state_of(wrong_counters) == M::inconsistent, "medium: wrong counters are inconsistent");
  {
    std::string damaged = two;
    for (std::size_t i = 0; i < 40; ++i) damaged[0x2000U - 2U * SCD_BRAM_BLOCK + i] = static_cast<char>(damaged[0x2000U - 2U * SCD_BRAM_BLOCK + i] ^ 0x7C);
    expect(state_of(damaged) == M::inconsistent && state_of(medium_with({{"SAME_NAME__", 1}, {"SAME_NAME__", 1}})) == M::inconsistent, "medium: an unreadable directory and two files of one name are inconsistent");
  }
  expect(state_of(empty) == M::empty, "medium: a new console's backup RAM is empty");
  expect(state_of(two) == M::files, "medium: files");
  const scd::SaveMedium medium = scd::inspect_backup_ram(from);
  expect(medium.files.size() == 2U && medium.files[0].name == "SAVE_ONE___" && medium.files[0].blocks == 3U && medium.files[1].name == "SAVE_TWO" && medium.files[1].blocks == 1U && medium.sha256 == sha(two) &&
             scd::describe_medium(medium) == "2 files: SAVE_ONE___ (3 blocks), SAVE_TWO (1 block)",
         "medium: the files with their names and sizes (" + scd::describe_medium(medium) + ")");
  expect(state_of(medium_with({{std::string("A\x01") + "\xff_______ ", 1}})) == M::files && scd::inspect_backup_ram(from).files[0].name == "A??_______", "medium: only printable characters of a name are shown");
  fs::remove(from);
  fs::create_directories(from);
  expect(scd::inspect_backup_ram(from).state == M::unreadable, "medium: a folder is not a save");
  fs::remove_all(from);
  {
    std::error_code ec;
    spit(dir / "real.bin", two);
    fs::create_symlink(dir / "real.bin", from, ec);
    if (!ec) {
      expect(scd::inspect_backup_ram(from).state == M::unreadable, "medium: a symbolic link is not followed");
      fs::remove(from);
      fs::create_symlink(dir / "nowhere.bin", from, ec);
      expect(scd::inspect_backup_ram(from).state == M::unreadable, "medium: a dangling link is not 'missing'");
      fs::remove(from);
    }
  }

  // ---- what can be imported, and from what ----
  const auto refused_source = [&](S want, const std::string &what) {
    spit(to, other);
    const scd::SaveImportPlan p = scd::plan_save_import(from, to);
    expect(p.step == want && !p.possible() && scd::import_saves(p, true).outcome == want && slurp(to) == other && std::distance(fs::directory_iterator(to.parent_path()), fs::directory_iterator()) == 1, "import: the source is refused and nothing is written: " + what);
  };
  refused_source(S::source_missing, "missing");
  spit(from, "short"); refused_source(S::source_unreadable, "wrong size");
  spit(from, std::string(0x2000, '\0')); refused_source(S::source_unformatted, "unformatted");
  spit(from, wrong_counters); refused_source(S::source_inconsistent, "wrong counters");
  spit(from, empty); refused_source(S::source_empty, "no files");

  // ---- direct: the destination is missing or empty ----
  spit(from, two);
  fs::remove_all(to.parent_path());
  scd::SaveImportPlan plan = scd::plan_save_import(from, to);
  scd::SaveImportResult done = scd::import_saves(plan, false);
  expect(plan.step == S::ready && plan.keep_as.empty() && done.outcome == S::imported && done.kept.empty() && slurp(to) == two, "import: a game without a save receives the whole medium, byte for byte");
  expect(scd::plan_save_import(from, to).step == S::nothing_to_do && scd::import_saves(scd::plan_save_import(from, to), true).outcome == S::nothing_to_do, "import: identical media: nothing to do");
  expect(scd::plan_save_import(from, from).step == S::nothing_to_do, "import: a save onto itself does nothing");
  spit(to, empty);
  expect(scd::import_saves(scd::plan_save_import(from, to), false).outcome == S::imported && slurp(to) == two && std::distance(fs::directory_iterator(to.parent_path()), fs::directory_iterator()) == 1, "import: an empty medium is written directly, no extra file is left");

  // ---- replaced only when confirmed, and kept first ----
  for (const std::string &held : {other, wrong_counters, std::string(0x2000, '\x5a')}) {
    fs::remove_all(to.parent_path());
    spit(to, held);
    plan = scd::plan_save_import(from, to);
    expect(plan.step == S::needs_replace && plan.keep_as.filename() == "backup-ram.kept-1.bin" && scd::import_saves(plan, false).outcome == S::needs_replace && slurp(to) == held && !fs::exists(plan.keep_as), "import: what the destination holds is not replaced without a confirmation");
    done = scd::import_saves(plan, true);
    expect(done.outcome == S::imported && done.kept == plan.keep_as && slurp(done.kept) == held && slurp(to) == two, "import: confirmed: the old bytes are kept beside it, the new ones are in place");
  }
  spit(to, other);
  spit(to.parent_path() / "backup-ram.kept-2.bin", "the user's own file");
  plan = scd::plan_save_import(from, to);
  spit(plan.keep_as, "taken after the plan was shown");
  expect(plan.keep_as.filename() == "backup-ram.kept-3.bin", "import: the next free name is used");
  done = scd::import_saves(plan, true);
  expect(done.outcome == S::imported && done.kept.filename() == "backup-ram.kept-4.bin" && slurp(done.kept) == other && slurp(to.parent_path() / "backup-ram.kept-2.bin") == "the user's own file" &&
             slurp(to.parent_path() / "backup-ram.kept-3.bin") == "taken after the plan was shown" && slurp(to.parent_path() / "backup-ram.kept-1.bin") == std::string(0x2000, '\x5a'),
         "import: kept copies never overwrite each other or anything else");

  // ---- changed since the plan; a failed write; an unreadable destination ----
  spit(to, other);
  plan = scd::plan_save_import(from, to);
  spit(to, medium_with({{"NEWER_SAVE_", 1}}));
  expect(scd::import_saves(plan, true).outcome == S::changed && slurp(to) == medium_with({{"NEWER_SAVE_", 1}}), "import: a destination that changed after the plan is not replaced");
  spit(to, other);
  plan = scd::plan_save_import(from, to);
  spit(from, other);
  expect(scd::import_saves(plan, true).outcome == S::changed && slurp(to) == other, "import: a source that changed after the plan is not copied");
  spit(from, two);
  fs::remove_all(to.parent_path());
  spit(to, other);
  spit(dir / "b" / "backup-ram.bin.tmp" / "in-the-way", "x");   // the temporary file of the atomic write cannot be created
  plan = scd::plan_save_import(from, to);
  done = scd::import_saves(plan, true);
  expect(done.outcome == S::write_failed && slurp(to) == other && slurp(done.kept) == other, "import: a failed write leaves the previous destination in place");
  fs::remove(to);
  expect(scd::import_saves(scd::plan_save_import(from, to), false).outcome == S::write_failed && !fs::exists(to), "import: a failed write into a game without a save leaves none");
  fs::remove_all(to.parent_path());
  spit(to, "not a save");
  expect(scd::plan_save_import(from, to).step == S::destination_unreadable && scd::import_saves(scd::plan_save_import(from, to), true).outcome == S::destination_unreadable && slurp(to) == "not a save", "import: a destination that is no 8 KiB file is never replaced");
  expect(slurp(from) == two, "import: the source is byte-identical after everything above");
}

void test_experimental_policy(const fs::path &base, const fs::path &fake) {
  expect(scd_build_policy_arguments(ScdBuildMode::compatibility).empty(), "policy: Compatibility passes no policy option to the product (the legacy command)");
  expect((scd_build_policy_arguments(ScdBuildMode::optimized) == std::vector<std::string>{"--aot-policy", "optimized", "--aot-model", "gen2"}), "policy: the experimental choice is the product's own option, nothing else");
  expect((scd_build_policy_arguments(ScdBuildMode::file_first) == std::vector<std::string>{"--file-first", "structural"}), "file-first: the product's own option, and no aot policy option");
  {
    const auto ff = scd_build_policy_arguments(ScdBuildMode::file_first), op = scd_build_policy_arguments(ScdBuildMode::optimized);
    bool overlap = false;
    for (const auto &a : ff) for (const auto &b : op) overlap = overlap || a == b;
    expect(!overlap && std::find(ff.begin(), ff.end(), "--aot-policy") == ff.end() && std::find(op.begin(), op.end(), "--file-first") == op.end(),
           "file-first and Optimized are one choice: no request carries both option families (the product CLI refuses the pair)");
  }
  expect(ScdBuildRequest{}.mode == ScdBuildMode::file_first && ScdBuildRequest{}.default_mode, "default: a build request is File-first unless another mode is chosen (ADR 0363)");
  expect((scd_build_policy_arguments(ScdBuildMode::file_first, true) == std::vector<std::string>{"--file-first", "auto"}), "default: an unchosen File-first asks the product to fall back where the disc cannot be listed");
  const std::string selective =
      "{\"status\":\"ok\",\"aot_policy\":{\"requested\":\"optimized\",\"experimental\":true,\"effective\":\"selective\",\"fallback\":false,\"reason\":\"none\",\"failed_image\":\"\","
      "\"k_sha256\":\"ab\",\"broad_entries\":10439,\"admitted_entries\":9280,\"m3_images\":1,\"m3_broad_entries\":1865,\"m3_admitted_entries\":706,\"images\":[{\"name\":\"bios\",\"broad_entries\":1}]},\"frontier\":null}";
  const auto sel = read_scd_policy_report(selective);
  expect(sel.present && sel.requested == "optimized" && sel.effective == "selective" && !sel.fallback && sel.broad_entries == 10439 && sel.admitted_entries == 9280 && sel.m3_images == 1 && sel.m3_admitted_entries == 706,
         "policy: the product's aot_policy member is read (requested, effective, no fallback, counts)");
  expect(scd_policy_sentence(sel).find("706 of the 1865") != std::string::npos && scd_policy_sentence(sel).find("Experimental") != std::string::npos &&
             scd_policy_sentence(sel).find("uncompiled entry") != std::string::npos && scd_policy_sentence(sel).find("console firmware and the game's boot code stay fully compiled") != std::string::npos,
         "policy: the summary says it is experimental, how much it compiled, and that it can stop at an uncompiled entry");
  const std::string fallback =
      "{\"aot_policy\":{\"requested\":\"optimized\",\"experimental\":true,\"effective\":\"broad\",\"fallback\":true,\"reason\":\"rom_size\",\"failed_image\":\"main:bios\","
      "\"broad_entries\":10,\"admitted_entries\":0,\"images\":[]}}";
  const auto fb = read_scd_policy_report(fallback);
  expect(fb.fallback && fb.effective == "broad" && fb.reason == "rom_size" && scd_policy_sentence(fb).find("fell back: rom_size") != std::string::npos &&
             scd_policy_sentence(fb).find("Experimental Optimized: the program") == std::string::npos,
         "policy: a fallback is stated as Compatibility with the exact reason, never as an experimental result");
  const auto compat = read_scd_policy_report("{\"aot_policy\":{\"requested\":\"compatibility\",\"effective\":\"broad\",\"fallback\":false,\"reason\":\"none\",\"images\":[]}}");
  expect(compat.present && scd_policy_sentence(compat).empty() && !read_scd_policy_report("{\"status\":\"ok\"}").present && scd_policy_sentence(read_scd_policy_report("{}")).empty(),
         "policy: a Compatibility build (or an older product without the member) says nothing about the experiment");
  expect(scd::is_uncompiled_entry_stop("entry_not_compiled") && scd::is_uncompiled_entry_stop("image_entry_not_compiled") && !scd::is_uncompiled_entry_stop("pcm_unsupported") &&
             !scd::is_uncompiled_entry_stop("") && !scd::is_uncompiled_entry_stop("code_bytes_mismatch"),
         "policy: only the uncompiled-entry stops offer the Compatibility rebuild");
  // SEG-103-T007: file-first is read from status.json.file_first, independently of aot_policy
  const std::string file_first_status =
      "{\"status\":\"ok\",\"aot_policy\":{\"requested\":\"compatibility\",\"effective\":\"broad\",\"fallback\":false,\"reason\":\"none\",\"images\":[]},"
      "\"file_first\":{\"policy\":\"file_first.v2:structural:max_bytes=524288:max_offsets=0\",\"files\":131,\"oversize_files\":4,\"duplicate_files\":4,\"no_structure_files\":2,\"complete\":false,"
      "\"images\":120,\"compiled_offsets\":1536888,\"refused_reasons\":{}},\"frontier\":null}";
  const auto ffr = read_scd_file_first_report(file_first_status);
  expect(ffr.present && !ffr.complete && ffr.files == 131 && ffr.images == 120 && ffr.oversize_files == 4 && ffr.no_structure_files == 2 && ffr.compiled_offsets == 1536888,
         "file-first: the product's file_first member is read (counts, complete = false)");
  expect(scd_effective_build_mode(file_first_status) == "file_first" && read_scd_policy_report(file_first_status).requested == "compatibility",
         "file-first: the effective mode comes from file_first although the aot_policy member says compatibility");
  expect(scd_file_first_sentence(ffr).find("incomplete") != std::string::npos && scd_file_first_sentence(ffr).find("uncompiled entry") != std::string::npos &&
             scd_file_first_sentence(ffr).find("every eligible file") == std::string::npos,
         "file-first: an incomplete inventory is never described as complete");
  expect(scd_effective_build_mode(selective) == "optimized" && scd_effective_build_mode(fallback) == "compatibility" && scd_effective_build_mode("{\"status\":\"ok\"}") == "compatibility" &&
             !read_scd_file_first_report("{\"status\":\"ok\",\"file_first\":null}").present && !read_scd_file_first_report("{\"file_first\":{\"files\":1").present,
         "file-first: null, absent or malformed file_first claims nothing; Optimized and fallback read as before");
  expect(std::string(scd_build_mode_code(ScdBuildMode::file_first)) == "file_first" && std::string(scd::selected_build_mode(scd::EntryRecord{})) == "file_first" && scd::build_mode_is_default(scd::EntryRecord{}),
         "default: a record without a choice selects File-first");
  {
    scd::EntryRecord r;
    r.program_built_mode = "compatibility";   // a program of an earlier release: nothing says it is what the default builds
    expect(!scd::build_matches_selection(r), "default: an earlier Compatibility program is not what the default builds");
    r.program_file_first_inventory = "unavailable";
    expect(scd::build_matches_selection(r), "default: a Compatibility build of a disc that cannot be listed is what the default builds");
    scd::select_build_mode(r, "file_first");
    expect(!scd::build_matches_selection(r), "an explicit File-first is not satisfied by it");
    scd::select_build_mode(r, "compatibility");
    expect(scd::build_matches_selection(r) && !scd::build_mode_is_default(r), "an explicit Compatibility is");
  }
  {
    scd::EntryRecord r;
    scd::select_build_mode(r, "file_first");
    expect(r.file_first && !r.experimental_m3 && std::string(scd::selected_build_mode(r)) == "file_first", "file-first: selecting it");
    scd::select_build_mode(r, "optimized");
    expect(!r.file_first && r.experimental_m3, "file-first: selecting Optimized clears file-first (never both)");
    scd::select_build_mode(r, "compatibility");
    expect(!r.file_first && !r.experimental_m3 && r.compatibility_chosen && std::string(scd::selected_build_mode(r)) == "compatibility", "default: an explicit Compatibility is recorded and kept");
  }
  // persistence: written only when chosen, kept when the game is added again, byte-identical records otherwise
  Fixture f(base, fake, "policyfx");
  scd::ImportResult imp;
  const scd::EntryRecord rec = imported(f, &imp);
  const fs::path file = base / "policyfx-catalog.json";
  fs::remove(file);
  {
    Catalog c(file);
    c.load();
    auto added = c.import_sega_cd(rec, "Game", 1800000000);
    expect(added.entry != nullptr && scd::build_mode_is_default(added.entry->sega_cd) && !added.entry->sega_cd.program_experimental, "policy: a new game has no chosen mode (File-first)");
    expect(c.save() && slurp(file).find("experimental") == std::string::npos, "policy: a record that never chose the option is written without the members");
    expect(slurp(file).find("file_first") == std::string::npos && slurp(file).find("program_built_mode") == std::string::npos, "file-first: a record that never chose it is byte-compatible (no new members)");
    added.entry->sega_cd.experimental_m3 = true;
    added.entry->sega_cd.program_experimental = true;
    expect(c.save() && slurp(file).find("\"experimental_m3\": true") != std::string::npos, "policy: the choice and the program's effective policy are persisted");
  }
  {
    Catalog c(file);
    expect(c.load() == CatalogLoad::loaded, "policy: reload");
    LibraryEntry *e = c.find("sega-cd", scd::entry_identity(rec.bios_sha256, rec.cue_sha256));
    expect(e != nullptr && e->sega_cd.experimental_m3 && e->sega_cd.program_experimental, "policy: the choice survives a reload");
    const auto again = c.import_sega_cd(scd::import_entry({f.bios, f.cue, {}}).record, "Game", 1800000100);
    expect(again.entry->sega_cd.experimental_m3 && again.entry->sega_cd.program_experimental && !again.entry->sega_cd.program.path.empty(),
           "policy: adding the same game again keeps the user's choice and the program's policy");
    expect(again.entry->sega_cd.program_built_mode == "optimized", "migration: a record written by an earlier release (program_experimental only) reads as an Optimized-built program");
  }
  {   // SEG-103-T007: the file-first selection and the built mode persist and migrate
    const fs::path file2 = base / "policyfx-catalog2.json";
    fs::remove(file2);
    {
      Catalog c(file2);
      c.load();
      auto added = c.import_sega_cd(rec, "Game", 1800000000);
      scd::select_build_mode(added.entry->sega_cd, "file_first");
      added.entry->sega_cd.program_built_mode = "compatibility";
      expect(c.save() && slurp(file2).find("\"file_first\": true") != std::string::npos && slurp(file2).find("\"program_built_mode\": \"compatibility\"") != std::string::npos &&
                 slurp(file2).find("experimental_m3") == std::string::npos,
             "file-first: the selection and the (different) built mode are persisted separately");
    }
    {
      Catalog c(file2);
      expect(c.load() == CatalogLoad::loaded, "file-first: reload");
      LibraryEntry *e = c.find("sega-cd", scd::entry_identity(rec.bios_sha256, rec.cue_sha256));
      expect(e != nullptr && e->sega_cd.file_first && !e->sega_cd.experimental_m3 && e->sega_cd.program_built_mode == "compatibility" && std::string(scd::selected_build_mode(e->sega_cd)) == "file_first",
             "file-first: the selection survives a reload and is not reinterpreted as the built mode");
      const auto again = c.import_sega_cd(scd::import_entry({f.bios, f.cue, {}}).record, "Game", 1800000100);
      expect(again.entry->sega_cd.file_first && again.entry->sega_cd.program_built_mode == "compatibility", "file-first: adding the game again keeps the selection and how the program was built");
      e->sega_cd.program.mtime = -4644358762LL;   // a non-Unix file-clock epoch gives a negative stamp; it must survive a reload (else a reopened launcher calls a built program changed)
      e->sega_cd.program_built_mode = "file_first";
      e->sega_cd.program_file_first_inventory = "incomplete";
      e->sega_cd.program_outcome = "executable_unresolved_frontier";
      e->sega_cd.program_stop = "entry_not_compiled";
      expect(c.save() && slurp(file2).find("\"program_file_first_inventory\": \"incomplete\"") != std::string::npos, "file-first: an incomplete inventory is persisted as incomplete");
      {
        Catalog again(file2);
        again.load();
        LibraryEntry *g = again.find("sega-cd", scd::entry_identity(rec.bios_sha256, rec.cue_sha256));
        expect(g != nullptr && g->sega_cd.program.mtime == -4644358762LL && g->sega_cd.program_built_mode == "file_first" && g->sega_cd.program_file_first_inventory == "incomplete",
               "file-first: a negative import stamp and the built mode round-trip");
        expect(g != nullptr && g->sega_cd.program_outcome == "executable_unresolved_frontier" && g->sega_cd.program_stop == "entry_not_compiled", "outcome: the program's build outcome and stop survive a reload");
      }
    }
    {   // hand-edited and invalid values
      std::string text = slurp(file2);
      const auto at = text.find("\"file_first\": true");
      text.replace(at, 18, "\"experimental_m3\": true, \"file_first\": true");
      const auto built = text.find("\"program_built_mode\": \"file_first\"");
      text.replace(built, 34, "\"program_built_mode\": \"bogus\"");
      std::ofstream(file2, std::ios::binary) << text;
      Catalog c(file2);
      expect(c.load() == CatalogLoad::loaded, "file-first: reload of a hand-edited record");
      LibraryEntry *e = c.find("sega-cd", scd::entry_identity(rec.bios_sha256, rec.cue_sha256));
      expect(e != nullptr && e->sega_cd.experimental_m3 && !e->sega_cd.file_first && std::string(scd::selected_build_mode(e->sega_cd)) == "optimized" && e->sega_cd.program_built_mode.empty() &&
                 e->sega_cd.program_file_first_inventory.empty(),
             "file-first: both flags read as Optimized, an unknown built mode reads as unknown, an inventory without a file-first program is dropped");
    }
  }
}

// SEG-150-T005: the Add game review of a CUE (tracks named, typed unsupported layouts, cancel) and the remembered BIOS profiles (identity, revalidation, store).
std::string bios_with_region(char region, std::size_t size = 0x400U) {
  std::string image(size, '\0');
  image.replace(0x100, 4, "SEGA");
  image[0x1F0] = region;
  return image;
}

void test_review_core(const fs::path &base) {
  const fs::path dir = base / "review";
  fs::create_directories(dir);
  using V = scd::DiscInspection::Verdict;
  {  // missing track files are named (file names only), not a path; a complete set of names reaches the disc parser
    spit(dir / "gone.cue", "FILE \"Game (Track 1).bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\nFILE \"Game (Track 2).bin\" BINARY\n  TRACK 02 AUDIO\n    INDEX 01 00:00:00\n");
    spit(dir / "Game (Track 1).bin", track1);
    const scd::DiscInspection one = scd::inspect_disc(dir / "gone.cue");
    expect(one.verdict == V::tracks_missing && one.reason == "tracks_missing", "review: a missing track file is the typed tracks_missing verdict");
    expect(one.files.size() == 2U && one.files[0].found && one.files[0].name == "Game (Track 1).bin" && !one.files[1].found && one.files[1].name == "Game (Track 2).bin", "review: every named file reports found / missing in CUE order");
    expect(one.detail.find("Game (Track 2).bin") != std::string::npos && one.detail.find(u8(dir)) == std::string::npos && one.next_action.find("same folder") != std::string::npos, "review: the missing file is named without a path and the next action says where to put it");
    expect(!one.cue_sha256.empty() && one.title == "gone", "review: the CUE digest and the title come from the sheet");
  }
  {  // the layout is the product parser's: a raw track without sync is its own typed reason; a data track that is not a Sega CD disc is the boot reason
    spit(dir / "raw.cue", "FILE \"raw.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n");
    spit(dir / "raw.bin", std::string(2352U * 20U, 'x'));
    const scd::DiscInspection raw = scd::inspect_disc(dir / "raw.cue");
    expect(raw.verdict == V::unsupported && raw.reason == "raw_sync" && raw.detail.find("raw_sync") != std::string::npos && raw.next_action.find("MODE1/2048") != std::string::npos, "review: an unsupported layout is refused with the product's own typed reason and a next action");
    spit(dir / "plain.cue", "FILE \"plain.bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n");
    spit(dir / "plain.bin", std::string(2048U * 20U, 'x'));
    const scd::DiscInspection plain = scd::inspect_disc(dir / "plain.cue");
    expect(plain.verdict == V::unsupported && plain.reason == "system_id", "review: a data disc that is not a Sega CD disc is refused with its typed boot reason");
    spit(dir / "unsafe.cue", "FILE \"../outside.bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n");
    const scd::DiscInspection unsafe = scd::inspect_disc(dir / "unsafe.cue");
    expect(unsafe.verdict == V::tracks_missing && !unsafe.files[0].found, "review: a track outside the CUE's folder is never looked up (it counts as missing)");
    std::string many;
    for (int i = 0; i < 9; ++i) { many += "FILE \"t" + std::to_string(i) + ".bin\" BINARY\n  TRACK " + std::to_string(10 + i) + " AUDIO\n    INDEX 01 00:00:00\n"; spit(dir / ("t" + std::to_string(i) + ".bin"), "x"); }
    spit(dir / "many.cue", many);
    const scd::DiscInspection nine = scd::inspect_disc(dir / "many.cue");
    expect(nine.verdict == V::unsupported && nine.reason == "too_many_files", "review: more files than the runtime's table holds is refused before any hashing");
    spit(dir / "empty.cue", "REM nothing\n");
    expect(scd::inspect_disc(dir / "empty.cue").reason == "no_files", "review: a sheet with no FILE line names no track");
    spit(dir / "huge.cue", std::string(70000, ' '));
    expect(scd::inspect_disc(dir / "huge.cue").reason == "cue_unreadable" && scd::inspect_disc(dir / "nothing.cue").reason == "cue_unreadable", "review: a missing or oversized CUE is cue_unreadable");
  }
  {  // cancel: a cancelled check reports cancelled and reads nothing
    std::atomic<bool> cancel{true};
    expect(scd::inspect_disc(dir / "raw.cue", &cancel).verdict == V::cancelled, "review: a cancelled disc check is cancelled, not a verdict on the disc");
  }
  {  // BIOS identity, region (from the header only), and revalidation at use time
    const scd::BiosCheck usa = [&] { spit(dir / "usa.bin", bios_with_region('U')); return scd::check_bios_file(dir / "usa.bin"); }();
    expect(usa.state == scd::BiosCheckState::ok && usa.region == "USA" && usa.sha256 == sha(bios_with_region('U')) && usa.size == 0x400U, "bios: identity is the SHA-256 and the region is what the header declares");
    spit(dir / "eur.bin", bios_with_region('E'));
    spit(dir / "jpn.bin", bios_with_region('J'));
    expect(scd::check_bios_file(dir / "eur.bin").region == "Europe" && scd::check_bios_file(dir / "jpn.bin").region == "Japan", "bios: Europe and Japan headers");
    spit(dir / "plainbios.bin", bios_bytes);
    expect(scd::check_bios_file(dir / "plainbios.bin").region.empty(), "bios: no recognizable header means no region is claimed");
    std::string both = bios_with_region('U');
    both[0x1F1] = 'E';
    expect(scd::bios_region_of_image(std::vector<std::uint8_t>(both.begin(), both.end())).empty(), "bios: a header naming several regions claims none");
    expect(scd::check_bios_file(dir / "usa.bin", usa.sha256).state == scd::BiosCheckState::ok, "bios: the same file revalidates");
    expect(scd::check_bios_file(dir / "eur.bin", usa.sha256).state == scd::BiosCheckState::changed, "bios: other content at the remembered place is 'changed'");
    expect(scd::check_bios_file(dir / "moved.bin", usa.sha256).state == scd::BiosCheckState::missing, "bios: a moved file is 'missing'");
    spit(dir / "big.bin", std::string(0x20001U, 'x'));
    expect(scd::check_bios_file(dir / "big.bin").state == scd::BiosCheckState::too_large, "bios: more than 128 KiB is refused");
    expect(std::string(scd::bios_check_code(scd::BiosCheckState::changed)) == "bios_changed" && !scd::bios_check_message(scd::BiosCheckState::missing).empty(), "bios: every state has a stable code and a plain sentence");
  }
  {  // the profile store: round trip, newest first, one per identity, damaged / newer / malformed content is ignored
    const fs::path file = dir / "store" / "sega-cd-bios.json";
    expect(scd::load_bios_profiles(file).empty(), "store: a missing file is empty");
    std::vector<scd::BiosProfile> list;
    scd::BiosProfile a;
    a.sha256 = sha(bios_with_region('U'));
    a.size = 0x400U;
    a.region = "USA";
    a.path = u8(dir / "usa.bin");
    a.verified_at = 100;
    scd::BiosProfile b = a;
    b.sha256 = sha(bios_with_region('E'));
    b.region = "Europe";
    b.path = u8(dir / "eur.bin");
    scd::remember_bios_profile(list, a);
    scd::remember_bios_profile(list, b);
    scd::BiosProfile moved = a;
    moved.path = u8(dir / "elsewhere" / "usa.bin");
    scd::remember_bios_profile(list, moved);
    expect(list.size() == 2U && list[0].sha256 == a.sha256 && list[0].path == moved.path && list[1].sha256 == b.sha256, "store: one profile per identity, a re-remembered one moves to the front with its new location");
    expect(scd::save_bios_profiles(list, file), "store: saved");
    expect(!fs::exists(fs::path(file).concat(".tmp")) && !fs::exists(fs::path(file).concat(".new")), "store: no temporary file is left (atomic write)");
    const auto back = scd::load_bios_profiles(file);
    expect(back.size() == 2U && back[0].sha256 == a.sha256 && back[0].region == "USA" && back[0].path == moved.path && back[1].region == "Europe", "store: reloads exactly");
    const std::string text = slurp(file);
    expect(text.find("\"schema\": 1") != std::string::npos && text.find("trust") == std::string::npos, "store: schema 1; a location is stored, never a trust flag");
    spit(file, "{\"schema\":1,\"profiles\":[{\"sha256\":\"zz\",\"path\":\"x\",\"size\":10},{\"sha256\":\"" + a.sha256 + "\",\"path\":\"/p\",\"size\":10,\"region\":\"Mars\",\"future_member\":true},{\"sha256\":\"" + a.sha256 + "\",\"path\":\"/dup\",\"size\":10}]}");
    const auto odd = scd::load_bios_profiles(file);
    expect(odd.size() == 1U && odd[0].region.empty() && odd[0].path == "/p", "store: a malformed digest is dropped, an unknown region is not claimed, a duplicate identity and unknown members are ignored");
    spit(file, "{\"schema\":2,\"profiles\":[]}");
    expect(scd::load_bios_profiles(file).empty(), "store: a newer schema is ignored, not misread");
    spit(file, "not json");
    expect(scd::load_bios_profiles(file).empty(), "store: a damaged file is empty, never fatal");
    spit(file, "{\"schema\":1,\"profiles\":[],\"pad\":\"" + std::string((1U << 20U) + 16U, 'x') + "\"}");
    expect(scd::load_bios_profiles(file).empty(), "store: a file over 1 MiB is treated as empty");
  }
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 3) { std::cerr << "usage: launcher_sega_cd_test <fake_scd_program> <fake_segarecomp>\n"; return 2; }
  const fs::path fake = fs::absolute(argv[1]);
  const fs::path base = fs::temp_directory_path() / "segarecomp_launcher_sega_cd_test";
  fs::remove_all(base);
  fs::create_directories(base);
  SDL_setenv_unsafe("FAKE_SCD_MODE", "", 1);
  SDL_unsetenv_unsafe("FAKE_SCD_MODE");
  test_identity_and_hash(base);
  test_claims();
  test_import_and_status(base, fake);
  test_claims_against_files(base, fake);
  test_run_arguments_and_outcomes(base, fake);
  test_backup_ram(base);
  test_backup_persistence(base, fake);
  test_catalog(base, fake);
  test_mod_variants(base, fake);
  test_default_mode_and_overlay_records(base, fake);
  test_build_status();
  test_build_job(base, fake, fs::absolute(argv[2]));
  test_native_firmware(base, fake, fs::absolute(argv[2]));
  test_save_import(base);
  test_experimental_policy(base, fake);
  test_review_core(base);
  std::cout << failures << " failures\n";
  return failures == 0 ? 0 : 1;
}
