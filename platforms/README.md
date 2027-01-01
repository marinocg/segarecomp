# Platforms

Machine/platform products compose reusable libraries under `libs/` (CPU semantics, devices, media,
recompiler core, C11 codegen) into a specific console. Platform-specific runtime, machine wiring, and
frontends live here; CPU and device code is never duplicated under a platform.

**Current status** (the authoritative per-game and per-feature record is the [compatibility ledger](../docs/product/compatibility-ledger.md); the latest published release is v0.7.0 and items marked *main only* are not in it).

| Platform | Implemented product in ledger | Current capability | Planned | Reuse |
| --- | --- | --- | --- | --- |
| [Genesis / Mega Drive](genesis/README.md) | yes | Generated-native MC68000 **and Z80**; Genesis machine/runtime/video; controller I/O, VDP, YM2612, PSG and Z80-bus device behavior; SDL3 viewer; launcher library; widescreen Level 2/3 and `.segapatch` variants (*main only*); opt-in static-first Z80 image production in the CLI (*main only*) | wider title compatibility; six-button pads; 50 Hz PAL | `libs/cpu/m68k`, `libs/cpu/z80`, `libs/device/sega/genesis` |
| [Master System](master-system/README.md) | yes | Generated-native Z80; SMS machine/runtime, VDP, PSG, controllers and Pause; SDL3 viewer and input recording; launcher library; widescreen Level 2/3 (always Partial, *main only*) | wider title compatibility | `libs/cpu/z80`, `libs/device/sega/psg` |
| [Game Gear](game-gear/README.md) | no | none | Master System family specialization (SEG-010) | shares Master System libraries |
| [Sega CD](sega-cd/README.md) (experimental) | yes | Authentic user-supplied BIOS, two generated-native MC68000 processors and a main-side Z80, Gate Array, Word RAM, CDD/CDC, CD-DA, RF5C164 PCM, FM/PSG, persistent internal backup RAM, viewer, launcher build/import, recording and replay; synthetic post-BIOS profile (SEG-062) for tests; widescreen Level 2/3 (always Partial, *main only*). Contract in docs/architecture | complete CUE-to-play compilation (not claimed), sound-level validation | `libs/cpu/m68k`, `libs/device/sega/genesis` |
| [32X](32x/README.md) (experimental) | yes | Static builds of a game from its cartridge and a byte-free recompilation map; generated-native MC68000, two SH-2 and Z80; frame buffer, priority, PWM; launcher import, build and play, save states and rewind (*main only*) | widescreen, mods; comparison with hardware | Genesis libraries, SH-2 |
| [Saturn](saturn/README.md) (experimental) | yes | Static builds of a title from its CHD, CUE/BIN or ISO, the user's BIOS and a byte-free recompilation map; two generated-native SH-2 processors, sound and SCU DSP programs; launcher import, build and play, with synthesised sound, CD audio, save states and rewind; one title has a map today (*main only*); [post-firmware headless profile](../docs/architecture/saturn.md) for authored guests | hardware qualification | SH-2, `libs/cpu/m68k` |
| [Dreamcast](dreamcast/README.md) (experimental) | yes | Static builds of a title from its CHD and a byte-free recompilation map; generated-native SH-4 and ARM7 sound driver; software and hardware renderer; launcher import, build and play; two titles have a map (*main only*) | memory card, save states, passing over waits (ADR 0427 to 0429) | SH-2 decoder, `libs/media` |

Historical milestones: SEG-007 (Genesis title-screen checkpoint), SEG-008 (Z80 semantic path), SEG-009 (Master System), SEG-010 (Game Gear, not started), SEG-011 (Genesis first in-game frame).
Only platforms with real code appear in the CMake graph; documentation-only platforms have no source skeletons or placeholder libraries.
