# Master System mods (developer preview)

A Master System mod can change gameplay through Luau or a native C11 provider, change what is **presented**, keep its own state across save states and rewind, and change sound through the game's own PSG
driver. Design and limits: [ADR 0325](../decisions/0325-master-system-mod-lifecycle-state-presentation-and-psg-sound-mods.md), [ADR 0324](../decisions/0324-master-system-target-edits-z80-injection-and-asset-adapters.md).
Support levels: [support matrix](mod-support-matrix.md). Everything below runs on **synthetic, project-authored cartridges**; nothing here is evidence about any commercial game.

Examples (`platforms/master-system/sdk/examples/`):

* [`gameplay`](../../platforms/master-system/sdk/examples/gameplay/README.md): hold button 2 to run (Luau), with HUD, tint and an authored marker;
* [`gameplay-native`](../../platforms/master-system/sdk/examples/gameplay-native/README.md): the identical mod in C11;
* [`sound`](../../platforms/master-system/sdk/examples/sound/README.md): PSG data edits and a driver patch;
* [`audio-api`](../../platforms/master-system/sdk/examples/audio-api/README.md): the game's own sounds through declared mappings (Luau and C11);
* [`asset-replace`](../../platforms/master-system/sdk/examples/asset-replace/README.md): art, palette and text.

## Workflow

```sh
segarecomp mod init <dir> --platform master-system --id <id> --template luau --rom-sha256 <sha256 of your image>
segarecomp mod check <dir>
segarecomp mod build <dir> --out mod.segapatch
segarecomp mod test  <dir> --rom <original> --cc <compiler> --sdk-dir <platforms-dir>
segarecomp mod pack  <dir> --out mod.segapatch
segarecomp mod install mod.segapatch --rom <original> --library <dir>
segarecomp build --rom <original> --output <dir> --cc <compiler> --runtime-dir <platforms-dir>/master-system --platform master-system \
  --luau-package mod.segapatch --luau-identity <package_identity>          # or --native-package / --native-identity
```

Add `--sdl3-include` and `--sdl3-lib` for the played program. A headless program must always be run with a bound: `--frames` and/or `--cycle-budget`. The cycle budget covers the whole run, a mod checkpoint included; if it ends first, or a loaded state is already past it, the run exits 2. The launcher also installs Master System schema 3 packages, on a game with the package's mapper (ADR 0364).

## What a mod can do

| Phase | When | Read | Change |
| --- | --- | --- | --- |
| `reset` | before frame 0, and again after a machine reset | declared ranges | mod state |
| `frame_begin` | frame start, before the input sample | declared ranges, previous final input | declared work RAM |
| `input` | after the sample | input | the pad bits the game will read |
| `post_input` | before the game runs the frame | declared ranges, final input | declared work RAM |
| `frame_end` | after the frame | declared ranges | declared work RAM |
| `render` | after the frame, outside guest time | copies only (`frame.work_ram`, `frame.sms_vdp`) | presentation only |

* **Memory** is declared per revision, and a capability alone authorizes nothing:

  ```toml
  [[memory]]
  revision = "rev-a"
  space = "z80.work_ram"      # 8 KiB, offset 0 = $C000; or "z80.cart_ram" (read only, sega mapper only); or "z80.rom" (read only, native, render only; see below)
  offset = 22
  length = 1
  access = "write"            # read | write | read-write
  ```

  Widths are 1 or 2 bytes, little-endian. Needs `memory.read.<space>` / `memory.write.<space>`.
* **Input** (`input.read`, `input.intercept`): ports 1 and 2; up `0x01`, down `0x02`, left `0x04`, right `0x08`, button 1 `0x10`, button 2 `0x20`. The Pause button cannot be read or changed. Recordings
  keep the physical input.
* **Presentation** never writes the VDP or the game: `sega.overlay.rect` / `text` (picture pixels, 256 wide, at most 224 high; `overlay.rgba`), `sega.present.pattern` / `colors` / `sprite` (your own
  authored art; `overlay.rgba`), `sega.present.color(cram_value, 0xRRGGBB)` and `sega.present.scroll(dx, dy)` (`present.transform`). `sega.frame.sms_vdp(region, index)` reads a copy of VRAM, CRAM, the
  registers or the sprite table (`frame.sms_vdp`). To change the game's real palette or scrolling, change guest data (typed edits) or its variables (declared RAM writes).
* **State** (`state.mod`, `[state] schema = 1`): `save()` / `load(value)` (C11: `save_state` / `load_state`). A mod that changes guest behavior without it disables save states. Initialize your state in
  `reset`: a machine reset runs it again without recreating the script's globals, and a recording made after a reset replays only for a mod that initializes everything there and had not faulted before.
* **After a fault**, a Luau mod that uses `state.mod` cannot be revived: loading or rewinding to an earlier state is refused. A C11 mod disabled by a rule violation accepts the earlier state and runs again. A Luau `load()` that
  fails also disables the mod.
* **Faults** (an undeclared range, a write outside the legal phases, a bad request, an exhausted budget) discard that callback's effects, disable only the mod and print one `E_MOD_FAULT cause=... phase=...
  frame=...` line. Luau and C11 report the same cause.

* **Authored widescreen** (experimental, native C11 only, `abi.minor = 7`; ADR 0356): with `frame.sms_vdp`, `scenery.words` and `overlay.rgba` a provider answers the world beyond the 256-pixel
  picture from the game's own level data (`scenery_window`, `scenery_pattern`), adds actors beyond the edges (`vsprite_add`: `VERIFIED` from the frame's own VRAM, or `AUTHORED`), places the picture
  (`view_margin`, `view_left`) and draws positioned HUD layers (`overlay_layer`, `overlay_bitmap`; a layer whose `z` carries `SEGA_SMS_LAYER_WITH_SCENERY`, such as a HUD moved into the margin, is shown only on frames whose scenery is served). The frame view gives each line's scroll and CRAM, VRAM at the last active line, `SEGA_SMS_FRAME_VRAM_STABLE` / `SEGA_SMS_FRAME_REGISTERS_STABLE` and `vram_units` (which 32-byte units the game wrote during the display: check the units you read before trusting `vram`). A frame is widened only when every planned column is
  answered; otherwise the viewer shows its generic picture and the summary names the reason. A complete example: [`widescreen-native`](../../platforms/master-system/sdk/examples/widescreen-native).
  Headless: `--mod-aspect 16:9` (or `16:9:square`).
* **Cartridge tables in `render`** (experimental, native C11 only, `abi.minor = 7`; ADR 0357): `memory.read.z80.rom` with `[[memory]]` ranges of space `z80.rom` (byte offsets into the revision's
  image after its edits, not Z80 addresses; at most 32 KiB per revision; `access = "read"`) lets a provider read level tables from the user's own image when it draws a frame:
  `host->read(SEGA_SMS_SPACE_Z80_ROM, offset, 1 or 2, &v)`, inside one declared range, at most 4096 reads and 8192 bytes per callback. The package stores no cartridge bytes; a range outside the
  image is refused at build time (`E_MEMORY_RANGE`).

Native C11 providers include `segarecomp_mod_sms.h` only (strict C11, `<stddef.h>` and `<stdint.h>`); they are trusted code, **not** sandboxed.

## Sound

Change verified sound data and command tables with typed edits; change the driver with a `guest-asm` routine in declared free space (statically admitted; no port I/O or indirect jumps). Compare the headless
`audio.sha256` PCM digest, or use `expect_pcm` in `tests.toml`. A script or C11 provider can also ask the game for its own sounds through declared `z80.work_ram` mappings (`sega.audio.*`, experimental: [audio mods](audio-mods.md)). There is no universal Master System song format or driver, and **the YM2413 FM unit is
unsupported**.

## Not supported

Function hooks, VDP writes, raw ports or raw sound-chip writes, Game Gear, multiple mods outside [mod sets](mod-sets.md) (which refuse the audio API), launcher installation, `mod diff-run`.
