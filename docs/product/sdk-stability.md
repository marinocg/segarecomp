# SDK stability policy

What a mod author can rely on, per public interface. The project is **before a public beta**: no beta has been declared, and nothing here is a support or long-term-compatibility commitment. A promise is listed as **checked** only when a test or CI step in this repository would fail if it were broken; everything else is a **review rule**, which people follow and CI cannot prove. Decision: [ADR 0333](../decisions/0333-sdk-stability-policy-versioned-api-lists-and-catalog-field-evolution.md).

## Tiers

| Tier | A change may | A user can expect |
| --- | --- | --- |
| `frozen` | clarify only | existing input keeps its meaning |
| `stable-additive` | add; break only with a `breaking` log entry, a migration document and the deprecation rule below | what works keeps working; **new** additions need a newer product |
| `beta` | add, deprecate, or break with a `breaking` log entry and a migration document | changes are announced and written down, not avoided |
| `deprecated` | add nothing new for new work; no breaking change while its removal gate is closed | existing use keeps working until a separate removal decision |

## Interfaces

Each name in the first column is a list in [`sdk-api-versions.json`](sdk-api-versions.json), which records its tier and a version log.

| List | Interface | Tier | Promise | Checked by |
| --- | --- | --- | --- | --- |
| `package-schema-3` | schema 3 manifest and payload kinds | stable-additive | unknown fields, kinds and capabilities are refused, never ignored, so a package using a new field needs a product that knows it | `mod_package_test`, `mod_project_test` |
| `native-abi-2` | native C11 headers, ABI major 2 | stable-additive | within major 2, a host accepts a provider that requires a minor less than or equal to its own; tables are size-prefixed and grow at the end ([native SDK ABI 2](../architecture/native-sdk-abi-2.md)) | `sdk_sample_abi2_build_test`, label `abi2-parity` |
| `native-abi-1` | ABI 1 header | deprecated | not removed until the gate of [ADR 0322](../decisions/0322-abi-1-deprecation-and-removal-gate.md) is met and removal is separately decided | label `abi1-compat` |
| `luau-api` | functions, capabilities and type declarations | beta | the declarations match the running product | `mod_luau_api_test` |
| `capability-catalogue` | capability names and levels | beta | a capability a platform lacks refuses the package | `mod_package_test`, `mod_platform_conformance_tests` |
| `cli` | the commands and options in the printed usage texts ([what is monitored](#what-the-cli-list-monitors)) | beta | scripts may depend on command and option names, the JSON members `ok` and `class`, and refusal **class** values; message text is never stable | drift of the usage texts: `api_stability_test`; refusal classes: `mod_workflow_test` (the ones it names) |
| `catalog-entry-fields` | the fields and limits the launcher accepts in the catalog | stable-additive | see [catalog evolution](#catalog-evolution) | `launcher_catalog_test` |

**Legacy packages** (schema 1: ROM change only; schema 2: with ABI 1 native code) are `frozen`: they stay readable with unchanged meaning ([schema 3 section 1](../architecture/segapatch-schema-3.md#1-scope-and-compatibility); checked by `segapatch_package_test` and `segapatch_native_package_test`). They have no list of their own because their format takes no additions.

**Not covered:** C++ interfaces inside `libs/`, generated C, build-directory layout, report fields not named above, save-state formats (a state is bound to its exact program and may stop loading after any change: [save states](save-states.md)) and performance figures.

## What CI enforces, and what it does not

`tools/check_api_stability.py` (CTest `api_stability_test`; on pull requests also with `--base`) fails when a list's text, **source selectors or tier** change without a new log entry, when an earlier entry is edited or dropped (`--base` only), when a `breaking` entry has no migration document or is made on a list that is, or was just before, `frozen` or `deprecated`, and when the support table below differs from the support matrix. A list is text: renaming a comment in a header also needs an entry (class `clarification`).

**Policy amendments.** Changing what a list monitors, or its tier, changes the promise. It needs its own log entry whose note says why, and the same change must update this page. CI makes the entry mandatory; whether the amendment is justified is for review. A list that leaves `frozen` or `deprecated` records that move as its own entry before any breaking change; for the legacy readers and ABI 1 it also needs the decision their ADRs require.

### What the `cli` list monitors

The usage texts the program prints: the top-level usage (which includes developer diagnostic commands), `build`, `patch`, `mod`, `mod set`, `mod disc-*` and `sega-cd`. **Not monitored:** an option a command accepts but no usage text names; the options of built game programs (`--instruction-budget`, the `--mod-*` observation options); the launcher's command line; report members and refusal classes (tests cover the ones they name); and behaviour behind an unchanged usage line.

It **cannot** check that a note is true, that the chosen change class is right, that behaviour behind an unchanged list is unchanged, or that a deprecation window passed. Those are review rules.

## Deprecation (review rule)

1. Announce it in the list's log (class `deprecation`), in the [changelog](../../CHANGELOG.md) and on the interface's own page, naming the replacement.
2. Keep it working in **at least one published release that carries the announcement**.
3. Remove it only with a `breaking` entry and a [migration document](migration-guide-template.md). ABI 1 and the legacy package readers have the stricter rules above.

## Documentation versions

* Documentation is versioned **with the source**: the documents of release `vX.Y.Z` are the files at that tag. `main` describes unreleased behaviour, and the [changelog](../../CHANGELOG.md) says what a release contains.
* A site or package that copies these documents pins one product revision and says which one.
* A list's log revision is not a product version: it counts changes to that list.
* Migration documents: [schema 1/2 to schema 3](migration-schema-2-to-3.md), [ABI 1 to ABI 2](native-abi-migration.md); new ones start from the [template](migration-guide-template.md).

## Catalog evolution

The launcher refuses a catalog document with a field it does not know, or beyond its limits, and keeps its saved copy ([ADR 0332](../decisions/0332-official-catalog-provenance-updates-and-rollback.md)). It stays strict, so that an unrecognised field can never change meaning unnoticed. Therefore the **publisher** carries compatibility:

1. A new field, a widened limit or a changed meaning in `catalog/index.json` takes a **new `catalog_format`**, or is published only after the oldest launcher the publisher states it supports already accepts it.
2. The publisher's validator should enforce the field set and limits of that oldest supported launcher: besides the `catalog-entry-fields` list, the launcher refuses control and bidirectional-override characters, text over 4096 bytes, lists over 64 items, ids over 128 characters, empty optional texts, documents over 1 MiB and more than 512 entries.
3. A launcher that meets a newer format keeps its saved copy and says that the refresh failed. The publisher states which releases still receive updates before publishing a new format.
4. **Format 3** ([ADR 0351](../decisions/0351-versioned-catalog-format-3-minimum-product-version-and-data-only-entries.md)) is published as `catalog/index-3.json` beside the unchanged format-2 `catalog/index.json`. It adds the optional per-entry `minimum_product_version` (a plain `MAJOR.MINOR.PATCH`) and data-only schema 3 entries (`trust` `data-only`, `executable_code` false, no `native_abi`, capabilities optional). Launchers that read format 3 fetch only `index-3.json`; earlier launchers keep reading `index.json`, which must never carry a format-3-only field or entry.
5. **Format 4** ([ADR 0404](../decisions/0404-launcher-news-mods-page-and-catalog-format-4.md)) is published as `catalog/index-4.json` beside the others. It adds the optional per-entry `presentation` (title, summary, group, screenshot, No-Intro names) and is read leniently: an unknown field is ignored and an entry that cannot be read is left out, so a later addition no longer needs a new format unless it changes a meaning.

Points 1 to 3 are **publisher obligations**. The validator and shared test vectors live in the patches repository and are changed through its own delivery route; **this repository does not check them**, and they are not in place merely because this page states them.

## Support level per platform and capability

Generated from the [support matrix](mod-support-matrix.md), which also names the tests behind each row. The interface promises above apply where a row is `supported-and-tested` or `supported-with-limitations`. An `experimental` row may change in any release (a list change is still logged). An `unsupported` row carries no promise.

<!-- support:begin -->
| Capability | Genesis / Mega Drive | Master System | Sega CD | Saturn |
| --- | --- | --- | --- | --- |
| Package identity and build | supported-with-limitations | supported-with-limitations | experimental | experimental |
| Guest data/code modifications | supported-with-limitations | supported-with-limitations | experimental | unsupported |
| Luau lifecycle and gameplay scripting | supported-with-limitations | supported-with-limitations | experimental | experimental |
| Native C11 extension support | supported-with-limitations | supported-with-limitations | experimental | experimental |
| Input modifications | supported-with-limitations | supported-with-limitations | experimental | experimental |
| Memory access | supported-with-limitations | supported-with-limitations | experimental | experimental |
| Function hooks | supported-with-limitations | unsupported | unsupported | unsupported |
| Asset authoring | experimental | supported-with-limitations | experimental | experimental |
| Graphics and HUD | supported-with-limitations | supported-with-limitations | experimental | experimental |
| Widescreen presentation (4:3 to 32:9 geometry; coverage is per package and per scene) | supported-with-limitations | experimental | experimental | experimental |
| Guest-native audio | supported-with-limitations | supported-with-limitations | experimental | unsupported |
| Enhanced audio | unsupported | unsupported | unsupported | unsupported |
| Multiple-mod composition | supported-with-limitations | supported-with-limitations | unsupported | unsupported |
| Save states / rewind with mods | supported-with-limitations | supported-with-limitations | experimental | experimental |
| Developer tooling | supported-with-limitations | unsupported | unsupported | experimental |
| Public docs and patch distribution | supported-with-limitations | supported-with-limitations | experimental | experimental |
<!-- support:end -->
