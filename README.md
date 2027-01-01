# segarecomp

**Experimental static recompilation for Sega consoles.**

segarecomp explores a way to run Sega console software on modern computers without
interpreting the original CPU instructions while the program runs. It discovers and
translates supported instructions **ahead of time** into portable C11, then compiles
that C and links it with a native implementation of the console's hardware.

This is an open-source engineering project **and an experimental launcher**, not yet
a general-purpose replacement for a Sega emulator. Unsupported code or behavior
is reported explicitly rather than silently treated as working.

## How it works

```text
ROM / disc image
      |
      v
Image model -> static decode, lift and code discovery
      |
      v
Generated portable C11 -> native compilation
      |
      v
Generated-native program + console hardware runtime
```

The CPU code in a generated program is statically compiled: **no interpreter, no JIT,
no runtime target-opcode decoder, and no runtime code generation**. Runtime state
may select only among code generated and compiled from build-time inputs.
The runtime supplies machine behavior such as memory, devices and video. CPU-specific
semantics and machine/device behavior remain separate, so the same foundations can
be reused across platforms without assuming their hardware is identical.

For the detailed pipeline, see [the architecture overview](docs/architecture/pipeline.md).

## Project status

segarecomp runs commercial **Genesis / Mega Drive** and **Master System** games, and, experimentally, **Sega CD** games and four **Saturn** games from your own BIOS and disc, four **32X** games and two **Dreamcast** games. Compatibility is not universal: games not listed
below may reach gameplay, stop at unsupported behavior or fail to build.

**What is in which place.** The latest published release is **v0.14.0** (2026-12-28). New since v0.13.0: a Windows installer and a Linux AppImage, three more Saturn games with a hardware renderer, widescreen and mods (all experimental), Resume, a Mods page in the launcher, Sega CD discs as CHD, and Genesis sound closer to the console. New in v0.13.0 (2026-12-23): a first Saturn game, Sega CD without a BIOS file (both experimental), recompilation maps, new picture options for Genesis games, a full minute of rewind on every console, and Master System and Sega CD mods in the launcher. New in v0.12.0 (2026-12-09): official mods offered in the Add game review, catalog format 3 (minimum product versions and data-only mods), The Lion King at gameplay, and a Windows fix for storing verified mod downloads. New in v0.11.0 (2026-12-07): frame-aligned Genesis controller input, Genesis VDP shadow/highlight rendering, the official mod catalog on by default, mod availability marks in the library, and expanded Genesis gameplay qualification. It also includes widescreen, patch packages, save states and rewind, **Genesis** mods (schema 3, Luau and C11), and, since v0.10.0, Master System mods (supported with limitations), Sega CD mods (experimental), the mod audio API, mod sets, the launcher's online mod catalog (Genesis packages) and the SDK stability policy. v0.9.1 and earlier lack those. Nothing here declares a public beta or general availability. A feature being in the tagged source does not mean its archives were tested on every host ([ledger](docs/product/compatibility-ledger.json): `released_in`).
Per-game evidence and per-feature availability are in the [compatibility ledger](docs/product/compatibility-ledger.md) ([JSON](docs/product/compatibility-ledger.json)); release notes are in the [changelog](CHANGELOG.md). For mod authors: start with the [first-mod tutorial](https://marinocg.github.io/segarecomp-patches/modding/first-mod/) and the [mod projects reference](docs/product/mod-projects.md); then the [SDK stability policy](docs/product/sdk-stability.md) and the [public-beta readiness](docs/product/public-beta-readiness.md) page (no beta is declared).

| Target | What exists today | Important limits |
| --- | --- | --- |
| **Genesis / Mega Drive** | Generated-native MC68000 **and Z80**, Genesis runtime, VDP, YM2612/PSG audio, SDL3 viewer, launcher library. Two controllers, three-button or six-button (chosen from the game's header, or by you). Compatibility and Optimized build modes. Opt-in static-first Z80 image production in the CLI, `--z80-static 1`, not a guarantee for any title. | Six-button support was not yet checked with commercial games. Execution is 60 Hz even for the Europe region. Compatibility is incomplete for titles not listed here. |
| **Master System** | Generated-native Z80, C11 runtime, VDP, PSG, controllers with the console Pause button, mapper support (declared explicitly), optional viewer with input recording (`--viewer-record`), launcher library. | The cartridge mapper is declared by you or a sidecar file, never guessed. Compatibility varies by title. |
| **Sega CD** (experimental) | Authentic BIOS execution (your own BIOS) on generated-native Main and Sub MC68000 plus the main-side Z80; CD-DA, RF5C164 PCM, FM and PSG mixed in the viewer; **persistent internal backup RAM**; launcher import (CUE, with your BIOS or, for Japanese, US and European discs, the experimental Segarecomp firmware and [no BIOS](docs/product/sega-cd-play.md#playing-without-a-bios-experimental)), automatic build (Compatibility or File-first) or a verified prebuilt program; input recording and exact replay. | **Complete CUE-to-play compilation is not claimed.** Code that is generated, decompressed or reached only through input the build never saw stops with a typed stop. FM/PSG output is not reference-checked and the mix level against CD-DA/PCM is not established. No player 2 in the Sega CD viewer. BIOS, disc and programs are yours and never bundled. |
| **Game Gear** | Planned. | No implementation and no compatibility claim. |
| **Saturn** (experimental) | Generated-native Master and Slave SH-2, the sound CPU and SCU DSP programs, from your own BIOS and disc (CHD, CUE/BIN or ISO) and a byte-free [recompilation map](docs/product/recompilation-map.md) of the title. VDP1 and VDP2 video, all 32 sound voices with the effect processor, CD audio, backup RAM, save states and rewind, controllers with X/Y/Z and L/R, and the 3D Control Pad's stick where the title reads it; launcher import, build and play. | **Four titles have a map made for them** (Cotton 2, and since v0.14.0 NiGHTS into Dreams, Panzer Dragoon and Sonic 3D Blast). In the current source, not in v0.14.0, any other disc can be tried without one, in Compatibility or Optimized, with BIOS 1.00 (Japan) or 1.01a (US); nothing is claimed for those. NTSC only. Widescreen, the hardware renderer and [mods](docs/product/saturn-mods.md) are new in v0.14.0. Behavior follows public documentation and emulator references, not hardware. Full speed was measured on a Ryzen 7 5800X; a slower computer may not reach it. |
| **32X** (experimental, main only) | Generated-native MC68000, two SH-2 and Z80 from your own cartridge image and a byte-free [recompilation map](docs/product/32x-recompilation-map.md) of it. The 32X frame buffer with priority over and under the Genesis picture, PWM sound, battery saves, save states and rewind; launcher import, build and play. No 32X boot ROM is needed. | **A game needs a map**; four have one. Tested with automatic input only. No widescreen or mods. Picture and sound were not compared with a console. |
| **Dreamcast** (experimental, main only) | Generated-native SH-4 and the game's own ARM7 sound driver from your own disc (CHD) and a byte-free [recompilation map](docs/product/dreamcast-recompilation-map.md) of it. Software renderer, or a hardware renderer with internal resolution, antialiasing and Smooth Motion; analog stick and triggers; launcher import, build and play. No BIOS is needed. | **A game needs a map**; two have one. No memory card, so nothing is saved; no save states, CD audio, widescreen or mods. Tested with automatic input only, and the hardware renderer not yet on a graphics card. |

All six implemented targets run CPU code that was **statically compiled to C ahead of time**. There is no interpreter, JIT or runtime opcode decoder.

### Known working games

These are games that were actually run through segarecomp. The **kind of evidence matters**, so each is labelled. "Maintainer-reported" means the maintainer played it and reports the result; it is
**not** an independently replayed or automated validation, and no session recording is published. Build mode and exact image revision of those runs were not recorded.

| Platform | Game | Outcome | Evidence |
| --- | --- | --- | --- |
| Genesis | Sonic the Hedgehog | completed (beatable start to finish) | maintainer-reported |
| Genesis | Sonic the Hedgehog 2, Sonic the Hedgehog 3, Streets of Rage, Streets of Rage 3 | fully playable (completion not claimed) | maintainer-reported |
| Genesis | Shinobi III, Gunstar Heroes, Thunder Force IV (Japan), Aladdin, Flicky, Dynamite Headdy, Beyond Oasis | gameplay reached on bounded scripted routes (not playable or completed) | automated routes with verified player input; see the [ledger](docs/product/compatibility-ledger.md#genesis-games-qualified-by-scripted-routes) for images, modes and limits |
| Master System | Sonic the Hedgehog, Sonic the Hedgehog 2, Wonder Boy III: The Dragon's Trap, Alex Kidd in Miracle World | run well (completion not claimed) | maintainer-reported |
| Sega CD | Sonic CD (USA) | completed, **including the special stages** | maintainer-reported; in addition its boot, title, START presses, first level, timed input, special-stage attract demo and intro are checked frame for frame against an independent reference at pre-registered checkpoints |
| Sega CD | Earthworm Jim Special Edition | completed | maintainer-reported; in addition a deterministic scripted START-then-RIGHT route of 20,000 frames runs without a stop (no reference emulator was available) |
| Saturn | Magical Night Dreams: Cotton 2 (Japan) | gameplay reached; stage 1 can be finished and leads into stage 2 (not claimed playable or completed) | automated routes with verified player input, replayed identically; see the [ledger](docs/product/compatibility-ledger.json) for the exact scope and limits |
| Saturn | NiGHTS into Dreams... (USA, Brazil) | gameplay reached; the first dream from the title screen, the other dreams, all bosses and the ending only when started directly (not claimed playable or completed) | automated routes with player input; pictures of every stage compared with an emulator reference; see the [ledger](docs/product/compatibility-ledger.json) |
| Saturn | Panzer Dragoon (Japan) | gameplay reached; all seven episodes with their bosses, the options and the ending, entered with the game's own codes (not claimed playable or completed) | automated routes with player input; pictures of every episode compared with an emulator reference; see the [ledger](docs/product/compatibility-ledger.json) |
| Saturn | Sonic 3D Blast (USA) | gameplay reached; Act 1 from the title screen, every other act, the special stage and the ending only when started directly (not claimed playable or completed) | automated routes with player input and inspected pictures; not compared with an emulator reference; see the [ledger](docs/product/compatibility-ledger.json) |
| 32X | After Burner Complete, Knuckles' Chaotix, Pitfall: The Mayan Adventure (USA), Star Wars Arcade (USA) | gameplay reached; first stages only (not claimed playable or completed) | automated runs with random input and inspected pictures; sound not listened to, nothing compared with an emulator reference; see the [ledger](docs/product/compatibility-ledger.json) |
| Dreamcast | Ikaruga (Japan), Namco Museum (USA) | gameplay reached; the first stage of Ikaruga and one game of the museum only (not claimed playable or completed) | automated runs with scripted input and inspected pictures; nothing compared with an emulator reference; see [below](#dreamcast-experimental) |

Many more Genesis titles reach gameplay; they are not claimed here. These examples do not imply universal compatibility across games, revisions or regions. See the
[platform documentation](platforms/README.md), the [ledger](docs/product/compatibility-ledger.md) for what is unknown or untested, and
[Sega CD play](docs/product/sega-cd-play.md).

### Dreamcast **(experimental)**

Not in a release yet: it needs a launcher built from `main`. Two games have a [recompilation map](docs/product/dreamcast-recompilation-map.md); any other disc is recognised, but the launcher says that it cannot be installed yet.

<table>
<tr>
<td width="50%"><img src="docs/assets/showcase/ikaruga-stage-1-original.png" alt="Ikaruga, opening stage: the white ship fires at a formation of white enemies above a railway bridge and clouds"><br><sub><b>Ikaruga</b> (Japan): original picture, the opening stage. The black sides are the game's own.</sub></td>
<td width="50%"><img src="docs/assets/showcase/namco-museum-galaga-original.png" alt="Galaga in Namco Museum: two lines of enemies fly in above the player's ship, with a green and red border at each side"><br><sub><b>Namco Museum</b> (USA): original picture, Galaga.</sub></td>
</tr>
</table>

| Game | Reached | Not checked |
| --- | --- | --- |
| Ikaruga (Japan, T-38706M) | title, menus, the opening and the start of chapter 1, with music and effects | the later stages, two players |
| Namco Museum (USA, T-1403N) | title, menu, and play of Galaga, with sound | the other games of the collection |

* **Needed:** your own disc as a CHD. No BIOS. GDI and CDI images are not read.
* **Works:** picture and sound from the games' own code, two pads with the analog stick and L/R, the pause menu and its picture filters, and an optional **hardware renderer** (**Video & Display > Renderer**, or F2) with internal resolution, anti-aliasing, smooth textures and Smooth Motion.
* **Missing:** the memory card, so a game forgets its settings and scores; save states and rewind; CD audio; widescreen and mods. Some effects of the graphics chip are not drawn (fog, bump maps, shadow volumes). L and R are on or off, not gradual.
* **Not tried yet:** a graphics card (the hardware renderer ran only on a software Vulkan), a person playing, and a comparison with a console or an emulator.

## Native widescreen and game patches

These features first shipped in v0.8.0; widescreen beyond 16:9 arrived in v0.9.x.

* **Generic widescreen.** In the pause menu, **Widescreen Mode** is *Original*, *Extended Backgrounds* (Level 2: real background scenery beside the picture) or *Enhanced Widescreen* (Level 3: the
  sprites the game already places beside it). **Widescreen Width** goes from 4:3 to 16:9; **Side Presentation** is *Comfort*, *Borders* or *Raw Extension*. Settings are per game and apply live.
  Support is reported honestly, often as **Partial**. On Master System the extra columns only repeat scenery already on screen, and Level 3 does not make a game create objects outside its original window.
* **Game patches (`.segapatch`, Genesis).** *Schema 1* is a verified data-only BPS delta. *Schema 2* adds a **trusted native C11 provider** written against a small public SDK, which can reconstruct scenery from the
  game's own level data and redraw its original HUD at the widened picture's edge. A patch creates a separate **Patched** variant beside **Vanilla**, bound to one exact game image and to the exact package you approved.
* **Game-specific work stays out of the engine.** Packages for more than thirty Genesis games and three Sega CD games are published in the separate [segarecomp-patches](https://github.com/marinocg/segarecomp-patches) repository with their source and documentation; they are **not shipped with segarecomp releases**. For Sonic 1, Sonic 2, Sonic 3 & Knuckles and Streets of Rage 2 the maintainer states that extended scenery and
  widescreen were validated in all levels (see the [ledger](docs/product/compatibility-ledger.json)); gameplay-affecting packages say so. Capabilities depend on the exact game, revision and package.
* **Security.** A schema 2 patch is **executable code and is not sandboxed**. A hash proves the file is unchanged, not who wrote it or that it is safe. Install native patches only from sources you trust.

<table>
<tr>
<td width="50%"><img src="docs/assets/showcase/sonic-1-green-hill-patched-16x9.png" alt="Sonic the Hedgehog, Green Hill Zone 1, in generated-native 16:9 with reconstructed scenery on both sides and the original score, time and rings HUD moved to the left edge"><br><sub><b>Sonic the Hedgehog</b>: authored scenery and relocated HUD.</sub></td>
<td width="50%"><img src="docs/assets/showcase/sonic-2-emerald-hill-patched-16x9.png" alt="Sonic the Hedgehog 2, Emerald Hill Zone 1, in 16:9 with extended scenery, the relocated HUD and a Buzzer enemy drawn in the extended right margin"><br><sub><b>Sonic the Hedgehog 2</b>: scenery, relocated HUD and an actor in the extended margin (gameplay-affecting patch).</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/assets/showcase/sonic-3-knuckles-angel-island-patched-16x9.png" alt="Sonic 3 and Knuckles, Angel Island Zone 1, in 16:9 with extended jungle scenery and the relocated HUD"><br><sub><b>Sonic 3 &amp; Knuckles</b>: authored foreground, partly wrapped background, relocated HUD (gameplay-affecting patch).</sub></td>
<td width="50%"><img src="docs/assets/showcase/streets-of-rage-2-stage-1-patched-16x9.png" alt="Streets of Rage 2, stage 1, in 16:9 with enemies drawn beside the native picture"><br><sub><b>Streets of Rage 2</b>: extra sprites beside the picture from a data-only patch plus generic Level 3; no authored scenery or HUD.</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/assets/showcase/sonic-cd-palmtree-panic-4x3.png" alt="Sonic CD, Palmtree Panic Zone 1, in the original 4:3 picture with Sonic leaping above the rocky landscape"><br><sub><b>Sonic CD</b> (Sega CD, from your own BIOS and disc): original 4:3, without the [widescreen patch](https://github.com/marinocg/segarecomp-patches) that exists since.</sub></td>
<td width="50%"><img src="docs/assets/showcase/earthworm-jim-special-edition-new-junk-city-4x3.png" alt="Earthworm Jim Special Edition, New Junk City, in the original 4:3 picture with Jim swinging on a chain below a crashed bus"><br><sub><b>Earthworm Jim Special Edition</b> (Sega CD): original 4:3, without the widescreen patch that exists since.</sub></td>
</tr>
<tr>
<td width="50%"><img src="docs/assets/showcase/cotton-2-stage-1-original.png" alt="Magical Night Dreams: Cotton 2, stage 1, in the original picture with Cotton on her broom before a castle and a full moon while three green creatures approach"><br><sub><b>Magical Night Dreams: Cotton 2</b> (Saturn, from your own BIOS and disc): original picture, stage 1. No widescreen patch exists yet.</sub></td>
<td width="50%"></td>
</tr>
</table>

The four Genesis frames are real frames from generated-native programs (Enhanced Widescreen, 16:9, Raw Extension, first scenes shown); the two Sega CD frames are the original 4:3 picture (generic Sega CD widescreen is always Partial; game-specific patches came later), and the Saturn frame is the original picture at three times its size. Details and attribution in the [showcase notes](docs/assets/showcase/README.md). The patch packages are
not bundled with any release, results depend on the exact game, revision and package, and native-code patches must come from trusted sources. Game artwork belongs to its owners.

More: [widescreen and patches overview](docs/product/widescreen-and-patches.md), [patch packages](docs/product/patch-packages.md), [native ABI migration guide](docs/product/native-abi-migration.md) (ABI 1 is deprecated; new providers use ABI 2), [canvas mods](docs/product/canvas-mods.md) (a game drawn anew on the graphics processor; experimental), [ABI 1 native patch SDK](docs/product/native-patch-sdk.md).

## Save states and rewind **(Genesis, Master System, Sega CD, Saturn, 32X)**

![The rewind screen over Sonic the Hedgehog (Green Hill Zone) with a patched widescreen build: a preview of the selected moment, a timeline of real pictures from the last 42 seconds, NOW at the right](docs/assets/showcase/sonic-1-rewind-screen-16x9.png)

*The rewind screen on a widescreen-patched Sonic the Hedgehog (maintainer-authorized showcase image; see [docs/assets/showcase/README.md](docs/assets/showcase/README.md)).*

* **Game saves just work.** A cartridge's own battery memory (SRAM, or the 128-byte EEPROM some cartridges use) is stored automatically when you end the session yourself, per game and per patched version, in your library folder.
* **Save states.** *Save State* / *Load State* in the pause menu give you five numbered slots, each with the picture and play time of the moment it holds; **F5** / **F8** use a quick slot. A state is the whole machine, sound chips included: loading it
  continues exactly where you left off. A failed save never damages the old state and a failed load never changes the running game.
* **Rewind (F7).** The game keeps a moment every half second (every second on Saturn) for the last minute, in memory only, so you can undo a mistake. Open the rewind screen, browse the pictures on the timeline with the arrow keys, the D-pad or the mouse, pick one and play on from there;
  cancelling changes nothing. The pause menu's *Rewind* row and holding both gamepad triggers open it too; on Saturn, whose games use the triggers, hold Back (a tap opens the menu). A hint says how when a game starts. The pictures are the game's own resolution; a low-resolution choice is in the settings.
* The same states and rewind work on **Master System** (cartridge RAM is in every state but not saved between sessions) and **Sega CD** (a state is bound to the disc, the BIOS and the program's image set; loading one changes only the backup RAM in memory) and, with a state also bound to the build, **Saturn** and **32X** (32X on `main` only). Since v0.13.0 the full minute fits on every console; v0.12.0 keeps about 43 seconds on Sega CD. Everything, including where the files live, what is guaranteed and measured costs, is in [docs/product/save-states.md](docs/product/save-states.md).

## Download and try segarecomp

The [Releases](../../releases) page provides experimental desktop launcher archives
for Windows (`segarecomp-<version>-windows-x86_64.zip`), Linux
(`-linux-x86_64.tar.gz`), and Apple Silicon macOS (`-macos-arm64.zip`).
Since v0.14.0 there is also a Windows installer (`-windows-x86_64-setup.exe`, per user, no administrator rights; it is not code-signed,
so SmartScreen may ask before the first run) and a Linux AppImage (`-linux-x86_64.AppImage`: make it executable and open it).
Check the downloaded archive against `SHA256SUMS.txt`.

### From a game image you own to playing

1. Run the installer or AppImage, or extract the archive, and open **Segarecomp** (`Segarecomp.exe`, `Segarecomp.app` or `./Segarecomp`, depending on your platform).
2. Choose **Add game**: drop your game files into the window or select **Choose files...** (Genesis `.md/.bin/.gen/.smd` and Master System `.sms`, or a `.zip` holding exactly one; a Sega CD disc as `.cue` or `.chd`, where the review asks for your own BIOS image or, for a Japanese, US or European disc, offers the experimental Segarecomp firmware, which needs no BIOS; a Saturn disc as `.chd`, `.cue` or `.iso`, whose recompilation map is found by itself and whose BIOS you are asked for once; on `main`, also a 32X cartridge as `.32x` and a Dreamcast disc as `.chd`, which need a recompilation map and no BIOS). Segarecomp inspects every file first and shows a **review** (valid, needs a choice, already in your library, cannot be added); nothing is added until you decide.
3. Choose **Add & install** (or **Add only** and install later from the game's page). Installing builds the native program on this computer, one game at a time, and can be cancelled; the first build can take several minutes (a Sega CD disc, much longer) and an unchanged game starts immediately. Then **Play** (or **Install & play** on a game that is not installed yet). Per-game choices (build mode, region, Master System mapper, mods) are on the game's page under **Game settings** and **Mods**.
4. Play. **Esc** (or the gamepad's Back button) opens the pause menu: Save State, Load State, Rewind, Quick Settings, Video & Display, Controls, Audio, System. Closing the window returns to the launcher.
   On Genesis your game's own saves (SRAM / EEPROM) are kept automatically when you quit; on every console but Dreamcast you can save and load whole-machine states (**F5** / **F8** for the quick slot, five numbered slots in the menu) and
   **rewind** (**F7**) through the last minute of play: see [docs/product/save-states.md](docs/product/save-states.md).
   Master System games need their cartridge mapper declared on the game's page (**Game settings**).

### Install a verified mod or patch **(Genesis)**

1. Open the game's page, choose the **Mods** tab and **Install** an official mod, or drop a `.segapatch` file on the window (**Add mod file** picks one). **Mods** in the sidebar shows every official mod and the exact game file each one needs.
2. The package is verified against the game's exact image before anything is installed; a package for another game or revision is refused. For a native (schema 2 or 3) mod, read the sheet: author, license, source digest and "contains executable source, not sandboxed"; **Cancel** installs and approves nothing.
3. The mod is on. Choose **Install & play**. The original game stays untouched and playable (**Use original**). **Remove** returns to the original and keeps your saves, recordings and settings.

**Recommended first try (based on maintainer testing):**

- **Genesis / Mega Drive:** **Optimized** is the launcher's default **Build
  mode** for new games (it uses the model that earlier versions offered as
  *Experimental model*; there is no separate checkbox any more). It has worked
  well in the maintainer's game tests. For headless builds, the corresponding
  options are `--aot-policy optimized --aot-model gen2`.
- **Master System:** **Optimized** is also the default when the launcher's
  bundled product offers it (otherwise the game builds as Compatibility). This
  mode is still experimental. For headless builds, use `--aot-policy optimized`.
- **Sega CD:** **File-first (structural)** is the default: it compiles more of the disc ahead of time than **Compatibility**, which stays selectable. A disc whose files cannot be listed is built as Compatibility and says so.

**Compatibility** is an explicit choice under **Build mode** and remains the
conservative fallback if an optimized build fails or a game behaves incorrectly.
The `segarecomp build` command-line default is unchanged (Compatibility). An Optimized
request can also fall back to Compatibility automatically. If a game stops on code
its build left out, the launcher offers to retry with a broader build. These are
recommendations for what to try first, not guarantees for every game.

The packages include the compiler (a pinned Zig toolchain, used to compile generated
C) and SDL3. **No ROMs, BIOS files or disc images are included**; use only software you are legally entitled
to analyze. These are experimental builds: the launcher recognizes Genesis/Mega
Drive and Master System images, plus Sega CD and Saturn from your own disc and BIOS (most Sega CD discs also without one), and on `main` 32X and Dreamcast. Several games already work well (see
[Known working games](#known-working-games)), while others may reach gameplay,
stop at unsupported behavior or fail to build.
An image without compatibility metadata may be labelled **Compatibility unknown**;
**Try anyway** is not a promise that it works.

### Launcher controls and useful options

- **Controls:** by default arrow keys, Z/X/C for A/B/C and Return for Start (Genesis and Saturn; Saturn adds A/S/D for X/Y/Z and Q/W for L/R; Dreamcast has Z/X for A/B, A/S for X/Y and Q/W for L/R); Master System uses Z/X for buttons 1/2 and P for the console Pause. **Keys and gamepad buttons can be remapped** on the pause
  menu's **Controls** page (Player 1 and Player 2, fresh-press capture, duplicate-owner warning, restore defaults), and the menu key is rebindable (Esc always works). Genesis and Sega CD games can have a
  **six-button** pad: A/S/D for X/Y/Z and Q for Mode, and **Controller type** on the same page (Automatic follows the game's header). Other in-game keys: **F11** fullscreen, **F12** saves a PNG of the picture **as you see it** (widescreen and effects, without the menu) to `Pictures/Segarecomp` and **Shift+F12** the console's own picture,
  **F5** / **F8** quick save / quick load and **F7** rewind (every console but Dreamcast; the Sega CD frame step is **F9**), **F3** cycles the performance overlay. On Saturn and Dreamcast, **F2** switches between the software and the hardware renderer. With a mod that draws its own picture, **F2** switches between it and the original, **F4** changes its camera and **F6** opens the photo mode ([canvas mods](docs/product/canvas-mods.md)). Audio volume and mute are on the Audio page; the output device follows the OS. Controller trouble: Settings > Input Diagnostics.
- **Online play** (Genesis, experimental): two players at two computers, with rollback. One hosts, the other joins the running game. [How to](docs/product/multiplayer.md).
- **Recording and replay:** Sega CD sessions can be recorded and replayed exactly from the game's page; the Master System viewer records with `--viewer-record`. The Genesis viewer has no input recording.
- **Sega CD saves:** the internal backup RAM, and an optional backup RAM cartridge (Game > Advanced, off by default), persist between sessions as protected user data that cleanup, rebuilds and removing the game never delete.
- **Genesis region:** USA NTSC, Japan NTSC or Europe PAL. This currently changes
  the version register only; execution remains **60 Hz** even when Europe is
  selected, and the launcher indicates that 50 Hz is unsupported. The default
  follows the ROM header (a lone `E` is ambiguous and retains USA). The choice is
  applied at launch via `SEGARECOMP_GENESIS_REGION` without rebuilding. Headless:
  `--run --region <usa|japan|europe>`.
- **Advanced Genesis HInt alias discovery:** the optional, default-off
  **HInt alias discovery (strict build pass)** toggle applies a strict
  H-interrupt policy during build-time preparation. It can resolve a
  RAM-resident IRQ4 vector through the ADR 0049 copy-alias/RAM-thunk preparation.
  Because it changes generated code, it has a separate cache entry.
  Headless: `--hint-alias-discovery`.
- **Static-first Z80 image production (CLI, opt-in):** `segarecomp build --z80-static 1`
  reconstructs the Genesis sound-driver images that are provable from the
  cartridge alone (ROM copies and the recognised Kosinski loader) before the
  first Z80 compilation. The build-time verification run must agree, otherwise
  the unchanged discovery fixed point runs; the output is identical either way.
  See [ADR 0277](docs/decisions/0277-seg-128-genesis-z80-static-first-image-production.md).
- **Native GEMS audio replacement (automatic, Genesis):** a game whose Z80 sound driver
  rewrites its own code is silent on the original path. When the uploaded driver is a
  verified GEMS image (GEMS 2.5, uploaded by several games) *and* the build's own
  verification run shows that the original generated-native Z80 cannot run it,
  `segarecomp build` builds the program with a native C11 re-implementation of the driver's
  behaviour - music and effects - by itself: there is no option to tick, and every other
  game is built exactly as before. It is never a Z80 emulator, never replaces an unverified
  driver, and works with save states and rewind. It is compared operation by operation
  with an independent reference implementation
  (docs/testing/genesis-native-gems-validation.md). The build records which audio
  implementation the executable has and why, and the launcher shows it in Build provenance.
  See [ADR 0291](docs/decisions/0291-genesis-native-gems-sound-replacement.md).
- **Master System mapper:** mapper identity must be explicitly selected or
  supplied through the supported sidecar/manifest route; it is not guessed.
  See [Master System details](platforms/master-system/README.md).
- **Build cache and diagnostics:** generated builds live in
  `%LOCALAPPDATA%\Segarecomp\` (Windows),
  `~/Library/Application Support/Segarecomp/` (macOS) or
  `~/.local/share/Segarecomp/` (Linux). Directly selected ROM files are
  referenced rather than copied; library ZIP imports can extract their ROM
  into the managed library. On failure, **View diagnostics** shows the log,
  also saved as `build.log` under `games/<id>.failed/`, which is useful for
  bug reports.
- **macOS:** current packages are not notarized. Gatekeeper may require
  right-clicking the app and choosing **Open** the first time (the original
  workaround is `xattr -dr com.apple.quarantine Segarecomp.app`).
- **Linux:** release archives require glibc 2.35 or newer.
- **Third-party components:** bundled Zig, SDL3, Dear ImGui and other shipped
  dependencies have notices in the package's `licenses/` directory.

To build the launcher and distribution archives from source, see
[packaging/README.md](packaging/README.md). The developer build below is separate.

## Repository map

| Path | Contents |
| --- | --- |
| `libs/` | reusable libraries: core, MC68000, Z80, SH-2, SH-4 and ARM7 CPU semantics, recompiler, C11 code generation, devices and media |
| `platforms/` | machine/runtime/viewer composition for Genesis, Master System, Sega CD (synthetic and authentic-BIOS), Saturn, 32X and Dreamcast; other targets have roadmap documentation |
| `apps/segarecomp` | the CLI (including `build`, the native ROM-to-executable route) |
| `apps/segarecomp-launcher` | opt-in consumer GUI launcher (SDL3 + Dear ImGui) |
| `packaging/` | release staging, package smoke test, pinned third-party inputs |
| `tools/` | Python developer tools (startup bridge, frontier debugging, Ghidra, baselines) |
| `tests/` | tests; the root `CMakeLists.txt` only orchestrates |
| `docs/` | architecture, decisions (ADRs), references, testing policy |

Further reading: [CONTRIBUTING.md](CONTRIBUTING.md), [platforms](platforms/README.md),
[pipeline](docs/architecture/pipeline.md).

## Build from source (developers)

### Quick start (all hosts)

Requirements: CMake >= 3.25, Ninja, Python >= 3.10, a C/C++ toolchain (see "Supported hosts").
Commands below use `python3` (macOS/Linux); on Windows use `python` or `py -3`.

```sh
cmake --workflow --preset dev-build   # configure + build
cmake --workflow --preset dev-fast    # + fast tests   (dev-full: full hermetic suite)
python3 -c "open('build/quickstart.bin','wb').write(bytes.fromhex('4AB9 00A1 0008 4E70'))"
python3 tools/genesis_startup_bridge.py --rom build/quickstart.bin --entry 00000B00 --mode synthetic --out-dir build/quickstart
```

The second-to-last line writes a tiny project-authored synthetic image (it stops at an unsupported
instruction; that sanitized JSON stop is the expected result). The bridge finds
`build/dev/apps/segarecomp/segarecomp` (`.exe` on Windows) and a C compiler (`$CC`, else
`cc`/`clang`/`gcc` on PATH) automatically; pass `--segarecomp`/`--cc` explicitly for reproducibility.
For the optional authorized-local Genesis viewer add `--viewer` (needs SDL3; see below and
`docs/development/genesis-viewer.md`; the tool fails clearly if SDL3 is missing).
`python3 tools/genesis_startup_bridge.py --help` lists examples. No canonical command needs `xcrun`.

### Supported hosts

`.github/workflows/ci.yml` builds and tests every change on all three hosts: the whole suite on Linux and the short tests on Windows and macOS for a pull request, the
whole suite on every host each night and for releases ([how CI works](docs/testing/ci.md)). A complete run is (configure with the
`dev` preset, build, then one cost-balanced selection of the hermetic suite's 60 shards per matrix job (six Linux, five Windows and four macOS jobs;
job `j/J` runs shards `j, j+J, ...`), labelled `shard-1`..`shard-60` by `tests/ci_shards.cmake`, whose union is the `full` tier that contains `fast`; run one locally with
`ctest --preset dev -L '^shard-3$'`, and the whole partition is checked by `ci_shard_guard_test`); Ninja is the generator everywhere.

| Host | Primary toolchain (CI-tested) | Generated-C compiler (`$CC`) |
| --- | --- | --- |
| macOS | AppleClang + Ninja (`brew install ninja`) | `cc` (`xcrun --find cc` optional) |
| Linux | GCC 13 + Ninja (Ubuntu 24.04: `apt install cmake ninja-build g++`) | `/usr/bin/cc` |
| Windows | LLVM/Clang + Ninja inside a Visual Studio developer prompt (`CC=clang CXX=clang++`) | `clang` |

MSVC `cl` is not yet supported (not tested). On Windows, Python runs in UTF-8 mode under CTest, and
the private full/ephemeral report pipes pass a native inherited HANDLE that the generated child
converts to its own CRT fd. The ordinary `full` gate has the same product/generated-execution
surface on all three hosts; the developer measurement test `genesis_experiment_aligned_aot_report_failure_test`
(built on POSIX `getrusage`) is in the `extended` tier. Local commercial inputs, Ghidra, and
Docker tests are never part of the CI matrix.

Optional SDL3 viewer: install SDL3 development files (`vcpkg install sdl3` on every host (Linux needs `autoconf autoconf-archive automake libtool libltdl-dev` plus
the X11/Wayland/audio dev packages listed in the CI job; macOS may alternatively use `brew install sdl3`)), then configure with `-DSEGARECOMP_ENABLE_SDL3_VIEWER=ON` (plus
`-DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake` when using vcpkg) and build the
`segarecomp_viewer_genesis_sdl3` target. CI compiles it on all three hosts.

### General-startup bridge

The bounded generated-native bridge has one project-owned compile/run entry point:

```sh
python3 tools/genesis_startup_bridge.py --segarecomp build/dev/apps/segarecomp/segarecomp --cc "$CC" \
  --rom synthetic.bin --entry 00000B00 --mode synthetic
```

`$CC` is the host's strict-C11-capable C compiler (see "Supported hosts"). The generated program
reports privately through an inherited writer, never a file: on POSIX an inherited file descriptor;
on Windows an explicitly inherited native HANDLE (only the requested handles are listed to the
child) that the generated program converts in the child with `_open_osfhandle` + `_fdopen`. Nothing
private is persisted, and the same bridge tests run on Windows as on the other hosts.

It writes generated C and its executable only to a Git-ignored output directory, compiles with
strict C11 flags, and prints a sanitized JSON result. `--compare-runs` runs the same generated
binary twice and reports whether its results match. Commercial mode never accepts a full-report path.

### Architecture and contribution guide

The recompilation pipeline is intentionally deterministic and fail-closed:
unsupported instructions or unresolved executable paths must not turn into
silent no-ops. CPU-specific semantics belong to their CPU implementations;
machine/device behavior lives in the appropriate runtime and device libraries.
The aim is reusable foundations, not a speculative universal CPU abstraction.

For the complete design and validation contracts, see
[the pipeline documentation](docs/architecture/pipeline.md) and
[CONTRIBUTING.md](CONTRIBUTING.md) before making changes.

### Optional Ghidra debugging

**Ghidra is optional developer tooling for debugging and investigating
recompilation issues. It is not required to build segarecomp, recompile a game,
or launch and play games.** Normal game execution does not use Ghidra.

For developers investigating code discovery or other tricky failures, a pinned,
containerized headless Ghidra and Ghidra MCP bridge are available through
`python3 tools/ghidra.py`. See
[docs/testing/ghidra-analysis.md](docs/testing/ghidra-analysis.md).
No ROMs or host directories are mounted unless explicitly placed in the
ignored input directory.

## Legal and ROM policy

No commercial ROMs, firmware, keys, or vendor SDK material are distributed.
Bring only software you are legally entitled to analyze. Local commercial
images belong in the fully ignored `games/` directory; tests and CI use
project-authored synthetic inputs. See
[the commercial-game testing policy](docs/testing/commercial-games.md).

## License and third-party notices

segarecomp's own code is licensed under the
[Mozilla Public License 2.0](LICENSE). Third-party components retain their
respective licenses: for example, the repository includes vendored `ymfm`
code for YM2612 support under the BSD 3-Clause License. Consult the
upstream license in `libs/device/sega/ym2612/third_party/ymfm/` and
[packaging/README.md](packaging/README.md) for distribution details.

Release packages also redistribute components including SDL3 (zlib), Zig
(MIT, the bundled C compiler) and Dear ImGui (MIT); applicable notices ship
in their `licenses/` directory. No security-reporting contact policy has been
established yet, so there is no `SECURITY.md`.
