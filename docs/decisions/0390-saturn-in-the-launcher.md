# ADR 0390 · Saturn games in the launcher

Accepted. Builds on ADR 0384 (recompilation map), 0388 (CHD) and 0389 (build command).

## Question

How does a player add, prepare and play a Saturn disc without learning what a map, a
derivation or a container is?

## Decision

1. **A Saturn game is an ordinary one-file game.** The file is the disc (`.chd`, `.cue` or
   `.iso`) and its library identity is the digest of the data track. The same disc in two
   formats is one game. Preparing, queueing, cancelling, logs, storage and Play are the
   ones cartridges use; there is no second Sega CD style flow.
2. **The map is found, never asked for.** At every Prepare or Recompile the launcher looks
   for a `*.map.json` beside the disc (the player's own choice), then in the official catalog
   (`maps/saturn/index.json` and `maps/saturn/<sha256>.json` on the patches site). A document
   is matched by the disc digest inside it, checked against the catalog's digest and read by
   the product's own strict parser before it is installed. Nothing is fetched before the
   player prepares a game, and the installed map is used when there is nothing newer or no
   connection. The store, the lookup and the wording are those of every console
   (`launcher::maps`, ADR 0383); a Saturn game has no switch because it cannot do without.
3. **A map needs no approval.** It holds no code: it names offsets and digests, the build
   admits every root again, and a generated body compares its bytes before it acts.
4. **The BIOS is asked for once.** The map names the exact image. A chosen file is hashed,
   accepted only when it is that image, and remembered by path for every later game.
5. **Another map or BIOS is another build.** Both digests are part of the build key.
6. **An older release opens such a library read-only** (library schema 6), rather than
   dropping an entry it does not know.
7. **Saves are the game's own:** `saves/saturn/<disc sha256>/backup.sav`, starting as
   formatted backup RAM.

## Consequences

- The window test covers the three containers, both map sources, a tampered and an absent
  map, a wrong BIOS, another console's disc and a damaged CHD, with a synthetic disc.
- The game page states the experimental limits: possibly slow, may stop.
- Mods and widescreen are not available. A disc has one installed map: the catalog must not list two
  for one disc, for example for two BIOS versions, until the launcher can choose between them.
