# ADR 0403 · Mods on the Saturn: memory, input and the drawing list

- Status: accepted
- Date: 2026-12-25
- Amends: ADR 0287 (platforms of schema 3), 0325 and 0329 (schedulers), 0381 (presentation options), 0394 (save states), 0398 (the hardware renderer)

## Context

Three Saturn titles run. `wide` (ADR 0401) lets a title draw its scene at the sides of a widescreen window, but its status display stays where the 4:3 picture had it. Moving it
is a matter of taste and of one title, so it belongs in a mod. The other consoles have a mod system: packages, Luau scripts, C11 providers and the launcher's way to install them.

## Decision

1. **The Saturn is the fourth platform of schema 3 and ABI 2** (`saturn`, id 4, experimental; ABI minor 8). A package names the exact disc (the SHA-256 of its data track) and the BIOS images it
   accepts. It holds Luau or native sources and image assets. Nothing on the disc is changed, so there are no edits, injected code or mod sets, and no function hooks.
2. **Callbacks run where a field starts**, with both SH-2 stopped between two instructions, in the phases of the other platforms: frame-end and render of the field that ended,
   then frame-begin, input and post-input of the next. They take no guest time. A callback's writes take effect together when it returns, or not at all if it breaks a rule; then the mod is off
   for the rest of the run and the game goes on.
3. **Memory is the two work RAMs** (`sh2.high_ram`, `sh2.low_ram`, 1 MiB each), in the ranges the package declares. A write also changes the line a processor holds in its cache. On the
   console a value placed in RAM from outside would stay unseen until the program throws the line away; for a mod that would look like chance.
4. **The drawing list is the interface to the picture** (`drawing.read`, `drawing.edit`). A Saturn picture is a list of sprites and polygons in the order they are drawn, and
   the hardware renderer has that list anyway. A mod may hide an entry, move it, pin it to an edge of the window, or show an image of the package in its place. Raw access
   to the video chips would have been more general, but every mod would then have to know which half of the double buffer counts and what the renderer has already taken.
5. **An edit changes the shown picture only.** The game never sees it, and the software renderer, which stays the exact one, shows the list as it was. So a mod with edits can ask for the
   hardware renderer: `renderer = "hardware"` joins the options a package may state (ADR 0381). The player's own choice wins.
6. **A pin is relative.** The sprite keeps its distance to the edge of the window instead of the original picture's. In 4:3 nothing moves, so the same rule fits every width.
7. **The mod's own state follows the machine's**, in save states and in rewind. A state from another mod, or from another version of its state, is refused.
8. **A program holds one mod**, as on the other consoles. The original program stays, and the mod has its own backup RAM.
9. **`saturn build --mod-package <file> --mod-identity <digest>`** builds it. The identity is the one the player approved, and is checked again before anything of the package is read.

## Consequences

- A program without a mod contains none of this.
- The picture is edited on the way to the renderer, so Smooth Motion, resolution and anti-aliasing treat a changed sprite as any other. An image keeps its texture smoothing.
- A mod can find a sprite only by what the game says about it: its texture's address, its place, its colour. Titles move their textures around; a rule needs testing in every stage.
- Backgrounds (VDP2) and sound are not in the interface yet.

## Evidence

`tests/saturn_mod.c` (memory with a cached line, phases, refusals, pads, every edit, the state), `tests/saturn_guest.py` (the SDK's two examples are packed, built and run on the
synthetic disc and must end in the same machine state, also from a save state), `tests/saturn_hardware_test.cpp` (hidden, pinned and replaced sprites, dot by dot on a graphics card; needs one, so not in CI)
and `launcher_saturn_gui_test.py mods` (install, refusal, build, own save, removal). Two mods, for NiGHTS and Panzer Dragoon, put the status display at the edges in 16:9 and 21:9 on
Windows with an AMD card. Metal was not tested.
