# ADR 0333: SDK stability policy, versioned API lists and catalog field evolution

- Status: **proposed** (SEG-144-T006). It is accepted when the change that adds it is reviewed and merged. Builds on [ADR 0281](0281-segapatch-schema-3.md), [ADR 0283](0283-native-sdk-abi-2.md), [ADR 0322](0322-abi-1-deprecation-and-removal-gate.md) and [ADR 0332](0332-official-catalog-provenance-updates-and-rollback.md).
- Scope: documentation, one standard-library gate, its test and one CI step. No runtime behaviour changes.

## Context

Outside authors depend on several interfaces with different histories: legacy packages promised readable forever, a versioned native ABI, a Luau API generated from the product, a command line, and a catalog the launcher reads strictly. Only the Luau API had a drift test, and it checked that two generated files match the product, not that a change was announced. The publisher's documented rule (additive optional catalog fields keep `catalog_format`) contradicts the launcher, which refuses unknown fields.

## Decision

1. The [stability policy](../product/sdk-stability.md) assigns each public list a tier and separates what CI checks from review rules. No time-based or long-term support window is promised.
2. Each list (its tier, its source selectors and the selected text) is hashed into an append-only log (`docs/product/sdk-api-versions.json`). Changing a selector or a tier is a policy amendment with its own entry. The `cli` list covers the printed usage texts, not every accepted option. `tools/check_api_stability.py` fails on an unrecorded change, on an edited earlier entry (against a base revision), and on a `breaking` entry without a migration document or on a frozen or deprecated list.
3. Catalog evolution: **the launcher stays strict**; the publisher takes a new `catalog_format` for any new field, wider limit or changed meaning, unless the oldest launcher it supports already accepts it, and validates against that launcher's rules.

## Alternatives

* **Relax the launcher to ignore unknown fields.** Rejected: a field it ignores could change what another field means, and the strict reader is the safety property of ADR 0332.
* **Compare parsed APIs instead of text.** Rejected for now: it needs a parser per interface (C headers, a Markdown schema, usage text). Hashing text is coarse (a comment needs a `clarification` entry) and cannot miss a textual change.
* **A promised support window in months.** Rejected: nothing can check it, and there is no release cadence to derive it from.

## Consequences

Editing a listed header, the schema's manifest or payload sections, the capability table, a usage line or the accepted catalog fields now needs a log entry in the same change. A change of behaviour that leaves the text unchanged is not detected. Decision 3 binds the patches repository only once that repository adopts it through its own route; until then its validator and this policy can disagree.
