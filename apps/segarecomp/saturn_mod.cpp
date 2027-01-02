// See saturn_mod.hpp.
#include "saturn_mod.hpp"

#include "luau_build.hpp"
#include "segarecomp/luau_api.hpp"
#include "segarecomp/mod.hpp"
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

constexpr std::pair<std::string_view, unsigned> kSpaces[] = {{"sh2.high_ram", 1U}, {"sh2.low_ram", 2U}};   // SegaSaturnSpace
unsigned space_id(std::string_view name) {
  for (const auto &[n, id] : kSpaces)
    if (n == name) return id;
  return 0U;
}

bool write_file(const fs::path &path, const void *data, std::size_t size) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
  out.close();
  return static_cast<bool>(out);
}

}  // namespace

SaturnModSet open_saturn_mods(const std::vector<SaturnModFile> &files, const std::string &disc, const std::string &firmware) {
  SaturnModSet set;
  const auto refuse = [&set](std::string cls, std::string message) {
    set.cls = std::move(cls), set.message = std::move(message);
    return std::move(set);
  };
  for (const SaturnModFile &file : files) {
    mod::Package p = mod::read_package_file(file.package);
    if (!p.ok) return refuse(p.rejection.code, "the mod package is not valid: " + p.rejection.message);
    const mod::Manifest &m = p.manifest;
    const std::string who = files.size() > 1 ? "\"" + m.id + "\": " : std::string();
    if (p.identity != file.identity) return refuse("E_APPROVAL_MISMATCH", who + "the mod package is not the one that was approved");
    if (const auto r = luau::saturn_scheduled_support(p)) return refuse(r->code, who + r->message);
    if (m.disc_identity != disc) return refuse("E_DISC_IDENTITY", who + "the mod is for another disc");
    if (m.bios_requirement != "digest") return refuse("E_DISC_BIOS", who + "a Saturn mod names the BIOS by its digest");
    if (std::find(m.bios_sha256s.begin(), m.bios_sha256s.end(), firmware) == m.bios_sha256s.end()) return refuse("E_DISC_BIOS", who + "the BIOS is not one of those the mod names");
    if (std::any_of(m.payloads.begin(), m.payloads.end(), [](const mod::Payload &q) { return q.kind == "native-c11" || q.kind == "luau-source"; })) {
      if (set.runtime) return refuse("E_SET_RUNTIME", "the mods \"" + set.members[*set.runtime].manifest.id + "\" and \"" + m.id + "\" both run while the game does; a Saturn program runs one such mod");
      set.runtime = set.members.size();
    }
    set.members.push_back(std::move(p));
  }
  std::vector<const mod::Manifest *> manifests;
  for (const auto &p : set.members) manifests.push_back(&p.manifest);
  if (!manifests.empty())
    if (const auto violations = mod::check_set_relations(manifests); !violations.empty()) return refuse(violations.front().code, violations.front().message);
  return set;
}

SaturnModBuild prepare_saturn_mod(const SaturnModOptions &o) {
  SaturnModBuild b;
  const auto fail = [&b](std::string cls, std::string message) { b.ok = false; b.cls = std::move(cls); b.message = std::move(message); return std::move(b); };
  const mod::Package package = mod::read_package_file(o.package);
  if (!package.ok) return fail(package.rejection.code, "the mod package is not valid: " + package.rejection.message);
  const mod::Manifest &m = package.manifest;
  if (package.identity != o.identity) return fail("E_APPROVAL_MISMATCH", "the mod package is not the one that was approved");
  const bool native = std::any_of(m.payloads.begin(), m.payloads.end(), [](const mod::Payload &p) { return p.kind == "native-c11"; });
  const luau::HostConfig host = luau::saturn_scheduled_host_config(m);
  const auto granted = [&](const std::string &name) { return std::find(host.capabilities.begin(), host.capabilities.end(), name) != host.capabilities.end(); };
  LuauBuild compiled;
  if (!native) {
    if (const auto issues = luau::analyze_mod(package); !issues.empty()) return fail(issues.front().cls, "the Luau scripts use the API wrongly: " + issues.front().where.text());
    std::ifstream in(o.package, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    compiled = build_luau(package, bytes);
    if (!compiled.ok) return fail(compiled.rejection.code, "the Luau scripts do not compile: " + compiled.rejection.message);
  }

  std::error_code ec;
  fs::remove_all(o.output, ec);
  fs::create_directories(o.output / "src", ec);
  if (ec) return fail("E_ARTIFACT_WRITE", "the mod's build folder cannot be created");
  const fs::path &rt = o.runtime_dir;
  const std::string sdk = (rt / "platforms/saturn/sdk").string(), core_sdk = (rt / "platforms/sdk").string();

  // The images, one file: platforms/saturn/mod/mods.hpp describes it.
  std::string images_digest;
  if (granted("drawing.edit")) {
    std::vector<const mod::Payload *> images;
    for (const mod::Payload &p : m.payloads)
      if (p.kind == "asset") images.push_back(&p);
    if (!images.empty()) {
      std::vector<std::uint8_t> all{'S', 'I', 'M', '1'};
      const auto word = [&all](std::size_t v) {
        for (unsigned i = 0; i < 4; ++i) all.push_back(static_cast<std::uint8_t>(v >> (8U * i)));
      };
      word(images.size());
      for (const mod::Payload *p : images) word(p->path.size()), word(p->width), word(p->height);
      for (const mod::Payload *p : images) all.insert(all.end(), p->path.begin(), p->path.end());
      for (const mod::Payload *p : images) {
        const auto found = package.files.find(p->path);
        if (found == package.files.end() || found->second.size() != std::size_t{p->width} * p->height * 4U) return fail("E_ASSET_CORRUPT", "the image " + p->path + " is not width x height x 4 bytes");
        all.insert(all.end(), found->second.begin(), found->second.end());
      }
      images_digest = sha256_hex(all);
      b.images = o.output / "disc.images";
      if (!write_file(b.images, all.data(), all.size())) return fail("E_ARTIFACT_WRITE", "the mod's images cannot be written");
    }
  }

  std::string names;
  unsigned long long required[2] = {0, 0}, optional[2] = {0, 0};
  for (const std::string &name : host.capabilities) {
    const mod::CapabilityInfo *info = mod::find_capability(name);
    if (info == nullptr) return fail("E_CAPABILITY_UNKNOWN", name);
    names += (names.empty() ? "" : ",") + name;
    const bool is_required = std::find(m.capabilities.begin(), m.capabilities.end(), name) != m.capabilities.end();
    (is_required ? required : optional)[info->id / 64U] |= 1ULL << (info->id % 64U);
  }
  unsigned long reads = 0, writes = 0;
  for (const auto &[space, id] : kSpaces) {
    if (granted("memory.read." + std::string(space))) reads |= 1UL << id;
    if (granted("memory.write." + std::string(space))) writes |= 1UL << id;
  }
  const std::vector<mod::MemoryRange> ranges = mod::memory_for_revision(m, "");
  std::ostringstream c;
  c << "/* GENERATED by `segarecomp saturn build --mod-package` (ADR 0403) from a verified mod package; do not edit. */\n#include <stdint.h>\n\n";
  c << "const char sat_mod_identity[] = \"" << o.identity << "\", sat_mod_id[] = \"" << m.id << "\";\n";
  c << "const char sat_mod_capabilities[] = \"" << names << "\", sat_mod_images_digest[] = \"" << images_digest << "\";\n";
  c << "const uint64_t sat_mod_required[2] = {" << required[0] << "ULL, " << required[1] << "ULL}, sat_mod_optional[2] = {" << optional[0] << "ULL, " << optional[1] << "ULL};\n";
  c << "const uint32_t sat_mod_reads = " << reads << "U, sat_mod_writes = " << writes << "U;\n";
  c << "const uint32_t sat_mod_state_schema = " << m.state_schema << "U, sat_mod_range_count = " << ranges.size() << "U;\nconst uint32_t sat_mod_ranges[][4] = {";
  for (const auto &r : ranges) c << "{" << space_id(r.space) << "U, " << r.offset << "U, " << r.length << "U, " << (r.access == "read" ? 1 : r.access == "write" ? 2 : 3) << "U}, ";
  c << "{0, 0, 0, 0}};\nconst uint8_t sat_mod_disc[32] = {";
  for (std::size_t i = 0; i < 64; i += 2) c << "0x" << o.disc.substr(i, 2) << (i == 62 ? "};\n" : ", ");
  if (native) {   // a native provider is called in every phase (it switches on host->phase)
    c << "uint32_t sat_mod_phases(void) { return (1U << 1) | (1U << 2) | (1U << 3) | (1U << 4) | (1U << 7) | (1U << 8); }\n";
  } else {
    const std::vector<std::uint8_t> stored = compiled.compiled.serialize();
    c << "const unsigned long segarecomp_luau_artifact_size = " << stored.size() << "UL;\nconst unsigned char segarecomp_luau_artifact[] = {";
    for (std::size_t i = 0; i < stored.size(); ++i) c << (i % 24 == 0 ? "\n  " : "") << static_cast<unsigned>(stored[i]) << ",";
    c << "0};\nconst char segarecomp_luau_bytecode_digest[] = \"" << compiled.compiled.digest() << "\";\n";
    c << "const unsigned long segarecomp_luau_memory_bytes = " << m.luau_memory_bytes << "UL, segarecomp_luau_budget_units = " << m.luau_budget_units << "UL;\n";
  }
  const std::string artifact = c.str();
  if (!write_file(o.output / "sat_mod_artifact.c", artifact.data(), artifact.size())) return fail("E_ARTIFACT_WRITE", "the mod's constants cannot be written");
  b.units.push_back({o.output / "sat_mod_artifact.c", {}});

  const fs::path mod_dir = rt / "platforms/saturn/mod";
  b.units.push_back({mod_dir / "sat_mod.c", {"-I" + sdk, "-I" + core_sdk}});
  if (native) {
    for (const mod::Payload &p : m.payloads) {   // staged under the package's own paths, private to this build
      if (p.kind != "native-c11") continue;
      const auto found = package.files.find(p.path);
      if (found == package.files.end() || p.path.empty() || p.path.front() == '/' || p.path.find("..") != std::string::npos) return fail("E_ARCHIVE_PATH", "a native source of the package is missing or has an unsafe path");
      const fs::path at = o.output / "src" / p.path;
      fs::create_directories(at.parent_path(), ec);
      if (ec || !write_file(at, found->second.data(), found->second.size())) return fail("E_ARTIFACT_WRITE", "the native sources cannot be stored");
      if (at.extension() != ".c") continue;
      std::vector<std::string> flags;
      for (const std::string_view flag : mod::kNativeCompileFlags)
        if (flag != "-c") flags.emplace_back(flag);
      flags.insert(flags.end(), {"-DSEGA_MOD_TARGET_PLATFORM=4", "-DSEGA_MOD_TARGET_ABI_MAJOR=2U", "-DSEGA_MOD_TARGET_ABI_MINOR=" + std::to_string(m.abi_minor) + "U", "-I" + sdk, "-I" + core_sdk,
                                 "-I" + (o.output / "src").string()});
      b.units.push_back({at, flags, true});
    }
  } else {   // the Luau VM, its host API, the phase adapter and the Saturn provider
    const fs::path luau = rt / "third_party/luau", lhost = rt / "libs/luau_host/src", media = rt / "libs/media", viewer = rt / "libs/viewer";
    std::vector<std::string> flags{"-fexceptions", "-frtti", "-DSEGARECOMP_LUAU_CODEGEN=0", "-DSEGARECOMP_LUAU_PIN=\"" + std::string(luau::compiler_pin()) + "\""};
    for (const fs::path &dir : {luau / "Common/include", luau / "Ast/include", luau / "Bytecode/include", luau / "Compiler/include", luau / "VM/include", rt / "libs/luau_host/include", lhost, media / "include",
                                rt / "libs/core/include", viewer / "include", viewer / "src", fs::path(sdk), fs::path(core_sdk), rt / "platforms/genesis/sdk"})   // the shared phase adapter also knows the Genesis feature table
      flags.push_back("-I" + dir.string());
    std::vector<std::string> vm_flags = flags;
    vm_flags.push_back("-I" + (luau / "VM/src").string());
    vm_flags.push_back("-I" + (luau / "Bytecode/src").string());
    std::vector<fs::path> vm;
    for (const auto &entry : fs::directory_iterator(luau / "VM/src", ec)) {
      const std::string name = entry.path().filename().string();
      if (entry.path().extension() == ".cpp" && name != "linit.cpp" && name != "loslib.cpp" && name != "ldblib.cpp" && name != "lcorolib.cpp") vm.push_back(entry.path());   // the libraries the policy does not allow are not compiled
    }
    if (ec || vm.empty()) return fail("E_RUNTIME_MISSING", "the Luau VM sources are missing from the runtime folder");
    std::sort(vm.begin(), vm.end());
    for (const fs::path &source : vm) b.units.push_back({source, vm_flags});
    for (const char *name : {"luau_vm.cpp", "luau_api.cpp", "luau_stored.cpp", "luau_phase_provider.cpp"}) b.units.push_back({lhost / name, flags});
    b.units.push_back({media / "src/mod_adapter.cpp", flags});
    b.units.push_back({mod_dir / "sat_mod_luau.cpp", flags});
  }
  b.status_json = "{\"package_identity\":\"" + o.identity + "\",\"id\":\"" + m.id + "\",\"runtime\":\"" + (native ? "native-c11" : "luau-source") + "\",\"capabilities\":\"" + names + "\"" + (native ? std::string() : ",\"bytecode_digest\":\"" + compiled.compiled.digest() + "\"") + "}";
  b.ok = true;
  return b;
}

}  // namespace segarecomp_cli
