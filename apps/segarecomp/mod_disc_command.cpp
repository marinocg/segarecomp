// The Sega CD disc commands of the modding platform (SEG-148-T002/T003, ADR 0328). Orchestration only: the verified edits, layout rules and code eligibility are libs/media (mod_disc), the build is
// the product's own `sega-cd build` run as a child process. One JSON object on stdout. Originals are only read; every derived disc is a local artifact inside the caller's output folder.
//
// `disc-build` never trusts an evidence file from the author: it builds the ORIGINAL disc itself, judges every planned write against what that build proved, materializes the patched disc, builds
// it under the variant identity and judges the writes again against the Patched build's own evidence.
//
// ADR 0363: a finished build keeps no patched disc. `disc-overlay.bin` holds the planned byte ranges; the Patched program reads the user's original disc with them laid over it. The materialized copy,
// the generated C and the pass folders are removed once the build is proven. Without `--file-first` the two builds are File-first where the disc's files can be listed (`off` opts out).
#include "mod_disc_command.hpp"

#include "mod_set_build.hpp"
#include "patch_archive.hpp"
#include "segarecomp/luau_api.hpp"
#include "process_run.hpp"
#include "segarecomp/machine/sega_cd/boot_contract.hpp"
#include "segarecomp/machine/sega_cd/dynamic_images.hpp"
#include "segarecomp/machine/sega_cd/file_candidates.hpp"
#include "segarecomp/machine/sega_cd/file_first.hpp"
#include "segarecomp/mod_disc.hpp"
#include "segarecomp/mod_set.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace segarecomp_cli {

namespace {

namespace fs = std::filesystem;
namespace scd = segarecomp::machine::sega_cd;
using namespace segarecomp;

std::string esc(const std::string &s) {
  std::string o;
  for (const char c : s) {
    if (c == '"' || c == '\\') { o.push_back('\\'); o.push_back(c); }
    else if (static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) < 0x7F) o.push_back(c);
    else o.push_back('?');
  }
  return o;
}

int refuse(const mod::Rejection &r) {
  std::cout << "{\"ok\":false,\"class\":\"" << esc(r.code) << "\",\"error\":\"" << esc(r.message) << "\"}\n";
  return 1;
}

int usage() {
  std::cerr << "usage:\n" << kModDiscUsage;
  return 2;
}

std::string digest_of(const std::string &text) { return sha256_hex({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()}); }

bool read_text(const fs::path &path, std::uintmax_t limit, std::string &out) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec) || fs::file_size(path, ec) > limit || ec) return false;
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  out = text.str();
  return static_cast<bool>(in);
}

// The SHA-256 of a file, streamed (a disc overlay may hold whole tracks); "" when it cannot be read.
std::string file_digest(const fs::path &path) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) return {};
  std::ifstream in(path, std::ios::binary);
  Sha256Stream sha;
  std::vector<char> chunk(1U << 20U);
  while (in) {
    in.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
    sha.update({reinterpret_cast<const std::uint8_t *>(chunk.data()), static_cast<std::size_t>(in.gcount())});
  }
  return in.eof() ? sha.finish_hex() : std::string();
}

bool has_runtime_payload(const mod::Manifest &m) {
  return std::any_of(m.payloads.begin(), m.payloads.end(), [](const mod::Payload &p) { return p.kind == "native-c11" || p.kind == "luau-source"; });
}

// `bytes` receives the archive the build links: the packed project, or the package file as it is.
std::optional<mod::Rejection> load_disc_package(const fs::path &target, mod::Package &p, std::vector<std::uint8_t> &bytes) {
  std::error_code ec;
  if (fs::is_directory(target, ec)) {
    const mod::Checked c = mod::check_project(target);
    if (!c.ok) return c.rejection;
    p = c.reread;
    bytes = c.package;
  } else {
    p = mod::read_package_file(target);
    if (!p.ok) return p.rejection;
    std::string text;
    if (!read_text(target, mod::kMaxDiscArchiveBytes, text)) return mod::Rejection{"E_ARCHIVE_ENTRY", "the package cannot be read"};
    bytes.assign(text.begin(), text.end());
  }
  if (p.manifest.platform != "sega-cd") return mod::Rejection{"E_SOURCE_PLATFORM", "the disc commands take a sega-cd package"};
  if (const auto r = mod::check_standalone(p.manifest)) return r;   // ADR 0326: a required other mod is never silently absent
  if (has_runtime_payload(p.manifest))
    if (const auto r = segarecomp::luau::scd_scheduled_support(p)) return r;   // ADR 0329: refused before any build
  return std::nullopt;
}

// The declared BIOS requirement against the user's BIOS (never packaged): an exact digest, or a runtime BIOS profile that the BIOS image matches.
std::optional<mod::Rejection> check_bios(const mod::Manifest &m, const fs::path &path, const DiscImage &disc, std::string &sha_out) {
  std::string bytes;
  if (!read_text(path, scd::kBiosWindowBytes, bytes)) return mod::Rejection{"E_DISC_BIOS", "the BIOS image cannot be read"};
  return scd::check_mod_bios(m, {reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()}, disc, &sha_out);
}

// `path` (existing or not) is `folder` or lies inside it, links resolved.
bool inside_folder(const fs::path &path, const fs::path &folder) {
  std::error_code ec;
  const fs::path resolved = fs::weakly_canonical(fs::absolute(path, ec), ec);
  if (ec) return true;
  for (fs::path at = resolved; !at.empty(); at = at.parent_path()) {
    std::error_code same;
    if (fs::equivalent(at, folder, same) && !same) return true;
    if (at == at.parent_path()) break;
  }
  return false;
}

struct Opened {
  mod::Package package;
  DiscImage original;
  mod::DiscPlan plan;
  std::vector<std::uint8_t> archive;
};

// Every image-level assertion of the package against the original disc, before any output exists.
std::optional<mod::Rejection> open_and_plan(const fs::path &target, const fs::path &cue, Opened &out) {
  if (const auto r = load_disc_package(target, out.package, out.archive)) return r;
  mod::DiscOpened disc = mod::open_disc(cue);
  if (!disc.disc) return disc.rejection;
  out.original = std::move(*disc.disc);
  out.plan = mod::plan_disc_patch(out.package.manifest, out.package.files, out.original);
  if (!out.plan.ok) return out.plan.rejection;
  return std::nullopt;
}

std::string plan_json(const Opened &o) {
  return "\"original_disc_identity\":\"" + o.original.identity() + "\",\"edits_applied\":" + std::to_string(o.plan.edits_applied) + ",\"blocks_injected\":" + std::to_string(o.plan.blocks_injected) +
         ",\"tracks_replaced\":" + std::to_string(o.plan.tracks_replaced) + ",\"bytes_written\":" + std::to_string(o.plan.bytes_written);
}

struct Options {
  fs::path target, cue, bios, out, patched, runtime_dir;
  std::string cc, budget, timeout;
  bool native_firmware = false;       // SEG-154 (ADR 0373): `--firmware native` in the place of --bios; never both, never a fallback
  std::string firmware_profile;       // disc-build only: `--firmware-profile`
  [[nodiscard]] bool one_firmware() const { return bios.empty() == native_firmware && (native_firmware || firmware_profile.empty()); }
  std::vector<std::pair<std::string, std::string>> build;   // forwarded to `sega-cd build`
};

// The firmware the mod will run on against what the package requires. `identity`: the BIOS digest, or the native firmware's identity.
std::optional<mod::Rejection> check_firmware(const mod::Manifest &m, const Options &o, const DiscImage &disc, std::string &identity) {
  return o.native_firmware ? scd::check_mod_native_firmware(m, disc, o.firmware_profile, &identity) : check_bios(m, o.bios, disc, identity);
}

// The `sega-cd build` options a disc build forwards: host tools and the machine's inputs. Deliberately absent: `--emit-arg` (hand-admitted extents are never evidence), every option that turns a
// proof source off (`--static-boot`, `--static-discovery`, which would weaken the refusals), and the test-only controls (`--boot-fixture-profiles`, `--pass-set`, `--viewer-host-source`).
constexpr std::string_view kForwarded[] = {"--jobs", "--cache-dir", "--cc-arg", "--cxx", "--cxx-arg", "--link-arg", "--pass-timeout", "--optimize", "--viewer", "--sdl3-include", "--sdl3-lib",
                                           "--input-script", "--backup-ram", "--ram-cartridge", "--until-tick", "--file-first", "--file-first-max-bytes", "--file-first-max-offsets"};   // file-first: a disc whose code is loaded from files

bool parse(int argc, char **argv, Options &o, const std::string &sub) {
  for (int i = 3; i < argc; ++i) {
    const std::string a = argv[i];
    if (a.rfind("--", 0) != 0) {
      if (!o.target.empty()) return false;
      o.target = a;
      continue;
    }
    if (a == "--json") continue;
    if (i + 1 >= argc) return false;
    const std::string v = argv[++i];
    if (a == "--cue" && o.cue.empty()) o.cue = v;
    else if (a == "--bios" && o.bios.empty()) o.bios = v;
    else if (a == "--firmware" && v == "native" && !o.native_firmware && sub != "verify-disc") o.native_firmware = true;
    else if (a == "--firmware-profile" && sub == "disc-build" && o.firmware_profile.empty() && !v.empty()) o.firmware_profile = v;
    else if (a == "--out" && (sub == "apply" || sub == "disc-build") && o.out.empty()) o.out = v;
    else if (a == "--patched" && sub == "verify-disc" && o.patched.empty()) o.patched = v;
    else if (a == "--runtime-dir" && sub == "disc-build" && o.runtime_dir.empty()) o.runtime_dir = v;
    else if (a == "--cc" && sub == "disc-build" && o.cc.empty()) o.cc = v;
    else if (a == "--budget" && (sub == "disc-build" || sub == "disc-diff-run") && o.budget.empty() && !v.empty() && v.size() <= 12 && v.find_first_not_of("0123456789") == std::string::npos && v.find_first_not_of('0') != std::string::npos) o.budget = v;
    else if (a == "--timeout" && sub == "disc-diff-run" && o.timeout.empty() && !v.empty() && v.size() <= 6 && v.find_first_not_of("0123456789") == std::string::npos && v.find_first_not_of('0') != std::string::npos) o.timeout = v;
    else if (sub == "disc-build" && std::find(std::begin(kForwarded), std::end(kForwarded), a) != std::end(kForwarded)) o.build.emplace_back(a, v);
    else return false;
  }
  return !o.target.empty();
}

int apply(const Options &o) {
  if (o.cue.empty() || o.out.empty() || (o.native_firmware && !o.bios.empty())) return usage();
  Opened opened;
  if (const auto r = open_and_plan(o.target, o.cue, opened)) return refuse(*r);
  if (has_runtime_payload(opened.package.manifest))
    return refuse({"E_DISC_RUNTIME_PAYLOAD", "the package carries runtime code, which only a built program runs; `mod apply` would silently drop it - use `mod disc-build`"});
  if (opened.plan.has_code())
    return refuse({"E_DISC_CODE_EVIDENCE", "the package patches code; code is patched only by `mod disc-build`, which first proves where the bytes of the original disc run"});
  if (!o.bios.empty() || o.native_firmware) {
    std::string sha;
    if (const auto r = check_firmware(opened.package.manifest, o, opened.original, sha)) return refuse(*r);
  }
  const mod::DiscMaterialized made = mod::materialize_disc(opened.plan, opened.original, o.cue, o.out);
  if (!made.ok) return refuse(made.rejection);
  // `code_checked` is false by design: without a build there is no evidence about which bytes are code; a data edit is a data edit as declared.
  std::cout << "{\"ok\":true," << plan_json(opened) << ",\"effective_disc_identity\":\"" << made.effective_identity << "\",\"cue\":\"" << esc(made.cue.string()) << "\",\"code_checked\":false}\n";
  return 0;
}

int verify(const Options &o) {
  if (o.cue.empty() || o.patched.empty()) return usage();
  Opened opened;
  if (const auto r = open_and_plan(o.target, o.cue, opened)) return refuse(*r);
  const mod::DiscOpened patched = mod::open_disc(o.patched);
  if (!patched.disc) return refuse(patched.rejection);
  if (const auto r = mod::verify_patched_disc(opened.plan, opened.original, *patched.disc)) return refuse(*r);
  std::cout << "{\"ok\":true," << plan_json(opened) << ",\"effective_disc_identity\":\"" << patched.disc->identity() << "\"}\n";
  return 0;
}

// The `disc_sources` object of a successful build's status.json (written by sega_cd_build.cpp), read with the strict closed-JSON reader.
std::optional<mod::DiscEvidence> build_evidence(const fs::path &build_dir, std::string &program) {
  std::string status;
  if (!read_text(build_dir / "status.json", 16U << 20U, status) || status.rfind("{\"status\":\"ok\",\"program\":\"", 0) != 0) return std::nullopt;
  const std::size_t name = std::string_view("{\"status\":\"ok\",\"program\":\"").size();
  program = status.substr(name, status.find('"', name) - name);
  const std::string key = "\"disc_sources\":";
  const std::size_t at = status.find(key);
  if (at == std::string::npos) return std::nullopt;
  std::size_t end = at + key.size();
  int depth = 0;
  bool quoted = false;
  for (; end < status.size(); ++end) {
    const char c = status[end];
    if (c == '"') quoted = !quoted;
    else if (!quoted && c == '{') ++depth;
    else if (!quoted && c == '}' && --depth == 0) break;
  }
  if (end >= status.size()) return std::nullopt;
  patch::detail::JsonLimits limits;
  limits.max_items = 4096; limits.max_members = 8; limits.max_depth = 4; limits.max_number = 0xFFFFFFFFU; limits.allow_whitespace = false;
  patch::detail::Value root;
  std::string error;
  if (!patch::detail::parse_json(std::string_view(status).substr(at + key.size(), end + 1 - at - key.size()), limits, root, error)) return std::nullopt;
  const auto *extents = root.find("extents"), *dynamic = root.find("dynamic");
  if (extents == nullptr || dynamic == nullptr) return std::nullopt;
  mod::DiscEvidence out;
  const auto text = [](const patch::detail::Value &v, const char *k) { const auto *f = v.find(k); return f == nullptr ? std::string() : f->text; };
  const auto number = [](const patch::detail::Value &v, const char *k) { const auto *f = v.find(k); return f == nullptr ? std::uint64_t{0} : static_cast<std::uint64_t>(f->number); };
  for (const auto &v : extents->items)
    out.proofs.push_back({text(v, "cpu"), text(v, "origin"), number(v, "offset"), number(v, "length"), static_cast<std::uint32_t>(number(v, "base"))});
  for (const auto &v : dynamic->items)
    out.dynamic.push_back({text(v, "cpu"), text(v, "kind"), static_cast<std::uint32_t>(number(v, "base")), number(v, "length")});
  if (const auto *files = root.find("files"))   // ADR 0361: present only for a file-first build that was asked about files
    for (const auto &v : files->items)
      out.files.push_back({number(v, "offset"), number(v, "length"), text(v, "sha256"), number(v, "compiled")});
  return out;
}

int run_build(const Options &o, const fs::path &cue, const fs::path &output, const fs::path &cache, const std::string &variant, const fs::path &log,
              const std::vector<std::string> &runtime_mod = {}) {
  std::vector<std::string> argv{self_executable().string(), "sega-cd", "build", "--cue", cue.string(), o.native_firmware ? "--firmware" : "--bios", o.native_firmware ? std::string("native") : o.bios.string(), "--output", output.string(),
                                "--runtime-dir", o.runtime_dir.string(), "--cc", o.cc, "--budget", o.budget};
  if (std::none_of(o.build.begin(), o.build.end(), [](const auto &e) { return e.first == "--cache-dir"; })) argv.insert(argv.end(), {"--cache-dir", cache.string()});
  if (!o.firmware_profile.empty()) argv.insert(argv.end(), {"--firmware-profile", o.firmware_profile});
  for (const auto &e : o.build) argv.insert(argv.end(), {e.first, e.second});
  if (!variant.empty()) argv.insert(argv.end(), {"--variant-identity", variant});
  argv.insert(argv.end(), runtime_mod.begin(), runtime_mod.end());
  return run_process(argv, log);
}

constexpr const char *kFileEvidence = "unsupported_code_class:not_disc_proven";
constexpr const char *kOverlayName = "disc-overlay.bin";

int disc_build(Options o) {
  if (o.cue.empty() || !o.one_firmware() || o.out.empty() || o.runtime_dir.empty() || o.cc.empty() || o.budget.empty()) return usage();
  Opened opened;
  if (const auto r = open_and_plan(o.target, o.cue, opened)) return refuse(*r);
  std::string firmware_identity;
  if (const auto r = check_firmware(opened.package.manifest, o, opened.original, firmware_identity)) return refuse(*r);
  std::error_code ec;
  // Judged and USED in one resolved form: `new/..` collapses when the check resolves a path that does not exist yet, but creating the unresolved spelling would still create `new`.
  const auto resolved = [](const fs::path &path) {
    std::error_code failed;
    const fs::path absolute = fs::absolute(path, failed);
    const fs::path full = fs::weakly_canonical(absolute, failed);
    return failed ? fs::path() : full;
  };
  const fs::path out = resolved(o.out);
  if (out.empty()) return refuse({"E_DISC_OUTPUT", "the build folder path cannot be resolved"});
  for (auto &e : o.build)
    if (e.first == "--cache-dir") {
      const fs::path cache_dir = resolved(e.second);
      if (cache_dir.empty()) return refuse({"E_DISC_OUTPUT", "the cache folder path cannot be resolved"});
      e.second = cache_dir.string();
    }
  const fs::path source = fs::absolute(o.cue, ec).parent_path();
  // Every folder this command writes is judged BEFORE anything is created: nothing may appear in the original disc's folder.
  if (inside_folder(out, source)) return refuse({"E_DISC_OUTPUT", "the build folder is the original disc's folder or lies inside it; originals are never written"});
  for (const auto &e : o.build)
    if (e.first == "--cache-dir" && inside_folder(e.second, source)) return refuse({"E_DISC_OUTPUT", "the cache folder is the original disc's folder or lies inside it; originals are never written"});
  if (fs::exists(fs::symlink_status(out, ec)) && (!fs::is_directory(fs::symlink_status(out, ec)) || !fs::is_empty(out, ec)))
    return refuse({"E_DISC_OUTPUT", "the build folder exists and is not empty"});
  fs::create_directories(out, ec);
  if (!fs::is_directory(out, ec)) return refuse({"E_DISC_OUTPUT", "the build folder cannot be created"});
  const fs::path vanilla = out / "vanilla", modded = out / "modded", disc_dir = out / "disc", cache = out / "objects";
  // `disc/` exists only while this command runs.

  // ADR 0363: File-first is the default of both builds; `--file-first off` builds as before, and a disc whose files cannot be listed is built without it (recorded as `unavailable`).
  std::string file_first_mode = "auto";
  for (auto it = o.build.begin(); it != o.build.end();)
    if (it->first == "--file-first") {
      file_first_mode = it->second;
      it = o.build.erase(it);
    } else ++it;
  if (file_first_mode == "auto") file_first_mode = scd::enumerate_file_candidates(opened.original).error == scd::FileCandidateError::none ? "structural" : "unavailable";
  if (file_first_mode != "off" && file_first_mode != "unavailable") o.build.emplace_back("--file-first", file_first_mode);
  // ADR 0361: with --file-first, both builds are asked which of the patched files they compiled as images (and the patched build binds them); without it that route does not exist
  const bool file_first = std::any_of(o.build.begin(), o.build.end(), [](const auto &e) { return e.first == "--file-first"; });
  std::vector<mod::DiscFileBind> named;
  if (file_first)
    if (const auto r = mod::disc_code_files(opened.plan, opened.original, named)) return refuse(*r);
  const auto file_text = [](const mod::DiscFileBind &b, bool bind) { return std::to_string(b.offset) + ":" + std::to_string(b.length) + (bind ? ":" + std::to_string(b.base) + (b.sub ? ":sub" : "") : std::string()); };
  std::vector<std::string> witness;
  // a file larger than any image can be is never compiled, so it is not asked about: only a disc extent can prove a patch of it
  named.erase(std::remove_if(named.begin(), named.end(), [](const mod::DiscFileBind &b) { return b.length > scd::kDynamicMaxImageBytes; }), named.end());
  if (named.size() > scd::kFileFirstNamedMax) return refuse({"E_DISC_BUILD", "the edits name " + std::to_string(named.size()) + " stage files; one build takes at most " + std::to_string(scd::kFileFirstNamedMax)});
  for (const auto &b : named) witness.insert(witness.end(), {"--file-first-witness", file_text(b, false)});
  if (run_build(o, o.cue, vanilla, cache, {}, out / "vanilla.log", witness) != 0) return refuse({"E_DISC_BUILD", "the build of the original disc failed (vanilla.log)"});
  std::string vanilla_program, modded_program;
  const auto evidence = build_evidence(vanilla, vanilla_program);
  if (!evidence) return refuse({"E_DISC_BUILD", "the build of the original disc reports no disc-source evidence"});
  std::vector<mod::DiscFileBind> binds;
  if (const auto r = mod::check_disc_eligibility(opened.plan, opened.original, *evidence, file_first ? &binds : nullptr)) return refuse(*r);

  const mod::DiscMaterialized made = mod::materialize_disc(opened.plan, opened.original, o.cue, disc_dir);
  if (!made.ok) return refuse(made.rejection);
  const fs::path overlay = out / kOverlayName;
  const auto discard = [&](const mod::Rejection &r) {   // a refused build keeps no derived disc and no program built from it
    std::error_code removed;
    fs::remove(overlay, removed);
    fs::remove_all(disc_dir, removed);
    fs::remove_all(modded, removed);
    return refuse(r);
  };
  const std::string key = mod::disc_variant_key(opened.package, opened.original.identity(), made.effective_identity, firmware_identity);
  std::vector<std::string> runtime_mod;   // ADR 0329: only the Patched program links the runtime mod; the Vanilla build, whose evidence authorizes the patch, never sees it
  if (has_runtime_payload(opened.package.manifest)) {
    std::ofstream archive(out / "mod.segapatch", std::ios::binary | std::ios::trunc);
    archive.write(reinterpret_cast<const char *>(opened.archive.data()), static_cast<std::streamsize>(opened.archive.size()));
    if (!archive.flush()) return discard({"E_DISC_OUTPUT", "the package cannot be written into the build folder"});
    runtime_mod = {"--mod-package", (out / "mod.segapatch").string(), "--mod-identity", opened.package.identity};
  }
  std::vector<std::string> extra = runtime_mod;
  for (const auto &b : binds) extra.insert(extra.end(), {"--file-first-bind", file_text(b, true)});   // the patched program runs these files only where their patch was declared
  if (run_build(o, made.cue, modded, cache, key, out / "modded.log", extra) != 0) return discard({"E_DISC_BUILD", "the build of the patched disc failed (modded.log)"});
  const auto after = build_evidence(modded, modded_program);
  if (!after) return discard({"E_DISC_BUILD", "the build of the patched disc reports no disc-source evidence"});
  const mod::DiscOpened patched = mod::open_disc(made.cue);
  if (!patched.disc || patched.disc->identity() != made.effective_identity) return discard({"E_DISC_IDENTITY", "the patched disc changed during its build"});
  std::vector<mod::DiscFileBind> binds_after;
  if (const auto r = mod::check_disc_eligibility(opened.plan, *patched.disc, *after, file_first ? &binds_after : nullptr)) return discard({r->code, "in the build of the patched disc: " + r->message});
  if (binds_after != binds) return discard({kFileEvidence, "the build of the patched disc does not prove the patched files the way the original's did"});

  // ADR 0363: what play needs beside the user's own disc, taken from the verified copy the Patched program was built from and judged against.
  std::string overlay_sha;
  if (const auto r = mod::write_disc_overlay(opened.plan, opened.original, *patched.disc, overlay, overlay_sha)) return discard(*r);

  std::ostringstream record;
  record << "{\"ok\":true," << plan_json(opened) << ",\"effective_disc_identity\":\"" << made.effective_identity << "\",\"code_patched\":" << (opened.plan.has_code() ? "true" : "false")
         << ",\"file_first_patched\":" << binds.size() << ",\"runtime_mod\":" << (has_runtime_payload(opened.package.manifest) ? "true" : "false") << (o.native_firmware ? ",\"firmware\":\"native\",\"firmware_identity\":\"" : ",\"bios_sha256\":\"") << firmware_identity << "\",\"package_identity\":\"" << opened.package.identity << "\",\"variant_key\":\"" << key << "\",\"vanilla_program\":\"vanilla/" << esc(vanilla_program)
         << "\",\"modded_program\":\"modded/" << esc(modded_program) << "\",\"file_first\":\"" << file_first_mode << "\",\"disc_overlay\":\"" << kOverlayName << "\",\"overlay_sha256\":\"" << overlay_sha << "\"}\n";
  std::ofstream file(out / "disc-mod.json", std::ios::binary | std::ios::trunc);
  file << record.str();
  if (!file.flush()) return discard({"E_DISC_OUTPUT", "the build record cannot be written"});
  // The patched copy and the build's intermediates go: play reads the programs, the overlay and the user's disc; `disc-diff-run` the two programs; a rebuild starts in a new folder.
  std::error_code removed;
  fs::remove_all(disc_dir, removed);
  if (removed || fs::exists(disc_dir, removed)) return discard({"E_DISC_OUTPUT", "the patched copy cannot be removed"});
  for (const fs::path &half : {vanilla, modded})
    for (const char *name : {"src", "pass", "confirm", "passes", "generated-z80", "scd-mod"}) fs::remove_all(half / name, removed);
  if (std::none_of(o.build.begin(), o.build.end(), [](const auto &e) { return e.first == "--cache-dir"; })) fs::remove_all(cache, removed);   // only this command's own object cache
  std::cout << record.str();
  return 0;
}

// The members of one JSON object as raw value text, in order (the runtime's own report; no value is interpreted). Empty on anything else.
std::vector<std::pair<std::string, std::string>> members(const std::string &text) {
  std::vector<std::pair<std::string, std::string>> out;
  std::size_t i = text.find('{');
  if (i == std::string::npos) return {};
  ++i;
  const auto space = [&] { while (i < text.size() && (text[i] == ' ' || text[i] == '\n' || text[i] == '\r' || text[i] == '\t')) ++i; };
  for (;;) {
    space();
    if (i < text.size() && text[i] == '}') return out;
    if (i >= text.size() || text[i] != '"') return {};
    const std::size_t key_end = text.find('"', i + 1);
    if (key_end == std::string::npos) return {};
    const std::string key = text.substr(i + 1, key_end - i - 1);
    i = key_end + 1;
    space();
    if (i >= text.size() || text[i++] != ':') return {};
    space();
    const std::size_t begin = i;
    int depth = 0;
    bool quoted = false;
    for (; i < text.size(); ++i) {
      const char c = text[i];
      if (quoted) {
        if (c == '\\') ++i;
        else if (c == '"') quoted = false;
        continue;
      }
      if (c == '"') quoted = true;
      else if (c == '{' || c == '[') ++depth;
      else if ((c == '}' || c == ']') && depth > 0) --depth;
      else if (depth == 0 && (c == ',' || c == '}')) break;
    }
    if (i >= text.size()) return {};
    std::size_t end = i;
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\n' || text[end - 1] == '\r')) --end;
    out.emplace_back(key, text.substr(begin, end - begin));
    if (text[i] == ',') ++i;
  }
}

// The `result` of a report object, and the class of its typed stop.
std::string report_string(const std::string &report, const std::string &key) {
  for (const auto &m : members(report))
    if (m.first == key && m.second.size() > 1 && m.second.front() == '"') return m.second.substr(1, m.second.size() - 2);
  return {};
}

std::string stop_class_of(const std::string &report) {
  for (const auto &m : members(report))
    if (m.first == "stop") return report_string(m.second, "class");
  return {};
}

// Runs the Vanilla and the Patched program of a disc build with the same explicit instruction budget and timeout, each on its own disc, and reports which report fields differ.
int disc_diff(const Options &o) {
  if (o.cue.empty() || !o.one_firmware() || o.budget.empty() || o.timeout.empty()) return usage();
  std::error_code ec;
  const fs::path dir = fs::absolute(o.target, ec);
  std::string record;
  if (!read_text(dir / "disc-mod.json", 1U << 16U, record) || record.rfind("{\"ok\":true,", 0) != 0) return refuse({"E_DISC_BUILD", "the folder does not hold a successful disc build"});
  std::map<std::string, std::string> fields;
  for (const auto &m : members(record)) fields[m.first] = m.second.size() > 1 && m.second.front() == '"' ? m.second.substr(1, m.second.size() - 2) : m.second;
  // The record is a file in a folder: the only programs it may name are the two this command's build writes, and the patched CUE is a plain file name under `disc/`.
  for (const char *which : {"vanilla", "modded"}) {
    const std::string &program = fields[std::string(which) + "_program"];
    if (program != std::string(which) + "/program" && program != std::string(which) + "/program.exe") return refuse({"E_DISC_BUILD", "the build record names a program this command does not build"});
  }
  if (fields["disc_overlay"] != kOverlayName)
    return refuse({"E_DISC_BUILD", "the build record does not name this command's disc overlay (a folder of an earlier release must be built again)"});
  // Nothing runs until the supplied inputs ARE the ones this build was made from: the disc reader's own identity of the CUE (never a folder name), the overlay's digest and the BIOS digest.
  const auto digest = [](const std::string &v) { return v.size() == 64 && v.find_first_not_of("0123456789abcdef") == std::string::npos; };
  const std::string original_identity = fields["original_disc_identity"], effective_identity = fields["effective_disc_identity"], bios_digest = fields[o.native_firmware ? "firmware_identity" : "bios_sha256"], overlay_digest = fields["overlay_sha256"];
  if ((fields["firmware"] == "native") != o.native_firmware)   // each program has its firmware built in, or needs the BIOS it was built with: the two are never exchanged
    return refuse({"E_DISC_BIOS", o.native_firmware ? "the build was made with a BIOS image, not with the native firmware" : "the build was made with the native firmware, not with a BIOS image"});
  if (!digest(original_identity) || !digest(effective_identity) || !digest(bios_digest) || !digest(overlay_digest)) return refuse({"E_DISC_BUILD", "the build record does not name the identities of its inputs"});
  const fs::path original_cue = fs::absolute(o.cue, ec), overlay = dir / kOverlayName;
  const mod::DiscOpened opened = mod::open_disc(original_cue);
  if (!opened.disc) return refuse({opened.rejection.code, "the supplied original disc: " + opened.rejection.message});
  if (opened.disc->identity() != original_identity) return refuse({"E_DISC_IDENTITY", "the supplied original disc does not have the identity the build recorded"});
  if (file_digest(overlay) != overlay_digest) return refuse({"E_DISC_IDENTITY", "the build's disc overlay is missing or is not the one the build recorded"});
  std::string bios_bytes;
  if (!o.native_firmware && (!read_text(o.bios, scd::kBiosWindowBytes, bios_bytes) || digest_of(bios_bytes) != bios_digest)) return refuse({"E_DISC_BIOS", "the BIOS image is not the one the build was made with"});
  const auto run = [&](const char *which, bool patched, std::string &report) -> std::optional<mod::Rejection> {
    const fs::path program = dir / fields[std::string(which) + "_program"], out = dir / (std::string(which) + "-report.json"), log = dir / (std::string(which) + "-run.log");
    std::error_code removed;
    fs::remove(out, removed);
    std::vector<std::string> argv{program.string(), "--disc-dir", original_cue.parent_path().string(), "--instruction-budget", o.budget, "--report", out.string()};
    if (!o.native_firmware) argv.insert(argv.end(), {"--bios", o.bios.string()});
    if (patched) argv.insert(argv.end(), {"--disc-overlay", overlay.string()});
    const int code = run_process(argv, log, {}, static_cast<unsigned>(std::stoul(o.timeout)));
    const std::string name = std::string(which == std::string_view("vanilla") ? "the Vanilla program" : "the Patched program");
    const auto failed = [&](const std::string &why) { return mod::Rejection{"E_DISC_RUN", name + " " + why + " (" + which + "-run.log)"}; };
    if (code == kProcessTimedOut) return failed("exceeded the timeout");
    if (code == -1) return failed("could not be started");
    // The runtime's contract: 0 `idle`, 11 `budget_exhausted` (a bounded run; this command passes no tick deadline) are comparable outcomes; 10 `stopped` is a typed stop, 20..23 an input refusal
    // and anything else a failure. A report on disk is never enough: the exit status and the report's own `result` must agree.
    if (code != 0 && code != 10 && code != 11) return failed("exited with status " + std::to_string(code));
    if (!read_text(out, 16U << 20U, report)) return failed("produced no report");
    const std::string result = report_string(report, "result");
    if (code == 10 || result == "stopped") return failed("ended in a typed stop \"" + stop_class_of(report) + "\"");
    if (!((code == 0 && result == "idle") || (code == 11 && result == "budget_exhausted"))) return failed("reports the result \"" + result + "\" with exit status " + std::to_string(code));
    return std::nullopt;
  };
  std::string a, b;
  if (const auto r = run("vanilla", false, a)) return refuse(*r);
  if (const auto r = run("modded", true, b)) return refuse(*r);
  const auto left = members(a), right = members(b);
  if (left.empty() || right.empty()) return refuse({"E_DISC_RUN", "a program report cannot be read"});
  const auto value = [](const std::string &v) { return v.size() <= 512 ? v : "{\"sha256\":\"" + digest_of(v) + "\"}"; };
  std::vector<std::string> keys;
  std::map<std::string, std::string> l(left.begin(), left.end()), r(right.begin(), right.end());
  for (const auto &m : left) keys.push_back(m.first);
  for (const auto &m : right) if (l.count(m.first) == 0) keys.push_back(m.first);
  std::string differences;
  for (const std::string &k : keys) {
    if (k == "disc_identity" || k == "program_identity") continue;   // different by construction; reported by the build record
    if (l[k] == r[k]) continue;
    differences += std::string(differences.empty() ? "" : ",") + "{\"field\":\"" + esc(k) + "\",\"vanilla\":" + (l.count(k) && !l[k].empty() ? value(l[k]) : "null") + ",\"modded\":" +
                   (r.count(k) && !r[k].empty() ? value(r[k]) : "null") + "}";
  }
  std::cout << "{\"ok\":true,\"budget\":" << o.budget << ",\"vanilla_result\":\"" << report_string(a, "result") << "\",\"modded_result\":\"" << report_string(b, "result") << "\",\"identical\":" << (differences.empty() ? "true" : "false") << ",\"differences\":[" << differences << "]}\n";
  return 0;
}

}  // namespace

int run_mod_disc_command(int argc, char **argv) {
  const std::string sub = argv[2];
  Options o;
  if (!parse(argc, argv, o, sub)) return usage();
  if (sub == "apply") return apply(o);
  if (sub == "verify-disc") return verify(o);
  if (sub == "disc-build") return disc_build(o);
  return disc_diff(o);
}

}  // namespace segarecomp_cli
