// SEG-144-T007: the opt-in smoke test of the published catalog and packages, an operator command of the patch-release smoke tests (docs/product/release-readiness.md). It uses the launcher's OWN code:
// refresh_catalog (the strict parser), match_entry (exact-identity compatibility) and download_package (HTTPS, exact size and SHA-256, shared package validation, claim cross-check).
// It installs, approves, builds and runs NOTHING. It needs no game image: compatibility is asked for the identity each entry itself declares. Everything is downloaded into a new temporary
// folder that is removed before it exits; only the one-line JSON summary on stdout remains. It reaches the network, so no CTest and no CI job runs it against the official catalog; CTest runs
// it against the local fixture server (launcher_catalog_test.py).
//
// usage: launcher_catalog_smoke --product-revision <git revision of this build> [--catalog-url <url> --repository <url> --ca-file <pem>]
// exit: 0 every published package downloaded, verified and matched; 1 anything else (an empty catalog included); 2 usage.
#include "catalog_client.hpp"
#include "json_lite.hpp"
#include "segarecomp/sha256.hpp"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace rc = launcher::remote;
using launcher::json::Value;

namespace {

struct Scratch {
  fs::path dir;
  ~Scratch() {
    if (dir.empty()) return;
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

bool make_scratch(Scratch &out) {
  std::error_code ec;
  const fs::path base = fs::temp_directory_path(ec);
  if (ec) return false;
  std::random_device random;
  for (int attempt = 0; attempt < 16; ++attempt) {
    const fs::path candidate = base / ("segarecomp-catalog-smoke-" + std::to_string(random()) + std::to_string(random()));
    if (fs::create_directory(candidate, ec)) { out.dir = candidate; return true; }   // only a folder THIS run created is ever removed
  }
  return false;
}

Value S(const std::string &s) { return Value::make_string(s); }
Value B(bool b) { return Value::make_bool(b); }

}  // namespace

int main(int argc, char **argv) {
  rc::Policy policy;
  std::string revision, ca_file;
  for (int i = 1; i < argc; i += 2) {
    const std::string key = argv[i];
    if (i + 1 >= argc) { std::fprintf(stderr, "launcher_catalog_smoke: %s needs a value\n", key.c_str()); return 2; }
    const std::string value = argv[i + 1];
    if (key == "--product-revision") revision = value;
    else if (key == "--catalog-url") policy.catalog_url = value;
    else if (key == "--repository") policy.repository = value;
    else if (key == "--ca-file") ca_file = value;
    else { std::fprintf(stderr, "launcher_catalog_smoke: unknown option %s\n", key.c_str()); return 2; }
  }
  if (revision.empty()) { std::fprintf(stderr, "usage: launcher_catalog_smoke --product-revision <revision> [--catalog-url <url> --repository <url> --ca-file <pem>]\n"); return 2; }

  Scratch scratch;
  if (!make_scratch(scratch)) { std::fprintf(stderr, "launcher_catalog_smoke: no temporary folder can be created\n"); return 1; }
  const rc::Transport transport = rc::curl_transport(ca_file);
  rc::Progress progress;
  const rc::CatalogFetch fetched = rc::refresh_catalog(scratch.dir, policy, transport, progress);

  Value report = Value::make_object();
  report.set("tool", S("launcher_catalog_smoke"));
  report.set("product_revision", S(revision));
  report.set("catalog_url", S(policy.catalog_url));
  bool ok = fetched.error.empty() && !fetched.from_cache && fetched.catalog.ok && !fetched.catalog.entries.empty();
  if (!ok) {
    report.set("ok", B(false));
    report.set("error", S(!fetched.error.empty() ? fetched.error : !fetched.catalog.error.empty() ? fetched.catalog.error : std::string("the catalog lists no package")));
    std::printf("%s\n", launcher::json::dump(report).c_str());
    return 1;
  }
  {
    std::ifstream in(scratch.dir / "index.json", std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    report.set("catalog_sha256", S(segarecomp::sha256_hex(bytes)));   // the catalog revision tested
  }
  Value packages = Value::make_array();
  for (const rc::Entry &entry : fetched.catalog.entries) {
    Value row = Value::make_object();
    row.set("id", S(entry.id));
    row.set("version", S(entry.version));
    row.set("platform", S(entry.platform));
    row.set("release", S(entry.release));
    row.set("source_commit", S(entry.source_commit));
    row.set("package_sha256", S(entry.package_sha256));
    // what this build tells a user who holds exactly the declared image, and that any other image matches nothing
    Value matches = Value::make_array();
    bool matched = !entry.images.empty();
    for (const rc::Image &image : entry.images) {
      const rc::Match match = rc::match_entry(entry, rc::LocalImage{entry.platform, entry.identity_kind, image.sha256, true});
      matches.push(S(rc::match_code(match)));
      // ADR 0351: requires_update (the build under test is older than the entry's minimum_product_version) is reported, and the package is still verified
      matched = matched && match != rc::Match::other_image && match != rc::Match::unsupported_format && match != rc::Match::bios_missing;
    }
    const bool other_refused = rc::match_entry(entry, rc::LocalImage{entry.platform, entry.identity_kind, std::string(64, '0'), true}) != rc::Match::compatible;
    row.set("match", std::move(matches));
    row.set("other_image_not_compatible", B(other_refused));
    const rc::Download download = rc::download_package(entry, scratch.dir, transport, progress);
    row.set("download", S(download.ok ? std::string("verified") : download.code));
    if (!download.ok) row.set("error", S(download.error));
    rc::clear_quarantine(scratch.dir);
    const bool passed = download.ok && matched && other_refused;
    row.set("passed", B(passed));
    ok = ok && passed;
    packages.push(std::move(row));
  }
  report.set("packages", std::move(packages));
  report.set("ok", B(ok));
  std::printf("%s\n", launcher::json::dump(report).c_str());
  return ok ? 0 : 1;
}
