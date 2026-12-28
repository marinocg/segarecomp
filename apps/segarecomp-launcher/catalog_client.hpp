#pragma once

// SEG-143-T003 (ADR 0332): the official patch catalog, without any UI. Four separate steps, none of which ever executes anything:
//   1. parse_catalog: strict, bounded validation of the catalog document (catalog_format 1 to 4; ADR 0351: format 3 adds minimum_product_version and data-only
//      schema 3 entries; ADR 0404: format 4 adds how a mod is shown and is read leniently, an entry this release cannot use being skipped instead of refusing the list);
//   2. match_entry:   compatibility by the EXACT image identity of the declared kind and the package format/ABI this build can install (never by title);
//   3. download_package: HTTPS only (also across redirects) into a quarantine folder, exact size and SHA-256, then the shared libs/media package
//      validation and a cross-check of the catalog's claims against the package's own manifest;
//   4. the caller hands the quarantined file to the ordinary preview_patch / approval / install_patch flow. This layer installs and approves nothing.
// catalog_state is the update/rollback vocabulary of ADR 0332: it is computed from recorded facts and changes nothing.

#include "library_catalog.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace launcher::remote {

inline constexpr std::size_t kMaxCatalogBytes = 1U << 20U;
inline constexpr std::size_t kMaxCatalogEntries = 512;
inline constexpr std::size_t kMaxTextBytes = 4096;      // any one string of an entry
inline constexpr std::size_t kMaxListItems = 64;        // limitations, capabilities, images
// ADR 0404: this release reads the format-4 document and asks for the format-3 one only when the server says that the first does not exist. The older documents
// stay published for older launchers and are still accepted when read (a saved copy, or a policy that names one).
inline constexpr const char *kOfficialCatalogUrl = "https://marinocg.github.io/segarecomp-patches/catalog/index-4.json";
inline constexpr const char *kFormat3CatalogUrl = "https://marinocg.github.io/segarecomp-patches/catalog/index-3.json";
inline constexpr const char *kLegacyCatalogUrl = "https://marinocg.github.io/segarecomp-patches/catalog/index.json";
inline constexpr const char *kOfficialRepository = "https://github.com/marinocg/segarecomp-patches";

// What is trusted: where the catalog is read from and the ONE repository whose releases may be downloaded. Only tests use another policy.
struct Policy {
  std::string catalog_url = kOfficialCatalogUrl;
  std::string fallback_url = kFormat3CatalogUrl;   // read when catalog_url is not published; "" = none
  std::string screenshots = "https://marinocg.github.io/segarecomp-patches/catalog/screenshots/";   // the one place a picture may come from
  std::string repository = kOfficialRepository;
};

struct Image {
  std::string label, sha256;
  std::string name{};                    // format 4: the region and release in words ("USA, Europe"); "" = not stated
  std::uint64_t size = 0;                // format 4: the file size of a cartridge image; 0 = not stated
};

inline constexpr std::uint64_t kMaxScreenshotBytes = 512U << 10U;

// catalog_format 4: how a mod is shown. It decides nothing: compatibility, trust and the download come from the other fields.
struct Presentation {
  std::string title, summary;            // "Widescreen"; one line on what the player gets. "" = none (an older document): the entry is shown by its name
  std::string screenshot_url, screenshot_sha256;
  std::uint64_t screenshot_size = 0;     // 0 = no screenshot
  std::string group, choice;             // entries of one group are one mod with a choice between them
  bool example = false;                  // a test package for mod authors: never listed
};

struct Entry {
  std::string id, version, name, platform, game;
  std::string identity_kind;             // cartridge-image-sha256 | disc-image-identity
  std::string bios_requirement;          // none | required | optional
  int schema_version = 0;                // 1 | 2 | 3
  unsigned native_abi = 0;               // 0 = no native code
  std::vector<std::string> capabilities;
  std::string trust;                     // data-only | trusted-native-source | trusted-luau-source (format 4, ADR 0415)
  bool executable_code = false;
  std::string package_sha256, package_identity;
  std::uint64_t package_size = 0;
  std::vector<Image> images;             // the exact images it targets (schema 1/2: the one source image)
  std::string patched_image_sha256;      // schema 1/2 only
  std::string license, evidence_tier, gameplay, supported_scope;
  std::vector<std::string> limitations;
  std::string release, url;              // the pinned release asset
  std::string source_repository, source_commit;
  std::string superseded_by;             // "<id>@<version>" or ""
  std::string minimum_product_version;   // catalog_format 3 and later: "MAJOR.MINOR.PATCH" or "" (no requirement)
  Presentation shown;
};

struct Catalog {
  bool ok = false;
  std::string error;                     // plain-language reason; `entries` is empty then (before format 4 one bad entry refuses the whole document)
  int skipped = 0;                       // format 4: entries this release cannot read and does not show
  std::vector<Entry> entries;
};

[[nodiscard]] Catalog parse_catalog(std::string_view text, const Policy &policy = {});

// An image the user holds, by the identity of its declared kind. A game title is deliberately not part of it.
struct LocalImage {
  std::string platform;                  // genesis | master-system | game-gear | sega-cd | saturn
  std::string identity_kind;             // cartridge-image-sha256 | disc-image-identity
  std::string digest;                    // 64 lowercase hex: the cartridge image SHA-256, or the disc identity (Sega CD: ADR 0287; Saturn: the digest of the data track)
  bool has_bios = false;                 // sega-cd: the game uses the user's BIOS; without one (the native firmware) no mod can be built, whatever the entry's bios_requirement. saturn: always, because Install asks for it
};
[[nodiscard]] LocalImage local_image(const LibraryEntry &entry);   // Sega CD: the measured canonical disc identity (empty until it is measured: it then matches nothing, scd_identity_pending)

enum class Match {
  compatible,
  unconfirmed,            // the exact image, but the catalog lists a capability this build does not provide and cannot say whether it is required: only the package decides
  other_image,            // not made for this exact image (platform, identity kind or digest differ)
  bios_missing,           // the exact disc, but the entry requires a BIOS that is not available
  unsupported_format,     // a package format, native ABI or capability this build cannot install
  unsupported_platform,   // the exact image, but this build installs no mods for the platform
  requires_update,        // the exact image, but the entry needs a newer Segarecomp than this one (or this build's version cannot be compared): never offered or downloaded
};
[[nodiscard]] const char *match_code(Match match);
// "" unless the entry's format, ABI or a capability name definitely rules this build out (then the plain-language reason). For schema 3 a name the shared
// capability catalogue does not know is definite: the package reader refuses it, required or optional.
[[nodiscard]] std::string unsupported_format_reason(const Entry &entry);
// Schema 3, Genesis, Sega CD and Saturn: the listed capabilities the generated-native route does not serve (shared registry: native_scheduled_capabilities / scd_native_scheduled_capabilities and the adapter table; for Saturn the adapter table alone). A schema 3
// catalog list may hold optional capabilities, which a package installs without, and omits no required one; it does not say which is which.
[[nodiscard]] std::vector<std::string> unconfirmed_capabilities(const Entry &entry);
// The version of this Segarecomp (SEGARECOMP_LAUNCHER_VERSION). A development build reports the CMake project version unless the release version is configured.
[[nodiscard]] const char *running_product_version();
// ADR 0351: whether a product of version `running` (MAJOR.MINOR.PATCH[-prerelease][+build], SemVer precedence, build metadata ignored) meets `minimum`
// (MAJOR.MINOR.PATCH or "" = no requirement). A running version that does not parse (e.g. "dev") is unknown and never meets a requirement.
[[nodiscard]] bool product_meets(const std::string &minimum, std::string_view running);
// "" when `running` meets the entry's minimum_product_version; else the plain-language reason (e.g. "it needs Segarecomp 0.11.0 or newer; this is 0.10.0").
[[nodiscard]] std::string requires_update_reason(const Entry &entry, std::string_view running = running_product_version());
// Order: the exact image, then the product version, then the package format/ABI/capabilities, BIOS and platform. `running` is injectable for tests.
[[nodiscard]] Match match_entry(const Entry &entry, const LocalImage &image, std::string_view running = running_product_version());

// ADR 0332 update / rollback state of a catalog entry for one library game.
enum class State {
  not_installed,
  installed,              // this exact package identity is installed
  update_available,       // not installed; an OLDER version of the same package id is. Installing is a separate package with its own approval and saves.
  older_than_installed,   // not installed; a NEWER version of the same package id is. Installing it is a rollback; no newer save is touched.
  superseded,             // the publisher replaced this version (superseded_by) and it is not installed
};
[[nodiscard]] const char *state_code(State state);
[[nodiscard]] State catalog_state(const Entry &entry, const LibraryEntry &game);
// SemVer precedence of two catalog versions: <0, 0, >0.
[[nodiscard]] int compare_versions(const std::string &a, const std::string &b);

// ---- transport ----
enum class Fetch { ok, unavailable, too_large, cancelled, not_found };   // not_found: the server answered 404 or 410; anything less certain is unavailable
struct Progress {
  std::atomic<std::uint64_t> received{0};
  std::atomic<bool> cancel{false};
  std::string detail;   // why the last transfer failed, in curl's words. Written by the worker that transfers; read by others only once that worker has ended.
};
// One HTTPS GET into `out`, never writing more than `max_bytes`. Anything but Fetch::ok leaves no file.
using Transport = std::function<Fetch(const std::string &url, const std::filesystem::path &out, std::uint64_t max_bytes, Progress &progress)>;
// The system curl (fixed argument list, no shell, no user configuration file, https only also across redirects, time limits); the byte limit is
// enforced here while streaming, whatever the server announces. `ca_file` replaces the system trust store (tests with a local fixture server).
[[nodiscard]] Transport curl_transport(std::filesystem::path ca_file = {}, int max_seconds = 120);
// The system curl, or "" when this machine has none.
[[nodiscard]] std::filesystem::path system_curl();

struct CatalogFetch {
  Catalog catalog;
  bool from_cache = false;               // the saved copy (offline or never refreshed)
  std::string error;                     // why the refresh failed ("" on success)
};
// Downloads, validates and only then replaces the saved copy `<work_dir>/index.json`. A failed or invalid download keeps the previous copy and
// returns it with `from_cache` and the reason.
[[nodiscard]] CatalogFetch refresh_catalog(const std::filesystem::path &work_dir, const Policy &policy, const Transport &transport, Progress &progress);
// The screenshot of an entry as a file in `<work_dir>/pictures/`, fetched once and kept while its digest is listed; "" when there is none or it does not match.
[[nodiscard]] std::filesystem::path screenshot_file(const Entry &entry, const std::filesystem::path &work_dir);   // no network, no check that it exists
[[nodiscard]] bool fetch_screenshot(const Entry &entry, const std::filesystem::path &work_dir, const Transport &transport, Progress &progress);
// The saved copy only: no network.
[[nodiscard]] CatalogFetch load_cached_catalog(const std::filesystem::path &work_dir, const Policy &policy = {});

struct Download {
  bool ok = false;
  std::string code;                      // "" | unsupported | unavailable | cancelled | oversized | truncated | digest | package | metadata | storage
  std::string error;                     // plain-language reason
  std::filesystem::path file;            // the verified, still unapproved and uninstalled package in quarantine
};
// `<work_dir>/quarantine/<package sha256>.segapatch`. Nothing is left behind on failure.
[[nodiscard]] Download download_package(const Entry &entry, const std::filesystem::path &work_dir, const Transport &transport, Progress &progress);
// Removes everything in the quarantine folder (plain files only; a link is never followed).
void clear_quarantine(const std::filesystem::path &work_dir);

}  // namespace launcher::remote
