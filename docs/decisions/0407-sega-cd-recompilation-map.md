# ADR 0407 · Sega CD recompilation maps

- Status: accepted
- Date: 2026-12-25
- Amends: ADR 0363 (file-first images), 0383 (cartridge maps), 0384 (Saturn map)

## Context

A Sega CD build compiles every file of the disc that could hold code, at every even offset that could be an instruction (ADR 0363). Most of a disc is levels, pictures and
sound that happen to contain such offsets. Genesis and Saturn titles can carry a recompilation map that says where the code is.

## Decision

1. The map is the shared schema-1 `segarecomp-recompilation-map`, platform `sega-cd`. Its identity is the SHA-256 of the data track's user data, so it fits the dump however
   it is stored (CUE/BIN or CHD). A source is a disc file, named by its size and SHA-256, never by name or place.
2. A map only **removes** work from file-first compilation. A file the map does not name compiles as before. A named file keeps the candidates inside its ranges; a named
   file without ranges compiles none. The files are still materialised and verified, so what loads is unchanged.
3. Leaving out code that does run cannot run wrong code: the runtime stops at the first missing entry, as for any uncompiled address.
4. The policy string of the build carries the map's digest, so a program and its caches are bound to the map that made it.
5. `program --image-coverage <file>` writes the file offsets that ran, as `<sha256> <offset>` lines, so a map can be produced from real runs.

## Consequences

- A map narrowed from runs is only as complete as those runs. Ranges are padded around what ran, and a file that no run touched stays unnamed unless it can only be data.
- A map is not evidence about another revision of a disc: the identity refuses it.
