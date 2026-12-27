# ADR 0413 · The launcher looks for newer recompilation maps as it looks for new mods

- Status: accepted
- Date: 2026-12-27
- Amends: ADR 0383 and 0407 (when the launcher looks for a map), 0404 (what the daily look reads)

## Context

A map can be corrected after it was published: one that left code out makes a game stop at the place where that code is needed. The launcher looked for a map only while a game had none, so a
corrected map never reached a player who already had the old one, unless they found *Check for another map*. Saturn was the exception, since it looks again before every build. New mods, by contrast, are looked for once a day.

## Decision

1. **A build takes the newest official map.** Every Install, Update and Reinstall of a game that uses a map asks the official list first (one small request), also when a map is installed. No answer means the installed map.
2. **The official map lists are read with the mod list**: after the daily refresh and after *Refresh*. One request per console, and only for a console with an installed game that would use a map.
3. **Reading a list installs nothing.** Another map is another build, which takes minutes, so the player decides when. The game stays playable as it is; it says *Update available*, its button says *Update*, and a
   message names it once.
4. **A map the player supplied as a file is left alone**, by the build and by the look. *Check for another map* still replaces it when asked.
5. **A map this release refused is not offered again**, until the list names another one.
6. **Off is off.** With the online catalog switched off nothing is asked. A game in Compatibility, or with its map switched off, is never told about one.

A Sega CD map names the disc's data track. The launcher measures it once per game, in the background, and remembers it.

## Alternatives

- **Replace the installed map at once.** The build in place would no longer match, and a modded game has no older version to fall back to: it could not be played until it was built again.
- **Carry the maps in the mod catalog.** Its format is read by older releases, and maps have their own index already.

## Consequences

- A launcher left alone makes at most one more request a day for each console with maps. Nothing about the player or the games is sent.
- The list as last read is kept in `<library>/maps/<platform>/official.json`. Losing it costs one repeated message.
- One map serves a game and all its mods, so after an update the game's other versions ask for an update too.

## Evidence

`launcher_maps_test` (the list, what is offered, refusals, a player's own file, an unreadable list) and `launcher_maps_gui_test` (Refresh, the daily look, Update, any build, no list). They run against doubles of the server.
