# ADR 0351: Versioned catalog format 3: `minimum_product_version` and data-only schema 3 entries

- Status: Accepted. Extends ADR 0332 (official catalog provenance, updates and rollback) and ADR 0348 (catalog on by default). Follows the catalog-evolution rule of
  ADR 0333 and the [SDK stability policy](../product/sdk-stability.md#catalog-evolution): the launcher stays strict, so a new field takes a new `catalog_format`.
- Task: SEG-153-T065. No server, database or backend is added.

## 1. Question

Two facts cannot be written in the catalog the launcher reads today (`catalog/index.json`, `catalog_format` 1 or 2):

1. **A package needs a newer Segarecomp.** A package can be valid for every reader yet behave as documented only from some product release on (a runtime fix it
   relies on). Older launchers install it anyway; the published changelog is the only warning.
2. **A data-only schema 3 package.** Format 2 accepts schema 3 entries only as trusted native source with native ABI 2 and capabilities, so an honest data-only
   schema 3 package (ROM data edits, trust class `data`) cannot be listed without fabricating a native ABI or an executable-code claim.

Adding either field to `catalog/index.json` would make every released launcher refuse the whole document (unknown field), so all players would lose the catalog.

## 2. Decision

1. **A new, separately published document.** `catalog_format` 3 is published at
   `https://marinocg.github.io/segarecomp-patches/catalog/index-3.json` (`kOfficialCatalogUrl`). The legacy format-2 `catalog/index.json`
   (`kLegacyCatalogUrl`) stays published, unchanged and immutable for older launchers; it simply never lists entries that need format 3. Generating both from one
   authoritative metadata source is the publisher's job (patches repository).
2. **This launcher reads formats 1, 2 and 3.** Formats 1 and 2 behave exactly as before: the same accepted fields, rules and refusal messages; a format 1/2
   document carrying `minimum_product_version` or a data-only schema 3 entry is refused as before. A saved copy of either format remains readable.
3. **No automatic fallback.** The default policy fetches only the format-3 document. The transport (system `curl --fail`) reports every HTTP error, a DNS failure
   and an offline machine alike as "unavailable"; it cannot tell "not found" apart cleanly, so falling back would also hide outages and tampering behind an older
   document. A failed refresh keeps the saved copy, as before. The publisher must therefore publish `index-3.json` before a release with this ADR ships.
4. **Format 3 = format 2 plus:**
   - `minimum_product_version` (optional, per entry): a plain release version `MAJOR.MINOR.PATCH` (numeric, no leading zeros). No `v` prefix, comparison operator,
     range, pre-release or build suffix. Anything else refuses the document.
   - **Data-only schema 3 entries:** `trust` = `data-only`, `executable_code` = false, `native_abi` absent or null (never fabricated), `capabilities` absent or a
     (possibly empty) list. Native schema 3 entries keep exactly the format-2 rule (trusted native source, executable code, native ABI 2, non-empty capabilities).
     Any other combination is refused. License and every other field rule are unchanged.
5. **Version semantics** (`product_meets`, a pure function; the running version is a parameter so tests inject it):
   - The running version (`SEGARECOMP_LAUNCHER_VERSION`) is parsed as `MAJOR.MINOR.PATCH[-prerelease][+build]` and compared by SemVer precedence: numeric parts as
     numbers (0.9.0 < 0.10.0 < 0.11.0; 1.0.0 > 0.99.0), a pre-release lower than its release (0.11.0-rc.1 does not meet 0.11.0), build metadata ignored.
   - A running version that does not parse (e.g. `dev`) is **unknown and never meets** a requirement. Unknown is never treated as newer.
   - A development build reports the CMake project version (currently 0.1.0) unless the release version is configured; it is therefore older than any real
     minimum. That is deliberate and deterministic; the reason text says which version is running.
   - No requirement means every product, as before.
6. **Match order.** `match_entry` checks the exact image first (`other_image`), then the product version (`requires_update`, match code `requires_update`), then
   format/ABI/capabilities (`unsupported_format`), BIOS and platform. `requires_update_reason` gives the plain-language reason, for example "it needs Segarecomp
   0.11.0 or newer; this is 0.10.0" or "...; this build's version (dev) cannot be compared".
7. **Enforcement boundary: the official catalog offer and install.** A `requires_update` entry is never downloadable: it is not offered in a game's Mods tab, does not
   produce an availability mark, is never chosen as the newest offered version of its package id (an older version this build meets is offered instead) and
   `catalog_download` refuses it before any request. It stays visible on the catalog page with the update-required reason. An already installed package keeps its
   `installed` state and stays usable; nothing installed is removed, disabled or changed. **Manual and local-file installs are not protected**: the package
   manifest and schema are unchanged and carry no product requirement, so a package file the player chooses in a game's Mods tab, or installs or builds with the
   command line, is accepted as before. `download_package` itself stays a pure integrity step (the published-catalog smoke command still verifies every artifact).
8. **Cross-check (schema 3).** The downloaded package's trust class must equal the entry's: `data-only` requires manifest trust class `data`;
   `trusted-native-source` requires trust class `native` with the same native ABI. A native (or Luau) package is never accepted for a data-only entry, nor a data
   package for a native one. Package identity, id/version/platform and the image set are checked as before.
9. **Data-only offers use the existing flow.** The verified file goes to the ordinary preview and install sheet. The library records trust `data`, no native-code
   approval is asked or stored, and the build uses `--data-package`. Native approval rules for native packages are unchanged.

## 3. Consequences

- Older launchers keep working from the unchanged format-2 document and never see format-3-only entries. New launchers see both kinds of entry.
- A format 4 (or any unknown format) is refused with "update Segarecomp", as before.
- `launcher_catalog_test` covers format acceptance and refusal, the requirement syntax, version ordering, pre-release and build metadata, unknown running versions,
  the match order, data-only parsing, matching, download, cross-check, trust mismatch both ways and installation without approval; `launcher_catalog_gui_test`
  covers a `requires_update` entry that is shown but never offered, marked or downloaded, the older-version offer beside it, and a data-only offer installed with no
  code approval.
- Revisit if the transport gains a distinguishable "not found" result and a fallback to the legacy document becomes useful, or if package manifests gain their own
  product requirement (then manual installs could be gated too).
