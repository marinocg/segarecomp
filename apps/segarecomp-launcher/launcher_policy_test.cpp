// SEG-047-T009 (ADR 0096): the launcher's AOT-policy contract, without a window: Compatibility is the default, the two modes never share a
// cache entry, Optimized is Genesis-only, and the build status is read from the machine-readable `aot_policy` member (requested /
// effective / fallback / stable reason) with visible fallback wording. Project-authored synthetic status files only.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include "launcher_core.hpp"

namespace fs = std::filesystem;
using namespace launcher;

namespace {
int failures = 0;
void expect(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
  }
}

fs::path write_status(const fs::path &dir, const std::string &name, const std::string &body) {
  const fs::path entry = dir / name;
  fs::create_directories(entry);
  std::ofstream(entry / "status.json", std::ios::binary) << body;
  return entry;
}
}  // namespace

int main(int argc, char **argv) {
  const fs::path dir = fs::temp_directory_path() / "segarecomp-launcher-policy-test";
  fs::remove_all(dir);
  fs::create_directories(dir);

  Layout layout;
  layout.root = dir / "pkg";
  layout.runtime = layout.root / "runtime" / "platforms" / "genesis";   // the shipped replacement and catalog files (absent here) are part of a build's identity (ADR 0291)
  const bool have_cli = argc > 1;  // optional: the real `segarecomp` binary (product-provided policy identity)
  if (have_cli) layout.cli = argv[1];
  RomView genesis;
  genesis.sha256 = std::string(64, 'a');
  genesis.platform_id = "genesis";
  genesis.supported_platform = true;
  RomView sms = genesis;
  sms.platform_id = "master-system";
  sms.mapper = "sega";

  // Compatibility is the default; Optimized is a Genesis-only policy.
  expect(genesis.aot_policy == "compatibility" && !genesis.optimized(), "Compatibility is the default");
  expect(genesis.supports_optimized() && !sms.supports_optimized(), "Optimized is offered for Genesis only");

  // Cache identity: modes never alias; Compatibility keeps the historical key; Master System ignores the request.
  const auto compat_entry = entry_dir(genesis, layout);
  RomView optimized = genesis;
  optimized.aot_policy = "optimized";
  expect(optimized.optimized(), "Optimized is selectable for Genesis");
  expect(entry_dir(optimized, layout) != compat_entry, "Compatibility and Optimized have different cache entries");

  // SEG-055: console region (run-time only) and the advanced H-interrupt alias discovery (default off, part of the cache identity).
  expect(genesis.supports_region() && !sms.supports_region() && genesis.region == "usa", "the region selector is Genesis only and defaults to USA NTSC");
  expect(!genesis.hint_alias_discovery && genesis.supports_hint_alias_discovery() && !sms.supports_hint_alias_discovery(), "alias discovery defaults off and is Genesis only");
  {
    const char *before_raw = SDL_getenv("SEGARECOMP_GENESIS_REGION");
    const std::string process_region_before_text = before_raw ? before_raw : "";
    const char *process_region_before = before_raw ? process_region_before_text.c_str() : nullptr;
    RomView japan = genesis, europe = genesis, discovery = genesis;
    japan.region = "japan";
    europe.region = "europe";
    discovery.hint_alias_discovery = true;
    // Region is run-time configuration: switching it reuses the same compiled artifact (identical cache entry); discovery changes the program.
    expect(entry_dir(japan, layout) == compat_entry && entry_dir(europe, layout) == compat_entry, "switching region reuses the same compiled artifact");
    expect(entry_dir(discovery, layout) != compat_entry, "alias discovery selects a different cache entry");
    expect(entry_dir(discovery, layout) == entry_dir(discovery, layout), "discovery cache identity is deterministic");
    RomView discovery_opt = discovery;
    discovery_opt.aot_policy = "optimized";
    expect(entry_dir(discovery_opt, layout) != entry_dir(optimized, layout), "discovery also separates Optimized entries");
    RomView sms_discovery = sms;
    sms_discovery.hint_alias_discovery = true;
    expect(entry_dir(sms_discovery, layout) == entry_dir(sms, layout), "Master System ignores discovery (non-Genesis paths unchanged)");

    // Every known profile (including the PAL approximation) and non-Genesis launches are launchable; only an unknown region name is refused.
    expect(launch_refusal(europe).empty() && launch_refusal(japan).empty() && launch_refusal(genesis).empty() && launch_refusal(sms).empty(),
           "Europe PAL, USA, Japan and Master System are launchable");
    expect(clean_title("SONIC THE             HEDGEHOG 3                ") == "SONIC THE HEDGEHOG 3" && clean_title("  A\x01\xC3\xA9" "B \t C  ") == "A B C" &&
               clean_title("\x01\x02").empty(), "titles lose padding, control bytes and non-ASCII noise");
    {
      const auto header = [](const std::string &domestic, const std::string &overseas) {
        std::vector<std::uint8_t> rom(0x200, 0x20U);
        std::copy(domestic.begin(), domestic.end(), rom.begin() + 0x120);
        std::copy(overseas.begin(), overseas.end(), rom.begin() + 0x150);
        return rom;
      };
      expect(genesis_header_title(header("BARE KNUCKLE", "STREETS OF RAGE"), false, "x") == "STREETS OF RAGE",
             "the international name is preferred unless the cartridge is Japan-only");
      expect(genesis_header_title(header("BARE KNUCKLE", "STREETS OF RAGE"), true, "x") == "BARE KNUCKLE", "Japan-only cartridges show the domestic name");
      expect(genesis_header_title(header("\x82" "f\x82n\x82k\x82" "c\x82" "d\x82m\x81@\x82`\x82w\x82" "d", ""), true, "x") == "GOLDEN AXE",
             "Shift-JIS full-width Latin decodes to ASCII");
      expect(genesis_header_title(header("\x83}\x83" "C\x83P", "MICHAEL JACKSON\x85" "FS MOONWALKER"), true, "Michael Jackson's Moonwalker (JUE) [!]") ==
                 "Michael Jackson's Moonwalker",
             "unreadable fields fall back to the tag-free file name, never to hex escapes");
      expect(genesis_header_title(std::vector<std::uint8_t>(0x200, 0U), false, "Game (E)") == "Game", "an empty header uses the file name");
    }
    expect(region_coverage_note("japan", "japan").empty() && region_coverage_note("", "usa").empty() && region_coverage_note("japan", "usa").find("not covered") != std::string::npos,
           "a run-time region other than the observed Z80 region is flagged; unknown/older entries and the observed region are not");
    {
      const fs::path dir = fs::temp_directory_path() / "segarecomp-observed-region-test";
      fs::create_directories(dir);
      { std::ofstream(dir / "status.json") << "{\"status\":\"ok\",\"z80\":{\"outcome\":\"converged\",\"observed_region\":\"japan\",\"images\":2}}"; }
      expect(read_observed_region(dir) == "japan", "status.json z80.observed_region is read");
      { std::ofstream(dir / "status.json") << "{\"z80\":{\"observed_region\":\"mars\"}}"; }
      expect(read_observed_region(dir).empty(), "an unknown observed region name is ignored");
      fs::remove_all(dir);
    }
    expect(region_note(europe.region).find("60 Hz is forced") != std::string::npos && region_note("usa").empty() && region_note("japan").empty(),
           "only PAL carries the 60 Hz-forced notice");
    expect(region_executable("usa") && region_executable("japan") && region_executable("europe") && !region_executable("bogus"), "the three profiles execute; unknown names do not");

    // The child environment (injectable seam): the selection is applied to the child's environment object, not the process environment,
    // and it overrides any inherited value, including for USA.
    SDL_Environment *inherited = SDL_CreateEnvironment(true);
    SDL_SetEnvironmentVariable(inherited, "SEGARECOMP_GENESIS_REGION", "japan", true);
    apply_game_environment(inherited, genesis);
    expect(std::string(SDL_GetEnvironmentVariable(inherited, "SEGARECOMP_GENESIS_REGION")) == "usa", "USA selection overrides an inherited Japan value");
    apply_game_environment(inherited, japan);
    expect(std::string(SDL_GetEnvironmentVariable(inherited, "SEGARECOMP_GENESIS_REGION")) == "japan", "Japan selection reaches the child environment");
    SDL_DestroyEnvironment(inherited);
    SDL_Environment *clean = SDL_CreateEnvironment(false);
    apply_game_environment(clean, sms);
    expect(SDL_GetEnvironmentVariable(clean, "SEGARECOMP_GENESIS_REGION") == nullptr, "a Master System launch sets no region variable");
    SDL_DestroyEnvironment(clean);
    const char *after = SDL_getenv("SEGARECOMP_GENESIS_REGION");
    expect((after == nullptr) == (process_region_before == nullptr) && (after == nullptr || std::string(after) == process_region_before),
           "the launcher's own process environment is untouched by the seam");

    // SEG-131: the player's data of a Genesis game -- full validated identities, in the library (never the build cache), vanilla and patched kept apart.
    {
      const fs::path library = fs::temp_directory_path() / "segarecomp-save-dir-test";
      fs::remove_all(library);
      SDL_SetEnvironmentVariable(SDL_GetEnvironment(), "SEGARECOMP_LIBRARY_DIR", library.string().c_str(), true);
      const std::string sha(64, 'a'), patch(64, 'b');
      RomView vanilla = genesis;
      vanilla.sha256 = sha;
      RomView patched = vanilla;
      patched.patch_identity = patch;
      RomView bad = vanilla;
      bad.sha256 = std::string(63, 'a');
      RomView upper = vanilla;
      upper.sha256 = std::string(64, 'A');
      RomView badpatch = patched;
      badpatch.patch_identity = "xyz";
      expect(genesis_save_dir(vanilla) == library / "saves" / "genesis" / sha / "vanilla", "vanilla data: <library>/saves/genesis/<sha256>/vanilla");
      expect(genesis_save_dir(patched) == library / "saves" / "genesis" / sha / "patches" / patch, "a patched version has its own data: .../patches/<patch identity>");
      expect(genesis_save_dir(vanilla) != genesis_save_dir(patched), "vanilla and patched data never share a folder by default");
      expect(genesis_save_dir(bad).empty() && genesis_save_dir(upper).empty() && genesis_save_dir(badpatch).empty() && genesis_save_dir(sms).empty(),
             "a malformed identity (short, upper-case, non-hex) or a non-Genesis game has no data folder");
      SDL_Environment *env = SDL_CreateEnvironment(true);
      SDL_SetEnvironmentVariable(env, "SEGARECOMP_SAVE_DIR", "/inherited", true);
      apply_game_environment(env, vanilla);
      expect(std::string(SDL_GetEnvironmentVariable(env, "SEGARECOMP_SAVE_DIR")) == genesis_save_dir(vanilla).string() && std::string(SDL_GetEnvironmentVariable(env, "SEGARECOMP_SAVE_VARIANT")) == "vanilla",
             "the child receives the folder and the 'vanilla' variant");
      apply_game_environment(env, patched);
      expect(std::string(SDL_GetEnvironmentVariable(env, "SEGARECOMP_SAVE_VARIANT")) == patch, "a patched child receives its patch identity as the variant");
      apply_game_environment(env, bad);
      expect(SDL_GetEnvironmentVariable(env, "SEGARECOMP_SAVE_DIR") == nullptr && SDL_GetEnvironmentVariable(env, "SEGARECOMP_SAVE_VARIANT") == nullptr,
             "an invalid identity clears any inherited save folder: the game gets no persistence");
      SDL_DestroyEnvironment(env);
      {  // SEG-132 (ADR 0279): a Master System game's save states -- keyed on the cartridge digest AND the declared mapper, in the library, never the build cache
        RomView one = sms;
        one.sha256 = sha;
        one.mapper = "sega";
        RomView other_mapper = one;
        other_mapper.mapper = "rom_only";
        RomView manifest = one;
        manifest.mapper.clear();
        manifest.mapper_manifest = "x.mapper.json";
        manifest.mapper_manifest_sha256 = std::string(64, 'c');
        RomView undeclared = one;
        undeclared.mapper.clear();
        RomView hostile = one;
        hostile.mapper = "../escape";
        RomView upper_sha = one;
        upper_sha.sha256 = std::string(64, 'A');
        expect(sms_save_dir(one) == library / "saves" / "master-system" / sha / "sega", "SMS states: <library>/saves/master-system/<sha256>/<mapper>");
        expect(sms_save_dir(one) != sms_save_dir(other_mapper), "a state of one mapping lives apart from another mapping of the same cartridge");
        RomView modded = one;   // SEG-147-T001: a patched Master System variant has its own folder, as on Genesis
        modded.luau_identity = patch;
        RomView bad_mod = one;
        bad_mod.luau_identity = "not-an-identity";
        expect(sms_save_dir(modded) == sms_save_dir(one) / "mods" / patch && sms_save_dir(bad_mod).empty(), "a Master System mod never shares Vanilla's data; an invalid identity gets none");
        {  // the identity a state binds to (ADR 0279): the modded program is told its EFFECTIVE image and its own variant, Vanilla the original and 'vanilla'
          RomView variant = modded;
          variant.luau_effective_sha256 = std::string(64, 'e');
          SDL_Environment *menv = SDL_CreateEnvironment(true);
          apply_game_environment(menv, variant);
          expect(std::string(SDL_GetEnvironmentVariable(menv, "SEGARECOMP_ROM_SHA256")) == variant.luau_effective_sha256 && std::string(SDL_GetEnvironmentVariable(menv, "SEGARECOMP_SAVE_VARIANT")) == patch &&
                     std::string(SDL_GetEnvironmentVariable(menv, "SEGARECOMP_SAVE_DIR")) == sms_save_dir(variant).string(),
                 "a Master System mod's save-state identity is its effective image and its package identity");
          apply_game_environment(menv, one);
          expect(std::string(SDL_GetEnvironmentVariable(menv, "SEGARECOMP_ROM_SHA256")) == sha && std::string(SDL_GetEnvironmentVariable(menv, "SEGARECOMP_SAVE_VARIANT")) == "vanilla",
                 "Vanilla's save-state identity is the original image");
          SDL_DestroyEnvironment(menv);
        }
        expect(sms_save_dir(manifest) == library / "saves" / "master-system" / sha / ("manifest-" + std::string(16, 'c')), "a sidecar mapper manifest keys the folder by its own digest");
        expect(sms_save_dir(undeclared).empty() && sms_save_dir(hostile).empty() && sms_save_dir(upper_sha).empty() && sms_save_dir(genesis).empty(),
               "no folder without a declared mapper, for a hostile mapper name, an upper-case digest or a non-SMS game");
        expect(game_save_dir(one) == sms_save_dir(one) && game_save_dir(vanilla) == genesis_save_dir(vanilla), "game_save_dir dispatches by console");
        SDL_Environment *senv = SDL_CreateEnvironment(true);
        SDL_SetEnvironmentVariable(senv, "SEGARECOMP_SAVE_DIR", "/inherited", true);
        apply_game_environment(senv, one);
        expect(std::string(SDL_GetEnvironmentVariable(senv, "SEGARECOMP_SAVE_DIR")) == sms_save_dir(one).string() && std::string(SDL_GetEnvironmentVariable(senv, "SEGARECOMP_SAVE_VARIANT")) == "vanilla",
               "the SMS child receives its folder and the 'vanilla' variant");
        apply_game_environment(senv, undeclared);
        expect(SDL_GetEnvironmentVariable(senv, "SEGARECOMP_SAVE_DIR") == nullptr, "an undeclared mapper clears any inherited save folder");
        SDL_DestroyEnvironment(senv);
      }
      {  // the viewer's reports in a finished session's run log
        const fs::path log = library / "run.log";
        { std::ofstream out(log); out << "noise\nVIEWER_PERSIST {\"event\":\"load\",\"status\":\"loaded\",\"detail\":\"cartridge.srm\"}\nVIEWER_PERSIST {\"event\":\"commit\",\"status\":\"stored\",\"detail\":\"cartridge.srm\"}\n"; }
        SaveOutcome ok = read_save_outcome(log);
        expect(ok.committed && !ok.commit_failed && !ok.load_refused, "a stored commit is reported");
        { std::ofstream out(log); out << "VIEWER_PERSIST {\"event\":\"commit\",\"status\":\"kept_previous\",\"detail\":\"disk full\"}\nVIEWER_PERSIST {\"event\":\"commit\",\"status\":\"not_clean_exit\",\"detail\":\"guest_stop\"}\n"; }
        SaveOutcome kept = read_save_outcome(log);
        expect(!kept.committed && kept.commit_failed && kept.detail == "disk full", "a failed commit is reported with its reason and never as stored; not_clean_exit claims nothing");
        { std::ofstream out(log); out << "VIEWER_PERSIST {\"event\":\"load\",\"status\":\"refused\",\"detail\":\"wrong size\"}\nVIEWER_PERSIST not json\n"; }
        SaveOutcome refused = read_save_outcome(log);
        expect(refused.load_refused && !refused.committed && refused.detail == "wrong size", "a refused save is reported; a malformed line is ignored");
        expect(!read_save_outcome(library / "missing.log").committed, "a missing log reports nothing");
      }
      SDL_UnsetEnvironmentVariable(SDL_GetEnvironment(), "SEGARECOMP_LIBRARY_DIR");
      fs::remove_all(library);
    }

    // Header region hints: both documented encodings; the lone 'E' is intrinsically ambiguous and keeps the default (explicit selection overrides).
    const auto hint = [](const char *text) { return region_hint_from_header_field(std::string(text)); };
    expect(hint("J").region == "japan" && !hint("J").ambiguous, "J alone selects Japan NTSC");
    expect(hint("JUE").region == "usa" && hint("U").region == "usa" && hint("JU").region == "usa", "an overseas NTSC declaration keeps USA");
    expect(hint("1").region == "japan" && hint("4").region == "usa" && hint("5").region == "usa" && hint("8").region == "europe", "hexadecimal bitfield digits (the shared libs/media policy: Europe-only -> europe)");
    expect(hint("E").region == "usa" && hint("E").ambiguous && hint("E               ").ambiguous, "a bare E is ambiguous and keeps the USA default");
    expect(hint("").region == "usa" && !hint("").ambiguous, "an empty field keeps the default");
  }
  expect(entry_dir(optimized, layout) == entry_dir(optimized, layout), "cache identity is deterministic");
  RomView other_rom = optimized;
  other_rom.sha256 = std::string(64, 'b');
  expect(entry_dir(other_rom, layout) != entry_dir(optimized, layout), "a different ROM selects a different entry");
  RomView sms_optimized = sms;
  sms_optimized.aot_policy = "optimized";
  expect(!sms_optimized.optimized() && entry_dir(sms_optimized, layout) == entry_dir(sms, layout), "Master System ignores the Optimized request");

  // SEG-049: the experimental model family is part of the cache identity; Compatibility ignores it; the product-provided policy identity binds the rest.
  RomView gen2 = optimized;
  gen2.aot_model = "gen2";
  expect(gen2.optimized_gen2() && !optimized.optimized_gen2() && !genesis.optimized_gen2(), "gen2 is an explicit opt-in of Optimized only");
  expect(entry_dir(gen2, layout) != entry_dir(optimized, layout) && entry_dir(gen2, layout) != compat_entry, "v1, gen2 and Compatibility never share an entry");
  RomView compat_gen2 = genesis;
  compat_gen2.aot_model = "gen2";
  expect(!compat_gen2.optimized_gen2() && entry_dir(compat_gen2, layout) == compat_entry, "a model request never changes a Compatibility entry");
  RomView sms_gen2 = sms_optimized;
  sms_gen2.aot_model = "gen2";
  expect(!sms_gen2.optimized_gen2() && entry_dir(sms_gen2, layout) == entry_dir(sms, layout), "Master System ignores the model request");
  if (have_cli) {
    const std::string c = product_policy_identity(layout, "compatibility", "v1"), v1 = product_policy_identity(layout, "optimized", "v1"),
                      g2 = product_policy_identity(layout, "optimized", "gen2");
    const auto hex64 = [](const std::string &s) { return s.size() == 64U && s.find_first_not_of("0123456789abcdef") == std::string::npos; };
    expect(hex64(c) && hex64(v1) && hex64(g2) && c != v1 && v1 != g2 && c != g2, "product-provided policy identities are distinct 64-hex digests");
    expect(g2 == product_policy_identity(layout, "optimized", "gen2"), "policy identity is stable (memoized)");
    // Entry reuse: only an entry whose recorded request and policy identity equal the current ones is reusable.
    const auto make_entry = [&](const std::string &name, const std::string &object) {
      const fs::path entry = write_status(dir, name, R"({"status":"ok","aot_policy":)" + object + "}");
      std::ofstream(entry_executable(entry), std::ios::binary) << "x";
      return entry;
    };
    const auto report = [](const std::string &requested, const std::string &model, const std::string &pid) {
      return R"({"requested":")" + requested + R"(","requested_model":")" + model + R"(","effective":"broad","fallback":false,"reason":"none","policy_identity":")" + pid + R"("})";
    };
    expect(entry_ready_for(make_entry("r1", report("optimized", "gen2", g2)), gen2, layout), "a matching gen2 entry is reusable");
    expect(!entry_ready_for(make_entry("r2", report("optimized", "v1", v1)), gen2, layout), "a v1 entry is never reused for a gen2 request");
    expect(!entry_ready_for(make_entry("r3", report("optimized", "gen2", g2)), optimized, layout), "a gen2 entry is never reused for a v1 request");
    expect(!entry_ready_for(make_entry("r4", report("compatibility", "none", c)), optimized, layout), "a Compatibility entry is never reused for Optimized");
    expect(!entry_ready_for(make_entry("r5", report("optimized", "v1", v1)), genesis, layout), "an Optimized entry is never reused for Compatibility");
    expect(!entry_ready_for(make_entry("r6", report("optimized", "gen2", std::string(64U, '0'))), gen2, layout), "a stale policy identity (changed model/schema/contract) is rebuilt");
    expect(!entry_ready_for(make_entry("r8", R"({"requested":"optimized","requested_model":"gen2","effective":"broad","fallback":false,"reason":"none"})"), gen2, layout),
           "a missing recorded policy identity is refused when the product identity is known (fail closed)");
    expect(entry_ready_for(make_entry("r7", report("compatibility", "none", c)), genesis, layout), "a matching Compatibility entry is reusable");
    // ---- fail-closed identity (PR #94 correction) ----
    const auto entry_with = [&](const std::string &name, const std::string &requested, const std::string &model, const std::string &pid) {
      return make_entry(name, report(requested, model, pid));
    };
    const std::string good_v1 = v1, good_g2 = g2;
    expect(entry_ready_for(entry_with("m1", "optimized", "v1", good_v1), optimized, layout), "matching v1 identity: reuse accepted");
    expect(entry_ready_for(entry_with("m2", "optimized", "gen2", good_g2), gen2, layout), "matching gen2 identity: reuse accepted");
    expect(!entry_ready_for(entry_with("m3", "optimized", "v1", good_g2), optimized, layout), "a v1 request never reuses an entry carrying the gen2 identity");
    expect(!entry_ready_for(entry_with("m4", "optimized", "gen2", good_v1), gen2, layout), "a gen2 request never reuses an entry carrying the v1 identity");
    expect(!entry_ready_for(entry_with("m5", "optimized", "gen2", good_g2), optimized, layout) && !entry_ready_for(entry_with("m6", "optimized", "v1", good_v1), gen2, layout),
           "v1 and gen2 never reuse one another's entries");
    expect(!entry_ready_for(entry_with("m7", "optimized", "v1", std::string(64U, 'f')), optimized, layout), "a different recorded identity refuses reuse");
    // Identity unavailable: the tool path does not exist yet. Reuse is refused for v1 and gen2, Compatibility is unaffected, nothing is deleted.
    Layout broken = layout;
    broken.cli = dir / "no-such-tool" / "segarecomp-missing";
    expect(product_policy_identity(broken, "optimized", "v1").empty() && product_policy_identity(broken, "optimized", "gen2").empty(), "lookup fails without the tool");
    const fs::path keep_v1 = entry_with("u1", "optimized", "v1", good_v1), keep_g2 = entry_with("u2", "optimized", "gen2", good_g2);
    expect(!entry_ready_for(keep_v1, optimized, broken) && !entry_ready_for(keep_g2, gen2, broken), "identity unavailable: Optimized reuse refused (v1 and gen2)");
    expect(fs::exists(entry_executable(keep_v1)) && fs::exists(keep_v1 / "status.json"), "a failed lookup deletes nothing");
    expect(entry_ready_for(entry_with("u3", "compatibility", "none", c), genesis, broken), "Compatibility reuse needs no product identity");
    const fs::path legacy = write_status(dir, "u4", R"({"status":"ok"})");
    std::ofstream(entry_executable(legacy), std::ios::binary) << "x";
    expect(entry_ready_for(legacy, genesis, broken), "a historical Compatibility entry without the member stays reusable");
    expect(!entry_ready_for(legacy, optimized, broken), "a historical entry never satisfies Optimized");
    expect(entry_ready_for(entry_with("u5", "compatibility", "none", c), genesis, broken), "Compatibility regression");
    {
      RomView sms_rom = sms;
      const fs::path sms_entry = write_status(dir, "u6", R"({"status":"ok"})");
      std::ofstream(entry_executable(sms_entry), std::ios::binary) << "x";
      expect(entry_ready_for(sms_entry, sms_rom, broken), "Master System does not depend on the product identity");
    }
    // The per-frame (UI-thread) query never starts the tool: a failed lookup leaves it empty (and is not memoized), and it is instantaneous.
    expect(product_policy_identity_cached(broken, "optimized", "v1").empty() && product_policy_identity_cached(broken, "optimized", "gen2").empty(),
           "the memo-only query is empty after a failed lookup (no negative cache, no spawn)");
    // Recovery: the same path becomes a working tool; the earlier failure was not memoized.
    fs::create_directories(broken.cli.parent_path());
    fs::copy_file(argv[1], broken.cli, fs::copy_options::overwrite_existing);
    expect(product_policy_identity(broken, "optimized", "v1") == good_v1 && product_policy_identity(broken, "optimized", "gen2") == good_g2, "recovery: lookup succeeds later");
    expect(entry_ready_for(keep_v1, optimized, broken) && entry_ready_for(keep_g2, gen2, broken), "recovery: the matching entries are reusable again");
    expect(product_policy_identity_cached(broken, "optimized", "v1") == good_v1 && product_policy_identity_cached(broken, "optimized", "gen2") == good_g2 &&
               product_policy_identity_cached(layout, "optimized", "other-model").empty(),
           "the memo-only query returns exactly what a successful lookup memoized, per tool/policy/model key");
    // Cache key: an unavailable identity never selects the directory of a verified entry.
    Layout missing = layout;
    missing.cli = dir / "gone" / "segarecomp-missing";
    expect(entry_dir(optimized, missing) != entry_dir(optimized, layout) && entry_dir(gen2, missing) != entry_dir(gen2, layout), "an unavailable identity selects a different directory");
  } else {
    expect(product_policy_identity(layout, "optimized", "gen2").empty(), "no tool, no identity (the key then still separates by policy and model)");
  }

  // Machine-readable status.
  const auto compat = read_policy_report(write_status(dir, "c",
      R"({"status":"ok","stage":"done","aot_policy":{"requested":"compatibility","effective":"broad","fallback":false,"reason":"none","identity":"x"},"z":1})"));
  expect(compat.present && compat.requested == "compatibility" && compat.effective == "broad" && !compat.fallback, "Compatibility report");
  expect(policy_summary(compat) == "Compatibility build", "Compatibility wording");
  const auto good = read_policy_report(write_status(dir, "o",
      R"({"status":"ok","aot_policy":{"requested":"optimized","effective":"ml_region","fallback":false,"reason":"none","model":"seg046-features-v1","k":5}})"));
  expect(good.present && good.effective == "ml_region" && !good.fallback && good.reason == "none", "Optimized report");
  expect(policy_summary(good) == "Optimized build", "Optimized wording");
  const auto fell = read_policy_report(write_status(dir, "f",
      R"({"status":"ok","aot_policy":{"requested":"optimized","effective":"broad","fallback":true,"reason":"validator_rejected"}})"));
  expect(fell.present && fell.fallback && fell.reason == "validator_rejected" && fell.effective == "broad", "fallback report");
  expect(policy_summary(fell).find("unavailable") != std::string::npos && policy_summary(fell).find("Compatibility") != std::string::npos,
         "a fallback is stated, never silent");
  const auto exact = read_policy_report(write_status(dir, "e",
      R"({"aot_policy":{"requested":"optimized","effective":"admission_plan","fallback":false,"reason":"exact_plan_precedence"}})"));
  expect(policy_summary(exact) == "Optimized build (exact map)", "exact-map wording");
  const auto g2report = read_policy_report(write_status(dir, "g",
      R"({"status":"ok","aot_policy":{"requested":"optimized","requested_model":"gen2","effective":"ml_region_gen2","fallback":false,"reason":"none","fallback_class":"none","model_family":"gen2","model":"1125870828","rank_policy":"B35","selected_ppm":350097,"admitted_ppm":351832,"validator":"accepted","policy_identity":"aa","identity":"bb"}})"));
  expect(g2report.present && g2report.effective == "ml_region_gen2" && g2report.model_family == "gen2" && g2report.selected_ppm == 350097 && g2report.admitted_ppm == 351832 &&
             g2report.validator == "accepted" && g2report.requested_model == "gen2" && g2report.rank_policy == "B35",
         "gen2 report fields");
  expect(policy_summary(g2report) == "Optimized build (experimental model)", "gen2 wording");
  const std::string details = policy_details(g2report);
  expect(details.find("Selected: 35.0 %") != std::string::npos && details.find("Admitted: 35.1 %") != std::string::npos && details.find("Validator: accepted") != std::string::npos &&
             details.find("Model family: gen2") != std::string::npos,
         "advanced details: " + details);
  const auto g2fell = read_policy_report(write_status(dir, "gf",
      R"({"aot_policy":{"requested":"optimized","requested_model":"gen2","effective":"broad","fallback":true,"reason":"prune_rejected","fallback_class":"proposal_rejected","model_family":"none","validator":"not_run"}})"));
  expect(g2fell.fallback && policy_summary(g2fell).find("unavailable") != std::string::npos && policy_details(g2fell).find("proposal_rejected") != std::string::npos &&
             policy_details(g2fell).find("fell back") != std::string::npos,
         "gen2 fallback is stated, never silent");
  expect(!read_policy_report(write_status(dir, "n", R"({"status":"ok"})")).present, "older status without the member");
  expect(!read_policy_report(dir / "missing").present, "missing status");
  expect(policy_summary(PolicyReport{}).empty(), "nothing to say without a report");

  // ADR 0291: the audio implementation of a build comes only from its own recorded `audio_implementation` member.
  {
    const std::string native_status = R"({"status":"ok","genesis_audio":"native","audio_implementation":{"schema":2,"requested":"auto","kind":"native_driver","selection":"automatic",)"
        R"("reason":"original_aot_failure_verified_replacement","catalog_revision":1,"native_implementation_version":1,"replacement_available":true,"save_states":"supported",)"
        R"("driver":"gems","version":"2.5","version_evidence":"address_map_and_tables","implementation_version":1,"coverage":"complete","verification":"reference_checked",)"
        R"("identity":"f68e547d7dec54d2","native_images":1,"original_images":1,"original_driver_rewrites_own_code":true,)"
        R"("static_code_write_candidates":9,"original_aot":{"outcome":"structural_code_mismatch","fault_frame":4},"audio_status":"supported","observed":{"window_frames":600,"fault":"none","commands":17,"sequences":7,"dac_samples":19615,"ticks":571}}})";
    const auto native = read_audio_report(write_status(dir, "audio_native", native_status));
    expect(native.state == AudioReport::State::known && native.kind == "native_driver" && native.driver == "gems" && native.version == "2.5" && native.selection == "automatic" &&
               native.save_states == "supported" && native.implementation_version == 1 && native.verification == "reference_checked" && native.observed_fault == "none" &&
               native.commands == 17 && native.sequences == 7 && native.rewrites_own_code,
           "a native GEMS record is read field by field");
    expect(audio_headline(native) == "Native GEMS 2.5", "native headline names the driver and version");
    const std::string native_text = audio_detail(native);
    for (const char *phrase : {"Automatically selected for a verified GEMS driver image", "Independently reimplemented in native C11", "Verified against the original driver's command and chip-access behavior",
                               "Original Z80 not executed for that driver", "Save states and rewind supported", "Timing is event-accurate rather than instruction-cycle-accurate",
                               "rewrites its own executable code", "this executable's playback has not itself been verified", "met no unsupported operation", "Implementation version 1"})
      expect(native_text.find(phrase) != std::string::npos, std::string("native detail states: ") + phrase + " in: " + native_text);
    // ADR 0318: a Krisalis record is read by the same reader; its wording names the family and the published revision, never GEMS
    {
      std::string krisalis = native_status;
      for (const auto &[from, to] : {std::pair<std::string, std::string>{"\"driver\":\"gems\",\"version\":\"2.5\",\"version_evidence\":\"address_map_and_tables\"", "\"driver\":\"krisalis\",\"version\":\"3\",\"version_evidence\":\"published_code_identity\""}})
        krisalis.replace(krisalis.find(from), from.size(), to);
      const auto k = read_audio_report(write_status(dir, "audio_krisalis", krisalis));
      expect(k.state == AudioReport::State::known && k.driver == "krisalis" && k.version == "3" && k.commands == 17, "a native Krisalis record is read field by field");
      expect(audio_headline(k) == "Native Krisalis (revision 3)", "the Krisalis headline names the family and the revision");
      const std::string k_text = audio_detail(k);
      expect(k_text.find("verified Krisalis driver image") != std::string::npos && k_text.find("published Krisalis revision 3") != std::string::npos && k_text.find("GEMS") == std::string::npos,
             "the Krisalis detail never names GEMS: " + k_text);
      std::string other = krisalis;
      other.replace(other.find("\"driver\":\"krisalis\""), 18, "\"driver\":\"other\"");
      expect(read_audio_report(write_status(dir, "audio_other_driver", other)).state == AudioReport::State::unknown, "an unknown native driver family is never interpreted");
    }
    // build-qualified is worded differently from independently verified, and a fault in the start-up run is stated
    std::string qualified = native_status;
    qualified.replace(qualified.find("reference_checked"), 17, "build_qualified");
    qualified.replace(qualified.find("\"fault\":\"none\""), 14, "\"fault\":\"unsupported_sample\"");
    qualified.replace(qualified.find("\"supported\",\"observed\""), 11, "\"degraded\"");
    const auto qualified_report = read_audio_report(write_status(dir, "audio_qualified", qualified));
    expect(qualified_report.state == AudioReport::State::known && qualified_report.audio_status == "degraded" &&
               audio_detail(qualified_report).find("Build-qualified only") != std::string::npos && audio_detail(qualified_report).find("unsupported_sample") != std::string::npos &&
               audio_detail(qualified_report).find("Verified against") == std::string::npos,
           "build-qualified and a recorded fault are stated plainly");
    // a developer override is disclosed as such, never as automatic
    std::string overridden = native_status;
    overridden.replace(overridden.find("\"selection\":\"automatic\""), 24, "\"selection\":\"developer_override\"");
    overridden.replace(overridden.find("original_aot_failure_verified_replacement"), 41, "developer_override");
    const auto override_report = read_audio_report(write_status(dir, "audio_override", overridden));
    expect(override_report.state == AudioReport::State::known && audio_detail(override_report).find("developer override") != std::string::npos &&
               audio_detail(override_report).find("Automatically selected") == std::string::npos,
           "a developer override is not presented as automatic selection");
    // an earlier-schema native record (an explicit option of an earlier build) is read, and does not claim save states
    const auto old_native = read_audio_report(write_status(dir, "audio_old_native",
        R"({"audio_implementation":{"schema":1,"requested":"gems","kind":"native_driver","selection":"explicit","driver":"gems","version":"2.5","coverage":"complete","verification":"reference_checked","audio_status":"supported","observed":{"fault":"none"}}})"));
    expect(old_native.state == AudioReport::State::known && audio_headline(old_native) == "Native GEMS 2.5" && audio_detail(old_native).find("Save states are not available in this older build") != std::string::npos &&
               audio_detail(old_native).find("Automatically selected") == std::string::npos && audio_detail(old_native).find("Save states and rewind supported") == std::string::npos,
           "an older native record is read without claiming what it never recorded");
    const auto aot = read_audio_report(write_status(dir, "audio_aot",
        R"({"audio_implementation":{"schema":2,"requested":"auto","kind":"original_z80_aot","selection":"automatic","reason":"original_supported","save_states":"supported","audio_status":"supported","structural_alternatives":{"requested":false,"images":0,"bytes":0,"entries":0,"forms":0,"images_dropped":0}}})"));
    expect(audio_headline(aot) == "Original Z80 (generated-native)" && audio_detail(aot).find("Not a replacement driver") != std::string::npos && audio_detail(aot).find("alternative") == std::string::npos &&
               audio_detail(aot).find("Degraded") == std::string::npos,
           "original AOT Z80 is not described as a replacement");
    const auto old_aot = read_audio_report(write_status(dir, "audio_old_aot",
        R"({"audio_implementation":{"schema":1,"requested":"original","kind":"original_z80_aot","selection":"default","audio_status":"supported","structural_alternatives":{"requested":false,"forms":0}}})"));
    expect(old_aot.state == AudioReport::State::known && audio_headline(old_aot) == "Original Z80 (generated-native)", "an older original record is still read");
    const auto alternatives = read_audio_report(write_status(dir, "audio_alt",
        R"({"audio_implementation":{"schema":2,"requested":"auto","kind":"original_z80_aot","selection":"automatic","reason":"original_supported","audio_status":"supported","structural_alternatives":{"requested":true,"images":1,"bytes":11,"entries":7,"forms":13,"images_dropped":0}}})"));
    expect(audio_headline(alternatives) == "Original Z80 (generated-native)" && audio_detail(alternatives).find("13 compiled structural alternative forms") != std::string::npos,
           "compiled structural alternatives are disclosed on the original path");
    const auto auto_alt = read_audio_report(write_status(dir, "audio_auto_alt",
        R"({"audio_implementation":{"schema":2,"requested":"auto","kind":"original_z80_aot","selection":"automatic","reason":"original_with_structural_alternatives","save_states":"supported","audio_status":"supported","original_aot":{"outcome":"structural_code_mismatch","fault_frame":190},"structural_alternatives":{"requested":true,"images":1,"bytes":2,"entries":4,"forms":4,"images_dropped":0}}})"));
    expect(auto_alt.state == AudioReport::State::known && audio_headline(auto_alt) == "Original Z80 (generated-native, with structural alternatives)" &&
               audio_detail(auto_alt).find("Automatically selected") != std::string::npos && audio_detail(auto_alt).find("4 compiled structural alternative forms") != std::string::npos &&
               audio_detail(auto_alt).find("Not a replacement driver") != std::string::npos && audio_detail(auto_alt).find("Degraded") == std::string::npos &&
               audio_detail(auto_alt).find("Independently reimplemented") == std::string::npos,
           "automatically selected structural alternatives are disclosed, not described as a replacement driver or as degraded");
    const auto degraded = read_audio_report(write_status(dir, "audio_degraded",
        R"({"audio_implementation":{"schema":2,"requested":"auto","kind":"original_z80_aot","selection":"automatic","reason":"no_verified_replacement","audio_status":"degraded","degraded_reason":"structural_code_mismatch","structural_alternatives":{"requested":false,"forms":0}}})"));
    expect(audio_headline(degraded) == "Original Z80 (generated-native)" && audio_detail(degraded).find("Degraded: structural code mutation") != std::string::npos &&
               audio_detail(degraded).find("Music is not supported") != std::string::npos && audio_detail(degraded).find("Independently reimplemented") == std::string::npos,
           "a degraded original is disclosed separately and claims no music support");
    // fail closed
    const auto none = read_audio_report(write_status(dir, "audio_none", R"({"status":"ok","aot_policy":{"requested":"compatibility","effective":"broad"}})"));
    expect(none.state == AudioReport::State::not_recorded && audio_headline(none) == "Not recorded", "an older build without the member says Not recorded");
    expect(read_audio_report(dir / "audio_missing").state == AudioReport::State::not_recorded, "no status file at all says Not recorded");
    for (const char *bad : {
             R"({"audio_implementation":{"schema":2,"selection":"automatic","reason":"original_aot_failure_verified_replacement","kind":"native_driver","driver":"other","verification":"reference_checked","coverage":"complete","audio_status":"supported"}})",
             R"({"audio_implementation":{"schema":3,"selection":"automatic","reason":"original_supported","kind":"native_driver","driver":"gems","verification":"reference_checked","coverage":"complete","audio_status":"supported"}})",
             R"({"audio_implementation":{"schema":2,"selection":"automatic","reason":"original_aot_failure_verified_replacement","kind":"native_driver","driver":"gems","verification":"exact","coverage":"complete","audio_status":"supported"}})",
             R"({"audio_implementation":{"schema":2,"selection":"automatic","reason":"original_aot_failure_verified_replacement","kind":"native_driver","driver":"gems","verification":"reference_checked","coverage":"full","audio_status":"supported"}})",
             R"({"audio_implementation":{"schema":2,"selection":"automatic","reason":"original_aot_failure_verified_replacement","kind":"native_driver","driver":"gems","verification":"reference_checked","coverage":"partial","audio_status":"supported"}})",
             R"({"audio_implementation":{"schema":2,"selection":"guessed","reason":"original_supported","kind":"original_z80_aot","audio_status":"supported"}})",
             R"({"audio_implementation":{"schema":2,"selection":"automatic","reason":"because","kind":"original_z80_aot","audio_status":"supported"}})",
             R"({"audio_implementation":{"schema":2,"selection":"automatic","reason":"original_supported","save_states":"yes","kind":"original_z80_aot","audio_status":"supported"}})",
             R"({"audio_implementation":{"schema":2,"selection":"automatic","reason":"original_supported","kind":"mystery","audio_status":"supported"}})",
             R"({"audio_implementation":{"schema":2,"selection":"automatic","reason":"original_supported","kind":"original_z80_aot","audio_status":"partial"}})",
             R"({"audio_implementation":{"schema":2,"kind":"native_driver","driver":"gems","verif)",
             R"({"audio_implementation":[1,2,3]})"}) {
      const auto report = read_audio_report(write_status(dir, "audio_bad", bad));
      expect(report.state != AudioReport::State::known && report.kind.empty() && audio_headline(report) != "Native GEMS 2.5" &&
                 (audio_detail(report).find("nothing is assumed") != std::string::npos || audio_detail(report).find("nothing is inferred") != std::string::npos),
             std::string("a record that is not understood is never a claim: ") + bad);
    }
    const auto weird_fault = read_audio_report(write_status(dir, "audio_weird",
        R"({"audio_implementation":{"schema":2,"selection":"automatic","reason":"original_aot_failure_verified_replacement","kind":"native_driver","driver":"gems","version":"<script>","verification":"build_qualified","coverage":"complete","audio_status":"supported","observed":{"fault":"Bad Value!","commands":-3}}})"));
    expect(weird_fault.version == "unknown" && weird_fault.observed_fault == "unknown" && weird_fault.commands == -1, "free text in the record is never displayed as-is");
    // switching the implementation of a rebuilt entry changes what is shown (the same entry directory, a new status)
    write_status(dir, "audio_rebuilt", native_status);
    expect(audio_headline(read_audio_report(dir / "audio_rebuilt")) == "Native GEMS 2.5", "before the rebuild");
    write_status(dir, "audio_rebuilt", R"({"audio_implementation":{"schema":2,"requested":"auto","kind":"original_z80_aot","selection":"automatic","reason":"original_supported","audio_status":"supported"}})");
    expect(audio_headline(read_audio_report(dir / "audio_rebuilt")) == "Original Z80 (generated-native)", "after a rebuild with the original driver");
    // there is no per-game option: nothing about the sound implementation is part of a game's selection, and the cache identity of a Genesis build is the historical one plus the
    // identity of what the build may choose from (the replacement's implementation version and the catalog revision), so a product that ships a changed replacement never reuses an older program
    expect(entry_dir(genesis, layout) == compat_entry, "a Genesis build's identity depends on its selection only (and the shipped replacement/catalog versions)");
    expect(entry_dir(sms, layout) == entry_dir(sms, layout), "Master System builds are unaffected");
    {
      const fs::path runtime_files = layout.runtime / "runtime";
      fs::create_directories(runtime_files);
      const auto write_file = [](const fs::path &p, const std::string &text) { std::ofstream(p) << text; };
      write_file(runtime_files / "gems_native.h", "#define GEMS_NATIVE_IMPLEMENTATION_VERSION 1u\n");
      write_file(runtime_files / "gems_driver_catalog.inc", "GEMS_CATALOG_REVISION(1)\n");
      const fs::path first = entry_dir(genesis, layout);
      write_file(runtime_files / "gems_native.h", "#define GEMS_NATIVE_IMPLEMENTATION_VERSION 2u\n");
      const fs::path new_implementation = entry_dir(genesis, layout);
      write_file(runtime_files / "gems_driver_catalog.inc", "GEMS_CATALOG_REVISION(2)\n");
      const fs::path new_catalog = entry_dir(genesis, layout);
      expect(first != new_implementation && new_implementation != new_catalog && first != new_catalog, "a changed native implementation version or catalog revision selects a fresh cache entry");
      expect(entry_dir(sms, layout) == entry_dir(sms, layout) && entry_dir(genesis, layout) == new_catalog, "and the identity is deterministic");
    }
  }

  // An AppImage is mounted somewhere new on every start: only there is the mount point left out of the identity.
  expect(install_identity("/tmp/.mount_a/usr/lib/segarecomp", "/home/p/S.AppImage", "/tmp/.mount_a") == "appimage:usr/lib/segarecomp" &&
         install_identity("/tmp/.mount_b/usr/lib/segarecomp", "/home/p/S.AppImage", "/tmp/.mount_b") == "appimage:usr/lib/segarecomp", "two mounts of an AppImage are one installation");
  expect(install_identity("/opt/segarecomp", nullptr, nullptr) == "/opt/segarecomp", "an ordinary installation keeps its path");
  expect(install_identity("/opt/segarecomp", "/x/Other.AppImage", "/tmp/.mount_c") == "/opt/segarecomp", "started from some other AppImage, it keeps its path");

  fs::remove_all(dir);
  if (failures != 0) return 1;
  std::cout << "launcher_policy_test: ok\n";
  return 0;
}
