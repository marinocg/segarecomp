# Sega CD

**Status:** synthetic discs and the authentic-BIOS profile are implemented; a generated-native Sega CD program can be played interactively in the
shared SDL3 viewer and from the launcher as an imported, verified prebuilt program. Contract:
[docs/architecture/sega-cd-machine-contract.md](../../docs/architecture/sega-cd-machine-contract.md). Decisions: ADR 0126-0133 (two processors,
overlays, scheduling, disc resources, BIOS profiles), 0142-0149 (BIOS-image profile, hand-off, input), 0176/0177 (Word RAM executable authority,
timing conventions and the Sonic CD checkpoint), 0179/0180 (epoch recipe, batched templates) and **0204 (the interactive viewer, live input
recording and the launcher's Sega CD game)**.

**Purpose:** Genesis plus a second MC68000 (the sub CPU), the Gate Array, Word RAM and the CD drive/CDC data path.

## What is supported

| | |
| --- | --- |
| **Synthetic profile** | Project-authored post-BIOS fixture discs only; no BIOS and no commercial software. Where the reference emulators disagree the runtime follows Genesis Plus GX (consulted, never copied; contract tag G). |
| **Authentic BIOS execution** | Your own BIOS image (verified by SHA-256) runs generated-native on the main CPU; the sub CPU, Gate Array, CDD/CDC, Word RAM and VDP follow the contract. Programs are compiled ahead of time; there is no interpreter, JIT or runtime opcode decoder. |
| **Sonic CD (USA)** | **Completed by the maintainer, including the special stages (maintainer-reported; no recording or independent replay exists).** Separately, checkpoint evidence against an independent reference from the BIOS through the title, the first START, the second START, the first level and a timed RIGHT input (ADR 0176, 0177), plus the special-stage attract demo and the intro. The reference checkpoints are not a full-game validation. |
| **Earthworm Jim Special Edition** | **Completed by the maintainer (maintainer-reported; the build mode, exact image identity, region/revision, save workflow and whether the session was recorded were not captured).** Automated evidence is a deterministic scripted START-then-RIGHT route of 20,000 frames without a stop (SEG-114/115; no reference emulator, so no reference comparison). Its main-side Z80 sound driver executes generated-native (ADR 0258, 0259). |
| **Persistent saves** | The internal 8 KiB backup RAM is stored per game by the launcher as protected user data (ADR 0252); cleanup, rebuilds and removal never delete it. No RAM cartridge. |
| **Save states and rewind** | Five numbered slots plus a quick slot (F5 / F8) and a visual rewind (F7), bound to the disc, the BIOS and the program's executable-image set (ADR 0279); a restore changes only the in-memory backup RAM. About 1.1 MiB per moment, so about 43 s of the default 96 MiB history. Frame step is F9 (F6 holds). |
| **Interactive viewer** | `sega_cd_bios_build.py --viewer` links the same generated program with the shared viewer: every frame is presented at its vertical-blank onset, paced by the machine's own frame length (59.92 Hz), keyboard or gamepad on port 1 (the Genesis viewer's mapping and settings), Esc/Back pause menu, F6 hold and F9 single-step (F7 is rewind, F5 / F8 quick save / load). |
| **Widescreen (Level 2)** | The viewer's Widescreen Mode *Extended Backgrounds* (shared `video.widescreen` setting, SEG-119, ADR 0262) shows real Plane A/B scenery left and right of the unchanged native picture in a 16:9 window. It is presentation only: the Sega CD frame path produces it with the Genesis producer right after the native frame is composed, from the VRAM and per-line state of that same frame, and stamps it with the frame number; the machine, scheduler, audio, input, Word RAM, DMA and the native frame digest are untouched (Original does no extension work at all). Background tiles that reach VRAM by stamp rendering into Word RAM and DMA are ordinary VRAM contents to it. **Always reported as Partial** (never Available): the Sega CD presentation path keeps no VRAM write journal, so the scenery is sampled from the frame's final VRAM and a mid-frame tile change is not replayed (per-line palette, scroll and registers are); a window plane over a picture edge or differing per-column vertical scroll are further typed caveats. *Enhanced Widescreen (Level 3, SEG-121, ADR 0264)* uses the same Genesis producer to also draw the sprites the frame's sprite table places over the extra columns (same hardware limits as the native line), stays Partial (same missing journal), and shows as Level 2 when the sprite layer cannot be produced. A frame that cannot be extended (no/invalid target, undersized surface, producer failure, stale or inconsistent result) is the Original picture for that frame and the next valid frame recovers. A program built before this support keeps playing in Original mode (it reports Level 2 Unavailable) and needs rebuilding to gain it. |
| **Input recording** | The player's port-1 input is recorded as an `segarecomp-input-script 1` file whose headless replay reproduces the run exactly (report, input counters and captured frames). |
| **Mods (experimental)** | Verified disc edits, main-CPU code patches and scheduled Luau or C11 runtime mods with their own save-state data ([guide](../../docs/product/sega-cd-mods.md), ADR 0328, 0329). Synthetic evidence only; no launcher support, hooks, overlay or mod sets. |
| **Launcher** | Sega CD is a platform of the library: your BIOS and CUE are referenced (never copied); **Build** compiles a viewer program from them on this computer (SEG-078-T003, ADR 0205), or an imported viewer program is verified against them; Play, recording and replay are in the game's details page. |
| **Disc-extent discovery** | The build pass records every disc block the CDC delivered. At a stop in RAM code, `segarecomp sega-cd resolve-source` finds the track-1 span the live RAM window is a byte-exact copy of among the *delivered* blocks, and admits it as an ordered `extent:` admission (the same executable-image authority as `--disc-image`, without a human-supplied extent). Ambiguous, undelivered, generated or modified code is refused with a typed class (`ambiguous_source`, `no_source`, ...) and never guessed. No reference emulator, trace or title table is consulted. |
| **Native firmware (experimental, SEG-154)** | A native Sega CD firmware written as host C in the runtime ([platforms/sega-cd/firmware](firmware/README.md), ADR 0366: no firmware code is recompiled, interpreted or emulated) boots project-authored discs on both processors with **no BIOS file**: `segarecomp sega-cd build --cue <disc.cue> --firmware native ...`. Its CD-BIOS, CDBOOT, backup RAM and boot-ROM library services are not implemented yet (a call is the typed stop `firmware_fault`), so commercial games do not run with it yet; the authentic-BIOS path is unchanged and remains the default. |
| **Not supported / not established** | **Audio validation:** the main-side Z80 sound driver executes generated-native and the shared YM2612 and PSG feed the mix as the Genesis devices do (SEG-115, ADR 0259), but that output is neither reference-checked nor verified by listening and its level against CD-DA/PCM is not established; CD-DA music from 2,352-byte audio tracks (SEG-104) and RF5C164 PCM sound effects (SEG-107) are mixed on one 44.1 kHz guest-time timeline and play in the viewer. **Complete CUE-to-play compilation**: `segarecomp sega-cd build` and the launcher's Build button discover the disc extents a title loads without a reference (ADR 0205), but a title whose code is generated, transformed or reached only through computed destinations the build never observed is not fully covered; code a program's build did not admit stops with a typed stop (`entry_not_compiled`, ...). **Automatic discovery and file-first compilation are limited** to what the build observed and to ISO9660 files of at most 512 KiB each. 6-button pads and player 2 input in the Sega CD viewer. |

## Producing and importing a verified program (developer procedure)

A Sega CD program is generated from **your** BIOS and disc and is itself derived from commercial content: keep it, its work directory and the
inputs in ignored local storage; never commit, publish or bundle them.

1. Build the tools: `cmake --preset dev` (add `-DSEGARECOMP_ENABLE_SDL3_VIEWER=ON` and an SDL3 installation for the viewer) and build `segarecomp`.
2. Run the multi-pass build driver on your files, with the executable regions and admissions your title needs (the procedure of
   [the epoch recipe](../../docs/architecture/sega-cd-epoch-recipe.md) and ADR 0176/0180; the regions are title-specific and are not published):

       python3 tools/sega_cd_bios_build.py --segarecomp <segarecomp> --cc <compiler> --cue "<disc.cue>" --bios <bios.bin> --work <ignored dir> \
           [--disc-image ...] [--epoch-recipe ...] --viewer

   The summary JSON names `program` (headless) and `viewer.program` (`program-viewer`, the playable variant); the program identity is the same.
   `--viewer` needs SDL3 (`SDL3_PREFIX`); without it the build fails with `sdl3_unavailable`.
3. Check it: `<program-viewer> --describe` prints what the program claims (runtime contract, BIOS and disc files by size and SHA-256).
4. In the launcher: **Import ROMs > Add Sega CD game...**, choose your BIOS, the disc's CUE (its track files must be beside it) and, optionally, the
   `program-viewer`; or from a terminal: `Segarecomp --sega-cd --bios <bios> --cue <cue> --program <program-viewer>`. The program is accepted only if its
   statement matches the BIOS and every disc file (SHA-256) and it is a viewer build of the current runtime contract; otherwise the launcher says which
   check failed (`program_bios_mismatch`, `disc_file_missing`, `program_headless_only`, `program_abi_unsupported`, ...).

### Self-service build (no developer procedure)

    segarecomp sega-cd build --cue "<disc.cue>" --bios <bios.bin> --output <ignored dir> --runtime-dir <repository root> --cc <compiler> \
        [--viewer 1 --sdl3-include <dir> --sdl3-lib <dir>] [--cache-dir <dir>] [--backup-ram <formatted empty image>] [--budget <instructions>]

This is the same fixed point as `tools/sega_cd_bios_build.py --discover-extents`, in the product CLI: emit, compile (parallel, content-addressed object cache),
run a build pass from reset, admit the epoch image, jump-slot templates and discovered disc extents the pass proves, and confirm with a second identical
pass. It prints `@stage` / `@round` / `@result` progress lines and writes `status.json` (`extents`, the typed `frontier` refusal if any, rounds, result)
and `build.log`. The launcher's **Build** button runs exactly this command with the bundled compiler. A game that was added without a program is shown
as *No program yet (can be built)*.

**Outcome (SEG-154).** Exit 0 and `status: "ok"` mean that an executable was produced, not that it works. The `@outcome class=...` line (before `@result`) and
`status.json` `outcome` (`schema` `segarecomp.sega_cd.build_outcome.v1`) say which case it is: `executable_qualified` (the confirmed pass ran to its budget, deadline or
idle with no stop), `executable_unresolved_frontier` (it stopped, or a RAM frontier stayed unexplained; a reproduced stop is not success),
`executable_qualification_unavailable` (`reason` `mod_program_not_run`, `no_completed_run`) or `build_failed`. The member records `stop` (`class`, `owner`:
`device_model`, `firmware`, `executable_discovery`, `cpu_model`, `disc`, `machine_fault`, `runtime`; `cpu`, `pc`), `unresolved_device_requirements`,
`unresolved_discovery_requirements`, `confirmation` (two identical runs, result, instructions, ticks, report digest) and `configuration` (budget, inputs by digest,
options); the firmware identity is the top-level `firmware`. There is no switch to skip the qualification. Without `--backup-ram` the passes get a new formatted,
empty 8 KiB image (`<output>/build-backup-ram.bin`), as the launcher gives them: every console has it. `--backup-ram none` runs them without (the typed stop
`backup_ram_unsupported` at the first access). The generated program itself is unchanged and still takes `--backup-ram`.

**Static boot images (SEG-113, ADR 0257).** Before the first emission the build asks `segarecomp sega-cd boot-contract` which executable boot images the BIOS places in RAM (the main
boot area and the sub boot program). It answers only for a *verified profile* - an exact BIOS image and the header form its placement was observed with (`verified_authentic`; project fixture BIOS tags are honoured only with the test-only `--boot-fixture-profiles 1` and are labelled `test_assumed_fixture`) - and then the images are in the first generated program (`static-boot:` admissions, recomputed by the emitter, still byte-guarded at every instruction), so the two rounds that would
only discover them by running disappear. For any other BIOS or header form nothing is offered and the images are discovered by execution as before (`--static-boot 0` forces that).
`status.json` reports `static_boot` (state, `authority`, profile, per-image class `conditional`, `contradictions`, `internal_sources`, `later_overlays`, `unresolved_mismatches`).

The build does not invent controller input: it covers the path the console takes from reset with no button pressed. A title that waits for START at its
first menu is therefore built up to that menu; the program stops with a typed stop (`entry_not_compiled`) when play reaches code the build never ran.

### File-first broad AOT (SEG-100, ADR 0221-0226; the launcher and `mod disc-build` default, ADR 0363)

    segarecomp sega-cd build ... --file-first structural      (or `all`; also `emit ... --partition-window 8192 --file-first ...`)
    segarecomp sega-cd file-survey --cue "<disc.cue>" [--structural]   (counts only: what a disc offers a file-first build)

Besides everything above, the build compiles the disc's ISO9660 files (at most 512 KiB each) into base-less, processor-neutral native bodies **before any run**.
When the original game later loads a module wherever its own code puts it, the program identifies the delivered file the live bytes are an exact copy of and
serves the precompiled bodies for it; every instruction still verifies its own bytes, and anything it cannot identify is the same typed stop as before. The
static and execution-derived producers keep precedence and remain the fallback; the Compatibility build is the unchanged reference. `status.json` gains
`file_first` (what was compiled and what was not, typed) and the run report gains a `dynamic` section (bindings, refusals by reason, search cost). The
launcher and `mod disc-build` use it by default; `sega-cd build` uses it by default with `--firmware native` and only when asked otherwise (`--file-first auto` is structural where the disc has a
readable ISO9660 volume and records `file_first_unavailable` where it has not).

## Code

`machine/` (build time: boot images from `libs/media` disc ingestion, two-processor program emission over the generic M68K lowering, digest-checked
module lists, `segarecomp sega-cd inspect|emit`); `runtime/` (strict C11: scheduler, buses, Gate Array, Word RAM, timer, CDD/CDC, disc reader, overlay
selection, driver, and `scd_live.c`, the interactive driver loop); `viewer/` (the SDL3 host of the live driver, opt-in). Fixtures:
`tools/sega_cd_fixture_disc.py`, `tools/sega_cd_bios_live_fixture.py`. Tests: `tests/sega_cd_*`, `apps/segarecomp-launcher/launcher_sega_cd_*`.

**Reuse:** `libs/cpu/m68k` and the generic M68K emitter instantiated twice (one `ExecutableImageSet` and one `M68kRuntimeCEmitter` per processor
instance, both `CpuVariant::mc68000`); the Genesis VDP device and frame export; the Genesis viewer's presenter, pacer and controller mapping.

**Milestones:** SEG-100 (file-first broad AOT and dynamic verified module mapping), SEG-062/063 (synthetic disc, dual M68K, modules/overlays), SEG-064..071 (authentic BIOS, checkpoints), SEG-078 (interactive play), SEG-097 (static discovery of modules no run has loaded, source-relative bodies, the experimental frozen-M3 policy; contract section 19).
