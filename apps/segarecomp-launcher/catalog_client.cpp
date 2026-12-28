#include "catalog_client.hpp"

#include "json_lite.hpp"
#include "private_file.hpp"
#include "process_tree.hpp"
#include "process_tree.hpp"
#include "segarecomp/luau_api.hpp"
#include "segarecomp/mod.hpp"
#include "segarecomp/patch.hpp"
#include "segarecomp/sha256.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <set>
#include <system_error>

namespace fs = std::filesystem;

namespace launcher::remote {

namespace {

// ---------------------------------------------------------------- strict entry reading

bool lower_hex(const std::string &s, std::size_t n) {
  return s.size() == n && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool digit(char c) { return c >= '0' && c <= '9'; }

// [a-z0-9]+(-[a-z0-9]+)*
bool slug(const std::string &s) {
  if (s.empty() || s.size() > 128 || s.front() == '-' || s.back() == '-' || s.find("--") != std::string::npos) return false;
  return std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || digit(c) || c == '-'; });
}

// A numeric component without a leading zero.
bool take_number(const std::string &s, std::size_t &at) {
  const std::size_t begin = at;
  while (at < s.size() && digit(s[at])) ++at;
  return at > begin && at - begin <= 9 && (s[begin] != '0' || at - begin == 1);
}

bool core_version(const std::string &s, std::size_t &at) {
  for (int part = 0; part < 3; ++part) {
    if (part != 0 && (at >= s.size() || s[at++] != '.')) return false;
    if (!take_number(s, at)) return false;
  }
  return true;
}

bool semver(const std::string &s) {
  std::size_t at = 0;
  if (s.size() > 64 || !core_version(s, at)) return false;
  if (at == s.size()) return true;
  if (s[at++] != '-' || at == s.size() || s.back() == '.') return false;
  for (std::size_t i = at; i < s.size(); ++i) {
    const char c = s[i];
    if (!(digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '.')) return false;
    if (c == '.' && (i == at || s[i - 1] == '.')) return false;
  }
  return true;
}

// The plain release version a catalog_format 3 entry may require: MAJOR.MINOR.PATCH, nothing else (no 'v', no pre-release, no build metadata, no operator).
bool release_version(const std::string &s) {
  std::size_t at = 0;
  return s.size() <= 32 && core_version(s, at) && at == s.size();
}

// A running product version: MAJOR.MINOR.PATCH[-prerelease][+build]. Returns the part SemVer precedence compares (build metadata dropped), or "" when it does not parse.
std::string comparable_running_version(std::string_view running) {
  std::string s(running);
  if (s.size() > 128) return {};
  if (const auto plus = s.find('+'); plus != std::string::npos) {
    const std::string build = s.substr(plus + 1);
    if (build.empty() || build.front() == '.' || build.back() == '.' || build.find("..") != std::string::npos) return {};
    if (!std::all_of(build.begin(), build.end(), [](char c) { return digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '.'; })) return {};
    s.resize(plus);
  }
  return semver(s) ? s : std::string();
}

// Well-formed UTF-8 without control characters: catalog text is drawn in the launcher, so it can never forge a line or hide one.
bool clean_text(const std::string &s) {
  for (std::size_t i = 0; i < s.size();) {
    const auto c = static_cast<unsigned char>(s[i]);
    std::size_t n = 0;
    unsigned code = 0, floor = 0;
    if (c < 0x80U) { n = 1; code = c; }
    else if ((c & 0xE0U) == 0xC0U) { n = 2; code = c & 0x1FU; floor = 0x80U; }
    else if ((c & 0xF0U) == 0xE0U) { n = 3; code = c & 0x0FU; floor = 0x800U; }
    else if ((c & 0xF8U) == 0xF0U) { n = 4; code = c & 0x07U; floor = 0x10000U; }
    else return false;
    if (i + n > s.size()) return false;
    for (std::size_t k = 1; k < n; ++k) {
      const auto t = static_cast<unsigned char>(s[i + k]);
      if ((t & 0xC0U) != 0x80U) return false;
      code = (code << 6U) | (t & 0x3FU);
    }
    if (code < floor || code > 0x10FFFFU || (code >= 0xD800U && code <= 0xDFFFU)) return false;
    if (code < 0x20U || (code >= 0x7FU && code <= 0x9FU)) return false;
    if ((code >= 0x202AU && code <= 0x202EU) || (code >= 0x2066U && code <= 0x2069U)) return false;   // bidirectional overrides
    i += n;
  }
  return true;
}

struct Reader {
  const json::Value &object;
  std::string error;

  bool fail(const std::string &message) {
    if (error.empty()) error = message;
    return false;
  }
  const json::Value *need(const char *key) {
    const json::Value *v = object.get(key);
    if (v == nullptr) fail(std::string("missing field '") + key + "'");
    return v;
  }
  std::string text_of(const json::Value &v, const char *key) {
    if (v.kind != json::Value::Kind::string || v.string.empty() || v.string.size() > kMaxTextBytes || !clean_text(v.string)) {
      fail(std::string("field '") + key + "' is not a bounded plain text");
      return {};
    }
    return v.string;
  }
  std::string text(const char *key) {
    const json::Value *v = need(key);
    return v == nullptr ? std::string() : text_of(*v, key);
  }
  std::string one_of(const char *key, std::initializer_list<const char *> allowed) {
    const std::string v = text(key);
    for (const char *a : allowed)
      if (v == a) return v;
    fail(std::string("field '") + key + "' has an unknown value");
    return {};
  }
  std::string digest(const char *key) {
    const std::string v = text(key);
    if (!lower_hex(v, 64)) fail(std::string("field '") + key + "' is not a SHA-256 digest");
    return v;
  }
  long long integer(const char *key, long long low, long long high) {
    const json::Value *v = need(key);
    if (v == nullptr || v->kind != json::Value::Kind::integer || v->integer < low || v->integer > high) {
      fail(std::string("field '") + key + "' is not an integer in range");
      return low;
    }
    return v->integer;
  }
  bool boolean(const char *key) {
    const json::Value *v = need(key);
    if (v != nullptr && v->kind != json::Value::Kind::boolean) fail(std::string("field '") + key + "' is not a boolean");
    return v != nullptr && v->boolean;
  }
  std::vector<std::string> texts(const char *key) {
    std::vector<std::string> out;
    const json::Value *v = need(key);
    if (v == nullptr) return out;
    if (!v->is_array() || v->items.size() > kMaxListItems) { fail(std::string("field '") + key + "' is not a bounded list"); return out; }
    for (const auto &item : v->items) out.push_back(text_of(item, key));
    return out;
  }
  bool only(const std::set<std::string_view> &allowed) {
    for (const auto &key : object.keys)
      if (allowed.count(key) == 0) return fail("unknown field '" + (clean_text(key) && key.size() <= 64 ? key : std::string("?")) + "'");
    return true;
  }
};

std::string read_entry(const json::Value &value, int format, const Policy &policy, Entry &e) {
  if (!value.is_object()) return "an entry is not an object";
  Reader r{value, {}};
  e.schema_version = static_cast<int>(r.integer("schema_version", 1, 3));
  if (!r.error.empty()) return r.error;
  const bool mod = e.schema_version == 3;
  if (mod && format == 1) return "catalog_format 1 has no schema 3 entries";
  std::set<std::string_view> allowed = {"id", "version", "name", "schema_version", "native_abi", "capabilities", "trust", "executable_code", "package_sha256", "package_size",
                                        "package_identity", "license", "evidence_tier", "gameplay", "supported_scope", "limitations", "superseded_by", "asset", "platform",
                                        "source_identity_kind", "bios_requirement", "game", "game_path", "release", "source_revision", "build", "source_path"};
  if (mod) allowed.insert("images");
  else allowed.insert({"revision", "region", "source_image_sha256", "patched_image_sha256", "bps_sha256", "native_source_sha256", "default_widescreen", "default_side_style",
                       "widescreen_width_max", "license_declared_in_package"});
  if (format >= 4) allowed.insert("presentation");
  if (format >= 3) allowed.insert("minimum_product_version");   // ADR 0351: a format 1/2 document with it is refused as an unknown field
  if (format < 4) {   // ADR 0404: a format 4 reader ignores a field it does not know
    if (!r.only(allowed)) return r.error;
  }

  e.id = r.text("id");
  e.version = r.text("version");
  e.name = r.text("name");
  if (format >= 4) e.platform = r.one_of("platform", {"genesis", "master-system", "game-gear", "sega-cd", "saturn"});
  else e.platform = r.one_of("platform", {"genesis", "master-system", "game-gear", "sega-cd"});
  e.identity_kind = r.one_of("source_identity_kind", {"cartridge-image-sha256", "disc-image-identity"});
  e.bios_requirement = r.one_of("bios_requirement", {"none", "required", "optional"});
  e.game = r.text("game");
  (void)r.text("game_path");
  e.release = r.text("release");
  // ADR 0415: a Luau package is listed from format 4 on, whose readers leave out an entry they cannot read instead of refusing the list.
  if (format >= 4) e.trust = r.one_of("trust", {"data-only", "trusted-native-source", "trusted-luau-source"});
  else e.trust = r.one_of("trust", {"data-only", "trusted-native-source"});
  e.executable_code = r.boolean("executable_code");
  e.package_sha256 = r.digest("package_sha256");
  e.package_size = static_cast<std::uint64_t>(r.integer("package_size", 1, 1LL << 40));
  e.package_identity = r.digest("package_identity");
  e.license = mod ? r.one_of("license", {"MIT", "MPL-2.0"}) : r.one_of("license", {"MIT", "MPL-2.0", "not applicable (data-only BPS)"});
  e.evidence_tier = r.one_of("evidence_tier", {"synthetic-only", "maintainer-attested", "automated"});
  e.gameplay = r.text("gameplay");
  e.supported_scope = r.text("supported_scope");
  e.limitations = r.texts("limitations");
  if (value.get("capabilities") != nullptr) e.capabilities = r.texts("capabilities");
  if (const json::Value *abi = value.get("native_abi"); abi != nullptr && abi->kind != json::Value::Kind::null)
    e.native_abi = static_cast<unsigned>(r.integer("native_abi", 1, 2));
  if (value.get("superseded_by") != nullptr) e.superseded_by = r.text("superseded_by");
  if (value.get("minimum_product_version") != nullptr) e.minimum_product_version = r.text("minimum_product_version");
  if (value.get("source_path") != nullptr || mod) (void)r.text("source_path");
  if (mod) {
    if (const json::Value *images = r.need("images"); images != nullptr) {
      if (!images->is_array() || images->items.empty() || images->items.size() > kMaxListItems) return "'images' is not a bounded non-empty list";
      std::set<std::string> seen;
      for (const auto &item : images->items) {
        if (!item.is_object()) return "an image is not an object";
        Reader ir{item, {}};
        if (format < 4) ir.only({"label", "sha256"});
        Image image;
        image.label = ir.text("label");
        image.sha256 = ir.digest("sha256");
        if (!ir.error.empty()) return ir.error;
        if (!seen.insert(image.sha256).second) return "duplicate image digest";
        e.images.push_back(std::move(image));
      }
    }
  } else {
    const std::string revision = r.text("revision");
    (void)r.text("region");
    Image image;
    image.label = revision;
    image.sha256 = r.digest("source_image_sha256");
    e.images.push_back(std::move(image));
    e.patched_image_sha256 = r.digest("patched_image_sha256");
    (void)r.digest("bps_sha256");
    if (const json::Value *native = value.get("native_source_sha256"); native != nullptr && native->kind != json::Value::Kind::null) (void)r.digest("native_source_sha256");
    if (value.get("default_widescreen") != nullptr) (void)r.text("default_widescreen");
    if (value.get("default_side_style") != nullptr) (void)r.text("default_side_style");
    if (value.get("widescreen_width_max") != nullptr) (void)r.integer("widescreen_width_max", 0, 1000000);
    if (value.get("license_declared_in_package") != nullptr) (void)r.boolean("license_declared_in_package");
  }
  if (const json::Value *source = r.need("source_revision"); source != nullptr) {
    if (!source->is_object()) return "'source_revision' is not an object";
    Reader sr{*source, {}};
    if (format < 4) sr.only({"repository", "commit", "tag", "tag_commit"});
    e.source_repository = sr.text("repository");
    e.source_commit = sr.text("commit");
    if (!lower_hex(e.source_commit, 40)) sr.fail("'commit' is not a full commit id");
    if (source->get("tag") != nullptr) (void)sr.text("tag");
    if (source->get("tag_commit") != nullptr && !lower_hex(sr.text("tag_commit"), 40)) sr.fail("'tag_commit' is not a full commit id");
    if (!sr.error.empty()) return sr.error;
  }
  if (const json::Value *build = r.need("build"); build != nullptr) {
    if (!build->is_object()) return "'build' is not an object";
    Reader br{*build, {}};
    if (format < 4) br.only({"writer", "writer_ref", "deterministic"});
    (void)br.text("writer");
    if (!lower_hex(br.text("writer_ref"), 40)) br.fail("'writer_ref' is not a full commit id");
    (void)br.boolean("deterministic");
    if (!br.error.empty()) return br.error;
  }
  std::string asset_name;
  if (const json::Value *asset = r.need("asset"); asset != nullptr) {
    if (!asset->is_object()) return "'asset' is not an object";
    Reader ar{*asset, {}};
    if (format < 4) ar.only({"name", "url"});
    asset_name = ar.text("name");
    e.url = ar.text("url");
    if (!ar.error.empty()) return ar.error;
  }
  if (!r.error.empty()) return r.error;

  if (!slug(e.id)) return "'id' is not a package id";
  if (!semver(e.version)) return "'version' is not a version";
  if (value.get("minimum_product_version") != nullptr && !release_version(e.minimum_product_version)) return "'minimum_product_version' is not a plain release version (MAJOR.MINOR.PATCH)";
  {
    std::size_t at = 1;
    if (e.release.empty() || e.release[0] != 'v' || !core_version(e.release, at) || at != e.release.size()) return "'release' is not a release tag";
  }
  // The download location is never taken on the document's word: it must be the version-pinned release asset of the ONE trusted repository.
  if (e.source_repository != policy.repository) return "the entry names another repository than the official one";
  if (asset_name != e.id + ".segapatch") return "the asset name is not '<id>.segapatch'";
  if (e.url != policy.repository + "/releases/download/" + e.release + "/" + asset_name) return "the asset URL is not the pinned release URL";
  if (e.url.rfind("https://", 0) != 0) return "the asset URL is not HTTPS";
  const bool native = e.trust == "trusted-native-source";
  if (mod) {
    // ADR 0351: format 3 may also list a data-only schema 3 package: no executable code, no native ABI (absent or null, never fabricated), capabilities optional.
    const bool data_only = format >= 3 && e.trust == "data-only" && !e.executable_code && e.native_abi == 0U;
    const bool luau = e.trust == "trusted-luau-source" && e.executable_code && e.native_abi == 0U;   // ADR 0415: scripts are code, and have no native ABI
    if (!data_only && !luau && (!native || !e.executable_code || e.native_abi != 2U || e.capabilities.empty()))
      return format >= 4 ? "a schema 3 entry is trusted native source with native ABI 2 and its capabilities, trusted Luau source without a native ABI, or data-only without executable code or a native ABI"
             : format >= 3 ? "a schema 3 entry is either trusted native source with native ABI 2 and its capabilities, or data-only without executable code or a native ABI"
                         : "a schema 3 entry is trusted native source with native ABI 2 and its capabilities";
  } else {
    if (e.trust == "trusted-luau-source") return "only a schema 3 entry can be trusted Luau source";
    if (native != (e.schema_version == 2) || native != e.executable_code) return "trust, schema_version and executable_code disagree";
    if (native != (e.native_abi != 0U)) return "native_abi disagrees with the trust class";
    if (native && e.license != "MIT" && e.license != "MPL-2.0") return "a native package needs an MIT or MPL-2.0 license";
  }
  return {};
}

// A presentation that is not exactly right is left out: the entry is then shown by its own name, and stays as usable as before.
void read_presentation(const json::Value &value, const Policy &policy, Entry &e) {
  if (!value.is_object()) return;
  Reader r{value, {}};
  Presentation p;
  p.title = r.text("title");
  p.summary = r.text("summary");
  if (value.get("group") != nullptr) { p.group = r.text("group"); p.choice = r.text("choice"); }
  if (value.get("example") != nullptr) p.example = r.boolean("example");
  if (!r.error.empty() || p.title.size() > 64 || p.summary.size() > 240 || p.choice.size() > 24) return;
  if (const json::Value *shot = value.get("screenshot"); shot != nullptr && shot->is_object()) {
    Reader sr{*shot, {}};
    const std::string url = sr.text("url"), digest = sr.digest("sha256");
    const long long size = sr.integer("size", 1, static_cast<long long>(kMaxScreenshotBytes));
    const std::string file = url.rfind(policy.screenshots, 0) == 0 ? url.substr(policy.screenshots.size()) : std::string();
    if (sr.error.empty() && file.size() > 4 && file.size() <= 80 && file.compare(file.size() - 4, 4, ".png") == 0 && slug(file.substr(0, file.size() - 4))) {
      p.screenshot_url = url;
      p.screenshot_sha256 = digest;
      p.screenshot_size = static_cast<std::uint64_t>(size);
    }
  }
  if (const json::Value *images = value.get("images"); images != nullptr && images->is_array() && images->items.size() <= kMaxListItems)
    for (const auto &item : images->items) {
      if (!item.is_object()) continue;
      Reader ir{item, {}};
      const std::string digest = ir.digest("sha256"), name = ir.text("name");
      const long long size = item.get("size") != nullptr ? ir.integer("size", 1, 1LL << 40) : 0;
      if (!ir.error.empty() || name.size() > 120) continue;
      for (auto &image : e.images)
        if (image.sha256 == digest) { image.name = name; image.size = static_cast<std::uint64_t>(size); }
    }
  e.shown = std::move(p);
}

const Entry *find_entry(const std::vector<Entry> &entries, const std::string &reference) {
  const auto at = reference.find('@');
  if (at == std::string::npos) return nullptr;
  for (const auto &e : entries)
    if (reference.compare(0, at, e.id) == 0 && at == e.id.size() && reference.substr(at + 1) == e.version) return &e;
  return nullptr;
}

Catalog refused(const std::string &reason) {
  Catalog out;
  out.error = "The catalog was refused: " + reason + ".";
  return out;
}

bool read_file(const fs::path &file, std::size_t limit, std::vector<std::uint8_t> &bytes) {
  std::error_code ec;
  if (fs::symlink_status(file, ec).type() != fs::file_type::regular || ec) return false;
  const std::uintmax_t size = fs::file_size(file, ec);
  if (ec || size > limit) return false;
  bytes.resize(static_cast<std::size_t>(size));
  // Never inherited by a process started meanwhile (SEG-153-T071): on Windows that would keep the file open and block its rename.
  std::FILE *in = launcher::open_private_file(file, launcher::FileMode::read);
  if (in == nullptr) return false;
  const bool ok = std::fread(bytes.data(), 1, bytes.size(), in) == bytes.size();
  std::fclose(in);
  return ok;
}

// A real directory (never a link someone put there).
bool ensure_directory(const fs::path &dir) {
  std::error_code ec;
  fs::create_directories(dir, ec);
  const fs::file_status status = fs::symlink_status(dir, ec);
  return !ec && status.type() == fs::file_type::directory;
}

bool same_set(std::vector<std::string> a, std::vector<std::string> b) {
  std::sort(a.begin(), a.end());
  std::sort(b.begin(), b.end());
  return a == b;
}

bool contains(const std::vector<std::string> &list, const std::string &value) { return std::find(list.begin(), list.end(), value) != list.end(); }

// The catalog's claims against the verified package's own manifest: a catalog can never widen what a package targets or understate what its code REQUIRES.
// (A schema 3 catalog entry may leave out the manifest's optional capabilities.)
std::string cross_check(const Entry &e, const std::vector<std::uint8_t> &bytes, std::string &code) {
  code = "package";
  if (e.schema_version == 3) {
    const segarecomp::mod::Package p = segarecomp::mod::read_package(bytes);
    if (!p.ok) return "the downloaded file is not a valid mod package (" + p.rejection.message + ")";
    code = "metadata";
    const segarecomp::mod::Manifest &m = p.manifest;
    if (p.identity != e.package_identity) return "the package identity differs from the catalog's";
    if (m.id != e.id || m.version != e.version || m.platform != e.platform) return "the package's id, version or platform differs from the catalog's";
    // ADR 0351, 0415: the entry's trust class must be the package's, so what the player is told about its code before the download is what the package holds.
    const std::string trust = segarecomp::mod::trust_class(m);
    const bool agrees = e.trust == "data-only" ? (trust == "data" && !e.executable_code && e.native_abi == 0U)
                        : e.trust == "trusted-luau-source" ? (trust == "luau" && e.executable_code && e.native_abi == 0U)
                                               : (e.trust == "trusted-native-source" && trust == "native" && m.abi_native == e.native_abi);
    if (!agrees) return "the package's trust class or native ABI differs from the catalog's";
    std::vector<std::string> targets, listed;
    if (m.source_kind == "disc-image") targets = {m.disc_identity};
    else for (const auto &revision : m.revisions) targets.push_back(revision.sha256);
    for (const auto &image : e.images) listed.push_back(image.sha256);
    if ((m.source_kind == "disc-image") != (e.identity_kind == "disc-image-identity") || !same_set(targets, listed)) return "the images the package targets differ from the catalog's";
    for (const auto &c : m.capabilities)
      if (!contains(e.capabilities, c)) return "the package requires a capability the catalog does not list (" + c + ")";
    for (const auto &c : e.capabilities)
      if (!contains(m.capabilities, c) && !contains(m.capabilities_optional, c)) return "the catalog lists a capability the package does not declare";
    return {};
  }
  const segarecomp::patch::Package p = segarecomp::patch::read_package(bytes);
  if (!p.ok) return "the downloaded file is not a valid patch package (" + p.error + ")";
  code = "metadata";
  const segarecomp::patch::PackageInfo &i = p.info;
  if (i.identity != e.package_identity) return "the package identity differs from the catalog's";
  if (i.schema_version != e.schema_version || i.id != e.id || i.version != e.version || i.platform != e.platform) return "the package's schema, id, version or platform differs from the catalog's";
  if (i.has_native != e.executable_code || (i.has_native && i.native_abi != e.native_abi)) return "the package's executable code or native ABI differs from the catalog's";
  if (e.identity_kind != "cartridge-image-sha256" || i.source_sha256 != e.images.front().sha256 || (i.has_rom && i.target_sha256 != e.patched_image_sha256))
    return "the images the package targets differ from the catalog's";
  // A schema 1/2 reader records the native needs as a mask (empty without native code): the catalog must state exactly that set, never a subset or none.
  unsigned listed = 0;
  for (const auto &c : e.capabilities) listed |= segarecomp::patch::native_capability_bit(c);
  if (listed != (i.has_native ? i.native_caps : 0U)) return "the capabilities the package requires differ from the catalog's";
  return {};
}

}  // namespace

Catalog parse_catalog(std::string_view text, const Policy &policy) {
  if (text.size() > kMaxCatalogBytes) return refused("the document is too large");
  std::string error;
  const auto root = json::parse(text, &error, json::Duplicates::reject);
  if (!root) return refused("it is not well-formed JSON (" + error + ")");
  if (!root->is_object()) return refused("it is not a catalog document");
  const json::Value *format = root->get("catalog_format");
  if (format == nullptr || format->kind != json::Value::Kind::integer) return refused("it has no catalog_format");
  if (format->integer < 1 || format->integer > 4) return refused("its format is newer than this release reads; update Segarecomp");
  const bool lenient = format->integer >= 4;   // ADR 0404: what this release cannot use is skipped; nothing it does use is less checked
  if (!lenient && root->keys.size() != 2U) return refused("it is not a catalog document");
  const json::Value *packages = root->get("packages");
  if (packages == nullptr || !packages->is_array() || packages->items.size() > kMaxCatalogEntries) return refused("its package list is missing or too long");
  Catalog out;
  std::set<std::string> versions, hashes;
  for (std::size_t i = 0; i < packages->items.size(); ++i) {
    Entry e;
    const std::string problem = read_entry(packages->items[i], static_cast<int>(format->integer), policy, e);
    if (!problem.empty() && lenient) { ++out.skipped; continue; }
    if (!problem.empty()) return refused("entry " + std::to_string(i + 1) + ": " + problem);
    if (!versions.insert(e.id + "@" + e.version).second) return refused("a version is listed twice");
    if (!hashes.insert(e.package_sha256).second) return refused("two entries share one package digest");
    if (const json::Value *shown = lenient ? packages->items[i].get("presentation") : nullptr; shown != nullptr) read_presentation(*shown, policy, e);
    out.entries.push_back(std::move(e));
  }
  if (out.skipped > 0)   // a successor this release cannot read leaves its predecessor current
    for (auto &e : out.entries)
      if (!e.superseded_by.empty() && find_entry(out.entries, e.superseded_by) == nullptr) e.superseded_by.clear();
  for (const auto &e : out.entries) {   // supersession names a listed entry, a higher version of the same id, and never loops
    const Entry *at = &e;
    for (std::size_t hops = 0; !at->superseded_by.empty(); ++hops) {
      const Entry *next = find_entry(out.entries, at->superseded_by);
      if (next == nullptr || next == at || hops > out.entries.size() || (next->id == at->id && compare_versions(next->version, at->version) <= 0))
        return refused("a supersession pointer is invalid");
      at = next;
    }
  }
  out.ok = true;
  return out;
}

int compare_versions(const std::string &a, const std::string &b) {
  const auto split = [](const std::string &v) {
    const auto dash = v.find('-');
    return std::make_pair(v.substr(0, dash), dash == std::string::npos ? std::string() : v.substr(dash + 1));
  };
  const auto parts = [](const std::string &s) {
    std::vector<std::string> out{""};
    for (const char c : s)
      if (c == '.') out.emplace_back();
      else out.back().push_back(c);
    return out;
  };
  const auto numeric = [](const std::string &s) { return !s.empty() && std::all_of(s.begin(), s.end(), digit); };
  const auto identifier = [&](const std::string &x, const std::string &y) {
    const bool nx = numeric(x), ny = numeric(y);
    if (nx && ny) {   // no overflow: compare by length without leading zeros, then text
      const std::string tx = x.substr(std::min(x.find_first_not_of('0'), x.size())), ty = y.substr(std::min(y.find_first_not_of('0'), y.size()));
      if (tx.size() != ty.size()) return tx.size() < ty.size() ? -1 : 1;
      return tx.compare(ty) < 0 ? -1 : (tx == ty ? 0 : 1);
    }
    if (nx != ny) return nx ? -1 : 1;
    return x.compare(y) < 0 ? -1 : (x == y ? 0 : 1);
  };
  const auto list = [&](const std::vector<std::string> &x, const std::vector<std::string> &y) {
    for (std::size_t i = 0; i < x.size() && i < y.size(); ++i)
      if (const int c = identifier(x[i], y[i]); c != 0) return c;
    return x.size() < y.size() ? -1 : (x.size() == y.size() ? 0 : 1);
  };
  const auto [core_a, pre_a] = split(a);
  const auto [core_b, pre_b] = split(b);
  if (const int c = list(parts(core_a), parts(core_b)); c != 0) return c;
  if (pre_a.empty() || pre_b.empty()) return pre_a.empty() ? (pre_b.empty() ? 0 : 1) : -1;   // a pre-release precedes its release
  return list(parts(pre_a), parts(pre_b));
}

LocalImage local_image(const LibraryEntry &entry) {
  if (entry.platform_id == "saturn") return LocalImage{entry.platform_id, "disc-image-identity", entry.sha256, true};   // the digest of its data track; Install asks for the BIOS
  const bool disc = entry.platform_id == "sega-cd";
  return LocalImage{entry.platform_id, disc ? "disc-image-identity" : "cartridge-image-sha256", disc ? entry.sega_cd.disc_identity : entry.sha256, disc && !entry.sega_cd.bios_sha256.empty()};
}

const char *match_code(Match match) {
  switch (match) {
    case Match::compatible: return "compatible";
    case Match::unconfirmed: return "compatibility_unconfirmed";
    case Match::other_image: return "other_image";
    case Match::bios_missing: return "bios_missing";
    case Match::unsupported_format: return "unsupported_format";
    case Match::unsupported_platform: return "unsupported_platform";
    case Match::requires_update: return "requires_update";
  }
  return "other_image";
}

std::string unsupported_format_reason(const Entry &e) {
  if (e.package_size > segarecomp::patch::kMaxPackageBytes) return "the package is larger than this release accepts";
  if (e.schema_version == 3) {
    const bool no_abi = (e.trust == "data-only" && !e.executable_code) || e.trust == "trusted-luau-source";   // ADR 0351, 0415: no native ABI requirement
    if (no_abi ? e.native_abi != 0U : e.native_abi != 2U) return "it needs native mod ABI " + std::to_string(e.native_abi) + ", which this release does not provide";
    for (const auto &c : e.capabilities)
      if (segarecomp::mod::find_capability(c) == nullptr) return "it declares a capability this release does not know (" + c + ")";
    return {};   // which known capabilities are REQUIRED only the package says: unconfirmed_capabilities, then the ordinary package validation
  }
  if (e.schema_version != 1 && e.schema_version != 2) return "its package format is not supported by this release";
  if (e.native_abi != 0U && e.native_abi != segarecomp::patch::kNativeAbiVersion) return "it needs native patch ABI " + std::to_string(e.native_abi) + ", which this release does not provide";
  for (const auto &c : e.capabilities)
    if (segarecomp::patch::native_capability_bit(c) == 0U) return "it needs a host capability this release does not provide (" + c + ")";
  return {};
}

std::vector<std::string> unconfirmed_capabilities(const Entry &e) {
  std::vector<std::string> out;
  if (e.schema_version != 3 || (e.platform != "genesis" && e.platform != "sega-cd" && e.platform != "saturn")) return out;
  const segarecomp::mod::Adapter *adapter = segarecomp::mod::find_adapter(e.platform);
  const std::vector<std::string> served = e.platform == "sega-cd" ? segarecomp::luau::scd_native_scheduled_capabilities() : segarecomp::luau::native_scheduled_capabilities();
  for (const auto &c : e.capabilities) {
    const segarecomp::mod::CapabilityInfo *info = segarecomp::mod::find_capability(c);
    if (info == nullptr) continue;   // unsupported_format_reason
    if (adapter == nullptr || segarecomp::mod::capability_support(*adapter, *info) == segarecomp::mod::Support::unsupported || (e.platform != "saturn" && !contains(served, c))) out.push_back(c);
  }
  return out;
}

const char *running_product_version() {
#ifdef SEGARECOMP_LAUNCHER_VERSION
  return SEGARECOMP_LAUNCHER_VERSION;
#else
  return "dev";
#endif
}

bool product_meets(const std::string &minimum, std::string_view running) {
  if (minimum.empty()) return true;   // no requirement: every product (the pre-ADR 0351 behaviour)
  if (!release_version(minimum)) return false;
  const std::string version = comparable_running_version(running);
  return !version.empty() && compare_versions(version, minimum) >= 0;   // a pre-release precedes its release; unknown is never newer
}

std::string requires_update_reason(const Entry &e, std::string_view running) {
  if (product_meets(e.minimum_product_version, running)) return {};
  const std::string shown = clean_text(std::string(running)) && !running.empty() && running.size() <= 64 ? std::string(running) : std::string("unknown");
  if (comparable_running_version(running).empty()) return "it needs Segarecomp " + e.minimum_product_version + " or newer; this build's version (" + shown + ") cannot be compared";
  return "it needs Segarecomp " + e.minimum_product_version + " or newer; this is " + shown;
}

Match match_entry(const Entry &e, const LocalImage &image, std::string_view running) {
  if (e.platform != image.platform || e.identity_kind != image.identity_kind || !lower_hex(image.digest, 64)) return Match::other_image;
  if (std::none_of(e.images.begin(), e.images.end(), [&](const Image &i) { return i.sha256 == image.digest; })) return Match::other_image;
  if (!product_meets(e.minimum_product_version, running)) return Match::requires_update;
  if (!unsupported_format_reason(e).empty()) return Match::unsupported_format;
  if (e.identity_kind == "disc-image-identity" && !image.has_bios) return Match::bios_missing;
  if (e.platform != "genesis" && e.platform != "sega-cd" && e.platform != "master-system" && e.platform != "saturn") return Match::unsupported_platform;   // every platform the launcher adds games of (Saturn: ADR 0403)
  return unconfirmed_capabilities(e).empty() ? Match::compatible : Match::unconfirmed;
}

const char *state_code(State state) {
  switch (state) {
    case State::not_installed: return "not_installed";
    case State::installed: return "installed";
    case State::update_available: return "update_available";
    case State::older_than_installed: return "older_than_installed";
    case State::superseded: return "superseded";
  }
  return "not_installed";
}

State catalog_state(const Entry &entry, const LibraryEntry &game) {
  if (game.find_patch(entry.package_identity) != nullptr) return State::installed;
  if (!entry.superseded_by.empty()) return State::superseded;
  bool older = false, newer = false;
  for (const auto &p : game.patches) {
    if (p.id != entry.id || !semver(p.version)) continue;
    const int c = compare_versions(p.version, entry.version);
    older = older || c < 0;
    newer = newer || c > 0;
  }
  return newer ? State::older_than_installed : older ? State::update_available : State::not_installed;
}

fs::path system_curl() {
#ifdef _WIN32
  const char *root = SDL_getenv("SystemRoot");
  const fs::path candidate = fs::path(root != nullptr ? root : "C:\\Windows") / "System32" / "curl.exe";
  std::error_code ec;
  return fs::is_regular_file(candidate, ec) ? candidate : fs::path();
#else
  for (const char *candidate : {"/usr/bin/curl", "/bin/curl", "/usr/local/bin/curl", "/opt/homebrew/bin/curl"}) {
    std::error_code ec;
    if (fs::is_regular_file(candidate, ec)) return candidate;
  }
  return {};
#endif
}

namespace {

// What curl said on its error stream: one short line ("curl: (22) The requested URL returned error: 404"), or "" when it said nothing.
std::string curl_complaint(SDL_Process *process) {
  auto *stream = static_cast<SDL_IOStream *>(SDL_GetPointerProperty(SDL_GetProcessProperties(process), SDL_PROP_PROCESS_STDERR_POINTER, nullptr));
  std::string text;
  std::array<char, 512> buffer{};
  while (stream != nullptr && text.size() < 1024) {
    const std::size_t n = SDL_ReadIO(stream, buffer.data(), buffer.size());
    if (n == 0) break;   // the process has ended: what is not there now never comes
    text.append(buffer.data(), n);
  }
  std::string line;
  for (const char c : text) {
    if (c == '\n' || c == '\r') { if (!line.empty()) break; continue; }
    if (static_cast<unsigned char>(c) >= 0x20U && static_cast<unsigned char>(c) < 0x7fU && line.size() < 200) line.push_back(c);
  }
  return line.rfind("curl: ", 0) == 0 ? line.substr(6) : line;
}

int http_status_of(const std::string &complaint) {
  static constexpr std::string_view mark = "returned error: ";
  const std::size_t at = complaint.find(mark);
  int status = 0;
  for (std::size_t i = at == std::string::npos ? complaint.size() : at + mark.size(); i < complaint.size() && status < 1000 && complaint[i] >= '0' && complaint[i] <= '9'; ++i) status = status * 10 + (complaint[i] - '0');
  return status;
}

}  // namespace

Transport curl_transport(fs::path ca_file, int max_seconds) {
  return [ca_file = std::move(ca_file), max_seconds](const std::string &url, const fs::path &out, std::uint64_t max_bytes, Progress &progress) -> Fetch {
    std::error_code ec;
    fs::remove(out, ec);
    progress.detail.clear();
    if (url.rfind("https://", 0) != 0) return Fetch::unavailable;
    const fs::path curl = system_curl();
    if (curl.empty()) { progress.detail = "curl is not available on this computer"; return Fetch::unavailable; }
    const auto utf8 = [](const fs::path &p) { const auto s = p.u8string(); return std::string(reinterpret_cast<const char *>(s.data()), s.size()); };
    const std::string curl_s = utf8(curl), ca_s = utf8(ca_file), limit = std::to_string(max_bytes), seconds = std::to_string(max_seconds);
    // --disable must come first: the user's curlrc is never read. --fail: an HTTP error status is a failure, never a payload.
    std::vector<const char *> argv = {curl_s.c_str(), "--disable", "--silent", "--show-error", "--fail", "--location", "--proto", "=https", "--proto-redir", "=https", "--max-redirs", "5",
                                      "--connect-timeout", "10", "--max-time", seconds.c_str(), "--max-filesize", limit.c_str(), "--user-agent", "Segarecomp"};
    if (!ca_s.empty()) { argv.push_back("--cacert"); argv.push_back(ca_s.c_str()); }
    argv.push_back("--url");
    argv.push_back(url.c_str());
    argv.push_back(nullptr);
    // The partial file must not be inherited by any process started while it is open (this curl, or a build or cover download the
    // launcher starts meanwhile): on Windows an inherited handle keeps it open and the verified download could not be moved into place (SEG-153-T071).
    std::FILE *file = launcher::open_private_file(out, launcher::FileMode::write_truncate);
    if (file == nullptr) return Fetch::unavailable;
    bool write_ok = true;
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void *>(argv.data()));
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_Process *process = launcher::start_process(props);
    SDL_DestroyProperties(props);
    Fetch result = Fetch::unavailable;
    if (process != nullptr) {
      SDL_IOStream *stream = SDL_GetProcessOutput(process);
      std::array<char, 16384> buffer{};
      std::uint64_t total = 0;
      bool stopped = false;
      while (stream != nullptr && !stopped) {
        if (progress.cancel.load()) { result = Fetch::cancelled; stopped = true; break; }
        const std::size_t n = SDL_ReadIO(stream, buffer.data(), buffer.size());
        if (n == 0) {
          if (SDL_GetIOStatus(stream) != SDL_IO_STATUS_NOT_READY) break;
          SDL_Delay(5);
          continue;
        }
        total += n;
        if (total > max_bytes) { result = Fetch::too_large; stopped = true; break; }
        progress.received.store(total);
        if (std::fwrite(buffer.data(), 1, n, file) != n) { write_ok = false; stopped = true; break; }
      }
      if (stopped || stream == nullptr) SDL_KillProcess(process, true);
      int exit_code = -1;
      SDL_WaitProcess(process, true, &exit_code);
      if (!stopped && exit_code != 0) progress.detail = curl_complaint(process);
      SDL_DestroyProcess(process);
      if (std::fflush(file) != 0) write_ok = false;
      if (!stopped && stream != nullptr) {
        if (exit_code == 0 && write_ok) result = Fetch::ok;
        else if (exit_code == 63) result = Fetch::too_large;   // curl: --max-filesize exceeded
        else if (const int status = http_status_of(progress.detail); status == 404 || status == 410) result = Fetch::not_found;   // a proxy's 403 or a 5xx says nothing about the file
      }
    }
    if (std::fclose(file) != 0 && result == Fetch::ok) result = Fetch::unavailable;
    if (result != Fetch::ok) fs::remove(out, ec);
    return result;
  };
}

CatalogFetch load_cached_catalog(const fs::path &work_dir, const Policy &policy) {
  CatalogFetch out;
  out.from_cache = true;
  std::vector<std::uint8_t> bytes;
  if (!read_file(work_dir / "index.json", kMaxCatalogBytes, bytes)) { out.catalog.error = "No saved copy of the catalog yet."; return out; }
  out.catalog = parse_catalog(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), policy);
  return out;
}

CatalogFetch refresh_catalog(const fs::path &work_dir, const Policy &policy, const Transport &transport, Progress &progress) {
  const auto keep_saved = [&](const std::string &reason) {
    CatalogFetch out = load_cached_catalog(work_dir, policy);
    out.error = reason;
    return out;
  };
  if (!ensure_directory(work_dir)) return keep_saved("The download folder cannot be created.");
  const fs::path partial = work_dir / "index.json.partial";
  std::error_code ec;
  Fetch fetched = transport(policy.catalog_url, partial, kMaxCatalogBytes, progress);
  if (fetched == Fetch::not_found && !policy.fallback_url.empty()) fetched = transport(policy.fallback_url, partial, kMaxCatalogBytes, progress);
  std::vector<std::uint8_t> bytes;
  const bool read = fetched == Fetch::ok && read_file(partial, kMaxCatalogBytes, bytes);
  if (!read) {
    fs::remove(partial, ec);
    if (fetched == Fetch::cancelled) return keep_saved("Cancelled.");
    if (fetched == Fetch::too_large) return keep_saved("The catalog was refused: the download is too large.");
    return keep_saved("The catalog could not be downloaded (" + (progress.detail.empty() ? std::string("offline, blocked, or curl is not available") : progress.detail) + ").");
  }
  CatalogFetch out;
  out.catalog = parse_catalog(std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()), policy);
  if (!out.catalog.ok) { fs::remove(partial, ec); return keep_saved(out.catalog.error); }
  if (progress.cancel.load()) { fs::remove(partial, ec); return keep_saved("Cancelled."); }
  fs::rename(partial, work_dir / "index.json", ec);
  if (ec) fs::remove(partial, ec);   // the validated catalog is still used for this session
  return out;
}

fs::path screenshot_file(const Entry &entry, const fs::path &work_dir) {
  return entry.shown.screenshot_size == 0 ? fs::path() : work_dir / "pictures" / (entry.shown.screenshot_sha256 + ".png");
}

bool fetch_screenshot(const Entry &entry, const fs::path &work_dir, const Transport &transport, Progress &progress) {
  const fs::path file = screenshot_file(entry, work_dir);
  if (file.empty() || !ensure_directory(work_dir) || !ensure_directory(file.parent_path())) return false;
  const auto matches = [&](const fs::path &candidate) {
    std::vector<std::uint8_t> bytes;
    return read_file(candidate, static_cast<std::size_t>(entry.shown.screenshot_size), bytes) && bytes.size() == entry.shown.screenshot_size && segarecomp::sha256_hex(bytes) == entry.shown.screenshot_sha256;
  };
  if (matches(file)) return true;
  std::error_code ec;
  const fs::path partial = fs::path(file).concat(".partial");
  const bool ok = transport(entry.shown.screenshot_url, partial, entry.shown.screenshot_size, progress) == Fetch::ok && matches(partial);
  if (ok) fs::rename(partial, file, ec);
  if (!ok || ec) { std::error_code ignored; fs::remove(partial, ignored); return false; }
  return true;
}

Download download_package(const Entry &entry, const fs::path &work_dir, const Transport &transport, Progress &progress) {
  Download out;
  const auto fail = [&](const char *code, const std::string &error) {
    out.code = code;
    out.error = error;
    return out;
  };
  if (const std::string reason = unsupported_format_reason(entry); !reason.empty()) return fail("unsupported", "This package cannot be installed: " + reason + ".");
  const fs::path dir = work_dir / "quarantine";
  if (!lower_hex(entry.package_sha256, 64) || !ensure_directory(work_dir) || !ensure_directory(dir)) return fail("storage", "The download folder cannot be created.");
  const fs::path partial = dir / (entry.package_sha256 + ".segapatch.partial"), final_path = dir / (entry.package_sha256 + ".segapatch");
  std::error_code ec;
  fs::remove(final_path, ec);
  const auto discard = [&](const char *code, const std::string &error) {
    fs::remove(partial, ec);
    return fail(code, error);
  };
  const Fetch fetched = transport(entry.url, partial, entry.package_size, progress);
  if (fetched == Fetch::cancelled) return discard("cancelled", "The download was cancelled.");
  if (fetched == Fetch::too_large) return discard("oversized", "The download is larger than the catalog states; it was discarded.");
  if (fetched != Fetch::ok) return discard("unavailable", "The package could not be downloaded (offline, blocked, missing, or not served over HTTPS).");
  std::vector<std::uint8_t> bytes;
  if (!read_file(partial, static_cast<std::size_t>(entry.package_size), bytes)) return discard("oversized", "The download is larger than the catalog states; it was discarded.");
  if (bytes.size() != entry.package_size) return discard("truncated", "The download is incomplete; it was discarded.");
  if (segarecomp::sha256_hex(bytes) != entry.package_sha256) return discard("digest", "The downloaded file does not match the catalog's SHA-256; it was discarded.");
  std::string code;
  if (const std::string problem = cross_check(entry, bytes, code); !problem.empty()) return discard(code.c_str(), "The download was discarded: " + problem + ".");
  // Cancellation wins up to the hand-over: a transfer that had completed, or a cancel that arrived while verifying, publishes nothing.
  if (progress.cancel.load()) return discard("cancelled", "The download was cancelled.");
  fs::rename(partial, final_path, ec);
  if (ec) return discard("storage", "The verified download cannot be stored.");
  out.ok = true;
  out.file = final_path;
  return out;
}

void clear_quarantine(const fs::path &work_dir) {
  const fs::path dir = work_dir / "quarantine";
  std::error_code ec;
  if (fs::symlink_status(dir, ec).type() != fs::file_type::directory) return;
  std::vector<fs::path> files;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code each;
    if (it->symlink_status(each).type() == fs::file_type::regular) files.push_back(it->path());
  }
  for (const auto &file : files) fs::remove(file, ec);
}

}  // namespace launcher::remote
