#include "sega_cd.hpp"

#include "ram_cartridge.hpp"
#include "private_file.hpp"

#include "json_lite.hpp"
#include "launcher_core.hpp"

#include "segarecomp/disc.hpp"
#include "segarecomp/machine/sega_cd/firmware_profiles.hpp"
#include "segarecomp/mod_disc.hpp"
#include "segarecomp/sha256.hpp"

extern "C" {
#include "scd_native_bram.h"
}

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <set>
#include <span>
#include <system_error>

namespace fs = std::filesystem;
namespace firmware = segarecomp::machine::sega_cd;

namespace launcher::scd {
namespace {

std::string u8(const fs::path &path) {
  const auto text = path.u8string();
  return std::string(reinterpret_cast<const char *>(text.data()), text.size());
}
fs::path from_u8(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }

bool hex_digest(const std::string &s) {
  return s.size() == 64U && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

// A disc file name in the program's table: a plain name (no directory, no drive, no control character).
bool plain_name(const std::string &name) {
  if (name.empty() || name.size() > 255U || name == "." || name == "..") return false;
  return std::none_of(name.begin(), name.end(), [](char c) { return c == '/' || c == '\\' || c == ':' || static_cast<unsigned char>(c) < 0x20U; });
}

long long mtime_of(const fs::path &path) {
  std::error_code ec;
  const auto t = fs::last_write_time(path, ec);
  if (ec) return 0;
  return static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(t.time_since_epoch()).count());
}

Status fail(State s, Refusal r, std::string detail = {}) {
  Status st;
  st.state = s;
  st.refusal = r;
  st.detail = std::move(detail);
  return st;
}

fs::path disc_dir_of(const EntryRecord &r) { return from_u8(r.cue_path).parent_path(); }

} // namespace

std::string entry_identity(const std::string &bios_sha256, const std::string &cue_sha256) {
  const std::string text = "segarecomp-sega-cd-entry-1\nbios " + bios_sha256 + "\ncue " + cue_sha256 + "\n";
  return segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
}

std::string native_entry_identity(const std::string &cue_sha256) {
  const std::string text = "segarecomp-sega-cd-entry-1\nfirmware native\ncue " + cue_sha256 + "\n";
  return segarecomp::sha256_hex({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
}

const char *code(Refusal r) {
  switch (r) {
    case Refusal::none: return "none";
    case Refusal::inputs_missing: return "inputs_missing";
    case Refusal::bios_missing: return "bios_missing";
    case Refusal::bios_unreadable: return "bios_unreadable";
    case Refusal::bios_too_large: return "bios_too_large";
    case Refusal::bios_changed: return "bios_changed";
    case Refusal::cue_missing: return "cue_missing";
    case Refusal::cue_changed: return "cue_changed";
    case Refusal::program_missing: return "program_missing";
    case Refusal::program_file_missing: return "program_file_missing";
    case Refusal::program_changed: return "program_changed";
    case Refusal::program_unverifiable: return "program_unverifiable";
    case Refusal::program_abi_unsupported: return "program_abi_unsupported";
    case Refusal::program_headless_only: return "program_headless_only";
    case Refusal::program_bios_mismatch: return "program_bios_mismatch";
    case Refusal::program_disc_mismatch: return "program_disc_mismatch";
    case Refusal::disc_file_missing: return "disc_file_missing";
    case Refusal::disc_file_size_mismatch: return "disc_file_size_mismatch";
    case Refusal::disc_file_changed: return "disc_file_changed";
    case Refusal::unsupported_build: return "unsupported_build";
    case Refusal::mod_package_missing: return "mod_package_missing";
    case Refusal::mod_package_changed: return "mod_package_changed";
    case Refusal::mod_not_approved: return "mod_not_approved";
    case Refusal::firmware_region_unrecognized: return firmware::firmware_eligibility_code(firmware::FirmwareEligibility::region_unrecognized);
    case Refusal::firmware_region_unsupported: return firmware::firmware_eligibility_code(firmware::FirmwareEligibility::region_unsupported);
    case Refusal::program_firmware_stale: return "program_firmware_stale";
    case Refusal::program_firmware_invalid: return "program_firmware_invalid";
    case Refusal::native_mod_unsupported: return "native_mod_unsupported";
  }
  return "unknown";
}

std::string message(Refusal r, const std::string &detail) {
  std::string text;
  switch (r) {
    case Refusal::none: return {};
    case Refusal::inputs_missing: text = "Choose the disc (CUE) for this game and what it runs with: your BIOS image or the Segarecomp firmware."; break;
    case Refusal::bios_missing: text = "The BIOS file is not at its recorded location. Choose it again."; break;
    case Refusal::bios_unreadable: text = "The BIOS file could not be read."; break;
    case Refusal::bios_too_large: text = "That file is too large to be a Sega CD BIOS image (the limit is 128 KiB)."; break;
    case Refusal::bios_changed: text = "The BIOS file is not the one this game was added with (its size or SHA-256 differs). Use Locate BIOS... to point to the original file, or add the game again with this BIOS (it then becomes a separate game)."; break;
    case Refusal::cue_missing: text = "The disc (CUE) file is not at its recorded location. Choose it again."; break;
    case Refusal::cue_changed: text = "The CUE file has changed since the game was added. Use Locate disc... to point to the original file, or add the game again."; break;
    case Refusal::program_missing: text = "No verified program is imported for this game."; break;
    case Refusal::program_file_missing: text = "The imported program is no longer at its recorded location. Import it again."; break;
    case Refusal::program_changed: text = "The imported program has changed since it was verified (size, time or SHA-256). Import it again."; break;
    case Refusal::program_unverifiable: text = "The program could not describe itself, so it cannot be verified (it may be an older build). Update it with the current developer procedure."; break;
    case Refusal::program_abi_unsupported: text = "The program was built for a different runtime contract than this Segarecomp speaks (stale build). Update it with the current developer procedure."; break;
    case Refusal::program_headless_only: text = "This program is a headless build and cannot be played in the viewer. Build it with --viewer."; break;
    case Refusal::program_bios_mismatch: text = "The program was built for a different BIOS image or console firmware than the one this game uses."; break;
    case Refusal::program_disc_mismatch: text = "The program was built for a different disc than the one this game uses."; break;
    case Refusal::disc_file_missing: text = "A disc file the program needs was not found next to the CUE file."; break;
    case Refusal::disc_file_size_mismatch: text = "A disc file next to the CUE file has a different size than the program expects."; break;
    case Refusal::disc_file_changed: text = "A disc file next to the CUE file is not the one the program was built from (its SHA-256 differs)."; break;
    case Refusal::unsupported_build: text = "This installation of Segarecomp cannot build Sega CD games (its Sega CD runtime is missing). Import a verified program built with the developer procedure, or install a complete release."; break;
    case Refusal::mod_package_missing: text = "The installed package of the selected mod is missing from the library, so the modded version is neither built nor played. Install the package again, or select the original game."; break;
    case Refusal::mod_package_changed: text = "The installed package of the selected mod is not the one that was installed and approved, so the modded version is neither built nor played. Remove the mod and install it again, or select the original game."; break;
    case Refusal::mod_not_approved: text = "The selected mod contains executable code that has not been approved on this computer. Install the package again and approve it, or select the original game."; break;
    case Refusal::firmware_region_unrecognized: case Refusal::firmware_region_unsupported:   // `detail` is the rule's own sentence
      return (detail.empty() ? std::string("The Segarecomp firmware cannot be used with this disc.") : detail) + " Use your own BIOS image for this disc.";
    case Refusal::program_firmware_stale: text = "The Segarecomp firmware inside this program does not fit this version of Segarecomp, so it is not played. Update the game: your in-game saves stay."; break;
    case Refusal::program_firmware_invalid: text = "What this program states about its Segarecomp firmware does not add up, so it is not trusted and not played. Update the game."; break;
    case Refusal::native_mod_unsupported: text = "This mod does not say that it works with the Segarecomp firmware: it was made for a BIOS image. Add the same disc with your own BIOS image (it is a separate game) and install the mod there."; break;
  }
  if (!detail.empty()) text += " (" + detail + ")";
  return text;
}

const char *selected_build_mode(const EntryRecord &record) {
  if (record.experimental_m3) return "optimized";
  return record.file_first || !record.compatibility_chosen ? "file_first" : "compatibility";
}

void select_build_mode(EntryRecord &record, std::string_view code) {
  record.experimental_m3 = code == "optimized";
  record.file_first = code == "file_first";
  record.compatibility_chosen = !record.experimental_m3 && !record.file_first;
}

bool build_mode_is_default(const EntryRecord &record) { return !record.experimental_m3 && !record.file_first && !record.compatibility_chosen; }

bool build_matches_selection(const EntryRecord &record) {
  if (record.program_built_mode == selected_build_mode(record)) return true;
  return build_mode_is_default(record) && record.program_built_mode == "compatibility" && record.program_file_first_inventory == "unavailable";
}

std::string outcome_sentence(const std::string &outcome, const std::string &stop) {
  if (outcome == "executable_unresolved_frontier")
    return "A program was made, but its bounded start-up run during install stopped" + (stop.empty() ? std::string(" at code it could not resolve") : " (" + stop + ")") + ": expect the game to stop there.";
  if (outcome == "executable_qualified")
    return "Its bounded start-up run during install, with no controller input, finished without a stop. That does not show the game is playable.";
  if (outcome == "executable_qualification_unavailable")
    return "This program itself was not run during install, so nothing is known about how far it gets.";
  return {};
}

bool is_uncompiled_entry_stop(std::string_view stop_class) {
  return stop_class == "entry_not_compiled" || stop_class == "image_entry_not_compiled" || stop_class == "return_target_not_compiled" ||
         stop_class == "exception_vector_not_compiled";
}

const char *state_label(State s) {
  switch (s) {
    case State::inputs_not_configured: return "Inputs not configured";
    case State::no_program: return "No program yet (can be built)";
    case State::headless_only: return "Headless-only build";
    case State::stale: return "Stale program";
    case State::mismatched: return "Mismatched";
    case State::ready: return "Ready to play";
  }
  return "";
}

// ---- hashing ----

Digest hash_file(const fs::path &path, std::uintmax_t limit, std::atomic<std::uint64_t> *done, const std::atomic<bool> *cancel) {
  Digest d;
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) { d.error = "missing"; return d; }
  const std::uintmax_t size = fs::file_size(path, ec);
  if (ec) { d.error = "unreadable"; return d; }
  if (size > limit) { d.error = "too_large"; d.size = size; return d; }
  std::ifstream in(path, std::ios::binary);
  if (!in) { d.error = "unreadable"; return d; }
  segarecomp::Sha256Stream sha;
  std::vector<std::uint8_t> buffer(1U << 20U);
  std::uint64_t total = 0;
  while (in) {
    if (cancel != nullptr && cancel->load()) { d.error = "cancelled"; return d; }
    in.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
    const std::streamsize got = in.gcount();
    if (got <= 0) break;
    sha.update({buffer.data(), static_cast<std::size_t>(got)});
    total += static_cast<std::uint64_t>(got);
    if (done != nullptr) done->fetch_add(static_cast<std::uint64_t>(got));
  }
  if (in.bad() || total != size) { d.error = "unreadable"; return d; }
  d.ok = true;
  d.size = size;
  d.sha256 = sha.finish_hex();
  return d;
}

// ---- the program's statement ----

Claims parse_claims(const std::string &text) {
  Claims c;
  const auto unverifiable = [&](const std::string &why) {
    c = Claims{};
    c.refusal = Refusal::program_unverifiable;
    c.detail = why;
    return c;
  };
  if (text.empty() || text.size() > 8192U) return unverifiable("no statement");
  std::string error;
  const auto root = json::parse(text, &error);
  if (!root || !root->is_object()) {
    std::string head;  // a short, printable-ASCII head of what the program printed (diagnostics only)
    for (std::size_t i = 0; i < text.size() && head.size() < 48; ++i) head.push_back(text[i] >= 0x20 && text[i] < 0x7F ? text[i] : '?');
    return unverifiable("not a statement: " + (root ? std::string("not an object") : error) + " [" + head + "]");
  }
  if (root->num("describe", 0) != 1) return unverifiable("unknown statement version");
  c.runtime_abi = static_cast<int>(std::clamp(root->num("runtime_abi", 0), 0LL, 1000000LL));
  c.profile = root->str("profile");
  const json::Value *viewer = root->get("viewer");
  if (viewer == nullptr || viewer->kind != json::Value::Kind::boolean) return unverifiable("missing viewer flag");
  c.viewer = viewer->boolean;
  if (const json::Value *cart = root->get("input_script_cartridge"); cart != nullptr) c.input_script_cartridge = cart->kind == json::Value::Kind::boolean && cart->boolean;
  c.program_identity = root->str("program_identity");
  c.disc_identity = root->str("disc_identity");
  if (c.runtime_abi <= 0 || (c.profile != "bios_image" && c.profile != "synthetic") || !hex_digest(c.program_identity) || !hex_digest(c.disc_identity))
    return unverifiable("missing or malformed identity");
  const json::Value *firmware = root->get("firmware");   // absent in programs older than ADR 0366: those name their BIOS only
  if (firmware != nullptr) {
    const std::string kind = firmware->is_object() ? firmware->str("kind") : std::string();
    if (kind != "native" && kind != "original") return unverifiable("unknown firmware statement");
    c.native_firmware = kind == "native";
    if (c.native_firmware) c.firmware = {firmware->str("implementation_version"), firmware->str("compatibility_profile"), firmware->str("identity"), static_cast<std::uint32_t>(std::clamp(firmware->num("abi_version", 0), 0LL, 0xFFFFFFFFLL))};
  }
  const json::Value *bios = root->get("bios");
  if (c.native_firmware) {
    if (c.profile != "bios_image" || !hex_digest(c.firmware.identity) || (bios != nullptr && bios->kind != json::Value::Kind::null)) return unverifiable("malformed firmware statement");
  } else if (bios != nullptr && bios->is_object()) {
    c.bios_size = static_cast<std::uint64_t>(std::max(0LL, bios->num("size")));
    c.bios_sha256 = bios->str("sha256");
    if (!hex_digest(c.bios_sha256) || c.bios_size == 0 || c.bios_size > max_bios_bytes) return unverifiable("malformed BIOS statement");
  } else if (c.profile == "bios_image") {
    return unverifiable("the BIOS-image program states no BIOS");
  }
  const json::Value *files = root->get("disc_files");
  if (files == nullptr || !files->is_array() || files->items.empty() || files->items.size() > max_disc_files) return unverifiable("malformed disc table");
  std::set<std::string> seen;
  for (const auto &f : files->items) {
    FileFact fact;
    fact.name = f.is_object() ? f.str("name") : std::string();
    const long long size = f.is_object() ? f.num("size", -1) : -1;
    fact.sha256 = f.is_object() ? f.str("sha256") : std::string();
    if (!plain_name(fact.name) || size < 0 || !hex_digest(fact.sha256) || !seen.insert(fact.name).second) return unverifiable("malformed disc file entry");
    fact.size = static_cast<std::uint64_t>(size);
    c.disc_files.push_back(std::move(fact));
  }
  return c;
}

Claims describe_program(const fs::path &program, unsigned timeout_ms) {
  std::error_code ec;
  if (!fs::is_regular_file(program, ec)) {
    Claims c;
    c.refusal = Refusal::program_file_missing;
    return c;
  }
  const std::string exe = u8(program);
  std::vector<const char *> argv{exe.c_str(), "--describe", nullptr};
  // The statement goes to a temporary FILE, not a pipe: a redirected file behaves the same on every platform (a pipe read can return empty while the
  // program still has output - seen on Windows after the first 512 bytes).
  static std::atomic<unsigned> counter{0};
  const fs::path capture = fs::temp_directory_path() / ("segarecomp-describe-" + std::to_string(SDL_GetTicksNS() & 0xFFFFFFFFULL) + "-" + std::to_string(counter.fetch_add(1)) + ".txt");
  SDL_IOStream *sink = SDL_IOFromFile(u8(capture).c_str(), "wb");
  Claims fail_claims;
  fail_claims.refusal = Refusal::program_unverifiable;
  if (sink == nullptr) { fail_claims.detail = "its output could not be captured"; return fail_claims; }
  SDL_PropertiesID props = SDL_CreateProperties();
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_REDIRECT);
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_POINTER, sink);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_Process *process = SDL_CreateProcessWithProperties(props);
  SDL_DestroyProperties(props);
  SDL_CloseIO(sink);
  if (process == nullptr) { fs::remove(capture, ec); fail_claims.detail = "it could not be started"; return fail_claims; }
  const Uint64 deadline = SDL_GetTicks() + timeout_ms;
  bool timed_out = false;
  int code_out = -1;
  while (!SDL_WaitProcess(process, false, &code_out)) {
    if (SDL_GetTicks() > deadline) { timed_out = true; break; }
    SDL_Delay(5);
  }
  if (timed_out) { SDL_KillProcess(process, true); SDL_WaitProcess(process, true, &code_out); }
  SDL_DestroyProcess(process);
  std::string out;
  if (!timed_out && code_out == 0) {
    std::ifstream in(capture, std::ios::binary);
    char buffer[4096];
    while (in && out.size() < 12000U) { in.read(buffer, sizeof buffer); out.append(buffer, static_cast<std::size_t>(in.gcount())); }
  }
  fs::remove(capture, ec);
  if (timed_out) { fail_claims.detail = "it did not answer"; return fail_claims; }
  if (code_out != 0) { fail_claims.detail = "it does not understand the statement request (status " + std::to_string(code_out) + ")"; return fail_claims; }
  return parse_claims(out);
}

// ---- the native firmware (ADR 0366 2.13): the contract's rules, asked - never repeated - here ----

namespace {

Refusal region_refusal(const firmware::FirmwareSelection &selection) {
  switch (selection.result) {
    case firmware::FirmwareEligibility::eligible: return Refusal::none;
    case firmware::FirmwareEligibility::region_unrecognized: return Refusal::firmware_region_unrecognized;
    default: return Refusal::firmware_region_unsupported;
  }
}

// The disc's profile from its first file alone (track 1 starts at its first byte, see disc.hpp): no hashing, so it is cheap enough for every status check.
firmware::FirmwareSelection selection_of_file(const fs::path &first_file) {
  std::vector<std::uint8_t> head(segarecomp::kDiscRawBytes);
  std::ifstream in(first_file, std::ios::binary);
  in.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, in.gcount())));
  bool raw = head.size() == segarecomp::kDiscRawBytes && head[0] == 0U && head[11] == 0U;   // the 12-byte sync pattern of a 2,352-byte sector
  for (std::size_t i = 1; i < 11U && raw; ++i) raw = head[i] == 0xFFU;
  return firmware::select_firmware_profile_of_block(std::span<const std::uint8_t>(head).subspan(raw ? 16U : 0U));
}

// What the program states about its firmware, for the disc whose first file this is. `outdated`: set to the stated version when the program plays with another one.
Refusal check_firmware(const FirmwareStatement &stated, const fs::path &first_file, std::string &outdated, std::string &detail) {
  const firmware::FirmwareSelection selection = selection_of_file(first_file);
  if (selection.profile == nullptr) { detail = selection.message; return region_refusal(selection); }
  const firmware::NativeFirmwareStatement now = firmware::current_native_firmware(selection.profile->id);
  switch (firmware::judge_native_firmware({stated.version, stated.profile, stated.identity, stated.abi}, selection.profile->id)) {
    case firmware::NativeFirmwareStanding::current: return Refusal::none;
    case firmware::NativeFirmwareStanding::other_version: outdated = stated.version; return Refusal::none;
    case firmware::NativeFirmwareStanding::other_abi:
      detail = "its firmware is " + stated.version + " with interface " + std::to_string(stated.abi) + ", and this version has " + now.implementation_version + " with interface " + std::to_string(now.abi_version);
      return Refusal::program_firmware_stale;
    case firmware::NativeFirmwareStanding::other_profile:
      detail = "its firmware is for the console " + stated.profile + ", and this disc needs " + now.profile;
      return Refusal::program_firmware_stale;
    case firmware::NativeFirmwareStanding::invalid: break;
  }
  return Refusal::program_firmware_invalid;
}

State firmware_state(Refusal r) { return r == Refusal::program_firmware_stale || r == Refusal::program_firmware_invalid ? State::stale : State::mismatched; }

}  // namespace

std::string native_firmware_version() { return firmware::current_native_firmware("").implementation_version; }

std::string outdated_firmware_message(const std::string &program_version) {
  return "Built with Segarecomp firmware " + program_version + "; this version has " + native_firmware_version() + ". It still plays. Update the game to bring it up to date: your in-game saves stay, save states made with " + program_version +
         " will not load afterwards.";
}

bool adopt_firmware_statement(EntryRecord &record, const Plan &plan) {
  if (!record.native() || !plan.claims.firmware.stated() || record.program.firmware == plan.claims.firmware) return false;
  record.program.firmware = plan.claims.firmware;
  return true;
}

// ---- status ----

Status quick_status(const EntryRecord &r) {
  if ((!r.native() && r.bios_path.empty()) || r.cue_path.empty()) return fail(State::inputs_not_configured, Refusal::inputs_missing);
  std::error_code ec;
  const fs::path cue = from_u8(r.cue_path);
  if (!r.native()) {   // the native firmware is part of the program: there is no file to measure
    const Digest b = hash_file(from_u8(r.bios_path), max_bios_bytes);
    if (!b.ok) return fail(State::inputs_not_configured, b.error == "missing" ? Refusal::bios_missing : b.error == "too_large" ? Refusal::bios_too_large : Refusal::bios_unreadable);
    if (b.size != r.bios_size || b.sha256 != r.bios_sha256) return fail(State::mismatched, Refusal::bios_changed);
  }
  const Digest c = hash_file(cue, max_cue_bytes);
  if (!c.ok) return fail(State::inputs_not_configured, c.error == "missing" ? Refusal::cue_missing : Refusal::cue_changed);
  if (c.sha256 != r.cue_sha256) return fail(State::mismatched, Refusal::cue_changed);
  if (r.program.path.empty()) { Status st = fail(State::no_program, Refusal::program_missing); st.bios_ok = true; return st; }
  Status st;
  st.bios_ok = true;
  const fs::path program = from_u8(r.program.path);
  if (!fs::is_regular_file(program, ec)) return fail(State::stale, Refusal::program_file_missing);
  if (fs::file_size(program, ec) != r.program.size || mtime_of(program) != r.program.mtime) return fail(State::stale, Refusal::program_changed);
  if (r.program.runtime_abi != supported_runtime_abi) return fail(State::stale, Refusal::program_abi_unsupported);
  if (!r.program.viewer) return fail(State::headless_only, Refusal::program_headless_only);
  if (!r.overlay_path.empty() && !fs::is_regular_file(from_u8(r.overlay_path), ec)) return fail(State::stale, Refusal::program_file_missing);
  const fs::path dir = disc_dir_of(r);
  for (const auto &f : r.disc_files) {
    const fs::path file = dir / from_u8(f.name);
    if (!fs::is_regular_file(file, ec)) return fail(State::inputs_not_configured, Refusal::disc_file_missing, f.name);
    if (fs::file_size(file, ec) != f.size) return fail(State::mismatched, Refusal::disc_file_size_mismatch, f.name);
  }
  if (r.native() && r.program.firmware.stated() && !r.disc_files.empty()) {
    std::string detail;
    if (const Refusal fw = check_firmware(r.program.firmware, dir / from_u8(r.disc_files.front().name), st.outdated_firmware, detail); fw != Refusal::none) return fail(firmware_state(fw), fw, detail);
  }
  st.disc_ok = true;
  st.program_ok = true;
  st.state = State::ready;
  return st;
}

namespace {

// What the files in the user's disc folder must be for a program whose table is `program_files`: that table, or, with a disc overlay (ADR 0363), the originals the recorded overlay turns into it.
// The overlay is the one the build recorded (its SHA-256); the program lays it over the files and checks both digests again before the first guest instruction.
Refusal folder_files(const EntryRecord &r, const std::vector<FileFact> &program_files, std::vector<FileFact> &out, const std::atomic<bool> *cancel) {
  out = program_files;
  if (r.overlay_path.empty()) return Refusal::none;
  const Digest d = hash_file(from_u8(r.overlay_path), max_overlay_bytes, nullptr, cancel);
  if (!d.ok) return d.error == "missing" ? Refusal::program_file_missing : Refusal::program_changed;
  if (d.sha256 != r.overlay_sha256) return Refusal::program_changed;
  const auto table = segarecomp::mod::read_disc_overlay_table(from_u8(r.overlay_path));
  if (!table || table->size() != out.size()) return Refusal::program_changed;
  for (std::size_t i = 0; i < out.size(); ++i) {
    if ((*table)[i].size != out[i].size || (*table)[i].patched_sha256 != out[i].sha256) return Refusal::program_disc_mismatch;
    out[i].sha256 = (*table)[i].original_sha256;
  }
  return Refusal::none;
}

// The claims against the measured files; `Refusal::none` when they agree.
Refusal check_claims(const Claims &claims, const EntryRecord &r, std::string &detail) {
  if (claims.refusal != Refusal::none) { detail = claims.detail; return claims.refusal; }
  if (claims.runtime_abi != supported_runtime_abi) { detail = "runtime contract " + std::to_string(claims.runtime_abi); return Refusal::program_abi_unsupported; }
  if (claims.profile != "bios_image") { detail = "not a BIOS-image program"; return Refusal::program_bios_mismatch; }
  if (!claims.viewer) return Refusal::program_headless_only;
  if (claims.native_firmware != r.native()) {
    detail = r.native() ? "it needs a BIOS image, and this game uses the Segarecomp firmware" : "it was built with the Segarecomp firmware, and this game uses your BIOS image";
    return Refusal::program_bios_mismatch;
  }
  if (claims.bios_sha256 != r.bios_sha256 || claims.bios_size != r.bios_size) return Refusal::program_bios_mismatch;
  return Refusal::none;
}

} // namespace

Plan prepare_launch(const EntryRecord &r, bool check_disc_digests, std::atomic<std::uint64_t> *done, const std::atomic<bool> *cancel) {
  Plan plan;
  plan.status = quick_status(r);
  // A "stale" quick status (changed stamp) is re-examined below: the file hash is the authority, not the modification time.
  const bool stamp_only = plan.status.state == State::stale && plan.status.refusal == Refusal::program_changed;
  if (plan.status.state != State::ready && !stamp_only) return plan;
  plan.program = from_u8(r.program.path);
  if (!r.native()) plan.bios = from_u8(r.bios_path);
  plan.disc_dir = disc_dir_of(r);
  const Digest p = hash_file(plan.program, max_program_bytes, done, cancel);
  if (!p.ok) { plan.status = fail(State::stale, p.error == "missing" ? Refusal::program_file_missing : Refusal::program_changed, p.error); return plan; }
  if (p.size != r.program.size || p.sha256 != r.program.sha256) { plan.status = fail(State::stale, Refusal::program_changed); return plan; }
  plan.program_mtime = mtime_of(plan.program);
  if (r.program.runtime_abi != supported_runtime_abi) { plan.status = fail(State::stale, Refusal::program_abi_unsupported); return plan; }
  plan.claims = describe_program(plan.program);
  std::string detail;
  const Refusal claim = check_claims(plan.claims, r, detail);
  if (claim != Refusal::none) {
    const State s = claim == Refusal::program_headless_only ? State::headless_only
                    : claim == Refusal::program_bios_mismatch || claim == Refusal::program_disc_mismatch ? State::mismatched : State::stale;
    plan.status = fail(s, claim, detail);
    return plan;
  }
  if (plan.claims.program_identity != r.program.program_identity || plan.claims.disc_identity != r.program.disc_identity) {
    plan.status = fail(State::stale, Refusal::program_changed, "its identity differs from the one verified at import");
    return plan;
  }
  // The disc files the program states, measured next to the CUE: sizes always, digests on request (the program re-verifies them again itself).
  std::vector<FileFact> wanted;
  if (const Refusal overlay = folder_files(r, plan.claims.disc_files, wanted, cancel); overlay != Refusal::none) { plan.status = fail(State::stale, overlay); return plan; }
  if (!r.overlay_path.empty()) plan.overlay = from_u8(r.overlay_path);
  std::error_code ec;
  for (const auto &f : wanted) {
    const fs::path file = plan.disc_dir / from_u8(f.name);
    if (!fs::is_regular_file(file, ec)) { plan.status = fail(State::inputs_not_configured, Refusal::disc_file_missing, f.name); return plan; }
    if (fs::file_size(file, ec) != f.size) { plan.status = fail(State::mismatched, Refusal::disc_file_size_mismatch, f.name); return plan; }
    if (check_disc_digests) {
      const Digest d = hash_file(file, f.size, done, cancel);
      if (!d.ok) { plan.status = fail(State::inputs_not_configured, d.error == "cancelled" ? Refusal::disc_file_changed : Refusal::disc_file_missing, f.name); return plan; }
      if (d.sha256 != f.sha256) { plan.status = fail(State::mismatched, Refusal::disc_file_changed, f.name); return plan; }
    }
  }
  plan.status = Status{};
  if (r.native())
    if (const Refusal fw = check_firmware(plan.claims.firmware, plan.disc_dir / from_u8(wanted.front().name), plan.status.outdated_firmware, detail); fw != Refusal::none) { plan.status = fail(firmware_state(fw), fw, detail); return plan; }
  plan.status.state = State::ready;
  plan.status.bios_ok = plan.status.disc_ok = plan.status.program_ok = true;
  return plan;
}

// ---- import ----

namespace {

ImportResult refuse(Refusal r, std::string detail = {}) {
  ImportResult out;
  out.refusal = r;
  out.detail = std::move(detail);
  return out;
}

bool same_table(const std::vector<FileFact> &a, const std::vector<FileFact> &b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].name != b[i].name || a[i].size != b[i].size || a[i].sha256 != b[i].sha256) return false;
  return true;
}

// Verifies `program` for `r` (BIOS and CUE already measured) and fills the program, disc table and verification flag. On failure `r` is untouched.
ImportResult verify_program_for(EntryRecord r, const fs::path &program, std::atomic<std::uint64_t> *done, const std::atomic<bool> *cancel) {
  ImportResult out;
  out.record = r;
  const Digest p = hash_file(program, max_program_bytes, done, cancel);
  if (!p.ok) {
    out.refusal = p.error == "missing" ? Refusal::program_file_missing : Refusal::program_unverifiable;
    out.detail = p.error;
    return out;
  }
  const Claims claims = describe_program(program);
  std::string detail;
  const Refusal claim = check_claims(claims, r, detail);
  if (claim != Refusal::none) { out.refusal = claim; out.detail = detail; return out; }
  // Replacing a program of an entry whose disc is already verified: the new one must be built for the same disc files.
  if (r.disc_verified && !same_table(r.disc_files, claims.disc_files)) { out.refusal = Refusal::program_disc_mismatch; return out; }
  std::error_code ec;
  const fs::path dir = from_u8(r.cue_path).parent_path();
  std::vector<FileFact> wanted;
  if (const Refusal overlay = folder_files(r, claims.disc_files, wanted, cancel); overlay != Refusal::none) { out.refusal = overlay; return out; }
  for (const auto &f : wanted) {
    const fs::path file = dir / from_u8(f.name);
    if (!fs::is_regular_file(file, ec)) { out.refusal = Refusal::disc_file_missing; out.detail = f.name; return out; }
    if (fs::file_size(file, ec) != f.size) { out.refusal = Refusal::disc_file_size_mismatch; out.detail = f.name; return out; }
    const Digest d = hash_file(file, f.size, done, cancel);
    if (!d.ok) { out.refusal = d.error == "cancelled" ? Refusal::disc_file_changed : Refusal::disc_file_missing; out.detail = f.name; return out; }
    if (d.sha256 != f.sha256) { out.refusal = Refusal::disc_file_changed; out.detail = f.name; return out; }
  }
  std::string outdated;   // an older firmware version is attached like the current one: the program is whole
  if (r.native())
    if (const Refusal fw = check_firmware(claims.firmware, dir / from_u8(wanted.front().name), outdated, detail); fw != Refusal::none) { out.refusal = fw; out.detail = detail; return out; }
  r.disc_files = claims.disc_files;
  r.disc_verified = true;
  r.program.path = u8(program);
  r.program.size = p.size;
  r.program.mtime = mtime_of(program);
  r.program.sha256 = p.sha256;
  r.program.program_identity = claims.program_identity;
  r.program.disc_identity = claims.disc_identity;
  r.program.runtime_abi = claims.runtime_abi;
  r.program.viewer = claims.viewer;
  r.program.firmware = claims.firmware;
  r.program.verified_at = static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
  out.record = r;
  out.program_attached = true;
  return out;
}

} // namespace

ImportResult import_entry(const ImportRequest &request, std::atomic<std::uint64_t> *done, const std::atomic<bool> *cancel) {
  if (request.bios.empty() != request.native_firmware || request.cue.empty()) return refuse(Refusal::inputs_missing);   // exactly one of a BIOS image and the native firmware
  EntryRecord r;
  Digest b;
  if (!request.native_firmware) b = hash_file(request.bios, max_bios_bytes, done, cancel);
  if (!request.native_firmware && !b.ok) return refuse(b.error == "missing" ? Refusal::bios_missing : b.error == "too_large" ? Refusal::bios_too_large : Refusal::bios_unreadable);
  const Digest c = hash_file(request.cue, max_cue_bytes, done, cancel);
  if (!c.ok) return refuse(c.error == "too_large" ? Refusal::cue_changed : Refusal::cue_missing, c.error == "too_large" ? "that is not a CUE sheet (too large)" : std::string());
  if (request.native_firmware) r.firmware = "native";
  r.bios_path = u8(request.bios);
  r.bios_size = b.size;
  r.bios_sha256 = b.sha256;
  r.cue_path = u8(request.cue);
  r.cue_size = c.size;
  r.cue_sha256 = c.sha256;
  ImportResult out;
  if (!request.program.empty()) {
    out = verify_program_for(r, request.program, done, cancel);
    if (!out.program_attached) { const Refusal why = out.refusal; const std::string detail = out.detail; out = ImportResult{}; out.refusal = why; out.detail = detail; out.record = r; }
  } else {
    out.record = r;
  }
  out.title = clean_title(u8(request.cue.stem()));
  if (out.title.empty()) out.title = "Sega CD game";
  return out;
}

ImportResult attach_program(const EntryRecord &record, const fs::path &program, std::atomic<std::uint64_t> *done, const std::atomic<bool> *cancel) {
  ImportResult out = verify_program_for(record, program, done, cancel);
  if (!out.program_attached) { const Refusal why = out.refusal; const std::string detail = out.detail; out = ImportResult{}; out.refusal = why; out.detail = detail; out.record = record; }
  return out;
}

// ---- running ----

std::uint64_t replay_end_tick(const fs::path &script, unsigned margin_frames) {
  constexpr std::uint64_t frame = UINT64_C(262) * 3420U * 500000U, first_onset = UINT64_C(111858) * 500000U;
  std::uint64_t last = 0;
  std::ifstream in(script, std::ios::binary);
  std::string line;
  std::size_t lines = 0;
  while (std::getline(in, line) && ++lines <= 8192) {  // the grammar allows 4,096 events
    std::uint64_t tick = 0;
    std::size_t digits = 0;
    while (digits < line.size() && digits < 19 && line[digits] >= '0' && line[digits] <= '9') tick = tick * 10 + static_cast<std::uint64_t>(line[digits++] - '0');
    if (digits > 0 && digits < line.size() && line[digits] == ' ' && tick > last) last = tick;
  }
  return (last != 0 ? last : first_onset) + static_cast<std::uint64_t>(margin_frames) * frame;
}

std::vector<std::uint8_t> formatted_backup_ram() {
  constexpr std::size_t size = 0x2000, block = 64;
  std::vector<std::uint8_t> image(size, 0);
  std::vector<std::uint8_t> trailer;
  trailer.insert(trailer.end(), 11, static_cast<std::uint8_t>('_'));
  trailer.insert(trailer.end(), {0, 0, 0, 0, 0x40});
  const std::uint16_t free_blocks = static_cast<std::uint16_t>(size / block - 3);  // 125 for an empty internal RAM
  for (int i = 0; i < 4; ++i) { trailer.push_back(static_cast<std::uint8_t>(free_blocks >> 8)); trailer.push_back(static_cast<std::uint8_t>(free_blocks & 0xFF)); }
  trailer.insert(trailer.end(), 8, 0);
  for (const char c : std::string("SEGA_CD_ROM")) trailer.push_back(static_cast<std::uint8_t>(c));
  trailer.insert(trailer.end(), {0, 1, 0, 0, 0});
  for (const char c : std::string("RAM_CARTRIDGE___")) trailer.push_back(static_cast<std::uint8_t>(c));
  std::copy(trailer.begin(), trailer.end(), image.end() - static_cast<std::ptrdiff_t>(block));
  return image;
}

namespace {
bool read_all(const fs::path &path, std::vector<std::uint8_t> &bytes) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !in.bad();
}
}  // namespace

// Temporary file in the same folder, then one rename over the target: a failure at any step leaves the previous target exactly as it was.
// (std::filesystem::rename replaces an existing file on POSIX and on Windows. Power-loss durability beyond the OS's own ordering is not claimed.)
bool write_file_atomic(const fs::path &path, const std::vector<std::uint8_t> &bytes) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  const fs::path tmp = fs::path(path).concat(".tmp");
  {
    if (!launcher::write_private_file(tmp, bytes.data(), bytes.size())) { fs::remove(tmp, ec); return false; }
  }
  fs::rename(tmp, path, ec);
  if (ec) { fs::remove(tmp, ec); return false; }
  return true;
}

BackupStatus ensure_backup_ram(const fs::path &path) {
  std::error_code ec;
  const fs::file_status status = fs::status(path, ec);
  if (fs::exists(status)) {
    // A save already exists: it is player data. Any 8 KiB content is loaded unchanged; anything else is an error, never replaced.
    if (!fs::is_regular_file(status)) return BackupStatus::unreadable;
    std::vector<std::uint8_t> have;
    if (!read_all(path, have)) return BackupStatus::unreadable;
    return have.size() == formatted_backup_ram().size() ? BackupStatus::ok : BackupStatus::wrong_size;
  }
  if (status.type() != fs::file_type::not_found) return BackupStatus::unreadable;
  return write_file_atomic(path, formatted_backup_ram()) ? BackupStatus::created : BackupStatus::not_writable;
}

bool write_pristine_backup_ram(const fs::path &path) { return write_file_atomic(path, formatted_backup_ram()); }

CommitStatus commit_backup_ram(const fs::path &canonical, const fs::path &candidate) {
  std::error_code ec;
  if (!fs::is_regular_file(candidate, ec)) return CommitStatus::no_candidate;
  std::vector<std::uint8_t> bytes;
  if (!read_all(candidate, bytes) || bytes.size() != formatted_backup_ram().size()) { fs::remove(candidate, ec); return CommitStatus::invalid_candidate; }
  // One previous generation is kept beside the save (best effort; the atomic rename below is what protects the save itself).
  if (fs::is_regular_file(canonical, ec)) fs::copy_file(canonical, fs::path(canonical).concat(".prev"), fs::copy_options::overwrite_existing, ec);
  fs::rename(candidate, canonical, ec);
  if (ec) { fs::remove(candidate, ec); return CommitStatus::replace_failed; }
  return CommitStatus::committed;
}

SaveOutcome finish_backup_ram(const RunOptions &options, int exit_code) {
  if (options.backup_ram_out.empty()) return SaveOutcome::not_requested;
  if (exit_code != 0) {
    std::error_code ec;
    fs::remove(options.backup_ram_out, ec);
    return SaveOutcome::kept_run_failed;
  }
  return commit_backup_ram(options.backup_ram, options.backup_ram_out) == CommitStatus::committed ? SaveOutcome::stored : SaveOutcome::kept_commit_failed;
}

std::string describe_backup(BackupStatus status) {
  switch (status) {
    case BackupStatus::ok: case BackupStatus::created: return "";
    case BackupStatus::wrong_size: return "This game's save file is not a valid 8 KiB Sega CD save, so it was left untouched and the game was not started. Move or delete backup-ram.bin in the game's folder to start a new save.";
    case BackupStatus::unreadable: return "This game's save file cannot be read, so it was left untouched and the game was not started.";
    case BackupStatus::not_writable: return "The folder for this game's save cannot be written.";
  }
  return "";
}

BackupStatus prepare_backup_ram(RunOptions &options, const fs::path &dir, bool persistent) {
  options.backup_ram_out.clear();
  if (!persistent) {
    // Replays, recordings: a defined input every time, and the player's save is never an input or an output.
    options.backup_ram = dir / "replay-backup-ram.bin";
    return write_pristine_backup_ram(options.backup_ram) ? BackupStatus::created : BackupStatus::not_writable;
  }
  options.backup_ram = dir / "backup-ram.bin";
  const BackupStatus status = ensure_backup_ram(options.backup_ram);
  if (status == BackupStatus::ok || status == BackupStatus::created) {
    options.backup_ram_out = dir / "backup-ram.next";
    std::error_code ec;
    fs::remove(options.backup_ram_out, ec);  // a candidate left by an earlier crash is never mistaken for this run's
  }
  return status;
}

// ---- moving saves ----

namespace {

constexpr std::size_t medium_bytes = std::size_t{SCD_BRAM_MAX_BLOCKS} * SCD_BRAM_BLOCK;   // 8 KiB

// The file's bytes when it is a plain 8 KiB file. missing / unreadable otherwise; `files` only says that the bytes are there, judge_medium() decides.
MediumState read_medium(const fs::path &file, std::vector<std::uint8_t> &bytes) {
  bytes.clear();
  std::error_code ec;
  const fs::file_status status = fs::symlink_status(file, ec);
  if (status.type() == fs::file_type::not_found) return MediumState::missing;
  if (status.type() != fs::file_type::regular || fs::file_size(file, ec) != medium_bytes || ec || !read_all(file, bytes) || bytes.size() != medium_bytes) { bytes.clear(); return MediumState::unreadable; }
  return MediumState::files;
}

SaveMedium judge_medium(MediumState read, std::vector<std::uint8_t> bytes) {   // a copy: the codec's image type is mutable
  SaveMedium m;
  m.state = read;
  if (read != MediumState::files) return m;
  m.sha256 = segarecomp::sha256_hex(bytes);
  std::vector<std::uint8_t> dirty(SCD_BRAM_MAX_BLOCKS);
  const ScdBramImage image{bytes.data(), dirty.data(), SCD_BRAM_MAX_BLOCKS};
  if (scd_bram_classify(bytes.data() + medium_bytes - SCD_BRAM_BLOCK) != SCD_BRAM_FORMATTED) { m.state = MediumState::unformatted; return m; }
  std::uint32_t free_blocks = 0, count = 0;
  m.state = MediumState::inconsistent;
  if (scd_bram_reconcile(&image) != SCD_BRAM_OK || scd_bram_counters(&image, &free_blocks, &count) != SCD_BRAM_OK) return m;
  std::vector<MediumFile> files;
  for (std::uint32_t k = 0; k < count; ++k) {
    ScdBramEntry e{};
    if (scd_bram_entry(&image, k, &e) != SCD_BRAM_OK) return m;
    MediumFile f;
    for (const std::uint8_t c : e.name) f.name.push_back(c >= 0x20U && c < 0x7FU ? static_cast<char>(c) : '?');
    while (!f.name.empty() && f.name.back() == ' ') f.name.pop_back();
    f.blocks = e.size;
    files.push_back(std::move(f));
  }
  m.files = std::move(files);
  m.state = m.files.empty() ? MediumState::empty : MediumState::files;
  return m;
}

fs::path kept_name(const fs::path &destination, unsigned number) {
  return destination.parent_path() / fs::path(destination.stem()).concat(".kept-" + std::to_string(number)).concat(destination.extension().native());
}
constexpr unsigned max_kept = 9999;
unsigned next_kept(const fs::path &destination, unsigned from) {   // a name nothing has, not even a dangling link
  std::error_code ec;
  while (from <= max_kept && fs::symlink_status(kept_name(destination, from), ec).type() != fs::file_type::not_found) ++from;
  return from;
}

// The destination's bytes under a new name. copy_options::none creates the file exclusively, so a name taken meanwhile is never overwritten.
fs::path keep_medium(const fs::path &destination, const std::vector<std::uint8_t> &bytes) {
  for (unsigned n = next_kept(destination, 1); n <= max_kept; n = next_kept(destination, n + 1)) {
    const fs::path kept = kept_name(destination, n);
    std::error_code ec;
    if (fs::copy_file(destination, kept, fs::copy_options::none, ec)) {
      std::vector<std::uint8_t> back;
      return read_all(kept, back) && back == bytes ? kept : fs::path();
    }
    if (ec != std::errc::file_exists) return {};
  }
  return {};
}

SaveImportPlan decide(const fs::path &source, const fs::path &destination, std::vector<std::uint8_t> &from, std::vector<std::uint8_t> &to) {
  SaveImportPlan plan;
  plan.source = source;
  plan.destination = destination;
  const MediumState from_read = read_medium(source, from), to_read = read_medium(destination, to);
  plan.from = judge_medium(from_read, from);
  plan.to = judge_medium(to_read, to);
  plan.step = [&] {
    switch (plan.from.state) {
      case MediumState::missing: return SaveImport::source_missing;
      case MediumState::unreadable: return SaveImport::source_unreadable;
      case MediumState::unformatted: return SaveImport::source_unformatted;
      case MediumState::inconsistent: return SaveImport::source_inconsistent;
      case MediumState::empty: return SaveImport::source_empty;
      case MediumState::files: break;
    }
    if (plan.to.state == MediumState::unreadable) return SaveImport::destination_unreadable;
    if (to == from) return SaveImport::nothing_to_do;
    return plan.to.state == MediumState::missing || plan.to.state == MediumState::empty ? SaveImport::ready : SaveImport::needs_replace;
  }();
  if (plan.step == SaveImport::needs_replace) plan.keep_as = kept_name(destination, next_kept(destination, 1));
  return plan;
}

}  // namespace

SaveMedium inspect_backup_ram(const fs::path &file) {
  std::vector<std::uint8_t> bytes;
  const MediumState read = read_medium(file, bytes);
  return judge_medium(read, std::move(bytes));
}

std::string describe_medium(const SaveMedium &medium) {
  switch (medium.state) {
    case MediumState::missing: return "no save data";
    case MediumState::unreadable: return "a save file that is not a plain 8 KiB file or cannot be read";
    case MediumState::unformatted: return "unformatted backup RAM";
    case MediumState::inconsistent: return "backup RAM whose directory is damaged";
    case MediumState::empty: return "formatted backup RAM without a file";
    case MediumState::files: break;
  }
  std::string text = std::to_string(medium.files.size()) + (medium.files.size() == 1U ? " file: " : " files: ");
  for (std::size_t i = 0; i < medium.files.size(); ++i)
    text += (i == 0U ? "" : ", ") + medium.files[i].name + " (" + std::to_string(medium.files[i].blocks) + (medium.files[i].blocks == 1U ? " block)" : " blocks)");
  return text;
}

const char *save_import_code(SaveImport outcome) {
  switch (outcome) {
    case SaveImport::ready: return "ready";
    case SaveImport::needs_replace: return "needs_replace";
    case SaveImport::nothing_to_do: return "identical";
    case SaveImport::source_missing: return "source_missing";
    case SaveImport::source_unreadable: return "source_unreadable";
    case SaveImport::source_unformatted: return "source_unformatted";
    case SaveImport::source_inconsistent: return "source_inconsistent";
    case SaveImport::source_empty: return "source_empty";
    case SaveImport::destination_unreadable: return "destination_unreadable";
    case SaveImport::imported: return "imported";
    case SaveImport::changed: return "changed";
    case SaveImport::keep_failed: return "keep_failed";
    case SaveImport::write_failed: return "write_failed";
  }
  return "unknown";
}

std::string save_import_message(SaveImport outcome) {
  switch (outcome) {
    case SaveImport::ready: return "The saves can be copied.";
    case SaveImport::needs_replace: return "This game already has save data. It is replaced only when you confirm it, and it is kept under another name first.";
    case SaveImport::nothing_to_do: return "Both versions already have the same saves. Nothing was changed.";
    case SaveImport::source_missing: case SaveImport::source_empty: return "The other version has no saves yet. Nothing was changed.";
    case SaveImport::source_unreadable: return "The other version's save file is not a plain 8 KiB file or cannot be read. Nothing was changed.";
    case SaveImport::source_unformatted: return "The other version's backup RAM is not formatted, so it holds no saves. Nothing was changed.";
    case SaveImport::source_inconsistent: return "The other version's backup RAM is damaged: its directory contradicts itself. It is not copied, and nothing was changed.";
    case SaveImport::destination_unreadable: return "This game's own save file is not a plain 8 KiB file or cannot be read, so it is not replaced. Move backup-ram.bin out of the game's folder first.";
    case SaveImport::imported: return "The saves were copied.";
    case SaveImport::changed: return "The saves changed after they were checked. Nothing was copied; try again.";
    case SaveImport::keep_failed: return "This game's current save data could not be kept under another name, so nothing was replaced.";
    case SaveImport::write_failed: return "The saves could not be written. This game's previous save data is still in place.";
  }
  return {};
}

SaveImportPlan plan_save_import(const fs::path &source, const fs::path &destination) {
  std::vector<std::uint8_t> from, to;
  return decide(source, destination, from, to);
}

SaveImportResult import_saves(const SaveImportPlan &plan, bool replace) {
  if (!plan.possible()) return {plan.step, {}};
  if (plan.step == SaveImport::needs_replace && !replace) return {SaveImport::needs_replace, {}};
  std::vector<std::uint8_t> from, to;
  const SaveImportPlan now = decide(plan.source, plan.destination, from, to);
  if (now.step != plan.step || now.from.sha256 != plan.from.sha256 || now.to.sha256 != plan.to.sha256) return {SaveImport::changed, {}};
  SaveImportResult result;
  if (now.step == SaveImport::needs_replace) {
    result.kept = keep_medium(plan.destination, to);
    if (result.kept.empty()) { result.outcome = SaveImport::keep_failed; return result; }
  }
  std::vector<std::uint8_t> back;
  if (write_file_atomic(plan.destination, from)) {
    if (read_all(plan.destination, back) && back == from) { result.outcome = SaveImport::imported; return result; }
    std::error_code ec;   // written, and it does not read back: the previous state returns
    if (now.to.state == MediumState::missing) fs::remove(plan.destination, ec);
    else (void)write_file_atomic(plan.destination, to);
  }
  result.outcome = SaveImport::write_failed;
  return result;
}

std::vector<std::string> run_arguments(const Plan &plan, const RunOptions &o) {
  std::vector<std::string> args{"--disc-dir", u8(plan.disc_dir)};
  if (!plan.bios.empty()) { args.emplace_back("--bios"); args.push_back(u8(plan.bios)); }   // a native-firmware program refuses the option
  args.emplace_back("--instruction-budget");
  args.push_back(std::to_string(o.instruction_budget));
  if (!plan.overlay.empty()) { args.emplace_back("--disc-overlay"); args.push_back(u8(plan.overlay)); }
  if (!o.backup_ram.empty()) { args.emplace_back("--backup-ram"); args.push_back(u8(o.backup_ram)); }
  if (!o.backup_ram_out.empty() && !o.backup_ram.empty()) { args.emplace_back("--backup-ram-out"); args.push_back(u8(o.backup_ram_out)); }
  append_ram_cartridge_arguments(o, args);
  if (!o.report.empty()) { args.emplace_back("--report"); args.push_back(u8(o.report)); }
  if (o.until_tick != 0) { args.emplace_back("--until-tick"); args.push_back(std::to_string(o.until_tick)); }
  if (!o.record_to.empty()) { args.emplace_back("--record-input"); args.push_back(u8(o.record_to)); }
  else if (!o.replay_from.empty()) { args.emplace_back("--input-script"); args.push_back(u8(o.replay_from)); }
  return args;
}

Outcome read_outcome(const fs::path &report, int exit_code) {
  Outcome o;
  o.exit_code = exit_code;
  std::error_code ec;
  if (report.empty() || !fs::is_regular_file(report, ec) || fs::file_size(report, ec) > (8U << 20U)) return o;
  std::ifstream in(report, std::ios::binary);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const auto root = json::parse(text);  // the parser bounds size and depth itself
  if (!root || !root->is_object()) return o;
  o.report_read = true;
  o.result = root->str("result");
  if (const json::Value *stop = root->get("stop"); stop != nullptr && stop->is_object() && o.result == "stopped") o.stop_class = stop->str("class");
  if (const json::Value *live = root->get("live"); live != nullptr && live->is_object()) {
    o.live_outcome = live->str("outcome");
    o.frames = static_cast<std::uint64_t>(std::max(0LL, live->num("frames")));
    o.presented = static_cast<std::uint64_t>(std::max(0LL, live->num("presented")));
  }
  if (const json::Value *input = root->get("input"); input != nullptr && input->is_object()) o.input_events = static_cast<std::uint64_t>(std::max(0LL, input->num("events")));
  return o;
}

bool is_refusal_exit(int exit_code) { return exit_code >= 20 && exit_code <= 28; }

std::string describe_outcome(const Outcome &o) {
  switch (o.exit_code) {
    case 0:
      if (o.live_outcome == "quit") return "Closed.";
      return "The program finished.";
    case 10: return "Typed execution stop: " + (o.stop_class.empty() ? std::string("(class not reported)") : o.stop_class) + ". The program stops rather than guess.";
    case 11: return o.result == "budget_exhausted" ? "The run reached its instruction budget." : "The run ended at its time limit.";
    case 20: return "The disc files do not match the program (refused before any guest instruction).";
    case 21: return "The BIOS image does not match the program (refused before any guest instruction).";
    case 22: return "The backup RAM or cartridge input was refused.";
    case 23: return "The input script was refused.";
    case 24: return "The viewer could not run (window, input or presentation failure).";
    case 25: return "The input recording reached its size limit; the part recorded so far was kept.";
    case 26: return "The input recorder refused a transition.";
    case 27: return "The input recording could not be written.";
    case 28: return "The game's backup RAM or cartridge could not be exported; the previous save was kept.";
    default: return "The program ended unexpectedly (status " + std::to_string(o.exit_code) + ").";
  }
}


// ---- SEG-150-T005: the Add game review of a CUE ----

namespace {

// The FILE names a CUE sheet references, in order, each once. Only names: layout, modes and sizes are the disc parser's. Bounded (the sheet is <= 64 KiB).
std::vector<std::string> cue_file_names(const std::string &text, unsigned *track_lines) {
  std::vector<std::string> names;
  std::size_t pos = 0, lines = 0;
  while (pos < text.size() && ++lines <= 4096U) {
    std::size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    std::size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    const auto word_is = [&](const char *word) {
      std::size_t n = 0;
      while (word[n] != '\0') {
        if (i + n >= line.size() || std::toupper(static_cast<unsigned char>(line[i + n])) != word[n]) return false;
        ++n;
      }
      return i + n < line.size() && (line[i + n] == ' ' || line[i + n] == '\t');
    };
    if (word_is("TRACK")) { if (track_lines != nullptr) ++*track_lines; continue; }
    if (!word_is("FILE")) continue;
    i += 4;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
    std::string name;
    if (i < line.size() && line[i] == '"') {
      const std::size_t close = line.find('"', i + 1);
      if (close == std::string::npos) continue;
      name = line.substr(i + 1, close - i - 1);
    } else {
      const std::size_t stop = line.find_first_of(" \t\r", i);
      name = line.substr(i, stop == std::string::npos ? std::string::npos : stop - i);
    }
    if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end() && names.size() < 64U) names.push_back(name);
  }
  return names;
}

std::string join_names(const std::vector<std::string> &names, std::size_t limit = 4) {
  std::string out;
  for (std::size_t i = 0; i < names.size() && i < limit; ++i) out += (i == 0 ? "" : ", ") + names[i];
  if (names.size() > limit) out += " and " + std::to_string(names.size() - limit) + " more";
  return out;
}

DiscInspection &finish(DiscInspection &r, DiscInspection::Verdict v, std::string reason, std::string detail, std::string next) {
  r.verdict = v;
  r.reason = std::move(reason);
  r.detail = std::move(detail);
  r.next_action = std::move(next);
  return r;
}

}  // namespace

DiscInspection inspect_disc(const fs::path &cue, const std::atomic<bool> *cancel) {
  DiscInspection r;
  r.title = clean_title(u8(cue.stem()));
  if (r.title.empty()) r.title = "Sega CD game";
  const auto cancelled = [&] { return cancel != nullptr && cancel->load(); };
  if (cancelled()) return finish(r, DiscInspection::Verdict::cancelled, "cancelled", "The check was cancelled.", "Add the file again to check it.");
  const Digest c = hash_file(cue, max_cue_bytes, nullptr, cancel);
  if (!c.ok) {
    if (c.error == "cancelled") return finish(r, DiscInspection::Verdict::cancelled, "cancelled", "The check was cancelled.", "Add the file again to check it.");
    return finish(r, DiscInspection::Verdict::unreadable, "cue_unreadable", c.error == "too_large" ? "That is not a CUE sheet (it is far too large)." : "The CUE sheet could not be read.",
                  "Check that the .cue file is a small text file next to its track files, then add it again.");
  }
  r.cue_sha256 = c.sha256;
  std::string text;
  {
    std::ifstream in(cue, std::ios::binary);
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }
  unsigned track_lines = 0;
  const std::vector<std::string> names = cue_file_names(text, &track_lines);
  r.tracks = track_lines;
  const fs::path dir = cue.parent_path();
  std::vector<std::string> missing;
  for (const std::string &name : names) {
    TrackFile f;
    f.name = name;
    std::error_code ec;
    if (plain_name(name)) {
      const fs::path file = dir / from_u8(name);
      f.found = fs::is_regular_file(file, ec) && !fs::is_symlink(file, ec);
      if (f.found) f.size = static_cast<std::uint64_t>(fs::file_size(file, ec));
    }
    if (!f.found) missing.push_back(name);
    r.files.push_back(std::move(f));
  }
  if (names.empty()) return finish(r, DiscInspection::Verdict::unsupported, "no_files", "The CUE sheet names no track file.", "Choose the .cue that belongs to a CUE/BIN disc image.");
  if (!missing.empty()) {
    return finish(r, DiscInspection::Verdict::tracks_missing, "tracks_missing", std::to_string(missing.size()) + " of " + std::to_string(names.size()) + " track " + (missing.size() == 1 ? "file is" : "files are") + " missing next to the CUE: " + join_names(missing) + ".",
                  "Put the missing file(s) in the same folder as the CUE sheet (the names must match), then add the CUE again.");
  }
  if (names.size() > max_disc_files)
    return finish(r, DiscInspection::Verdict::unsupported, "too_many_files", "The CUE sheet references " + std::to_string(names.size()) + " files; at most " + std::to_string(max_disc_files) + " are supported.",
                  "Use an image where the tracks share fewer files (for example one BIN for the whole disc).");
  if (cancelled()) return finish(r, DiscInspection::Verdict::cancelled, "cancelled", "The check was cancelled.", "Add the file again to check it.");
  const std::string layout_next = "Segarecomp reads CUE sheets whose files are BINARY, with MODE1/2048, MODE1/2352 and AUDIO tracks, all beside the CUE. Re-create the image in that layout.";
  const segarecomp::DiscLoadResult loaded = segarecomp::load_cue_disc(cue);
  if (cancelled()) return finish(r, DiscInspection::Verdict::cancelled, "cancelled", "The check was cancelled.", "Add the file again to check it.");
  if (!loaded.disc) {
    const std::string code = segarecomp::disc_error_name(loaded.error);
    return finish(r, DiscInspection::Verdict::unsupported, code, "This disc layout is not supported (reason: " + code + (loaded.detail.empty() ? std::string() : ", " + loaded.detail) + ").", layout_next);
  }
  r.tracks = static_cast<unsigned>(loaded.disc->tracks().size());
  const segarecomp::SegaCdBootResult boot = segarecomp::read_sega_cd_boot(*loaded.disc);
  if (!boot.header) {
    const std::string code = segarecomp::sega_cd_boot_error_name(boot.error);
    return finish(r, DiscInspection::Verdict::unsupported, code, "This does not look like a Sega CD disc (reason: " + code + ").", "Choose the .cue of a Sega CD disc image.");
  }
  r.region = boot.header->region;
  r.disc_identity = loaded.disc->identity();
  const firmware::FirmwareSelection native = firmware::select_firmware_profile(*loaded.disc);
  r.native_refusal = region_refusal(native);
  r.native_detail = native.message;
  return finish(r, DiscInspection::Verdict::ready, "ok", std::to_string(r.tracks) + (r.tracks == 1 ? " track" : " tracks") + " in " + std::to_string(names.size()) + (names.size() == 1 ? " file" : " files") + " found: " + join_names(names) + ".", "Ready to add.");
}

// ---- BIOS profiles ----

std::string bios_region_of_image(const std::vector<std::uint8_t> &image) {
  if (image.size() < 0x200U || image[0x100] != 'S' || image[0x101] != 'E' || image[0x102] != 'G' || image[0x103] != 'A') return {};
  bool j = false, u = false, e = false;
  for (std::size_t i = 0x1F0; i < 0x1F3U; ++i) { j = j || image[i] == 'J'; u = u || image[i] == 'U'; e = e || image[i] == 'E'; }
  if (static_cast<int>(j) + static_cast<int>(u) + static_cast<int>(e) != 1) return {};   // none or several: the header does not name one region, so none is claimed
  return j ? "Japan" : (u ? "USA" : "Europe");
}

std::string bios_region_of_file(const fs::path &file) {
  std::ifstream in(file, std::ios::binary);
  std::vector<std::uint8_t> head(0x200U);
  in.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<std::size_t>(std::max<std::streamsize>(0, in.gcount())));
  return bios_region_of_image(head);
}

BiosCheck check_bios_file(const fs::path &path, const std::string &expected_sha256) {
  BiosCheck out;
  const Digest d = hash_file(path, max_bios_bytes);
  if (!d.ok) { out.state = d.error == "missing" ? BiosCheckState::missing : d.error == "too_large" ? BiosCheckState::too_large : BiosCheckState::unreadable; return out; }
  out.sha256 = d.sha256;
  out.size = d.size;
  out.region = bios_region_of_file(path);
  out.state = !expected_sha256.empty() && d.sha256 != expected_sha256 ? BiosCheckState::changed : BiosCheckState::ok;
  return out;
}

const char *bios_check_code(BiosCheckState state) {
  switch (state) {
    case BiosCheckState::ok: return "ok";
    case BiosCheckState::missing: return "bios_missing";
    case BiosCheckState::unreadable: return "bios_unreadable";
    case BiosCheckState::too_large: return "bios_too_large";
    case BiosCheckState::changed: return "bios_changed";
  }
  return "bios_missing";
}

std::string bios_check_message(BiosCheckState state) {
  switch (state) {
    case BiosCheckState::ok: return "The BIOS was checked just now.";
    case BiosCheckState::missing: return "The BIOS file is not at its remembered location (it was moved or removed).";
    case BiosCheckState::unreadable: return "The BIOS file could not be read.";
    case BiosCheckState::too_large: return "That file is too large to be a Sega CD BIOS image (128 KiB at most).";
    case BiosCheckState::changed: return "The file at the remembered location is not the BIOS that was verified (its SHA-256 differs).";
  }
  return {};
}

std::vector<BiosProfile> load_bios_profiles(const fs::path &file) {
  std::vector<BiosProfile> out;
  std::ifstream in(file, std::ios::binary);
  if (!in) return out;
  in.seekg(0, std::ios::end);
  const std::streamoff size = in.tellg();
  if (size < 0 || size > (1 << 20)) return out;   // a profile list is a few hundred bytes; an oversized file is treated as empty
  in.seekg(0, std::ios::beg);
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  const auto root = json::parse(text);
  if (!root || !root->is_object() || root->num("schema", 0) != 1) return out;   // damaged or from a newer release: ignored, never fatal
  const json::Value *list = root->get("profiles");
  if (list == nullptr || !list->is_array()) return out;
  for (const auto &p : list->items) {
    if (!p.is_object() || out.size() >= max_bios_profiles) continue;
    BiosProfile b;
    b.sha256 = p.str("sha256");
    b.size = static_cast<std::uint64_t>(std::max(0LL, p.num("size", 0)));
    b.region = p.str("region");
    b.path = p.str("path");
    b.verified_at = p.num("verified_at", 0);
    if (!hex_digest(b.sha256) || b.path.empty() || b.path.size() > 4096U || b.size == 0 || b.size > max_bios_bytes) continue;
    if (b.region != "USA" && b.region != "Japan" && b.region != "Europe") b.region.clear();
    if (std::any_of(out.begin(), out.end(), [&](const BiosProfile &o) { return o.sha256 == b.sha256; })) continue;
    out.push_back(std::move(b));
  }
  return out;
}

bool save_bios_profiles(const std::vector<BiosProfile> &profiles, const fs::path &file) {
  json::Value root = json::Value::make_object();
  root.set("schema", json::Value::make_int(1));
  json::Value list = json::Value::make_array();
  for (std::size_t i = 0; i < profiles.size() && i < max_bios_profiles; ++i) {
    json::Value o = json::Value::make_object();
    o.set("sha256", json::Value::make_string(profiles[i].sha256));
    o.set("size", json::Value::make_int(static_cast<long long>(profiles[i].size)));
    if (!profiles[i].region.empty()) o.set("region", json::Value::make_string(profiles[i].region));
    o.set("path", json::Value::make_string(profiles[i].path));
    o.set("verified_at", json::Value::make_int(profiles[i].verified_at));
    list.push(std::move(o));
  }
  root.set("profiles", std::move(list));
  const std::string text = json::dump(root);
  const std::vector<std::uint8_t> bytes(text.begin(), text.end());
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  return write_file_atomic(file, bytes);
}

void remember_bios_profile(std::vector<BiosProfile> &profiles, BiosProfile profile) {
  profiles.erase(std::remove_if(profiles.begin(), profiles.end(), [&](const BiosProfile &o) { return o.sha256 == profile.sha256; }), profiles.end());
  profiles.insert(profiles.begin(), std::move(profile));
  if (profiles.size() > max_bios_profiles) profiles.resize(max_bios_profiles);
}

} // namespace launcher::scd
