# Sega CD mods (experimental)

**Support level: experimental.** Proven with a project-authored synthetic disc and test BIOS only; no console BIOS or commercial game has been used and none is claimed to work. The launcher installs, prepares and plays them ([below](#in-the-launcher)). A mod can also [replace CD-DA tracks and edit PCM or sound-table data](mod-projects.md#sega-cd-sound) ([ADR 0330](../decisions/0330-sega-cd-cdda-track-replacement-and-sound-data.md)). Decisions: [ADR 0328](../decisions/0328-sega-cd-disc-extent-edits-and-main-m68k-patching.md) (disc edits, code patches), [ADR 0329](../decisions/0329-sega-cd-runtime-mods.md) (runtime mods), [ADR 0359](../decisions/0359-sega-cd-mods-in-the-launcher.md) (launcher).

A Sega CD mod can combine verified, layout-preserving **disc edits** and main-CPU code patches ([how to declare them](mod-projects.md#sega-cd-disc-mods)) with **one runtime part**: Luau scripts or a native C11 (ABI 2) provider. Native code is trusted code, not a sandbox.

## What a runtime mod can do

* Callbacks `reset`, `frame_begin`, `input`, `post_input`, `frame_end`, `render`, once per video frame at the vertical-blank boundary, taking no guest time.
* Read and replace the pads (ports 1 and 2, eight buttons).
* Read **main work RAM** and write it (the only writable memory). Read, never write: main Word RAM while the main CPU owns it, sub PRG RAM through the main CPU's open window, and the communication flags and words (`gate.comm`). The space is always named; each needs its own capability and a declared range.
* Save its own state with the game (`state.mod`). A mod that changes the game without it makes the session unable to save.
* Ask the game for its own sounds through declared `main.work_ram` mappings (`sega.audio.*` or C11, experimental: [audio mods](audio-mods.md)).
* In `render`, read the copy of main work RAM taken at the end of the frame (`frame.work_ram`).
* **Native C11 providers, ABI 2 minor 8 ([ADR 0406](../decisions/0406-sega-cd-rumble-sub-memory-writes-and-blending.md)):** write declared sub PRG RAM ranges (`memory.write.sub.prg_ram`; those ranges are then also read directly, whoever holds the sub bus) and rumble the gamepad (`output.rumble`, presentation only).
* **Presentation output, native C11 providers only (ABI 2 minor 7, [ADR 0358](../decisions/0358-sega-cd-authored-widescreen-through-the-genesis-presentation-producer.md)).** The Sega CD picture is the Genesis VDP, so a native provider draws through the same render API as on the Genesis: an overlay HUD and virtual sprites (`overlay.rgba`), authored widescreen scenery (`scenery.words`), the exact-frame view of the completed frame (`frame.vdp`, required-only) and `view_left` / `view_bound`. `suppress_sprites` ([ADR 0360](../decisions/0360-presentation-side-suppression-of-the-game-sprites.md)) leaves named game sprites out of the presented picture, only while the HUD that replaces them is drawn (the same call on the Genesis). With `frame.word_ram` it reads declared main Word RAM ranges (at most 64 KiB in all) in `render` from a copy taken at the end of the frame; bytes the main CPU did not own then read as `SEGA_MOD_E_NOT_OWNER` without a fault, so the provider can decline the frame (graphics-chip / stamp scenes are shown unmodified). Proven only on the synthetic test disc; Luau scripts cannot use any of this yet. In the launcher it follows the same Widescreen settings as a Genesis mod. With `frame.sub_ram` ([ADR 0405](../decisions/0405-sega-cd-sub-memory-for-presentation-providers.md), ABI 2 minor 8) it reads declared sub PRG RAM and Word RAM ranges (at most 384 KiB in all) in `render` from a copy taken at the end of the frame, whichever processor holds them; Word RAM only in 2M mode. A provider can mark rows of one plane as approximate (`scenery_approximate`, ADR 0362): they are presented and not credited as authored for that plane.

A violation (a space the CPU does not own at that moment, an undeclared range, a write in the wrong phase) disables the mod with `E_MOD_FAULT cause=...`; the game continues unmodified. Word RAM changes owner while the disc loads, so read it only when your game's state guarantees the main CPU holds it.

Not available: function hooks, presentation changes from Luau, authored output for graphics-chip (stamp) scenes, reading the disc at run time, raw sound-chip, PCM or CD-DA control at run time, injected sub-CPU code or Z80 patching, several mods at once, Z80 RAM access.

## Workflow

```sh
segarecomp mod init my-mod --platform sega-cd --id my-mod --template luau   # then set disc_identity and [bios]
segarecomp mod check my-mod
segarecomp mod build my-mod --out my-mod.segapatch        # native sources: add --cc and --sdk-dir <platforms>
segarecomp mod pack  my-mod --out my-mod.segapatch
segarecomp mod install my-mod.segapatch --cue disc.cue --library lib
segarecomp mod test my-mod --cue disc.cue --bios bios.bin --cc cc --sdk-dir platforms
segarecomp mod disc-build my-mod --cue disc.cue --bios bios.bin --out build --runtime-dir <repo> --cc cc --budget <instructions>
# without a BIOS: --firmware native in the place of --bios bios.bin, for a mod that declares native_firmware = "supported"
```

A build never overwrites its own inputs: if your disc, BIOS or package is one of the files the build writes in its output folder, or lies in a folder it replaces, it stops with `E_OUTPUT_IS_INPUT` and changes nothing.

A code patch (`disc-extent-edit` with `code_cpu` and `load_address`) may target the main or the sub processor; a sub patch names the address the sub processor runs it at ([ADR 0410](../decisions/0410-sega-cd-sub-processor-code-patches.md)).

`disc-build` builds your original disc once without the mod, patches a temporary **copy** of it, builds that copy with the mod, and keeps only the changed bytes (`build/disc-overlay.bin`), not the copy. `build/modded/program` runs with your original disc plus that overlay (`--disc-dir <original folder> --disc-overlay build/disc-overlay.bin`); it checks your disc and the overlaid disc before it starts and writes to neither. Always give it `--instruction-budget`. Both builds are File-first by default where the disc's files can be listed (`--file-first off` opts out). With File-first, a small in-place main-CPU patch of a **named** file (`iso_file`, `code_cpu = "main"`, the `load_address` the game loads it at) is accepted even when the build never ran that code ([ADR 0361](../decisions/0361-sega-cd-patches-of-code-served-by-file-first-images.md)). Acceptance then means only that the file compiled: it does not show that the patched bytes are code, or that the game ever runs them, so test the patched program. The patched program then runs that file only on the main CPU at that address: a wrong address stops the program with a typed stop. Everything in the output folder is derived from your disc and BIOS: keep it private.

Save states are bound to the exact patched disc, BIOS and mod. After a Luau mod has faulted, that session cannot load or rewind to an earlier state (a C11 mod can). A state of another mod, another disc or an unmodded program is refused and the game is unchanged.

## In the launcher

A Sega CD game's **Mods** tab is the one Genesis games have ([patches and variants](launcher-library.md#patches-and-variants-seg-122-adr-0266)).

* **Add mod file** takes a local `.segapatch`, and one dropped on the window goes the same way; the official catalog offers mods made for the exact disc. The first check reads the whole disc (seconds), in the background. The catalog offers nothing until the disc has been measured once.
* A game added with the experimental [Segarecomp firmware](sega-cd-play.md#playing-without-a-bios-experimental) takes only mods that say they support it ([how to declare it](mod-projects.md#sega-cd-disc-mods)). Any other mod is refused before it is installed or built: add the same disc with your own BIOS image for it.
* A mod is installed only when its declared disc identity is your disc's, your BIOS meets its BIOS requirement, and every disc edit matches the disc's bytes. A refusal says which one failed. For another BIOS, add the same disc with that BIOS: it is a separate game.
* Native code needs your approval for that exact package; another package, a new version included, needs its own.
* A mod you add is on. Turn on one mod or the original game, then **Install & play**. A mod without disc edits is built from your original disc. A mod with disc edits is built by `mod disc-build`: the original disc first (it proves which bytes may be patched), then a temporary patched copy, so it takes about twice as long and needs, while installing, as much free space as the disc. Only the changed bytes are kept: Play reads your own disc with them laid over it. A mod installed by an earlier release keeps its full patched copy and still plays; update it to drop the copy. The experimental *Optimized* mode is refused for it.
* **Play** starts only that mod's own program, after checking the installed package, its approval, the program, the BIOS and the disc again. A mod with no usable program of its own (not installed, out of date, failed, package changed or not approved) does not start, and the original game is never started instead. If updating a mod fails or is cancelled, its own previous program is kept and can still be played.
* A mod's widescreen defaults apply to that mod only; your global viewer settings are not rewritten, and the game's menu saves changes for that mod. A mod that declares a `[geometry]` range is shown with the native picture alone at any aspect outside it (for example 21:9 for a 16:9 mod), with the game's own sprites restored.
* The original game and every mod have separate save data, save states and input recordings. Removing a mod keeps them, the original game's and your settings. Installing the same package again finds its saves; a new version starts with its own.
* To update, install the new version beside the old one. Turn on the old one to go back.

Limits: one mod at a time; the *Add game* review does not offer a Sega CD mod (use the Mods tab); the catalog downloads packages up to 32 MiB (install a larger one, for example with replaced CD audio, from a file); a program you import yourself belongs to the original game only. Proven with the synthetic disc only.

## Example

`platforms/sega-cd/sdk/examples/gameplay` (Luau) and `gameplay-native` (the same rules in C11): a disc edit doubles the movement step of a synthetic game, and while C is held the script shows the game Right and sets its speed. The disc and BIOS are generated by `tools/sega_cd_bios_loader_fixture.py build --case mod_game --out <dir>`. The audio API has its own twins: [`audio-api`](../../platforms/sega-cd/sdk/examples/audio-api/README.md).

`platforms/sega-cd/sdk/examples/widescreen-native` (C11, experimental): authored widescreen scenery, a HUD and a virtual sprite bound to the view, and a `frame.word_ram` read, for the synthetic disc of `tools/sega_cd_bios_loader_fixture.py build --case mod_widescreen --out <dir>` ([README](../../platforms/sega-cd/sdk/examples/widescreen-native/README.md)).
