# Mod projects and `.segapatch` schema 3 (developer preview)

`segarecomp mod` creates, checks and packs a **mod project**: a folder with a `mod.toml` and the source files it names. It never runs a mod, never downloads anything and never accepts a build script or compiler flag. Schema 1/2 patch packages keep working through `segarecomp patch` exactly as before.
The normative contracts are [schema 3](../architecture/segapatch-schema-3.md), [adapters](../architecture/mod-platform-adapters.md), [ABI 2](../architecture/native-sdk-abi-2.md) and [audio](../architecture/modding-audio-architecture.md); the decisions are in ADR 0288. What a platform supports today is in the [support matrix](mod-support-matrix.md).

```text
segarecomp mod init <dir> --platform <genesis|master-system|sega-cd> --id <id> [--template <c11-provider|luau|rom-edit>] [--rom-sha256 <hex>]
                                                                                   create mod.toml and an example Luau file (templates below)
segarecomp mod check <dir>                                                         validate the project exactly as a package would be
segarecomp mod pack <dir> --out <package.segapatch>                                the deterministic package, no compiler
segarecomp mod build <dir> --out <package.segapatch> [--cc <compiler> --sdk-dir <platforms-dir>]   the same package, after compiling the native units
segarecomp mod install <package.segapatch> --rom <original> --library <dir> [--approve <package-identity>]
segarecomp mod variant --library <dir> --identity <package-identity> --rom <original> [--cc <compiler> --sdk-dir <platforms-dir>]
segarecomp mod set <check|apply|save|show|variant> ...                             ordered mod sets: see [mod sets](mod-sets.md)
segarecomp mod inspect [--json] [<dir|package.segapatch>]                          without an argument: every platform adapter and its capability support
segarecomp mod convert-audio <file.wav> --out <file.u8>                            the deterministic reference PCM conversion (u8-mono)
segarecomp mod api [--declarations]                                                the Luau API list (JSON) or its generated `.d.luau` declarations
segarecomp mod diff-run <dir|package> --rom <original> --cc <compiler> --sdk-dir <platforms-dir> --frames <n> --budget <instructions> --timeout <seconds> [--input <pad-script>] [--ram <offset:length>]... [--code <offset:length|@symbol[+0xN]:length>]... [--first <frame>] [--audio] [--aggregate]
                                                                                   Vanilla versus Modded, bounded: the first divergence, the changed guest bytes (gameplay example page)
segarecomp mod test <dir> --rom <original> --cc <compiler> --sdk-dir <platforms-dir> [--scenario <name>]   the project's tests.toml scenarios, each bounded by its own budget and timeout
segarecomp mod session <dir|package.segapatch> --rom <image> [--frames <n>] [--bmp <file>]   DIAGNOSTIC: run a Luau-only package in the synthetic fixture session (not the Genesis machine)
```

What stays stable across versions is set out in the [stability policy](sdk-stability.md). Every command prints one JSON object. A refusal is `{"ok":false,"class":"E_...","error":"..."}`; the **class** is stable, the text is not.

## Workflow: init, check, pack, install, approve, variant

```text
segarecomp mod init demo --platform genesis --id demo --template c11-provider --rom-sha256 <sha256 of your original image>
segarecomp mod check demo
segarecomp mod build demo --out demo.segapatch --cc cc --sdk-dir <platforms-dir>     (or `pack`, which does not compile)
segarecomp mod install demo.segapatch --rom <original image> --library <dir> --approve <package_identity>
segarecomp mod variant --library <dir> --identity <package_identity> --rom <original image> --cc cc --sdk-dir <platforms-dir>
```

* **Templates** (`init --template`): `c11-provider` (Genesis; a minimal ABI 2 provider that touches no guest state), `luau` (a restricted-API starter: on Genesis the HUD example script plus `types/segarecomp.d.luau`, `.luaurc` and `.vscode/settings.json` for editors, on other platforms a log-only script; see [Luau scripting](luau-scripting.md)) and `rom-edit` (a commented `edits/main.edits` declared as a `rom-edit-set` source). Without `--rom-sha256` the revision digest is zeros and must be replaced.
* **Before you publish, replace the template's placeholders** in `mod.toml`: `init` writes `license = "CC0-1.0"` (a real licence grant, so keep it only if you mean it), and the C11 template writes `author = "you"`. Both are recorded in the package. The public catalog accepts only `MIT` or `MPL-2.0` for schema 3 packages.
* The C11 template declares only its native source, and creates no `tests.toml`: write one ([`tests.toml`](gameplay-example.md#teststoml)) before `mod test`.
* **`pack` and `build`** produce byte-identical packages from the same project, independent of working directory or location; `build` additionally compiles the native units with the host's strict C11 flags.
* **`install`** verifies the package against the exact original image (one of the declared revisions) and copies the verified bytes to `<library>/mods/<identity>.segapatch`. It prints `approval_kind` (`none` for data-only, `consent` for Luau-only, `native` for native and mixed packages) and the install sheet text of the package's trust class. `--approve` records the approval of that exact identity; it is required before a package with native code can be turned into a variant and never transfers to another identity (`E_APPROVAL_MISMATCH`, `E_NOT_APPROVED`).
* **`variant`** computes the single-mod variant key from the original image digest, the effective image digest (the `bps-image` target, else the original), the package identity, the digest of the native and Luau sources, the ABI, the capabilities and (for a package with Luau) the digest of the trusted compiler's bytecode, and prints those components. The compiled Luau is stored with the variant and verified against that digest before every reuse; a modified, truncated or missing artifact is rebuilt from source, never loaded. Equal inputs report `"cache":"hit"`; otherwise `"cache":"miss"` with `reasons` naming the components that changed against the previous build of that mod on that image (`no_previous_build` for the first). A build that fails (for example a broken C11 unit, `E_COMPILE_FAILED`) publishes nothing: earlier variants, the original image, Vanilla builds and saves are never written. Only `<library>/cache/variants` is ever created or changed.

`mod variant` validates, compiles (compile-only) and caches a variant *record*: it is **not** the executable and does not use the launcher's game build cache. The program that runs a mod is built by `segarecomp build` ([linking a native package](#linking-a-native-abi-2-package-into-a-program-seg-138-t011-adr-0305); [Luau scripting](luau-scripting.md)). Schema 1/2 patches in the launcher keep their own identity and saves unchanged.

## Seeing the mod of a headless program

A headless Genesis program built with a scheduled mod (Luau or native ABI 2) starts, drives and reports its mod **only during a frame capture**. A plain `game --instruction-budget N` run is the game **without** the mod; it says so with a `MOD_NOT_STARTED` line on stderr. The supported ways to check a mod are `mod test` and `mod diff-run`, which set the capture up themselves. To run the built program by hand, name a new, empty folder and both frame variables:

```sh
mkdir capture
SEGARECOMP_CAPTURE_DIR="$PWD/capture" SEGARECOMP_CAPTURE_FIRST=1 SEGARECOMP_CAPTURE_COUNT=16 \
  timeout 120 <build folder>/game --instruction-budget 4000000      # always a finite budget and a timeout
```

Expect `MOD_LOADED` and `MOD_SUMMARY` (`"faulted":false`) on stderr. The run **exits 1** when the requested frames were captured and the program was then stopped: that is the capture's normal status, not a failure. A scripted pad is `SEGARECOMP_PAD_SCRIPT="<frame>:<player>:<mask>,..."`. The played (SDL3) program runs its mod without any of this. The Master System and Sega CD headless programs start their mods in their ordinary bounded runs.

## Modding with a published release (v0.14.0, v0.13.0, v0.12.0, v0.11.0, v0.10.0 and v0.9.1)

v0.14.0 (2026-12-28), v0.13.0 (2026-12-23), v0.12.0 (2026-12-09), v0.11.0 (2026-12-07) and v0.10.0 (2026-12-02) contain every fix listed below, and the public first-mod tutorial passes with the Linux archive's CLI of each. The notes after the next paragraph were written for **v0.9.1**, which has the **Genesis** mod commands only. Checked on **Linux only** (2026-12-01):

* The CLI is `Segarecomp/bin/segarecomp` in the archive; `--sdk-dir` is `Segarecomp/runtime/platforms`.
* `mod test` and a program build need a C compiler **of your own** (`--cc cc`). Passing the bundled Zig to `mod test --cc` fails (`E_BUILD_FAILED`); the `mod` commands take no extra compiler arguments.
* The archive does **not** contain the SDK examples or their fixture scripts: take them from the `v0.9.1` source tag (`platforms/genesis/sdk/examples/`).
* v0.9.1 predates the fixes on `main`, including the two above: its C11 template also declares a Luau source (remove that `[[source]]` block before building a program), and it prints no `MOD_NOT_STARTED` line.

The step-by-step tutorial is on the public site ([first mod](https://marinocg.github.io/segarecomp-patches/modding/first-mod/)). It uses a CLI built from a pinned `main` revision, not the release.

## `mod.toml`

A closed TOML subset: tables, arrays of tables, strings, non-negative integers and single-line string arrays. Unknown tables or keys are errors; there is no key for a command, URL, flag or absolute path.

| Table | Keys |
| --- | --- |
| `[mod]` | `id`, `version` (`MAJOR.MINOR.PATCH`), `name`, `author` (required with native sources), `license` (required with audio assets), `purpose` |
| `[target]` | `platform` (mandatory, never guessed), `kind` (optional, must match the platform), `disc_identity` (Sega CD, see [Sega CD disc mods](#sega-cd-disc-mods); Saturn, see [Saturn mods](saturn-mods.md)) |
| `[[target.revision]]` | `label`, `sha256` (the exact original image), `mapper` (Master System: `sega` or `rom_only`, declared never inferred); repeat per supported revision (1 to 16) |
| `[capabilities]` | `required`, `optional` (names from `mod inspect --json`) |
| `[abi]` | `native = 2` (required with native sources) |
| `[state]`, `[limits]`, `[presentation]` | `schema`; `luau_memory_bytes`, `luau_budget_units`; `widescreen`, `side_style`, and the viewer options below |
| `[build]` | `header_repair` = `genesis-checksum` (Genesis) \| `sms-checksum` (Master System) \| `none` (ADR 0293, 0324; absent = repair only a verifying original that the build changed) |
| `[geometry]`, `[[scene]]` | `aspect_max` (and optional `aspect_min`, default `"4:3"`): the aspect range the package claims, `N:M` inside 4:3 to 32:9; one `[[scene]]` per named scene with `id` (token) and `components` (`actors`, `hud`, `scenery`). A scene needs `aspect_max`. A claim the viewer checks per frame, never a grant; part of the package identity (ADR 0302). `scenes = []` alone stays accepted and claims nothing |
| `[[source]]` | `kind` (`native-c11`, `luau-source`, `asset`, `bps-image`, `rom-edit-set`, `guest-code`, `guest-asm`), `path` (project-relative: lower-case, at most 3 segments, no `..`), plus kind fields (`target_sha256`, `cpu`, `asset_class`, audio fields, ...) |
| `[[dependency]]`, `[[incompatibility]]` | `id` (another mod), `version` (optional range such as `">=1.2.0 <2.0.0"`); checked against the chosen set, never resolved ([mod sets](mod-sets.md), ADR 0326) |
| `[[memory]]` | `revision` (a declared label; absent = every revision), `space` (`m68k.work_ram`; Master System: `z80.work_ram`, or read-only `z80.cart_ram` on a `sega`-mapper revision, or `z80.rom` (native, `render` only, ADR 0357), [guide](master-system-mods.md)), `offset`, `length` (decimal), `access` (`read`, `write` or `read-write`, backed by the matching `memory.*` capability). The ONLY guest memory a scheduled mod may touch; part of the package identity ([gameplay example](gameplay-example.md), ADR 0300) |
| `[[symbol]]` | `name` (token), `revision` (a declared label), `address` (string `"0x..."`, below `0x01000000`), `provenance` (`manual`, `verified`, `imported-hint`); one per (name, revision). Only `verified` entries may be an edit site |
| `[[audio.mapping]]`, `[[audio.mapping.value]]` | declared audio mappings: [audio architecture](../architecture/modding-audio-architecture.md) sections 5, 9 and 10 (the audio API on every platform: [audio mods](audio-mods.md); the Genesis sound-mod workflow: [Genesis sound mods](genesis-sound-mods.md)) |

### Viewer options

`[presentation]` can also choose the viewer options the game starts with, so nobody has to find them in the menu (ADR 0381). All are optional:

| Key | Values |
| --- | --- |
| `renderer` | `software`, `hardware` (Saturn; what a mod that changes the drawing needs) |
| `dither_blending` | `off`, `checkerboard`, `lines` (checkerboard and stripes) |
| `processor_speed` | `original`, `117`, `140`, `175`, `233` (percent) |
| `smooth_motion` | `off`, `display`, `90`, `120`, `144`, `165`, `240`, `360`, `480` (pictures per second) |
| `stereo_3d` | `off`, `red_cyan`, `green_magenta` (needs coloured glasses) |
| `volume_3d` | `off`, `subtle`, `strong`, `extreme` |

```toml
[presentation]
widescreen = "enhanced_gameplay"
dither_blending = "lines"
```

An option the package does not state stays the player's own setting. The player can change every option in the menu; the change is saved for this package and wins from then on. The launcher hands the options over, so a program started without it uses the player's settings. A CLI or launcher older than this refuses a package that states one.

The manifest is derived only from these fields and the bytes of the named files, so two loads of the same project on different machines, folders or working directories produce byte-identical packages.

## ROM edits and symbols

A `rom-edit-set` source is a text file, one edit per line (`#` comments and blank lines allowed):

```text
# <revision|*> <type> <site> <expected> <value>      (comments only on their own lines)
# 16-bit in the platform's byte order (Genesis: big-endian, Master System: little-endian)
rev-a u16 0x00000200 0x1234 0x5678
# explicit little-endian; the site is the verified symbol "title" plus 4
rev-a u32le @title+0x4 0x00000001 0x00000002
rev-b bytes 0x00000300 aabbcc ddeeff
# every declared revision, asserted against each
* u8 0x00000010 0x00 0x01
```

`expected` is checked against the exact original image before `value` replaces it; a mismatch, an overlap within one revision, an unverified symbol or an edit beyond the image refuses the build and writes nothing. Revisions resolve independently. Integers are `0x` plus exactly `2 x width` lower-case hex digits. Details and stable classes: ADR [0290](../decisions/0290-typed-rom-edits-and-revision-symbols.md).

```sh
segarecomp mod check <dir>                                            # syntax, count, symbols, overlap for every revision
segarecomp mod apply <dir|package.segapatch> --rom <original-image> --out <edited-image>   # one revision, selected by the image digest
segarecomp mod import-hints <dir> --revision <label> --from <symbols.csv>                 # imported-hint entries only
```

A package may combine a `rom-edit-set` with `native-c11` sources (an ABI 2 provider): the build, the launcher and the program use the VERIFIED EDITED image as the one the provider runs over (the program's ROM is the effective image; the manifest's revisions, memory ranges and function hooks are resolved against the original image), the package identity and the effective image digest give it its own build cache entry and its own saves, and a save made under another variant is refused. `tests/launcher_schema3_flow_test.py` proves install, approval, selection, build, tamper refusal and Vanilla's integrity for such a package on a fabricated image. Nothing mutates the ROM at run time: the edit is applied once, by the build, with the original values asserted.

Symbols (`[[symbol]]`) name a location per revision: `@name` or `@name+0xN` in a site resolves to that revision's `verified` address. `manual` and `imported-hint` entries are recorded in the package and printed by `mod inspect` (`symbols` with `provenance`) but are refused as edit sites. Public symbol maps hold names only (lower-case tokens), never disassembly.

## Guest code injection, header repair and BPS (ADR 0292, ADR 0293)

A `guest-asm` source (`cpu = "m68k"` on Genesis, `"z80"` on Genesis or Master System) is assembled by a small in-tree assembler, lower-case, no includes or macros. Routines go into declared free ranges whose original bytes must equal the stated fill:

```
free * 0x00001000 0x00000100 0xff     ; revision (or *), start, length, expected original fill
org * 0x00001000                      ; a block at that image offset (Genesis Z80: `org * 0x1000 at 0x0100`)
entry:
  moveq #9,d1
  move.w d1,0xff0010                  ; absolute stores must be in work RAM
  jsr @helper                         ; a verified symbol of the revision
  rts
```

The emitted bytes are validated before an image exists: privileged/system instructions, `trap`, port I/O, `halt`, interrupt control, non-label branch targets, out-of-range branches and absolute stores outside RAM are refused with `E_GUEST_*` classes; overlapping blocks, free ranges and edits are `E_GUEST_COLLISION` (adjacent is fine); bank-switched Genesis mappers are `E_MAPPER_UNSUPPORTED`. The header checksum is repaired per the `[build]` declaration (`genesis-checksum` or, on Master System, `sms-checksum`; `none` opts out).

```sh
segarecomp mod apply <dir|package> --rom <original> --out <target>        # edits + injected code + header repair for that revision
segarecomp mod bps <dir|package> --rom <original> --out <patch.bps>       # deterministic BPS, proved by applying it back
                                                                          # --out must lie outside the project folder (E_OUTPUT_IS_INPUT)
segarecomp mod verify-bps <dir|package> --rom <original> --bps <patch.bps>  # refuses a corrupted or stale BPS
segarecomp mod pack <dir> --out <package> --rom <image-a> --rom <image-b> # round-trip verifies every named image first
```

## Master System: edits, Z80 injection and assets (ADR 0324)

A Master System revision is the exact image digest plus its declared mapper, which must fit the image (`rom_only`: 32 KiB; `sega`: 32 to 512 KiB, a power of two; `E_MAPPER_UNSUPPORTED`). Typed edits default to little-endian and their diagnostics name the bank and bank offset. `sms-checksum` rewrites only the `TMR SEGA` header checksum at `0x7FFA`.

On the `sega` mapper a `guest-asm` block stays inside one 16 KiB bank. The first 1 KiB runs at its offset; any other block runs through a mapper window with the same in-bank position:

```
free * 0x1c100 0x100 0xff
org * 0x1c100 at 0x8100     ; bank 7, executed through slot 2
entry:
  call @helper              ; a verified symbol (an image offset) in the same bank, or in the first 1 KiB
  ld (0xc001),a
  ret
```

A label or `@symbol` may name only the fixed first 1 KiB or, from a banked block, the same bank through the same window (`E_GUEST_BANK_REFERENCE`). A direct access through one (`ld hl,(@x)`) must fit, with all its bytes, in that region; on `rom_only`, in the 32 KiB cartridge or work RAM. A branch or call to an address outside the declared cartridge is refused. Numeric data addresses are yours to get right. A label used as a branch target must be followed by an instruction (`E_GUEST_BRANCH_TARGET`). The Z80 decoder then admits the routine (`E_GUEST_NOT_ADMITTED`): no `jp (hl)`, no instruction path that falls off a block or into data or padding, and no named branch into the middle of an injected instruction, into the rest of a free range or into RAM. This does not follow the stack or register-indirect stores: `push hl` / `ret` and a store through `hl` are not bounded. Making the game call the routine (for example with a typed edit of a `call` operand) and keeping its bank mapped there is the author's job.

A data-only Master System package builds into a distinct program with its own cartridge identity (a save state binds to that identity and the mod variant, so Vanilla refuses it):

```sh
segarecomp build --rom <original> --output <dir> --cc <compiler> --runtime-dir <platforms-dir>/master-system --data-package <package.segapatch> --data-identity <package_identity>
```

Asset replacement (tiles, palettes, text, tables) is a mod-owned adapter that turns declared `asset` sources into typed edits; the product ships no universal decoder. See the [asset replacement example](../../platforms/master-system/sdk/examples/asset-replace/README.md). The launcher installs Master System schema 3 packages (ADR 0364).

## Sega CD disc mods

A Sega CD mod edits **your own disc** into a new, separate image set; the originals are only read and nothing derived from them is ever packaged ([ADR 0328](../decisions/0328-sega-cd-disc-extent-edits-and-main-m68k-patching.md), [source contract](../architecture/sega-cd-mod-sources.md)). The package names the exact disc and the BIOS it needs:

```toml
[target]
platform = "sega-cd"
disc_identity = "<the identity `segarecomp sega-cd inspect --cue <disc.cue>` reports>"

[bios]                      # declared, never packaged
requirement = "digest"      # or: requirement = "class", class = "<a BIOS profile the runtime knows>"
sha256s = ["<sha256 of your BIOS image>"]
native_firmware = "supported"   # optional: the mod was also tested with the Segarecomp firmware (no BIOS image)

[[source]]
kind = "disc-extent-edit"
path = "disc/title-text.bin"   # your replacement bytes (or a BPS delta with replacement = "bps" and length = <n>)
target = 0                     # 0-based CUE FILE index
iso_file = "/DATA.BIN;1"       # optional: `start` is then an offset in this ISO9660 file; without it, in the CUE FILE
start = 4096
original_sha256 = "<sha256 of the original bytes of that range>"
```

Edits never change a file size, a track or the layout. Layout metadata cannot be edited (`E_DISC_METADATA`: the boot header identifier and IP/SP descriptors, ISO9660 volume descriptors, path tables and directories; a disc with a supplementary/Joliet volume cannot be edited yet); raw sector headers cannot be edited, and EDC/ECC bytes are not recomputed. Every digest is checked before anything is written.

```text
segarecomp mod apply <dir|package> --cue <original.cue> --out <new-dir> [--bios <image> | --firmware native]        # data edits only
segarecomp mod verify-disc <dir|package> --cue <original.cue> --patched <patched.cue>
segarecomp mod disc-build <dir|package> --cue <original.cue> (--bios <image> | --firmware native) --out <new-dir> --runtime-dir <source-root> --cc <compiler> --budget <instructions>
segarecomp mod disc-diff-run <build-dir> --cue <original.cue> (--bios <image> | --firmware native) --budget <instructions> --timeout <seconds>
```

`disc-diff-run` first checks that the CUE, the disc overlay and the BIOS are the ones the build recorded, and compares only runs that finished (`idle`) or used up their budget (`budget_exhausted`); a typed stop or a refused or failed run is an error (`E_DISC_RUN`), not a difference.

`disc-build` builds the original disc, checks your writes against what that build proved, patches a temporary copy of the disc and builds it as its own variant. The finished folder keeps **no patched disc**: `<new-dir>/disc-overlay.bin` holds only the changed bytes, and the patched program runs with your original disc plus that file (`--disc-dir <original folder> --disc-overlay <new-dir>/disc-overlay.bin`). Use `mod apply` if you want a patched copy (data edits only). Without `--file-first` both builds are File-first where the disc's files can be listed (`--file-first off` opts out; [ADR 0363](../decisions/0363-sega-cd-file-first-default-and-disc-overlays.md)). It accepts the host and machine options of `sega-cd build` (`--jobs`, `--cache-dir`, `--viewer`, `--backup-ram`, `--file-first` with `--file-first-max-bytes` / `--file-first-max-offsets`, ...) and passes them to both builds, never `--emit-arg` or an option that turns off a proof source.

### Patching main-CPU code

Only **main-M68K code that the build proved to be a copy of bytes on your disc** can be patched. Declare it: add `code_cpu = "main"` and `load_address = "0x..."` (where the program runs the first byte) to an edit, or inject a routine with a `guest-asm` source (`cpu = "m68k"`). In Sega CD assembly, `free` and `org` offsets are offsets in the user data of track 1, `org` needs `at <execution address>`, the revision is always `*`, and the free range must hold its declared fill on the original disc. A symbol used by injected code states `cpu = "main"` and `module = "boot"` or the ISO9660 path of its file.

```text
free * 0x14800 0x100 0x00
org * 0x14800 at 0x200800
  move.w #0xc0de,0xffc022
  rts
```

A code patch may also declare `code_cpu = "sub"` (ADR 0410). Everything else is refused with an exact class: `unsupported_code_class:sub_m68k` (a sub-code symbol in injected code, or a write over proven sub code that does not declare it), `:z80`, `:dynamic` (code made in RAM), `:not_disc_proven` (including code the bounded build did not reach), `:unrecognized_module`, `:layout_changing` and `:undeclared_code` (a plain edit over proven code). This is not multi-CPU modding: patching sub-CPU or Z80 code is not supported. The refusals cover what you declare and what the build proved. They are not a scan of your replacement bytes: a plain data edit of bytes the build never saw run is applied as data, and Z80 driver bytes on the disc cannot be identified at all.

### Sega CD sound

**Replace a CD-DA track** with your own recording ([ADR 0330](../decisions/0330-sega-cd-cdda-track-replacement-and-sound-data.md); experimental). The replacement has exactly the track's length: `sector_count` (from `segarecomp sega-cd inspect --cue <disc.cue>`) x 588 stereo frames, 75 sectors per second. Prepare a 44.1 kHz stereo 16-bit WAV of that length, then:

```text
segarecomp mod convert-audio my-song.wav --out audio/track02.cdda --format cdda   # the WAV's samples, unchanged; nothing is resampled, padded or trimmed
```

```toml
[mod]
license = "CC-BY-4.0"          # required: you may only package audio you are allowed to distribute

[[source]]
kind = "disc-track-replace"
path = "audio/track02.cdda"
target = 1                     # 0-based CUE FILE index that holds the track
track = 2
start = 0                      # byte offset of the track's INDEX 01 in that FILE: the track's `file_offset` in `sega-cd inspect`
original_sha256 = "<sha256 of the original track: sector_count x 2352 bytes from start>"
```

Only the track's own audio is written: its `INDEX 00` pregap, the other tracks and the CUE are untouched. A wrong disc or original track, another length and a data track are refused, and samples equal to the track you declare as the original are refused. `check`/`pack` have no disc, so with a false `original_sha256` they accept such a package (it still cannot be applied or built). None of this is a copyright check: do not package audio you may not distribute. A package holds the whole new track (about 10 MB per minute, at most 128 MiB per track and 512 MiB per package); a package above 32 MiB may hold only disc payloads.

**PCM sample banks and sound tables** are ordinary `disc-extent-edit` data edits of the bytes your program loads from the disc. You supply them in the format the program expects (RF5C164 wave RAM is sign-magnitude, bit 7 positive, `0xFF` = loop). Z80 sound-driver *code* is not supported, and the product cannot detect it inside a plain data edit. FM and PSG results are experimental (not checked against hardware). `mod disc-build` checks the edits and builds the patched disc.

## Native sources

`native-c11` sources (`.c` and `.h`, at most 64 files, 256 KiB each, 2 MiB total) may include only `<segarecomp_mod.h>`, the platform's own SDK header, `<stdint.h>`, `<stddef.h>` and package files by their package path. Anything else is refused. `mod build` compiles every `.c` unit in path order with
strict C11 flags the **host** owns (`-std=c11 -Wall -Wextra -pedantic -Werror`) and the SDK headers under `platforms/` (`--sdk-dir`). `mod build` also links all units into a throwaway probe to prove they resolve and export `segarecomp_mod_provider`. A checked package runs only in a program that `segarecomp build` links it into ([below](#linking-a-native-abi-2-package-into-a-program-seg-138-t011-adr-0305)). Luau sources are packaged as source only; `mod check`, `pack` and `build` first check them against the Luau API list (`E_LUAU_API`, `E_LUAU_CAPABILITY`, `E_LUAU_TYPE`, each as `<path>:<line>: <message>`), then `mod build` and `mod variant` compile them with the pinned trusted compiler (Luau 0.746) and fail with `E_LUAU_SYNTAX` on a syntax error, and the build prints the compiler and the bytecode digest (`"luau":{...}`). The bytecode is never packaged, and a package that carries bytecode is rejected (`E_LUAU_BYTECODE`). A Luau-only package runs inside a played Genesis program: `segarecomp build --luau-package` links it (and the launcher's executable cache builds it the same way; [Luau scripting](luau-scripting.md), ADR 0296). `mod session` is a separate diagnostic: a synthetic fixture session, not the Genesis machine (ADR 0295). Note that `mod variant` writes only the F03 metadata record, which is never the executable. Assets are stored as opaque, digest-listed payloads.

## Support today

Genesis is the supported adapter. Master System also supports data-only packages (typed edits, BPS, Z80 injection, assets; above) and scheduled Luau / C11 mods ([Master System mods](master-system-mods.md)). Saturn supports scheduled Luau / C11 mods with image assets, and edits of files on the disc ([Saturn mods](saturn-mods.md)). Sega CD supports verified disc data edits and main-CPU code patches ([Sega CD disc mods](#sega-cd-disc-mods)) and, experimentally, scheduled Luau or C11 runtime mods ([Sega CD mods](sega-cd-mods.md)). A package that needs a capability its platform lacks is refused (`E_CAPABILITY_UNSUPPORTED`). Commercial ROMs, discs, BIOS images and game audio never belong in a project that is committed or shared.

## Linking a native ABI 2 package into a program (SEG-138-T011, ADR 0305)

`segarecomp build --rom <original image> --output <dir> --native-package <pkg.segapatch> --native-identity <approved package identity> ...` compiles the package's `native-c11` units with the host-owned flags, links them with the one mod scheduler into the headless program, or into the played program with `--sdl3-include/--sdl3-lib`, and refuses a package that is not the approved identity (`NATIVE_IDENTITY_CHANGED`), another image (`NATIVE_IMAGE_MISMATCH`) or one outside the scheduled support set (`E_LIVE_*`). `mod test` and `mod diff-run` accept a native project. Native code is host code; approval of the exact identity is the boundary.

## Data-only packages in a built program (SEG-143-T008)

`segarecomp build --data-package <package.segapatch> --data-identity <64-hex>` verifies a schema 3 **data-only** package (trust class `data`, Genesis or Master System), checks that its identity is the selected one, derives the effective image from the exact original (bps image, typed edits, guest code) and compiles THAT as a distinct generated-native variant. No provider, script or scheduler is linked; it is mutually exclusive with `--luau-package`, `--native-package` and `--patch-package`. Luau packages use `--luau-package` and native ABI 2 packages `--native-package`, each with the identity the user approved.
