# ADR 0348: The official mod catalog is enabled by default, with an explicit stored opt-out

- Status: Accepted. Supersedes ADR 0332 decision 5 (off by default, requests only on a press) and the SEG-143-T004 `online_catalog` opt-in setting. Everything
  else in ADR 0332 (fixed origin and repository, strict catalog validation, size and digest checks, package validation, the approval sheet, native-code approval,
  updates as separate identities, rollback, cancellation) is unchanged.
- Task: SEG-153-T058 (G06-C). Operator decision: the official marketplace is a primary product feature.

## 1. Question

The catalog was opt-in: `online_catalog` defaulted to false and was written only when true. A player who never visited Settings never saw an official mod. Flipping
that default would be ambiguous: an old profile that stored nothing and one that never decided look the same, and a stored `true` would keep a second meaning.

## 2. Decision

1. **New setting.** `online_catalog_disabled` in `launcher-settings.json`: missing or false = on, true = off. It is written only when true. The legacy
   `online_catalog` key is neither read nor written (any value means on; the next save drops it). Every consumer asks one accessor (`App::catalog_enabled`).
2. **Settings.** Settings > General keeps the switch; turning it off stores the opt-out and cancels running transfers through the existing cancellation contract;
   turning it on removes it. Restore launcher defaults turns the catalog on.
3. **First retrieval.** Without a usable saved copy, opening a game's Mods tab or the catalog page starts ONE ordinary refresh per launcher session (same transport,
   progress, cancel, cache and errors), whatever its outcome. A failure is shown in the tab and on the page; only Refresh / Get catalog retries. No background service,
   no startup request, no loop. As with the automatic cover lookup, automation (GUI scripts, screenshots, autoplay) does not reach the real network by itself; only
   the catalog test seam (`SEGARECOMP_CATALOG_FIXTURE`) may answer it.
4. **Still never automatic:** downloading, installing, approving, selecting, building or updating a package. ADR 0332's "revisit" trigger for automatic or
   non-interactive downloads is therefore not reached: the only automatic request is the catalog document itself, from the fixed origin.
5. **Off means no request**, also with no saved copy.

## 3. Consequences

- `launcher_ui_support_test` covers the migration table (fresh, legacy without key, legacy false/true, explicit opt-out, non-boolean, disable/re-enable round trips,
  legacy key retired on save); `launcher_catalog_gui_test` covers default-on discovery in the Mods tab without visiting Settings, the saved copy offline without a
  repeat request, the stored opt-out across restarts with no request, re-enable, restore defaults, legacy profiles, failure and explicit retry, and the unchanged
  download, digest, approval and cancellation cases.
- Players who opted in keep the catalog; players who never decided now get it. Players who want no catalog request must turn it off once.
