// See sega_cd_mod.hpp.
#include "sega_cd_mod.hpp"

#include "luau_build.hpp"
#include "segarecomp/luau_api.hpp"
#include "segarecomp/machine/sega_cd/boot_contract.hpp"
#include "segarecomp/mod.hpp"
#include "segarecomp/mod_disc.hpp"
#include "segarecomp/mod_set.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>

namespace segarecomp_cli {

namespace {

namespace fs = std::filesystem;
using namespace segarecomp;

// SegaCdSpace ids (platforms/sega-cd/sdk/segarecomp_mod_scd.h).
constexpr std::pair<std::string_view, unsigned> kSpaces[] = {{"main.work_ram", 1U}, {"main.word_ram", 2U}, {"sub.prg_ram", 3U}, {"gate.comm", 4U}, {"sub.word_ram", 5U}};
unsigned space_id(std::string_view name) {
  for (const auto &[n, id] : kSpaces)
    if (n == name) return id;
  return 0U;
}

bool write_file(const fs::path &path, const char *data, std::size_t size) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(data, static_cast<std::streamsize>(size));
  out.close();
  return static_cast<bool>(out);
}

}  // namespace

std::string scheduled_audio_rows(const segarecomp::mod::Manifest &manifest, const std::vector<std::string> &granted, const std::string &prefix, unsigned space) {
  const mod::Adapter *adapter = mod::find_adapter(manifest.platform);
  const auto has = [&](const char *name) { return std::find(granted.begin(), granted.end(), name) != granted.end(); };
  std::ostringstream names, rows;
  std::size_t count = 0;
  for (const mod::Mapping &mapping : manifest.mappings) {
    const bool command = mapping.kind == "command" && has("audio.command.send"), event = mapping.kind == "event" && has("audio.event.read");
    if ((!command && !event) || adapter == nullptr || !mod::audio_mapping_servable(*adapter, mapping)) continue;   // an unservable mapping must never reach the runtime
    for (const auto &value : mapping.values) {   // names are validated manifest tokens
      ++count;
      names << "\n  {\"" << mapping.id << "\", \"" << value.first << "\"},";
      rows << "\n  {" << (command ? 1 : 2) << "UL, " << space << "UL, " << mapping.offset << "UL, " << mapping.width << "UL, " << value.second << "UL},";
    }
  }
  std::ostringstream c;
  c << "const unsigned long " << prefix << "_audio_count = " << count << "UL;\nconst char *const " << prefix << "_audio_names[][2] = {" << names.str() << "\n  {0, 0}};\n";
  c << "const unsigned long " << prefix << "_audio_rows[][5] = {" << rows.str() << "\n  {0, 0, 0, 0, 0}};\n"; /* kind, space, offset, width, value */
  return c.str();
}

ScdModBuild prepare_scd_mod(const ScdModOptions &o) {
  ScdModBuild b;
  const auto fail = [&b](std::string cls, std::string message) { b.ok = false; b.cls = std::move(cls); b.message = std::move(message); return std::move(b); };
  const mod::Package package = mod::read_package_file(o.package);
  if (!package.ok) return fail(package.rejection.code, "the mod package is not valid: " + package.rejection.message);
  if (package.identity != o.identity) return fail("E_APPROVAL_MISMATCH", "the mod package is not the one that was approved");
  if (const auto r = mod::check_standalone(package.manifest)) return fail(r->code, r->message);
  if (const auto r = luau::scd_scheduled_support(package)) return fail(r->code, r->message);
  // The package's own target, as far as this internal step can judge it (`mod disc-build` is the supported route and proves the whole edit plan): a package without disc writes runs on its declared disc
  // only, one with disc writes never on the unpatched original, and a BIOS named by digest must be that one.
  const mod::DiscOpened disc = mod::open_disc(o.cue);
  if (!disc.disc) return fail(disc.rejection.code, disc.rejection.message);
  const bool writes_disc = std::any_of(package.manifest.payloads.begin(), package.manifest.payloads.end(), [](const mod::Payload &p) { return mod::is_disc_kind(p.kind) || p.kind == "guest-asm"; });
  if (writes_disc == (disc.disc->identity() == package.manifest.disc_identity))
    return fail("E_DISC_IDENTITY", writes_disc ? "the package edits the disc; this is the unpatched original (use `mod disc-build`)" : "the disc is not the disc the package declares");
  if (o.native_firmware) {
    if (const auto r = segarecomp::machine::sega_cd::check_mod_native_firmware(package.manifest, *disc.disc, o.firmware_profile)) return fail(r->code, r->message);
  } else if (package.manifest.bios_requirement == "digest") {
    std::ifstream in(o.bios, std::ios::binary);
    const std::vector<std::uint8_t> bios((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (std::find(package.manifest.bios_sha256s.begin(), package.manifest.bios_sha256s.end(), sha256_hex(bios)) == package.manifest.bios_sha256s.end())
      return fail("E_DISC_BIOS", "the BIOS image is not one of the digests the mod requires");
  }
  bool native = false;
  for (const mod::Payload &p : package.manifest.payloads) native = native || p.kind == "native-c11";
  const std::vector<mod::MemoryRange> ranges = mod::memory_for_revision(package.manifest, "");
  const luau::HostConfig host = luau::scd_scheduled_host_config(package.manifest);
  const auto granted = [&](const std::string &name) { return std::find(host.capabilities.begin(), host.capabilities.end(), name) != host.capabilities.end(); };
  unsigned long spaces_read = 0, spaces_write = 0;
  for (const auto &[space, id] : kSpaces) {   // each space has its own capability; scd_scheduled_support already requires a range behind every one
    if (granted("memory.read." + std::string(space))) spaces_read |= 1UL << id;
    if (granted("memory.write." + std::string(space))) spaces_write |= 1UL << id;
  }
  LuauBuild compiled;
  if (!native) {
    if (const auto issues = luau::analyze_mod(package); !issues.empty()) return fail(issues.front().cls, "the Luau scripts use the API wrongly: " + issues.front().where.text());
    std::ifstream in(o.package, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    compiled = build_luau(package, bytes);
    if (!compiled.ok) return fail(compiled.rejection.code, "the Luau scripts do not compile: " + compiled.rejection.message);
  }
  std::string names;
  unsigned long long required[2] = {0, 0}, optional[2] = {0, 0};
  for (const std::string &name : host.capabilities) {
    const mod::CapabilityInfo *info = mod::find_capability(name);
    if (info == nullptr) return fail("E_CAPABILITY_UNKNOWN", name);
    names += (names.empty() ? "" : ",") + name;
    const bool is_required = std::find(package.manifest.capabilities.begin(), package.manifest.capabilities.end(), name) != package.manifest.capabilities.end();
    (is_required ? required : optional)[info->id / 64U] |= 1ULL << (info->id % 64U);
  }
  const fs::path dir = o.output / "scd-mod";
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir / "src", ec);
  if (ec) return fail("E_ARTIFACT_WRITE", "the mod artifact folder cannot be created");
  if (native)
    for (const auto &payload : package.manifest.payloads) {   // staged under the package path, private to this build
      if (payload.kind != "native-c11") continue;
      const auto found = package.files.find(payload.path);
      if (found == package.files.end() || payload.path.empty() || payload.path.front() == '/' || payload.path.find("..") != std::string::npos)
        return fail("E_ARCHIVE_PATH", "a native source of the package is missing or has an unsafe path");
      const fs::path at = dir / "src" / payload.path;
      fs::create_directories(at.parent_path(), ec);
      if (ec || !write_file(at, reinterpret_cast<const char *>(found->second.data()), found->second.size())) return fail("E_ARTIFACT_WRITE", "the native sources could not be staged");
      b.staged.emplace_back(at, sha256_hex(found->second));
    }

  std::ostringstream c;
  c << "/* GENERATED by `segarecomp sega-cd build --mod-package` (ADR 0329) from a verified Sega CD mod package; do not edit. */\n#include <stdint.h>\n\n";
  c << "const char segarecomp_scd_mod_identity[] = \"" << o.identity << "\";\nconst char segarecomp_scd_mod_id[] = \"" << package.manifest.id << "\";\n";
  c << "const char segarecomp_scd_mod_capabilities[] = \"" << names << "\";\n";
  c << "const unsigned long long segarecomp_scd_mod_caps_required[2] = {" << required[0] << "ULL, " << required[1] << "ULL}, segarecomp_scd_mod_caps_optional[2] = {" << optional[0] << "ULL, " << optional[1] << "ULL};\n";
  c << "const unsigned long segarecomp_scd_mod_spaces_read = " << spaces_read << "UL, segarecomp_scd_mod_spaces_write = " << spaces_write << "UL;\n";
  c << "const unsigned long segarecomp_scd_mod_state_schema = " << package.manifest.state_schema << "UL;\n";
  c << "const unsigned long segarecomp_scd_mod_range_count = " << ranges.size() << "UL;\nconst unsigned long segarecomp_scd_mod_ranges[][4] = {";
  for (const auto &r : ranges) c << "\n  {" << space_id(r.space) << "UL, " << r.offset << "UL, " << r.length << "UL, " << (r.access == "read" ? 1 : r.access == "write" ? 2 : 3) << "UL},";
  c << "\n  {0, 0, 0, 0}};\n";
  c << scheduled_audio_rows(package.manifest, host.capabilities, "segarecomp_scd_mod", space_id("main.work_ram"));
  if (native) {   // a native provider is called in every phase (it switches on host->phase)
    c << "uint32_t segarecomp_scd_mod_phase_mask(void) { return (1U << 1) | (1U << 2) | (1U << 3) | (1U << 4) | (1U << 7) | (1U << 8); }\nint segarecomp_scd_mod_nondeterministic(void) { return 0; }\n";
  } else {
    const std::vector<std::uint8_t> stored = compiled.compiled.serialize();
    c << "const unsigned long segarecomp_luau_artifact_size = " << stored.size() << "UL;\nconst unsigned char segarecomp_luau_artifact[] = {";
    for (std::size_t i = 0; i < stored.size(); ++i) c << (i % 24 == 0 ? "\n  " : "") << static_cast<unsigned>(stored[i]) << ",";
    c << "0};\nconst char segarecomp_luau_bytecode_digest[] = \"" << compiled.compiled.digest() << "\";\n";
    c << "const unsigned long segarecomp_luau_memory_bytes = " << package.manifest.luau_memory_bytes << "UL, segarecomp_luau_budget_units = " << package.manifest.luau_budget_units << "UL;\n";
  }
  const std::string artifact = c.str();
  if (!write_file(dir / "scd_mod_artifact.c", artifact.data(), artifact.size())) return fail("E_ARTIFACT_WRITE", "the mod artifact cannot be written");

  const fs::path &rt = o.runtime_dir;
  const fs::path mod_dir = rt / "platforms/sega-cd/mod", sdk = rt / "platforms/sega-cd/sdk", core_sdk = rt / "platforms/sdk", genesis_sdk = rt / "platforms/genesis/sdk";
  // SEG-148-T015: a mod granted a presentation capability draws through the shared Genesis VDP presentation adapter (scd_mod_render.cpp); every other mod program links none of it.
  const bool draws = granted("overlay.rgba") || granted("scenery.words") || granted("frame.vdp");
  b.c_flags = {"-DSEGARECOMP_SCD_MOD=1", "-I" + mod_dir.string(), "-I" + (rt / "platforms/sega-cd/viewer").string(), "-I" + sdk.string(), "-I" + core_sdk.string(), "-I" + genesis_sdk.string(), "-I" + (rt / "libs/viewer/include").string()};
  if (draws) b.c_flags.push_back("-DSEGARECOMP_SCD_MOD_RENDER=1");
  b.c_sources = {mod_dir / "scd_mod_scheduler.c", mod_dir / "scd_mod_host.c"};
  b.codec_sources = {rt / "platforms/sega-cd/viewer/scd_snapshot.c", rt / "platforms/genesis/runtime/genesis_snapshot.c"};

  const auto c_command = [&](const std::vector<std::string> &flags) {
    std::vector<std::string> v{o.cc};
    v.insert(v.end(), o.cc_args.begin(), o.cc_args.end());
    v.insert(v.end(), {"-std=c11", "-w", "-O" + o.optimize});
    v.insert(v.end(), flags.begin(), flags.end());
    return v;
  };
  b.units.push_back({dir / "scd_mod_artifact.c", c_command({}), {}});
  if (native) {   // the SAME host-owned flags `mod check` / `mod build` validate with, the Sega CD target defines, the SDK headers and the package's own tree only
    std::vector<std::string> isolated{o.cc};
    isolated.insert(isolated.end(), o.cc_args.begin(), o.cc_args.end());
    for (const std::string_view flag : mod::kNativeCompileFlags)
      if (flag != "-c") isolated.emplace_back(flag);
    isolated.insert(isolated.end(), {"-O" + o.optimize, "-DSEGA_MOD_TARGET_PLATFORM=3", "-DSEGA_MOD_TARGET_ABI_MAJOR=2U", "-DSEGA_MOD_TARGET_ABI_MINOR=" + std::to_string(package.manifest.abi_minor) + "U", "-I", sdk.string(),
                                     "-I", core_sdk.string(), "-I", genesis_sdk.string(), "-I", (dir / "src").string()});   // SEG-148-T015: the Sega CD header includes the shared Genesis VDP types
    for (const auto &[path, digest] : b.staged)
      if (path.extension() == ".c") b.units.push_back({path, isolated, digest});
    if (draws) {   // the adapter (C++20), the overlay rules and rasterizer it shares with every Genesis mod program (luau_api.cpp, no VM), the font they draw with and the virtual-sprite compositor of the headless target
      b.cxx = true;
      const fs::path luau = rt / "third_party" / "luau", lhost = rt / "libs" / "luau_host" / "src", media = rt / "libs" / "media";
      std::vector<std::string> flags{o.cxx};
      flags.insert(flags.end(), o.cxx_args.begin(), o.cxx_args.end());
      flags.insert(flags.end(), {"-std=c++20", "-fexceptions", "-frtti", "-w", "-O" + o.optimize, "-DSEGARECOMP_LUAU_CODEGEN=0", "-DSEGARECOMP_LUAU_PIN=\"" + std::string(luau::compiler_pin()) + "\"",
                                 "-I", (luau / "Common" / "include").string(), "-I", (luau / "Ast" / "include").string(), "-I", (luau / "Bytecode" / "include").string(), "-I", (luau / "Compiler" / "include").string(),
                                 "-I", (luau / "VM" / "include").string(), "-I", (rt / "libs" / "luau_host" / "include").string(), "-I", lhost.string(), "-I", (media / "include").string(),
                                 "-I", (rt / "libs" / "core" / "include").string(), "-I", (rt / "libs" / "viewer" / "include").string(), "-I", sdk.string(), "-I", core_sdk.string(), "-I", genesis_sdk.string(),
                                 "-I", mod_dir.string(), "-I", (rt / "platforms" / "sega-cd" / "runtime").string(), "-I", (rt / "platforms" / "genesis" / "runtime").string(),
                                 "-I", (rt / "platforms" / "genesis" / "viewer").string(), "-I", (rt / "libs" / "codegen" / "c11" / "include").string()});
      b.units.push_back({mod_dir / "scd_mod_render.cpp", flags, {}});
      for (const char *name : {"luau_api.cpp"}) b.units.push_back({lhost / name, flags, {}});
      b.units.push_back({media / "src" / "sha256.cpp", flags, {}});
      for (const char *name : {"sv_font.c", "sv_font_data.c"}) b.units.push_back({rt / "libs" / "viewer" / "src" / name, c_command({"-I" + (rt / "libs/viewer/include").string(), "-I" + (rt / "libs/viewer/src").string()}), {}, true});
      b.units.push_back({rt / "platforms" / "genesis" / "runtime" / "virtual_sprite.c", c_command({"-I" + (rt / "platforms/genesis/runtime").string(), "-I" + genesis_sdk.string(), "-I" + (rt / "libs/codegen/c11/include").string()}), {}, true});
    }
  } else {   // the Luau VM, its host API, the phase adapter and the Sega CD provider: C++20 with exceptions
    b.luau = true;
    b.cxx = true;
    const fs::path luau = rt / "third_party" / "luau", lhost = rt / "libs" / "luau_host" / "src", media = rt / "libs" / "media";
    std::vector<std::string> flags{o.cxx};
    flags.insert(flags.end(), o.cxx_args.begin(), o.cxx_args.end());
    flags.insert(flags.end(), {"-std=c++20", "-fexceptions", "-frtti", "-w", "-O" + o.optimize, "-DSEGARECOMP_LUAU_CODEGEN=0", "-DSEGARECOMP_LUAU_PIN=\"" + std::string(luau::compiler_pin()) + "\"",
                               "-I", (luau / "Common" / "include").string(), "-I", (luau / "Ast" / "include").string(), "-I", (luau / "Bytecode" / "include").string(), "-I", (luau / "Compiler" / "include").string(),
                               "-I", (luau / "VM" / "include").string(), "-I", (rt / "libs" / "luau_host" / "include").string(), "-I", lhost.string(), "-I", (media / "include").string(),
                               "-I", (rt / "libs" / "core" / "include").string(), "-I", (rt / "libs" / "viewer" / "include").string(), "-I", (rt / "libs" / "viewer" / "src").string(),
                               "-I", sdk.string(), "-I", core_sdk.string(),
                               "-I", (rt / "platforms" / "genesis" / "sdk").string()});   // the shared phase adapter also knows the Genesis feature table (its audio services)
    std::vector<std::string> vm_flags = flags;
    vm_flags.insert(vm_flags.end(), {"-I", (luau / "VM" / "src").string(), "-I", (luau / "Bytecode" / "src").string()});
    std::vector<fs::path> vm_sources;
    for (const auto &entry : fs::directory_iterator(luau / "VM" / "src", ec)) {
      const std::string name = entry.path().filename().string();
      if (entry.path().extension() == ".cpp" && name != "linit.cpp" && name != "loslib.cpp" && name != "ldblib.cpp" && name != "lcorolib.cpp") vm_sources.push_back(entry.path());   // the libraries the policy does not allow are not compiled
    }
    if (ec || vm_sources.empty()) return fail("E_RUNTIME_MISSING", "the Luau VM sources are missing from the runtime folder");
    std::sort(vm_sources.begin(), vm_sources.end());
    for (const fs::path &source : vm_sources) b.units.push_back({source, vm_flags, {}});
    for (const char *name : {"luau_vm.cpp", "luau_api.cpp", "luau_stored.cpp", "luau_phase_provider.cpp"}) b.units.push_back({lhost / name, flags, {}});
    for (const char *name : {"sha256.cpp", "mod_adapter.cpp"}) b.units.push_back({media / "src" / name, flags, {}});
    for (const char *name : {"sv_font.c", "sv_font_data.c"}) b.units.push_back({rt / "libs" / "viewer" / "src" / name, c_command({"-I" + (rt / "libs/viewer/include").string(), "-I" + (rt / "libs/viewer/src").string()}), {}, true});
    b.units.push_back({mod_dir / "scd_mod_luau.cpp", flags, {}});
  }
  b.geometry_declaration = mod::geometry_declaration_text(package.manifest);   // from the same verified manifest as the provider (ADR 0302: canonical ratios, tokens and components only)
  b.status_json = "{\"package_identity\":\"" + o.identity + "\",\"runtime\":\"" + (native ? "native-c11" : "luau-source") + "\",\"capabilities\":\"" + names + "\"" +
                  (native ? std::string(",\"abi\":2") : ",\"bytecode_digest\":\"" + compiled.compiled.digest() + "\",\"compiler\":\"luau-" + std::string(luau::compiler_pin()) + "\"") +
                  (b.geometry_declaration.empty() ? std::string() : ",\"geometry_declaration\":\"" + b.geometry_declaration + "\"") + "}";
  b.ok = true;
  return b;
}

}  // namespace segarecomp_cli
