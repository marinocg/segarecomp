#include "patch_library.hpp"
#include "private_file.hpp"
#include "recomp_maps.hpp"

#include "segarecomp/luau_api.hpp"
#include "segarecomp/machine/master_system/z80_guest_admission.hpp"
#include "segarecomp/machine/sega_cd/boot_contract.hpp"
#include "segarecomp/mod.hpp"
#include "segarecomp/mod_disc.hpp"
#include "segarecomp/mod_set.hpp"
#include "segarecomp/sha256.hpp"

#include <map>
#include <algorithm>
#include <fstream>
#include <system_error>

namespace fs = std::filesystem;

namespace launcher {

namespace {

bool read_bounded(const fs::path &path, std::size_t limit, std::vector<std::uint8_t> &bytes, std::string &error) {
  std::error_code ec;
  if (!fs::is_regular_file(path, ec)) { error = "the file is not a regular file"; return false; }   // user-chosen inputs may be reached through a link; what is read is what is verified
  const std::uintmax_t size = fs::file_size(path, ec);
  if (ec || size > limit) { error = "the file is larger than allowed"; return false; }
  bytes.resize(static_cast<std::size_t>(size));
  std::ifstream in(path, std::ios::binary);
  if (!in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) { error = "the file cannot be read"; return false; }
  return true;
}

std::string refusal_for(const std::string &error) { return "This patch cannot be installed: " + error + "."; }

bool has_runtime_payload(const segarecomp::mod::Manifest &m) {
  return std::any_of(m.payloads.begin(), m.payloads.end(), [](const segarecomp::mod::Payload &p) { return p.kind == "native-c11" || p.kind == "luau-source"; });
}

std::string short_digest(const std::string &digest) { return digest.size() > 12U ? digest.substr(0, 12) + "..." : digest; }

fs::path utf8_path(const std::string &text) { return fs::path(std::u8string(reinterpret_cast<const char8_t *>(text.c_str()))); }

// SEG-148-T016: the Sega CD branch of the one verification routine. The launcher adds no rule: support, the BIOS requirement and the edit plan are the checks `segarecomp mod disc-build` makes, here
// made before anything is installed, so an incompatible package is refused with its reason instead of failing a long build. Code eligibility is proven only by the build itself (ADR 0328).
void verify_disc_mod(const LibraryEntry &entry, const segarecomp::mod::Package &mp, const fs::path &cue, PatchPreview &out) {
  const segarecomp::mod::Manifest &m = mp.manifest;
  const char *const wrong_disc = "This mod was made for a different disc or revision. It is only applied to the exact original disc it was made for, never to a similar one.";
  if (entry.sega_cd.native() && !segarecomp::machine::sega_cd::mod_declares_native_firmware(m)) { out.error = scd::message(scd::Refusal::native_mod_unsupported); return; }
  if (!entry.sega_cd.disc_identity.empty() && entry.sega_cd.disc_identity != m.disc_identity) { out.error = wrong_disc; return; }   // a measured identity already answers; nothing is hashed again
  if (const auto r = segarecomp::mod::check_standalone(m)) { out.error = refusal_for(r->message); return; }
  if (has_runtime_payload(m))
    if (const auto r = segarecomp::luau::scd_scheduled_support(mp)) { out.error = refusal_for(r->message); return; }
  const scd::Digest sheet = scd::hash_file(cue, scd::max_cue_bytes);
  if (!sheet.ok) { out.error = "The original disc is needed to verify the mod, and its CUE file cannot be read."; return; }
  if (sheet.sha256 != entry.sega_cd.cue_sha256) { out.error = "The disc at its recorded location is no longer the original disc in the library; the mod was not verified."; return; }
  const segarecomp::mod::DiscOpened disc = segarecomp::mod::open_disc(cue);
  if (!disc.disc) { out.error = "The original disc is needed to verify the mod, and it cannot be read (" + disc.rejection.message + ")."; return; }
  out.disc_identity = disc.disc->identity();
  if (out.disc_identity != m.disc_identity) {
    out.error = entry.sega_cd.disc_identity.empty() ? wrong_disc : "The disc at its recorded location is no longer the original disc in the library; the mod was not verified.";
    return;
  }
  if (entry.sega_cd.native()) {   // SEG-154 (ADR 0373): no BIOS image exists to compare; the package and the disc's region decide
    if (const auto r = segarecomp::machine::sega_cd::check_mod_native_firmware(m, *disc.disc)) { out.error = refusal_for(r->message); return; }
  } else {
    std::vector<std::uint8_t> bios;
    std::string error;
    if (!read_bounded(utf8_path(entry.sega_cd.bios_path), scd::max_bios_bytes, bios, error)) { out.error = "The game's BIOS is needed to verify the mod, and it cannot be read (" + error + ")."; return; }
    if (segarecomp::sha256_hex(bios) != entry.sega_cd.bios_sha256) { out.error = "The BIOS at its recorded location is no longer the one this game was added with; the mod was not verified."; return; }
    if (segarecomp::machine::sega_cd::check_mod_bios(m, bios, *disc.disc)) {
      const std::string region = scd::bios_region_of_image(bios);
      std::string needs;
      if (m.bios_requirement == "digest") for (const std::string &digest : m.bios_sha256s) needs += (needs.empty() ? "a BIOS with SHA-256 " : " or ") + short_digest(digest);
      else needs = "the BIOS profile \"" + m.bios_class + "\"";
      out.error = "This mod needs a different BIOS than this game uses: it requires " + needs + ", and this game uses the BIOS " + short_digest(entry.sega_cd.bios_sha256) + " (" + (region.empty() ? std::string("region not stated") : region) +
                  "). Add the same disc with a BIOS the mod supports as a separate game, then install the mod there.";
      return;
    }
  }
  out.edits_disc = mod_edits_disc(m);
  if (out.edits_disc)
    if (const segarecomp::mod::DiscPlan plan = segarecomp::mod::plan_disc_patch(m, mp.files, *disc.disc); !plan.ok) { out.error = refusal_for(plan.rejection.message); return; }
  out.fits_game = true;
  out.effective_sha256 = out.disc_identity;
  if (out.mod_trust == "native") {
    out.info.has_native = true;
    out.info.native_abi = m.abi_native;
    for (const auto &payload : m.payloads) if (payload.kind == "native-c11") { out.info.native_file = payload.path; out.info.native_sha256 = payload.sha256; break; }
    if (out.info.native_sha256.empty()) { out.error = refusal_for("the package has no native source"); return; }
  }
  const PresentationDefaults defaults = mod_presentation_defaults(m);
  out.info.default_widescreen = defaults.widescreen;
  out.info.default_side_style = defaults.side_style;
  out.default_options = defaults.options;
  out.already_installed = entry.find_patch(mp.identity) != nullptr;
  out.ok = true;
}

// SEG-143-T008: the schema 3 branch of the one verification routine (Luau, native ABI 2 and data-only packages; the build route per class is the launcher core's).
PatchPreview verify_mod(const LibraryEntry &entry, const segarecomp::mod::Package &mp, const fs::path &original_rom, std::vector<std::uint8_t> bytes, std::vector<std::uint8_t> *package_bytes) {
  PatchPreview out;
  const segarecomp::mod::Manifest &m = mp.manifest;
  out.schema3 = true;
  out.package_valid = true;
  out.info.schema_version = 3;
  out.info.id = m.id; out.info.version = m.version; out.info.name = m.name; out.info.platform = m.platform; out.info.author = m.author; out.info.license = m.license; out.info.identity = mp.identity; out.info.purpose = m.purpose; out.info.requires_capabilities = m.capabilities; out.info.optional_capabilities = m.capabilities_optional;
  out.mod_trust = segarecomp::mod::trust_class(m);
  if (entry.platform_id != m.platform) { out.error = refusal_for("it is for a different platform than this game"); return out; }
  if (m.platform == "sega-cd") {
    verify_disc_mod(entry, mp, original_rom, out);
    if (out.ok && package_bytes != nullptr) *package_bytes = std::move(bytes);
    return out;
  }
  if (m.platform == "saturn") {   // ADR 0403: an ordinary one-file game; the entry's digest is the disc's identity (it was measured when the game was added), and the build measures it again
    if (m.disc_identity != entry.sha256) { out.error = "This mod was made for a different disc or revision. It is only applied to the exact original disc it was made for, never to a similar one."; return out; }
    if (const auto r = segarecomp::mod::check_standalone(m)) { out.error = refusal_for(r->message); return out; }
    if (const auto r = segarecomp::luau::saturn_scheduled_support(mp)) { out.error = refusal_for(r->message); return out; }
    if (const std::string firmware = maps::find(library_root(), "saturn", entry.sha256).firmware; !firmware.empty() && std::find(m.bios_sha256s.begin(), m.bios_sha256s.end(), firmware) == m.bios_sha256s.end()) {
      out.error = "This mod needs a different BIOS than this game's recompilation map.";
      return out;
    }
    out.fits_game = true;
    out.effective_sha256 = entry.sha256;
    if (out.mod_trust == "native") {
      out.info.has_native = true;
      out.info.native_abi = m.abi_native;
      for (const auto &payload : m.payloads) if (payload.kind == "native-c11") { out.info.native_file = payload.path; out.info.native_sha256 = payload.sha256; break; }
      if (out.info.native_sha256.empty()) { out.error = refusal_for("the package has no native source"); return out; }
    }
    const PresentationDefaults defaults = mod_presentation_defaults(m);
    out.info.default_widescreen = defaults.widescreen;
    out.info.default_side_style = defaults.side_style;
    out.default_options = defaults.options;
    out.already_installed = entry.find_patch(mp.identity) != nullptr;
    out.ok = true;
    if (package_bytes != nullptr) *package_bytes = std::move(bytes);
    return out;
  }
  bool names_revision = false;
  const segarecomp::mod::Revision *named = nullptr;
  for (const auto &revision : m.revisions) if (revision.sha256 == entry.sha256 && named == nullptr) named = &revision;
  names_revision = named != nullptr;
  if (!names_revision) {
    out.error = "This mod was made for a different game or revision. It is only applied to the exact original image it was made for, never to a similar one.";
    return out;
  }
  out.fits_game = true;
  const bool sms = m.platform == "master-system";
  if (sms && !named->mapper.empty()) {   // SEG-147-T016: a Master System mod is for an exact image AND the cartridge hardware it declares; the game's own declaration must be that mapper (never guessed for it)
    if (entry.mapper.empty()) { out.error = "This mod is for the " + named->mapper + " mapper. Choose this game's mapper on its page first; nothing was installed."; return out; }
    if (entry.mapper != named->mapper) { out.error = "This mod is for the " + named->mapper + " mapper, and this game is declared with the " + entry.mapper + " mapper. Nothing was installed."; return out; }
  }   // SEG-147-T016: Master System mods take the product's own scheduled-support and Z80 guest-admission rules (ADR 0325), the ones `segarecomp build` applies
  if (m.platform != "genesis" && !sms) { out.error = refusal_for("mods are played for Genesis, Master System and Sega CD games only"); return out; }
  const std::optional<segarecomp::mod::Rejection> unsupported = out.mod_trust == "data" ? std::nullopt
                                                              : sms ? segarecomp::luau::sms_scheduled_support(mp, out.mod_trust == "native")
                                                              : out.mod_trust == "native" ? segarecomp::luau::native_scheduled_support(mp) : (segarecomp::luau::live_support(mp) ? segarecomp::luau::scheduled_support(mp) : std::nullopt);
  if (unsupported) { out.error = refusal_for(unsupported->message); return out; }
  std::vector<std::uint8_t> rom;
  std::string error;
  if (original_rom.empty() || !read_bounded(original_rom, segarecomp::patch::kMaxImageBytes, rom, error)) {
    out.error = "The original game file is needed to verify the mod, and it cannot be read" + (error.empty() ? std::string(".") : " (" + error + ").");
    return out;
  }
  const segarecomp::mod::EffectiveImage effective = sms ? segarecomp::mod::effective_image(mp, rom, &segarecomp::machine::master_system::admit_z80_guest) : segarecomp::mod::effective_image(mp, rom);
  if (!effective.ok) { out.error = refusal_for(effective.rejection.message); return out; }
  if (effective.original_sha256 != entry.sha256) { out.error = "The game file at its recorded location is no longer the original game in the library; the mod was not verified."; return out; }
  out.effective_sha256 = effective.effective_sha256;
  if (out.mod_trust == "native") {
    out.info.has_native = true;
    out.info.native_abi = m.abi_native;
    for (const auto &payload : m.payloads) if (payload.kind == "native-c11") { out.info.native_file = payload.path; out.info.native_sha256 = payload.sha256; break; }   // the first provider source names the executable code on the sheet
    if (out.info.native_sha256.empty()) { out.error = refusal_for("the package has no native source"); return out; }
  }
  // Presentation defaults: one shared rule (explicit values win, else the verified-widescreen-geometry fallback), also applied to already-installed records at launch.
  const PresentationDefaults defaults = mod_presentation_defaults(m);
  out.info.default_widescreen = defaults.widescreen;
  out.info.default_side_style = defaults.side_style;
  out.default_options = defaults.options;
  out.already_installed = entry.find_patch(mp.identity) != nullptr;
  out.ok = true;
  if (package_bytes != nullptr) *package_bytes = std::move(bytes);
  return out;
}

// The single verification routine; `package_bytes` are kept so the published copy is byte-for-byte what was verified.
PatchPreview verify(const LibraryEntry &entry, const fs::path &package, const fs::path &original_rom, std::vector<std::uint8_t> *package_bytes) {
  PatchPreview out;
  std::vector<std::uint8_t> bytes;
  std::string error;
  // A Sega CD package may replace audio tracks, so it has the disc package's own (larger) bound; the archive reader bounds every entry by its kind.
  const std::size_t limit = entry.platform_id == "sega-cd" ? segarecomp::mod::kMaxDiscArchiveBytes : std::size_t{segarecomp::patch::kMaxPackageBytes};
  if (!read_bounded(package, limit, bytes, error)) { out.error = refusal_for("the package " + error); return out; }
  segarecomp::patch::Package pkg = segarecomp::patch::read_package(bytes);
  if (!pkg.ok) {   // SEG-143-T008: not a schema 1/2 package: a schema 3 mod package goes through the shared libs/media validation, never a launcher rule
    const segarecomp::mod::Package mp = segarecomp::mod::read_package(bytes);
    if (mp.ok) { return verify_mod(entry, mp, original_rom, std::move(bytes), package_bytes); }
    out.error = refusal_for(mp.rejection.code == "E_SCHEMA_VERSION" ? pkg.error : mp.rejection.message);
    return out;
  }
  out.info = pkg.info;
  out.package_valid = true;
  if (entry.platform_id != pkg.info.platform) { out.error = refusal_for("it is for a different platform than this game"); return out; }
  if (pkg.info.source_sha256 != entry.sha256) {
    out.error = "This patch was made for a different game or revision. It is only applied to the exact original image it was made for, never to a similar one.";
    return out;
  }
  out.fits_game = true;
  std::vector<std::uint8_t> rom;
  if (original_rom.empty() || !read_bounded(original_rom, segarecomp::patch::kMaxImageBytes, rom, error)) {
    out.error = "The original game file is needed to verify the patch, and it cannot be read" + (error.empty() ? std::string(".") : " (" + error + ").");
    return out;
  }
  if (segarecomp::sha256_hex(rom) != entry.sha256) {
    out.error = "The game file at its recorded location is no longer the original game in the library; the patch was not verified.";
    return out;
  }
  const segarecomp::patch::Applied applied = segarecomp::patch::apply_package(pkg, rom);
  if (!applied.ok) { out.error = refusal_for(applied.error); return out; }
  out.already_installed = entry.find_patch(pkg.info.identity) != nullptr;
  out.ok = true;
  if (package_bytes != nullptr) *package_bytes = std::move(bytes);
  return out;
}

ModSet refused_set(std::string error) {
  ModSet out;
  out.error = std::move(error);
  return out;
}

// The one verification of a launcher mod set: installed members, unchanged stored packages, the exact original, then the shared composition.
ModSet verify_mod_set(const LibraryEntry &entry, const segarecomp::mod::SetDefinition &definition, const fs::path &original_rom, const fs::path &library_root) {
  if (const std::string unavailable = mods_unavailable_reason(entry.platform_id); !unavailable.empty()) return refused_set(unavailable);
  if (entry.platform_id != "genesis") return refused_set("Mods of this console cannot be combined yet. Use one mod at a time.");
  if (definition.platform != entry.platform_id) return refused_set("This mod set is for a different platform than this game.");
  std::vector<segarecomp::mod::Package> packages;
  for (const std::string &identity : definition.members) {
    const InstalledPatch *record = entry.find_patch(identity);
    if (record == nullptr) return refused_set("A mod of this set is not installed for this game (" + identity.substr(0, 12) + ").");
    if (!record->schema3) return refused_set(patch_label(*record) + " is a patch package of an older format and cannot be part of a mod set.");
    std::vector<std::uint8_t> bytes;
    std::string error;
    if (!read_bounded(library_root / "patches" / (identity + ".segapatch"), segarecomp::mod::kMaxArchiveBytes, bytes, error)) return refused_set("The installed package of " + patch_label(*record) + " cannot be read: " + error + ".");
    packages.push_back(segarecomp::mod::read_package(bytes));
    if (!packages.back().ok || packages.back().identity != identity) return refused_set("The installed package of " + patch_label(*record) + " changed after it was installed.");
  }
  std::vector<std::uint8_t> rom;
  std::string error;
  if (original_rom.empty() || !read_bounded(original_rom, segarecomp::patch::kMaxImageBytes, rom, error) || segarecomp::sha256_hex(rom) != entry.sha256)
    return refused_set("The original game file is needed to verify the mod set, and the recorded file cannot be read or is no longer the original game.");
  std::vector<const segarecomp::mod::Package *> members;
  for (const segarecomp::mod::Package &p : packages) members.push_back(&p);
  const segarecomp::mod::SetComposition composition = segarecomp::mod::compose_set(members, rom);
  ModSet out;
  out.definition = definition;
  out.violations = composition.violations;
  out.ok = composition.ok;
  out.effective_sha256 = composition.effective_sha256;
  if (!out.ok) {
    out.error = "These mods cannot be used together:";
    for (const segarecomp::mod::SetViolation &v : composition.violations) {
      const ModSetClassText text = mod_set_class_text(v.code);
      out.error += "\n" + text.title + ": " + v.message + ".\n  " + text.next;
    }
  }
  return out;
}

fs::path mod_set_file(const LibraryEntry &entry, const std::string &name, const fs::path &library_root) { return library_root / "mod-sets" / entry.sha256 / (name + ".modset"); }

}  // namespace

ModSet store_mod_set(const LibraryEntry &entry, const std::string &name, const std::vector<std::string> &identities, const fs::path &original_rom, const fs::path &library_root) {
  if (!segarecomp::mod::set_name_ok(name) || !is_hex_digest(entry.sha256, 64)) return refused_set("A mod set name uses lower-case letters, digits and single dashes (at most 64).");
  // The shared parser is the one rule for what a definition may hold (member count, repeats, form).
  const segarecomp::mod::SetDefinitionResult parsed = segarecomp::mod::parse_set_definition(segarecomp::mod::serialize_set_definition({entry.platform_id, identities}));
  if (!parsed.ok) return refused_set("This mod set cannot be stored: " + parsed.rejection.message + ".");
  ModSet out = verify_mod_set(entry, parsed.definition, original_rom, library_root);
  if (!out.ok) return out;
  const fs::path file = mod_set_file(entry, name, library_root);
  fs::path temp = file;
  temp += ".partial";
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  fs::remove(temp, ec);
  {
    const std::string text = segarecomp::mod::serialize_set_definition(parsed.definition);
    if (!launcher::write_private_file(temp, text.data(), text.size())) { fs::remove(temp, ec); return refused_set("The mod set cannot be stored in the library."); }
  }
  fs::rename(temp, file, ec);
  if (ec) { fs::remove(temp, ec); return refused_set("The mod set cannot be stored in the library."); }
  return out;
}

ModSet load_mod_set(const LibraryEntry &entry, const std::string &name, const fs::path &original_rom, const fs::path &library_root) {
  if (!segarecomp::mod::set_name_ok(name) || !is_hex_digest(entry.sha256, 64)) return refused_set("That is not a mod set name.");
  std::vector<std::uint8_t> bytes;
  std::string error;
  if (!read_bounded(mod_set_file(entry, name, library_root), segarecomp::mod::kMaxSetDefinitionBytes, bytes, error)) return refused_set("The mod set cannot be read: " + error + ".");
  const segarecomp::mod::SetDefinitionResult parsed = segarecomp::mod::parse_set_definition(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
  if (!parsed.ok) return refused_set("The stored mod set is not readable: " + parsed.rejection.message + ".");
  return verify_mod_set(entry, parsed.definition, original_rom, library_root);
}

std::string patch_label(const InstalledPatch &patch) { return patch.name + (patch.version.empty() ? std::string() : " " + patch.version); }

std::string mods_unavailable_reason(const std::string &platform_id) {
  if (platform_id == "genesis" || platform_id == "sega-cd" || platform_id == "master-system" || platform_id == "saturn") return {};   // SEG-148-T016: Sega CD (experimental); SEG-147-T016: Master System schema 3 mods; ADR 0403: Saturn
  return "Mods are available for Genesis / Mega Drive, Master System, Sega CD and Saturn games only, so a mod package cannot be installed or played for this game. Nothing about this game is affected.";
}

std::string mod_kind_label(const InstalledPatch &patch) {
  if (patch.edits_disc) return patch.has_native() ? "Native C source (runs with host-process permissions, not sandboxed) and edits to a copy of the disc" : patch.mod_trust == "luau" ? "Luau script and edits to a copy of the disc" : "Edits to a copy of the disc";
  if (patch.has_native()) return "Native C source (runs with host-process permissions, not sandboxed)";
  if (patch.schema3) return patch.mod_trust == "luau" ? "Luau script" : "ROM data edits";
  return "Patched game image";
}

std::string mod_capabilities_label(const InstalledPatch &patch) {
  std::string caps;
  for (const auto &c : {std::pair<unsigned, const char *>{segarecomp::patch::kCapFrameWorkRam, "work RAM snapshot"}, {segarecomp::patch::kCapFrameVdp, "VDP state"},
                        {segarecomp::patch::kCapSceneryWords, "scenery"}, {segarecomp::patch::kCapOverlayRgba, "overlay"}})
    if ((patch.native_caps & c.first) != 0U) caps += (caps.empty() ? "" : ", ") + std::string(c.second);
  return caps;
}

std::string mod_refusal_next_step(const std::string &refusal) {
  const auto has = [&](const char *part) { return refusal.find(part) != std::string::npos; };
  if (has("different game or revision")) return "Choose the package made for this exact game and revision. A mod is never applied to a similar image.";
  if (has("different disc or revision")) return "Choose the package made for this exact disc and revision. A mod is never applied to a similar disc.";
  if (has("needs a different BIOS")) return "Add this disc again with a BIOS the mod supports (it becomes a separate game with its own saves), or ask the mod's author for a package for your BIOS.";
  if (has("BIOS")) return "Locate the original BIOS (Game > Advanced > Locate BIOS), then choose the package again.";
  if (has("original disc")) return "Locate the original disc (Game > Advanced > Locate disc), then choose the package again.";
  if (has("different platform") || has("games only")) return "Choose a package made for this platform. Mods are available for Genesis, Master System, Sega CD and Saturn games.";
  if (has("original game file is needed") || has("no longer the original")) return "Find the original game file (Game > Advanced > Find game file), then choose the package again.";
  if (has("changed after it was verified")) return "Nothing was installed. Choose the package again so it is verified as it is now.";
  if (has("executable code")) return "Choose the package again and approve it, or leave it uninstalled.";
  if (has("maximum number")) return "Remove a mod you no longer use, then install this one.";
  if (has("read-only") || has("newer Segarecomp")) return "Use the newer Segarecomp that wrote this library, or leave mods unchanged.";
  return "Choose a different package, or ask its author for one made for this game. Nothing was installed.";
}

ModSetClassText mod_set_class_text(const std::string &code) {
  static const std::map<std::string, ModSetClassText> texts = {
      {"E_SET_SIZE", {"Too many or no mods", "Choose between 1 and 16 mods."}},
      {"E_SET_DUPLICATE_MOD", {"The same mod twice", "Keep only one copy or version of that mod."}},
      {"E_SET_PLATFORM", {"Mods for different consoles", "Use only mods made for this game's console."}},
      {"E_SET_PLATFORM_UNSUPPORTED", {"This console cannot combine mods yet", "Use one mod at a time."}},
      {"E_SET_MISSING_DEPENDENCY", {"A required mod is missing", "Add the required mod to the set, or remove the mod that needs it."}},
      {"E_SET_VERSION_MISMATCH", {"A required mod has the wrong version", "Install a version in the required range."}},
      {"E_SET_INCOMPATIBLE", {"Two mods are declared incompatible", "Remove one of the two."}},
      {"E_SET_SOURCE", {"A mod is for another game file", "Use only mods made for this exact game and revision."}},
      {"E_SET_EDIT_OVERLAP", {"Two mods change the same bytes", "Remove one of the two. Overlapping changes are never merged."}},
      {"E_SET_BPS_CONFLICT", {"A whole-image patch cannot be combined", "Use the patch without other mods that change or hook the game."}},
      {"E_SET_HOOK_SITE", {"One mod rewrites a function another hooks", "Remove one of the two."}},
      {"E_SET_HOOK_OWNER", {"Two mods claim one function", "Only one mod may replace a function. Remove one of the two."}},
      {"E_SET_HOOK_ANCHOR", {"Two mods disagree about a hooked function", "Remove one of the two, or ask their authors to align them."}},
      {"E_SET_HOOK_SITE_ID", {"Two mods' hooks cannot be told apart", "Ask one author to rename the hook."}},
      {"E_SET_GUEST_ADMISSION", {"Two mods' added code conflicts", "Remove one of the two."}},
      {"E_SET_HEADER_POLICY", {"Mods disagree about the game header", "Remove one of the two, or ask their authors to agree."}},
      {"E_HEADER_FIELD_COLLISION", {"A header repair would discard a mod's change", "Remove one of the two."}},
      {"E_EDIT_EXPECTED_MISMATCH", {"A mod does not fit the original game", "A mod cannot depend on bytes another mod writes. Remove it or choose a matching version."}},
      {"E_SET_PRESENTATION_CONFLICT", {"Two mods draw on the screen", "Keep one mod that draws (overlay, scenery or picture changes)."}},
      {"E_SET_GEOMETRY_UNSUPPORTED", {"A data mod's screen claim cannot be combined", "Use that mod on its own, or choose a version without a geometry declaration."}},
      {"E_SET_AUDIO_UNSUPPORTED", {"A mod's sound features cannot be combined yet", "Use that mod on its own."}},
      {"E_SET_NATIVE_LINK", {"Two native mods cannot be built together", "Remove one of them, or ask their authors to make internal names private."}},
      {"E_NOT_APPROVED", {"A mod with executable code is not approved", "Install it again and approve it, or remove it from the set."}},
      {"E_SET_VERSION", {"This mod set was saved by another version", "Use the newer Segarecomp, or create the set again."}},
      {"E_SET_SYNTAX", {"The saved mod set is damaged", "Create the set again."}},
      {"E_SET_UNKNOWN", {"No such mod set", "Choose a saved set."}},
  };
  const auto found = texts.find(code);
  return found != texts.end() ? found->second : ModSetClassText{"The mods cannot be used", "Remove a mod and try again. Nothing was changed."};
}

ModStatus mod_status(const InstalledPatch &patch, const ModStatusInput &in) {
  ModStatus s;
  if (!in.package_present) {
    s.code = "incompatible_package_missing"; s.label = "Incompatible"; s.tone = ModTone::err;
    s.reason = "The installed package file is missing from the library, so this mod cannot be installed or played.";
    s.next = "Remove it and install the package again, or return to the original game.";
  } else if (patch.has_native() && !patch.native_approved) {
    s.code = "needs_approval"; s.label = "Needs approval"; s.tone = ModTone::warn;
    s.reason = "This mod contains executable code that has not been approved on this computer, so it is never installed or played.";
    s.next = "Install the package again and approve it, or remove it.";
  } else if (in.selected && in.failed) {
    s.code = "preparation_failed"; s.label = "On - install failed"; s.tone = ModTone::err;
    s.reason = in.failure.empty() ? std::string("The last install of this mod did not finish.") : in.failure;
    s.next = "Try again, or turn on the original game.";
  } else if (in.selected) {
    s.code = in.built ? "selected_prepared" : "selected_needs_preparation";
    s.label = in.built ? "On" : "On - not installed yet";
    s.tone = in.built ? ModTone::ok : ModTone::warn;
    if (!in.built) s.next = "Install the game to play with this mod.";
  } else {
    s.code = in.built ? "installed_prepared" : "installed";
    s.label = in.built ? "Off" : "Installed";
  }
  return s;
}

std::string prepare_variant_launch(LibraryEntry &entry, RomView &view, bool *record_changed) {
  if (record_changed != nullptr) *record_changed = false;
  PresentationDefaults verified;
  if (const std::string refusal = launch_refusal(view, &verified); !refusal.empty()) return refusal;
  if (!view.luau_mod() || (verified.widescreen == view.patch_widescreen && verified.side_style == view.patch_side_style && verified.options == view.patch_options)) return {};
  view.patch_widescreen = verified.widescreen;
  view.patch_side_style = verified.side_style;
  view.patch_options = verified.options;
  if (InstalledPatch *record = entry.find_patch(view.luau_identity); record != nullptr && (record->widescreen != verified.widescreen || record->side_style != verified.side_style || record->options != verified.options)) {
    record->widescreen = verified.widescreen;
    record->side_style = verified.side_style;
    record->options = verified.options;
    if (record_changed != nullptr) *record_changed = true;
  }
  return {};
}

PackageTarget package_target(const fs::path &package) {
  PackageTarget out;
  std::vector<std::uint8_t> bytes;
  std::string error;
  if (!read_bounded(package, segarecomp::mod::kMaxDiscArchiveBytes, bytes, error)) { out.error = refusal_for("the package " + error); return out; }
  if (const segarecomp::patch::Package pkg = bytes.size() <= segarecomp::patch::kMaxPackageBytes ? segarecomp::patch::read_package(bytes) : segarecomp::patch::Package{}; pkg.ok) {
    out = {true, {}, pkg.info.name, pkg.info.platform, {pkg.info.source_sha256}};
    return out;
  }
  const segarecomp::mod::Package mp = segarecomp::mod::read_package(bytes);
  if (!mp.ok) { out.error = refusal_for(mp.rejection.message); return out; }
  out.ok = true;
  out.name = mp.manifest.name;
  out.platform = mp.manifest.platform;
  if (!mp.manifest.disc_identity.empty()) out.images.push_back(mp.manifest.disc_identity);
  for (const auto &revision : mp.manifest.revisions) out.images.push_back(revision.sha256);
  return out;
}

PatchPreview preview_patch(const LibraryEntry &entry, const fs::path &package, const fs::path &original_rom) { return verify(entry, package, original_rom, nullptr); }

PatchInstall install_patch(LibraryEntry &entry, const fs::path &package, const fs::path &original_rom, const fs::path &library_root, long long now, bool trust_native, const std::string &expected_identity) {
  PatchInstall result;
  std::vector<std::uint8_t> bytes;
  const PatchPreview checked = verify(entry, package, original_rom, &bytes);
  if (!checked.ok) { result.error = checked.error; return result; }
  result.identity = checked.info.identity;
  if (!expected_identity.empty() && result.identity != expected_identity) { result.error = "The package changed after it was verified; it was not installed. Choose it again."; return result; }
  if (checked.info.has_native && !trust_native) { result.error = "This patch contains executable code. It is installed only after you approve it."; return result; }
  if (entry.platform_id != "genesis" && !((entry.platform_id == "sega-cd" || entry.platform_id == "master-system" || entry.platform_id == "saturn") && checked.schema3)) { result.error = "Mods are supported for Genesis / Mega Drive games, and schema 3 mods for Master System, Sega CD and Saturn games."; return result; }
  if (!checked.disc_identity.empty()) entry.sega_cd.disc_identity = checked.disc_identity;
  if (InstalledPatch *existing = const_cast<InstalledPatch *>(entry.find_patch(checked.info.identity)); existing != nullptr) {   // the identical package
    if (existing->has_native() && trust_native && !existing->native_approved) { existing->native_approved = true; result.added = true; }   // an unapproved record is approved by the user's explicit action
    if (existing->schema3) { existing->widescreen = checked.info.default_widescreen; existing->side_style = checked.info.default_side_style; existing->options = checked.default_options; }   // the verified package decides its presentation defaults; a stale record is refreshed in place
    result.ok = true;
    return result;
  }
  if (entry.mod_count() >= Catalog::max_patches) { result.error = "This game already has the maximum number of installed patches; remove one first."; return result; }
  std::error_code ec;
  const fs::path dir = library_root / "patches";
  fs::create_directories(dir, ec);
  if (ec) { result.error = "The patch folder of the library cannot be created."; return result; }
  const fs::path final_path = dir / (checked.info.identity + ".segapatch");
  const fs::path temp = dir / (checked.info.identity + ".segapatch.partial");
  fs::remove(temp, ec);
  {
    if (!launcher::write_private_file(temp, bytes.data(), bytes.size())) { fs::remove(temp, ec); result.error = "The patch cannot be stored in the library."; return result; }
  }
  fs::rename(temp, final_path, ec);
  if (ec) { fs::remove(temp, ec); result.error = "The patch cannot be stored in the library."; return result; }
  InstalledPatch p;
  p.identity = checked.info.identity;
  p.id = checked.info.id;
  p.version = checked.info.version;
  p.name = checked.info.name;
  p.target_sha256 = checked.schema3 ? checked.effective_sha256 : checked.info.has_rom ? checked.info.target_sha256 : entry.sha256;   // a native-only package compiles the unchanged original image
  p.schema3 = checked.schema3;
  p.mod_trust = checked.mod_trust;
  p.effective_sha256 = checked.effective_sha256;
  p.edits_disc = checked.edits_disc;
  if (checked.info.has_native) {
    p.native_source_sha256 = checked.info.native_sha256;
    p.native_abi = checked.info.native_abi;
    p.native_caps = checked.info.native_caps;
    p.author = checked.info.author;
    p.license = checked.info.license;
    p.native_approved = trust_native;   // set only by the code-bearing install sheet (the user's approval of this exact package identity)
  }
  p.width_max = checked.info.widescreen_width_max;
  p.widescreen = checked.info.default_widescreen;
  p.side_style = checked.info.default_side_style;
  p.options = checked.default_options;
  p.installed_at = now;
  entry.patches.push_back(std::move(p));
  result.ok = true;
  result.added = true;
  return result;
}

ModsOn turn_on_mods(LibraryEntry &entry, const std::vector<std::string> &wanted, const fs::path &library_root) {
  ModsOn out;
  std::vector<std::string> members;   // in the order they were added, so that the same mods are always the same set
  for (const InstalledPatch &p : entry.patches) if (!p.is_set() && std::count(wanted.begin(), wanted.end(), p.identity) != 0) members.push_back(p.identity);
  if (members.size() < 2U) { out.ok = true; if (!members.empty()) out.identity = members.front(); return out; }
  if (entry.platform_id != "saturn") { out.error = "Only one mod can be on at a time for this console."; return out; }
  std::vector<segarecomp::mod::Package> packages;
  for (const std::string &m : members) {
    packages.push_back(segarecomp::mod::read_package_file(library_root / "patches" / (m + ".segapatch")));
    if (!packages.back().ok || packages.back().identity != m) { out.error = "The installed package of " + patch_label(*entry.find_patch(m)) + " is missing or changed."; return out; }
  }
  std::vector<const segarecomp::mod::Manifest *> manifests;
  for (const auto &p : packages) manifests.push_back(&p.manifest);
  if (const auto violations = segarecomp::mod::check_set_relations(manifests); !violations.empty()) { out.error = "These mods cannot be on together: " + violations.front().message + "."; return out; }
  auto record = set_record(entry, members);
  if (!record) { out.error = "These mods cannot be on together: more than one of them runs while you play."; return out; }
  out.ok = true;
  out.identity = record->identity;
  if (entry.find_patch(record->identity) == nullptr) {
    const auto old = std::find_if(entry.patches.begin(), entry.patches.end(), [](const InstalledPatch &p) { return p.is_set(); });
    if (old != entry.patches.end()) *old = std::move(*record);
    else entry.patches.push_back(std::move(*record));
  }
  return out;
}

bool remove_patch(LibraryEntry &entry, const std::string &identity, const fs::path &library_root, std::string *error, bool keep_package_file) {
  const auto it = std::find_if(entry.patches.begin(), entry.patches.end(), [&](const InstalledPatch &p) { return p.identity == identity; });
  if (it == entry.patches.end()) { if (error) *error = "That patch is not installed."; return false; }
  if (entry.selected_variant == identity) entry.selected_variant.clear();
  entry.patches.erase(it);
  // ADR 0435: a set goes with its member; what was on beside it stays on
  if (const auto set = std::find_if(entry.patches.begin(), entry.patches.end(), [&](const InstalledPatch &p) { return std::count(p.members.begin(), p.members.end(), identity) != 0; }); set != entry.patches.end()) {
    std::vector<std::string> rest = set->members;
    rest.erase(std::remove(rest.begin(), rest.end(), identity), rest.end());
    const bool on = entry.selected_variant == set->identity;
    entry.patches.erase(set);
    if (on) entry.selected_variant = turn_on_mods(entry, rest, library_root).identity;
  }
  // Only the exact installed copy, only a plain file inside <library>/patches (never a link, never a path built from anything but the digest).
  if (!keep_package_file && identity.size() == 64U && is_hex_digest(identity, 64)) {
    const fs::path file = library_root / "patches" / (identity + ".segapatch");
    std::error_code ec;
    const auto status = fs::symlink_status(file, ec);
    if (!ec && status.type() == fs::file_type::regular) fs::remove(file, ec);
  }
  return true;
}

bool mod_edits_disc(const segarecomp::mod::Manifest &manifest) {
  return std::any_of(manifest.payloads.begin(), manifest.payloads.end(), [](const segarecomp::mod::Payload &p) { return segarecomp::mod::is_disc_kind(p.kind) || p.kind == "guest-asm"; });
}

namespace {
scd::Status scd_refused(scd::State state, scd::Refusal refusal) {
  scd::Status s;
  s.state = state;
  s.refusal = refusal;
  s.bios_ok = true;
  return s;
}

// A damaged patched copy is a stale build (Prepare makes a new one), never a problem of the user's own disc.
scd::Status patched_copy_status(const scd::Status &status) {
  switch (status.refusal) {
    case scd::Refusal::cue_missing: case scd::Refusal::cue_changed: case scd::Refusal::disc_file_missing: case scd::Refusal::disc_file_size_mismatch: case scd::Refusal::disc_file_changed:
      return scd_refused(scd::State::stale, scd::Refusal::program_changed);
    default: return status;
  }
}
}  // namespace

scd::Status scd_variant_status(const LibraryEntry &entry, const std::string &variant, const fs::path &library_root) {
  if (variant.empty()) return scd::quick_status(entry.sega_cd);
  const InstalledPatch *mod = entry.find_patch(variant);
  std::error_code ec;
  if (mod == nullptr) return scd_refused(scd::State::stale, scd::Refusal::mod_package_missing);
  scd::EntryRecord inputs = entry.sega_cd;   // the user's own BIOS and disc: what every build of the mod starts from
  inputs.program = scd::ProgramRecord{};
  const scd::Status input_status = scd::quick_status(inputs);
  if (input_status.refusal != scd::Refusal::program_missing) return input_status;
  if (fs::symlink_status(library_root / "patches" / (variant + ".segapatch"), ec).type() != fs::file_type::regular) return scd_refused(scd::State::stale, scd::Refusal::mod_package_missing);
  if (mod->has_native() && !mod->native_approved) return scd_refused(scd::State::stale, scd::Refusal::mod_not_approved);
  const scd::EntryRecord record = entry.scd_record(variant);
  if (record.program.path.empty()) return input_status;
  // ADR 0363: a build keeps an overlay over the user's disc; an earlier release's build keeps its own patched copy. Either goes with its build folder: prepare again.
  const bool copy = mod->edits_disc && record.overlay_path.empty();
  if (mod->edits_disc && !fs::is_regular_file(utf8_path(copy ? record.cue_path : record.overlay_path), ec)) return scd_refused(scd::State::stale, scd::Refusal::program_file_missing);
  scd::Status status = scd::quick_status(record);
  return copy ? patched_copy_status(status) : status;
}

scd::Refusal check_installed_scd_mod(const LibraryEntry &entry, const std::string &variant, const fs::path &library_root, segarecomp::mod::Package *package) {
  const InstalledPatch *mod = entry.find_patch(variant);
  const fs::path file = library_root / "patches" / (variant + ".segapatch");
  std::error_code ec;
  if (mod == nullptr || !is_hex_digest(variant, 64) || fs::symlink_status(file, ec).type() != fs::file_type::regular) return scd::Refusal::mod_package_missing;
  if (mod->has_native() && !mod->native_approved) return scd::Refusal::mod_not_approved;
  segarecomp::mod::Package read = segarecomp::mod::read_package_file(file);
  // The record decides nothing the package says otherwise: identity, target disc, trust class and whether it edits the disc are the verified package's own.
  if (!read.ok || read.identity != variant || read.manifest.platform != "sega-cd" || read.manifest.disc_identity != mod->effective_sha256 || segarecomp::mod::trust_class(read.manifest) != mod->mod_trust ||
      mod_edits_disc(read.manifest) != mod->edits_disc || (mod->mod_trust == "native") != mod->has_native())
    return scd::Refusal::mod_package_changed;
  if (entry.sega_cd.native() && !segarecomp::machine::sega_cd::mod_declares_native_firmware(read.manifest)) return scd::Refusal::native_mod_unsupported;   // ADR 0373: never installed this way; a hand-edited library is not played either
  if (package != nullptr) *package = std::move(read);
  return scd::Refusal::none;
}

scd::Plan prepare_scd_variant_launch(const LibraryEntry &entry, const std::string &variant, const fs::path &library_root, std::atomic<std::uint64_t> *done, const std::atomic<bool> *cancel) {
  if (!variant.empty()) {
    scd::Plan refused;
    refused.status = scd_variant_status(entry, variant, library_root);
    if (refused.status.state != scd::State::ready && refused.status.refusal != scd::Refusal::program_changed) return refused;   // program_changed: the file hash below is the authority, not its time stamp
    if (const scd::Refusal mod = check_installed_scd_mod(entry, variant, library_root); mod != scd::Refusal::none) { refused.status = scd_refused(scd::State::stale, mod); return refused; }
  }
  scd::Plan plan = scd::prepare_launch(entry.scd_record(variant), false, done, cancel);
  if (const InstalledPatch *mod = entry.find_patch(variant); mod != nullptr && mod->edits_disc && entry.scd_record(variant).overlay_path.empty()) plan.status = patched_copy_status(plan.status);
  return plan;
}

}  // namespace launcher
