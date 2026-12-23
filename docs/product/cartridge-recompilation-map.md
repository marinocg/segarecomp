# Cartridge recompilation map (Genesis, schema 1)

A cartridge does not say which of its bytes are code. Compatibility therefore compiles every place that *could* be an instruction, graphics and music included; that is always complete and always large.
A **recompilation map** names where the code of one exact cartridge starts, so the build compiles that code instead. Decision record: [ADR 0383](../decisions/0383-cartridge-recompilation-maps.md).

A map holds offsets and SHA-256 digests and **no bytes of the game**. It is data without authority: the build checks the identity of the image, requires every root to be an instruction start it knows itself,
follows all fixed control flow on its own and passes the result through the same fail-closed validator as every selective build. A map can only leave code out; it can never add or change any.
When a game reaches code its map left out, the program stops with the typed `unresolved_indirect_target`. Nothing is interpreted, guessed or compiled at run time.

## Separate from patches

A map belongs to a cartridge image, a patch to a game. Neither names, contains or requires the other:

| | no patch | a patch |
|---|---|---|
| **no map** | `build --rom R` | `mod set build P --rom R` |
| **a map** | `build --rom R --recompilation-map M` | `mod set build P --rom R --recompilation-map M` |

The function hooks of a patch are added to the roots of its own build, so a map needs no knowledge of patches. 

A mod may change the cartridge itself (ROM edits, guest code). `--rom` is always the player's original, and the map names that image; the build composes the changed one and compares the two:

- a root whose instruction the mod left alone is used, and required, as ever;
- every instruction start that touches a changed or added byte is compiled, as Compatibility compiles it, and so is every address that a changed 32-bit value names (a redirected pointer);
- code of the original that only a changed table of 16-bit offsets reaches is not found this way; such a mod needs a map of its own image, which is accepted too, or Compatibility.

An image that was patched before the build (a file made by another tool, or a schema 2 patch the launcher applies) is simply another cartridge: the map of the original is refused for it.

## Use

```text
segarecomp build --rom game.md --recompilation-map game.map.json --output out --runtime-dir <runtime> --cc cc
```

`--recompilation-map` implies `--aot-policy optimized`. It is a usage error together with an explicit `compatibility`, with `--admission-plan` and with `--platform master-system`. Failures are typed, and there is no
silent fallback to another mode:

| Code | Meaning |
|---|---|
| `MAP_INVALID` | not a valid schema 1 map |
| `MAP_OTHER_CARTRIDGE` | the map is neither for the image given with `--rom` nor for the one the mods make of it |
| `MAP_NOT_APPLICABLE` | a root is no instruction start of this image, or the validator refused the result |

`status.json` says what was done: `aot_policy.effective` is `recompilation_map`, with `map_sha256`, `k_sha256`, the number of roots and hook roots, and how much of the image was admitted. `changed_roots` counts the instruction starts added because a mod changed the cartridge. `open_ends` counts the addresses where the code the build emits without a map (its walk from reset and the interrupt vectors) leaves off; they are always kept. The map's digest is part of the build
identity, so another map is another build.

In the launcher this is part of **Optimized**: see [launcher-library.md](launcher-library.md#recompilation-maps-genesis-adr-0383).

## Document

```json
{"format": "segarecomp-recompilation-map", "schema": 1, "platform": "genesis",
 "identity": {"cartridge": "<sha256 of the image>"},
 "provenance": {"tool": "genesis-cook-map", "tool_version": "1", "human_reviewed": false, "evidence": "decompiler-proposed"},
 "sources": [{"id": "rom", "kind": "cartridge", "size": "0x200000", "sha256": "<the same digest>"}],
 "code": [{"source": "rom", "roots": ["0x200", "0x4a2"]}]}
```

- Every member is shown above; an unknown or missing one refuses the document. Published files are compact JSON with one trailing newline.
- Numbers are canonical lowercase hexadecimal strings. `roots` are even, ascending and unique offsets into the image: at least one, at most 131,072. A document is at most 16 MiB.
- A root is an address that no fixed control flow reaches by itself: the target of an exception vector or of a jump through a table, a register or RAM. Only reset is implied: name every other vector. Naming more is harmless and only
  makes the program larger.
- `evidence` is one of `static-proven`, `runtime-observed`, `decompiler-proposed`, `mixed`. It describes how the roots were found and is never an authority.
- The image is the normalized cartridge (the digest `segarecomp inspect` and the launcher show), not a container around it.

## Making a map

Any tool may write one. `segarecomp emit-general-startup-bridge-c ... --immutable-rom-aot --immutable-aot-address-report <file>` lists every instruction start the build knows, which is what the roots are checked against. Take the
targets of all computed jumps, and prove the result: run every part of the game and compare it with the Compatibility program. Published maps live in
[segarecomp-patches](https://github.com/marinocg/segarecomp-patches/tree/main/maps), beside the patches and independent of them.

## When the Saturn maps are rebased onto this

This change is meant to land before the Saturn recompilation map (product #337, patches #45). Both use one document envelope, one catalog layout (`maps/<platform>/index.json` and `maps/<platform>/<map sha256>.json`) and one launcher
behaviour. Every place with a shared part carries the marker `RECOMP-MAP-SHARED(#337)` (`#45` in the patches repository): `git grep RECOMP-MAP-SHARED`.

| Shared here | On rebase, the Saturn branch |
|---|---|
| `libs/media/src/recomp_map_reader.hpp`: field readers, limits, provenance | drops its private copies in `recomp_map.cpp` |
| `launcher::maps`: store, lookup order, catalog client use | adds a `saturn` row to `platforms()` and drops `launcher::saturn::Store` and `ensure_map` |
| `App::start_map_lookup`, `draw_map_choice`: the job, its cancel, the wording | drops the map job of `app_saturn.cpp` |
| patches `scripts/recomp_maps.py`: checks and index of every console | drops `scripts/build_maps.py` and its hook |

What stays Saturn's own: the platform part of the schema (`stages`, `derived`, `sound`, `dsp`, `machine`), the firmware in the identity, and everything that consumes them. ADR numbers 0376 to 0380 are used by both branches; the
one that lands second renumbers. When it has landed, remove the markers and this section.
