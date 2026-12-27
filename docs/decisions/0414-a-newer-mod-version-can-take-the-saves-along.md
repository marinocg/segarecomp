# ADR 0414 · A newer version of a mod can take the player's saves along

- Status: accepted
- Date: 2026-12-27
- Amends: ADR 0332 Decision 3 (no save migration, "a future one must be explicit, copy (never move) and be its own decision"), 0299 and 0393 (a save state loads only into the exact mod that made it)

## Context

Every version of a mod is a package of its own, with its own saves. That makes rolling back safe, but a player who took an update started again with empty saves and default options, unless they copied files by hand.
Save states could not be copied at all: a state names the exact package it was made with.

## Decision

1. **The launcher offers to copy.** When a package with the same id as an installed one, and a version that is not older, is about to be added, its sheet has a checkbox: *Copy your saves, 3 save states and options from
   version 1.2.0*. It is ticked. The source is the version that is on, otherwise the newest installed one that has anything. With nothing saved there is no checkbox.
2. **What is copied:** the game save, the quick state and the five slots, and the viewer options changed for that version. *Resume* is not: it is the end of a session of the older version.
3. **Copy, never move, never replace.** The older version is only read and keeps everything. A file the newer version already has stays. On Sega CD the memories go through the import of ADR 0366 and 0372, which replaces
   only an empty memory. A file that cannot be copied is reported and the rest is still copied.
4. **A copied state stays the file it was.** Beside the states the launcher writes `carried-from`: the identities of the older versions, newest first, at most 16. The program reads it at start. A state made by a listed
   version is checked in full and then accepted in memory as one of this version.
5. **What such a state must still match:** the original game, the console region, the machine's own fingerprint and the mod's `state_schema`. If the mod's hooks or declared access changed (the compatibility digest), it
   loads only when no hooked function was running. A mod whose own data cannot be read by the new version refuses it, as it always could. Everything else is refused with *from an older version of this mod and does not
   fit this one*, and the game that is running is untouched.
6. **A state from any other mod, or from an older version that is not listed, is refused as before.**

| Console | Game save | Save states |
|---|---|---|
| Genesis | yes | yes |
| Master System | the runtime keeps none | yes |
| Sega CD | internal memory and cartridge | with a mod that has code, when the program images are the same |
| Saturn | yes | no: a state belongs to one build of one program |

## Alternatives

- **Share one folder between versions.** An older version would then open what a newer one wrote, and rolling back would no longer be safe.
- **Rewrite the states while copying.** The launcher would need every console's state format, and could not know what the new program accepts.
- **Accept a state of any version with the same id.** The program does not know which package a player trusted before; the list is the player's own choice, written by the launcher.
- **Copy without asking.** A player may want to start fresh, for example when a mod changes the balance of a game.

## Consequences

- A mod author who changes the layout of the mod's own data must raise `state_schema`, as before. States of the older version then stay with it.
- A state holds the game's memory as the older version left it. If the new version moved code or data of the game itself, a carried state can misbehave even though it loads. The older version still opens it.
- The newer version must be built by a release with this change. States the older version already has are fine: their format did not change.
- The list is not authenticated, like the states themselves.

## Evidence

`genesis_mod_state_test`, `sms_mod_scheduler_test` and `sega_cd_mod_scheduler_test` (accepted, refused, untouched machine), `sv_state_service_test` (the list, slots and loading), `launcher_save_carry_test` (the
copy on every console) and `launcher_mod_update_gui_test` (the sheet, ticked and cleared, and an update while the game is being installed).
