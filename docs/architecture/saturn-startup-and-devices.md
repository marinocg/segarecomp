# Saturn startup and device qualification

The [original capability matrix](saturn-capabilities.md) retains the #329
baseline. These results update the implemented column. The release gate stays
open. Synthetic board ticks and emulator agreement cannot establish physical
timing. The two startup routes have different entry contracts.

## Private reset path

Use only a locally authorized, big-endian, 512 KiB ROM. Keep all output,
including the generated translation unit, binary, map and diagnostics, in
a private build directory outside the checkout. The caller supplies a trusted
SHA-256 and independently reviewed roots. Do not copy these inputs into CI.

```sh
cmake -S . -B "$private/build"
cmake --build "$private/build" --target saturn-aot
bin="$private/build/platforms/saturn"
"$bin/saturn-aot" --firmware "$rom" "$sha256" > "$private/reset.c" &&
cmake -S . -B "$private/build" -DSATURN_FIRMWARE_PROGRAM="$private/reset.c" &&
cmake --build "$private/build" --target saturn-reset &&
"$bin/saturn-reset" "$rom"
```

[The producer](../../platforms/saturn/firmware.hpp) starts from power-on
and manual vectors in the uncached ROM alias. After the digest, append
optional hexadecimal entry PCs or `destination@source_offset+length`
declarations. A copy declaration authorizes a projection into high work RAM.
It neither copies bytes nor marks a whole segment executable. A separately
verified entry is required. The guest performs the copy. Review indirect
destinations offline and rebuild. Never admit a computed target just because
it was observed. The compiler follows direct control flow and delay slots,
marks referenced literal pools as data, and rejects overlaps and unsupported
instructions. It emits the existing SH-2 dispatcher with byte checks. This
does not recover arbitrary tables or prove the lifetime of every RAM copy.

[The diagnostic runner](../../platforms/saturn/reset.cpp) rechecks the digest
before executing, starts the master through SH2_POWER_ON and leaves the slave
held. It reports a stop, both CPU checkpoints, RAM hashes, CD state and
synthetic field count. Exit 2 rejects input, 1 reports an execution stop and
0 means the 20 million edge budget expired. None denotes successful boot.
The no-disc profile sets a synthetic 16-tick CD reply delay. In three private
runs with reviewed extra roots, reset, SDRAM setup, RAM initialization,
SMPC and CD signature reads executed. All stopped on CD command 01 at CR4
after 36 synthetic fields. The slave was still held. No file handoff,
firmware service or boot-equivalence claim follows. Do not synthesize a CD
hardware revision from the boot ROM region.

The public [post-firmware route](saturn.md#one-sector-overlays) instead
loads a declared resident program directly into low RAM. It has no BIOS
dependency. The optional claim spelling after a filename is
`sha256:hex_address:decimal_code_bytes`. The digest covers the entire file,
while only an aligned prefix becomes executable. A plain digest preserves the
original all-code claim. Use a single Mode 1 track, either cooked or raw.
The runner hashes the entire original resource before extracting 2048-byte
payloads from raw sectors. A changed header or unclaimed byte invalidates it.

## Public pad and display probe

[Source](../../tests/saturn_pad/pad.s) and [linker script](../../tests/saturn_pad/pad.ld)
are MPL-2.0. The independent build uses Debian GNU binutils 2.44
(`binutils-sh4-linux-gnu_2.44-3_amd64.deb`, SHA-256
`9ae1397e431be6b07e63287799d07e791454820bd03406f88fc6f3adee1fbd8c`).
The [verification script](../../tests/saturn_pad/verify.py) compares two
clean linker maps and generated units. The image is 180 bytes, code starts
at 0x00201000, and the 102-byte instruction range excludes the literal pool.
Image SHA-256 is `2a06c84f902be333e2c24d584e00ef8fc9d34e6377a74b16ae103bd73981b8f0`.

```sh
cmake -S . -B build/pad -DSEGARECOMP_ENABLE_SDL3_VIEWER=ON
cmake --build build/pad --target saturn-aot
bin=build/pad/platforms/saturn
python3 tests/saturn_pad/verify.py "$bin/saturn-aot" build/pad/pad.c
cmake -S . -B build/pad -DSATURN_PROGRAM="$PWD/build/pad/pad.c"
cmake --build build/pad --target saturn-headless saturn-viewer
python3 tests/saturn_pad/verify.py "$bin"
```

Each field, the guest requests a digital packet and polls VBlank-in through
SCU status. The host supplies pad state before each field. No host register
writes or PC edits are required. The first 16 by 16 pixels are red at rest,
green for A and blue for disconnect. All other pixels must be black.
Check two complete RGB555 fields, PC and image ID on both paths using SDL3
3.4.16 with the dummy driver. The output comparison precedes SDL conversion.
It does not check physical display color or latency.

Both runners accept `frames [disc.bin] [--pad1 hex|none] [--backup file]`.
Set bits denote pressed buttons in packet order, e.g. 400 for A. Without
an override the headless port is disconnected and the viewer maps A, B,
C, Enter and arrow keys. The viewer presents the same synthetic frame clock
without host pacing.

## SCU DSP

Use `saturn-aot --dsp program.bin "$sha256"` to emit a separate native C
unit. Set `SATURN_DSP_PROGRAM` to that file when building either runner.
The guest must still upload the exact program at the SCU ports and start
at zero. A missing, short or changed image fails before execution.
The board rejects port writes while running and schedules one compiled
operation per synthetic edge. The static subset includes immediate loads,
low-word logical and add/subtract operations, selected parallel A and D1
moves, unconditional jumps, LPS delay slots and END/ENDI. Unknown fields,
DSP DMA and programs without a terminal END/ENDI fail generation.

Run the optional independent checks with the [pinned clean checkout](sh2.md).
The DSP check compares PC, A, P, LOP, three RAM words and selected status
bits for ten steps. The external process aborts on unexpected DMA or CPU
interrupt delivery. It supplies no product implementation.

```sh
python3 tests/sh2_oracle.py "$YABAUSE" --fixture build/dev/tests/sh2_fixture
python3 tests/saturn_divu.py "$YABAUSE"
python3 tests/saturn_dsp_oracle.py "$YABAUSE" build/dev/platforms/saturn/saturn-aot
```

## Acceptance ledger

Use the [hardware references](saturn-capabilities.md#evidence-key), Hitachi
§§7.2 and 7.5, Sega SCU figures 2.12–2.14 and 3.19–3.20, and the
[SMPC interface](https://www.infochunk.com/saturn/segahtml_en/prgg/sysg/smif/hon/p03_11.htm).
The following tests run through `saturn_native_test` except the optional
external tools above. Direct bus tests isolate devices. Only the separately
identified guest probes demonstrate native guest control.

| Delivery | Implemented and exercised | Still required for acceptance |
|---|---|---|
| S04 | Cooked and raw Mode 1 identity, IP and ISO claims, two guarded overlays, bad headers, stale bytes, refused handoff and retry | General directory layouts, larger images and transport timing |
| S05 | 352 by 224 scanout, NBG0 bitmap and NBG1 cells, whole-frame checks and priority ties | Additional formats, field modes and VRAM arbitration |
| S06 | Guest list execution, reject-before-draw, field exchange and combined frame output | Hardware raster and draw timing |
| S06A | CPU role straps, keyed BCR setup, SDRAM mode and SCU memory selection alongside earlier on-chip, cache, backup and retry probes | Measured bus and refresh timing, external clocks, cache visibility and open on-chip cases |
| S06B | All three DMA levels on one serialized engine, software and display triggers, bounded indirect tables, force stop, W0C, timers and compiled DSP | Simultaneous arbitration, address updates, additional starts and IRQ routing, DSP DMA and remaining instruction fields |
| S06C | Busy SF, reset control latch, SETTIME with leap years and an emulated epoch, settings, INTBACK and direct digital nibbles | Clock changes, reset line behavior, persistent settings across power cycles, analog devices and multitap |
| S06D | No-disc status, HIRQ and mask, FAD range filters, four four-sector FIFO partitions, PIO and DMA with separate data authority | Mixed tracks, seek and drive timing, IRQ delivery, remaining selectors, filesystem, subcode and CD hardware identity |
| S06E | Authorized reset runs, explicit relocated projections, digest pinning, literal exclusions and guarded post-firmware entry | Matched guest entry from firmware, general relocation lifetime, additional verified roots and service comparisons |
| S06F | Call, return, skip, local origins, user and system clip, mirrored LUT and RGB sampling, two-point scaling, trapezoids, lines, mesh, half luminance, blending and erase bounds | Other texture formats and end codes, anchors, arbitrary quads, Gouraud, abort and accurate drawing and exchange |
| S06G | Fixed-point sampling, mosaic, palette offsets, two rectangular windows and timer-linked display edges | Additional normal and rotation layers, line effects, cycle slots, sprite types, color math and field captures |
| S06H | Independently assembled public guest, native replay, mutation checks, SDL3 dummy comparison and this ledger | Whole-state comparisons, wider independent guest suite and physical qualification |

The filter and indirect DMA limits are implementation bounds. Explicit device
connection routes data to partitions. The original unconfigured overlay path
requires exact module identity. A PIO drain grants no executable capability.
A scheduled CD response withholds its completion until the configured edge.
Direct and indirect SCU transfers retain one active request and an outstanding
completion must clear before the next start. Timer 0 counts visible HBlank
edges and timer 1 uses four synthetic ticks per dot. A-bus configuration
writes are latched without modelling the external electrical waits.
Preserve the six timing gaps and eight CPU exclusions in the strict gate.
