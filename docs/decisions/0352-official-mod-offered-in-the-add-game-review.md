# ADR 0352: The official mod is offered in the Add game review

- Status: Accepted. Amends ADR 0348 decision 3 (when the catalog list is retrieved automatically) and decision 4 (what may follow a player's choice). Everything else in
  ADR 0332, ADR 0348 and ADR 0351 (fixed origin, strict validation, size and digest checks, package validation, the approval sheet, native-code approval, cancellation,
  off means no request) is unchanged.
- Operator decision: mods are the platform's main attraction; a player should be offered a game's official mod from the moment the game is added, not only after
  finding the game's Mods tab.

## 1. Question

The catalog list was retrieved automatically only when a game's Mods tab or the catalog page was opened without a saved copy. A player adding a game prepared the
original first, and with a saved copy never learned of a newer catalog entry until pressing Refresh. Preparing with a mod then took four more steps (Mods tab,
Install, approve, Use this mod, Prepare selected mod).

## 2. Decision

1. **Retrieval.** When an Add game review lists a file that can take a mod (a valid Genesis cartridge) and the catalog is on, the launcher starts ONE ordinary refresh
   per launcher session (same transport, progress, cancel, cache and error reporting), also when a saved copy exists. It counts as the session's automatic first
   retrieval. Automation does not reach the real network by itself (as in ADR 0348). Off means no request.
2. **Offer.** Each such review item shows the newest version of the first catalog entry that is `compatible` with its exact image (never by title) and not superseded,
   with a tick **Set it up with the official mod**, on by default, and whether it carries executable code. `compatibility_unconfirmed` entries are left to the
   Mods tab, where the player decides knowingly. While the list is being fetched the item says so; a game added meanwhile has its offer decided when the list arrives.
3. **What follows the player's choice.** Confirming the review with the tick on is the player's request to download that package: after the game is added it is
   downloaded (one at a time) and goes to the **ordinary approval sheet**. Nothing is installed or approved without that sheet. Approved and installed, the mod is
   selected and, for **Add & prepare**, the modded version is prepared instead of the original. Declined, refused, failed, the catalog turned off, or a data move:
   the original game is prepared as asked and the mod stays offered in its Mods tab. Unticked: exactly the previous behaviour.

## 3. Consequences

- `launcher_catalog_gui_test` (section 2d) covers the review offer before the game is added, the single list retrieval, approve (the one preparation is the
  approved native package), untick (no download, the original is prepared) and decline (nothing installed, the original is prepared).
- A player with a saved copy makes one catalog-list request per session in which they add a Genesis game.
