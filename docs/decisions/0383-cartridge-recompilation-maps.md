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
4. A map is independent of patches. `mod set build` takes the same option; the hook sites and anchors of a set are added as roots by the build that needs them. When the set changes the cartridge, the build compares
   the original with the composed image: roots the mod left alone stay required, everything that touches a changed byte is compiled as in Compatibility, and so is what a changed pointer names.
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

Dynamite Headdy (2 MiB), one uninterrupted session on an otherwise idle 4-core machine, Clang 18, four compiler jobs, no compiler cache, everything built from nothing:

| Build | Generated C | Program | Wall time | Processor time |
|---|---|---|---|---|
| Compatibility | 528.7 MB | 102.0 MB | 814 s | 2,926 s |
| Optimized, the launcher's learned model (`gen2`) | 227.5 MB | 43.7 MB | 352 s | 1,176 s |
| **Map** | **90.6 MB** | **17.2 MB** | **115, 135, 140 s** | 359, 422, 441 s |
| Compatibility with the widescreen patch | 528.7 MB | 103.0 MB | 848 s | 3,010 s |
| **Map with the widescreen patch** | **90.6 MB** | **18.1 MB** | **144 s** | 448 s |

The three map builds were made at the start, in the middle and at the end of the session, and their spread is the machine's own. Against Compatibility the map gives 5.8 times less C, a 5.9 times smaller program and, at the median, a 6.0 times shorter build.

The learned model's build is not a working alternative for this game: from power-on it draws the same pictures as Compatibility up to frame 1,743 and then stops with `unresolved_indirect_target`, during the opening.

The map build draws what the Compatibility build draws. All 30 stage starts, two input patterns each, 1,500 frames a run, with the patch: 60 of 60 runs identical in every picture (without its top 34 lines, where a start-up notice of the viewer fades by the clock), every recorded state line and the final report. From power-on, 4,500 frames, with and without the patch: identical as well. No run stopped.

- The map names 7,194 roots; 80,869 instruction starts are admitted from them, of 987,470 in the Compatibility universe. It covers all 31,919 entry addresses recorded in 93 runs.
- That comparison found a defect: the handlers of the interrupt vectors were missing from the map, and the open ends of the build's own walk were not admitted, so three stages stopped typed. Both are corrected (decision 2).
- A merge with the open Saturn branch has no conflicts, compiles, and passes both map tests.

Two more games, on the same machine and with the same settings (wall time; the map's is the median of three builds):

| Game | Build | Generated C | Program | Wall time |
|---|---|---|---|---|
| Aladdin (USA, 2 MiB) | Compatibility | 423.6 MB | 81.9 MB | 605 s |
| | learned model (`gen2`) | 213.1 MB | 39.7 MB | 324 s |
| | **Map** (745 starts) | **55.6 MB** | **9.6 MB** | **61 s** |
| | Map with the widescreen patch | 56.4 MB | 10.8 MB | 86 s |
| The Lion King (3 MiB) | Compatibility | 536.5 MB | 106.0 MB | 821 s |
| | learned model (`gen2`) | 290.8 MB | 55.2 MB | 440 s |
| | **Map** (873 starts) | **91.7 MB** | **16.0 MB** | **218 s** |
| | Map with the widescreen patch | 92.3 MB | 17.1 MB | 184 s |

- 144 of 144 runs of 3,000 to 9,000 frames were identical to Compatibility in every picture (same exclusion) and in the final report, and none stopped: 29 for Aladdin and 43 for The Lion King, each with and without the patch. They enter every level, its end, the cutscenes, the bonus games and the ending with a private tool.
- Static analysis alone missed 24 of 9,912 addresses recorded in Aladdin and 105 of 34,325 in The Lion King; recorded play supplied them. So a map for a game with code addresses inside its object data needs recorded play as well.
- For these two games the learned model's build also ran correctly in the runs tried.

Not tested: a play-through from start to end, and the official catalog over the network (it has no map before the patches repository publishes one).
