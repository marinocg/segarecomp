# ADR 0360: Master System mods in the launcher, and the package geometry in the Master System player

- Status: Accepted (SEG-147-T016). Extends the launcher's one mod workflow (ADR 0266, 0332, 0352, 0359) to Master System schema 3 packages (ADR 0325, 0356, 0357). No new package, identity, catalog or library format.

## Context

The CLI already builds a Master System package: `segarecomp build --native-package` / `--luau-package` / `--data-package` routes a Master System manifest to the scheduled-mod preparation of ADR 0325, and a modded
variant already keeps its own states (`<library>/saves/master-system/<sha256>/<mapper>/mods/<identity>`, SEG-147-T001). The launcher refused every Master System mod at installation, the catalog marked Master System
entries as unsupported, and the Master System player ignored a package's `[geometry]` declaration, so a package that supports 4:3 to 16:9 was still shown at 21:9 or 32:9.

## Decision

1. **One verification rule.** A Master System package goes through the same `verify_mod` as a Genesis one: the manifest, the source identity, the payload hashes, the supported runtime parts (the Master System
   scheduled-mod services, `sms_scheduled_support`), and the effective image the build would produce (the Master System guest admission, `admit_z80_guest`). Nothing is stored before every check passes.
2. **The mapper is part of the target.** A package revision that names a mapper is installed only on a game whose page declares that same mapper. A game with no declared mapper is told to choose one first; a
   game declared with another mapper is refused. The build is passed the game's own mapper, as for Vanilla.
3. **Same storage, same records.** A Master System mod is a schema 3 variant like a Genesis one: its own program record, its own build folder, its own states (the SEG-147-T001 folder). Removing it leaves
   Vanilla's program and data byte-identical. A Master System record that is not schema 3 is dropped when the library is read; schema 1 and 2 patches stay Genesis-only.
4. **The catalog matches Master System entries** by image digest like Genesis ones; Game Gear stays unsupported.
5. **The package geometry is compiled into the played program.** For a Master System package with a `[geometry]` declaration the build compiles the declaration text (`geometry_declaration_text`) into the
   Master System player, exactly as the Genesis player does (ADR 0302). The shared host enforces it: outside the declared range only the native picture is presented, with nothing the provider supplied
   (no authored margins, no layer), and the status names the range. The environment override `SEGARECOMP_PATCH_GEOMETRY` exists only for a program built without a declaration and cannot loosen a
   compiled one. `segarecomp build`'s mod status lists `geometry_declaration`.

## Consequences

- A Master System package without `[geometry]` keeps today's behaviour: every widescreen ratio is offered and coverage is per frame (ADR 0356).
- A mod that targets one mapper is not offered on the same cartridge declared with another mapper; the user changes the game's mapper, not the mod.
- Not delivered: Master System mods in the Add game review, Master System mod sets in the launcher, Game Gear mods.

## Evidence

Synthetic only, Linux, dummy video and audio drivers:

- `launcher_mods_gui_test` (real window, real `segarecomp` builds): a Master System native package with `[geometry]` is refused for a game without the package's mapper and when it is a Genesis package on a Master System
  game; installed with approval; built with `--native-package`, the identity and the game's mapper; played with its own state folder and the selected mod's presentation defaults; removed with Vanilla byte-identical.
- `sms_viewer_authored_sdl_test` (real SDL3 Master System player and shared host): with a declared maximum of 16:9 the authored surface and its layer are shown at 16:9, only the native picture at 21:9 with
  the fallback reported, and the authored surface again at 16:9.
- `library_catalog_test`, `launcher_catalog_test` (Master System records and catalog matching; Game Gear unsupported).

Not exercised: Windows and macOS (the window suite skips itself), a commercial Master System package from the launcher.
