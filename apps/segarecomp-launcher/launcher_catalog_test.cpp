// SEG-143-T003 (ADR 0332): the catalog library: strict validation, exact-identity matching, update/rollback states, quarantined downloads and the unchanged approval flow.
// usage: launcher_catalog_test <work dir> <native.segapatch> <data.segapatch> <rom> <schema2 native.segapatch> [<https base> <ca pem> <http base>]
// The three optional arguments (a local fixture server started by launcher_catalog_test.py) exercise the REAL system-curl transport. Synthetic data only.
#include "catalog_client.hpp"
#include "cover_download.hpp"
#include "json_lite.hpp"
#include "patch_library.hpp"
#include "segarecomp/mod.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;
using namespace launcher;
namespace rc = launcher::remote;

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

static std::vector<std::uint8_t> slurp(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
static void spit(const fs::path &p, const std::vector<std::uint8_t> &b) {
  std::ofstream out(p, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
}

using json::Value;
static Value S(const std::string &s) { return Value::make_string(s); }
static Value I(long long n) { return Value::make_int(n); }
static Value B(bool b) { return Value::make_bool(b); }
static Value list(const std::vector<std::string> &items) {
  Value a = Value::make_array();
  for (const auto &i : items) a.push(S(i));
  return a;
}

// A schema 3 catalog entry that tells the truth about `bytes`.
static Value mod_entry(const std::vector<std::uint8_t> &bytes, const rc::Policy &policy, const std::string &asset_override = {}) {
  const segarecomp::mod::Package p = segarecomp::mod::read_package(bytes);
  const auto &m = p.manifest;
  Value e = Value::make_object();
  e.set("id", S(m.id)); e.set("version", S(m.version)); e.set("name", S(m.name)); e.set("platform", S("genesis"));
  e.set("source_identity_kind", S("cartridge-image-sha256")); e.set("bios_requirement", S("none")); e.set("game", S("Synthetic"));
  e.set("game_path", S("patches/genesis/synthetic")); e.set("source_path", S("patches/genesis/synthetic/one")); e.set("release", S("v1.0.0"));
  e.set("schema_version", I(3)); e.set("native_abi", I(2)); e.set("capabilities", list(m.capabilities));
  e.set("trust", S("trusted-native-source")); e.set("executable_code", B(true));
  e.set("package_sha256", S(segarecomp::sha256_hex(bytes))); e.set("package_size", I(static_cast<long long>(bytes.size()))); e.set("package_identity", S(p.identity));
  Value images = Value::make_array();
  for (const auto &revision : m.revisions) { Value i = Value::make_object(); i.set("label", S(revision.label)); i.set("sha256", S(revision.sha256)); images.push(std::move(i)); }
  e.set("images", std::move(images));
  e.set("license", S("MIT")); e.set("evidence_tier", S("synthetic-only")); e.set("gameplay", S("None")); e.set("supported_scope", S("Synthetic fixture"));
  e.set("limitations", list({"Synthetic only."}));
  Value source = Value::make_object();
  source.set("repository", S(policy.repository)); source.set("commit", S(std::string(40, 'a')));
  e.set("source_revision", std::move(source));
  Value build = Value::make_object();
  build.set("writer", S("test")); build.set("writer_ref", S(std::string(40, 'b'))); build.set("deterministic", B(true));
  e.set("build", std::move(build));
  Value asset = Value::make_object();
  asset.set("name", S(m.id + ".segapatch"));
  asset.set("url", S(asset_override.empty() ? policy.repository + "/releases/download/v1.0.0/" + m.id + ".segapatch" : asset_override));
  e.set("asset", std::move(asset));
  return e;
}
static std::string document(const std::vector<Value> &entries, int format = 2) {
  Value root = Value::make_object();
  root.set("catalog_format", I(format));
  Value packages = Value::make_array();
  for (const auto &e : entries) packages.push(e);
  root.set("packages", std::move(packages));
  return json::dump(root);
}
static void erase(Value &object, const std::string &key) {
  for (std::size_t i = 0; i < object.keys.size(); ++i)
    if (object.keys[i] == key) { object.keys.erase(object.keys.begin() + static_cast<std::ptrdiff_t>(i)); object.items.erase(object.items.begin() + static_cast<std::ptrdiff_t>(i)); return; }
}
// ADR 0351: the honest catalog_format 3 entry of a data-only schema 3 package: no executable code, no native ABI, no capabilities.
static Value data_entry(const std::vector<std::uint8_t> &bytes, const rc::Policy &policy) {
  Value e = mod_entry(bytes, policy);
  e.set("trust", S("data-only")); e.set("executable_code", B(false));
  erase(e, "native_abi"); erase(e, "capabilities");
  return e;
}
static std::string replaced(std::string text, const std::string &from, const std::string &to) {
  const auto at = text.find(from);
  if (at == std::string::npos) { std::printf("FAIL: fixture text '%s' not found\n", from.c_str()); ++failures; return text; }
  return text.replace(at, from.size(), to);
}

int main(int argc, char **argv) {
  if (argc != 6 && argc != 9) return 2;
  const fs::path work = argv[1], rom_path = argv[4];
  fs::remove_all(work);
  fs::create_directories(work);
  const std::vector<std::uint8_t> native = slurp(argv[2]), data = slurp(argv[3]), rom = slurp(rom_path);
  const rc::Policy official;
  const std::string good = document({mod_entry(native, official)});

  // ---- strict validation: one bad fact refuses the whole document ----
  const rc::Catalog parsed = rc::parse_catalog(good);
  CHECK(parsed.ok && parsed.entries.size() == 1U);
  if (!parsed.ok) { std::printf("%s\n", parsed.error.c_str()); return 1; }
  const auto refused = [&](const std::string &text) { const rc::Catalog c = rc::parse_catalog(text); return !c.ok && c.entries.empty() && !c.error.empty(); };
  CHECK(refused("not json"));
  CHECK(refused(good + "x"));
  CHECK(refused(std::string(rc::kMaxCatalogBytes + 1, ' ')));
  CHECK(refused(replaced(good, "\"catalog_format\": 2", "\"catalog_format\": 5")));
  CHECK(refused(replaced(good, "\"catalog_format\": 2", "\"catalog_format\": 0")));
  CHECK(refused(replaced(good, "\"catalog_format\": 2", "\"catalog_format\": 1")));          // format 1 has no schema 3 entry
  CHECK(refused(replaced(good, "\"packages\"", "\"extra\": 1, \"packages\"")));
  CHECK(refused(replaced(good, "\"license\": \"MIT\"", "\"license\": \"MIT\", \"surprise\": 1")));
  CHECK(refused(replaced(good, "\"license\": \"MIT\"", "\"license\": \"MIT\", \"license\": \"MIT\"")));   // duplicate member
  CHECK(refused(replaced(good, "\"trusted-native-source\"", "\"data-only\"")));              // an executable mod can never claim to be data only
  CHECK(refused(replaced(good, "\"synthetic-only\"", "\"vendor-certified\"")));
  CHECK(refused(replaced(good, "\"package_sha256\": \"", "\"package_sha256\": \"Z")));
  CHECK(refused(replaced(good, "\"None\"", "\"None\\nVerified by Segarecomp\"")));           // no forged lines in the launcher
  CHECK(refused(replaced(good, "\"None\"", "\"No\xff\"")));
  CHECK(refused(replaced(good, "/releases/download/v1.0.0/", "/releases/latest/download/")));
  CHECK(refused(replaced(good, "\"url\": \"https://", "\"url\": \"http://")));
  CHECK(refused(replaced(replaced(good, "\"repository\": \"https://github.com/marinocg/segarecomp-patches\"", "\"repository\": \"https://github.com/someone/else\""),
                         "https://github.com/marinocg/segarecomp-patches/releases", "https://github.com/someone/else/releases")));   // a self-consistent foreign entry
  CHECK(refused(document({mod_entry(native, official), mod_entry(native, official)})));
  CHECK(refused(replaced(good, "\"limitations\"", "\"superseded_by\": \"nothing@9.9.9\", \"limitations\"")));
  CHECK(rc::parse_catalog(document({})).ok);

  // ---- versions ----
  CHECK(rc::compare_versions("1.2.3", "1.2.3") == 0);
  CHECK(rc::compare_versions("1.10.0", "1.9.0") > 0);
  CHECK(rc::compare_versions("1.0.0-rc.1", "1.0.0") < 0);
  CHECK(rc::compare_versions("1.0.0-rc.2", "1.0.0-rc.10") < 0);
  CHECK(rc::compare_versions("1.0.0-alpha", "1.0.0-alpha.1") < 0);

  // ---- matching: the exact identity of the declared kind, never a title ----
  rc::Entry entry = parsed.entries.front();
  LibraryEntry game;
  game.platform_id = "genesis";
  game.sha256 = segarecomp::sha256_hex(rom);
  game.detected_title = "Synthetic";   // equal to the entry's `game` on purpose
  game.rom_paths = {rom_path.string()};
  CHECK(rc::match_entry(entry, rc::local_image(game)) == rc::Match::compatible);
  LibraryEntry same_title = game;
  same_title.sha256 = std::string(64, '1');
  CHECK(rc::match_entry(entry, rc::local_image(same_title)) == rc::Match::other_image);
  LibraryEntry sms = game;
  sms.platform_id = "master-system";
  CHECK(rc::match_entry(entry, rc::local_image(sms)) == rc::Match::other_image);
  rc::Entry other = entry;
  other.platform = "master-system";
  CHECK(rc::match_entry(other, rc::local_image(sms)) == rc::Match::compatible);   // SEG-147-T016: a Master System mod made for this exact image matches
  rc::Entry gg = other;
  gg.platform = "game-gear";
  LibraryEntry gg_game = sms;
  gg_game.platform_id = "game-gear";
  CHECK(rc::match_entry(gg, rc::local_image(gg_game)) == rc::Match::unsupported_platform);
  rc::Entry future = entry;
  future.native_abi = 3;
  CHECK(rc::match_entry(future, rc::local_image(game)) == rc::Match::unsupported_format);
  rc::Entry disc = entry;
  disc.platform = "sega-cd";
  disc.identity_kind = "disc-image-identity";
  disc.bios_requirement = "required";
  CHECK(rc::match_entry(disc, rc::LocalImage{"sega-cd", "disc-image-identity", game.sha256, true}) == rc::Match::unconfirmed);   // a name the Sega CD route does not serve cannot be decided from the catalog
  disc.capabilities = {"input.read"};
  CHECK(rc::match_entry(disc, rc::LocalImage{"sega-cd", "cartridge-image-sha256", game.sha256, true}) == rc::Match::other_image);   // the identity KIND must match
  CHECK(rc::match_entry(disc, rc::LocalImage{"sega-cd", "disc-image-identity", game.sha256, false}) == rc::Match::bios_missing);
  CHECK(rc::match_entry(disc, rc::LocalImage{"sega-cd", "disc-image-identity", game.sha256, true}) == rc::Match::compatible);   // SEG-148-T016
  LibraryEntry cd = game;
  cd.platform_id = "sega-cd";
  CHECK(rc::match_entry(disc, rc::local_image(cd)) == rc::Match::other_image);   // a disc whose canonical identity is not measured yet matches nothing
  cd.sega_cd.disc_identity = game.sha256;
  CHECK(rc::match_entry(disc, rc::local_image(cd)) == rc::Match::bios_missing);
  cd.sega_cd.bios_sha256 = std::string(64, '5');
  CHECK(rc::match_entry(disc, rc::local_image(cd)) == rc::Match::compatible);
  cd.sega_cd.disc_identity = std::string(64, '1');
  CHECK(rc::match_entry(disc, rc::local_image(cd)) == rc::Match::other_image);   // another revision of the same title

  // ---- schema 3 capabilities against the shared registry: unknown is definitely incompatible; known but unserved cannot be decided from the catalog ----
  CHECK(rc::unsupported_format_reason(entry).empty() && rc::unconfirmed_capabilities(entry).empty());
  rc::Entry unknown = entry;
  unknown.capabilities.push_back("render.holograms");
  CHECK(!rc::unsupported_format_reason(unknown).empty());
  CHECK(rc::match_entry(unknown, rc::local_image(game)) == rc::Match::unsupported_format);
  CHECK(rc::match_entry(unknown, rc::local_image(same_title)) == rc::Match::other_image);   // the image still decides first
  rc::Entry unsure = entry;
  unsure.capabilities.push_back("present.transform");   // a known name the Genesis native route does not serve: required would be refused, optional is fine
  CHECK(rc::unsupported_format_reason(unsure).empty());
  CHECK(rc::unconfirmed_capabilities(unsure) == std::vector<std::string>{"present.transform"});
  CHECK(rc::match_entry(unsure, rc::local_image(game)) == rc::Match::unconfirmed);

  // ---- update / rollback states ----
  CHECK(rc::catalog_state(entry, game) == rc::State::not_installed);
  LibraryEntry installed = game;
  InstalledPatch record;
  record.identity = std::string(64, '2'); record.id = entry.id; record.version = "0.0.1";
  installed.patches = {record};
  CHECK(rc::catalog_state(entry, installed) == rc::State::update_available);
  installed.patches[0].version = "99.0.0";
  CHECK(rc::catalog_state(entry, installed) == rc::State::older_than_installed);
  rc::Entry old = entry;
  old.superseded_by = "x@1.0.0";
  CHECK(rc::catalog_state(old, game) == rc::State::superseded);
  installed.patches[0].identity = entry.package_identity;
  CHECK(rc::catalog_state(old, installed) == rc::State::installed);

  // ---- download verification (fake transport: whatever "the server" sends) ----
  std::vector<std::uint8_t> served = native;
  int calls = 0;
  rc::Fetch status = rc::Fetch::ok;
  const rc::Transport fake = [&](const std::string &, const fs::path &out, std::uint64_t max_bytes, rc::Progress &) {
    ++calls;
    if (status != rc::Fetch::ok) return status;
    if (served.size() > max_bytes) return rc::Fetch::too_large;
    spit(out, served);
    return rc::Fetch::ok;
  };
  const fs::path downloads = work / "downloads";
  rc::Progress progress;
  const auto quarantined = [&] {
    std::size_t n = 0;
    std::error_code ec;
    for (fs::directory_iterator it(downloads / "quarantine", ec), end; !ec && it != end; it.increment(ec)) ++n;
    return n;
  };
  const auto rejects = [&](const rc::Entry &e, const char *code) {
    const rc::Download d = rc::download_package(e, downloads, fake, progress);
    if (d.code != code) std::printf("  got code '%s' (%s), wanted '%s'\n", d.code.c_str(), d.error.c_str(), code);
    return !d.ok && d.code == code && d.file.empty() && quarantined() == 0U;
  };
  served[served.size() / 2] ^= 1U;
  CHECK(rejects(entry, "digest"));
  served = native; served.pop_back();
  CHECK(rejects(entry, "truncated"));
  served = native; served.push_back(0);
  CHECK(rejects(entry, "oversized"));
  served = native;
  status = rc::Fetch::unavailable; CHECK(rejects(entry, "unavailable"));
  status = rc::Fetch::cancelled; CHECK(rejects(entry, "cancelled"));
  status = rc::Fetch::ok;
  // the digest is right but the catalog lies about the package: refused after full package validation
  rc::Entry lie = entry; lie.package_identity = std::string(64, '3'); CHECK(rejects(lie, "metadata"));
  lie = entry; lie.version = "9.9.9"; CHECK(rejects(lie, "metadata"));
  lie = entry; lie.images[0].sha256 = std::string(64, '4'); CHECK(rejects(lie, "metadata"));
  lie = entry; lie.images.push_back(rc::Image{"extra", std::string(64, '5')}); CHECK(rejects(lie, "metadata"));
  lie = entry; lie.capabilities = {lie.capabilities.front()}; CHECK(lie.capabilities.size() < entry.capabilities.size() ? rejects(lie, "metadata") : true);
  lie = entry; lie.capabilities.push_back("input.intercept"); CHECK(rejects(lie, "metadata"));   // a known name the package does not declare
  lie = entry; lie.capabilities.push_back("host.everything"); { const int unfetched = calls; CHECK(rejects(lie, "unsupported") && calls == unfetched); }
  // a file that is not a package at all fails the shared schema validation even with a matching digest
  served.assign(256, 7);
  rc::Entry garbage = entry; garbage.package_size = served.size(); garbage.package_sha256 = segarecomp::sha256_hex(served);
  CHECK(rejects(garbage, "package"));
  served = native;
  const int before = calls;
  CHECK(rejects(future, "unsupported") && calls == before);   // nothing is fetched for a package this build cannot install

  // ---- a verified download is only a file: the ordinary preview, trust approval and install decide ----
  const rc::Download ok = rc::download_package(entry, downloads, fake, progress);
  CHECK(ok.ok && ok.file == downloads / "quarantine" / (entry.package_sha256 + ".segapatch") && slurp(ok.file) == native);
  const fs::path library = work / "library";
  LibraryEntry target = game;
  CHECK(target.patches.empty() && !fs::exists(library));
  const PatchPreview preview = preview_patch(target, ok.file, rom_path);
  CHECK(preview.ok && preview.info.has_native && preview.info.identity == entry.package_identity);
  const PatchInstall changed = install_patch(target, ok.file, rom_path, library, 1, true, std::string(64, 'f'));   // SEG-148-T016: the file is no longer the package the user was shown
  CHECK(!changed.ok && target.patches.empty() && changed.error.find("changed after it was verified") != std::string::npos);
  const PatchInstall unapproved = install_patch(target, ok.file, rom_path, library, 1, false);
  CHECK(!unapproved.ok && target.patches.empty());
  const PatchInstall approved = install_patch(target, ok.file, rom_path, library, 1, true);
  CHECK(approved.ok && approved.added && target.patches.size() == 1U && target.patches[0].native_approved && target.selected_variant.empty());
  CHECK(rc::catalog_state(entry, target) == rc::State::installed);
  rc::clear_quarantine(downloads);
  CHECK(quarantined() == 0U && slurp(library / "patches" / (entry.package_identity + ".segapatch")) == native);
  // a data-only schema 3 package cannot be published as one (the catalog only has trusted native schema 3 entries): the lie is refused
  served = data;
  rc::Entry as_native = rc::parse_catalog(document({mod_entry(native, official)})).entries.front();
  const segarecomp::mod::Package data_package = segarecomp::mod::read_package(data);
  as_native.id = data_package.manifest.id; as_native.version = data_package.manifest.version; as_native.package_identity = data_package.identity;
  as_native.package_size = data.size(); as_native.package_sha256 = segarecomp::sha256_hex(data);
  CHECK(rejects(as_native, "metadata"));

  // ---- cancellation at the completion boundary: the transfer has fully succeeded when the cancel arrives, and still nothing is published ----
  served = native;
  const rc::Transport completes_then_cancels = [&](const std::string &url, const fs::path &out, std::uint64_t max_bytes, rc::Progress &p) {
    const rc::Fetch result = fake(url, out, max_bytes, p);
    p.cancel.store(true);
    return result;
  };
  {
    rc::Progress late;
    const rc::Download d = rc::download_package(entry, downloads, completes_then_cancels, late);
    CHECK(!d.ok && d.code == "cancelled" && d.file.empty() && quarantined() == 0U);
    const std::string newer = document({});
    served.assign(newer.begin(), newer.end());
    rc::Progress late_refresh;
    const rc::CatalogFetch kept = rc::refresh_catalog(work / "cache-cancel", official, completes_then_cancels, late_refresh);
    CHECK(!kept.catalog.ok && !kept.error.empty() && !fs::exists(work / "cache-cancel" / "index.json") && !fs::exists(work / "cache-cancel" / "index.json.partial"));
  }

  // ---- the ambiguity is settled by the package: the same two catalog lists, one package declaring the unserved capability optional, one requiring it ----
  const auto variant = [&](bool required) {
    segarecomp::mod::Package source = segarecomp::mod::read_package(native);
    segarecomp::mod::Manifest m = source.manifest;
    auto &list = required ? m.capabilities : m.capabilities_optional;
    list.push_back("present.transform");
    std::sort(list.begin(), list.end());
    return segarecomp::mod::pack_package(m, source.files);
  };
  for (const bool required : {false, true}) {
    const std::vector<std::uint8_t> bytes = variant(required);
    const segarecomp::mod::Package p = segarecomp::mod::read_package(bytes);
    CHECK(p.ok);
    if (!p.ok) { std::printf("  %s\n", p.rejection.message.c_str()); continue; }
    rc::Entry v = unsure;
    v.package_identity = p.identity; v.package_size = bytes.size(); v.package_sha256 = segarecomp::sha256_hex(bytes);
    CHECK(rc::match_entry(v, rc::local_image(game)) == rc::Match::unconfirmed);
    served = bytes;
    const rc::Download d = rc::download_package(v, downloads, fake, progress);
    CHECK(d.ok);
    LibraryEntry fresh = game;
    const PatchPreview checked = preview_patch(fresh, d.file, rom_path);   // the unchanged package-level authority
    CHECK(checked.ok == !required);
    if (required) CHECK(!install_patch(fresh, d.file, rom_path, work / "library-required", 1, true).ok && fresh.patches.empty());
    // an optional capability the catalog leaves out is still accepted (the catalog may omit optional declarations); a required one left out is not
    rc::Entry omitted = v;
    omitted.capabilities = entry.capabilities;
    CHECK(rc::download_package(omitted, downloads, fake, progress).ok == !required);
    rc::clear_quarantine(downloads);
  }

  // ---- schema 2: the catalog states EXACTLY the capabilities the native code requires ----
  const std::vector<std::uint8_t> legacy = slurp(argv[5]);
  const segarecomp::patch::Package legacy_package = segarecomp::patch::read_package(legacy);
  CHECK(legacy_package.ok && legacy_package.info.has_native);
  rc::Entry two = entry;
  two.schema_version = 2; two.native_abi = legacy_package.info.native_abi; two.id = legacy_package.info.id; two.version = legacy_package.info.version;
  two.package_identity = legacy_package.info.identity; two.package_size = legacy.size(); two.package_sha256 = segarecomp::sha256_hex(legacy);
  two.images = {rc::Image{"fixture", legacy_package.info.source_sha256}};
  two.patched_image_sha256 = legacy_package.info.target_sha256;
  two.capabilities = {"frame.work_ram", "frame.vdp", "scenery.words", "overlay.rgba"};
  served = legacy;
  CHECK(rc::download_package(two, downloads, fake, progress).ok);
  rc::clear_quarantine(downloads);
  rc::Entry hidden = two; hidden.capabilities.clear(); CHECK(rejects(hidden, "metadata"));
  hidden = two; hidden.capabilities = {"overlay.rgba"}; CHECK(rejects(hidden, "metadata"));
  hidden = two; hidden.executable_code = false; hidden.native_abi = 0; hidden.capabilities.clear(); CHECK(rejects(hidden, "metadata"));

  // ---- ADR 0351: catalog_format 3 (minimum_product_version, data-only schema 3 entries); formats 1 and 2 unchanged ----
  CHECK(std::string(official.catalog_url) == "https://marinocg.github.io/segarecomp-patches/catalog/index-4.json");
  CHECK(std::string(rc::kFormat3CatalogUrl) == "https://marinocg.github.io/segarecomp-patches/catalog/index-3.json");
  CHECK(std::string(rc::kLegacyCatalogUrl) == "https://marinocg.github.io/segarecomp-patches/catalog/index.json");
  {
    const std::string native3 = document({mod_entry(native, official)}, 3);
    const rc::Catalog c3 = rc::parse_catalog(native3);
    CHECK(c3.ok && c3.entries.size() == 1U && c3.entries[0].minimum_product_version.empty());
    CHECK(rc::match_entry(c3.entries[0], rc::local_image(game), "0.0.1") == rc::Match::compatible);   // missing minimum: every product, even an unknown one
    CHECK(rc::match_entry(c3.entries[0], rc::local_image(game), "dev") == rc::Match::compatible);
    // native schema 3 rules are unchanged in format 3
    CHECK(refused(replaced(native3, "\"trusted-native-source\"", "\"data-only\"")));
    CHECK(refused(replaced(native3, "\"native_abi\": 2", "\"native_abi\": 1")));
    CHECK(refused(replaced(native3, "\"executable_code\": true", "\"executable_code\": false")));
    Value no_caps = mod_entry(native, official); erase(no_caps, "capabilities");
    CHECK(refused(document({no_caps}, 3)));
    // the field sets per schema are unchanged: a schema 3 entry never takes a schema 1/2 field, in any format; a schema 2 entry reads the same in formats 2 and 3
    for (const int f : {2, 3}) {
      Value legacy_field = mod_entry(native, official); legacy_field.set("region", S("USA"));
      CHECK(refused(document({legacy_field}, f)));
    }
    Value two_entry = mod_entry(native, official);
    two_entry.set("schema_version", I(2)); two_entry.set("native_abi", I(1)); erase(two_entry, "images");
    two_entry.set("revision", S("fixture")); two_entry.set("region", S("USA")); two_entry.set("source_image_sha256", S(std::string(64, '6')));
    two_entry.set("patched_image_sha256", S(std::string(64, '7'))); two_entry.set("bps_sha256", S(std::string(64, '8')));
    const rc::Catalog two2 = rc::parse_catalog(document({two_entry}, 2)), two3 = rc::parse_catalog(document({two_entry}, 3));
    CHECK(two2.ok && two3.ok && two2.entries.size() == 1U && two3.entries.size() == 1U);
    if (two2.ok && two3.ok) CHECK(two2.entries[0].images[0].sha256 == two3.entries[0].images[0].sha256 && two2.entries[0].patched_image_sha256 == two3.entries[0].patched_image_sha256);
    if (!two2.ok) std::printf("  %s\n", two2.error.c_str());
    two_entry.set("minimum_product_version", S("0.11.0"));
    CHECK(rc::parse_catalog(document({two_entry}, 3)).ok && refused(document({two_entry}, 2)));
    // the requirement: a plain release version, format 3 only
    Value wants = mod_entry(native, official);
    wants.set("minimum_product_version", S("0.11.0"));
    const rc::Catalog with_minimum = rc::parse_catalog(document({wants}, 3));
    CHECK(with_minimum.ok && with_minimum.entries.size() == 1U && with_minimum.entries[0].minimum_product_version == "0.11.0");
    CHECK(refused(document({wants}, 2)));   // a format 1/2 document with the new field is refused as before (unknown field)
    CHECK(refused(document({wants}, 1)));
    for (const char *bad : {"0.11", "v0.11.0", ">=0.11.0", "^0.11.0", "0.11.0-rc.1", "0.11.0+build", "01.0.0", "0.11.0 ", "0.11.0.0", "latest", ""}) {
      wants.set("minimum_product_version", S(bad));
      if (!refused(document({wants}, 3))) { std::printf("  accepted minimum '%s'\n", bad); ++failures; }
    }
    wants.set("minimum_product_version", I(11));
    CHECK(refused(document({wants}, 3)));
    wants.set("minimum_product_version", Value{});
    CHECK(refused(document({wants}, 3)));
  }
  // ---- ADR 0404: catalog_format 4 reads what it knows and leaves the rest out ----
  {
    const std::string shot_url = official.screenshots + "one.png";
    const std::vector<std::uint8_t> shot_bytes(300, 7);
    const auto with_picture = [&](const std::string &url, const std::string &digest, long long size) {
      Value e = mod_entry(native, official), shown = Value::make_object(), shot = Value::make_object(), image = Value::make_object();
      shown.set("title", S("Widescreen")); shown.set("summary", S("One line.")); shown.set("group", S("wide")); shown.set("choice", S("16:9"));
      shot.set("url", S(url)); shot.set("sha256", S(digest)); shot.set("size", I(size));
      shown.set("screenshot", std::move(shot));
      image.set("sha256", S(entry.images[0].sha256)); image.set("name", S("World")); image.set("size", I(4096));
      Value images = Value::make_array(); images.push(std::move(image));
      shown.set("images", std::move(images));
      e.set("presentation", std::move(shown));
      return e;
    };
    const Value shown_entry = with_picture(shot_url, segarecomp::sha256_hex(shot_bytes), 300);
    const rc::Catalog c4 = rc::parse_catalog(document({shown_entry}, 4));
    CHECK(c4.ok && c4.entries.size() == 1U && c4.skipped == 0);
    if (c4.ok && !c4.entries.empty()) {
      const rc::Entry &e = c4.entries[0];
      CHECK(e.shown.title == "Widescreen" && e.shown.summary == "One line." && e.shown.group == "wide" && e.shown.choice == "16:9" && !e.shown.example);
      CHECK(e.images[0].name == "World" && e.images[0].size == 4096U && e.shown.screenshot_url == shot_url && e.shown.screenshot_size == 300U);
    }
    CHECK(refused(document({shown_entry}, 3)));   // an older format never carries it
    // an unreadable entry costs itself, an unknown field nothing; the facts of an entry stay as strict as before
    Value broken = mod_entry(native, official); broken.set("trust", S("from-the-future"));
    Value extended = mod_entry(native, official); extended.set("added_later", I(1));
    const rc::Catalog mixed = rc::parse_catalog(document({broken, extended}, 4));
    CHECK(mixed.ok && mixed.entries.size() == 1U && mixed.skipped == 1);
    Value outside = mod_entry(native, official, "https://elsewhere.invalid/x.segapatch");
    const rc::Catalog moved = rc::parse_catalog(document({outside}, 4));
    CHECK(moved.entries.empty());
    // a picture is only ever the catalog's own, of a stated digest and size; anything else is an entry without a picture
    for (const std::string &bad : {std::string("https://elsewhere.invalid/one.png"), official.screenshots + "../one.png", official.screenshots + "a/one.png", official.screenshots + "one.svg", official.screenshots + ".png"}) {
      const rc::Catalog c = rc::parse_catalog(document({with_picture(bad, std::string(64, 'a'), 300)}, 4));
      if (!c.ok || c.entries.size() != 1U || c.entries[0].shown.screenshot_size != 0U || c.entries[0].shown.title != "Widescreen") { std::printf("  picture '%s' was not left out\n", bad.c_str()); ++failures; }
    }
    CHECK(rc::parse_catalog(document({with_picture(shot_url, std::string(64, 'a'), static_cast<long long>(rc::kMaxScreenshotBytes) + 1)}, 4)).entries.at(0).shown.screenshot_size == 0U);
    const fs::path pictures = work / "pictures-test";
    const rc::Entry with = c4.entries.at(0);
    served = shot_bytes;
    int before = calls;
    CHECK(rc::fetch_screenshot(with, pictures, fake, progress) && slurp(rc::screenshot_file(with, pictures)) == shot_bytes && calls == before + 1);
    CHECK(rc::fetch_screenshot(with, pictures, fake, progress) && calls == before + 1);   // kept
    fs::remove_all(pictures);
    served[0] = 8;
    CHECK(!rc::fetch_screenshot(with, pictures, fake, progress) && fs::is_empty(pictures / "pictures"));   // a wrong digest leaves nothing
    before = calls;
    CHECK(!rc::fetch_screenshot(entry, pictures, fake, progress) && calls == before && rc::screenshot_file(entry, pictures).empty());
    // the older document is read only when the server says there is no new one
    std::vector<std::string> asked;
    rc::Fetch first = rc::Fetch::not_found;
    const std::string old_document = document({mod_entry(native, official)}, 3);
    const rc::Transport two_documents = [&](const std::string &url, const fs::path &out, std::uint64_t, rc::Progress &) {
      asked.push_back(url);
      if (asked.size() == 1U) return first;
      spit(out, std::vector<std::uint8_t>(old_document.begin(), old_document.end()));
      return rc::Fetch::ok;
    };
    const rc::CatalogFetch older = rc::refresh_catalog(work / "fallback", official, two_documents, progress);
    CHECK(older.catalog.ok && !older.from_cache && older.error.empty() && asked == (std::vector<std::string>{official.catalog_url, rc::kFormat3CatalogUrl}));
    asked.clear();
    first = rc::Fetch::unavailable;
    CHECK(!rc::refresh_catalog(work / "fallback-2", official, two_documents, progress).catalog.ok && asked.size() == 1U);
  }
  // ---- ADR 0415: a Luau package, here one of a Saturn disc, is listed from format 4 on ----
  {
    Value luau = mod_entry(native, official);
    luau.set("platform", S("saturn")); luau.set("source_identity_kind", S("disc-image-identity")); luau.set("bios_requirement", S("required"));
    luau.set("trust", S("trusted-luau-source")); luau.set("capabilities", list({"drawing.edit", "drawing.read"})); erase(luau, "native_abi");
    const rc::Catalog c = rc::parse_catalog(document({luau}, 4));
    CHECK(c.ok && c.entries.size() == 1U && c.skipped == 0);
    CHECK(refused(document({luau}, 3)) && refused(document({luau}, 2)));   // the older formats never carry one
    const auto left_out = [&](const Value &e) { const rc::Catalog r = rc::parse_catalog(document({e}, 4)); return r.entries.empty() && r.skipped == 1; };
    Value bad = luau; bad.set("native_abi", I(2)); CHECK(left_out(bad));             // no fabricated ABI
    bad = luau; bad.set("executable_code", B(false)); CHECK(left_out(bad));          // scripts are code, and the player is told so
    bad = luau; bad.set("trust", S("trusted-native-source")); CHECK(left_out(bad));
    bad = luau; bad.set("schema_version", I(2)); CHECK(left_out(bad));
    if (c.entries.size() == 1U) {
      const rc::Entry e = c.entries.front();
      CHECK(e.executable_code && e.native_abi == 0U && rc::unsupported_format_reason(e).empty() && rc::unconfirmed_capabilities(e).empty());
      LibraryEntry disc_game = game;
      disc_game.platform_id = "saturn";
      CHECK(rc::match_entry(e, rc::local_image(disc_game)) == rc::Match::compatible);
      disc_game.sha256 = std::string(64, 'd');
      CHECK(rc::match_entry(e, rc::local_image(disc_game)) == rc::Match::other_image);   // another revision of the disc
      CHECK(rc::match_entry(e, rc::local_image(game)) == rc::Match::other_image);        // the same digest as a cartridge
      // what the entry says about the code must be what the package holds
      Value lie = mod_entry(native, official);
      lie.set("trust", S("trusted-luau-source")); erase(lie, "native_abi");
      const rc::Catalog lied = rc::parse_catalog(document({lie}, 4));
      CHECK(lied.entries.size() == 1U);
      served = native;
      if (!lied.entries.empty()) { const rc::Download got = rc::download_package(lied.entries.front(), downloads, fake, progress); CHECK(!got.ok && got.error.find("trust class") != std::string::npos); }
      rc::clear_quarantine(downloads);
    }
  }
  // the version gate: SemVer precedence on the running version, numeric ordering, a pre-release below its release, build metadata ignored, unknown never newer
  CHECK(rc::product_meets("", "dev") && rc::product_meets("", "0.1.0"));
  CHECK(!rc::product_meets("0.11.0", "0.10.0") && rc::product_meets("0.11.0", "0.11.0") && rc::product_meets("0.11.0", "0.12.0") && rc::product_meets("0.11.0", "1.0.0"));
  CHECK(rc::product_meets("0.9.0", "0.10.0") && rc::product_meets("0.10.0", "0.11.0") && !rc::product_meets("0.10.0", "0.9.0") && !rc::product_meets("0.11.0", "0.9.0"));
  CHECK(rc::product_meets("0.99.0", "1.0.0") && !rc::product_meets("1.0.0", "0.99.0") && !rc::product_meets("0.11.1", "0.11.0"));
  CHECK(!rc::product_meets("0.11.0", "0.11.0-rc.1") && !rc::product_meets("0.11.0", "0.11.0-rc.1+abc") && rc::product_meets("0.10.0", "0.11.0-rc.1"));
  CHECK(rc::product_meets("0.11.0", "0.11.0+build.7") && rc::product_meets("0.11.0", "0.11.1-alpha"));
  for (const char *unknown : {"dev", "", "0.11", "v0.11.0", "0.11.0+", "0.11.0-", "0.11.0+a..b", "0.11.0 ", "99999999999.0.0", "0.1.0-x/y"})
    if (rc::product_meets("0.0.1", unknown)) { std::printf("  unknown running version '%s' was compared\n", unknown); ++failures; }
  CHECK(!rc::product_meets("0.11.0-rc.1", "1.0.0") && !rc::product_meets("v1.0.0", "2.0.0"));   // a malformed requirement is never met
  {
    rc::Entry gated = entry;
    gated.minimum_product_version = "0.11.0";
    CHECK(rc::requires_update_reason(gated, "0.10.0") == "it needs Segarecomp 0.11.0 or newer; this is 0.10.0");
    CHECK(rc::requires_update_reason(gated, "dev") == "it needs Segarecomp 0.11.0 or newer; this build's version (dev) cannot be compared");
    CHECK(rc::requires_update_reason(gated, "0.11.0").empty() && rc::requires_update_reason(entry, "dev").empty());
    CHECK(rc::match_entry(gated, rc::local_image(game), "0.10.0") == rc::Match::requires_update);
    CHECK(rc::match_entry(gated, rc::local_image(game), "0.11.0-rc.2") == rc::Match::requires_update);
    CHECK(rc::match_entry(gated, rc::local_image(game), "dev") == rc::Match::requires_update);
    CHECK(rc::match_entry(gated, rc::local_image(game), "0.11.0") == rc::Match::compatible);
    CHECK(rc::match_entry(gated, rc::local_image(game), "0.12.0+linux") == rc::Match::compatible);
    CHECK(rc::match_entry(gated, rc::local_image(same_title), "0.10.0") == rc::Match::other_image);   // the image still decides first
    CHECK(std::string(rc::match_code(rc::Match::requires_update)) == "requires_update");
    rc::Entry gated_future = future;
    gated_future.minimum_product_version = "9.0.0";
    CHECK(rc::match_entry(gated_future, rc::local_image(game), "1.0.0") == rc::Match::requires_update);   // before the format/ABI check
    CHECK(rc::match_entry(gated_future, rc::local_image(game), "9.0.0") == rc::Match::unsupported_format);
  }
  // a data-only schema 3 entry: parses only in format 3, matches, cross-checks and installs without a code approval
  {
    const std::string data3 = document({data_entry(data, official)}, 3);
    const rc::Catalog dc = rc::parse_catalog(data3);
    CHECK(dc.ok && dc.entries.size() == 1U);
    if (!dc.ok) std::printf("  %s\n", dc.error.c_str());
    CHECK(refused(document({data_entry(data, official)}, 2)));   // never in a format 1/2 document
    Value with_null = data_entry(data, official); with_null.set("native_abi", Value{}); with_null.set("capabilities", list({}));
    CHECK(rc::parse_catalog(document({with_null}, 3)).ok);
    Value bad = data_entry(data, official); bad.set("native_abi", I(2)); CHECK(refused(document({bad}, 3)));    // no fabricated ABI
    bad = data_entry(data, official); bad.set("native_abi", I(1)); CHECK(refused(document({bad}, 3)));
    bad = data_entry(data, official); bad.set("executable_code", B(true)); CHECK(refused(document({bad}, 3)));
    bad = data_entry(data, official); bad.set("trust", S("trusted-native-source")); CHECK(refused(document({bad}, 3)));
    if (dc.ok) {
      const rc::Entry d = dc.entries.front();
      CHECK(d.trust == "data-only" && !d.executable_code && d.native_abi == 0U && d.capabilities.empty());
      CHECK(rc::unsupported_format_reason(d).empty() && rc::unconfirmed_capabilities(d).empty());
      CHECK(rc::match_entry(d, rc::local_image(game), "0.0.1") == rc::Match::compatible);
      CHECK(rc::match_entry(d, rc::local_image(same_title), "0.0.1") == rc::Match::other_image);
      served = data;
      const rc::Download got = rc::download_package(d, downloads, fake, progress);
      CHECK(got.ok);
      if (!got.ok) std::printf("  %s\n", got.error.c_str());
      LibraryEntry plain = game;
      const PatchPreview pv = preview_patch(plain, got.file, rom_path);
      CHECK(pv.ok && !pv.info.has_native && pv.mod_trust == "data" && pv.info.identity == d.package_identity);
      const PatchInstall installed_data = install_patch(plain, got.file, rom_path, work / "library-data", 1, false);   // no native-code approval exists or is needed
      CHECK(installed_data.ok && plain.patches.size() == 1U && !plain.patches[0].has_native() && plain.patches[0].mod_trust == "data");
      CHECK(rc::catalog_state(d, plain) == rc::State::installed);
      rc::clear_quarantine(downloads);
      // identity, images and version lies are refused for data entries too
      rc::Entry lie_d = d; lie_d.package_identity = std::string(64, '3'); CHECK(rejects(lie_d, "metadata"));
      lie_d = d; lie_d.images[0].sha256 = std::string(64, '4'); CHECK(rejects(lie_d, "metadata"));
      lie_d = d; lie_d.version = "9.9.9"; CHECK(rejects(lie_d, "metadata"));
      // trust mismatch, both ways: a native package behind a data-only entry, and (above, `as_native`) a data package behind a native entry
      served = native;
      rc::Entry native_as_data = d;
      native_as_data.id = entry.id; native_as_data.version = entry.version; native_as_data.package_identity = entry.package_identity;
      native_as_data.package_size = native.size(); native_as_data.package_sha256 = segarecomp::sha256_hex(native);
      CHECK(rejects(native_as_data, "metadata"));
      native_as_data.capabilities = entry.capabilities; CHECK(rejects(native_as_data, "metadata"));
      served = data;
      rc::Entry data_as_native = entry;
      data_as_native.id = d.id; data_as_native.version = d.version; data_as_native.package_identity = d.package_identity;
      data_as_native.package_size = d.package_size; data_as_native.package_sha256 = d.package_sha256; data_as_native.images = d.images;
      CHECK(rejects(data_as_native, "metadata"));
    }
  }
  // determinism: the same document always yields the same entries
  CHECK(rc::parse_catalog(good).entries.size() == parsed.entries.size() && rc::parse_catalog(good).entries[0].package_identity == parsed.entries[0].package_identity);

  // ---- refresh: only a downloaded AND valid catalog replaces the saved copy; offline keeps it ----
  const fs::path cache = work / "cache";
  CHECK(!rc::load_cached_catalog(cache).catalog.ok);
  served.assign(good.begin(), good.end());
  rc::CatalogFetch fetched = rc::refresh_catalog(cache, official, fake, progress);
  CHECK(fetched.catalog.ok && !fetched.from_cache && fetched.error.empty());
  status = rc::Fetch::unavailable;
  fetched = rc::refresh_catalog(cache, official, fake, progress);
  CHECK(fetched.catalog.ok && fetched.from_cache && !fetched.error.empty() && fetched.catalog.entries.size() == 1U);
  status = rc::Fetch::ok;
  served.assign(16, '{');
  fetched = rc::refresh_catalog(cache, official, fake, progress);
  CHECK(fetched.catalog.ok && fetched.from_cache && !fetched.error.empty());
  served.assign(rc::kMaxCatalogBytes + 1, ' ');
  fetched = rc::refresh_catalog(cache, official, fake, progress);
  CHECK(fetched.catalog.ok && fetched.from_cache);
  const int cached_calls = calls;
  CHECK(rc::load_cached_catalog(cache).catalog.entries.size() == 1U && calls == cached_calls);
  CHECK(!fs::exists(cache / "index.json.partial"));

  // ---- the real transport against the local HTTPS fixture server ----
  if (argc == 9) {
    const std::string base = argv[6], http = argv[8];
    const rc::Transport curl = rc::curl_transport(argv[7]);
    const auto get = [&](const std::string &route, const char *code) {
      rc::Entry e = entry;
      e.url = base + route;
      const rc::Download d = rc::download_package(e, downloads, curl, progress);
      const bool match = std::string(code).empty() ? d.ok : (!d.ok && d.code == code && quarantined() == 0U);
      if (!match) std::printf("  route %s: ok=%d code='%s' %s\n", route.c_str(), d.ok ? 1 : 0, d.code.c_str(), d.error.c_str());
      rc::clear_quarantine(downloads);
      return match;
    };
    CHECK(get("/ok", ""));
    CHECK(get("/redirect-https", ""));
    CHECK(get("/wrong", "digest"));
    CHECK(get("/short", "truncated"));            // a complete response that is shorter than published
    CHECK(get("/cut", "unavailable"));            // the connection closes before the announced length
    CHECK(get("/oversized", "oversized"));
    CHECK(get("/endless", "oversized"));          // no length announced: the streaming bound stops it
    CHECK(get("/redirect-http", "unavailable"));  // never followed to plain HTTP (the fixture's HTTP server would serve the right bytes)
    CHECK(get("/missing", "unavailable"));
    rc::Entry plain = entry;
    plain.url = http + "/ok";
    CHECK(rc::download_package(plain, downloads, curl, progress).code == "unavailable");
    rc::Entry untrusted = entry;
    untrusted.url = base + "/ok";
    CHECK(rc::download_package(untrusted, downloads, rc::curl_transport(), progress).code == "unavailable");   // an untrusted certificate is refused
    rc::Progress cancelled;
    cancelled.cancel.store(true);
    CHECK(rc::download_package(untrusted, downloads, curl, cancelled).code == "cancelled" && quarantined() == 0U);
    // the transport tells a missing file from any other failure, and says why it failed
    CHECK(curl(base + "/missing", downloads / "probe", 64, progress) == rc::Fetch::not_found && progress.detail.find("404") != std::string::npos);
    CHECK(curl(base + "/forbidden", downloads / "probe", 64, progress) == rc::Fetch::unavailable && progress.detail.find("403") != std::string::npos);
    // covers use the same transport; the folder's name is one the ANSI code page of Windows cannot spell
    const fs::path covers = fs::path(argv[1]) / fs::path(u8"cover-\u30b3\u30c3\u30c8\u30f3-\u0416");
    fs::create_directories(covers);
    std::string reason;
    const HttpGet cover = curl_http_get(&reason, argv[7]);
    CHECK(cover(base + "/ok", covers / "image") == 0 && slurp(covers / "image") == slurp(argv[2]));
    CHECK(cover(base + "/missing", covers / "image") == 1 && !fs::exists(covers / "image"));
    CHECK(cover(base + "/forbidden", covers / "image") == 2 && reason.find("403") != std::string::npos);
    CHECK(curl_http_get(&reason)(base + "/ok", covers / "image") == 2 && !reason.empty());   // an untrusted certificate, with curl's reason
    std::printf("launcher_catalog_test: real HTTPS transport section ran\n");
  }
  std::printf("launcher_catalog_test: %s\n", failures == 0 ? "ok" : "FAILED");
  return failures == 0 ? 0 : 1;
}
