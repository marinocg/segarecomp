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
and manual vectors in the uncached ROM alias. After the digest, append up to 128
optional hexadecimal entry PCs or `destination@source_offset+length`
declarations. A copy declaration projects into low or high work RAM
and its cache-through alias. Use `table@address+length` for a reviewed
table of absolute big-endian pointers in ROM or a declared RAM window.
A ROM offset still addresses the low ROM mapping. Table declarations are
resolved after all projections. Both mirrors reserve the same backing bytes
as data. Lengths are hexadecimal byte counts.
An optional `calls@address+length` confines inferred jump and call targets
to a reviewed window. An admitted PC-relative longword load must supply the
register of a JMP, JSR, BRAF or BSRF within twelve instructions.
For register-relative branches the destination check uses the branch PC
plus four and the loaded displacement, with 32-bit wraparound.
The scan follows fallthrough,
including conditional slots, and stops at unknown register effects or a
write to the target register. The default still
requires explicit indirect roots. A range alone grants no entry.

Use `ram@destination+sha256=path` for a private, independently captured RAM
snapshot. This adds bytes to the offline compiler input only. It requires a
separate entry and the live guest must still produce the expected opcodes.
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
0 means the event budget expired. The optional second argument overrides
the default 20 million events. The no-disc profile sets a synthetic 16-tick
CD reply delay. Three private runs passed the previous command 01 stop.
Two reached a RAM-resident program with additional unresolved indirect
destinations. The third exhausted a 60 million event budget. Field counts
alone cannot establish boot, guest entry or a visible picture. Keep the
inputs, root lists, snapshots and generated units outside the checkout.

Append `disc@sha256` to the firmware generation command to require a cooked
2048-byte-sector image. Run `saturn-reset ROM [budget] image.bin` with that
build. The runner verifies the whole disc before reset. This option installs
media only. It never writes an IP or first file into RAM. The public test
uses an authored reset vector and ROM to select a partition, play the first
sector and transfer the IP by DMA. IP code reads the root directory and
requests the first file by number. Its second DMA and delayed jump lead to
the first file's sleep instruction. Two cold runs must agree on PC and the
digest of every byte of high work RAM. The test checks a different last disc
byte and missing media before execution.

The public [post-firmware route](saturn.md#one-sector-overlays) instead
loads a declared resident program directly into low RAM. It has no BIOS
dependency. The optional claim spelling after a filename is
`sha256:hex_address:decimal_code_bytes`. The digest covers the entire file,
while only an aligned prefix becomes executable. A plain digest preserves the
original all-code claim. Use a cooked or raw Mode 1 track followed by optional AUDIO tracks.
Supply every binary to the runner in CUE FILE order. Each has a separate
length and SHA-256. The shared reader limits the timeline to 360,000 sectors.
The root directory can span multiple blocks and need not start at LBA 18.
Claims still follow the directory order.
The runner hashes the entire original resource before extracting 2048-byte
payloads from raw sectors. A changed header or unclaimed byte invalidates it.

A second post-firmware path takes the IP from the disc itself.

```sh
saturn-aot "--ip=$ip_sha256:$entry_offset_hex" "$code_bytes" disc.cue \
  'BOOT.BIN;1' "$first_sha256" 'NEXT.BIN;1' "$second_sha256" > program.c
```

The digest covers the entire declared IP, including its header and literal
pool. The board copies it to 0x06002000. Only the supplied even offset and
decimal code length become executable. The IP cannot overlap any declared
overlay. The authored test enters at offset 0xe00. Guest CD commands, DMA
and delayed jumps enter the first file, return to IP and replace the overlay.
The two frame hashes, image IDs and PCs match the low-RAM route. Changing a
literal invalidates generation and replay. This starts after firmware setup.
The no-disc firmware runs do not establish an equivalent initial state.

For a post-firmware checkpoint where the first file is already resident,
replace `--ip=` with `--boot=`. The first file may span multiple sectors
within high work RAM below the reserved stack area. The producer checks
all extent overlaps and the digest of the complete file. Use a code prefix
to exclude embedded data. The runner copies the file before IP execution
and checks its live identity on entry. Later overlays retain the single-sector
contract. The test uses a 4,100-byte first file and two files of mixed media.
This preloaded profile is separate from firmware reset and guest DMA.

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

Both runners accept `frames [disc.bin ...] [--pad1 hex|none | --inputs file] [--backup file] [--cdda] [--checkpoints]`.
With `--cdda` each field reports the audio sector count and digest of the
concatenated 2352-byte frames. The viewer also queues stereo 44.1 kHz
signed little-endian PCM. Use identical input overrides to compare the
viewer and headless output. The viewer otherwise samples its keyboard.

The optional checkpoint before the frame digest hashes selected CPU registers,
RAM, pad and CD state, DMA progress, video memory and field markers in a
fixed byte order. It excludes pointers and padding. It cannot restore a
machine. The four-field SDL3 test changes one input and checks the first
affected checkpoint.
An input file contains exactly one whitespace-separated hexadecimal mask
or `none` per field. The runner samples it before scheduling the field.
With nonzero SMEM settings, the SBR2 backup appends four retained bytes
to the battery lanes and checks the combined payload with the
same SHA-256 integrity check. SBR1 remains readable.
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
logical operations, shifts, rotations, 48-bit addition, parallel X, Y
and D1 moves, conditional jumps, loops, END/ENDI and immediate or M/MC-count
data DMA. Generated DMA descriptors move one word per edge. A program
without a terminal END/ENDI fails generation.

Run the optional independent checks with the [pinned clean checkout](sh2.md).
The DSP check compares PC, A, P, LOP, three RAM words and selected status
bits for ten steps. The external process aborts on unexpected DMA or CPU
interrupt delivery. It supplies no product implementation.

```sh
python3 tests/sh2_oracle.py "$YABAUSE" --fixture build/dev/tests/sh2_fixture
python3 tests/saturn_divu.py "$YABAUSE"
python3 tests/saturn_dsp_oracle.py "$YABAUSE" build/dev/platforms/saturn/saturn-aot
```

### CPU access to VDP2 memory

A scheduled, unplanned first data access to VDP2 VRAM uses the same
synthetic one-tick bank slots as DMA. When no slot is available, the
scheduler restores the CPU and fetch cache, accounts for the wait, and
processes intervening device events before retrying. It never retries
after a previous data access in the instruction. A direct diagnostic
access can still report unavailable timing. Simultaneous CPU and DMA
grants, fetch contention and physical slot durations remain unqualified.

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
| S06A | External FRT pulses, eight-bit synchronous serial with internal timing and external clock pulses, timed asynchronous receive with parity, framing, overrun and cancellation, sound RAM, common control latch and empty cartridge identification alongside prior on-chip and cache tests | More bus widths and refresh contention, asynchronous external clocks and cache visibility cases |
| S06B | Three competing DMA levels, delayed triggers, address hold and update, direct zero-count expansion, indirect table writeback, B-bus uploads, W0C, timers, sound and CD requests, compiled DSP parallel moves, data DMA and program uploads | Further DMA endpoints and strides, DSP program replacement and re-admission, overlapping device requests and bank timing |
| S06C | Clock changes with fractional RTC carry, reset button edges, slave and sound control, system reset, software NMI, calendar, retained settings, direct digital ports and segmented digital and analog tap packets | More direct peripheral protocols and reset timing |
| S06D | Synthetic controller identity, seek and pause, TOC, Q timing, selectors, multi-sector PIO and DMA, FIFO get, delete and put, multi-file streaming and CD-DA playback, ISO navigation, nested overlay paths, file info and bounded reads | Sector timing, additional transport commands and multi-extent files |
| S06E | Authorized cold, clock-configured and media-attached reset, absolute pointer tables, low and high work RAM aliases, pinned snapshots and authored reset through IP and first-file entry | Sound CPU progress, an unmapped read, matching firmware and post-firmware guest handoff, documented service ABI and mapping lifetime comparisons |
| S06F | Linked command lists, clipping, all six texture encodings, mirrored sampling, end codes, anchors, opposing-edge quads, lines, mesh, shading, blending, indexed and RGB framebuffers with rotation readout, command-by-command execution, mid-list cancellation and swap | Exact edge coverage, erase and drawing cadence |
| S06G | NBG0–3 cells, bitmaps, palette and direct colors, line and cell scroll, mosaic, rotation tables, windows, sprite priority and calculation conditions, scheduled CPU retries and VDP2 DMA grants, color math and progressive and interlaced fields | Coefficient modes, special priority combinations, simultaneous CPU, DMA and display fetch contention, register latch timing and independent captures |
| S06H | Assembled pad probe, compiled guest ISO selection, per-field replay, whole-board comparison across budgets, portable field checkpoints on headless and SDL3 dummy | Independent guest and hardware captures for each family and complete inventory sign-off |

## Scope of the checks

The [device probes](../../tests/saturn_devices.c) supply external timer edges
only when the board declares a connected clock. Without that source the
external selection still reports unavailable timing. Sound RAM and the
common control register store guest writes. The 32 SCSP slot register banks
latch key requests together on KYONEX. Sound CPU execution, synthesis and
mixing remain outside this probe. A sound request is an explicit external event.

Firmware exception entry accepts a relocated R15 only when both stacked
words are writable work RAM. Fixed guest profiles keep their 4 KiB stack
bounds. SCU pad and illegal DMA requests have independent masks, pending
bits and vectors. The board exposes explicit inputs for these two pins.
A rejected host transfer does not synthesize a hardware fault.

The SCU chooses a runnable level at a beat boundary. Pending completions
retain their own interrupt times. Direct work RAM transfers can target
sound RAM, either VDP's VRAM and color RAM. An indirect transfer snapshots
up to 32 aligned descriptors from either work RAM before the first write.
The table can combine cartridge reads and work RAM uploads to peripherals.
Destination update advances the table pointer on completion.
The [DSP tests](../../tests/saturn_dsp.c) exercise shared MC reads, signed
multiplication, AD2, and a two-word transfer in each direction. The separate
reference comparison still covers only the original loop program.

The [CD probes](../../tests/saturn_disc.c) use a synthetic revision 1
controller without an MPEG card. The optional track map describes one
Mode 1 track followed by audio index positions. Scheduled play advances one
FAD per synthetic transport edge. A full partition stalls without consuming
a sector. An optional sink receives 2352-byte audio frames and silence in
pregaps. The SDL3 viewer can play the stream independently of SCSP synthesis. A caller providing sector subheaders must retain
one four-byte tuple per cooked sector. Each of four partitions holds four
sectors. Multi-sector file reads pause on a full partition and resume
as the guest drains the queue. The test reads six sectors, interleaves
command words with arrivals and cancels a second read. PIO and filesystem reads grant
no executable authority. A scheduled response withholds its completion
until the configured edge.

The [native guests](../../tests/saturn_guest.py) include a program that
reads active-low A, selects an ISO file number, reads a sector and sends
its first word to CRAM. The two expected frame digests are computed from
the source words independently. The [budget replay](../../tests/saturn_chunks.c)
compares both fields at the same board address in one process. Its raw
state comparison includes pointers and is unsuitable for portable saves.

The scanout buffer holds up to 704 by 512 RGB555 pixels. Both runners use
the active rectangle. Double-density interlace updates alternating rows.
During active display a VDP2 DMA beat waits for the next programmed CPU
slot in its bank or horizontal blank. Each of eight slots costs one synthetic
tick. CPU and background fetches still test for an available code per bank.
VDP1 validates the list before erase, snapshots commands and clipping state,
and issues one command per synthetic tick. Texture and shading data remain
live. ENDR prevents later commands and completion while retaining issued
pixels. The [rotation readout](https://www.infochunk.com/saturn/segahtml_en/hard/vdp2/hon/p06_33.htm)
test compares four columns in both 8-bit and 16-bit modes with a negative
half-pixel starting coordinate. Erase is immediate and individual primitives are atomic.

Preserve the six timing gaps and eight CPU exclusions in the strict gate.

### Configured reset and device boundaries

Append `--clock-set` and optionally `--region=1` to the reset command to
model a retained clock and select a region. Cold reset remains the default.
With media attached, the board schedules periodic CD reports at a synthetic
75 Hz. An unread response, a staged command or a pending completion takes
precedence. Configured runs on three authorized images reached two sound
RAM polling loops and one refused bus read. None demonstrated a firmware
handoff. Releasing sound reset does not execute the sound CPU.

Executable overlays may name an absolute path under the ISO root. Selection
of the initial file remains ordered. Backup RAM is validated before restore.
DSP program DMA changes program storage only. Fetching a changed word
requires new offline compilation. Video tests cover END with nonzero
unused fields and normal shadow priority above a background, including a
tie and a disabled receiver.

[VDP2 shadow processing](https://www.infochunk.com/saturn/segahtml_en/hard/vdp2/hon/p14_10.htm)
runs after colour calculation and offset. Tests distinguish normal shadows,
transparent shadows gated by TPSDSL and MSB self-shadow. On Linux, run
`python3 tests/saturn_sprite_oracle.py /tmp/yab` with the clean checkout
specified by `tests/sh2_oracle.py`. The two independent processes compare
priority, colour calculation index, colour data and both shadow flags for
all 526,336 palette inputs across 16 sprite types. The comparison covers
field extraction only. It does not qualify final pixels or display timing.

### Optional sound CPU for firmware reset

Build `saturn-sound-aot` and pass a private, reviewed 512 KiB sound RAM
capture followed by any explicit hexadecimal entry addresses. Redirect
stdout to a private C file and configure `SATURN_SOUND_PROGRAM` alongside
`SATURN_FIRMWARE_PROGRAM`. The capture supplies compile-time bytes only.
SMPC release reads SP and PC from live sound RAM. The board does not copy
the capture into guest memory. A changed instruction stops before execution
and a missing destination requires another offline build.

The compiler uses the common MC68000 decoder, control successors, IR,
C11 lowering and retirement timing. The scheduler carries the fraction
between sound CPU and board ticks. The authored mailbox test interleaves
SH-2 bus writes with 68000 retirement, then checks STOP, software interrupt
delivery, frame restoration and reset. The sound CPU can initialize slot,
coefficient and program registers. Register storage does not synthesize
samples. Full exception routing, SCSP DSP execution, mixing, sample accuracy
and bus contention remain open.

Two configured firmware routes now clear the initial sound mailbox and
reach another relocated SH-2 program. The earlier sound-disabled control
runs remain reproducible. Neither route proves a game boot.

## Private disc-attached boot probe

A locally authorized single-track Mode 1 disc attached to the pinned 1.00 (J) firmware
route passes CD initialization and reaches the firmware's second RAM program and relocated
service code. Three guest-visible hardware facts were missing and are now generic:
Get Copy Error (0x67) reports no error because sector copy and move are not modeled,
Reset Selector (0x48) clears one partition or, with flags 0xfc, every partition, filter
and connection, and Work RAM-H repeats every megabyte through 0x07ffffff. The firmware
then waits in its menu loop and repeats a command 0x75, 0x06, 0x01, 0x67, 0x48 probe
without issuing Play or Read File. Disc handoff remains open. Keep the disc,
firmware, generated units and snapshots outside the checkout.

Continuing that probe with the clock and region set reached the firmware's device
authentication and session queries. Four more CD block facts are modeled, each
reconstructed from the firmware's observed protocol and not yet checked against
hardware captures:

- Get Session Info (0x03) reports one session. Session 0 returns the session count
  and lead-out address, session 1 the first track and start address.
- Authenticate Device (0xe0) latches 4 for a first sector that begins with the system
  signature and 2 for any other data disc, and raises EFLS. Is Device Authenticated
  (0xe1) reports the latch, zero before authentication.
- The halfword data transfer register at 0x25898000 is the same sector port as 0x25818000.
- A guest may acknowledge the ready flag before reading the port. The buffered payload
  alone gates the transfer.

### Firmware stages and mixed-mode startup

In a firmware command, `stage@HEX_PC` starts another independently compiled
image at a declared work RAM entry. Repeat the required ROM roots, tables and
RAM claims for that stage. Up to eight images share one firmware digest and
one optional disc digest. Mappings may overlap across stages. Within a stage,
ambiguous windows and code/data conflicts still reject the whole command.
Only the master's next declared entry can advance its image. A slave reset
after the master has left the firmware image starts in the master's current
image, because that stage describes the memory the slave will execute. Otherwise
the slave starts in its own reset image. A pending slot,
exception or planned access blocks selection. Each fetch still compares the
compiled word with visible memory. Snapshots are compiler inputs only.

For post-firmware boot, the IP length can be followed by sorted, non-overlapping
`,HEX_OFFSET+DECIMAL_BYTES` spans. This leaves embedded constants unmapped.
Paired zero stack fields select the low end of high work RAM with a high RAM
vector base. A mixed-mode volume descriptor can count the whole medium, but
directories and executable extents must fit the first data track.

The replay uses 27-bit SCU DMA addressing, consecutive B-bus halfwords,
masked completion reuse, and DSP transfers involving VDP1 and sound RAM.
The VDP1 command walker preflights a list up to physical table capacity.
Three options remain experimental. The reset runner accepts
`--va2-low-mirror` for the additional low RAM alias and `--defer-slot-irq`
to sample latched external sources after the pending slot. The DSP producer
accepts `--dsp-compat` to leave P unchanged for a reserved X-bus selector.
The strict paths retain their existing refusals. No hardware qualification
or equivalence of firmware services is implied. Reaching firmware RAM code
alone does not demonstrate a disc-program handoff.

### VDP2: windows and rotation parameters

- With two windows on a layer, OR hides the pixels either window applies to and AND only those both do.
- Rotation parameter mode 3 takes parameter B where the rotation window applies and A elsewhere, so A
  everywhere when no window is enabled.

Both follow the Mednafen reference and are not hardware-qualified.

### CD block: sector rate

A data track is delivered at double speed (150 sectors a second) and an audio track at single speed
(75). The same rates appear in an independent implementation; they are not hardware-qualified, and
seek time is not modelled. A title may give a background read a fixed number of frames before it
starts the next load, so a data track read at single speed makes that load fail.

### CD block: periodic status flag, Reset Selector and Get Buffer Size

- The periodic status report carries status code 0x22 (0x23 while playing) in CR1's high byte. Firmware that polls the report treats a status byte without bit 0x20 as "not yet valid" and retries, so the flag is part of the reply, not a reset detail.
- Reset Selector with flags 0xfc clears every partition, filter and connection regardless of the partition field (firmware sets it to 0xff); zero flags still clear only the named partition.
- Get Buffer Size (0x50) reports the free blocks, 24 selectors and 200 blocks in all.
- Real-hardware agreement for these values is unverified; they are the smallest replies that let the Japanese 1.00 firmware proceed past its disc-format check.

### Firmware-to-title handoff (CD block, SH-2 and sound)

These replies let the Japanese 1.00 firmware boot a commercial disc to the title's own code.
Their agreement with real hardware is unverified except where a public CD-block command
layout is cited.

- **Initialize CD System (0x04)** never reports the disc-change flag (DCHG), with or without the
  soft-reset flag (CR1 bit 0). The firmware clears DCHG before reading the IP header and aborts if
  it is raised again. It issues the soft-reset form just before the handoff, and a title that
  then sees DCHG exits to the system menu. It always raises ESEL, which titles wait for before
  their next command (Yabause reference, not hardware-qualified).
- **Get Session Info** for session 1 reports start 0. Firmware adds the 150-frame pregap itself
  when it reads the IP sectors.
- **Play Disc (0x10)**: CR3's high byte is the play mode. The end position's sector-count flag is
  bit 7 of CR3's low byte. That form is normalized to the existing count encoding.
- **End of a play or file read:** the paused drive reports the end address, one past the last sector
  read (Mednafen reference, not hardware-qualified). This holds for a read of one sector too: a
  drive that kept reporting "playing" there left a title waiting for a one-sector file forever.
- **CD buffer:** 200 sector buffers shared by every partition (`SAT_DEPTH`). A partition may hold
  any part of them, so a title can leave a long stream buffered and start another read. A full
  buffer sets BFUL and holds the drive until a sector is freed.
- **Filters on Mode 1 discs:** a disc without subheaders compares file, channel, submode and
  coding as zero, so a file-number filter for file 0 matches (not hardware-qualified).
- **Indirect SCU DMA tables** may hold up to 256 entries before the end flag. Hardware sets no
  entry limit; 256 bounds the model.
- **Guarded stage entries:** the master advances to the next firmware stage at its entry PC only when
  that stage's code matches memory there. A title that reuses an overlay slot keeps the current stage
  while the old module still occupies the entry.
- **VDP1 zoom point outside scaled sprites:** command bits 8-11 only select the scaled-sprite zoom
  point. Other commands ignore them (not hardware-qualified).
- **VDP2 longword register access:** a 32-bit access to the VDP2 register block is two word accesses,
  high word first, each checked like a word write (not hardware-qualified).
- **SCSP timers and sound interrupts:** timers A to C count samples divided by 2^TxCTL, load a written
  count at their next clock and raise SCIPD bits 6 to 8 on reaching 0xff. Bit 10 is raised by every
  sample. Every enabled source uses its own SCILV level, and sources 8 to 10 share bit 7. A sound
  driver takes its tempo from them. Main CPU copies in MCIPD are not raised (Mednafen reference, not
  hardware-qualified).
- **SCSP slot monitor (0x100408):** MSLC selects a slot and the read returns its playback address
  bits 15-12, from the key-on tick, OCT, FNS and the loop registers in all four loop modes. Titles
  stream voice by it. The envelope of the synthesiser (ADR 0392) is not read here: a keyed slot
  reads as sustained at full level, any other as released (formula from the Mednafen reference, not
  hardware-qualified).
- **SCSP DSP work storage:** TEMP and MEMS (0x100c00–0x100e7f on the sound bus) store CPU writes,
  like COEF, MADRS and MPRO. The synthesiser runs the program over its own copies (ADR 0392), so
  these reads return what the CPU wrote. MIXS, EFREG and EXTS stay refused.
- **Get Status (0x00) during a sector transfer** answers without ending the transfer and only adds
  CMOK to the latched flags. Other commands are still refused while a sector is buffered.
- **Calculate / Get Actual Size (0x52, 0x53)** count whole buffered cooked sectors in a partition,
  1024 words each. An offset or count outside the buffered sectors, or the 0xffff forms, are
  unsupported.
- **Set Sector Length (0x60)** admits only the 2048-byte form for both directions. A code of 0xff
  leaves that direction unchanged. It raises ESEL.
- **Filesystem:** a directory record whose extent lies outside the supplied data track (an alias
  of a later audio track) stays listable for Get File Scope and Get File Info. Read File and
  Change Directory on it stop as missing.
- **SH-2:** DRCR0/1 admit their reset value. The reserved longword after DMAOR admits a zero
  store. MCR admits RMD (self-refresh) as stored state. ICR's NMIL reads the NMI pin, which idles
  high.
- **SMPC MSHON (0x00)** completes without effect. Its code is the idle sentinel, so it is
  tracked internally as 0x100.
- **SH-2 DMAC to video:** a channel beat may read or write VDP1 and VDP2 (VRAM, CRAM and
  registers, including cache-through aliases) through the external bus. A VDP2 beat waits for the
  same access grant a CPU access waits for. Other device addresses still raise a bus error.
- **SH-2 DMAC 16-byte units (TS=11)** are admitted for auto-request transfers whose addresses
  both count up, from any longword boundary (the manual asks for a 16-byte one). TCR counts longwords. The unit moves as four
  longword beats; its bus hold is not modeled (not hardware-qualified).
- **SH-2 DMAC and the raster edge:** a beat that waits for a blanking edge moves one tick after
  it, because on-chip events of a tick run before that tick's edge.
- **SH-2 reserved area 100** (0x80000000) reads the cache data array like area 110 (Mednafen
  reference, not hardware-qualified). Writes there and any use of area 101 are refused.
- **CD Get Buffer Size (0x50)** may be asked during a sector transfer, like Get Status. It leaves
  the transfer and its latched flags in place.
- **SCU indirect DMA with ADD=1** is admitted when every table span writes a B-bus device. Two
  consecutive halfwords per source longword give the same four-byte step as ADD=2. A
  cartridge-to-work-RAM span still requires ADD=2. Table addresses are masked to 27 bits like the
  channel registers. With ADD=1 a halfword-aligned span into VDP1 or VDP2 moves as halfword beats.
- **VDP1 never-written command:** an all-zero 32-byte command ends that frame's walk without
  drawing. A title can start automatic drawing before its list is complete. Hardware would
  chain zero-size sprites through cleared VRAM and draw nothing more. This approximation is not
  hardware-qualified. A written zero-size sprite is still refused.
- **VDP2 TVSTAT ODD** alternates at every field start in every scan mode, following the Yabause
  reference (not hardware-qualified). Titles wait on it while non-interlaced. Only double-density
  interlace uses the field to select output rows.
- **VDP2 bits a register does not have** in the layer enable, scroll and coordinate increment registers are
  ignored: titles write whole 16.16 values there.
- **VDP2 reserved word 0x0c** (between VCNT and RAMCTL) accepts any value and has no effect.
  Titles upload whole register images that carry a nonzero word there. Unverified on hardware.
- **SMPC SSHOFF (0x03)** of an already-held slave completes and only reasserts its reset. Titles
  issue it before SSHON. SSHON of a running slave is still refused.
- **SCU DSP:** the program data port stores at the program counter and wraps at 256. The
  high-water mark is what the start check compares against the compiled image.
- **Sound programs:** `saturn-sound-aot` accepts several RAM images separated by `--`, for
  example the firmware driver and a title's replacement driver. Each case still checks its
  instruction bytes before any effect. A PC that one image does not own is offered to the next
  image. Single-image output is unchanged.
- **Firmware claims:** staged firmware repeats its ROM claims per stage, so `--firmware`
  admits up to 65536 claims (a development path; a title is built from its map below).

### Recompilation map

A staged title is built from a byte-free [recompilation map](../product/recompilation-map.md)
([ADR 0384](../decisions/0384-saturn-recompilation-map.md)) instead of RAM snapshots:
`saturn-aot --map MAP FIRMWARE TRACK [DERIVED]` composes every image from the disc's files, the
system area, the firmware and isolated derivations, and checks every digest before admission.
SH-2 code the guest writes itself comes from derivations (ADR 0386), not from memory dumps.

Measured on one commercial disc with the Japanese 1.00 firmware (aggregate only): a map of six
stages and about 18,000 roots, cooked from the private reachability loop, is admitted with no
refused root. Three build passes materialize the pending images (two dumps), after which the
program runs its whole 1.5-billion-instruction budget to 1547 fields with Work RAM digests and
the final frame identical to the snapshot build's. No snapshot, and no byte of the title, is in
the map.

### Position-independent code (ADR 0385)

Map `code` entries compile verbatim file code once, without a guest address, and the
machine binds it wherever Work RAM holds an exact copy. Cotton 2 / BIOS 1.00 J (aggregate):
five code entries replace the per-stage file images; the generated C falls from 233 MB to
36 MB and the build reaches the same 1,547 fields at a 1.5e9 budget with identical Work RAM
digests.

### Isolated derivations (ADR 0386)

Guest-computed code is a `derived` source: one call of compiled code run on a blank SH-2 with
only the firmware, declared inputs and its own writes (`saturn-reset --derive`). Cotton 2 /
BIOS 1.00 J (aggregate): two derivations (the firmware's unpacked block and the title's low
Work RAM code, each one firmware routine call with 32 parameter words) replace both memory
dumps. The SH-2 code builds with no dump and reaches the same 1,547 fields at a 1.5e9 budget
with identical Work RAM digests. That run still links sound and SCU DSP programs compiled from
captured memory, which the map does not describe yet.
