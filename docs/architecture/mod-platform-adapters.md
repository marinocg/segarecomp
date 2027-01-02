# Mod platform adapters and address-space ownership

Status: accepted contract (SEG-146-T001, ADR [0280](../decisions/0280-mod-platform-adapter-and-address-space-contract.md)). Consumers: SEG-133-T002 (schema 3), SEG-133-T003 (ABI 2),
SEG-133-T004 (phases), SEG-146-T002/T003/T004, SEG-147, SEG-148. Baseline facts: [gap inventory](modding-platform-gap-inventory.md).
This document defines **vocabulary and ownership only**. It introduces no bus, CPU or device interface.

Implemented (F02, ADR [0288](../decisions/0288-modding-platform-host-implementation.md)): the registry is `libs/media/src/mod_adapter.cpp` (a table of capability support levels per platform, never a class hierarchy), reported by `segarecomp mod inspect --json`; `mod check`/`mod build` dispatch on the declared platform and refuse an unsupported capability with `E_CAPABILITY_UNSUPPORTED`. Genesis is the fully supported adapter; Master System registers the scheduled-mod capabilities of [ADR 0325](../decisions/0325-master-system-mod-lifecycle-state-presentation-and-psg-sound-mods.md) (`supported-with-limitations`; no function hooks). The two audio capabilities are `experimental` on all three platforms, through declared mappings in each platform's writable work RAM only ([ADR 0331](../decisions/0331-audio-api-on-master-system-and-sega-cd.md)); Sega CD registers `host.log` only (`experimental`) as a capability; its build-time adapter (verified disc edits and proven main-M68K patching, no runtime capability) is [ADR 0328](../decisions/0328-sega-cd-disc-extent-edits-and-main-m68k-patching.md).

## 1. What an adapter is

An adapter is the pair *(an existing platform runtime, a capability table)*. The runtimes already exist and are not changed by this contract:
Genesis `platforms/genesis/runtime/runtime.h`, Master System `platforms/master-system/runtime/sms_memory.h`, Sega CD `platforms/sega-cd/runtime/scd_runtime.h`.
The capability table lists which capabilities, spaces and phases the platform supports and at which support level. Nothing else is shared.

## 2. The shared vocabulary (the complete list)

| Term | Values | Rule |
|---|---|---|
| Platform identity | `genesis`, `master-system`, `sega-cd` | exact string; mandatory; never guessed from an image |
| Source-identity kind | `cartridge-image`, `disc-image` | Genesis and Master System use `cartridge-image`; Sega CD and Saturn use `disc-image`. A reader must reject a kind its platform does not use |
| Capability name | lowercase `domain.name`, ASCII `[a-z0-9._]`, at most 48 bytes | ABI 1 names (`frame.work_ram`, `frame.vdp`, `scenery.words`, `overlay.rgba`) are kept unchanged |
| Space name | `<owner>.<region>` from the tables below | always passed explicitly by the caller; there is no numeric space id and no default space |
| Phase name | `reset`, `frame-begin`, `input`, `post-input`, `hook-entry`, `hook-exit`, `frame-end`, `render` | defined with legal operations in [mod-execution-phases.md](mod-execution-phases.md) |
| Support level | `supported-and-tested`, `supported-with-limitations`, `experimental`, `unsupported` | per platform and capability; tracked in the support matrix (SEG-146-T005) |

Capability domains: `frame.*` (read-only presentation views), `scenery.*`, `overlay.*`, `memory.read.<space>`, `memory.write.<space>`, `input.*`, `hook.function`, `audio.*`,
`host.log`, `state.mod`. A capability name is shared across platforms **only when its semantics are identical**; otherwise it is a platform-specific name
(for example `frame.vdp` is Genesis and Sega CD (shared Genesis VDP), while a Master System VDP view is `frame.sms_vdp`, and its presentation-only palette mapping and picture offset are `present.transform`). A package that declares a capability its platform lacks is rejected at `mod check` with a stable diagnostic (`E_CAPABILITY_UNSUPPORTED`).

## 3. Address spaces

Columns: **Owner** (the single party allowed to mutate the space), **Phases** (when a mod may access it; phase names per T004), **R/W/H** (read, write, hook-site eligibility),
**Endian/width** (guest byte order and legal access widths), **Rule** (who may touch it when). "Mod write" is granted **only** to declared work-RAM spaces, bounded, at declared boundaries (T004).

### 3.1 Genesis (contract sources: `platforms/genesis/runtime/runtime.h`, `docs/architecture/genesis-z80-audio-contract.md`, `docs/architecture/genesis-z80-ram-window-compatibility-policy.md`, `docs/architecture/genesis-raster-and-display-modes.md`)

| Space | Owner | Phases | R/W/H | Endian / width | Rule |
|---|---|---|---|---|---|
| `m68k.hook_regs` (register view of the hook in flight) | M68K | `hook-entry`/`hook-exit` only (the `cycles` slot in every live phase); writes only in `hook-entry` of a `replace` hook, declared slots | R declared slots; W declared D0-D7/A0-A6/CCR; H n/a | 32-bit slots | not memory: slot numbers, ADR [0298](../decisions/0298-genesis-static-function-hooks.md) |
| `m68k.rom` (cartridge ROM) | image | none at runtime (declared ranges only: a build-time materialised copy) | read: build time, plus `render`-phase provider reads of manifest-declared ranges of the EFFECTIVE image (`memory.read.m68k.rom`, [ADR 0321](../decisions/0321-provider-read-of-declared-rom-ranges.md): read-only, named revision, <= 4096 bytes per revision, 4096 reads / 8192 bytes per callback); write: never; hook: M68K sites resolved at build time against the exact digest | big-endian; 8/16/32 | ROM is immutable at runtime; typed edits are build-time, ADR [0290](../decisions/0290-typed-rom-edits-and-revision-symbols.md) |
| `m68k.work_ram` (64 KiB) | M68K | read in every phase (in `render` only through the `frame.work_ram` copy); write only in `frame-begin`, `post-input`, `hook-entry`, `hook-exit`, `frame-end` (T004) | R yes; W yes if `memory.write.m68k.work_ram`; H n/a | big-endian; 8/16/32, 16/32 aligned | the only mod-writable Genesis space |
| `z80.ram` (8 KiB window at `$A00000`) | Z80 / bus arbiter | read in `frame-begin`, `frame-end` only while the Z80 is not running a conflicting access | R limited; W **no**; H no | byte-addressed window | static-first Z80 materialization (ADR 0073, 0135) is invalidated by writes, so no mod write |
| `vdp.vram`, `vdp.cram`, `vdp.vsram` | VDP | `render` read-only (via `frame.vdp` copies) | R yes (copy); W no | VRAM bytes; CRAM/VSRAM words | presentation only; never mutated by a mod |
| Z80 bus / I/O ports, YM2612, PSG | devices | none | no | - | not accessible; audio is governed by [modding-audio-architecture.md](modding-audio-architecture.md) |

### 3.2 Master System (contract: `docs/architecture/master-system-machine-contract.md` sections 3, 4, 5)

| Space | Owner | Phases | R/W/H | Endian / width | Rule |
|---|---|---|---|---|---|
| `z80.rom` (mapper-resolved) | image | build time; `render` reads (ABI minor 7, ADR 0357) | build time: hook sites resolved by verified (bank, offset) per source identity; runtime: R in `render` with `memory.read.z80.rom`, byte offsets into the effective image inside one declared range (at most 32 KiB per revision; 4096 reads / 8192 bytes per callback); W no | little-endian; 8/16 | the mapper family is declared, never inferred (section 4.1); ROM is immutable; banking plays no part in a runtime read |
| `z80.work_ram` (8 KiB at `$C000`, mirror at `$E000`) | Z80 | read in every phase (`render`: copy only); write as Genesis `m68k.work_ram` | R yes; W yes if `memory.write.z80.work_ram`; H n/a | little-endian; 8/16 | the mirror is one space; a mod addresses the 8 KiB once |
| `z80.cart_ram` (32 KiB, slot 2 when `$FFFC` bit 3 set) | Z80 | read in the phases above | R yes; W **no** this milestone | 8 | persistent saves: writes would alter game saves |
| `vdp.vram`, `vdp.cram` | VDP | `render` read-only | R copy; W no | - | presentation only |
| mapper registers `$FFFC-$FFFF` | mapper | none | no | - | write-through RAM mirror; not a mod surface |

Bank-aware resolution: a mod never decodes the mapper at runtime. Packages target a verified (ROM-image offset) site; the bank register is part of the source identity
(mapper declaration) and of the build, not of a runtime lookup.

### 3.3 Sega CD (contract: `docs/architecture/sega-cd-machine-contract.md` sections 3, 4, 6, 9a, 15)

| Space | Owner | Phases | R/W/H | Endian / width | Rule |
|---|---|---|---|---|---|
| `main.work_ram` (64 KiB, repeats through `$E00000-$FFFFFF`) | main M68K | as Genesis `m68k.work_ram` | R yes; W yes if `memory.write.main.work_ram`; H main-M68K sites only | big-endian; 8/16/32 | the only mod-writable Sega CD space |
| `sub.word_ram` (physical Word RAM, 2M mode) | any | `render` only, with `frame.sub_ram` (native), from a copy of the declared ranges; 1M mode is `E_NOT_OWNER` without a fault; `frame.sub_ram` likewise copies declared `sub.prg_ram` ranges (ADR [0405](../decisions/0405-sega-cd-sub-memory-for-presentation-providers.md)) | R; W no | big-endian | a host copy: nothing is synchronised |
| `main.word_ram` (2M mode `$200000-$23FFFF`; 1M mode `$200000-$21FFFF` bank) | current owner (`RET`/`DMNA`, section 6) | read only while main is the owner at that phase boundary; in `render` (with `frame.word_ram`, native only) from a copy of the declared ranges taken at the onset | R conditional; W no | big-endian | non-owner access completes nowhere (open bus / ignored): a mod access when not owner is a **diagnosed denial**, not a stall; a `render` read of a byte main did not own when the copy was taken is `E_NOT_OWNER` without a fault (ADR [0358](../decisions/0358-sega-cd-authored-widescreen-through-the-genesis-presentation-producer.md)) |
| `sub.prg_ram` (512 KiB; 128 KiB main window) | sub M68K, main via bank window | read-only when the main window is open | R conditional; W no; H sub sites unsupported until SEG-148-T013 | big-endian | write protect and window gating per contract section 3/4 |
| `sub.word_ram` | current owner | not accessible | no | - | owner rules as `main.word_ram` |
| `sub.backup_ram` (8 KiB, odd byte lane) | sub | none | no | byte | persistent saves |
| `gate.comm` (34 bytes: the two flags `$A1200E-$A1200F`, command words `$A12010-$A1201F`, status words `$A12020-$A1202F`) | Gate Array | frame phases | R yes; W no | big-endian | read only (amended by ADR [0329](../decisions/0329-sega-cd-runtime-mods.md)) |
| `pcm.ram`, CD subsystem registers, every other Gate Array register | devices | none | no | - | not a mod surface; CD-DA/PCM governed by the audio contract |
| `z80.ram` | main-side Z80 | none | no (unsupported, ADR 0329) | byte | not accessible until a rule for conflicting Z80 access is established |
| `vdp.*` | VDP | `render` read-only | R copy | - | as Genesis (native providers: the shared Genesis presentation adapter; a presented frame is VRAM-journaled on the Sega CD timeline, ADR 0358) |
| `disc` | image | build time | build-time edits only (layout-preserving) | sector-based | [sega-cd-mod-sources.md](sega-cd-mod-sources.md) |

Module and overlay state: Sega CD code is disc-loaded (contract section 15). A hook or edit site is resolved **by verified symbol or site per source identity** at build time; the
runtime never decodes which overlay is resident.

### 3.4 Saturn ([ADR 0403](../decisions/0403-saturn-mods-and-the-drawing-list.md))

| Space | Owner | Access | Rules |
|---|---|---|---|
| `sh2.high_ram` (1 MiB, `0x06000000`) | both SH-2 | R `memory.read.sh2.high_ram`, W `memory.write.sh2.high_ram` | big-endian; 8/16/32, even-aligned; declared ranges; reset, frame-begin, input, post-input, frame-end; a write reaches cached lines |
| `sh2.low_ram` (1 MiB, `0x00200000`) | both SH-2 | R `memory.read.sh2.low_ram`, W `memory.write.sh2.low_ram` | the same |
| the disc drive | CD block | frame-begin, post-input, frame-end: `disc.change` | the console is switched off and on with another disc of the game |
| the drawing list | VDP1 | `render`: R `drawing.read`, edits `drawing.edit` | presentation only, with the hardware renderer |

No disc edits, guest code, hooks, sets, VDP2 or sound. Tests: `tests/saturn_native_test.py`, `tests/saturn_hardware_test.cpp`.

## 4. What is deliberately not shared

Bus semantics (arbitration, DTACK, open bus), VDP models, timing and scheduling, mapper behaviour, Word RAM ownership, audio devices, CPU instruction sets and the
generated-code shape stay platform-owned. There is **no** universal bus, CPU, device or emulator interface, no common `read(addr)` across platforms and no numeric address
that means the same thing on two platforms. The only shared artifacts are the vocabulary in section 2 and the shape of the tables in section 3.

**Review gate for any future shared interface.** A proposal to share anything beyond section 2 must (1) name two platforms that already implement the same behaviour in
current code, (2) show a test that passes unchanged on both, (3) show it removes more code than it adds, and (4) be accepted as an ADR by independent review. Absent all four it is rejected.

## 5. Rules every consumer must follow

1. A caller names the space on every access; an unnamed or unknown space is `E_SPACE_UNKNOWN`.
2. Reads and writes are bounds-checked against the space size and width/alignment rules above; violations are `E_ACCESS_RANGE` / `E_ACCESS_ALIGNMENT`.
3. A write to a space not marked mod-writable is `E_SPACE_READONLY`, at build time when statically visible, otherwise a diagnosed failure that disables the mod ([phases](mod-execution-phases.md) section 5).
4. A space owned by another party in the current phase is `E_SPACE_NOT_OWNER`.
5. Resolution of sites is build-time, per source identity digest. No runtime decoding, no heuristics, no fallback guess.
6. Diagnostics are stable identifiers; their text may change.

## 6. Tests T004 and the later conformance suite must run per platform

| Platform | Required tests |
|---|---|
| Genesis | `tests/genesis_snapshot_test.py`, `tests/genesis_rewind_test.py`, `tests/genesis_states_test.py`, `tests/genesis_extension_test.cpp`, `tests/genesis_patch_provider_build_test.py` |
| Master System | `tests/sms_snapshot_test.py`, `tests/sms_bank_crossing_test.py`, `tests/sms_machine_scheduler_test.py`, `tests/sms_extension_test.cpp` |
| Sega CD | `tests/sega_cd_snapshot_test.py`, `tests/sega_cd_state_convergence_test.py`, `tests/sega_cd_dual_cpu_test.py`, `tests/sega_cd_main_z80_test.py`, `tests/sega_cd_viewer_states_test.py` |

## 7. Testable statements

* Each space name in section 3 appears exactly once per platform and is unique across platforms only by its `<owner>.<region>` form.
* No space outside the work-RAM rows is writable; a conformance scenario per platform asserts `E_SPACE_READONLY` for each other space.
* `main.word_ram` access while main is not the owner yields `E_SPACE_NOT_OWNER`.
