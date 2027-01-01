// `segarecomp mod init|check|pack|build|inspect|install|variant|convert-audio|api|session`: the CLI seam of the modding platform (ADR 0280/0281/0283/0286). One JSON object on stdout; the launcher links the same libs/media
// implementation. `check` and `build` never execute a payload; `build` runs the HOST's C compiler (flags owned by the host, kNativeCompileFlags) over the package's own C11 units only, and the pinned
// trusted Luau compiler over its Luau sources (SEG-137-T003; the bytecode is never packaged and never run by `build`).
#include "luau_build.hpp"
#include "mod_disc_command.hpp"
#include "mod_run.hpp"
#include "mod_set_build.hpp"
#include "output_guard.hpp"
#include "process_run.hpp"
#include "segarecomp/luau_api.hpp"
#include "segarecomp/luau_host.hpp"
#include "segarecomp/machine/master_system/z80_guest_admission.hpp"
#include "segarecomp/mod.hpp"
#include "segarecomp/mod_disc.hpp"
#include "segarecomp/mod_set.hpp"
#include "segarecomp/patch.hpp"
#include "segarecomp/saturn_disc.hpp"
#include "segarecomp/sha256.hpp"

#include <map>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstdlib>
#include <random>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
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

// SEG-147-T002 (ADR 0324): Master System guest code enters an image only through the Z80 owner's static admission.
constexpr mod::GuestAdmitter kAdmit = &segarecomp::machine::master_system::admit_z80_guest;

int refuse(const mod::Rejection &r) {
  std::cout << "{\"ok\":false,\"class\":\"" << esc(r.code) << "\",\"error\":\"" << esc(r.message) << "\"}\n";
  return 1;
}

std::string json_list(const std::vector<std::string> &v) {
  std::string o = "[";
  for (std::size_t i = 0; i < v.size(); ++i) o += (i ? ",\"" : "\"") + esc(v[i]) + "\"";
  return o + "]";
}

// The trusted compile step for a package with Luau is shared with `segarecomp build` (luau_build.cpp).
using segarecomp_cli::LuauBuild;
using segarecomp_cli::build_luau;
using segarecomp_cli::lies_inside;
using segarecomp_cli::prepare_mod_set;
using segarecomp_cli::run_process;
using segarecomp_cli::self_executable;
using segarecomp_cli::SetBuild;
bool write_atomic(const fs::path &out, std::span<const std::uint8_t> bytes);
std::string slurp(const fs::path &p);

std::string capability_report(const mod::Adapter &a) {
  std::string o = "{";
  bool first = true;
  for (const mod::CapabilityInfo &c : mod::capability_catalogue()) {
    o += std::string(first ? "\"" : ",\"") + std::string(c.name) + "\":\"" + mod::support_name(mod::capability_support(a, c)) + "\"";
    first = false;
  }
  return o + "}";
}

std::string adapter_json(const mod::Adapter &a) {
  return "{\"platform\":\"" + std::string(a.platform) + "\",\"source_identity_kind\":\"" + std::string(a.source_kind) + "\",\"sdk_header\":\"" + std::string(a.sdk_header) + "\",\"capabilities\":" + capability_report(a) + "}";
}

std::string package_json(const mod::Manifest &m, const std::string &identity, const std::string &content) {
  std::size_t native = 0, luau = 0, assets = 0, other = 0;
  for (const mod::Payload &p : m.payloads) (p.kind == "native-c11" ? native : p.kind == "luau-source" ? luau : p.kind == "asset" ? assets : other)++;
  std::size_t edits = 0;
  for (const mod::Payload &p : m.payloads) if (p.kind == "rom-edit-set") edits += p.edits;
  std::string symbols = "[";   // provenance is part of the package and always shown (ADR 0290)
  for (std::size_t i = 0; i < m.symbols.size(); ++i) {
    const mod::Symbol &y = m.symbols[i];
    char addr[16];
    std::snprintf(addr, sizeof addr, "0x%08x", static_cast<unsigned>(y.address));
    symbols += std::string(i ? "," : "") + "{\"name\":\"" + esc(y.name) + "\",\"revision\":\"" + esc(y.revision) + "\",\"address\":\"" + addr + "\",\"provenance\":\"" + y.provenance + "\"}";
  }
  symbols += "]";
  std::string hooks;   // ADR 0298: shown only when the package declares hooks, so every other inspect output is unchanged
  if (!m.hooks.empty()) {
    hooks = ",\"hooks\":[";
    for (std::size_t i = 0; i < m.hooks.size(); ++i) {
      const mod::Hook &h = m.hooks[i];
      hooks += std::string(i ? "," : "") + "{\"id\":\"" + esc(h.id) + "\",\"symbol\":\"" + esc(h.symbol) + "\",\"revision\":\"" + esc(h.revision) + "\",\"cpu\":\"" + esc(h.cpu) + "\",\"mode\":\"" + h.mode +
               "\",\"reads\":" + json_list(h.reads) + ",\"writes\":" + json_list(h.writes) + ",\"cost\":" + std::to_string(h.cost) + "}";
    }
    hooks += "]";
  }
  std::string geometry;   // ADR 0302: shown only when a range is declared, so every other inspect output is unchanged; `declaration` is the compact text the viewer host reads (SEGARECOMP_PATCH_GEOMETRY)
  if (!m.aspect_max.empty()) {
    geometry = ",\"geometry\":{\"aspect_min\":\"" + esc(m.aspect_min.empty() ? std::string("4:3") : m.aspect_min) + "\",\"aspect_max\":\"" + esc(m.aspect_max) + "\",\"scenes\":[";
    for (std::size_t i = 0; i < m.geometry_scenes.size(); ++i) geometry += std::string(i ? "," : "") + "{\"id\":\"" + esc(m.geometry_scenes[i].id) + "\",\"components\":" + json_list(m.geometry_scenes[i].components) + "}";
    geometry += "],\"declaration\":\"" + esc(mod::geometry_declaration_text(m)) + "\"}";
  }
  std::string rom_read;   // ADR 0321: shown only when m68k.rom read ranges are declared (offsets are bytes of the revision's effective image), so every other inspect output is unchanged
  {
    std::string list;
    std::map<std::string, std::uint64_t> totals;
    for (const mod::MemoryRange &r : m.memory) {
      if (r.space != "m68k.rom" && r.space != "z80.rom") continue;   // ADR 0357: the Master System space, same shape
      list += std::string(list.empty() ? "" : ",") + "{\"revision\":\"" + esc(r.revision) + "\",\"offset\":" + std::to_string(r.offset) + ",\"length\":" + std::to_string(r.length) + "}";
      totals[r.revision] += r.length;
    }
    if (!list.empty()) {
      std::string t;
      for (const auto &e : totals) t += std::string(t.empty() ? "" : ",") + "{\"revision\":\"" + esc(e.first) + "\",\"bytes\":" + std::to_string(e.second) + "}";
      rom_read = ",\"rom_read\":{\"ranges\":[" + list + "],\"totals\":[" + t + "],\"limit_bytes\":32768}";
    }
  }
  std::string relations;   // ADR 0326: shown only when declared, so every other inspect output is unchanged
  for (const bool required : {true, false}) {
    const std::vector<mod::ModRelation> &list = required ? m.dependencies : m.incompatibilities;
    if (list.empty()) continue;
    relations += required ? ",\"dependencies\":[" : ",\"incompatibilities\":[";
    for (std::size_t i = 0; i < list.size(); ++i) relations += std::string(i ? "," : "") + "{\"id\":\"" + esc(list[i].id) + "\",\"version\":\"" + esc(list[i].version) + "\"}";
    relations += "]";
  }
  std::string revs = "[";
  for (std::size_t i = 0; i < m.revisions.size(); ++i) revs += std::string(i ? "," : "") + "{\"label\":\"" + esc(m.revisions[i].label) + "\",\"sha256\":\"" + m.revisions[i].sha256 + "\"}";
  revs += "]";
  return "\"id\":\"" + esc(m.id) + "\",\"version\":\"" + esc(m.version) + "\",\"name\":\"" + esc(m.name) + "\",\"platform\":\"" + m.platform + "\",\"source_identity_kind\":\"" + m.source_kind +
         "\",\"revisions\":" + revs + ",\"trust_class\":\"" + mod::trust_class(m) + "\",\"capabilities\":" + json_list(m.capabilities) + ",\"capabilities_optional\":" + json_list(m.capabilities_optional) +
         ",\"abi_native\":" + std::to_string(m.abi_native) + ",\"payloads\":{\"native\":" + std::to_string(native) + ",\"luau\":" + std::to_string(luau) + ",\"assets\":" + std::to_string(assets) +
         ",\"other\":" + std::to_string(other) + "},\"rom_edits\":" + std::to_string(edits) + ",\"symbols\":" + symbols + hooks + geometry + rom_read + relations + ",\"package_identity\":\"" + identity + "\",\"content_digest\":\"" + content + "\"";
}

bool read_all(const fs::path &path, std::size_t limit, std::vector<std::uint8_t> &out) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) return false;
  const auto size = fs::file_size(path, ec);
  if (ec || size > limit) return false;
  out.resize(static_cast<std::size_t>(size));
  std::ifstream in(path, std::ios::binary);
  return static_cast<bool>(in.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(out.size())));
}

bool write_atomic(const fs::path &out, std::span<const std::uint8_t> bytes) {
  fs::path tmp = out;
  tmp += ".partial";
  std::error_code ec;
  fs::remove(tmp, ec);
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    f.flush();
    if (!f) { f.close(); fs::remove(tmp, ec); return false; }
  }
  fs::rename(tmp, out, ec);
  if (ec) { fs::remove(tmp, ec); return false; }
  return true;
}

// Compiles every .c unit of a native package in path order with host-owned flags against the ABI 2 SDK headers. Compile-only: nothing is linked or run here.
int compile_natives(const mod::Package &pkg, const std::string &cc, const fs::path &sdk_root, std::string &class_out, std::string &detail) {
  const mod::Manifest &m = pkg.manifest;
  const mod::Adapter &adapter = *mod::find_adapter(m.platform);
  std::random_device entropy;   // a private scratch folder; its name never reaches an output
  char suffix[17];
  std::snprintf(suffix, sizeof suffix, "%08x%08x", entropy(), entropy());
  const std::string stem = "segarecomp-mod-" + std::string(suffix);
  const fs::path work = fs::temp_directory_path() / stem;
  std::error_code ec;
  fs::remove_all(work, ec);
  for (const auto &[path, bytes] : pkg.files) {
    const mod::Payload *p = nullptr;
    for (const mod::Payload &q : m.payloads) if (q.path == path) p = &q;
    if (p == nullptr || p->kind != "native-c11") continue;
    const fs::path at = work / "src" / path;
    fs::create_directories(at.parent_path(), ec);
    std::ofstream f(at, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!f) { class_out = "E_COMPILE_FAILED"; detail = "the sources could not be staged"; fs::remove_all(work, ec); return 1; }
  }
  int rc = 0;
  std::vector<std::string> objects;
  std::vector<std::string> base = {cc};
  for (const std::string_view flag : mod::kNativeCompileFlags) base.emplace_back(flag);
  base.push_back("-DSEGA_MOD_TARGET_PLATFORM=" + std::to_string(adapter.platform_id));
  base.push_back("-DSEGA_MOD_TARGET_ABI_MAJOR=" + std::to_string(m.abi_native) + "U");
  base.push_back("-DSEGA_MOD_TARGET_ABI_MINOR=" + std::to_string(m.abi_minor) + "U");   // ADR 0320 decision 10: the manifest's declared minimum minor selects which members of the header the source sees
  for (const fs::path &inc : {sdk_root / "sdk", sdk_root / std::string(m.platform) / "sdk", work / "src"}) { base.push_back("-I"); base.push_back(inc.string()); }
  if (m.platform == "sega-cd") { base.push_back("-I"); base.push_back((sdk_root / "genesis" / "sdk").string()); }   // SEG-148-T015: the Sega CD header includes the shared Genesis VDP types (segarecomp_mod_genesis_vdp.h)
  const fs::path log = work / "compile.log";
  const auto fail_with = [&](const std::string &where, bool link) {
    std::ifstream in(log);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto has = [&](const char *needle) { return text.find(needle) != std::string::npos; };
    // ADR 0320 decision 10 (as amended by F32): a struct member cannot carry a custom #error, so the minor-1 members are absent from the header for a source that declares no minor, the compiler says "no member named
    // frame/vdp", and the host (not a macro trick in the header) classifies exactly that failure as the stable class below.
    const unsigned audio_minor = std::string_view(m.platform) == "genesis" ? 4U : 6U;
    const auto minor_member_missing = [&]() {
      std::size_t at = 0;
      while (at < text.size()) {
        const std::size_t end = text.find('\n', at) == std::string::npos ? text.size() : text.find('\n', at);
        const std::string_view line(text.data() + at, end - at);
        if (line.find("no member named") != std::string_view::npos && m.abi_minor < audio_minor && line.find("audio") != std::string_view::npos) return true;   // SEG-145-T008 (Genesis, minor 4), SEG-145-T013 (the other tables, minor 6)
        if (line.find("no member named") != std::string_view::npos && m.abi_minor < 7U && std::string_view(m.platform) == "master-system" && (line.find("widescreen") != std::string_view::npos || line.find("'frame'") != std::string_view::npos)) return true;   // SEG-147-T013: the Master System minor-7 members
        if (line.find("no member named") != std::string_view::npos && m.abi_minor < 7U && (line.find("asset") != std::string_view::npos || line.find("rumble") != std::string_view::npos || line.find("view_bound") != std::string_view::npos || line.find("suppress_sprites") != std::string_view::npos || line.find("scenery_column_scroll") != std::string_view::npos)) return true;   // SEG-153-T085 / SEG-148-T015: minor-7 members
        if (line.find("no member named") != std::string_view::npos && m.abi_minor < 9U && line.find("canvas") != std::string_view::npos) return true;   // ADR 0419: a minor-9 member
        if (line.find("no member named") != std::string_view::npos && m.abi_minor < 10U && line.find("players") != std::string_view::npos) return true;   // ADR 0427: a minor-10 member
        if (line.find("no member named") != std::string_view::npos && m.abi_minor < 3U && line.find("scenery_row_origin") != std::string_view::npos) return true;   // SEG-152-T017: a minor-3 member
        if (line.find("no member named") != std::string_view::npos && m.abi_minor < 2U && line.find("scenery_generic_rows") != std::string_view::npos) return true;   // SEG-152-T007: a minor-2 member
        if (m.abi_minor == 0U && line.find("no member named") != std::string_view::npos && (line.find("frame") != std::string_view::npos || line.find("vdp") != std::string_view::npos || line.find("overlay_bitmap") != std::string_view::npos || line.find("overlay_layer_bitmap") != std::string_view::npos || line.find("overlay_layer_clip") != std::string_view::npos || line.find("overlay_fallback") != std::string_view::npos || line.find("decline") != std::string_view::npos)) return true;
        at = end + 1;
      }
      return false;
    };
    // The entry is missing only when the linker reports THAT symbol as undefined (GNU ld, Apple ld, lld spellings); any other link error is E_LINK_FAILED.
    if (link) class_out = has("undefined reference to `segarecomp_mod_provider'") || has("\"_segarecomp_mod_provider\"") || has("undefined symbol: segarecomp_mod_provider") || has("undefined symbol: _segarecomp_mod_provider") || has("unresolved external symbol segarecomp_mod_provider") || has("unresolved external symbol _segarecomp_mod_provider") ? "E_ABI_ENTRY_MISSING" : "E_LINK_FAILED";
    else class_out = text.find("E_ABI_PLATFORM") != std::string::npos ? "E_ABI_PLATFORM" : text.find("E_ABI_HEADER_MISMATCH") != std::string::npos ? "E_ABI_HEADER_MISMATCH" : text.find("E_ABI_MINOR_TOO_NEW") != std::string::npos ? "E_ABI_MINOR_TOO_NEW" : minor_member_missing() ? "E_ABI_MINOR_UNDECLARED" : "E_COMPILE_FAILED";
    detail = where + ": " + (std::string_view(class_out) == "E_ABI_MINOR_UNDECLARED" ? "the source uses a member of a newer ABI minor of its platform table (Master System and Sega CD: minor 6, audio; Genesis: minor 1: SegaGenesisFeatures::frame/::vdp or SegaGenesisRenderApi::overlay_bitmap/overlay_layer_bitmap/overlay_layer_clip/overlay_fallback/decline; minor 2: SegaGenesisRenderApi::scenery_generic_rows; minor 3: SegaGenesisRenderApi::scenery_row_origin; minor 4: SegaGenesisFeatures::audio; minor 7: SegaGenesisFeatures::asset/::rumble, SegaGenesisRenderApi::view_bound/::suppress_sprites; Master System minor 7: SegaMasterSystemFeatures::widescreen/::frame) than the manifest abi.minor declares; declare \"minor = 1\" (2 for scenery_generic_rows, 3 for scenery_row_origin, 4 for Genesis audio, 6 for Master System or Sega CD audio, 7 for Genesis assets/rumble or Master System widescreen) under [abi]. " : "") + text.substr(0, 1500);
  };
  for (const auto &[path, bytes] : pkg.files) {   // std::map order: deterministic compile order
    (void)bytes;
    if (path.size() < 3 || path.compare(path.size() - 2, 2, ".c") != 0) continue;
    const mod::Payload *p = nullptr;
    for (const mod::Payload &q : m.payloads) if (q.path == path) p = &q;
    if (p == nullptr || p->kind != "native-c11") continue;
    std::vector<std::string> argv = base;
    argv.push_back((work / "src" / path).string());
    argv.push_back("-o");
    argv.push_back((work / ("unit" + std::to_string(objects.size()) + ".o")).string());
    objects.push_back(argv.back());
    rc = segarecomp_cli::run_process(argv, log, {}, 120);
    if (rc != 0) { fail_with(path, false); break; }
  }
  if (rc == 0) {   // disposable link validation: every unit together plus a driver that REQUIRES the ABI 2 entry symbol. The probe is linked, never run.
    { std::ofstream d(work / "driver.c"); d << "extern const void *segarecomp_mod_provider(void **);\nint main(void) { void *state = 0; return segarecomp_mod_provider(&state) != 0 ? 0 : 1; }\n"; }
    std::vector<std::string> argv = base;
    argv.push_back((work / "driver.c").string());
    argv.erase(std::remove(argv.begin(), argv.end(), std::string("-c")), argv.end());
    argv.insert(argv.end(), objects.begin(), objects.end());
    argv.push_back("-o");
    argv.push_back((work / "probe").string());
    rc = segarecomp_cli::run_process(argv, log, {}, 120);
    if (rc != 0) fail_with("link", true);
  }
  fs::remove_all(work, ec);
  return rc;
}

const char *const kProviderTemplate =
    "/* Minimal ABI 2 provider (template): lifecycle only; it reads and writes no guest state. */\n"
    "#include <segarecomp_mod_genesis.h>\n\n"
    "static int calls;\n\n"
    "static int provider_init(void *state, const SegaModHost *host) {\n  (void)state;\n  return host->platform == SEGA_MOD_PLATFORM && host->platform_features != NULL ? 0 : 1;\n}\n\n"
    "static void provider_phase(void *state, const SegaModHost *host) {\n  (void)state;\n  (void)host;\n  ++calls;\n}\n\n"
    "static const SegaModProvider provider = {\n    sizeof(SegaModProvider), SEGA_MOD_ABI_MAJOR, 0U, SEGA_MOD_PLATFORM, \"template-provider\", 1U, provider_init, provider_phase, NULL, NULL, NULL,\n"
    "    {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL}};\n\n"
    "const SegaModProvider *segarecomp_mod_provider(void **state_out) {\n  if (state_out != NULL) *state_out = &calls;\n  return &provider;\n}\n";

bool hex64(const std::string &v) { return v.size() == 64 && v.find_first_not_of("0123456789abcdef") == std::string::npos; }

std::string slurp(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool write_text(const fs::path &p, const std::string &text) {
  return write_atomic(p, {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
}

// `mod install`: verify the package against the exact original image, copy the verified bytes into the library, and record the user's approval of that exact identity (native packages only).
// The install sheet statement of the package's trust class (Luau policy section 6): shown by `install`, recorded nowhere else.
std::string consent_text(const mod::Manifest &m) {
  const std::string klass = mod::trust_class(m);
  if (klass == "data") return "modifies the game image; no code runs";
  std::string caps;
  for (const std::string &c : m.capabilities) caps += (caps.empty() ? "" : ", ") + c;
  for (const std::string &c : m.capabilities_optional) caps += (caps.empty() ? "" : ", ") + c + " (optional)";
  if (klass == "luau")
    return "includes scripts that run while you play; they can change gameplay and draw overlays within the capabilities listed (" + (caps.empty() ? std::string("none") : caps) +
           "); they are given no file, network, process or environment functions, but the script engine is restricted, not a security boundary: install only mods you trust";
  return "includes native code that can do anything on your computer; install only from a source you trust";
}

// ADR 0328: the cartridge commands (one ROM image in, one image out) refuse a disc package by name instead of failing on a missing revision.
mod::Rejection cartridge_only() { return {"E_SOURCE_PLATFORM", "this command works on one cartridge image; a sega-cd package uses `mod apply --cue`, `mod verify-disc`, `mod disc-build` or `mod disc-diff-run`"}; }

int install(const fs::path &package_path, const fs::path &rom, const fs::path &cue, const fs::path &library, const std::string &approve) {
  const mod::Package p = mod::read_package_file(package_path);
  if (!p.ok) return refuse(p.rejection);
  const bool saturn = p.manifest.platform == "saturn", disc_package = p.manifest.platform == "sega-cd" || saturn;
  if (disc_package && cue.empty()) return refuse(saturn ? mod::Rejection{"E_SOURCE_PLATFORM", "a saturn package is installed with --disc <disc.chd|disc.cue|disc.iso>"} : cartridge_only());
  if (!disc_package && rom.empty()) return refuse({"E_SOURCE_PLATFORM", "--cue belongs to a sega-cd package; a cartridge package is installed with --rom"});
  std::vector<std::uint8_t> image, raw;
  std::string effective;
  if (saturn) {   // ADR 0403: the disc by its data track, whatever holds it; nothing of it is changed
    const SaturnDisc disc = identify_saturn_disc(cue);
    if (!disc.error.empty()) return refuse({"E_DISC_IDENTITY", "the disc cannot be identified: " + disc.error});
    if (disc.sha256 != p.manifest.disc_identity) return refuse({"E_DISC_IDENTITY", "the mod is for another disc"});
    if (const auto r = mod::check_standalone(p.manifest)) return refuse(*r);
    if (const auto r = luau::saturn_scheduled_support(p)) return refuse(*r);
    effective = disc.sha256;
  } else if (disc_package) {   // ADR 0329: every assertion about the ORIGINAL disc; eligibility of code patches is proven later by `mod disc-build`, which builds it
    const mod::DiscOpened disc = mod::open_disc(cue);
    if (!disc.disc) return refuse(disc.rejection);
    if (const auto r = mod::check_standalone(p.manifest)) return refuse(*r);
    if (std::any_of(p.manifest.payloads.begin(), p.manifest.payloads.end(), [](const mod::Payload &q) { return q.kind == "native-c11" || q.kind == "luau-source"; }))
      if (const auto r = luau::scd_scheduled_support(p)) return refuse(*r);
    const mod::DiscPlan plan = mod::plan_disc_patch(p.manifest, p.files, *disc.disc);
    if (!plan.ok) return refuse(plan.rejection);
    effective = disc.disc->identity();
  } else {
    if (!read_all(rom, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "the original image cannot be read"});
    const mod::EffectiveImage e = mod::effective_image(p, image, kAdmit);
    if (!e.ok) return refuse(e.rejection);
    effective = e.effective_sha256;
  }
  if (!approve.empty() && approve != p.identity) return refuse({"E_APPROVAL_MISMATCH", "the approval names another package identity"});
  if (!read_all(package_path, disc_package ? mod::kMaxDiscArchiveBytes : mod::kMaxArchiveBytes, raw)) return refuse({"E_ARCHIVE_ENTRY", "the package cannot be read"});
  const fs::path dir = library / "mods";
  std::error_code ec;
  fs::create_directories(dir, ec);
  const fs::path dest = dir / (p.identity + ".segapatch");
  const bool added = !fs::exists(dest, ec);
  if (added && !write_atomic(dest, raw)) return refuse({"E_ARCHIVE_ENTRY", "the package cannot be installed"});
  if (!approve.empty() && !write_text(dir / (p.identity + ".approved"), p.identity + "\n")) return refuse({"E_ARCHIVE_ENTRY", "the approval cannot be recorded"});
  const bool approved = fs::exists(dir / (p.identity + ".approved"), ec);
  std::cout << "{\"ok\":true,\"installed\":true,\"added\":" << (added ? "true" : "false") << ",\"package_identity\":\"" << p.identity << "\",\"trust_class\":\"" << mod::trust_class(p.manifest)
            << "\",\"approved\":" << (approved ? "true" : "false") << ",\"approval_kind\":\"" << (mod::trust_class(p.manifest) == "data" ? "none" : mod::trust_class(p.manifest) == "luau" ? "consent" : "native")
            << "\",\"install_sheet\":\"" << esc(consent_text(p.manifest)) << "\",\"" << (disc_package ? "original_disc_identity" : "effective_image") << "\":\"" << effective << "\"}\n";
  return 0;
}

// Is the directory entry `path`, or what it resolves to, inside the directory `project`? Directories are compared as filesystem objects (links, `..` and case-insensitive volumes included), never as
// strings. A path that cannot be resolved counts as inside.
bool linked_into(const fs::path &path, const fs::path &project) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) return false;
  const std::uintmax_t names = fs::hard_link_count(path, ec);
  if (!ec && names < 2) return false;
  for (fs::recursive_directory_iterator it(project, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code same;
    if (fs::equivalent(path, it->path(), same) && !same) return true;
  }
  return static_cast<bool>(ec);
}

// Fail-closed guard shared by every command that writes an output next to its inputs: the output must not be the same file as any input (same path, equivalent path, symlink or hard link), and when an
// input is a PROJECT FOLDER neither the output nor its staging file may be inside it or name one of its files (the manifest and every source are inputs: author the output elsewhere).
// Checked before anything is written; an unrelated existing output is still replaced as before.
std::optional<mod::Rejection> output_clobbers_input(const fs::path &out, const std::vector<fs::path> &inputs) {
  fs::path staging = out;
  staging += ".partial";   // write_atomic() deletes and recreates this path first, so it is protected like the output itself
  for (const fs::path &in : inputs) {
    std::error_code e1, e2, e3, e4;
    if (!fs::exists(in, e1)) continue;
    if ((fs::exists(out, e2) && fs::equivalent(out, in, e2) && !e2) || (fs::exists(staging, e3) && fs::equivalent(staging, in, e3) && !e3))
      return mod::Rejection{"E_OUTPUT_IS_INPUT", "--out (or its .partial staging file) is the same file as an input; refusing to overwrite it"};
    if (fs::is_directory(in, e4) && (lies_inside(out, in) || lies_inside(staging, in) || linked_into(out, in) || linked_into(staging, in)))
      return mod::Rejection{"E_OUTPUT_IS_INPUT", "--out (or its .partial staging file) is inside a project folder that is an input, or is one of its files; write the output outside the project"};
  }
  return std::nullopt;
}

// Loads a project directory (through the full check pipeline) or a package file.
std::optional<mod::Rejection> load_package(const fs::path &target, mod::Package &p) {
  std::error_code ec;
  if (fs::is_directory(target, ec)) {
    const mod::Checked c = mod::check_project(target);
    if (!c.ok) return c.rejection;
    p = c.reread;
  } else {
    p = mod::read_package_file(target);
    if (!p.ok) return p.rejection;
  }
  if (p.manifest.platform == "sega-cd" || p.manifest.platform == "saturn") return cartridge_only();
  return mod::check_guest_admission(p.manifest, p.files, kAdmit);
}

std::string warnings_json(const std::vector<std::string> &w) {
  std::string out = "[";
  for (std::size_t i = 0; i < w.size(); ++i) out += (i ? ",\"" : "\"") + w[i] + "\"";
  return out + "]";
}

// `mod apply`: the verified target image of a project or package (typed ROM edits, injected guest code, header repair; ADR 0290/0292/0293) built from the exact original image of ONE declared
// revision (selected by the image's digest). Every assertion is made first; a mismatch, collision, forbidden instruction or unsupported header refuses and writes nothing.
int apply_edits(const fs::path &target, const fs::path &rom, const fs::path &out) {
  if (const auto g = output_clobbers_input(out, {rom, target})) return refuse(*g);
  mod::Package p;
  if (const auto r = load_package(target, p)) return refuse(*r);
  std::vector<std::uint8_t> image;
  if (!read_all(rom, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "the original image cannot be read"});
  const std::string original = sha256_hex(image);
  if (std::none_of(p.manifest.revisions.begin(), p.manifest.revisions.end(), [&](const mod::Revision &r) { return r.sha256 == original; })) return refuse({"E_IMAGE_MISMATCH", "the original image is not one of the declared target revisions"});
  if (!mod::has_target_edits(p.manifest)) return refuse({"E_FIELD_MISSING", "the package has no rom-edit-set or guest-asm payload"});
  const mod::TargetImage t = mod::build_target_image(p.manifest, p.files, image, kAdmit);
  if (!t.ok) return refuse(t.rejection);
  if (!write_atomic(out, t.image)) return refuse({"E_ARCHIVE_ENTRY", "the edited image cannot be written"});
  std::cout << "{\"ok\":true,\"revision\":\"" << esc(t.revision) << "\",\"edits_applied\":" << t.edits_applied << ",\"blocks_injected\":" << t.blocks_injected << ",\"injected_bytes\":" << t.injected_bytes
            << ",\"header_repaired\":" << (t.header_repaired ? "true" : "false") << ",\"warnings\":" << warnings_json(t.warnings) << ",\"original_sha256\":\"" << original << "\",\"effective_sha256\":\""
            << sha256_hex(t.image) << "\"}\n";
  return 0;
}

// `mod bps`: the deterministic BPS of original -> verified target (SEG-136-T006), proved by applying it back before it is written.
int build_bps_file(const fs::path &target, const fs::path &rom, const fs::path &out) {
  if (const auto g = output_clobbers_input(out, {rom, target})) return refuse(*g);
  mod::Package p;
  if (const auto r = load_package(target, p)) return refuse(*r);
  std::vector<std::uint8_t> image;
  if (!read_all(rom, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "the original image cannot be read"});
  if (!mod::has_target_edits(p.manifest)) return refuse({"E_FIELD_MISSING", "the package has no rom-edit-set or guest-asm payload"});
  const mod::TargetBps b = mod::build_target_bps(p.manifest, p.files, image, kAdmit);
  if (!b.ok) return refuse(b.rejection);
  if (!write_atomic(out, b.patch)) return refuse({"E_ARCHIVE_ENTRY", "the BPS cannot be written"});
  std::cout << "{\"ok\":true,\"revision\":\"" << esc(b.revision) << "\",\"source_sha256\":\"" << b.source_sha256 << "\",\"target_sha256\":\"" << b.target_sha256 << "\",\"bps_sha256\":\"" << b.patch_sha256
            << "\",\"bps_bytes\":" << b.patch.size() << ",\"warnings\":" << warnings_json(b.target.warnings) << "}\n";
  return 0;
}

// `mod verify-bps`: applies a BPS to an original image and confirms the result is exactly the verified target the mod builds; a corrupted BPS or a stale source/target digest is refused.
int verify_bps_file(const fs::path &target, const fs::path &rom, const fs::path &bps) {
  mod::Package p;
  if (const auto r = load_package(target, p)) return refuse(*r);
  std::vector<std::uint8_t> image, patch_bytes;
  if (!read_all(rom, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "the original image cannot be read"});
  if (!read_all(bps, patch::kMaxPatchBytes, patch_bytes)) return refuse({"E_IMAGE_MISMATCH", "the BPS cannot be read"});
  const mod::TargetImage t = mod::build_target_image(p.manifest, p.files, image, kAdmit);
  if (!t.ok) return refuse(t.rejection);
  const patch::BpsResult applied = patch::apply_bps(patch_bytes, image);
  if (!applied.ok) return refuse({"E_BPS_INVALID", applied.error});
  if (sha256_hex(applied.output) != sha256_hex(t.image)) return refuse({"E_BPS_STALE", "the BPS does not produce the verified target image of this mod"});
  std::cout << "{\"ok\":true,\"revision\":\"" << esc(t.revision) << "\",\"source_sha256\":\"" << sha256_hex(image) << "\",\"target_sha256\":\"" << sha256_hex(t.image) << "\"}\n";
  return 0;
}

// `mod import-hints`: tool output (Ghidra/discovery symbol lists) becomes `imported-hint` [[symbol]] blocks appended to mod.toml. Hints are never verified: they cannot be patch sites until the author
// promotes an entry to `verified` by editing it. An existing (name, revision) entry is never overwritten.
int import_hints(const fs::path &dir, const std::string &revision, const fs::path &list) {
  const mod::Project project = mod::load_project(dir);
  if (!project.ok) return refuse(project.rejection);
  const mod::Manifest &m = project.manifest;
  if (std::none_of(m.revisions.begin(), m.revisions.end(), [&](const mod::Revision &r) { return r.label == revision; })) return refuse({"E_SYMBOL_REVISION", "the revision is not declared by the project"});
  std::vector<std::uint8_t> raw;
  if (!read_all(list, 1U << 20U, raw)) return refuse({"E_SYMBOL_HINT", "the hint file cannot be read (or exceeds 1 MiB)"});
  const mod::SymbolHints h = mod::parse_symbol_hints(std::string_view(reinterpret_cast<const char *>(raw.data()), raw.size()), revision);
  if (!h.ok) return refuse(h.rejection);
  if (m.symbols.size() + h.symbols.size() > mod::kMaxSymbols) return refuse({"E_SYMBOL_HINT", "the project would exceed 255 symbols"});
  for (const mod::Symbol &y : h.symbols)
    if (std::any_of(m.symbols.begin(), m.symbols.end(), [&](const mod::Symbol &o) { return o.name == y.name && o.revision == y.revision; })) return refuse({"E_SYMBOL_DUPLICATE", "the project already has an entry for a hinted symbol"});
  std::string text = slurp(dir / "mod.toml");
  if (!text.empty() && text.back() != '\n') text += '\n';
  for (const mod::Symbol &y : h.symbols) {
    char addr[16];
    std::snprintf(addr, sizeof addr, "0x%08x", static_cast<unsigned>(y.address));
    text += "\n[[symbol]]\nname = \"" + y.name + "\"\nrevision = \"" + revision + "\"\naddress = \"" + addr + "\"\nprovenance = \"imported-hint\"\n";
  }
  if (!write_text(dir / "mod.toml", text)) return refuse({"E_ARCHIVE_ENTRY", "mod.toml cannot be written"});
  std::cout << "{\"ok\":true,\"imported\":" << h.symbols.size() << ",\"provenance\":\"imported-hint\",\"revision\":\"" << esc(revision) << "\"}\n";
  return 0;
}

// The installed package of an exact identity. The file is read ONCE; `bytes` are the verified archive, and every later use (compilation, cache comparison, publication) takes them (ADR 0326).
std::optional<mod::Rejection> load_installed(const fs::path &library, const std::string &identity, mod::Package &p, std::vector<std::uint8_t> &bytes) {
  const fs::path installed = library / "mods" / (identity + ".segapatch");
  std::error_code ec;
  if (!fs::is_regular_file(installed, ec)) return mod::Rejection{"E_NOT_INSTALLED", "no package with the identity " + identity + " is installed"};
  std::vector<std::uint8_t> raw;
  if (!read_all(installed, mod::kMaxArchiveBytes, raw)) return mod::Rejection{"E_ARCHIVE_ENTRY", "the installed package cannot be read"};
  mod::VerifiedPackage verified = mod::verify_package_bytes(std::move(raw), identity);
  if (!verified.ok) return verified.rejection;
  p = std::move(verified.package);
  bytes = std::move(verified.bytes);
  return std::nullopt;
}

// `mod variant`: key the single-mod variant by its full identity; reuse an identical build, otherwise (re)build and publish it atomically. Only <library>/cache/variants is ever written, so
// the original image, Vanilla builds, saves and earlier variants are untouched, and a failed build publishes nothing.
int variant(const fs::path &library, const std::string &identity, const fs::path &rom, const std::string &cc, const fs::path &sdk) {
  if (!hex64(identity)) return refuse({"E_FIELD_VALUE", "--identity must be a 64 digit package identity"});
  std::error_code ec;
  mod::Package p;
  std::vector<std::uint8_t> package_bytes;
  if (const auto r = load_installed(library, identity, p, package_bytes)) return refuse(*r);
  if (const auto r = mod::check_standalone(p.manifest)) return refuse(*r);   // ADR 0326: a mod used alone is a one-member set; a declared requirement is never silently ignored
  const bool native = mod::trust_class(p.manifest) == "native";
  if (native && slurp(library / "mods" / (identity + ".approved")) != identity + "\n") return refuse({"E_NOT_APPROVED", "a package with native code needs the approval of its exact identity"});
  std::vector<std::uint8_t> image;
  if (!read_all(rom, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "the original image cannot be read"});
  const mod::EffectiveImage e = mod::effective_image(p, image, kAdmit);
  if (!e.ok) return refuse(e.rejection);
  const LuauBuild lb = build_luau(p, package_bytes);   // the trusted compile step: its digest is part of the variant identity
  if (!lb.ok) return refuse(lb.rejection);
  const mod::VariantIdentity v = mod::variant_identity(p, e.original_sha256, e.effective_sha256, lb.compiled.empty() ? std::string_view{} : std::string_view(lb.compiled.digest()));
  const fs::path root = library / "cache" / "variants";
  const fs::path entry = root / v.key;
  const fs::path index = root / "index" / (p.manifest.id + "-" + e.original_sha256.substr(0, 16) + ".txt");
  std::string cache = "miss";
  std::vector<std::string> reasons;
  // A hit also needs the stored compiled Luau to verify against the digest recorded in the variant (a modified compiled output is a miss and is rebuilt, never loaded).
  bool luau_ok = true;
  if (!lb.compiled.empty()) {
    const std::string stored = slurp(entry / "luau.bin");
    luau_ok = luau::verify_compiled(p, {reinterpret_cast<const std::uint8_t *>(stored.data()), stored.size()}, lb.compiled.digest()).ok;
  }
  std::vector<std::uint8_t> stored_package;   // a hit also needs the cached archive to be the verified one, byte for byte (missing, unreadable, damaged or another package: a miss), as for a larger set
  if (luau_ok && mod::parse_components(slurp(entry / "variant.txt")) == v.components && read_all(entry / "package.segapatch", mod::kMaxArchiveBytes, stored_package) && stored_package == package_bytes) {
    cache = "hit";
  } else {
    const std::vector<mod::VariantComponent> previous = mod::parse_components(slurp(index));
    reasons = previous.empty() ? std::vector<std::string>{"no_previous_build"} : mod::changed_components(previous, v.components);
    if (native) {
      if (cc.empty() || sdk.empty()) return refuse({"E_COMPILE_FAILED", "a package with native-c11 sources needs --cc and --sdk-dir"});
      std::string klass, detail;
      if (compile_natives(p, cc, sdk, klass, detail) != 0) return refuse({klass, detail});
    }
    const fs::path partial = root / (".partial-" + v.key);
    fs::remove_all(partial, ec);
    fs::create_directories(partial, ec);
    if (!write_atomic(partial / "package.segapatch", package_bytes) || !write_text(partial / "variant.txt", mod::serialize_components(v.components)) ||
        (!lb.compiled.empty() && !write_atomic(partial / "luau.bin", lb.compiled.serialize()))) {
      fs::remove_all(partial, ec);
      return refuse({"E_ARCHIVE_ENTRY", "the variant cannot be published"});
    }
    fs::remove_all(entry, ec);
    fs::rename(partial, entry, ec);
    if (ec) { fs::remove_all(partial, ec); return refuse({"E_ARCHIVE_ENTRY", "the variant cannot be published"}); }
    fs::create_directories(index.parent_path(), ec);
    if (!write_text(index, mod::serialize_components(v.components))) return refuse({"E_ARCHIVE_ENTRY", "the variant index cannot be written"});
  }
  std::cout << "{\"ok\":true,\"cache\":\"" << cache << "\",\"reasons\":" << json_list(reasons) << ",\"variant_key\":\"" << v.key << "\",\"package_identity\":\"" << p.identity << "\",\"components\":{";
  for (std::size_t i = 0; i < v.components.size(); ++i) std::cout << (i ? ",\"" : "\"") << v.components[i].name << "\":\"" << v.components[i].value << "\"";
  std::cout << "}}\n";
  return 0;
}

constexpr const char *kEditTemplate =
    "# Typed ROM edits (docs/product/mod-projects.md). One edit per line:\n"
    "#   <revision|*> <type> <site> <expected> <value>\n"
    "# type: u8 u16 u32 (the platform's byte order) u16be u16le u32be u32le bytes\n"
    "# site: 0x<hex offset> or @symbol[+0xN] (a verified [[symbol]] of that revision)\n"
    "# Example (replace the revision label, offset and values with your own):\n"
    "#   rev-a u16 0x00000200 0x1234 0x5678\n";

// SEG-137-T005: the static check of a package's Luau sources against the API list; a refusal names the FIRST issue as the class and lists every issue.
int refuse_analysis(const std::vector<luau::AnalysisIssue> &issues) {
  std::string list = "[";
  for (std::size_t i = 0; i < issues.size(); ++i)
    list += std::string(i ? "," : "") + "{\"class\":\"" + esc(issues[i].cls) + "\",\"file\":\"" + esc(issues[i].where.file) + "\",\"line\":" + std::to_string(issues[i].where.line) + ",\"message\":\"" + esc(issues[i].where.message) + "\"}";
  std::cout << "{\"ok\":false,\"class\":\"" << esc(issues.front().cls) << "\",\"error\":\"" << esc(issues.front().where.text()) << "\",\"issues\":" << list << "]}\n";
  return 1;
}

// The starter project of `init --template luau`. The Genesis template is the committed SDK example (platforms/genesis/sdk/examples/luau-hud/scripts/main.luau; a test keeps them equal).
constexpr const char *kLuauHudScript =
    "-- Luau-only HUD example (restricted scripting: ADR 0295/0296). It runs while the game plays; it can only request overlay drawing and write log lines.\n"
    "-- The capabilities it uses are declared in mod.toml; `segarecomp mod check` rejects any other `sega.*` use.\n"
    "local PANEL = 0x000000C0     -- 0xRRGGBBAA\n"
    "local WHITE = 0xFFFFFFFF\n"
    "local GOLD = 0xFFD040FF\n"
    "\n"
    "function reset()\n"
    "  sega.log(\"hud example ready\")\n"
    "end\n"
    "\n"
    "function render(frame: number)\n"
    "  sega.overlay.rect(0, 0, 76, 24, PANEL)\n"
    "  sega.overlay.text(4, 3, \"LUAU HUD\", WHITE)\n"
    "  sega.overlay.text(4, 12, \"FRAME \" .. frame % 1000, GOLD)\n"
    "  sega.overlay.rect(0, 24, frame % 76 + 1, 3, GOLD)   -- a bar that grows with the frame counter\n"
    "end\n";
constexpr const char *kLuauLogScript =
    "-- Luau-only example (restricted scripting: ADR 0295). Declare a capability in mod.toml before using more than the log binding.\n"
    "function reset()\n"
    "  sega.log(\"ready\")\n"
    "end\n";
constexpr const char *kLuauRc = "{\n  \"languageMode\": \"strict\"\n}\n";
constexpr const char *kVsCodeSettings =
    "{\n  \"luau-lsp.types.definitionFiles\": [\"types/segarecomp.d.luau\"],\n  \"luau-lsp.platform.type\": \"standard\",\n  \"luau-lsp.sourcemap.enabled\": false\n}\n";

int run_api(bool declarations_only) {
  if (declarations_only) std::cout << luau::declarations();
  else std::cout << luau::api_json();
  return 0;
}

// SEG-137-T007: runs the deterministic fixture session of a Luau-only package (see luau_api.hpp). The scripts are compiled by the trusted compile child, never loaded from the package.
int run_session(const fs::path &target, const fs::path &rom, std::uint64_t frames, const fs::path &bmp) {
  mod::Package p;
  if (const auto r = load_package(target, p)) return refuse(*r);
  if (const auto r = mod::check_standalone(p.manifest)) return refuse(*r);   // ADR 0326: the session runs this mod alone
  std::vector<std::uint8_t> image;
  if (!read_all(rom, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "the image cannot be read"});
  const mod::EffectiveImage e = mod::effective_image(p, image, kAdmit);
  if (!e.ok) return refuse(e.rejection);
  if (mod::trust_class(p.manifest) != "luau") return refuse({"E_TRUST_CLASS", "a fixture session runs Luau-only packages"});
  const std::vector<luau::AnalysisIssue> issues = luau::analyze_mod(p);
  if (!issues.empty()) return refuse_analysis(issues);
  std::vector<std::uint8_t> raw;
  if (fs::is_directory(target)) {
    const mod::Checked c = mod::check_project(target);
    if (!c.ok) return refuse(c.rejection);
    raw = c.package;
  } else if (!read_all(target, mod::kMaxArchiveBytes, raw)) {
    return refuse({"E_ARCHIVE_ENTRY", "the package cannot be read"});
  }
  const LuauBuild lb = build_luau(p, raw);
  if (!lb.ok) return refuse(lb.rejection);
  const luau::SessionResult s = luau::run_fixture_session(p, lb.compiled, sha256_hex(image), frames);
  if (!s.ok) return refuse({"E_SESSION", s.refusal});
  if (!bmp.empty()) {   // the last frame as a 24-bit BMP, for looking at
    std::vector<std::uint8_t> f(54);
    const std::uint32_t row = static_cast<std::uint32_t>(luau::kFixtureWidth) * 3U, size = row * static_cast<std::uint32_t>(luau::kFixtureHeight);
    const auto put32 = [&f](std::size_t at, std::uint32_t v) { for (unsigned i = 0; i < 4; ++i) f[at + i] = static_cast<std::uint8_t>(v >> (8U * i)); };
    f[0] = 'B'; f[1] = 'M'; put32(2, 54 + size); put32(10, 54); put32(14, 40); put32(18, luau::kFixtureWidth); put32(22, luau::kFixtureHeight); f[26] = 1; f[28] = 24; put32(34, size);
    for (int y = luau::kFixtureHeight - 1; y >= 0; --y)
      for (int x = 0; x < luau::kFixtureWidth; ++x) {
        const std::uint8_t *px = &s.last_frame[(static_cast<std::size_t>(y) * luau::kFixtureWidth + static_cast<std::size_t>(x)) * 3U];
        f.push_back(px[2]); f.push_back(px[1]); f.push_back(px[0]);
      }
    if (!write_atomic(bmp, f)) return refuse({"E_ARCHIVE_ENTRY", "the frame cannot be written"});
  }
  std::string log = "[";
  for (std::size_t i = 0; i < s.log.size(); ++i) log += (i ? ",\"" : "\"") + esc(s.log[i]) + "\"";
  log += "]";
  std::string notes = "[";
  for (std::size_t i = 0; i < s.notes.size(); ++i) notes += std::string(i ? "," : "") + "{\"cause\":\"" + esc(s.notes[i].cause) + "\",\"message\":\"" + esc(s.notes[i].message) + "\"}";
  notes += "]";
  std::cout << "{\"ok\":true,\"tool\":\"diagnostic synthetic fixture session (not the Genesis machine)\",\"synthetic_picture\":true,\"trust_class\":\"luau\",\"package_identity\":\"" << p.identity << "\",\"image_sha256\":\"" << sha256_hex(image) << "\",\"frames\":" << s.frames << ",\"overlay_frames\":" << s.overlay_frames
            << ",\"first_frame_sha256\":\"" << s.frame_sha256.front() << "\",\"last_frame_sha256\":\"" << s.frame_sha256.back() << "\",\"session_sha256\":\"" << s.session_sha256
            << "\",\"faulted\":" << (s.fault != luau::Fault::none ? "true" : "false") << ",\"fault\":\"" << luau::fault_name(s.fault) << "\",\"diagnostic\":\"" << esc(s.diagnostic) << "\",\"nondeterministic\":"
            << (s.nondeterministic ? "true" : "false") << ",\"leaked_bytes\":" << s.leaked_bytes << ",\"log\":" << log << ",\"notes\":" << notes << "}\n";
  return 0;
}

// ---- mod sets (SEG-141, ADR 0326) ----
int set_usage();
std::string violations_json(const std::vector<mod::SetViolation> &violations) {
  std::string o = "[";
  for (std::size_t i = 0; i < violations.size(); ++i)
    o += std::string(i ? "," : "") + "{\"class\":\"" + esc(violations[i].code) + "\",\"mods\":" + json_list(violations[i].mods) + ",\"message\":\"" + esc(violations[i].message) + "\"}";
  return o + "]";
}

// A refused set names the first violated rule as the class and lists EVERY violation.
int refuse_set(const std::vector<mod::SetViolation> &violations) {
  std::cout << "{\"ok\":false,\"class\":\"" << esc(violations.front().code) << "\",\"error\":\"" << esc(violations.front().message) << "\",\"violations\":" << violations_json(violations) << "}\n";
  return 1;
}

std::string members_json(const std::vector<mod::Package> &packages) {
  std::string o = "[";
  for (std::size_t i = 0; i < packages.size(); ++i) {
    const mod::Manifest &m = packages[i].manifest;
    o += std::string(i ? "," : "") + "{\"id\":\"" + esc(m.id) + "\",\"version\":\"" + esc(m.version) + "\",\"package_identity\":\"" + packages[i].identity + "\",\"trust_class\":\"" + mod::trust_class(m) + "\"}";
  }
  return o + "]";
}

std::vector<const mod::Package *> pointers(const std::vector<mod::Package> &packages) {
  std::vector<const mod::Package *> out;
  for (const mod::Package &p : packages) out.push_back(&p);
  return out;
}

std::vector<mod::SetViolation> relations_of(const std::vector<mod::Package> &packages) {
  std::vector<const mod::Manifest *> manifests;
  for (const mod::Package &p : packages) manifests.push_back(&p.manifest);
  return mod::check_set_relations(manifests);
}

// `mod set check` (and `apply`, which also writes the composed image): the members are project folders or package files, IN SET ORDER. Without --rom only the declared relations are checked.
int set_check(const std::vector<fs::path> &targets, const fs::path &rom, const fs::path &out) {
  if (!out.empty()) {
    std::vector<fs::path> inputs = targets;
    inputs.push_back(rom);
    if (const auto g = output_clobbers_input(out, inputs)) return refuse(*g);
  }
  if (targets.size() > mod::kMaxSetMembers) return refuse_set({{"E_SET_SIZE", {}, "a mod set holds 1 to 16 mods"}});
  std::vector<mod::Package> packages(targets.size());
  for (std::size_t i = 0; i < targets.size(); ++i)
    if (const auto r = load_package(targets[i], packages[i])) return refuse({r->code, targets[i].filename().string() + ": " + r->message});
  std::string composed;
  if (rom.empty()) {
    const std::vector<mod::SetViolation> violations = relations_of(packages);
    if (!violations.empty()) return refuse_set(violations);
    composed = ",\"composed\":false";
  } else {
    std::vector<std::uint8_t> image;
    if (!read_all(rom, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "the original image cannot be read"});
    const std::vector<const mod::Package *> members = pointers(packages);
    const mod::SetComposition c = mod::compose_set(members, image, kAdmit);
    if (!c.ok) return refuse_set(c.violations);
    if (!out.empty() && !write_atomic(out, c.image)) return refuse({"E_ARCHIVE_ENTRY", "the composed image cannot be written"});
    composed = ",\"composed\":true,\"original_sha256\":\"" + c.original_sha256 + "\",\"effective_sha256\":\"" + c.effective_sha256 + "\",\"write_ranges\":" +
               std::to_string(std::count_if(c.claims.begin(), c.claims.end(), [](const mod::SetClaim &x) { return x.kind == "write" && x.space == "cartridge-image"; })) + ",\"header_repaired\":" + (c.header_repaired ? "true" : "false") + ",\"warnings\":" + warnings_json(c.warnings);
  }
  std::cout << "{\"ok\":true,\"platform\":\"" << packages.front().manifest.platform << "\",\"members\":" << members_json(packages) << composed << "}\n";
  return 0;
}

fs::path set_path(const fs::path &library, const std::string &name) { return library / "mod-sets" / (name + ".modset"); }

std::optional<mod::Rejection> load_definition(const fs::path &library, const std::string &name, mod::SetDefinition &definition) {
  std::vector<std::uint8_t> raw;
  if (!read_all(set_path(library, name), mod::kMaxSetDefinitionBytes, raw)) return mod::Rejection{"E_SET_UNKNOWN", "no mod set of this name is stored (or it is larger than allowed)"};
  const mod::SetDefinitionResult parsed = mod::parse_set_definition(std::string_view(reinterpret_cast<const char *>(raw.data()), raw.size()));
  if (!parsed.ok) return parsed.rejection;
  definition = parsed.definition;
  return std::nullopt;
}

std::optional<mod::Rejection> load_members(const fs::path &library, const mod::SetDefinition &definition, std::vector<mod::Package> &packages, std::vector<std::vector<std::uint8_t>> &archives) {
  packages.assign(definition.members.size(), {});
  archives.assign(definition.members.size(), {});
  for (std::size_t i = 0; i < definition.members.size(); ++i) {
    if (const auto r = load_installed(library, definition.members[i], packages[i], archives[i])) return r;
    if (packages[i].manifest.platform != definition.platform) return mod::Rejection{"E_SET_PLATFORM", "the mod \"" + packages[i].manifest.id + "\" is not for the platform of the set (" + definition.platform + ")"};
  }
  return std::nullopt;
}

// `mod set save`: stores the ORDERED definition under a name. Only installed packages that satisfy each other's declared relations are saved; saving an existing name replaces that definition.
int set_save(const fs::path &library, const std::string &name, const std::vector<std::string> &identities) {
  if (identities.empty() || identities.size() > mod::kMaxSetMembers) return refuse_set({{"E_SET_SIZE", {}, "a mod set holds 1 to 16 mods"}});
  std::vector<mod::Package> packages(identities.size());
  for (std::size_t i = 0; i < identities.size(); ++i) {
    if (!hex64(identities[i])) return refuse({"E_FIELD_VALUE", "--identity must be a 64 digit package identity"});
    if (std::find(identities.begin(), identities.begin() + static_cast<std::ptrdiff_t>(i), identities[i]) != identities.begin() + static_cast<std::ptrdiff_t>(i)) return refuse({"E_SET_DUPLICATE_MOD", "a mod set names a package twice"});
    std::vector<std::uint8_t> archive;
    if (const auto r = load_installed(library, identities[i], packages[i], archive)) return refuse(*r);
  }
  if (const std::vector<mod::SetViolation> violations = relations_of(packages); !violations.empty()) return refuse_set(violations);
  const mod::SetDefinition definition{packages.front().manifest.platform, identities};
  std::error_code ec;
  fs::create_directories(library / "mod-sets", ec);
  if (!write_text(set_path(library, name), mod::serialize_set_definition(definition))) return refuse({"E_ARCHIVE_ENTRY", "the mod set cannot be stored"});
  std::cout << "{\"ok\":true,\"set\":\"" << name << "\",\"platform\":\"" << definition.platform << "\",\"members\":" << members_json(packages) << "}\n";
  return 0;
}

int set_show(const fs::path &library, const std::string &name) {
  mod::SetDefinition definition;
  if (const auto r = load_definition(library, name, definition)) return refuse(*r);
  std::vector<mod::Package> packages;
  std::vector<std::vector<std::uint8_t>> archives;
  if (const auto r = load_members(library, definition, packages, archives)) return refuse(*r);
  if (const std::vector<mod::SetViolation> violations = relations_of(packages); !violations.empty()) return refuse_set(violations);
  std::cout << "{\"ok\":true,\"set\":\"" << name << "\",\"format\":" << mod::kSetDefinitionFormat << ",\"platform\":\"" << definition.platform << "\",\"members\":" << members_json(packages) << "}\n";
  return 0;
}

// `mod set variant`: the composite counterpart of `mod variant` (a validated variant RECORD cache, not an executable cache: ADR 0289 decision 6, ADR 0326). A one-member set IS that single mod: the same
// key and the same cache entry. A larger set is keyed by its ordered composite identity; nothing outside <library>/cache/variants is written and a failed build publishes nothing.
int set_variant(const fs::path &library, const std::string &name, const fs::path &rom, const std::string &cc, const fs::path &sdk) {
  mod::SetDefinition definition;
  if (const auto r = load_definition(library, name, definition)) return refuse(*r);
  std::vector<mod::Package> packages;
  std::vector<std::vector<std::uint8_t>> raw;   // the verified archive of each member: the only bytes compiled, compared and published below
  if (const auto r = load_members(library, definition, packages, raw)) return refuse(*r);
  if (packages.size() == 1) return variant(library, definition.members.front(), rom, cc, sdk);
  for (const mod::Package &p : packages)
    if (mod::trust_class(p.manifest) == "native" && slurp(library / "mods" / (p.identity + ".approved")) != p.identity + "\n")
      return refuse({"E_NOT_APPROVED", "the mod \"" + p.manifest.id + "\" carries native code and needs the approval of its exact identity"});
  std::vector<std::uint8_t> image;
  if (!read_all(rom, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "the original image cannot be read"});
  const std::vector<const mod::Package *> members = pointers(packages);
  const mod::SetComposition composition = mod::compose_set(members, image, kAdmit);
  if (!composition.ok) return refuse_set(composition.violations);

  std::vector<LuauBuild> luau_builds;
  std::vector<mod::VariantIdentity> alone;
  for (std::size_t i = 0; i < packages.size(); ++i) {
    luau_builds.push_back(build_luau(packages[i], raw[i]));
    const LuauBuild &lb = luau_builds.back();
    if (!lb.ok) return refuse(lb.rejection);
    alone.push_back(mod::variant_identity(packages[i], composition.original_sha256, composition.member_effective[i], lb.compiled.empty() ? std::string_view{} : std::string_view(lb.compiled.digest())));
  }
  const mod::VariantIdentity v = mod::set_identity(members, alone, composition);
  if (v.key.empty()) return refuse({"E_SET_SYNTAX", "the composite identity cannot be derived"});
  const std::string definition_text = mod::serialize_set_definition(definition);
  const fs::path root = library / "cache" / "variants";
  const fs::path entry = root / v.key;
  const fs::path index = root / "index" / "sets" / (name + "-" + composition.original_sha256.substr(0, 16) + ".txt");
  std::error_code ec;
  // A hit needs the exact record AND every stored member package and compiled output to verify again (a modified entry is a miss and is rebuilt, never reused).
  bool hit = mod::parse_components(slurp(entry / "variant.txt")) == v.components && slurp(entry / "set.modset") == definition_text;
  for (std::size_t i = 0; hit && i < packages.size(); ++i) {
    std::vector<std::uint8_t> stored;
    hit = read_all(entry / "members" / (packages[i].identity + ".segapatch"), mod::kMaxArchiveBytes, stored) && stored == raw[i];
    if (hit && !luau_builds[i].compiled.empty()) {
      const std::string compiled = slurp(entry / ("luau-" + packages[i].identity + ".bin"));
      hit = luau::verify_compiled(packages[i], {reinterpret_cast<const std::uint8_t *>(compiled.data()), compiled.size()}, luau_builds[i].compiled.digest()).ok;
    }
  }
  std::vector<std::string> reasons;
  if (!hit) {
    const std::vector<mod::VariantComponent> previous = mod::parse_components(slurp(index));
    reasons = previous.empty() ? std::vector<std::string>{"no_previous_build"} : mod::changed_components(previous, v.components);
    for (const mod::Package &p : packages) {
      if (mod::trust_class(p.manifest) != "native") continue;
      if (cc.empty() || sdk.empty()) return refuse({"E_COMPILE_FAILED", "a package with native-c11 sources needs --cc and --sdk-dir"});
      std::string klass, detail;
      if (compile_natives(p, cc, sdk, klass, detail) != 0) return refuse({klass, "the mod \"" + p.manifest.id + "\": " + detail});
    }
    const fs::path partial = root / (".partial-" + v.key);
    fs::remove_all(partial, ec);
    fs::create_directories(partial / "members", ec);
    bool written = write_text(partial / "variant.txt", mod::serialize_components(v.components)) && write_text(partial / "set.modset", definition_text);
    for (std::size_t i = 0; written && i < packages.size(); ++i) {
      written = write_atomic(partial / "members" / (packages[i].identity + ".segapatch"), raw[i]) &&
                (luau_builds[i].compiled.empty() || write_atomic(partial / ("luau-" + packages[i].identity + ".bin"), luau_builds[i].compiled.serialize()));
    }
    if (written) {
      fs::remove_all(entry, ec);
      fs::rename(partial, entry, ec);
      written = !ec;
    }
    if (!written) { fs::remove_all(partial, ec); return refuse({"E_ARCHIVE_ENTRY", "the variant cannot be published"}); }
  }
  fs::create_directories(index.parent_path(), ec);
  if (!write_text(index, mod::serialize_components(v.components))) return refuse({"E_ARCHIVE_ENTRY", "the variant index cannot be written"});
  std::cout << "{\"ok\":true,\"set\":\"" << name << "\",\"cache\":\"" << (hit ? "hit" : "miss") << "\",\"reasons\":" << json_list(reasons) << ",\"variant_key\":\"" << v.key << "\",\"members\":" << members_json(packages) << ",\"components\":{";
  for (std::size_t i = 0; i < v.components.size(); ++i) std::cout << (i ? ",\"" : "\"") << v.components[i].name << "\":\"" << v.components[i].value << "\"";
  std::cout << "}}\n";
  return 0;
}

// `mod set build`: the program of the ordered set. The members are project folders or package files (IN SET ORDER), or a stored definition (--library --name). Every refusal that does not need a compiler is
// reported here, as `mod set check` reports it (class, message, every violation); the program itself is built by the one `segarecomp build` route with the verified packages pinned by identity. Native code is
// compiled only for an identity the user approved: `--approve <identity>` per native member (a stored set uses the library's recorded approvals).
struct SetBuildOptions {
  std::vector<fs::path> targets;
  std::vector<std::string> approvals;
  std::string library, name, cc, sdk, out;
  fs::path rom;
  std::vector<std::string> passthrough;   // --sdl3-include, --sdl3-lib, --optimize, --runtime-optimize, --jobs
};

int set_build(const SetBuildOptions &o) {
  std::vector<mod::Package> packages;
  std::vector<std::vector<std::uint8_t>> archives;
  std::vector<std::string> approvals = o.approvals;
  if (!o.library.empty()) {
    mod::SetDefinition definition;
    if (const auto r = load_definition(o.library, o.name, definition)) return refuse(*r);
    if (const auto r = load_members(o.library, definition, packages, archives)) return refuse(*r);
    for (const mod::Package &p : packages)
      if (slurp(fs::path(o.library) / "mods" / (p.identity + ".approved")) == p.identity + "\n") approvals.push_back(p.identity);
  } else {
    if (o.targets.size() > mod::kMaxSetMembers) return refuse_set({{"E_SET_SIZE", {}, "a mod set holds 1 to 16 mods"}});
    for (const fs::path &target : o.targets) {
      std::error_code ec;
      mod::Package p;
      std::vector<std::uint8_t> bytes;
      if (fs::is_directory(target, ec)) {
        mod::Checked c = mod::check_project(target);
        if (!c.ok) return refuse({c.rejection.code, target.filename().string() + ": " + c.rejection.message});
        p = std::move(c.reread);
        bytes = std::move(c.package);
      } else {
        if (!read_all(target, mod::kMaxArchiveBytes, bytes)) return refuse({"E_ARCHIVE_ENTRY", target.filename().string() + ": the package cannot be read"});
        p = mod::read_package(bytes);
        if (!p.ok) return refuse({p.rejection.code, target.filename().string() + ": " + p.rejection.message});
      }
      if (const auto r = mod::check_guest_admission(p.manifest, p.files, kAdmit)) return refuse({r->code, target.filename().string() + ": " + r->message});
      packages.push_back(std::move(p));
      archives.push_back(std::move(bytes));
    }
  }
  if (const std::vector<mod::SetViolation> violations = relations_of(packages); !violations.empty()) return refuse_set(violations);
  for (const mod::Package &p : packages)
    if (mod::trust_class(p.manifest) == "native" && std::find(approvals.begin(), approvals.end(), p.identity) == approvals.end())
      return refuse_set({{"E_NOT_APPROVED", {p.manifest.id}, "the mod \"" + p.manifest.id + "\" carries native code and needs the approval of its exact identity (--approve " + p.identity + ")"}});
  std::vector<std::uint8_t> image;
  if (!read_all(o.rom, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "the original image cannot be read"});
  const fs::path out(o.out);
  std::vector<fs::path> inputs = o.targets;
  inputs.push_back(o.rom);
  for (std::size_t i = 0; i + 1 < o.passthrough.size(); i += 2) if (o.passthrough[i] == "--recompilation-map") inputs.emplace_back(o.passthrough[i + 1]);
  if (!o.library.empty())   // the installed packages are the verified member inputs of a stored set
    for (const mod::Package &p : packages) inputs.push_back(fs::path(o.library) / "mods" / (p.identity + ".segapatch"));
  if (const auto g = output_clobbers_input(out, inputs)) return refuse(*g);
  // every file the build writes under --out, the composed image first: never an input, and never inside (or a link into) a member's project folder
  for (const fs::path &file : segarecomp_cli::build_output_files(out))
    if (const auto g = output_clobbers_input(file, inputs)) return refuse(*g);
  std::vector<fs::path> files_in;
  for (const fs::path &input : inputs) {
    std::error_code kind;
    if (fs::is_directory(input, kind)) {
      for (fs::recursive_directory_iterator it(input, kind), end; !kind && it != end; it.increment(kind))
        if (it->is_regular_file(kind)) files_in.push_back(it->path());
    } else {
      files_in.push_back(input);
    }
  }
  if (const auto conflict = segarecomp_cli::build_output_conflict(out, files_in)) return refuse({"E_OUTPUT_IS_INPUT", *conflict});
  std::error_code ec;
  fs::create_directories(out, ec);
  // the pinned member copies go into a folder this run CREATES (create_directory is false for an existing one), so only that folder is ever removed: nothing of the user's is touched
  fs::path stage;
  std::random_device random;
  for (int attempt = 0; attempt < 16 && stage.empty(); ++attempt) {
    const fs::path candidate = out / (".set-members-" + std::to_string(random()));
    if (fs::create_directory(candidate, ec) && !ec) stage = candidate;
  }
  if (stage.empty()) return refuse({"E_ARCHIVE_ENTRY", "the build folder cannot be written"});
  struct Staging { fs::path dir; ~Staging() { std::error_code e; fs::remove_all(dir, e); } } staging{stage};
  std::vector<fs::path> files;
  std::vector<std::string> identities;
  for (std::size_t i = 0; i < packages.size(); ++i) {
    files.push_back(stage / (std::to_string(i) + ".segapatch"));
    identities.push_back(packages[i].identity);
    if (ec || !write_atomic(files.back(), archives[i])) return refuse({"E_ARCHIVE_ENTRY", "the build folder cannot be written"});
  }
  const SetBuild prepared = prepare_mod_set(files, identities, image);   // everything that can be refused before a compiler runs
  if (!prepared.ok) return refuse_set(prepared.violations);
  const fs::path runtime = fs::path(o.sdk) / prepared.platform;
  std::vector<std::string> argv{self_executable().string(), "build", "--rom", o.rom.string(), "--output", o.out, "--cc", o.cc, "--runtime-dir", runtime.string()};
  for (std::size_t i = 0; i < files.size(); ++i) argv.insert(argv.end(), {"--set-package", files[i].string(), "--set-identity", identities[i]});
  argv.insert(argv.end(), o.passthrough.begin(), o.passthrough.end());
  const fs::path log = out / "set-build.log";
  const int rc = run_process(argv, log, {}, 3600);
  const std::string status = slurp(out / "status.json");
  if (rc != 0) {
    const auto field = [&](const std::string &key) {
      const std::string k = "\"" + key + "\":\"";
      const std::size_t at = status.find(k);
      return at == std::string::npos ? std::string() : status.substr(at + k.size(), status.find('"', at + k.size()) - at - k.size());
    };
    const std::string klass = field("diagnostic"), message = field("message");
    return refuse({klass.empty() ? "E_BUILD_FAILED" : klass, message.empty() ? "the program did not build (see " + log.string() + ")" : message});
  }
#if defined(_WIN32)
  const fs::path executable = out / "game.exe";
#else
  const fs::path executable = out / "game";
#endif
  std::cout << "{\"ok\":true,\"platform\":\"" << prepared.platform << "\",\"set_identity\":\"" << prepared.identity << "\",\"effective_sha256\":\"" << prepared.effective_sha256 << "\",\"running\":" << prepared.runtime.size()
            << ",\"members\":" << members_json(packages) << ",\"executable\":\"" << esc(executable.generic_string()) << "\"}\n";
  return 0;
}

int set_build_command(int argc, char **argv) {
  SetBuildOptions o;
  for (int i = 4; i < argc; ++i) {
    const std::string_view a = argv[i];
    if (a.substr(0, 2) != "--") { o.targets.emplace_back(std::string(a)); continue; }
    if (i + 1 >= argc) return set_usage();
    const std::string value = argv[++i];
    std::string *once = a == "--name" ? &o.name : a == "--cc" ? &o.cc : a == "--library" ? &o.library : a == "--out" ? &o.out : a == "--sdk-dir" ? &o.sdk : nullptr;
    if (once != nullptr) { if (!once->empty()) return set_usage(); *once = value; }
    else if (a == "--rom") { if (!o.rom.empty()) return set_usage(); o.rom = value; }
    else if (a == "--approve") o.approvals.push_back(value);
    else if (a == "--sdl3-include" || a == "--sdl3-lib" || a == "--optimize" || a == "--runtime-optimize" || a == "--jobs" || a == "--test-frame-seam" || a == "--recompilation-map") o.passthrough.insert(o.passthrough.end(), {std::string(a), value});
    else return set_usage();
  }
  const bool stored = !o.library.empty() || !o.name.empty();
  if (o.rom.empty() || o.out.empty() || o.cc.empty() || o.sdk.empty() || (stored ? o.library.empty() || o.name.empty() || !o.targets.empty() : o.targets.empty())) return set_usage();
  if (stored && !mod::set_name_ok(o.name)) return refuse({"E_FIELD_VALUE", "a mod set name is lower-case a-z 0-9 with single dashes, at most 64 characters"});
  return set_build(o);
}

int set_usage() {
  std::cerr << "usage: segarecomp mod set check <dir|package.segapatch>... [--rom <original-image>]   (members in set order)\n"
               "       segarecomp mod set apply <dir|package.segapatch>... --rom <original-image> --out <composed-image>\n"
               "       segarecomp mod set save --library <dir> --name <set-name> --identity <package-identity>...   (installed packages, in set order)\n"
               "       segarecomp mod set show --library <dir> --name <set-name>\n"
               "       segarecomp mod set variant --library <dir> --name <set-name> --rom <original-image> [--cc <compiler> --sdk-dir <platforms-dir>]\n"
               "       segarecomp mod set build (<dir|package.segapatch>... | --library <dir> --name <set-name>) --rom <original-image> --out <build-dir> --cc <compiler> --sdk-dir <platforms-dir>\n"
               "                 [--approve <package-identity>]... [--sdl3-include <dir> --sdl3-lib <dir>] [--optimize 0|1|2] [--runtime-optimize 0|1|2] [--jobs <n>]\n"
               "                 [--recompilation-map <file>]   (Genesis: a map of the original cartridge; what the set changes in it is compiled as well)\n";
  return 2;
}

int set_command(int argc, char **argv) {
  const std::string_view verb = argc >= 4 ? argv[3] : "";
  if (verb == "build") return set_build_command(argc, argv);
  std::vector<fs::path> targets, roms;
  std::vector<std::string> identities;
  std::string name, cc, library, out, sdk;
  for (int i = 4; i < argc; ++i) {
    const std::string_view a = argv[i];
    std::string *once = a == "--name" ? &name : a == "--cc" ? &cc : a == "--library" ? &library : a == "--out" ? &out : a == "--sdk-dir" ? &sdk : nullptr;
    if (once != nullptr) {
      if (i + 1 >= argc || !once->empty()) return set_usage();
      *once = argv[++i];
    } else if (a == "--rom" || a == "--identity") {
      if (i + 1 >= argc) return set_usage();
      if (a == "--rom") roms.emplace_back(argv[++i]);
      else identities.emplace_back(argv[++i]);
    } else if (a.substr(0, 2) == "--") {
      return set_usage();
    } else {
      targets.emplace_back(std::string(a));
    }
  }
  const fs::path rom = roms.size() == 1 ? roms.front() : fs::path();
  if (roms.size() > 1) return set_usage();
  const bool stored = verb == "save" || verb == "show" || verb == "variant";
  if (stored) {
    if (library.empty() || name.empty() || !targets.empty() || !out.empty() || (verb != "save" && !identities.empty())) return set_usage();
    if (!mod::set_name_ok(name)) return refuse({"E_FIELD_VALUE", "a mod set name is lower-case a-z 0-9 with single dashes, at most 64 characters"});
    if (verb == "save") return rom.empty() && cc.empty() && sdk.empty() ? set_save(library, name, identities) : set_usage();
    if (verb == "show") return rom.empty() && cc.empty() && sdk.empty() ? set_show(library, name) : set_usage();
    return rom.empty() ? set_usage() : set_variant(library, name, rom, cc, sdk);
  }
  if (targets.empty() || !identities.empty() || !library.empty() || !name.empty() || !cc.empty() || !sdk.empty()) return set_usage();
  if (verb == "check" && out.empty()) return set_check(targets, rom, {});
  if (verb == "apply" && !rom.empty() && !out.empty()) return set_check(targets, rom, out);
  return set_usage();
}

int usage() {
  std::cerr << "usage: segarecomp mod init <dir> --platform <genesis|master-system|sega-cd|saturn> --id <id> [--template <c11-provider|luau|rom-edit>] [--rom-sha256 <hex>]\n"
               "       segarecomp mod check <dir>\n"
               "       segarecomp mod pack <dir> --out <package.segapatch> [--rom <declared-image>]...\n"
               "       segarecomp mod build <dir> --out <package.segapatch> [--cc <compiler> --sdk-dir <platforms-dir>]\n"
               "       segarecomp mod install <package.segapatch> --rom <original-image> --library <dir> [--approve <package-identity>]   (sega-cd: --cue <disc.cue>, saturn: --disc <disc> instead of --rom)\n"
               "       segarecomp mod variant --library <dir> --identity <package-identity> --rom <original-image> [--cc <compiler> --sdk-dir <platforms-dir>]\n"
               "       segarecomp mod inspect [--json] [<dir|package.segapatch>]\n"
               "       segarecomp mod diff-run <dir|package> --rom <original-image> --cc <compiler> --sdk-dir <platforms-dir> --frames <n> --budget <instructions> --timeout <seconds> [--first <frame>] [--input <pad-script>] [--ram <offset:length>]... [--code <offset:length>]... [--audio] [--aggregate] [--work <dir>]\n"
               "       segarecomp mod test <dir> --rom <original-image> --cc <compiler> --sdk-dir <platforms-dir> [--scenario <name>] [--aggregate] [--work <dir>]\n"
               "       segarecomp mod test <dir> --cue <disc.cue> (--bios <bios> | --firmware native) --cc <compiler> --sdk-dir <platforms-dir> [--scenario <name>] [--aggregate] [--work <dir>]   (sega-cd project)\n"
               "       segarecomp mod convert-audio <file.wav> --out <file.u8> [--format u8-mono]\n"
               "       segarecomp mod convert-audio <file.wav> --out <file.cdda> --format cdda   (44.1 kHz stereo s16le, whole 588-frame sectors; a disc-track-replace payload)\n"
               "       segarecomp mod apply <dir|package.segapatch> --rom <original-image> --out <edited-image>\n"
               "       segarecomp mod bps <dir|package.segapatch> --rom <original-image> --out <patch.bps>\n"
               "       segarecomp mod verify-bps <dir|package.segapatch> --rom <original-image> --bps <patch.bps>\n"
               "       segarecomp mod import-hints <dir> --revision <label> --from <hint-file>\n"
               "       segarecomp mod set <check|apply|save|show|variant|build> ...   (ordered mod sets; `segarecomp mod set` prints the forms)\n"
               "       segarecomp mod api [--declarations]\n"
               "       segarecomp mod session <dir|package.segapatch> --rom <image> [--frames <n>] [--bmp <last-frame.bmp>]   (DIAGNOSTIC: synthetic picture, not the Genesis machine)\n"
            << segarecomp_cli::kModDiscUsage;
  return 2;
}

}  // namespace

int segarecomp_mod_command(int argc, char **argv) {
  segarecomp_cli::set_self_path(argc > 0 ? argv[0] : "");
  const std::string_view sub = argc >= 3 ? argv[2] : "";
  if (sub == "set") return set_command(argc, argv);   // ADR 0326: its own argument forms (several members in order)
  // ADR 0328: the Sega CD disc commands have their own argument forms; `apply` is the disc form when it names a CUE.
  if (sub == "verify-disc" || sub == "disc-build" || sub == "disc-diff-run" || (sub == "apply" && std::any_of(argv + 3, argv + argc, [](const char *a) { return std::string_view(a) == "--cue"; })))
    return segarecomp_cli::run_mod_disc_command(argc, argv);
  std::string cc, platform, id, tmpl, rom_sha, approve, identity, revision;
  std::string audio_format;   // convert-audio
  fs::path hints;
  fs::path out, sdk, rom, library, bps, cue;
  std::vector<fs::path> roms;
  std::string target;
  bool declarations_only = false;
  std::uint64_t frames = 60;
  fs::path bmp;
  segarecomp_cli::RunOptions run;   // diff-run / test (SEG-136-T007)
  for (int i = 3; i < argc; ++i) {
    const std::string_view a = argv[i];
    const auto value = [&](std::string &dst) { if (i + 1 >= argc) return false; dst = argv[++i]; return true; };
    std::string tmp;
    if (a == "--cc") { if (!value(cc)) return usage(); }
    else if (a == "--platform") { if (!value(platform)) return usage(); }
    else if (a == "--id") { if (!value(id)) return usage(); }
    else if (a == "--out") { if (!value(tmp)) return usage(); out = tmp; }
    else if (a == "--sdk-dir") { if (!value(tmp)) return usage(); sdk = tmp; }
    else if (a == "--template") { if (!value(tmpl)) return usage(); }
    else if (a == "--rom-sha256") { if (!value(rom_sha)) return usage(); }
    else if (a == "--format") { if (!audio_format.empty() || !value(audio_format) || audio_format.empty()) return usage(); }
    else if (a == "--approve") { if (!value(approve)) return usage(); }
    else if (a == "--identity") { if (!value(identity)) return usage(); }
    else if (a == "--revision") { if (!value(revision)) return usage(); }
    else if (a == "--from") { if (!value(tmp)) return usage(); hints = tmp; }
    else if (a == "--rom") { if (!value(tmp)) return usage(); rom = tmp; roms.push_back(tmp); }
    else if (a == "--bps") { if (!value(tmp)) return usage(); bps = tmp; }
    else if (a == "--disc") { if (!value(tmp)) return usage(); cue = tmp; }   // ADR 0403: `install` of a saturn package
    else if (a == "--cue") { if (!value(tmp)) return usage(); cue = tmp; }   // ADR 0329: `install` and `test` of a sega-cd package
    else if (a == "--bios") { if (!value(tmp)) return usage(); run.bios = tmp; }
    else if (a == "--firmware") { if (!value(tmp) || tmp != "native") return usage(); run.native_firmware = true; }
    else if (a == "--library") { if (!value(tmp)) return usage(); library = tmp; }
    else if (a == "--declarations") declarations_only = true;
    else if (a == "--frames") { if (!value(tmp) || tmp.empty() || tmp.size() > 5 || tmp.find_first_not_of("0123456789") != std::string::npos) return usage(); frames = std::stoull(tmp); run.has_frames = true; }
    else if (a == "--first") { if (!value(tmp) || tmp.empty() || tmp.size() > 8 || tmp.find_first_not_of("0123456789") != std::string::npos) return usage(); run.first = std::stoull(tmp); }
    else if (a == "--budget") { if (!value(tmp) || tmp.empty() || tmp.size() > 12 || tmp.find_first_not_of("0123456789") != std::string::npos) return usage(); run.budget = std::stoull(tmp); run.has_budget = true; }
    else if (a == "--timeout") { if (!value(tmp) || tmp.empty() || tmp.size() > 6 || tmp.find_first_not_of("0123456789") != std::string::npos) return usage(); run.timeout = static_cast<unsigned>(std::stoul(tmp)); run.has_timeout = true; }
    else if (a == "--input") { if (!value(run.input)) return usage(); }
    else if (a == "--ram") { if (!value(tmp)) return usage(); run.ram.push_back(tmp); }
    else if (a == "--code") { if (!value(tmp)) return usage(); run.code.push_back(tmp); }
    else if (a == "--scenario") { if (!value(run.scenario)) return usage(); }
    else if (a == "--work") { if (!value(tmp)) return usage(); run.work = tmp; }
    else if (a == "--aggregate") run.aggregate = true;
    else if (a == "--audio") run.audio = true;
    else if (a == "--bmp") { if (!value(tmp)) return usage(); bmp = tmp; }
    else if (a == "--json") continue;   // output is always JSON
    else if (a.substr(0, 2) == "--" || !target.empty()) return usage();
    else target = std::string(a);
  }
  if ((!run.bios.empty() || run.native_firmware) && (sub != "test" || (!run.bios.empty() && run.native_firmware))) return usage();
  if (!audio_format.empty() && (sub != "convert-audio" || (audio_format != "u8-mono" && audio_format != "cdda"))) return usage();
  if (!cue.empty() && sub != "test" && sub != "install") return usage();
  if (sub == "api" && target.empty()) return run_api(declarations_only);
  if (run.audio && sub != "diff-run") return usage();   // the sound gate is a Vanilla-versus-Modded comparison
  if (sub == "diff-run" || sub == "test") {   // SEG-136-T007 (ADR 0300): bounded Vanilla-versus-Modded workflow; always explicit budgets and timeouts
    run.target = target;
    run.rom = rom;
    run.cc = cc;
    run.sdk = sdk;
    run.frames = frames;
    run.cue = cue;
    if (sub == "diff-run" && !cue.empty()) return usage();
    return sub == "diff-run" ? segarecomp_cli::run_diff(run) : segarecomp_cli::run_test(run);
  }
  if (sub == "session" && !target.empty() && roms.size() == 1) return run_session(target, rom, frames, bmp);
  if (sub == "inspect") {
    if (target.empty()) {
      std::string o = "{\"ok\":true,\"adapters\":[";
      bool first = true;
      for (const mod::Adapter &a : mod::adapters()) { o += (first ? "" : ",") + adapter_json(a); first = false; }
      std::cout << o << "]}\n";
      return 0;
    }
    std::error_code ec;
    if (fs::is_directory(target, ec)) {
      const mod::Checked c = mod::check_project(target);
      if (!c.project.ok) return refuse(c.rejection);
      const mod::Package &p = c.reread;
      if (!p.ok) return refuse(c.rejection);
      std::optional<mod::Rejection> bad;
      if (!c.ok) bad = c.rejection;
      else bad = mod::check_guest_admission(p.manifest, p.files, kAdmit);
      std::cout << "{\"ok\":true,\"checked\":" << (bad ? "false" : "true") << ",";
      if (bad) std::cout << "\"class\":\"" << esc(bad->code) << "\",\"error\":\"" << esc(bad->message) << "\",";
      std::cout << package_json(p.manifest, p.identity, p.content_digest) << ",\"adapter\":" << adapter_json(*mod::find_adapter(p.manifest.platform)) << "}\n";
      return bad ? 1 : 0;
    }
    const mod::Package p = mod::read_package_file(target);
    if (!p.ok) return refuse(p.rejection);
    if (const auto r = mod::check_guest_admission(p.manifest, p.files, kAdmit)) return refuse(*r);
    std::cout << "{\"ok\":true," << package_json(p.manifest, p.identity, p.content_digest) << ",\"adapter\":" << adapter_json(*mod::find_adapter(p.manifest.platform)) << "}\n";
    return 0;
  }
  if (sub == "init" && !target.empty() && !platform.empty() && !id.empty()) {
    if (mod::find_adapter(platform) == nullptr) return refuse({"E_PLATFORM_UNKNOWN", "the platform has no registered adapter"});
    if (id.size() > 64 || id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") != std::string::npos) return refuse({"E_FIELD_VALUE", "the id is invalid"});
    std::error_code ec;
    fs::create_directories(target, ec);
    const fs::path toml = fs::path(target) / "mod.toml";
    if (fs::exists(toml, ec)) return refuse({"E_ARCHIVE_ENTRY", "mod.toml already exists"});
    std::string text = mod::init_project_text(platform, id);
    if (tmpl == "rom-edit") text += "\n[[source]]\nkind = \"rom-edit-set\"\npath = \"edits/main.edits\"\n";
    if (!rom_sha.empty()) {
      const bool hex = rom_sha.size() == 64 && rom_sha.find_first_not_of("0123456789abcdef") == std::string::npos;
      if (!hex) return refuse({"E_FIELD_VALUE", "--rom-sha256 must be 64 lowercase hex digits"});
      const auto at = text.find(std::string(64, '0'));
      if (at != std::string::npos) text.replace(at, 64, rom_sha);
    }
    if (!tmpl.empty()) {
      if (tmpl != "c11-provider" && tmpl != "luau" && tmpl != "rom-edit") return refuse({"E_FIELD_VALUE", "the template is unknown"});
      if (tmpl == "c11-provider" && platform != "genesis") return refuse({"E_PLATFORM_UNKNOWN", "the c11-provider template exists for genesis only"});
    }
    if (tmpl == "c11-provider") {   // a minimal ABI 2 provider: lifecycle only, touches no guest state
      // SEG-144-T007: a NATIVE-only project. The base text's Luau entry point is removed: one built program takes one runtime, so a project with both packed and installed but could not be built.
      const std::string luau_source = "[[source]]\nkind = \"luau-source\"\npath = \"scripts/main.luau\"\n";
      if (const auto at_luau = text.find(luau_source); at_luau != std::string::npos) text.erase(at_luau, luau_source.size());
      text += "\n[[source]]\nkind = \"native-c11\"\npath = \"src/provider.c\"\n";
      std::string head = "[mod]\nid = \"" + id + "\"\n";
      const auto at = text.find(head);
      if (at != std::string::npos) text.insert(at + head.size(), "author = \"you\"\n");
      text += "\n[abi]\nnative = 2\n";
    }
    const bool luau_template = tmpl == "luau";
    const bool hud = luau_template && platform == "genesis";
    if (luau_template) text += hud ? "\n[capabilities]\nrequired = [\"host.log\", \"overlay.rgba\"]\n" : "\n[capabilities]\nrequired = [\"host.log\"]\n";
    std::ofstream f(toml, std::ios::binary);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!f) return refuse({"E_ARCHIVE_ENTRY", "mod.toml cannot be written"});
    f.close();
    std::string created = "\"mod.toml\"";
    if (tmpl != "c11-provider") {
      fs::create_directories(fs::path(target) / "scripts", ec);
      const fs::path script = fs::path(target) / "scripts" / "main.luau";
      if (!fs::exists(script, ec)) { std::ofstream sf(script, std::ios::binary); if (luau_template) sf << (hud ? kLuauHudScript : kLuauLogScript); else sf << "-- entry point of " << id << "\n"; }
      created += ",\"scripts/main.luau\"";
    }
    if (luau_template) {   // SEG-137-T005: the generated declarations and the editor configuration (VS Code with luau-lsp; nothing is shipped or installed)
      fs::create_directories(fs::path(target) / "types", ec);
      fs::create_directories(fs::path(target) / ".vscode", ec);
      if (!write_text(fs::path(target) / "types" / "segarecomp.d.luau", luau::declarations()) || !write_text(fs::path(target) / ".luaurc", kLuauRc) || !write_text(fs::path(target) / ".vscode" / "settings.json", kVsCodeSettings))
        return refuse({"E_ARCHIVE_ENTRY", "the template cannot be written"});
      created += ",\"types/segarecomp.d.luau\",\".luaurc\",\".vscode/settings.json\"";
    }
    if (tmpl == "c11-provider") {
      fs::create_directories(fs::path(target) / "src", ec);
      std::ofstream pf(fs::path(target) / "src" / "provider.c", std::ios::binary);
      pf << kProviderTemplate;
      if (!pf) return refuse({"E_ARCHIVE_ENTRY", "the template cannot be written"});
      created += ",\"src/provider.c\"";
    } else if (tmpl == "rom-edit") {   // a commented edit file; add edit lines, then `mod check` and `mod apply`
      fs::create_directories(fs::path(target) / "edits", ec);
      std::ofstream nf(fs::path(target) / "edits" / "main.edits", std::ios::binary);
      nf << kEditTemplate;
      if (!nf) return refuse({"E_ARCHIVE_ENTRY", "the template cannot be written"});
      created += ",\"edits/main.edits\"";
    }
    std::cout << "{\"ok\":true,\"created\":[" << created << "]}\n";
    return 0;
  }
  if (sub == "install" && !target.empty() && rom.empty() != cue.empty() && !library.empty()) return install(target, rom, cue, library, approve);
  if (sub == "variant" && target.empty() && !rom.empty() && !library.empty()) return variant(library, identity, rom, cc, sdk);
  if ((sub == "check" || sub == "pack" || sub == "build") && !target.empty()) {
    const mod::Checked c = mod::check_project(target);
    if (!c.ok) return refuse(c.rejection);
    const mod::Manifest &m = c.reread.manifest;
    if (const auto r = mod::check_guest_admission(m, c.reread.files, kAdmit)) return refuse(*r);
    const bool disc_only = std::all_of(m.payloads.begin(), m.payloads.end(), [](const mod::Payload &p) { return mod::is_disc_kind(p.kind); });
    if (c.package.size() > (disc_only ? mod::kMaxDiscArchiveBytes : mod::kMaxArchiveBytes)) return refuse({"E_ARCHIVE_SIZE", "the package would exceed the archive limit"});
    bool native = false;
    for (const mod::Payload &p : m.payloads) native = native || p.kind == "native-c11";
    if (const std::vector<luau::AnalysisIssue> issues = luau::analyze_mod(c.reread); !issues.empty()) return refuse_analysis(issues);
    // SEG-148-T015: the Sega CD serves overlay.rgba, scenery.words and frame.vdp to NATIVE providers only (the shared Genesis VDP presentation adapter); a script package that requires one is refused here,
    // as it was before the capability existed on the platform, never first at install or build.
    if (m.platform == "sega-cd" && !native)
      for (const std::string &cap : m.capabilities)
        if (cap == "overlay.rgba" || cap == "scenery.words" || cap == "frame.vdp" || cap == "frame.word_ram" || cap == "frame.sub_ram" || cap == "output.rumble" || cap == "memory.write.sub.prg_ram") return refuse({"E_CAPABILITY_UNSUPPORTED", "the capability " + cap + " is served to native Sega CD providers only"});
    if ((sub == "pack" || sub == "build") && !roms.empty() && !out.empty())
      if (const auto g = output_clobbers_input(out, roms)) return refuse(*g);
    std::string luau_json;
    std::string verified = "[";   // SEG-136-T006: with --rom, every named image is built, BPS-encoded and round-trip verified BEFORE the package is written
    if ((sub == "pack" || sub == "build") && !roms.empty()) {
      if (!mod::has_target_edits(m)) return refuse({"E_FIELD_MISSING", "--rom verification needs a rom-edit-set or guest-asm payload"});
      for (const fs::path &r : roms) {
        std::vector<std::uint8_t> image;
        if (!read_all(r, mod::kMaxImageBytes, image)) return refuse({"E_IMAGE_MISMATCH", "a --rom image cannot be read"});
        const mod::TargetBps b = mod::build_target_bps(m, c.reread.files, image, kAdmit);
        if (!b.ok) return refuse(b.rejection);
        verified += std::string(verified.size() > 1 ? "," : "") + "{\"revision\":\"" + esc(b.revision) + "\",\"source_sha256\":\"" + b.source_sha256 + "\",\"target_sha256\":\"" + b.target_sha256 +
                    "\",\"bps_sha256\":\"" + b.patch_sha256 + "\",\"warnings\":" + warnings_json(b.target.warnings) + "}";
      }
    }
    verified += "]";
    if (sub == "pack" || sub == "build") {
      if (out.empty()) return usage();
      if (native && sub == "build") {
        if (cc.empty() || sdk.empty()) return refuse({"E_COMPILE_FAILED", "a package with native-c11 sources needs --cc and --sdk-dir"});
        std::string klass, detail;
        if (compile_natives(c.reread, cc, sdk, klass, detail) != 0) return refuse({klass, detail});
      }
      if (sub == "build") {
        const LuauBuild lb = build_luau(c.reread, c.package);
        if (!lb.ok) return refuse(lb.rejection);
        luau_json = lb.json;
      }
      if (!write_atomic(out, c.package)) return refuse({"E_ARCHIVE_ENTRY", "the package cannot be written"});
    }
    std::cout << "{\"ok\":true," << package_json(m, c.reread.identity, c.reread.content_digest) << ",\"package_bytes\":" << c.package.size() << (sub == "build" ? ",\"built\":true" : sub == "pack" ? ",\"packed\":true" : "") << (roms.empty() ? "" : ",\"verified_images\":" + verified) << luau_json << "}\n";
    return 0;
  }
  if (sub == "apply" && !target.empty() && roms.size() == 1 && !out.empty()) return apply_edits(target, rom, out);
  if (sub == "bps" && !target.empty() && roms.size() == 1 && !out.empty()) return build_bps_file(target, rom, out);
  if (sub == "verify-bps" && !target.empty() && roms.size() == 1 && !bps.empty()) return verify_bps_file(target, rom, bps);
  if (sub == "import-hints" && !target.empty() && !revision.empty() && !hints.empty()) return import_hints(target, revision, hints);
  if (sub == "convert-audio" && !target.empty() && !out.empty()) {
    const bool cdda = audio_format == "cdda";
    std::vector<std::uint8_t> bytes;
    if (!read_all(target, cdda ? mod::kMaxDiscPayloadBytes + 44U : mod::kMaxArchiveBytes, bytes)) return refuse({"E_ARCHIVE_ENTRY", "the audio file cannot be read"});
    const mod::Wav w = mod::parse_wav_pcm_s16le(bytes);
    if (!w.ok) return refuse({"E_FIELD_VALUE", w.error});
    if (cdda) {   // ADR 0330: the data chunk, byte for byte; nothing is resampled, mixed, padded or trimmed
      const mod::CddaSamples converted = mod::convert_cdda(w);
      if (!converted.ok) return refuse({"E_FIELD_VALUE", converted.error});
      if (!write_atomic(out, converted.bytes)) return refuse({"E_ARCHIVE_ENTRY", "the converted audio cannot be written"});
      std::cout << "{\"ok\":true,\"target\":\"cdda\",\"sample_rate\":44100,\"frames\":" << w.frames << ",\"sectors\":" << converted.sectors << ",\"output_sha256\":\"" << sha256_hex(converted.bytes) << "\"}\n";
      return 0;
    }
    if (bytes.size() > mod::kMaxAssetBytes) return refuse({"E_PAYLOAD_CAP", "the audio file exceeds the asset size limit"});
    const std::vector<std::uint8_t> raw = mod::convert_pcm_u8_mono(w);
    if (!write_atomic(out, raw)) return refuse({"E_ARCHIVE_ENTRY", "the converted audio cannot be written"});
    std::cout << "{\"ok\":true,\"target\":\"u8-mono\",\"sample_rate\":" << w.sample_rate << ",\"frames\":" << w.frames << ",\"output_sha256\":\"" << sha256_hex(raw) << "\"}\n";
    return 0;
  }
  return usage();
}
