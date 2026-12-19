# Saturn capability and evidence inventory

For the current implementation and remaining acceptance checks see the
[S04–S06H acceptance ledger](saturn-startup-and-devices.md#acceptance-ledger).
It supersedes the older follow-up column where coverage has changed.

Audit baseline [#329](https://github.com/marinocg/segarecomp/tree/17486547f50cc68aff9cc508070681ed61c8b076).
The consecutive product heads are #317 (S01), #320–325 (S02A–F),
#328 (S03) and #329 (S04–S06). S01–S06 establish a compilation path
and synthetic demonstrations. They do not establish Saturn compatibility.
The last column describes this follow-up or the next distinguishing check.

**Validated** means implemented and independently validated only for the
precise observation named. **Partial** means an implemented subset with
a specified gap. **Synthetic** means synthetic-only. **Missing** means
there is no Saturn path in the cited implementation or its tests.
**Deferred** is a deliberate scope decision. Missing rows cite the nearest
actual handler and the test boundary, not a purported passing test.

## Evidence key

Primary references below are specifications. They cannot supply a measured
board trace. The chapter references use printed numbers.

* H, S, O, M and D refer to the [revision ledger](../references/sh2.md).
  H chapters 2, 4–12 cover SH7604 instructions, exceptions, cache, bus,
  interrupt controller, DMA and on-chip units. S chapter 6 describes individual
  operations. D sections 3–7 cover communication, reset and separate caches.
* SCU = [Sega ST-097 R5](https://antime.kapsi.fi/sega/files/ST-097-R5-072694.pdf),
  chapters 1–3, especially figures 3.1–3.13 and 3.21–3.23, and DSP chapters.
  CD = [ST-162](https://antime.kapsi.fi/sega/files/ST-162-062094.pdf),
  interrupt factor register and command groups including selectors and filters.
  Boot = [ST-079B R3](https://antime.kapsi.fi/sega/files/ST-079B-R3-011895.pdf)
  §2 and [system library](https://antime.kapsi.fi/sega/files/ST-162-R1-092994.pdf).
* V1 = [ST-013 R3](https://antime.kapsi.fi/sega/files/ST-013-R3-061694.pdf)
  chapters 2, 4–6. V2 = [ST-058 R2](https://antime.kapsi.fi/sega/files/ST-058-R2-060194.pdf)
  register tables, chapters 4–11. Sound = [ST-077 R2](https://antime.kapsi.fi/sega/files/ST-077-R2-052594.pdf)
  slot, timer and sound stack chapters.
* C = [decode](../../libs/cpu/sh2/src/decode.cpp), [lowering](../../libs/codegen/c11/src/sh2.cpp)
  and [runtime](../../libs/codegen/c11/include/segarecomp/codegen/c11/runtime/sh2_runtime.h).
  Q = [catalog](../../tests/sh2_native_test.py), [native](../../tests/sh2_native.c),
  [timing](../../tests/sh2_timing.c) and [external comparison](../../tests/sh2_oracle.py).
* B = [board](../../platforms/saturn/machine.c) and [state](../../platforms/saturn/machine.h).
  T = [board tests](../../tests/saturn_native.c). R = [SCU registers](../../platforms/saturn/scu.c).
* L = [disc producer](../../platforms/saturn/disc.hpp) and [CD Block](../../platforms/saturn/cd.c).
  F = [disc tests](../../tests/saturn_disc.c) and [media and frame oracle](../../tests/saturn_native_test.py).
* V = [video](../../platforms/saturn/video.c) and [storage](../../platforms/saturn/video.h).
  P = [pixel, command and IRQ tests](../../tests/saturn_video.c).
* Build = [platform graph](../../platforms/CMakeLists.txt), [CLI](../../apps/segarecomp/CMakeLists.txt)
  and [test registration](../../tests/CMakeLists.txt). G = [guest probe](../../tests/saturn_guest.py)
  and [headless path](../../platforms/saturn/headless.c). G and R are new.

## Processor and board

The #329 column is historical. S06A adds [cache](../../platforms/saturn/cache.c)
and [on-chip registers](../../platforms/saturn/chip.c) to B. See the
[board profile](saturn.md#sh7604-board-resources-s06a) for timing assumptions.

| Capability and authority | #329 | Implementation and test boundary | Follow-up or required proof |
|---|---|---|---|
| SH7604 base encoding membership, H tables 2.12–17 | Validated | C decode, Q catalog compares all 65,536, explicitly rejects 120 permissive reference aliases | Preserve 53,752 legal encodings and 11,784 holes |
| Arithmetic, shifts, branches, addressing and special register results in the pinned cases, S §6 | Validated | C lower, Q oracle compares 1,736 cases across 141 forms | Applies only to those states. SLEEP is separate |
| MAC saturation, paired reads and division, H §2 | Partial | C sh2_accumulate, Q mac_faults and oracle | Resolve noncanonical inputs and side-effect ordering |
| TAS.B, AND.B, XOR.B, OR.B on board RAM, H §2 | Missing | C requires update_byte, Q supplies a fake bus, B restart omitted it | Partial. B update and T atomic_bytes check one indivisible RAM operation. MMIO and contention plans refuse |
| TRAPA and synchronous exceptions, H §4 | Partial | C sh2_enter, Q frames, B frame required a live IRQ | Partial. T synchronous now checks trap, RTE, masked capture and retained stack. No partial frame faults |
| Reset, sleeping, NMI, interrupt priority, slots, H §4 | Partial | C sh2_boundary, Q event tests, T timed_edges uses authored vectors | Exercise real vector fetch, slot faults, standby and wake |
| Intrinsic cycles, hazards and interrupts, Hitachi programming manual ch. 7 | Partial | Q timing and sh2_reserve count nominal states | Zero forms fully independently timed |
| Cache, purge, instruction visibility, H cache chapter and D §7 | Synthetic | B sat_fill snapshots one line, T cached_slot | Partial. B sat_cached and T caches exercise replacement, two-way RAM and stale slots. F checks stale second-line rejection. Physical visibility remains open |
| FRT input capture, D §§5–6 | Synthetic | B sat_bus and inputs, T replay sends port writes | Partial. B timer and T timer_irqs check compare, overflow, both captures and vector priority. G dual_cpu configures and clears both FRTs across two slave starts. External clocks remain open |
| INTC, DMAC, division unit, WDT, serial, BSC, UBC, on-chip RAM, H peripheral chapters | Missing | B sat_chip, ram and sat_bus expose no register banks for these, T memory covers work RAM only | Partial. T local_dma, divider, watchdog_events, serial_events and bus_controls cover bounded register paths. [DIVU differential](../../tests/saturn_divu.py) matches 4096 in-range cases. DMA burst, serial pin timing and physical contention remain open |
| Work RAM and access widths, O and D | Partial | B ram, T memory covers aligned big-endian transfers in two 1 MiB banks | Partial. T windows exercises both CPUs and three widths, boundaries and protection. Unknown windows refuse access |
| Cached and through aliases, D §7 | Synthetic | B sat_bus, T visibility only enables one 16-byte region | Partial. T caches and local_dma exercise noncoherent views. No general mirroring |
| Boot ROM, external cartridge decode and backup RAM, O and Boot | Missing | B ram and sat_dma_start, T dma_checks reads only a small seeded cartridge | Partial. B sat_source, T windows and G resources cover read-only images, backup lanes and cold reload. No firmware boot |
| Bus priority, ownership and refresh, H bus chapter and D | Synthetic | B sat_plan and issue, T arbitration injects a single occupancy | T grant_matrix separates grant delays from CPU costs for both RAM banks. Physical arbitration remains open |
| SCU level 0 direct transfer, SCU §3 | Synthetic | B dma_edge, T dma_checks, F transfer use host requests | Partial. R and G exercise D0R/W/C/AD/EN/MD, DSTA and fixed-port reads |
| Levels 1/2, indirect lists, update modes, triggers and illegal DMA, SCU §§2–3 | Missing | B one DMA state, T dma_checks has no other channel | Check crossing, termination, priority and abort |
| SCU IMS, IST and vector arbitration, SCU §3 | Synthetic | B inputs, T setup_dma and P interrupt set masks directly | Partial. R, T registers and G test supported mask bits, zero-clear, DMA entry and RTE |
| SCU timers 0/1, external routing and DSP, SCU | Missing | B sat_run schedules no timer or DSP, P timing counts scan edges only | Prove timer compares and interrupt sources, DSP arithmetic, RAM and DMA separately |
| SMPC SSHON/OFF and reset, M command tables | Synthetic | B command_due and restart, T controls and timed_edges | Need SF, response registers, clock reset and sound release sequence |
| INTBACK, controller ports, RTC, region, reset button, M | Missing | B sat_bus accepts COMREG subset only, T controls has no status exchange | Script pad transitions, continuation, BCD calendar and reset |

## Media and execution

| Capability and authority | #329 | Implementation and test boundary | Follow-up or required proof |
|---|---|---|---|
| IP fields, ISO extent and digest, Boot | Partial | L inspect and F media constrain directory order, LBA 18, one sector per file | Admit other layouts by explicit profile. Exercise nested, split and malformed extents |
| CUE and sector formats, CD | Partial | [shared reader](../../libs/media/src/disc.cpp) supports more than L and F exercise | G binds a single MODE1/2048 file by SHA-256. Mixed audio, raw Saturn and multi-track paths unqualified |
| Play, Get Then Delete, CR1–4, HIRQ, CD | Synthetic | L command, F play uses immediate replies and loses the index on error | Partial. F retries CR4 with identical error and recovery. No drive time or external IRQ |
| Buffer partitions, filters, selectors, FAD ranges, CD | Missing | L one sector and F one selector cannot queue, filter or report fullness | Test capacity, routing, release and duplicate reads |
| Host transfer and SCU reads, CD and SCU | Synthetic | L sat_cd_transfer and F transfer call host DMA | Partial. G polls HIRQ, drives SCU and waits for EHST. No general PIO, residual or streaming semantics |
| Seek, status, TOC, file commands, subcode and authentication, CD | Missing | L command rejects other requests, F covers two commands only | Separate drive protocol from filesystem and authentication decisions |
| Actual BIOS startup and runtime services, Boot | Missing | B sat_init seeds post-firmware vectors, F starts asleep, T boot has no firmware | Compare authorized private boot checkpoints. Verify service ABI, backup and reset independently |
| Distribution of firmware, vendor libraries and games | Deferred | Build and F media use only authored bytes | Keep proprietary inputs external. No redistribution target |
| Static image validation and code provenance | Partial | L inspect, [emitter](../../libs/codegen/c11/src/sh2.cpp), F disc use explicit claims | G uses declared code prefix and digest-pinned overlays. No automatic discovery |
| Roots, relocations, code/data separation and indirect targets | Missing | C emit walks certified mappings, F covers two hand-declared spans | Prove reachable ranges and target closure on linked public examples. Refuse ambiguous data |
| Module replacement, stale continuation and coherency | Synthetic | B matches, L sat_activate, F manually sets PC and image | Partial. G uses guest jumps, validated root and resident return. Test multi-line and independent peer views before broader admission |

## Video, audio and product

| Capability and authority | #329 | Implementation and test boundary | Follow-up or required proof |
|---|---|---|---|
| V1 lists, links and end | Partial | V draw and P invalid bound NEXT and ASSIGN to 64 records | V walk now preflights before clearing. Add CALL, RETURN, SKIP and link failures |
| V1 normal and distorted sprite coverage | Synthetic | V sprite and P scene use horizontal edges, nearest lower texel | Compare inclined edges, shared pixels, degenerates and off-screen cases |
| V1 scaled sprites, polygons, lines and polylines | Missing | V command switch and P invalid reject polygon | One independent coverage grid per primitive family |
| V1 texture modes, flip, end codes | Partial | V sprite requires RGB PMOD 0xa8, P scene uses bit 15 | Add bank, LUT, indexed, direction, SPD and end-code cases |
| V1 clipping and coordinates | Partial | V system clip and P scene clip negative X and right edge | Add user clip inside/outside, local origin and signed extrema |
| V1 Gouraud, mesh, shadow and blending | Missing | V sprite copies opaque texels, P scene checks transparent holes only | Check rounding, saturation and destination reads |
| V1 trigger, framebuffer, erase and drawing time | Synthetic | V done and P timing use one tick per record and immediate raster | G writes FBCR manual change. Need busy, erase windows and measured completion |
| V2 bitmap and character modes | Partial | V bitmap and cell, P scene and F reference check 512×256 NBG0, 4-bit NBG1, flips in code only | Add NBG2/3, other sizes, plane layouts and flipped cell vectors |
| V2 rotation, zoom, line/vertical cell scroll and windows | Missing | V allowed and P timing have integer scroll only | Check coefficient tables, clipping and window combinations |
| V2 palette, formats and priority | Partial | V scan, P scene and F literal grid cover RGB555 and one tie rule | Test CRAM modes, offsets, sprite types, priority zero and ties for every plane |
| V2 colour calculation, line/back screens, shadow and mosaic | Missing | V scan chooses one winner or black, P scene tests no colour math | Independent per-channel tables with rounding boundaries |
| V2 mode timing, blanking and VRAM cycles | Synthetic | V sat_video_edge and P timing use fixed 352×224 and 263 lines | Measure fetch slots, register latching, interlace, PAL and contention |
| Saturn sound CPU and RAM, O and Sound | Missing | B sound_held, T boot. Existing [MC68000 backend](../../libs/codegen/c11/src/m68k.cpp) has no Saturn bus in Build | Qualify MC68EC000 constraints, shared memory and release |
| SCSP slots, envelopes, loops, FM, mixer, DSP, timers and IRQ, Sound | Missing | B sat_run has no sample or sound CPU edge, T replay checks no samples | Separate reference stimuli for slots, effects, timing and DSP |
| CD-DA and synchronization, CD and Sound | Missing | L inspect is single-track, F media carries no audio | Compare indexed PCM, seek, mute and drift |
| Runtime, compiler and CLI | Missing | Build omitted Saturn. F compiled board sources around a test generator | Partial. [targets](../../platforms/saturn/CMakeLists.txt), [producer](../../platforms/saturn/aot.cpp), [runner](../../platforms/saturn/runner.cpp) and G. No general launcher route |
| Viewer, interactive input and packaging | Missing | Build CLI has no Saturn device selection, F extracts arrays only | Compare viewer with headless for the same guest input and test an isolated package |
| Persistent backup, save state and rewind | Missing | B sat_init clears the board, T boot verifies reset only | Partial. G and runner.cpp verify checksummed lane storage. Save states and rewind remain missing |
| Commercial qualification and mod policy | Deferred | Build, T, F and G have no commercial target | Require public proof, firmware decision and independent device gates before private qualification |

## Host intervention audit

The original unit tests remain fault injectors. Their positive results cannot
substitute for the guest route. This list distinguishes platform inputs from
operations that must eventually originate in a guest.

| Host path at #329 | Guest replacement or remaining obligation |
|---|---|
| T boot, controls, sat_slave, direct register, VBR, stack, sleep and handler setup | G starts once at 0x00201000, stores its vector and reaches SLEEP itself. Firmware reset, slave program selection and full SMPC protocol remain open |
| T memory, command, capture and seeded cartridge, direct acknowledgement counters | Retain media and external input as host resources. Guest owns command and RAM writes. [Dual guest](saturn.md#guest-driven-dual-cpu-replay) exercises SSHON/OFF, FRT status clearing, both interrupt paths and masked cartridge DMA. Full SMPC status remains open |
| T sat_plan, busy_until, delays, deadline, unknown flags, injected IRQs and cache fill | Budgets and fault injection belong to tests. Devices must derive waits and events. CCR now controls automatic fills. Arbitration remains scripted |
| F request stream, forced PC, image, sleeping, sat_dma_start/reset, sat_cd_transfer, sat_activate and purge | G performs CR writes, HIRQ polling and clearing, longword SCU setup, two DMA requests, status clear, interrupt entry, RTE, CCR purge, JMP and return. One immutable image table is supplied at link time |
| P guest stream restart, enabled bits, handler PC, framebuffer reads and exchange | G initializes VRAM, command list, palette, display and priority registers, FBCR and PTMR. CPU polls draw completion. Additional modes and guest video IRQ handlers remain open |
| F/P loop budgets, frame saves, assertions and digest calculation | Host owns pacing, output and comparisons. G executes continuously between frames without patching state. No host register or bus writes after start |

## Independent checks and exclusions

Use [Yabause 7e38821](https://github.com/Yabause/yabause/tree/7e38821dbac265490f115e163c523a939acda759)
in a separate process as described in Q. Its scu.c lines 3616–3637,
3751, 4013 and 4025 provide secondary checks on transfer start, status
clearing and vectors. Source comparison is weaker than device replay.
The authored probe uses independent literal pixel positions and CPU effects.
It is an MPL-2.0 public input, with no third-party assets.

The [240p Test Suite Saturn port](https://github.com/ArtemioUrbina/240pTestSuite/tree/14a4c154ec8898ee6c7578b581027df3b1e205e9/240psuite/Saturn/240pTestSuite)
is a source-level gap check only. Its video.c initializes both processors,
pattern_colorbars.c changes cycle patterns and palette banks, input.c walks
SMPC peripherals and the Makefile requires Yaul. None of those complete paths
was executed. Keep its GPL source and assets outside the product. Verify
file licenses, toolchain revision and input hashes before independent runs.

Keep all eight exclusions including order-sensitive MAC reads, noncanonical saturated
MAC.L, untaken slot exception priority, cache, standby, sleep in slot,
partial frame writes and undefined data bus effects. Keep all six timing
gaps covering contention and visibility, additional load successors, multiplier
interlocks, physical waits, reset and wake latency, exception and IRQ latency.
Require separate hardware traces for measured timing. Replay at multiple
budgets, retain first divergence and negative controls and never use a
synthetic digest as evidence of physical timing.
