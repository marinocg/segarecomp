# ADR 0332: the official catalog in the launcher: provenance, no signatures yet, and update / rollback rules

- Status: accepted (combined delivery F25: SEG-143-T003, SEG-143-T004, SEG-143-T005).
- Builds on: ADR 0266/0267 (packages and trusted native source), 0278 (per-variant saves), 0281 (schema 3 identity). The catalog format is owned by the public patches repository (`docs/catalog-format.md` there).
- Evidence: synthetic fixtures in this repository (`launcher_catalog_test`, `launcher_catalog_gui_test`). Nothing here is a statement about any published mod's quality or any game's compatibility.

## Context

The launcher can optionally read the official static catalog and download a published package. A catalog entry names an executable package: schema 2 and schema 3 packages carry C source that runs with the player's own permissions.

## Decision 1: what is trusted, and what the client enforces

The trust root is **one fixed origin and one fixed repository**: the catalog is read from `https://marinocg.github.io/segarecomp-patches/catalog/index.json`, and a package may only be the version-pinned release asset
`https://github.com/marinocg/segarecomp-patches/releases/download/<release>/<id>.segapatch`. No third-party catalog can be configured. Transport is the system `curl`, HTTPS only including redirects, with the user's `curlrc` ignored, the certificate store `curl` uses (including its `CURL_CA_BUNDLE` / `SSL_CERT_FILE` overrides), time limits and a byte limit enforced by the launcher while streaming.

1. The catalog (`catalog_format` 1 or 2, at most 1 MiB and 512 entries) is validated strictly: unknown or duplicate fields, another repository or URL form, malformed digests, control or bidirectional-override characters, or inconsistent trust fields refuse the **whole document**. A newer `catalog_format` is refused, not guessed.
   Consequence: the client is stricter than the publisher's validator. A new optional field, a control character or line break in a text, a text over 4096 bytes, a list over 64 items, an id over 128 characters or an empty optional text makes launchers refuse the catalog (they keep their saved copy). The publisher must treat any new field as a change that needs a launcher release first, and should enforce these limits.
2. Compatibility is the exact identity of the declared kind (cartridge SHA-256; disc identity plus BIOS requirement for a disc) and a package format, native ABI and capability set this build can install. Titles are only displayed and searched.
   Capability metadata is judged against the shared product registry. A schema 3 name the capability catalogue does not know is incompatible (the package reader refuses it, required or optional). A schema 3 list holds the required capabilities and may hold optional ones without saying which, so a known name the Genesis native route does not serve makes compatibility **unconfirmed**: it is labelled so, never shown as plainly installable, and the downloaded package decides in the unchanged package validation. Schema 1/2 capabilities are all required.
   The library implements the disc rule, but the launcher records no catalog disc identity for a Sega CD game and installs no Sega CD mods, so no disc entry can match in the application today.
3. A download goes to a quarantine folder, must have exactly the published size and SHA-256, must pass the shared package reader, and the catalog's claims must agree with the package's own manifest (identity, id, version, platform, trust class, ABI, target images, capabilities: exactly the required set for schema 1/2; for schema 3 every required capability listed and nothing undeclared, while optional ones may be left out). Otherwise it is deleted.
4. The verified file then enters the **unchanged** local flow: preview against the player's own image, the approval sheet, `install_patch`. Discovery and download never execute, install, approve, select or build anything. While your data is being moved (and until the restart) catalog transfers are stopped and a verified file is discarded. A cancel (the button, or turning the catalog off, even if it is turned on again) holds until the approval sheet has the file: also a transfer that had already completed or a verified file waiting behind another sheet is discarded, and a refresh result is not applied. A refresh that had already replaced the saved copy before the cancel leaves that validated copy.
5. The catalog is off by default. Off means no request. On, requests happen only when the player presses a button. **Superseded by [ADR 0348](0348-official-catalog-enabled-by-default.md)
   (operator decision, SEG-153-T058):** the catalog is on by default with an explicit stored opt-out, and one automatic catalog retrieval per session is allowed when
   there is no usable saved copy. Off still means no request; downloads still happen only when the player presses a button. The launcher asks only for the two URLs above and follows the HTTPS redirects they answer with (GitHub serves release assets from a separate GitHub-operated host; the redirect target is not pinned, and the downloaded bytes are bound by the digest). No game data, name or hash is sent.

## Decision 2: threat model and signatures

Protected: the player's machine (native mods are unsandboxed), save data, and privacy.

| Threat | Handling |
|---|---|
| Network attacker alters the catalog or a download | TLS with `curl`'s certificate store; HTTPS-only redirects; the catalog pins each asset's digest |
| Asset corrupted, truncated, swapped or oversized | exact size and SHA-256 before the file is parsed |
| Catalog points elsewhere (another host, repository, `latest`, a branch) | refused by the fixed URL form |
| Catalog understates what a package is or requires | cross-check with the package manifest; the approval sheet shows the **package's** facts. A schema 3 entry may omit optional capabilities, and the sheet lists only the required ones |
| Catalog text forges launcher messages | control and bidirectional-override characters refused; publisher claims are labelled as such |
| A mod for another revision with the same title | exact image identity only |
| A published version is silently replaced | the identity changes, so it is not "installed" and needs a new approval; the publisher's CI also forbids changing a published entry (not verified by the client) |
| **The publisher's GitHub account or repository is taken over** | **not prevented**: catalog and asset can be replaced consistently. Only the player's per-identity approval of source code stands in the way |
| Replay of an old catalog (hides a supersession or withdrawal) | **not detected**: there is no signed freshness. Nothing is installed or downgraded automatically |

**Decision: hash-pinned immutable metadata over HTTPS from the pinned origin. No detached signatures now.**

Reasons: there is one publisher, and the catalog and the assets come from the same account. A signing key kept in that account's CI falls with the account, so it adds nothing against the one threat hashes do not cover. A key kept offline would cover it, but needs custody, backup, rotation, revocation (which needs an update channel of its own) and a vendored verifier in every release; no such custody exists today, and a signature that suggests more safety than it gives would be worse than saying plainly that there is none.
A signature would also not make code safe: it would only say who published it.

Revisit (a new ADR, before shipping the change) when any of these happens: a second publisher or a configurable catalog; assets or catalog served from a mirror or another host; any automatic or non-interactive download, install or update; or the maintainer sets up an offline signing key with written custody and rotation rules. The expected design then is a detached Ed25519 (minisign-compatible) signature over the catalog bytes, the public keys compiled into the launcher (current and next, for rotation), and refusal of an older signed catalog sequence.

Residual risks, accepted: account or repository takeover; stale catalog replay; whatever `curl`'s certificate store and configuration from the environment (including a proxy) accept; approved native code is not sandboxed or reviewed by Segarecomp; publisher evidence tiers and descriptions are not verified.

## Decision 3: updates and rollback

There is no update operation that changes an installed package. Every version is its own package identity. The launcher computes one state per catalog entry and library game, from recorded facts (`catalog_state`):

| State | Condition (first match) | What the player can do |
|---|---|---|
| `installed` | this identity is installed | select or remove it on the Mods tab |
| `superseded` | not installed, and the entry names `superseded_by` | still downloadable; the replacement is named |
| `older_than_installed` | not installed, a newer version of the same id is installed | install it beside the newer one (a rollback) |
| `update_available` | not installed, an older version of the same id is installed, none newer | install it beside the older one |
| `not_installed` | otherwise | install it |

Transitions, each only by an explicit player action:

```
absent --download, verify, preview, APPROVE this identity--> installed (not selected)
installed --Use this mod--> selected --Prepare selected mod--> prepared
selected(new) --Use this mod on the old one, or "No mod"--> rollback        (nothing is deleted or converted)
installed --Remove (confirmed)--> absent                                    (package copy and record; its build only if you also tick that; never saves)
```

* **Executable code never changes silently.** A new version is never installed, approved or selected automatically. Approval is bound to one identity and is not inherited from an older version, id, author or publisher; a changed byte in the manifest or a payload is a new identity.
* **Saves are never downgraded.** Saves and states belong to the variant (`saves/genesis/<original>/mods/<identity>` or `.../patches/<identity>`, Vanilla in `vanilla`). Installing, selecting, rolling back or removing a mod never copies, converts, overwrites or deletes any of these folders. So a newer version starts with empty saves, an older one finds exactly the saves it left, and no version ever reads another's. There is no save migration; a future one must be explicit, copy (never move) and be its own decision (amended by [ADR 0414](0414-a-newer-mod-version-can-take-the-saves-along.md): the approval sheet of a newer version offers to copy them).
* Removing and later reinstalling the identical package needs approval again and finds that identity's saves.
* **Withdrawal and supersession are information only.** A withdrawn or superseded entry never disables, removes or replaces an installed package; there is no remote revocation. A harmful release is handled by the publisher withdrawing it and announcing it, and by the player removing it.

## Implementation follow-ups

None are required. The state function and its tests ship with this delivery; install, selection, approval and per-identity saves already behave as above; signing is not chosen, so it needs no task until a revisit trigger occurs.
