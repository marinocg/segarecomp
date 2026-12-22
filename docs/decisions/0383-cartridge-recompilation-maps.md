# ADR 0383: Cartridge recompilation maps: the code of one exact Genesis game, named by offset and distributed apart from patches

Status: accepted (2026-12-22). Extends ADR 0080 (hybrid admission), ADR 0103 (admission authority) and ADR 0137 (launcher policy).

## Context

Compatibility compiles every plausible instruction start of a cartridge. It is complete, and for a 2 MiB game it means about half a gigabyte of C. Optimized chooses with a learned model. It is far smaller, but the model
knows no game: when it leaves out a routine that is only reached through a table, the program stops there. For a known game the answer exists and can be written down once.

Saturn titles meet the same question in a harder form and answer it with a byte-free recompilation map kept in the patches repository. Genesis games gain from the same idea.

## Decision

1. A map is a schema 1 `segarecomp-recompilation-map` document with `platform: "genesis"`: the digest of the image and the sorted offsets of its code roots. No game bytes, no patch, no title-specific rule in the product.
2. `segarecomp build --recompilation-map <file>` turns the roots into an ordinary ADR 0080 plan: roots checked against the broad universe of this very emission, structural closure, then the unchanged validator. The closure is computed
   per emission, so one map serves every alias-preparation round. The open ends of the code the build emits in any case (its walk from reset and the vectors) are roots too, whatever the map says: else that code would run into a stop
   that Compatibility does not have.
3. No fallback inside a build: a map that does not fit fails typed. A person or the launcher decides what to do instead.
4. A map is independent of patches. `mod set build` takes the same option; the hook sites and anchors of a set are added as roots by the build that needs them. A map applies only to the image it names.
5. The launcher uses a map as part of Optimized, on by default when one exists, and has one switch per game. It looks at what is installed, then beside the game file, then in the official catalog. No map means Optimized as before.
   A Genesis program that stops at an unadmitted jump says so in its run log and exits with 0, so the launcher now reads the log: it starts the game once more in Compatibility,
   for every Optimized Genesis build and not only for maps.
6. The reader's helpers, the launcher's store and lookup, and the repository checker are written for any console, with markers for the Saturn branch
   ([cartridge-recompilation-map.md](../product/cartridge-recompilation-map.md#when-the-saturn-maps-are-rebased-onto-this)).

## Alternatives

- **Ship the map inside the patch.** Refused: players without the patch would get nothing, and every patch of a game would carry its own copy.
- **Ship an ADR 0080 plan file.** It names the full address set, the universe digest and one alias set. It would be ten times larger and stale after any change of the emitter.
- **Fall back to Compatibility inside the build.** It hides a bad map behind a build that is six times larger.

## Consequences

- Leaving code out is possible, and only play shows it. A map states how it was checked; the program stops typed rather than misbehaving.
- Master System and Sega CD have no maps. A console is one row in the launcher and one in the repository checker, plus its own admission.

## Evidence

Pending: the clean measurements and the picture comparison over all stage starts are still running.
