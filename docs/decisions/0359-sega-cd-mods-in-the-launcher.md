# ADR 0359: Sega CD mods in the launcher

- Status: Accepted (SEG-148-T016). Extends the launcher's one mod workflow (ADR 0266, 0332, 0352) to Sega CD packages (ADR 0328, 0329, 0330, 0358). No new package, identity or catalog format.

## Context

A Sega CD game in the library is identified by its BIOS and CUE digests, and its build, backup RAM, states and recordings lived in one folder, `<library>/sega-cd/<id16>`. A package names a disc by its canonical identity
(`segarecomp.disc.v1`), which covers every track byte and takes seconds to measure. The product builds modded discs in two ways: `mod disc-build` for a package with disc edits, and `sega-cd build --mod-package` for a runtime-only one.

## Decision

1. **One verification rule.** Installation makes the checks of `mod disc-build` before anything is stored: supported runtime parts, the disc's measured identity, the BIOS requirement (`check_mod_bios`, now shared with the CLI) and
   the edit plan against the real disc. The whole-disc hash runs on a worker. The measured identity is kept in the library record; an older entry is measured in the background, and until then the catalog offers it nothing.
2. **Build route by content.** A package that writes disc bytes is built by `mod disc-build`, without changing that pipeline; it plays from the patched copy, and the evidence build of the original disc is deleted before the build is published.
   A package that writes none is built from the user's own disc with `--mod-package`, `--mod-identity` and the same variant key `disc-build` computes (`disc_variant_key`): the program is already bound to disc, BIOS and package, so a copy would prove nothing.
   A build is published only when the product's own record names the approved package. The launcher reads `status.json` as JSON (no member twice, at most 16 MiB) and takes `status` and the top-level `mod.package_identity` from the parsed document, never from its text layout. *Optimized* is refused for disc edits, because `disc-build` has no such policy; the other build modes are the game's choice and reach both halves. A failed or cancelled rebuild keeps the mod's own previous program, which stays playable.
3. **A folder per variant.** Vanilla keeps its folder. A mod owns `variants/<first 32 hex of the package identity>` below it, with the same names inside. Builds there are ordinary storage; backup RAM, states and recordings are protected player data
   and survive the removal of the mod. A new version of a mod is another package, so it starts with its own saves.
4. **A record per variant.** Each installed mod holds its own program record. Every status, launch and replay takes the selected variant's record; a mod without a program has none, and no path reads Vanilla's instead. Before a launch the stored package is read and verified again and its approval checked.
5. **Library schema 4**, written only while a Sega CD game has a mod. Earlier releases then open the library read-only instead of dropping the records. Removing the last such mod returns to the earlier schema.

6. **Presentation.** A package's `[geometry]` declaration is compiled into the Sega CD SDL3 viewer, as `segarecomp build` does for Genesis packages (ADR 0302): outside the declared range only the native picture is shown, and the environment cannot loosen it.
   The launcher derives the same presentation defaults from the manifest as for a Genesis mod, per variant; the global viewer settings are not rewritten.

## Consequences

- A disc-edit mod costs two builds and a copy of the disc. The object cache is shared, so a later preparation is faster.
- Save data does not move between versions of a mod or between a mod and the original game.
- Not delivered: Sega CD mods in the Add game review, mod sets, catalog packages above 32 MiB, importing a prebuilt modded program.

## Evidence

Synthetic only, Linux, dummy video and audio drivers:

- `launcher_sega_cd_mods_gui_test` (real window, real builds, real SDL3 viewer): refusal for another disc and another BIOS, approval and its refusal, failed and cancelled builds, build and play of a presentation-only, a native disc-edit and a Luau mod, save isolation, refusal of a changed package, changed program and missing approval, update, rollback, removal, and catalog install.
- `launcher_sega_cd_picture_gui_test` (the composed window of the launched viewer, a synthetic disc with one game sprite): package defaults, 16:9 columns, sprite suppression, native picture at 21:9, per-mod profile, Vanilla, removal.
- `launcher_sega_cd_test` (variant records, library schema, removal; the asynchronous build against the product double on every host: folders with spaces and non-ASCII names, failed, cancelled and wrongly reporting replacements), `launcher_catalog_test` (matching by disc identity and BIOS), `storage_test`, `data_location_test`.

Not exercised: Windows and macOS (the window suites skip themselves; the non-window `launcher_sega_cd_test` is left to CI there), paths outside the Windows ANSI code page, a disc edit that the build rejects as ineligible, a catalog update offer for a Sega CD mod.
