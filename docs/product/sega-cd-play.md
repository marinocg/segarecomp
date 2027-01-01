# Sega CD: playing in the viewer and in the launcher

What works, what does not, and how to get a game into the launcher. Design: [ADR 0204](../decisions/0204-seg-078-sega-cd-interactive-viewer-and-launcher-integration.md);
machine contract: [sega-cd-machine-contract.md](../architecture/sega-cd-machine-contract.md); developer procedure:
[platforms/sega-cd/README.md](../../platforms/sega-cd/README.md).

## Status in one paragraph

Segarecomp can run a **generated-native Sega CD program** (a program compiled ahead of time from your own disc and BIOS image, or from the disc alone with the experimental [Segarecomp firmware](#playing-without-a-bios-experimental)) in the same window as Genesis and Master System games, with live CD music (CD-DA), a deterministic
stream of the console's **PCM sound effects** (RF5C164) and the **FM and PSG** sound the main-side Z80 driver produces, all mixed on one timeline and delivered to the audio device. The CD-DA/PCM mix is checked against an independent reference
where one exists; the FM/PSG output is **not reference-checked, not verified by listening, and its level against CD-DA/PCM is not established**.
Two titles are recorded in the [compatibility ledger](compatibility-ledger.json): **Sonic CD (USA)** and **Earthworm Jim Special Edition** were each **completed by the maintainer** (Sonic CD including its special stages).
These are **maintainer-reported** playthroughs: the build mode, exact image identity, revision and save workflow were not recorded, and no session recording or independent replay exists, so they are not an independently validated full-game claim.
The automated evidence is separate and narrower: Sonic CD's boot, title, START presses, first level, timed input, special-stage attract demo and intro are checked frame for frame against an independent reference at pre-registered checkpoints
(checkpoint evidence, **not** a complete-compatibility claim), and Earthworm Jim has a deterministic scripted START-then-RIGHT route of 20,000 frames without a stop (no reference emulator).
**The internal backup RAM persists** between sessions (v0.7.0). The viewer's widescreen Level 2/3 applies to Sega CD but is always Partial (released since v0.8.0).
**Segarecomp can build a program for you from your own BIOS and disc** (the launcher's *Build*, experimental; ADR 0205; a BIOS is not needed for a Japanese, US or European disc, see [below](#playing-without-a-bios-experimental)): it discovers by itself which disc
spans the console loads into RAM and executes, and compiles them. It can run only the code its build proved to come from the disc (anything else stops with a
typed stop such as `entry_not_compiled`), so coverage of a given title is partial until the obstacles listed below are removed. A program built elsewhere with
the developer procedure can still be imported. Everything is yours: the BIOS, the disc and the program are referenced
by path, never copied, never uploaded and never part of a release.

## In the launcher

A disc may also be a **.chd** (as `chdman createcd` makes it; Zstandard-compressed and parent images are refused). It is unpacked once, to the
size of the original CD image (up to about 750 MB), and everything works on that copy. The file name is part of the disc's identity: keep the
dump's name, or a mod made for that dump will not match.

1. **Add game** takes a Sega CD disc like any other game: choose or drop the disc's **.cue** file (the track files must be in the same folder). The file waits in
   the **review** (nothing is added yet) with the disc's verdict: how many tracks and which files were found, or which track files are missing (named, never a
   path), or - for a layout outside what Segarecomp reads - the product's own typed reason and what to do. The disc is checked by the project's one CUE parser:
   `FILE "name" BINARY`, tracks `MODE1/2048`, `MODE1/2352` or `AUDIO`, every file beside the CUE, at most eight files, and a Sega CD boot header on track 1.
   Then the review shows what the game runs with: **your own BIOS image** (a file chooser; Segarecomp neither includes nor downloads one) or, for a Japanese, US or European disc, the
   **Segarecomp firmware** (no BIOS; experimental and not generally compatible; never preselected). **Add & prepare** adds the game and builds a
   playable program on this computer (one build at a time, cancellable); **Add only** keeps it in the library to prepare later. A prebuilt program built with the
   developer procedure is attached afterwards: **Game > Advanced > Program > Import / Replace** (or the More menu), and **Verify** re-checks it. Sega CD support
   is experimental: a successful preparation does not mean the whole game is playable.
   (Headless: `Segarecomp --sega-cd ...` is unchanged.)
2. The launcher stores only paths, sizes and SHA-256 values. It measures the CUE (and the BIOS, when the game uses one), runs `<program> --describe`, compares the program's claims with
   your files and checks every disc file the program names. States you can see:

   | State | Meaning |
   | --- | --- |
   | Inputs not configured | the BIOS or the disc is missing or moved (Locate...) |
   | No program yet (can be built) | nothing to run yet; choose **Build**, or import a verified program |
   | Headless-only build | the program has no viewer; rebuild it with `--viewer` |
   | Stale program | the file changed since it was verified, it speaks another runtime contract (older build), or its Segarecomp firmware does not fit this version or does not add up |
   | Mismatched | the program was built for another BIOS, for the Segarecomp firmware instead of a BIOS (or the reverse) or for another disc, or a file changed |
   | Ready to play | the BIOS (when one is used), the disc files and the program match each other |
   | Running | the viewer is open |
   | Typed execution stop | the program stopped on a documented condition (the class is shown) |

3. **Play** opens the viewer. Keys: arrows = D-pad, Z/X/C = A/B/C, Return = Start, and on a six-button pad A/S/D = X/Y/Z, Q = Mode (change them in the viewer's pause menu, shared with Genesis);
   Esc or the gamepad's Back button opens the pause menu; **F6** holds the machine, **F9** steps one frame while held (F7 is the rewind key on every console; **F5** / **F8** quick save / quick load, five more slots in the pause menu: see [save-states.md](save-states.md)). Closing the window returns to the
   launcher (a clean end).
4. **Record this session** (the game page, Game settings) writes a small text script of your button presses at exact frame boundaries. **Replay** plays it back in the
   viewer; **No window** replays it as fast as possible and reports the result. A replay reproduces the run exactly. The recording is written when the viewer closes (a crash loses it); sessions you do not record have no length limit, a recording is limited to about 2,000 button changes. "No window" stops by itself two seconds of game time after the last recorded button change.

5. **Mods** (experimental): the game page's Mods tab installs, prepares and plays `.segapatch` mods made for this exact disc, each with its own program, save data, states and
   recordings. See [Sega CD mods in the launcher](sega-cd-mods.md#in-the-launcher).

## Playing without a BIOS (experimental)

A Japanese, US or European disc can be added, prepared and played with **no BIOS file**. The program is then built with the **Segarecomp firmware**, the project's own replacement for the
console's BIOS services ([ADR 0366](../decisions/0366-sega-cd-native-c-firmware.md), [ADR 0367](../decisions/0367-sega-cd-file-first-boot-area-and-assertions.md)). It contains
no BIOS code and nothing is downloaded.

1. **Add game**: choose or drop the disc's `.cue`, then press **Use** on the *Segarecomp firmware (no BIOS; experimental, not generally compatible)* row. It is never
   preselected, also when no BIOS is remembered: nothing is added until you choose it or a BIOS of your own. **Choose BIOS...** switches to your own image. The choice is
   shown before anything is added and never changes by itself.
2. **Add & prepare**, then **Play**, as for any other Sega CD game.

Without a window: `Segarecomp --sega-cd --firmware native --cue disc.cue --build` (`--firmware native` and `--bios` are exclusive).

What to know:

* **Experimental, not generally compatible.** It is not the default and not a replacement for your BIOS image: a game that works with your BIOS may stop or not start with it. A successful preparation does not mean the whole game is playable. A firmware service that is not implemented stops the program with a typed stop
  (`firmware_fault`) instead of guessing.
* **Regions.** The disc's own header picks the Japanese, US or European profile (Europe with PAL timing; ADR 0371). A disc whose header names no region
  (`firmware_region_unrecognized`) needs your own BIOS image: nothing is assumed. The profiles are checked against original firmware to different depths, and some differences are
  known ([reference conformance](../testing/sega-cd-native-firmware-reference.md)). The Japanese profiles are the least checked: the services the disc's sub program calls could not
  be compared with a Japanese original. Commercial games have been run with US discs only.
* **Mods only when the package says so.** A mod works with the Segarecomp firmware only if its package declares support for it ([Sega CD mods](sega-cd-mods.md)); otherwise
  add the same disc with your BIOS.
* **Not every title works.** Discs that need code written at run time, or hardware behaviour not modelled yet, stop with a typed stop, with or without your BIOS.
* **Not provided:** the console's boot animation, memory manager and CD player screens, changing discs while running, and undocumented firmware calls (each stops with its own
  diagnostic).
* **Another game than the same disc with a BIOS.** Both can be in the library, each with its own program, saves, states and recordings. A program built for one is refused
  for the other (*Mismatched*).
* **Six-button pads work here, too** (Controls > **Controller type**), in games that read X, Y, Z and Mode from the controller port. The firmware's own pad call has room for the other eight buttons only. **Update** an installed game once.
* **The firmware is inside the program.** The launcher checks what the program states about it. A program with another firmware version plays as before and is labelled *Playable (older firmware)*;
  **Rebuild** updates it: your in-game saves stay, save states made with the old version will not load afterwards. A program whose firmware has another interface, or is for another console
  profile than the disc's, is refused until you rebuild it (`program_firmware_stale`), and so is one whose statement does not add up (`program_firmware_invalid`).
* A library that holds such a game is written as schema 5: an earlier release opens it read-only instead of dropping the game.

## Moving saves between the BIOS and the native version

The same disc can be in the library twice: with your BIOS and with the Segarecomp firmware (or with two different BIOS images). Each version has its own saves, and both use the
console's own backup RAM format, so the **in-game saves** can be copied from one to the other, in both directions:

* on the game's page, **Advanced**, under *Save data*: **Copy saves from the ... version**, when another version of the disc has saves;
* right after you add a version of a disc whose other version has saves (a preparation you asked for waits for your answer).

The launcher lists the files first and copies only when you confirm. What to expect:

* A [backup RAM cartridge](#backup-ram-cartridge) with data moves with them, as a whole file and under the same rules: another cartridge with data is replaced only when you confirm it and is kept first as
  `ram-cartridge.kept-1.bin`; an empty one is never copied over anything. It is turned on for the receiving game if it was on in the other. Without a window it is reported on a second line,
  `cartridge=imported|unchanged|refused reason=<code>`.
* The whole 8 KiB backup RAM is copied as it is. Saves are not merged. The version they come from is only read, never changed.
* A game without saves of its own receives them directly. A game that has saves (or backup RAM that is unformatted or damaged) is replaced only when you confirm it, and its old backup RAM is
  kept first in the game's folder as `backup-ram.kept-1.bin`, then `-2` and so on. A kept file is never overwritten or cleaned up; to return to it, close the game and copy it over `backup-ram.bin`.
* Backup RAM that is missing, unformatted, empty, not exactly 8 KiB, or whose directory contradicts itself is not copied.
* **Save states, rewind data and recordings do not move.** They belong to the firmware they were made with. Mods keep their own saves, too: only the original game's are copied.
* Neither version may be running, building or being checked, and no other Segarecomp may be open on the same data.

Without a window: `Segarecomp --sega-cd --firmware native --cue disc.cue --import-saves-from bios` (or `--bios ... --cue ... --import-saves-from native`). The first options name the game that receives
the saves; nothing is run. `--replace-saves` confirms a replacement. It prints one result line, `saves=imported|unchanged|refused reason=<code> files=<n> from=<entry> [kept=<file>]`, and exits with 0
when the saves were copied or were already the same, and 5 when it refused.

## Remembered BIOS (local profiles)

When a BIOS is used to add a game, the launcher remembers it so the next disc does not ask again - as a **reference, never as trust**. The store is a small JSON file
in the library folder, `sega-cd-bios.json` (written atomically through a temporary file and one rename, like the library and settings files):

```json
{ "schema": 1, "profiles": [ { "sha256": "<64 hex>", "size": 131072, "region": "USA", "path": "<where the file was>", "verified_at": 1700000000 } ] }
```

The key is the verified identity (SHA-256 of the whole file, at most 128 KiB); `region` is only what the image's own header declares (`USA`, `Japan`, `Europe`, or
absent when the header says nothing usable - it is never inferred from a file name); `path` is where the file was. Nothing else is stored: no trust flag, no content.
A missing, damaged or newer-schema file reads as "no remembered BIOS"; unknown members are ignored; an older release ignores the file (no existing file changes).
Rules at every use (the review, Add, and the game's later checks):

* The file is **measured again** at its remembered location. Missing (moved or removed), unreadable, too large, or different content (**changed**) is an explicit
  state with its next action: **Locate...** (the chosen file must be exactly that BIOS - the same SHA-256 - and the profile then follows it) or **Choose another
  BIOS...**. A profile is never used because it was once verified.
* One verified BIOS whose header region does not contradict the disc's is offered as the choice. **Several** verified BIOS, or one whose region contradicts the disc, are
  never chosen for the user: each is listed with its state and **Use**.
* The BIOS is measured once more when **Add** runs; a file that changed between choosing and adding is refused and the row asks again.
* A Sega CD game's identity is its BIOS (or the Segarecomp firmware choice) and CUE digests: the same disc with another BIOS, or without one, is another game. A game's saves, recordings and states live in the game's folder and are never touched by
  adding, preparing, replacing a program or removing a profile.

## Building a program (Build)

**Prepare** (the game page, or `Segarecomp --sega-cd --bios ... --cue ... --build` without a window; `--firmware native` takes the place of `--bios ...`) runs `segarecomp sega-cd build` with the compiler bundled in the
release. Several minutes the first time (a real disc compiles tens of millions of lines of generated C; later builds reuse the compiled objects), cancellable
at any time (the whole tool tree is stopped and the attempt's files are removed; an earlier finished build is kept). The built program is then verified like an
imported one (it must state that it was built for exactly your disc and your BIOS or the Segarecomp firmware). A Sega CD build uses the launcher's one build flow: it joins the same queue as every
other game (one build at a time), shows its stages as chips (generate, compile, link, discovery pass, confirm, viewer) with a live log, **Cancel** sits where a native build's does, and a previous successful program is kept when a build fails or is cancelled (the new program is bound to the game only after it is verified against your BIOS and disc).

### What a finished build says

A produced program is not a successful one. The build ends with one of these, on the game's page (after Prepare), in the build summary and, headless, as `build_outcome=<class> [stop=<class>]`:

| Outcome (`status.json` `outcome.class`) | What it means | What you see |
|---|---|---|
| `executable_qualified` | the build's bounded start-up run (no controller input, an instruction budget) finished without a stop; it says nothing about what lies beyond it | the run finished without a stop, which does not show the game is playable |
| `executable_unresolved_frontier` | a program was made but that run stopped (code the build could not resolve, a missing device behaviour, a firmware fault...); the same stop reproduced on a second run is still a stop | the stop class, and that the game is expected to stop there |
| `executable_qualification_unavailable` | the delivered program was not itself run (a mod program linked after the build's runs) | nothing is known about how far it gets |
| `build_failed` | no program | the failed stage |

A program you imported, or one built by an earlier release, records no outcome and nothing is claimed. The program can be played in every case that produced one.

### Build modes

The game page (Game settings) offers three modes (one at a time; the choice is stored per game and applies at the **next** Build). **File-first is the default**
([ADR 0363](../decisions/0363-sega-cd-file-first-default-and-disc-overlays.md)), for the original game and for mods:

| Mode | What it compiles | Use it when |
|---|---|---|
| **Compatibility** | the code the build's own no-input run reaches, plus the disc spans that run proves | you want the narrowest, long-established behaviour |
| **File-first (structural)** (default) | Compatibility's code **and** the structurally supported instructions of the eligible files of the disc's ISO9660 volume, before the game runs | a title stops at `entry_not_compiled` after a menu choice, a START press or another transition the build never took |
| **Optimized (experimental)** | a frozen model proposes which code to compile; it can omit code the game needs | experiments only |

File-first is the product's `--file-first structural`; headless: `Segarecomp --sega-cd --bios ... --cue ... --build` (the saved choice, else File-first;
`--file-first structural` or `--aot-policy compatibility|optimized` state a choice; File-first and Optimized are exclusive, as in the product CLI). It reports `build_mode_requested`, `build_mode_effective` and `file_first_inventory=complete|incomplete`.
Files that are oversize, duplicated or without code structure are not compiled, so the inventory is often reported **incomplete**: code outside it still stops at
an uncompiled entry. Compiled bodies are bound to the game only when the bytes the game itself loads match the disc file exactly (dynamic verified binding);
nothing is decoded, compiled or guessed at run time. A disc without a readable ISO9660 volume cannot be inventoried: a game whose mode you never chose is then
built as Compatibility, and the build summary and page say so (the product's `--file-first auto`); if you chose File-first yourself the build fails with that
reason and nothing is substituted. File-first does **not** add sound and does not guarantee a complete game; code that is generated,
decompressed or transformed at run time stays unsupported.

The page shows the **selected** mode and, separately, how the **current program was built** (read from the build's structured result; a program you imported, or built
by an earlier release, shows "not recorded" - nothing is invented). Changing the selection never changes an existing program: **Build** again to apply it. A library
from an earlier release is not rebuilt: its programs keep playing and are labelled with how they were built. That release did not record an explicit
Compatibility choice, so a game without a stored choice takes File-first at its next Build. When a
program built with Compatibility ends at an uncompiled entry, the page offers *Rebuild with File-first*.

How it works, in one paragraph: the build runs the console from reset (a new console's empty backup RAM, **no controller input**) and watches which code the CPUs
execute. When a CPU stops at code in RAM that the build has not compiled, the build asks which part of your disc that RAM is a byte-for-byte copy of, among
only the disc blocks the console itself read (so a coincidental match elsewhere on the disc is never used); an unambiguous, long enough match becomes an
executable region of the program and the pass repeats. Code that is **generated, decompressed or modified at run time**, or that matches the disc in more than one
place, is refused with a reason and never guessed: the build finishes, says where the program stops, and the program ends with a typed stop at that point.
In Compatibility mode no button is pressed, so a title that waits for START is covered up to its first menu and code behind input the build never saw stops with
`entry_not_compiled`; File-first can precompile eligible disc files that code lives in.

## What "verified" does and does not mean

Verified: the CUE file (and the BIOS, when the game uses one) is the one the game was added with; the program file is unchanged since import; the program states that it was built
for exactly this BIOS (or the Segarecomp firmware) and these disc files, and each of those files has the stated size and SHA-256; it is a viewer build of the runtime contract this
launcher speaks. **Not verified**: that the program is a faithful translation of the disc (nothing signs it) - the launcher only runs programs you chose.

## Backup RAM cartridge

Some games can save to a backup RAM cartridge as well as to the console's own 8 KiB. It is **off** until you turn it on: the game's page, **Advanced**, the row **Backup RAM cartridge**, **Turn on**. It applies the next time the
game starts, to the game and its mods.

* Segarecomp creates a formatted, empty 128 KiB cartridge for the game the first time: `ram-cartridge.bin` in the game's folder, beside `backup-ram.bin`. You can put the cartridge file of another program there instead, when it is
  the plain memory of 16, 32, 64, 128, 256 or 512 KiB. A file of any other size is reported and never changed.
* It is your save data: stored only when the game ends cleanly, with the previous contents kept as `ram-cartridge.bin.prev`, never touched by a cleanup, a new preparation or the removal of the game.
* Turning it off leaves the file where it is. A save state opens only with the setting it was made with. A recording made with the cartridge on starts with an empty cartridge of the same size (your saves are not in the recording and are not changed), and its replay gets the same; recordings made without one, including all older ones, replay without one. A game prepared before this has to be prepared again to record with the cartridge on.
* A game prepared by an earlier release has to be prepared again before it can use one.
* Whether and how a game uses the cartridge is the game's own matter; no commercial game was tried.

Headless, the generated program takes `--ram-cartridge <file>` and `--ram-cartridge-out <file>` (the contents after the run), and `segarecomp sega-cd build` takes `--ram-cartridge <file>` for its build runs
([ADR 0372](../decisions/0372-sega-cd-external-backup-ram-cartridge.md)).

## Not supported

* **Without a BIOS:** discs with no recognized region, and mods that do not declare support (see [Playing without a BIOS](#playing-without-a-bios-experimental)).
* **Audio validation:** the main-side Z80 driver executes and the shared YM2612/PSG are mixed in since SEG-115 (ADR 0259), but that output is not reference-checked, not verified by listening, its level against CD-DA/PCM is not established, and it trails the other sources by two output frames. The RF5C164 PCM output is a deterministic 44.1 kHz zero-order-hold conversion, not a model of the analog output stage. CD-DA tracks other than 2,352-byte BIN audio (compressed or WAV-backed tracks) are not supported.
* **Saves:** the **internal** backup RAM (8 KiB per game) is persisted, stored by the launcher as protected user data (ADR 0252), and so is an optional backup RAM cartridge (see "Backup RAM cartridge"). Whether a given title's own save workflow works end to end is not claimed.
* **Complete compilation of every title:** code that is generated or decompressed at run time, code reached only after input the build never saw, computed jump destinations the build never observed and any code region a program's build did not admit stop with a typed stop. Automatic discovery and File-first compilation are bounded by what the build observed and by ISO9660 files of at most 512 KiB each.
* Player 2 input in the Sega CD viewer; other titles' compatibility.
