// `.segapatch` schema 3 reader, canonical serializer and canonical packer (docs/architecture/segapatch-schema-3.md; ADR 0281). Every rejection carries a stable class (section 9).
#include "segarecomp/mod.hpp"

#include "patch_archive.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <set>
#include <tuple>

namespace segarecomp::mod {

using patch::detail::JsonLimits;
using patch::detail::Value;

const std::vector<PresentationOption> &presentation_options() {
  static const std::vector<PresentationOption> table = {
      {"dither_blending", {"off", "checkerboard", "lines"}},
      {"processor_speed", {"original", "117", "140", "175", "233"}},
      {"smooth_motion", {"off", "display", "90", "120", "144", "165", "240", "360", "480"}},
      {"stereo_3d", {"off", "red_cyan", "green_magenta"}},
      {"volume_3d", {"off", "subtle", "strong", "extreme"}},
      {"renderer", {"software", "hardware"}},   // ADR 0403: a Saturn mod that changes the drawing needs the hardware one
  };
  return table;
}

std::string presentation_options_text(const std::vector<std::pair<std::string, std::string>> &options) {
  std::string out;
  for (const auto &[name, value] : options) out += (out.empty() ? "" : ";") + name + "=" + value;
  return out;
}

bool presentation_options_text_valid(const std::string &text) {
  std::size_t at = 0;
  if (text.empty()) return true;
  for (const PresentationOption &option : presentation_options()) {   // table order, so nothing can repeat
    for (const char *value : option.values) {
      const std::string item = std::string(option.name) + "=" + value;
      if (text.compare(at, item.size(), item) != 0) continue;
      const std::size_t end = at + item.size();
      if (end == text.size()) return true;
      if (text[end] == ';') { at = end + 1; break; }
    }
  }
  return false;
}

namespace {

struct Fail {
  std::string code, message;
};
[[noreturn]] void fail(std::string code, std::string message) { throw Fail{std::move(code), std::move(message)}; }

// ---- syntax of fields ----
bool v3_path_ok(const std::string &p) {
  if (p.empty() || p.size() > 96) return false;
  std::size_t segments = 0, start = 0;
  for (;;) {
    const std::size_t slash = p.find('/', start);
    const std::string seg = p.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    if (seg.empty() || seg[0] == '.' || ++segments > 3) return false;
    for (const char c : seg) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    if (slash == std::string::npos) return true;
    start = slash + 1;
  }
}

bool hex64(const std::string &s) { return patch::detail::is_hex64(s); }

bool name_token(const std::string &s, std::size_t max) {   // lower-case token with dashes: id, label, role, kind-like names
  if (s.empty() || s.size() > max) return false;
  return std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'; });
}

bool id_ok(const std::string &s) {   // [a-z0-9]+(-[a-z0-9]+)*, <= 64
  if (s.empty() || s.size() > 64 || s.front() == '-' || s.back() == '-') return false;
  for (std::size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '-') { if (s[i - 1] == '-') return false; continue; }
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
  }
  return true;
}

bool semver_ok(const std::string &s) {   // MAJOR.MINOR.PATCH, decimal, no leading zeros, <= 9 digits each
  std::size_t parts = 0, i = 0;
  while (i <= s.size()) {
    const std::size_t dot = s.find('.', i);
    const std::string part = s.substr(i, dot == std::string::npos ? std::string::npos : dot - i);
    if (part.empty() || part.size() > 9 || (part.size() > 1 && part[0] == '0')) return false;
    if (!std::all_of(part.begin(), part.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    ++parts;
    if (dot == std::string::npos) break;
    i = dot + 1;
  }
  return parts == 3;
}

bool license_ok(const std::string &s) {
  if (s.empty() || s.size() > 32) return false;
  return std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-'; });
}

// ---- JSON field access ----
const Value &need(const Value &obj, const char *key) {
  const Value *v = obj.find(key);
  if (v == nullptr) fail("E_FIELD_MISSING", std::string("the field \"") + key + "\" is missing");
  return *v;
}
void only(const Value &obj, std::initializer_list<const char *> allowed, const char *where) {
  for (const std::string &k : obj.keys) {
    bool known = false;
    for (const char *a : allowed) known = known || k == a;
    if (!known) fail("E_FIELD_UNKNOWN", std::string(where) + " has an unknown field \"" + k + "\"");
  }
}
const std::string &str(const Value &obj, const char *key) {
  const Value &v = need(obj, key);
  if (v.kind != Value::Kind::string) fail("E_FIELD_VALUE", std::string("the field \"") + key + "\" must be a string");
  return v.text;
}
std::uint64_t num(const Value &obj, const char *key) {
  const Value &v = need(obj, key);
  if (v.kind != Value::Kind::number) fail("E_FIELD_VALUE", std::string("the field \"") + key + "\" must be an integer");
  return v.number;
}
unsigned num32(const Value &obj, const char *key) { return static_cast<unsigned>(num(obj, key)); }   // the JSON reader caps numbers at 2147483647
const Value &object(const Value &v, const char *what) {
  if (v.kind != Value::Kind::object) fail("E_FIELD_VALUE", std::string(what) + " must be an object");
  return v;
}
const Value &array(const Value &v, const char *what) {
  if (v.kind != Value::Kind::array) fail("E_FIELD_VALUE", std::string(what) + " must be an array");
  return v;
}
std::vector<std::string> string_list(const Value &arr, const char *what) {
  array(arr, what);
  if (arr.items.size() > kMaxCapabilities) fail("E_FIELD_VALUE", std::string(what) + " has too many entries");
  std::vector<std::string> out;
  for (const Value &v : arr.items) {
    if (v.kind != Value::Kind::string) fail("E_FIELD_VALUE", std::string(what) + " must hold strings");
    out.push_back(v.text);
  }
  return out;
}

bool is_in(std::string_view needle, std::initializer_list<std::string_view> hay) {
  for (const std::string_view h : hay) if (h == needle) return true;
  return false;
}

bool known_space(const std::string &s) {
  return is_in(s, {"m68k.work_ram", "z80.ram", "z80.work_ram", "z80.cart_ram", "main.work_ram", "main.word_ram", "sub.prg_ram"});
}

// ---- kind table ----
enum class KindClass { data, luau, native };
struct KindRow {
  std::string_view kind;
  KindClass trust;
};
constexpr KindRow kKinds[] = {
    {"bps-image", KindClass::data}, {"rom-edit-set", KindClass::data}, {"guest-code", KindClass::data}, {"native-c11", KindClass::native},
    {"luau-source", KindClass::luau}, {"asset", KindClass::data}, {"disc-extent-edit", KindClass::data}, {"disc-track-replace", KindClass::data},
    {"guest-asm", KindClass::data},
};

const KindRow *find_kind(const std::string &kind) {
  for (const KindRow &r : kKinds) if (r.kind == kind) return &r;
  return nullptr;
}

bool has_kind(const Manifest &m, std::string_view kind) {
  return std::any_of(m.payloads.begin(), m.payloads.end(), [&](const Payload &p) { return p.kind == kind; });
}

const Payload *find_payload(const Manifest &m, const std::string &path) {
  for (const Payload &p : m.payloads) if (p.path == path) return &p;
  return nullptr;
}

bool has_capability(const Manifest &m, std::string_view name) {
  return std::find(m.capabilities.begin(), m.capabilities.end(), name) != m.capabilities.end() ||
         std::find(m.capabilities_optional.begin(), m.capabilities_optional.end(), name) != m.capabilities_optional.end();
}

// ---- manifest -> model ----
Payload parse_payload(const Value &v, const std::string &platform) {
  object(v, "a payload");
  Payload p;
  p.kind = str(v, "kind");
  const KindRow *row = find_kind(p.kind);
  if (row == nullptr) fail("E_PAYLOAD_KIND_UNKNOWN", "the payload kind \"" + p.kind + "\" is not known");
  const std::uint64_t version = num(v, "kind_version");
  p.path = str(v, "path");
  if (!v3_path_ok(p.path)) fail("E_ARCHIVE_PATH", "a payload path is not a legal package path");
  p.size = num(v, "size");
  p.sha256 = str(v, "sha256");
  if (!hex64(p.sha256)) fail("E_FIELD_VALUE", "a payload sha256 is not 64 lowercase hex digits");
  if (version != 1) fail("E_PAYLOAD_VERSION_UNKNOWN", "the payload kind \"" + p.kind + "\" has no version " + std::to_string(version));
  p.kind_version = 1;
  const bool cartridge_only = p.kind == "bps-image" || p.kind == "rom-edit-set" || p.kind == "guest-code";
  if (cartridge_only && (platform == "sega-cd" || platform == "saturn")) fail("E_PAYLOAD_PLATFORM", "the payload kind \"" + p.kind + "\" does not exist on " + platform);
  if (platform == "saturn" && p.kind != "native-c11" && p.kind != "luau-source" && p.kind != "asset" && !is_disc_kind(p.kind))   // ADR 0403
    fail("E_PAYLOAD_KIND_RESERVED", "the payload kind \"" + p.kind + "\" is not implemented on saturn");
  if (is_disc_kind(p.kind) && platform != "sega-cd" && !(platform == "saturn" && p.kind == "disc-extent-edit"))   // ADR 0435
    fail("E_PAYLOAD_PLATFORM", "the payload kind \"" + p.kind + "\" exists only on " + (p.kind == "disc-extent-edit" ? "sega-cd and saturn" : "sega-cd"));
  // The Sega CD adapter consumes disc edits, main-M68K guest code and runtime code (native C11 or Luau, ADR 0329). A payload with no consumer is refused, never ignored (audio is SEG-145).
  if (platform == "sega-cd" && !is_disc_kind(p.kind) && p.kind != "guest-asm" && p.kind != "native-c11" && p.kind != "luau-source")
    fail("E_PAYLOAD_KIND_RESERVED", "the payload kind \"" + p.kind + "\" is not implemented on sega-cd");
  if (p.kind == "bps-image") {
    only(v, {"kind", "kind_version", "path", "size", "sha256", "target_sha256"}, "a bps-image payload");
    p.target_sha256 = str(v, "target_sha256");
    if (!hex64(p.target_sha256)) fail("E_FIELD_VALUE", "target_sha256 is not 64 lowercase hex digits");
  } else if (p.kind == "rom-edit-set") {
    only(v, {"kind", "kind_version", "path", "size", "sha256", "edits"}, "a rom-edit-set payload");
    p.edits = num32(v, "edits");
  } else if (p.kind == "guest-code") {
    only(v, {"kind", "kind_version", "path", "size", "sha256", "cpu"}, "a guest-code payload");
    p.cpu = str(v, "cpu");
    if (p.cpu != "m68k" && p.cpu != "z80") fail("E_FIELD_VALUE", "guest-code cpu must be m68k or z80");
    if (p.cpu == "m68k" && platform != "genesis") fail("E_PAYLOAD_PLATFORM", "m68k guest code exists only on genesis");
  } else if (p.kind == "guest-asm") {   // ADR 0292: assembly source text, assembled at build time by the in-tree bounded assembler
    only(v, {"kind", "kind_version", "path", "size", "sha256", "cpu"}, "a guest-asm payload");
    p.cpu = str(v, "cpu");
    if (p.cpu != "m68k" && p.cpu != "z80") fail("E_FIELD_VALUE", "guest-asm cpu must be m68k or z80");
    if (p.cpu == "m68k" && platform != "genesis" && platform != "sega-cd") fail("E_PAYLOAD_PLATFORM", "m68k guest code exists only on genesis and sega-cd (main CPU)");
    if (p.cpu == "z80" && platform == "sega-cd") fail("unsupported_code_class:z80", "Sega CD Z80 driver code cannot be patched");
  } else if (p.kind == "disc-extent-edit") {   // ADR 0287 section 3 envelope; the kind's own fields are ADR 0328
    only(v, {"kind", "kind_version", "path", "size", "sha256", "target", "track", "iso_file", "start", "length", "original_sha256", "replacement", "code_cpu", "load_address"}, "a disc-extent-edit payload");
    p.disc_target = num32(v, "target");
    if (v.find("track") != nullptr) { p.has_disc_track = true; p.disc_track = num32(v, "track"); }
    if (v.find("iso_file") != nullptr) p.iso_file = str(v, "iso_file");
    p.disc_start = num(v, "start"); p.disc_length = num(v, "length");
    p.original_sha256 = str(v, "original_sha256"); p.replacement = str(v, "replacement");
    if (v.find("code_cpu") != nullptr) p.code_cpu = str(v, "code_cpu");
    if (v.find("load_address") != nullptr) p.load_address = num32(v, "load_address");
    if (auto r = check_disc_payload(p, v.find("code_cpu") != nullptr, v.find("load_address") != nullptr, v.find("iso_file") != nullptr)) fail(r->code, r->message);
  } else if (p.kind == "disc-track-replace") {   // ADR 0287 section 3 envelope; the CD-DA mechanism is ADR 0330
    only(v, {"kind", "kind_version", "path", "size", "sha256", "target", "track", "start", "length", "original_sha256", "replacement"}, "a disc-track-replace payload");
    p.disc_target = num32(v, "target");
    p.has_disc_track = true;
    p.disc_track = num32(v, "track");
    p.disc_start = num(v, "start"); p.disc_length = num(v, "length");
    p.original_sha256 = str(v, "original_sha256"); p.replacement = str(v, "replacement");
    if (auto r = check_disc_track_payload(p)) fail(r->code, r->message);
  } else if (p.kind == "native-c11" || p.kind == "luau-source") {
    only(v, {"kind", "kind_version", "path", "size", "sha256", "role"}, "a source payload");
    p.role = str(v, "role");
    if (p.role != (p.kind == "native-c11" ? "provider" : "script")) fail("E_FIELD_VALUE", "the payload role is not valid for its kind");
    const std::string ext = p.kind == "native-c11" ? ".c" : ".luau";
    const bool header_ok = p.kind == "native-c11" && p.path.size() > 2 && p.path.compare(p.path.size() - 2, 2, ".h") == 0;
    if (!header_ok && (p.path.size() <= ext.size() || p.path.compare(p.path.size() - ext.size(), ext.size(), ext) != 0)) fail("E_FIELD_VALUE", "the payload path has the wrong file extension for its kind");
  } else {   // asset
    p.asset_class = str(v, "asset_class");
    if (platform == "saturn" && p.asset_class != "image") fail("E_PAYLOAD_KIND_RESERVED", "a saturn package carries image assets only");   // a payload nothing uses is refused, never ignored
    if (p.asset_class == "image") {
      only(v, {"kind", "kind_version", "path", "size", "sha256", "asset_class", "width", "height", "format"}, "an image asset");
      p.width = num32(v, "width"); p.height = num32(v, "height"); p.format = str(v, "format");
      if (p.format != "rgba8" || p.width == 0 || p.height == 0 || p.width > 4096 || p.height > 4096) fail("E_FIELD_VALUE", "an image asset needs format rgba8 and dimensions 1..4096");
      if (p.size != static_cast<std::uint64_t>(p.width) * p.height * 4U) fail("E_ARCHIVE_SIZE", "an image asset size differs from width * height * 4");
    } else if (p.asset_class == "data") {
      only(v, {"kind", "kind_version", "path", "size", "sha256", "asset_class", "format"}, "a data asset");
      p.format = str(v, "format");
      if (!name_token(p.format, 32)) fail("E_FIELD_VALUE", "a data asset format must be a token");
    } else if (p.asset_class == "audio") {
      only(v, {"kind", "kind_version", "path", "size", "sha256", "asset_class", "audio_format", "sample_rate", "channels", "frames", "loop_start", "loop_end"}, "an audio asset");
      p.audio_format = str(v, "audio_format");
      if (p.audio_format != "wav-pcm-s16le") fail("E_FIELD_VALUE", "the audio_format is not supported");
      p.sample_rate = num32(v, "sample_rate"); p.channels = num32(v, "channels"); p.frames = num32(v, "frames");
      if (p.sample_rate < 8000 || p.sample_rate > 48000) fail("E_FIELD_VALUE", "the audio sample_rate must be 8000..48000");
      if (p.channels != 1 && p.channels != 2) fail("E_FIELD_VALUE", "audio channels must be 1 or 2");
      if (p.frames == 0) fail("E_FIELD_VALUE", "an audio asset needs at least one frame");
      if (static_cast<std::uint64_t>(p.frames) > static_cast<std::uint64_t>(kMaxAudioSeconds) * p.sample_rate) fail("E_PAYLOAD_CAP", "an audio asset is longer than allowed");
      const bool a = v.find("loop_start") != nullptr, b = v.find("loop_end") != nullptr;
      if (a != b) fail("E_FIELD_VALUE", "loop_start and loop_end are declared together");
      if (a) {
        p.has_loop = true; p.loop_start = num32(v, "loop_start"); p.loop_end = num32(v, "loop_end");
        if (p.loop_start >= p.loop_end || p.loop_end > p.frames) fail("E_FIELD_VALUE", "the audio loop is outside the declared frames");
      }
    } else {
      fail("E_FIELD_VALUE", "the asset_class \"" + p.asset_class + "\" is not known");
    }
  }
  return p;
}

Mapping parse_mapping(const Value &v) {
  object(v, "a mapping");
  Mapping m;
  m.id = str(v, "id");
  m.kind = str(v, "kind");
  if (!name_token(m.id, 32)) fail("E_FIELD_VALUE", "a mapping id must be a token");
  const auto values_of = [&](const char *key) {
    const Value &list = array(need(v, key), key);
    if (list.items.empty() || list.items.size() > 64) fail("E_FIELD_VALUE", std::string(key) + " must hold 1..64 entries");
    for (const Value &e : list.items) {
      object(e, "a mapping entry");
      only(e, {"name", "value"}, "a mapping entry");
      const std::string &name = str(e, "name");
      if (!name_token(name, 32)) fail("E_FIELD_VALUE", "a mapping value name must be a token");
      for (const auto &existing : m.values) if (existing.first == name) fail("E_FIELD_VALUE", "a mapping repeats a value name");
      m.values.emplace_back(name, num32(e, "value"));
    }
  };
  if (m.kind == "command" || m.kind == "event") {
    const bool command = m.kind == "command";
    only(v, {"id", "kind", "space", "offset", "width", command ? "commands" : "events"}, "a mapping");
    m.space = str(v, "space");
    if (!known_space(m.space)) fail("E_FIELD_VALUE", "the mapping space \"" + m.space + "\" is not a known space");
    m.offset = num32(v, "offset"); m.width = num32(v, "width");
    if (m.width != 1 && m.width != 2 && m.width != 4) fail("E_FIELD_VALUE", "a mapping width must be 1, 2 or 4");
    values_of(command ? "commands" : "events");
    for (const auto &e : m.values)
      if (m.width < 4 && e.second >= (1U << (8U * m.width))) fail("E_FIELD_VALUE", "a mapping value does not fit its width");
  } else if (m.kind == "asset-binding") {
    only(v, {"id", "kind", "asset", "target", "use", "revision", "offset", "length", "bank", "track"}, "a mapping");
    m.asset = str(v, "asset"); m.target = str(v, "target"); m.use = str(v, "use");
    if (!name_token(m.target, 32)) fail("E_FIELD_VALUE", "an asset-binding target must be a token");
    if (std::none_of(std::begin(kAudioUses), std::end(kAudioUses), [&](std::string_view u) { return u == m.use; })) fail("E_FIELD_VALUE", "the asset-binding use \"" + m.use + "\" is not known");
    if (v.find("revision") != nullptr) m.revision = str(v, "revision");
    if (v.find("offset") != nullptr || v.find("length") != nullptr) {
      m.has_site = true; m.site_offset = num32(v, "offset"); m.site_length = num32(v, "length");
      if (m.site_length == 0) fail("E_FIELD_VALUE", "an asset-binding site length must be positive");
    }
    if (v.find("bank") != nullptr) { m.has_bank = true; m.bank = num32(v, "bank"); }
    if (v.find("track") != nullptr) { m.has_track = true; m.track = num32(v, "track"); }
  } else {
    fail("E_FIELD_VALUE", "the mapping kind \"" + m.kind + "\" is not known");
  }
  return m;
}

Manifest parse_manifest(const Value &root) {
  object(root, "the manifest");
  only(root, {"format", "schema_version", "id", "version", "name", "platform", "author", "license", "purpose", "source", "bios", "capabilities", "capabilities_optional", "abi", "state_schema",
              "hooks", "memory", "mappings", "symbols", "header_repair", "limits", "geometry", "presentation_defaults", "dependencies", "incompatibilities", "payloads"}, "the manifest");
  if (need(root, "format").kind != Value::Kind::string || str(root, "format") != "segarecomp-patch") fail("E_FIELD_VALUE", "the manifest is not a segarecomp patch manifest");
  if (need(root, "schema_version").kind != Value::Kind::number) fail("E_FIELD_VALUE", "schema_version must be an integer");
  if (num(root, "schema_version") != 3) fail("E_SCHEMA_VERSION", "the manifest is not schema 3");
  Manifest m;
  m.id = str(root, "id");
  if (!id_ok(m.id)) fail("E_FIELD_VALUE", "the manifest id is invalid");
  m.version = str(root, "version");
  if (!semver_ok(m.version)) fail("E_FIELD_VALUE", "the manifest version must be MAJOR.MINOR.PATCH");
  m.name = str(root, "name");
  if (m.name.empty() || m.name.size() > 64 || !patch::detail::printable(m.name)) fail("E_FIELD_VALUE", "the manifest name is invalid");
  m.platform = str(root, "platform");
  const Adapter *adapter = find_adapter(m.platform);
  if (adapter == nullptr) fail("E_PLATFORM_UNKNOWN", "the platform \"" + m.platform + "\" is not known");
  if (root.find("author") != nullptr) {
    m.author = str(root, "author");
    if (m.author.empty() || m.author.size() > 64 || !patch::detail::printable(m.author)) fail("E_FIELD_VALUE", "the manifest author is invalid");
  }
  if (root.find("license") != nullptr) { m.license = str(root, "license"); if (!license_ok(m.license)) fail("E_FIELD_VALUE", "the manifest license is invalid"); }
  if (root.find("purpose") != nullptr) { m.purpose = str(root, "purpose"); if (!license_ok(m.purpose)) fail("E_FIELD_VALUE", "the manifest purpose is invalid"); }

  // source identity (section 5)
  const Value &source = object(need(root, "source"), "source");
  m.source_kind = str(source, "kind");
  if (m.source_kind != "cartridge-image" && m.source_kind != "disc-image") fail("E_FIELD_VALUE", "the source kind \"" + m.source_kind + "\" is not known");
  if (m.source_kind != adapter->source_kind) fail("E_SOURCE_PLATFORM", "the source kind does not match the platform");
  if (m.source_kind == "disc-image") {
    only(source, {"kind", "disc_identity"}, "a disc-image source");
    m.disc_identity = str(source, "disc_identity");
    if (!hex64(m.disc_identity)) fail("E_SOURCE_DIGEST", "disc_identity is not 64 lowercase hex digits");
    const Value &bios = object(need(root, "bios"), "bios");
    m.bios_requirement = str(bios, "requirement");
    if (m.bios_requirement == "digest") {
      only(bios, {"requirement", "sha256s", "native_firmware"}, "a digest bios requirement");
      m.bios_sha256s = string_list(need(bios, "sha256s"), "sha256s");
    } else if (m.bios_requirement == "class") {
      only(bios, {"requirement", "class", "native_firmware"}, "a class bios requirement");
      m.bios_class = str(bios, "class");
    } else {
      fail("E_FIELD_VALUE", "the bios requirement must be digest or class");
    }
    if (bios.find("native_firmware") != nullptr) {   // SEG-154 (ADR 0373): "supported" or absent: one meaning has one spelling (and one package identity)
      if (str(bios, "native_firmware") != "supported") fail("E_FIELD_VALUE", "native_firmware is \"supported\" or absent");
      m.native_firmware = true;
    }
    if (auto r = check_bios_requirement(m)) fail(r->code, r->message);
  } else {
    only(source, {"kind", "revisions"}, "a cartridge-image source");
  }
  const bool disc = m.source_kind == "disc-image";
  static const Value kNoRevisions = [] { Value v; v.kind = Value::Kind::array; return v; }();
  const Value &revs = disc ? kNoRevisions : array(need(source, "revisions"), "revisions");
  if (!disc && (revs.items.empty() || revs.items.size() > kMaxRevisions)) fail("E_SOURCE_DIGEST", "a source declares 1 to 16 revisions");
  std::set<std::string> labels, digests;
  for (const Value &rv : revs.items) {
    object(rv, "a revision");
    only(rv, {"label", "sha256", "mapper"}, "a revision");
    Revision r;
    r.label = str(rv, "label"); r.sha256 = str(rv, "sha256");
    if (!name_token(r.label, 32)) fail("E_FIELD_VALUE", "a revision label must be a token");
    if (!hex64(r.sha256)) fail("E_SOURCE_DIGEST", "a revision sha256 is not 64 lowercase hex digits");
    if (!labels.insert(r.label).second || !digests.insert(r.sha256).second) fail("E_SOURCE_DIGEST", "a revision label or digest is repeated");
    if (m.platform == "master-system") {
      r.mapper = str(rv, "mapper");
      if (r.mapper != "sega" && r.mapper != "rom_only") fail("E_FIELD_VALUE", "the mapper must be sega or rom_only");
    } else if (rv.find("mapper") != nullptr) {
      fail("E_FIELD_UNKNOWN", "a revision mapper exists only on master-system");
    }
    m.revisions.push_back(std::move(r));
  }
  if (!disc && root.find("bios") != nullptr) fail("E_FIELD_UNKNOWN", "bios is forbidden for a cartridge-image source");

  // capabilities (section 6)
  const auto caps = [&](const char *key, std::vector<std::string> &out) {
    if (root.find(key) == nullptr) return;
    out = string_list(root.at(key), key);
    for (std::size_t i = 0; i < out.size(); ++i) {
      if (find_capability(out[i]) == nullptr) fail("E_CAPABILITY_UNKNOWN", "the capability \"" + out[i] + "\" is not in the catalogue");
      if (i > 0 && !(out[i - 1] < out[i])) fail("E_FIELD_VALUE", std::string(key) + " must be sorted ascending without duplicates");
    }
  };
  caps("capabilities", m.capabilities);
  caps("capabilities_optional", m.capabilities_optional);
  for (const std::string &c : m.capabilities_optional)
    if (std::find(m.capabilities.begin(), m.capabilities.end(), c) != m.capabilities.end()) fail("E_FIELD_VALUE", "capabilities_optional repeats a required capability");

  // presentation defaults (as schema 1/2)
  if (const Value *d = root.find("presentation_defaults"); d != nullptr) {
    object(*d, "presentation_defaults");
    if (d->members.empty()) fail("E_FIELD_VALUE", "presentation_defaults is empty");
    only(*d, {"widescreen", "side_style", "dither_blending", "processor_speed", "smooth_motion", "stereo_3d", "volume_3d", "renderer"}, "presentation_defaults");
    if (d->find("widescreen") != nullptr) {
      m.default_widescreen = str(*d, "widescreen");
      if (!is_in(m.default_widescreen, {"original", "extended_backgrounds", "enhanced_gameplay"})) fail("E_FIELD_VALUE", "the presentation_defaults widescreen value is not supported");
    }
    if (d->find("side_style") != nullptr) {
      m.default_side_style = str(*d, "side_style");
      if (!is_in(m.default_side_style, {"comfort", "borders", "raw"})) fail("E_FIELD_VALUE", "the presentation_defaults side_style value is not supported");
    }
    for (const PresentationOption &option : presentation_options()) {
      if (d->find(option.name) == nullptr) continue;
      std::string value = str(*d, option.name);
      if (std::none_of(option.values.begin(), option.values.end(), [&](const char *v) { return value == v; })) fail("E_FIELD_VALUE", std::string("the presentation_defaults ") + option.name + " value is not supported");
      m.default_options.emplace_back(option.name, std::move(value));
    }
  }

  // payloads (section 4). A native-c11 payload without author/abi is a trust failure before any other payload field is judged (schema 3 section 9, vector B).
  const Value &payloads = array(need(root, "payloads"), "payloads");
  for (const Value &pv : payloads.items)
    if (pv.kind == Value::Kind::object && pv.find("kind") != nullptr && pv.at("kind").kind == Value::Kind::string && pv.at("kind").text == "native-c11" && (root.find("author") == nullptr || root.find("abi") == nullptr))
      fail("E_TRUST_UNDECLARED", "a native-c11 payload needs author and abi");
  if (payloads.items.empty() || payloads.items.size() > kMaxPayloads) fail("E_FIELD_VALUE", "payloads holds 1 to 255 entries");
  std::set<std::string> folded;
  for (const Value &pv : payloads.items) {
    Payload p = parse_payload(pv, m.platform);
    std::string lower = p.path;
    for (char &c : lower) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (p.path == "manifest.json" || !folded.insert(lower).second) fail("E_PAYLOAD_DUPLICATE", "a payload path is repeated");
    m.payloads.push_back(std::move(p));
  }

  // reserved keys: present but empty only
  if (const Value *h = root.find("hooks"); h != nullptr) {   // ADR 0298: statically resolved function hooks, strictly sorted by id
    array(*h, "hooks");
    if (h->items.size() > kMaxHooks) fail("E_HOOK_COUNT", "a package declares at most 64 hooks");
    for (const Value &e : h->items) {
      object(e, "a hook");
      only(e, {"id", "symbol", "revision", "cpu", "mode", "reads", "replace", "anchor"}, "a hook");
      Hook hk;
      hk.id = str(e, "id"); hk.symbol = str(e, "symbol"); hk.mode = str(e, "mode");
      hk.cpu = e.find("cpu") != nullptr ? str(e, "cpu") : "m68k";
      if (e.find("revision") != nullptr) hk.revision = str(e, "revision");
      if (e.find("anchor") != nullptr) hk.anchor = str(e, "anchor");
      if (e.find("reads") != nullptr) hk.reads = string_list(e.at("reads"), "reads");
      if (const Value *rv = e.find("replace"); rv != nullptr) {
        object(*rv, "a hook replace contract");
        only(*rv, {"writes", "cost"}, "a hook replace contract");
        hk.has_replace = true;
        if (rv->find("writes") != nullptr) hk.writes = string_list(rv->at("writes"), "writes");
        hk.cost = num32(*rv, "cost");
      }
      m.hooks.push_back(std::move(hk));
    }
    m.has_hooks = true;
  }
  if (const Value *mv = root.find("memory"); mv != nullptr) {   // ADR 0300: declared guest-memory ranges, strictly sorted (canonical)
    array(*mv, "memory");
    if (mv->items.size() > kMaxMemoryRanges) fail("E_MEMORY_COUNT", "a package declares at most 16 memory ranges");
    for (const Value &e : mv->items) {
      object(e, "a memory range");
      only(e, {"revision", "space", "offset", "length", "access"}, "a memory range");
      MemoryRange r;
      if (e.find("revision") != nullptr) r.revision = str(e, "revision");
      r.space = str(e, "space"); r.access = str(e, "access"); r.offset = num32(e, "offset"); r.length = num32(e, "length");
      m.memory.push_back(std::move(r));
    }
  }
  if (const Value *g = root.find("geometry"); g != nullptr) {   // SEG-139-T004 (ADR 0302): the supported aspect range and per-scene component coverage claims
    object(*g, "geometry");
    only(*g, {"aspect_min", "aspect_max", "scenes"}, "geometry");
    for (const char *k : {"aspect_min", "aspect_max"})
      if (g->find(k) != nullptr) {
        (std::string(k) == "aspect_min" ? m.aspect_min : m.aspect_max) = str(*g, k);
        if ((std::string(k) == "aspect_min" ? m.aspect_min : m.aspect_max).empty()) fail("E_GEOMETRY_ASPECT", std::string("geometry ") + k + " is empty");
      }
    if (g->find("scenes") != nullptr) {
      const Value &scenes = array(g->at("scenes"), "scenes");
      if (scenes.items.size() > kMaxGeometryScenes) fail("E_GEOMETRY_SCENE", "a package declares at most 32 geometry scenes");
      for (const Value &sv : scenes.items) {
        object(sv, "a geometry scene");
        only(sv, {"id", "components"}, "a geometry scene");
        GeometryScene sc;
        sc.id = str(sv, "id");
        sc.components = string_list(need(sv, "components"), "components");
        m.geometry_scenes.push_back(std::move(sc));
      }
    }
    m.has_geometry = true;
    if (auto r = check_geometry(m)) fail(r->code, r->message);
  }
  if (const Value *l = root.find("limits"); l != nullptr) {
    object(*l, "limits");
    only(*l, {"luau_memory_bytes", "luau_budget_units"}, "limits");
    if (l->find("luau_memory_bytes") != nullptr) m.luau_memory_bytes = num(*l, "luau_memory_bytes");
    if (l->find("luau_budget_units") != nullptr) m.luau_budget_units = num(*l, "luau_budget_units");
    if (l->members.empty() || m.luau_memory_bytes > kLuauMemoryPolicyMax || m.luau_budget_units > kLuauBudgetPolicyMax ||
        (l->find("luau_memory_bytes") != nullptr && m.luau_memory_bytes == 0) || (l->find("luau_budget_units") != nullptr && m.luau_budget_units == 0))
      fail("E_LIMIT_EXCEEDS_POLICY", "a requested limit is empty, zero or above the policy default");
    m.has_limits = true;
  }

  const bool native = has_kind(m, "native-c11");
  if (const Value *a = root.find("abi"); a != nullptr) {
    object(*a, "abi");
    only(*a, {"native", "minor"}, "abi");
    const std::uint64_t v = num(*a, "native");
    if (a->find("minor") != nullptr) {   // ADR 0320 decision 10: additive; a reader that does not know the key refuses it with E_FIELD_UNKNOWN (the strict `only` above)
      const std::uint64_t minor = num(*a, "minor");
      if (minor == 0) fail("E_FIELD_VALUE", "abi.minor is omitted for minor 0");
      if (minor > kNativeAbiMinor) fail("E_ABI_MINOR_TOO_NEW", "abi.minor " + std::to_string(minor) + " is newer than this release provides (" + std::to_string(kNativeAbiMinor) + ")");
      m.abi_minor = static_cast<unsigned>(minor);
    }
    if (!native) fail("E_FIELD_UNKNOWN", "abi is valid only with a native-c11 payload");
    if (v == 1) fail("E_FIELD_VALUE", "a schema 3 package declares ABI 2; ABI 1 stays schema 2");
    if (v != kNativeAbiMajor) fail("E_ABI_UNSUPPORTED", "the native ABI " + std::to_string(v) + " is not provided by this release");
    m.abi_native = kNativeAbiMajor;
  }
  if (native && (m.author.empty() || m.abi_native == 0)) fail("E_TRUST_UNDECLARED", "a native-c11 payload needs author and abi");
  if (const Value *s = root.find("state_schema"); s != nullptr) {
    if (s->kind != Value::Kind::number || s->number == 0) fail("E_FIELD_VALUE", "state_schema must be 1..2147483647");
    if (!has_capability(m, "state.mod")) fail("E_FIELD_UNKNOWN", "state_schema is valid only with the state.mod capability");
    m.state_schema = static_cast<unsigned>(s->number);
  } else if (has_capability(m, "state.mod")) {
    fail("E_FIELD_MISSING", "state.mod needs state_schema");
  }

  if (const Value *mv = root.find("mappings"); mv != nullptr) {
    array(*mv, "mappings");
    if (mv->items.empty() || mv->items.size() > kMaxMappings) fail("E_FIELD_VALUE", "mappings holds 1 to 64 entries");
    std::set<std::string> ids;
    for (const Value &e : mv->items) {
      Mapping mp = parse_mapping(e);
      if (!ids.insert(mp.id).second) fail("E_FIELD_VALUE", "a mapping id is repeated");
      m.mappings.push_back(std::move(mp));
    }
  }

  if (const Value *sv = root.find("symbols"); sv != nullptr) {   // ADR 0290: per-revision symbols with provenance; strictly sorted by (name, revision)
    array(*sv, "symbols");
    if (sv->items.empty() || sv->items.size() > kMaxSymbols) fail("E_FIELD_VALUE", "symbols holds 1 to 255 entries");
    for (const Value &e : sv->items) {
      object(e, "a symbol");
      if (disc) only(e, {"name", "address", "provenance", "cpu", "module"}, "a disc symbol");
      else only(e, {"name", "revision", "address", "provenance"}, "a symbol");
      Symbol sym;
      sym.name = str(e, "name"); sym.provenance = str(e, "provenance");
      if (disc) { sym.cpu = str(e, "cpu"); sym.module = str(e, "module"); } else sym.revision = str(e, "revision");
      sym.address = static_cast<std::uint32_t>(num(e, "address"));
      if (sym.address >= kMaxImageBytes) fail("E_FIELD_VALUE", "a symbol address must lie inside the largest supported image");
      if (!symbol_name_ok(sym.name)) fail("E_FIELD_VALUE", "a symbol name must be a token of 1 to 64 characters");
      if (!disc && labels.count(sym.revision) == 0) fail("E_SYMBOL_REVISION", "a symbol names a revision that is not declared");
      if (disc) if (auto r = check_disc_symbol(sym)) fail(r->code, r->message);
      if (std::none_of(std::begin(kSymbolProvenance), std::end(kSymbolProvenance), [&](std::string_view v) { return v == sym.provenance; })) fail("E_FIELD_VALUE", "the symbol provenance is not manual, verified or imported-hint");
      if (!m.symbols.empty()) {
        const Symbol &prev = m.symbols.back();
        if (prev.name == sym.name && prev.revision == sym.revision) fail("E_SYMBOL_DUPLICATE", "a symbol repeats a (name, revision) pair");
        if (std::tie(sym.name, sym.revision) < std::tie(prev.name, prev.revision)) fail("E_FIELD_VALUE", "symbols must be sorted by name, then revision");
      }
      m.symbols.push_back(std::move(sym));
    }
  }

  if (root.find("header_repair") != nullptr) {   // ADR 0293: explicit header-repair declaration
    m.header_repair = str(root, "header_repair");
    if (m.header_repair != "genesis-checksum" && m.header_repair != "sms-checksum" && m.header_repair != "none") fail("E_FIELD_VALUE", "header_repair must be genesis-checksum, sms-checksum or none");
    if (m.header_repair == "genesis-checksum" && m.platform != "genesis") fail("E_HEADER_UNSUPPORTED", "genesis-checksum exists only for the Genesis header");
    if (m.header_repair == "sms-checksum" && m.platform != "master-system") fail("E_HEADER_UNSUPPORTED", "sms-checksum exists only for the Master System header");
  }

  for (const char *list : {"dependencies", "incompatibilities"}) {   // ADR 0326: declared relations to other mods, present only when non-empty
    const Value *rv = root.find(list);
    if (rv == nullptr) continue;
    array(*rv, list);
    if (rv->items.empty() || rv->items.size() > kMaxRelations) fail("E_RELATION", std::string(list) + " holds 1 to 16 entries");
    std::vector<ModRelation> &into = std::string_view(list) == "dependencies" ? m.dependencies : m.incompatibilities;
    for (const Value &e : rv->items) {
      object(e, "a mod relation");
      only(e, {"id", "version"}, "a mod relation");
      ModRelation relation;
      relation.id = str(e, "id");
      if (e.find("version") != nullptr) {
        relation.version = str(e, "version");
        if (relation.version.empty()) fail("E_VERSION_RANGE", "a version range is omitted, never empty");
      }
      into.push_back(std::move(relation));
    }
  }
  if (auto r = check_relations(m)) fail(r->code, r->message);
  if (auto r = check_memory(m)) fail(r->code, r->message);   // ADR 0300: space, bounds, revision, capability backing and canonical order
  if (auto r = check_hooks(m)) fail(r->code, r->message);   // ADR 0298: platform/CPU, contract, verified symbols and overlap, for every declared revision

  // combination rules (section 4)
  if (std::count_if(m.payloads.begin(), m.payloads.end(), [](const Payload &p) { return p.kind == "bps-image"; }) > 1) fail("E_PAYLOAD_COMBINATION", "at most one bps-image payload");
  if (std::count_if(m.payloads.begin(), m.payloads.end(), [](const Payload &p) { return p.kind == "rom-edit-set"; }) > 1) fail("E_PAYLOAD_COMBINATION", "at most one rom-edit-set payload (use one edit file; edits of several revisions share it)");
  if (std::count_if(m.payloads.begin(), m.payloads.end(), [](const Payload &p) { return p.kind == "guest-asm"; }) > 1) fail("E_PAYLOAD_COMBINATION", "at most one guest-asm payload (one CPU per package)");
  if (has_kind(m, "bps-image") && (has_kind(m, "rom-edit-set") || has_kind(m, "guest-code") || has_kind(m, "guest-asm"))) fail("E_PAYLOAD_COMBINATION", "bps-image cannot coexist with rom-edit-set, guest-code or guest-asm");
  const bool code = native || has_kind(m, "luau-source");
  for (const std::string &name : m.capabilities) {   // every capability must be consumable by a payload
    const CapabilityInfo *c = find_capability(name);
    if (!code || (!c->luau_bound && !native)) fail("E_CAPABILITY_INCONSISTENT", "the capability \"" + name + "\" needs a " + (c->luau_bound ? "native-c11 or luau-source" : "native-c11") + " payload");
  }
  if (native)   // ADR 0320 decision 2: frame.vdp selects the exact-frame callback timing, so it may only be required; an optional declaration could silently change timing between hosts
    for (const std::string &name : m.capabilities_optional)
      if (name == "frame.vdp") fail("E_CAPABILITY_INCONSISTENT", "frame.vdp selects the exact-frame callback timing and may only be required");
  for (const std::string &name : m.capabilities_optional)
    if (!code) fail("E_CAPABILITY_INCONSISTENT", "the capability \"" + name + "\" needs a native-c11 or luau-source payload");
  if (m.has_hooks && !has_capability(m, "hook.function")) fail("E_CAPABILITY_INCONSISTENT", "hooks needs the hook.function capability");
  if (m.has_limits && !has_kind(m, "luau-source")) fail("E_CAPABILITY_INCONSISTENT", "limits apply only to luau-source payloads");
  bool audio = false;
  for (const Payload &p : m.payloads) audio = audio || p.asset_class == "audio";
  if (audio && m.license.empty()) fail("E_FIELD_MISSING", "a package with audio assets must state its license");
  if (has_kind(m, "disc-track-replace") && m.license.empty()) fail("E_FIELD_MISSING", "a package that replaces a CD-DA track must state the license of its audio");

  for (const Mapping &mp : m.mappings) {
    if (mp.kind == "command" && !has_capability(m, "audio.command.send")) fail("E_CAPABILITY_INCONSISTENT", "a command mapping needs audio.command.send");
    if (mp.kind == "event" && !has_capability(m, "audio.event.read")) fail("E_CAPABILITY_INCONSISTENT", "an event mapping needs audio.event.read");
    if (mp.kind != "asset-binding") continue;
    const Payload *asset = find_payload(m, mp.asset);
    if (asset == nullptr || asset->kind != "asset") fail("E_FIELD_VALUE", "an asset-binding names a path that is not a declared asset");
    const bool pcm = mp.use == "pcm-sample" || mp.use == "enhanced-soundtrack";
    if (pcm ? asset->asset_class != "audio" : asset->asset_class != "data") fail("E_FIELD_VALUE", "the asset class does not fit the declared use");
    if (!mp.revision.empty() && labels.count(mp.revision) == 0) fail("E_SOURCE_DIGEST", "an asset-binding names a revision that is not declared");
    if (mp.use == "enhanced-soundtrack" && !has_capability(m, "audio.host.play")) fail("E_CAPABILITY_INCONSISTENT", "an enhanced-soundtrack binding needs audio.host.play");
  }
  return m;
}

// ---- serialization ----
void put_string(std::string &out, const std::string &s) {
  out.push_back('"');
  for (const char c : s) { if (c == '"' || c == '\\') out.push_back('\\'); out.push_back(c); }
  out.push_back('"');
}
void key(std::string &out, const char *k) { out.push_back('"'); out += k; out += "\":"; }
void kv(std::string &out, const char *k, const std::string &v, bool first = false) { if (!first) out.push_back(','); key(out, k); put_string(out, v); }
void kn(std::string &out, const char *k, std::uint64_t v) { out.push_back(','); key(out, k); out += std::to_string(v); }
void string_array(std::string &out, const std::vector<std::string> &v) {
  out.push_back('[');
  for (std::size_t i = 0; i < v.size(); ++i) { if (i) out.push_back(','); put_string(out, v[i]); }
  out.push_back(']');
}

void emit_payload(std::string &out, const Payload &p) {
  out += '{';
  kv(out, "kind", p.kind, true);
  kn(out, "kind_version", p.kind_version);
  kv(out, "path", p.path);
  kn(out, "size", p.size);
  kv(out, "sha256", p.sha256);
  if (p.kind == "bps-image") kv(out, "target_sha256", p.target_sha256);
  else if (p.kind == "rom-edit-set") kn(out, "edits", p.edits);
  else if (p.kind == "guest-code" || p.kind == "guest-asm") kv(out, "cpu", p.cpu);
  else if (p.kind == "native-c11" || p.kind == "luau-source") kv(out, "role", p.role);
  else if (p.kind == "disc-extent-edit") {
    kn(out, "target", p.disc_target);
    if (p.has_disc_track) kn(out, "track", p.disc_track);
    if (!p.iso_file.empty()) kv(out, "iso_file", p.iso_file);
    kn(out, "start", p.disc_start); kn(out, "length", p.disc_length);
    kv(out, "original_sha256", p.original_sha256); kv(out, "replacement", p.replacement);
    if (!p.code_cpu.empty()) { kv(out, "code_cpu", p.code_cpu); kn(out, "load_address", p.load_address); }
  } else if (p.kind == "disc-track-replace") {
    kn(out, "target", p.disc_target); kn(out, "track", p.disc_track);
    kn(out, "start", p.disc_start); kn(out, "length", p.disc_length);
    kv(out, "original_sha256", p.original_sha256); kv(out, "replacement", p.replacement);
  } else {
    kv(out, "asset_class", p.asset_class);
    if (p.asset_class == "image") { kn(out, "width", p.width); kn(out, "height", p.height); kv(out, "format", p.format); }
    else if (p.asset_class == "data") kv(out, "format", p.format);
    else {
      kv(out, "audio_format", p.audio_format); kn(out, "sample_rate", p.sample_rate); kn(out, "channels", p.channels); kn(out, "frames", p.frames);
      if (p.has_loop) { kn(out, "loop_start", p.loop_start); kn(out, "loop_end", p.loop_end); }
    }
  }
  out += '}';
}

void emit_mapping(std::string &out, const Mapping &m) {
  out += '{';
  kv(out, "id", m.id, true);
  kv(out, "kind", m.kind);
  if (m.kind == "asset-binding") {
    kv(out, "asset", m.asset); kv(out, "target", m.target); kv(out, "use", m.use);
    if (!m.revision.empty()) kv(out, "revision", m.revision);
    if (m.has_site) { kn(out, "offset", m.site_offset); kn(out, "length", m.site_length); }
    if (m.has_bank) kn(out, "bank", m.bank);
    if (m.has_track) kn(out, "track", m.track);
  } else {
    kv(out, "space", m.space); kn(out, "offset", m.offset); kn(out, "width", m.width);
    out += ','; key(out, m.kind == "command" ? "commands" : "events"); out += '[';
    for (std::size_t i = 0; i < m.values.size(); ++i) {
      if (i) out += ',';
      out += '{'; kv(out, "name", m.values[i].first, true); kn(out, "value", m.values[i].second); out += '}';
    }
    out += ']';
  }
  out += '}';
}

std::uint32_t crc(std::span<const std::uint8_t> b) { return patch::crc32(b); }
void le16(std::vector<std::uint8_t> &o, std::uint32_t v) { o.push_back(static_cast<std::uint8_t>(v)); o.push_back(static_cast<std::uint8_t>(v >> 8U)); }
void le32(std::vector<std::uint8_t> &o, std::uint32_t v) { le16(o, v & 0xFFFFU); le16(o, v >> 16U); }

JsonLimits manifest_limits() {
  JsonLimits limits;
  limits.max_items = kMaxPayloads; limits.max_members = 32; limits.max_depth = 5; limits.max_number = 2147483647U;
  limits.allow_slash_escape = false; limits.allow_whitespace = false;
  return limits;
}

// The gate of an archive over 32 MiB: a well-formed manifest whose payloads are all disc kinds. Everything else about it is judged by the one reader afterwards.
bool only_disc_payloads(const std::vector<std::uint8_t> &manifest) {
  Value root;
  std::string error;
  if (manifest.size() > kMaxManifestBytes || !patch::detail::parse_json(std::string_view(reinterpret_cast<const char *>(manifest.data()), manifest.size()), manifest_limits(), root, error)) return false;
  const Value *payloads = root.kind == Value::Kind::object ? root.find("payloads") : nullptr;
  if (payloads == nullptr || payloads->kind != Value::Kind::array) return false;
  return std::all_of(payloads->items.begin(), payloads->items.end(), [](const Value &p) {
    const Value *kind = p.kind == Value::Kind::object ? p.find("kind") : nullptr;
    return kind != nullptr && is_disc_kind(kind->text);
  });
}

Package rejected(std::string code, std::string message) {
  Package p;
  p.rejection = Rejection{std::move(code), std::move(message)};
  return p;
}

// MAJOR.MINOR.PATCH of an already validated version.
std::array<std::uint64_t, 3> version_parts(std::string_view v) {
  std::array<std::uint64_t, 3> out{};
  std::size_t part = 0;
  for (const char c : v) {
    if (c == '.') ++part;
    else out[part] = out[part] * 10 + static_cast<std::uint64_t>(c - '0');
  }
  return out;
}

struct Comparator {
  std::string_view op, version;
};
// Empty result = not a valid range.
std::vector<Comparator> comparators(std::string_view range) {
  std::vector<Comparator> out;
  std::size_t start = 0;
  for (;;) {
    const std::size_t space = range.find(' ', start);
    const std::string_view token = range.substr(start, space == std::string_view::npos ? std::string_view::npos : space - start);
    std::size_t op = 0;
    for (const std::string_view candidate : {">=", "<=", ">", "<", "="})
      if (token.starts_with(candidate)) { op = candidate.size(); break; }
    if (op == 0 || !semver_ok(std::string(token.substr(op))) || out.size() >= kMaxComparators) return {};
    out.push_back({token.substr(0, op), token.substr(op)});
    if (space == std::string_view::npos) return out;
    start = space + 1;
  }
}

}  // namespace

bool version_range_ok(std::string_view range) { return !comparators(range).empty(); }

bool version_satisfies(std::string_view version, std::string_view range) {
  if (!semver_ok(std::string(version))) return false;
  if (range.empty()) return true;
  const std::vector<Comparator> all = comparators(range);
  if (all.empty()) return false;
  const auto have = version_parts(version);
  for (const Comparator &c : all) {
    const auto want = version_parts(c.version);
    const bool holds = c.op == "=" ? have == want : c.op == ">=" ? have >= want : c.op == ">" ? have > want : c.op == "<=" ? have <= want : have < want;
    if (!holds) return false;
  }
  return true;
}

std::optional<Rejection> check_relations(const Manifest &m) {
  for (const std::vector<ModRelation> *list : {&m.dependencies, &m.incompatibilities}) {
    if (list->size() > kMaxRelations) return Rejection{"E_RELATION", "a package declares at most 16 dependencies and 16 incompatibilities"};
    for (std::size_t i = 0; i < list->size(); ++i) {
      const ModRelation &r = (*list)[i];
      if (!id_ok(r.id)) return Rejection{"E_RELATION", "a mod relation names an invalid mod id"};
      if (r.id == m.id) return Rejection{"E_RELATION", "a mod cannot depend on or exclude itself"};
      if (!r.version.empty() && !version_range_ok(r.version)) return Rejection{"E_VERSION_RANGE", "the version range of \"" + r.id + "\" is not 1 to 4 comparators (=, >=, >, <=, < followed by MAJOR.MINOR.PATCH) separated by one space"};
      if (i > 0 && !((*list)[i - 1].id < r.id)) return Rejection{"E_RELATION", "dependencies and incompatibilities are sorted by id and name each mod once"};
    }
  }
  for (const ModRelation &d : m.dependencies)
    for (const ModRelation &x : m.incompatibilities)
      if (d.id == x.id) return Rejection{"E_RELATION", "the mod \"" + d.id + "\" is both required and incompatible"};
  return std::nullopt;
}

std::string trust_class(const Manifest &m) {
  if (has_kind(m, "native-c11")) return "native";
  return has_kind(m, "luau-source") ? "luau" : "data";
}

std::string serialize_manifest(const Manifest &m) {
  std::string o = "{";
  kv(o, "format", "segarecomp-patch", true);
  kn(o, "schema_version", 3);
  kv(o, "id", m.id); kv(o, "version", m.version); kv(o, "name", m.name); kv(o, "platform", m.platform);
  if (!m.author.empty()) kv(o, "author", m.author);
  if (!m.license.empty()) kv(o, "license", m.license);
  if (!m.purpose.empty()) kv(o, "purpose", m.purpose);
  o += ','; key(o, "source"); o += '{'; kv(o, "kind", m.source_kind, true);
  if (m.source_kind == "disc-image") {
    kv(o, "disc_identity", m.disc_identity);
  } else {
    o += ','; key(o, "revisions"); o += '[';
    for (std::size_t i = 0; i < m.revisions.size(); ++i) {
      if (i) o += ',';
      o += '{'; kv(o, "label", m.revisions[i].label, true); kv(o, "sha256", m.revisions[i].sha256);
      if (!m.revisions[i].mapper.empty()) kv(o, "mapper", m.revisions[i].mapper);
      o += '}';
    }
    o += ']';
  }
  o += '}';
  if (m.source_kind == "disc-image") {
    o += ','; key(o, "bios"); o += '{'; kv(o, "requirement", m.bios_requirement, true);
    if (m.bios_requirement == "class") kv(o, "class", m.bios_class);
    else { o += ','; key(o, "sha256s"); string_array(o, m.bios_sha256s); }
    if (m.native_firmware) kv(o, "native_firmware", "supported");
    o += '}';
  }
  if (!m.capabilities.empty()) { o += ','; key(o, "capabilities"); string_array(o, m.capabilities); }
  if (!m.capabilities_optional.empty()) { o += ','; key(o, "capabilities_optional"); string_array(o, m.capabilities_optional); }
  if (m.abi_native != 0) { o += ','; key(o, "abi"); o += "{\"native\":" + std::to_string(m.abi_native) + (m.abi_minor != 0 ? ",\"minor\":" + std::to_string(m.abi_minor) : std::string()) + "}"; }
  if (m.state_schema != 0) kn(o, "state_schema", m.state_schema);
  if (m.has_hooks) {
    o += ','; key(o, "hooks"); o += '[';
    for (std::size_t i = 0; i < m.hooks.size(); ++i) {
      const Hook &h = m.hooks[i];
      if (i) o += ',';
      o += '{'; kv(o, "id", h.id, true); kv(o, "symbol", h.symbol);
      if (!h.revision.empty()) kv(o, "revision", h.revision);
      kv(o, "cpu", h.cpu.empty() ? "m68k" : h.cpu); kv(o, "mode", h.mode);
      if (!h.anchor.empty()) kv(o, "anchor", h.anchor);
      if (!h.reads.empty()) { o += ','; key(o, "reads"); string_array(o, h.reads); }
      if (h.has_replace) { o += ','; key(o, "replace"); o += '{'; key(o, "writes"); string_array(o, h.writes); o += ','; key(o, "cost"); o += std::to_string(h.cost); o += '}'; }
      o += '}';
    }
    o += ']';
  }
  if (!m.memory.empty()) {
    o += ','; key(o, "memory"); o += '[';
    for (std::size_t i = 0; i < m.memory.size(); ++i) {
      const MemoryRange &r = m.memory[i];
      if (i) o += ',';
      o += '{';
      bool first = true;
      if (!r.revision.empty()) { kv(o, "revision", r.revision, true); first = false; }
      kv(o, "space", r.space, first); kn(o, "offset", r.offset); kn(o, "length", r.length); kv(o, "access", r.access);
      o += '}';
    }
    o += ']';
  }
  if (!m.mappings.empty()) {
    o += ','; key(o, "mappings"); o += '[';
    for (std::size_t i = 0; i < m.mappings.size(); ++i) { if (i) o += ','; emit_mapping(o, m.mappings[i]); }
    o += ']';
  }
  if (!m.symbols.empty()) {
    o += ','; key(o, "symbols"); o += '[';
    for (std::size_t i = 0; i < m.symbols.size(); ++i) {
      const Symbol &y = m.symbols[i];
      if (i) o += ',';
      o += '{'; kv(o, "name", y.name, true);
      if (m.source_kind != "disc-image") kv(o, "revision", y.revision);
      kn(o, "address", y.address); o += ','; key(o, "provenance"); put_string(o, y.provenance);
      if (m.source_kind == "disc-image") { kv(o, "cpu", y.cpu); kv(o, "module", y.module); }
      o += '}';
    }
    o += ']';
  }
  if (!m.header_repair.empty()) { o += ','; key(o, "header_repair"); put_string(o, m.header_repair); }
  if (m.has_limits) {
    o += ','; key(o, "limits"); o += '{';
    bool first = true;
    if (m.luau_memory_bytes != 0) { key(o, "luau_memory_bytes"); o += std::to_string(m.luau_memory_bytes); first = false; }
    if (m.luau_budget_units != 0) { if (!first) o += ','; key(o, "luau_budget_units"); o += std::to_string(m.luau_budget_units); }
    o += '}';
  }
  if (m.has_geometry) {
    o += ','; key(o, "geometry"); o += '{';
    if (!m.aspect_min.empty()) { kv(o, "aspect_min", m.aspect_min, true); }
    if (!m.aspect_max.empty()) { kv(o, "aspect_max", m.aspect_max, m.aspect_min.empty()); }
    if (!m.aspect_min.empty() || !m.aspect_max.empty()) o += ',';
    key(o, "scenes"); o += '[';
    for (std::size_t i = 0; i < m.geometry_scenes.size(); ++i) {
      const GeometryScene &sc = m.geometry_scenes[i];
      if (i) o += ',';
      o += '{'; kv(o, "id", sc.id, true); o += ','; key(o, "components"); o += '[';
      for (std::size_t j = 0; j < sc.components.size(); ++j) { if (j) o += ','; put_string(o, sc.components[j]); }
      o += "]}";
    }
    o += "]}";
  }
  if (!m.default_widescreen.empty() || !m.default_side_style.empty() || !m.default_options.empty()) {
    o += ','; key(o, "presentation_defaults"); o += '{';
    if (!m.default_widescreen.empty()) kv(o, "widescreen", m.default_widescreen, true);
    if (!m.default_side_style.empty()) kv(o, "side_style", m.default_side_style, m.default_widescreen.empty());
    bool first = m.default_widescreen.empty() && m.default_side_style.empty();
    for (const auto &[name, value] : m.default_options) { kv(o, name.c_str(), value, first); first = false; }
    o += '}';
  }
  for (const bool required : {true, false}) {   // ADR 0326: omitted when empty, so every earlier manifest keeps its canonical bytes
    const std::vector<ModRelation> &list = required ? m.dependencies : m.incompatibilities;
    if (list.empty()) continue;
    o += ','; key(o, required ? "dependencies" : "incompatibilities"); o += '[';
    for (std::size_t i = 0; i < list.size(); ++i) {
      if (i) o += ',';
      o += '{'; kv(o, "id", list[i].id, true);
      if (!list[i].version.empty()) kv(o, "version", list[i].version);
      o += '}';
    }
    o += ']';
  }
  o += ','; key(o, "payloads"); o += '[';
  for (std::size_t i = 0; i < m.payloads.size(); ++i) { if (i) o += ','; emit_payload(o, m.payloads[i]); }
  o += "]}";
  return o;
}

std::string content_digest(const Manifest &m) {
  std::vector<const Payload *> sorted;
  for (const Payload &p : m.payloads) sorted.push_back(&p);
  std::sort(sorted.begin(), sorted.end(), [](const Payload *a, const Payload *b) { return a->path < b->path; });
  std::string text = "segarecomp.mod.content.v1\nplatform " + m.platform + "\n";
  for (const Payload *p : sorted)
    text += "payload " + p->kind + " " + std::to_string(p->kind_version) + " " + p->path + " size " + std::to_string(p->size) + " sha256 " + p->sha256 + "\n";
  for (const Payload *p : sorted) {   // ADR 0328: these fields decide which disc bytes the build writes
    if (!is_disc_kind(p->kind)) continue;
    text += "disc " + p->path + " " + std::to_string(p->disc_target) + " " + (p->has_disc_track ? std::to_string(p->disc_track) : std::string("-")) + " " + (p->iso_file.empty() ? std::string("-") : p->iso_file) + " " +
            std::to_string(p->disc_start) + " " + std::to_string(p->disc_length) + " " + p->original_sha256 + " " + p->replacement + " " + (p->code_cpu.empty() ? std::string("-") : p->code_cpu) + " " + std::to_string(p->load_address) + "\n";
  }
  if (!m.header_repair.empty()) text += "header_repair " + m.header_repair + "\n";   // decides which bytes the build writes
  for (const Hook &h : m.hooks) {   // hooks decide which generated code runs
    text += "hook " + h.id + " " + h.symbol + " " + h.revision + " " + (h.cpu.empty() ? "m68k" : h.cpu) + " " + h.mode + " reads";
    for (const std::string &n : h.reads) text += " " + n;
    text += " writes";
    for (const std::string &n : h.writes) text += " " + n;
    text += " cost " + std::to_string(h.cost);
    if (!h.anchor.empty()) text += " anchor " + h.anchor;   // only a hook that declares one differs from the previous identity text
    text += "\n";
  }
  for (const MemoryRange &r : m.memory) text += "memory " + r.revision + " " + r.space + " " + std::to_string(r.offset) + " " + std::to_string(r.length) + " " + r.access + "\n";   // ranges decide what a scheduled mod may touch
  for (const Mapping &mp : m.mappings) {   // command/event mappings decide which guest bytes a scheduled mod writes and observes (SEG-145-T008)
    if (mp.kind != "command" && mp.kind != "event") continue;
    text += "mapping " + mp.id + " " + mp.kind + " " + mp.space + " " + std::to_string(mp.offset) + " " + std::to_string(mp.width);
    for (const auto &v : mp.values) text += " " + v.first + "=" + std::to_string(v.second);
    text += "\n";
  }
  for (const Symbol &y : m.symbols) text += "symbol " + y.name + " " + y.revision + " " + std::to_string(y.address) + " " + y.provenance + (y.cpu.empty() ? std::string() : " " + y.cpu + " " + y.module) + "\n";   // symbols decide where edits land
  return sha256_hex(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(text.data()), text.size()));
}

Package read_package(std::span<const std::uint8_t> zip) {
  try {
    patch::detail::ZipPolicy policy;
    const bool large = zip.size() > kMaxArchiveBytes;   // legal only for a package of disc payloads (checked once the manifest is known); a smaller archive keeps the cartridge limits
    policy.max_entries = kMaxArchiveEntries;
    policy.archive_limit = large ? kMaxDiscArchiveBytes : kMaxArchiveBytes;
    policy.manifest_limit = kMaxImageBytes;   // the 64 KiB manifest cap is E_MANIFEST_SYNTAX below; the archive layer only bounds memory
    policy.entry_limit = kMaxDiscPayloadBytes;   // the largest kind cap (total_limit still bounds memory); the cartridge entry limit is applied per kind once the manifest is known
    if (large) policy.manifest_gate = only_disc_payloads;
    policy.total_limit = large ? kMaxDiscArchiveBytes : 48U << 20U;
    policy.max_ratio = 256;
    policy.fold_case_duplicates = true;
    policy.name_ok = [](const std::string &n) { return v3_path_ok(n); };
    std::map<std::string, patch::detail::ZipEntry> entries;
    std::string error;
    const char *code = "E_ARCHIVE_ENTRY";
    if (zip.size() > kMaxDiscArchiveBytes) return rejected("E_ARCHIVE_SIZE", "the archive is larger than allowed");
    if (!patch::detail::read_zip(zip, policy, entries, error, &code)) return rejected(code, error);
    const auto man = entries.find("manifest.json");
    if (man == entries.end()) return rejected("E_ARCHIVE_ENTRY", "the package has no manifest.json");
    if (man->second.data.size() > kMaxManifestBytes) return rejected("E_MANIFEST_SYNTAX", "the manifest is larger than allowed");
    const JsonLimits limits = manifest_limits();
    Value root;
    std::string json_error;
    if (!patch::detail::parse_json(std::string_view(reinterpret_cast<const char *>(man->second.data.data()), man->second.data.size()), limits, root, json_error))
      return rejected("E_MANIFEST_SYNTAX", json_error);
    Package out;
    out.manifest = parse_manifest(root);
    const Manifest &m = out.manifest;
    for (const auto &e : entries) {
      const bool disc_payload = std::any_of(m.payloads.begin(), m.payloads.end(), [&](const Payload &p) { return p.path == e.first && is_disc_kind(p.kind); });
      if (!disc_payload && e.second.data.size() > kMaxImageBytes) return rejected("E_ARCHIVE_SIZE", "an archive entry is larger than allowed");
    }

    // archive entries must be exactly the manifest plus the declared payloads
    std::set<std::string> declared;
    for (const Payload &p : m.payloads) declared.insert(p.path);
    for (const auto &e : entries) if (e.first != "manifest.json" && declared.count(e.first) == 0) return rejected("E_ARCHIVE_ENTRY", "the archive holds an entry the manifest does not name");
    // per-kind caps and verification of every payload
    std::size_t native_n = 0, native_total = 0, luau_n = 0, luau_total = 0, asset_n = 0, guest_total = 0, disc_total = 0;
    for (const Payload &p : m.payloads) {
      const auto it = entries.find(p.path);
      if (it == entries.end()) return rejected("E_ARCHIVE_ENTRY", "a payload named by the manifest is missing from the archive");
      if (it->second.data.size() != p.size) return rejected("E_ARCHIVE_SIZE", "a payload size differs from the manifest");
      if (sha256_hex(it->second.data) != p.sha256) return rejected("E_PAYLOAD_DIGEST", "a payload SHA-256 differs from the manifest");
      const std::size_t n = it->second.data.size();
      const auto cap = [&](bool ok) { if (!ok) fail("E_PAYLOAD_CAP", "the payload \"" + p.path + "\" exceeds its kind cap"); };
      if (p.kind == "bps-image") cap(n <= kMaxImageBytes);
      else if (p.kind == "rom-edit-set") {
        cap(n <= kMaxRomEditBytes && p.edits <= kMaxRomEdits);
        if (auto r = check_rom_edit_set(m, it->second.data, p.edits)) fail(r->code, r->message);   // syntax, count, per-revision symbols and overlap
      }
      else if (p.kind == "guest-code" || p.kind == "guest-asm") { guest_total += n; cap(guest_total <= kMaxGuestCodeBytes); }
      else if (is_disc_kind(p.kind)) { disc_total += n; cap(n <= kMaxDiscPayloadBytes && disc_total <= kMaxDiscPackageBytes); }
      else if (p.kind == "native-c11") { native_total += n; cap(++native_n <= kMaxNativeFiles && n <= kMaxNativeFileBytes && native_total <= kMaxNativeTotalBytes); }
      else if (p.kind == "luau-source") {
        luau_total += n; cap(++luau_n <= kMaxLuauFiles && n <= kMaxLuauFileBytes && luau_total <= kMaxLuauTotalBytes);
        for (const std::uint8_t b : it->second.data) if (b == 0 || (b < 0x20 && b != '\t' && b != '\n' && b != '\r') || b == 0x7F) fail("E_LUAU_BYTECODE", "a luau-source payload is not Luau text");
      } else { cap(++asset_n <= kMaxAssets && n <= kMaxAssetBytes); }
      if (p.kind == "asset" && p.asset_class == "audio") {
        const Wav w = parse_wav_pcm_s16le(it->second.data);
        if (!w.ok) fail("E_FIELD_VALUE", "an audio asset is not a valid wav-pcm-s16le file: " + w.error);
        if (w.sample_rate != p.sample_rate || w.channels != p.channels || w.frames != p.frames) fail("E_FIELD_VALUE", "an audio asset does not match its declared rate, channels or frames");
      }
      out.files.emplace(p.path, it->second.data);
    }
    if (auto r = check_disc_overlap(m)) return rejected(r->code, r->message);
    for (const Payload &p : m.payloads) {   // guest assembly: syntax, assembly, static validation, placement and collisions for EVERY declared revision (ADR 0292)
      if (p.kind != "guest-asm") continue;
      const auto edit = std::find_if(m.payloads.begin(), m.payloads.end(), [](const Payload &q) { return q.kind == "rom-edit-set"; });
      const std::span<const std::uint8_t> edit_text = edit == m.payloads.end() ? std::span<const std::uint8_t>{} : std::span<const std::uint8_t>(out.files.at(edit->path));
      if (auto r = check_guest_asm(m, p.cpu, out.files.at(p.path), edit_text)) return rejected(r->code, r->message);
    }
    if (auto r = check_native_sources(m, out.files, *find_adapter(m.platform))) return rejected(r->code, r->message);   // the package itself must satisfy the source policy
    out.identity = sha256_hex(man->second.data);
    out.content_digest = content_digest(m);
    out.ok = true;
    return out;
  } catch (const Fail &f) {
    return rejected(f.code, f.message);
  }
}

Package read_package_file(const std::filesystem::path &path) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(path, ec)) return rejected("E_ARCHIVE_ENTRY", "the package is not a regular file");
  const std::uintmax_t size = std::filesystem::file_size(path, ec);
  if (ec || size > kMaxDiscArchiveBytes) return rejected("E_ARCHIVE_SIZE", "the package is unreadable or larger than allowed");
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
  std::ifstream in(path, std::ios::binary);
  if (!in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) return rejected("E_ARCHIVE_ENTRY", "the package cannot be read");
  return read_package(bytes);
}

std::vector<std::uint8_t> pack_package(const Manifest &manifest, const std::map<std::string, std::vector<std::uint8_t>> &files) {
  const std::string mtext = serialize_manifest(manifest);
  std::vector<std::pair<std::string, std::vector<std::uint8_t>>> entries;
  entries.emplace_back("manifest.json", std::vector<std::uint8_t>(mtext.begin(), mtext.end()));
  for (const auto &f : files) entries.emplace_back(f.first, f.second);   // std::map iterates in byte order of the path
  std::vector<std::uint8_t> out, directory;
  for (const auto &[name, data] : entries) {
    const std::uint32_t offset = static_cast<std::uint32_t>(out.size()), c = crc(data), size = static_cast<std::uint32_t>(data.size());
    const auto header = [&](std::vector<std::uint8_t> &o, bool central) {
      le32(o, central ? 0x02014B50U : 0x04034B50U);
      if (central) le16(o, 20);          // version made by (DOS, 2.0)
      le16(o, 20); le16(o, 0); le16(o, 0);   // version needed, flags, method stored
      le16(o, 0); le16(o, 0x21);         // DOS time 00:00:00, date 1980-01-01
      le32(o, c); le32(o, size); le32(o, size);
      le16(o, static_cast<std::uint32_t>(name.size())); le16(o, 0);
      if (central) { le16(o, 0); le16(o, 0); le16(o, 0); le32(o, 0); le32(o, offset); }
      o.insert(o.end(), name.begin(), name.end());
    };
    header(out, false);
    out.insert(out.end(), data.begin(), data.end());
    header(directory, true);
  }
  const std::uint32_t cd_offset = static_cast<std::uint32_t>(out.size());
  out.insert(out.end(), directory.begin(), directory.end());
  le32(out, 0x06054B50U); le16(out, 0); le16(out, 0);
  le16(out, static_cast<std::uint32_t>(entries.size())); le16(out, static_cast<std::uint32_t>(entries.size()));
  le32(out, static_cast<std::uint32_t>(directory.size())); le32(out, cd_offset); le16(out, 0);
  return out;
}

namespace {
// Space sizes and guest byte order (mod-platform-adapters.md section 3). Big-endian spaces require width-aligned offsets for 16/32-bit accesses.
struct SpaceInfo {
  std::string_view name;
  std::uint32_t bytes;
  bool big_endian;
};
constexpr SpaceInfo kSpaces[] = {{"m68k.work_ram", 65536, true}, {"z80.ram", 8192, false}, {"z80.work_ram", 8192, false}, {"z80.cart_ram", 32768, false},
                                 {"main.work_ram", 65536, true}, {"main.word_ram", 262144, true}, {"sub.prg_ram", 524288, true}};
}  // namespace

const Mapping *find_audio_mapping(const Manifest &m, std::string_view kind, std::string_view id) {
  for (const Mapping &mp : m.mappings)
    if (mp.kind == kind && mp.id == id) return &mp;
  return nullptr;
}

// SEG-145-T008/T013: the one space a platform's audio mappings may name is its writable work RAM (never an audio bus, a chip or a read-only or ownership-dependent space).
bool audio_mapping_servable(const Adapter &adapter, const Mapping &mp) {
  return mp.space == adapter.writable_space && mp.width <= adapter_audio_width_limit(adapter) && (mp.kind == "event" || (mp.kind == "command" && (mp.id == "sfx" || mp.id == "music")));
}

bool audio_capability_servable(const Manifest &m, std::string_view capability) {
  const std::string_view kind = capability == "audio.command.send" ? "command" : capability == "audio.event.read" ? "event" : "";
  if (kind.empty()) return true;
  const Adapter *adapter = find_adapter(m.platform);
  return adapter != nullptr && std::any_of(m.mappings.begin(), m.mappings.end(), [&](const Mapping &mp) { return mp.kind == kind && audio_mapping_servable(*adapter, mp); });
}

std::optional<Rejection> check_audio_interface(const Manifest &m) {
  const auto declares = [](const std::vector<std::string> &list, std::string_view name) { return std::find(list.begin(), list.end(), name) != list.end(); };
  const bool send_required = declares(m.capabilities, "audio.command.send"), read_required = declares(m.capabilities, "audio.event.read");
  const bool send = send_required || declares(m.capabilities_optional, "audio.command.send"), read = read_required || declares(m.capabilities_optional, "audio.event.read");
  if (!send && !read) return std::nullopt;
  if (auto r = check_adapter(m)) return r;
  const Adapter &adapter = *find_adapter(m.platform);   // check_adapter refused an unknown platform
  std::size_t rows = 0;
  for (const Mapping &mp : m.mappings) {
    if (mp.kind != "command" && mp.kind != "event") continue;
    if (audio_mapping_servable(adapter, mp)) {
      rows += mp.values.size();
    } else if (mp.kind == "command" ? send_required : read_required) {   // an unservable mapping of an OPTIONAL capability is ignored, never emitted
      if (mp.space != adapter.writable_space)
        return Rejection{"E_AUDIO_TARGET", "the audio API serves mappings in " + std::string(adapter.writable_space) + " only (mapping \"" + mp.id + "\" names " + mp.space + ")"};
      if (mp.width > adapter_audio_width_limit(adapter))
        return Rejection{"E_AUDIO_TARGET", "a " + std::string(adapter.platform) + " audio mapping is 1 or 2 bytes wide (mapping \"" + mp.id + "\")"};
      return Rejection{"E_AUDIO_TARGET", "a command mapping of the audio API has the id \"sfx\" or \"music\", not \"" + mp.id + "\""};
    }
  }
  if (rows > kMaxAudioRows) return Rejection{"E_AUDIO_TARGET", "the audio mappings declare more than 128 values in total"};
  if (send_required && !audio_capability_servable(m, "audio.command.send")) return Rejection{"E_AUDIO_TARGET", "audio.command.send is required but no command mapping \"sfx\" or \"music\" is declared: there is no verified audio interface"};
  if (read_required && !audio_capability_servable(m, "audio.event.read")) return Rejection{"E_AUDIO_TARGET", "audio.event.read is required but no event mapping is declared: there is no verified audio interface"};
  return std::nullopt;
}

std::optional<Rejection> check_adapter(const Manifest &m) {
  const Adapter *adapter = find_adapter(m.platform);
  if (adapter == nullptr) return Rejection{"E_PLATFORM_UNKNOWN", "the platform \"" + m.platform + "\" has no registered adapter"};
  if (m.source_kind != adapter->source_kind) return Rejection{"E_SOURCE_PLATFORM", "the source kind does not match the platform"};
  if (auto r = check_capabilities(*adapter, m.capabilities, m.capabilities_optional)) return r;
  const auto in_list = [](std::span<const std::string_view> list, const std::string &s) { return std::find(list.begin(), list.end(), s) != list.end(); };
  for (const Mapping &mp : m.mappings) {
    if (mp.kind != "asset-binding" && std::none_of(std::begin(kSpaces), std::end(kSpaces), [&](const SpaceInfo &sp) { return sp.name == mp.space; }))
      return Rejection{"E_FIELD_VALUE", "the mapping space \"" + mp.space + "\" is not a known space"};
    if (mp.kind == "command" && mp.space != adapter->writable_space) return Rejection{"E_SPACE_READONLY", "the command mapping space \"" + mp.space + "\" is not mod-writable on " + m.platform};
    if (mp.kind == "event" && !in_list(adapter->readable_spaces, mp.space)) return Rejection{"E_SPACE_UNKNOWN", "the event mapping space \"" + mp.space + "\" is not readable on " + m.platform};
    if (mp.kind != "asset-binding") {
      for (const SpaceInfo &sp : kSpaces) {
        if (sp.name != mp.space) continue;
        if (static_cast<std::uint64_t>(mp.offset) + mp.width > sp.bytes) return Rejection{"E_ACCESS_RANGE", "the mapping \"" + mp.id + "\" lies outside " + mp.space};
        if (sp.big_endian && mp.width > 1 && mp.offset % mp.width != 0) return Rejection{"E_ACCESS_ALIGNMENT", "the mapping \"" + mp.id + "\" is not aligned to its width"};
      }
    }
    if (mp.kind == "asset-binding" && (mp.use == "pcm-sample" || mp.use == "enhanced-soundtrack") && adapter->audio_conversions.empty())
      return Rejection{"E_CAPABILITY_UNSUPPORTED", "this platform has no PCM adapter for the declared audio use"};
  }
  return std::nullopt;
}

}  // namespace segarecomp::mod
