# Sega Saturn machine outline

See the [capability inventory](saturn-capabilities.md) for what the board actually supports. The original host-driven replays below remain unit tests.
Status: [synthetic dual-CPU replay](../../tests/saturn_native.c) on the
[SH-2 slice](sh2.md). Sections beyond the bounded replay describe the design. No firmware boot, physical scanout, audio or game compatibility
has been demonstrated. Source keys refer to the [hardware ledger](../references/sh2.md).

See [startup, devices and qualification](saturn-startup-and-devices.md)
for the current S04–S06H profiles. The earlier replay descriptions below
document the original fixtures.

## Native execution boundary

Emit one SH-2 executable image set per build. Give its programs distinct
image IDs even when their guest ranges overlap. Link its translation
units once. Each processor calls the same compiled `sh2_run` with its own
`sh2_state`, active image, deadline, timing history and bus context. An
image ID identifies code, never a CPU. Both processors may select the same
image. Keep each pending slot bound to its original image and PC.

The [two-instance test](../../tests/sh2_native.c) uses two programs at
0x8000 and two explicit shared words. It compares split and grouped calls
and checks a rejected image change. The call order is fixture input.
The machine replay below replaces the scripted call order. Linking two independent outputs would duplicate
the dispatcher and page symbols. This fixture requires no symbol prefix.

## First machine fixture

Choose a Japanese NTSC console profile in 352 mode, nominally 28.6364 MHz for
both SH-2s and the VDPs (**M**, table 1.1). This gives a documented common
clock for deterministic bring-up and a single region for the proposed Japanese
target. The region choice is a project constraint. 352 mode follows CKCHG352,
whereas power-on selects 320 mode. Start **synthetically after firmware** with
that mode already selected, slave and sound CPUs held in reset, deterministic
RTC input, caches disabled, and only project-authored code and data loaded.
Specify entry, vectors, stacks, memory contents and allowed devices in the
fixture. Never infer a real BIOS handoff from those initial values.

First prove independent register files and stack activity, a bounded shared
RAM exchange and a slave release. Verify both polling and interrupt-driven
communication in each direction using the input capture paths in **D** §§5–6.
A 16-bit write to `0x21000000` signals the slave and `0x21800000` the master.
Clock switching returns the slave to reset and requires a separate restart
(**D** §3). Reject clock changes until reset sequencing is tested.

## Ownership and ordering

The partition follows **O** §§2.1–2.3, **M** and **D**. The following assignments
are design decisions.

| Component | State, events and boundaries |
| --- | --- |
| Master and slave | Two independent instances of one SH-2 variant. Each owns architectural state, pending transfer, instruction progress and local time. Each gets its own view of admitted modules. |
| SH7604 integration | Each chip owns a separate cache, on-chip RAM, interrupt controller, FRT, division unit, DMAC, watchdog and remaining internal registers. The board wires external signals. |
| CPU bus | Decode boot ROM, high and low work RAM, aliases, backup RAM and cartridge expansion. Preserve access width, identity of requester, arbitration and visible contents. Keep persistence outside CPU state. |
| SCU | Own bus routing, interrupt status, masking and delivery, DMA transfers and DSP program/data. DMA completion and CPU-visible writes are distinct events. |
| SMPC | Own processor starts, resets, clock commands, controller transactions and guest RTC. Record time inputs for replay. |
| CD Block | Own command progress, sector buffering, transfer requests and interrupt sources. Serve external disc resources after identity validation. Do not execute arbitrary sector bytes. |
| VDP2 | Own video timing, VRAM and colour RAM, bitmap/tile layers, priorities, composition and deterministic frame extraction. |
| VDP1 | Own command traversal, clipping, sprite and textured polygon drawing, drawing completion, framebuffer access and swaps. |
| Sound | Reuse the MC68000 library only after checking the MC68EC000 bus and interrupt contract. The platform owns reset, sound RAM, SCSP registers, PCM, DSP, CD-DA and synchronization. |

Use deterministic guest time on one host thread. Advance to the next observable
boundary, comparing clock domains with integer ratios and carried remainders.
Synchronize on reset edges, register accesses, competing shared-memory operations,
DMA beats, input captures, video events and interrupt sampling. Publish a write
when the bus transaction completes. Recompute affected visibility before another
master uses the result. A host budget stop between a branch and its slot cannot
admit a guest interrupt there. Replaying a fixture with different host budgets
must produce the same ordered bus events, CPU states and stop reason.

Open questions include exact oscillator ratios, contention waits, simultaneous
request priority, cache invalidation timing, interrupt priority at faults and
clock-switch latency. Resolve each with the corresponding chip specification
and a distinguishing trace before admitting dependent workloads. Until then,
stop on unmodelled collisions. A fixed host quantum and the SH-2 library's
minimum instruction counts alone cannot determine board timing.

## Disc and execution authority

Reuse the bounded disc reader and single-extent ISO9660 lookup in `libs/media`
where the layout fits. Parse Saturn system-area metadata, IP.BIN, file load
addresses and CD Block transfers inside the platform. Keep disc identity,
processor role, load events, entry roots and the active mapping in that adapter.
Produce one [ExecutableImageSet](executable-image-contract.md) per processor
(ADR 0126). Include only proven executable ranges. A filename or a successful
directory walk grants no execution authority.

The Sega CD examples give concrete design precedents:

* `platforms/sega-cd/machine/src/modules.cpp` ties a module to disc identity,
  extent, digest, bases and roots. Make those checks Saturn-specific, without
  importing the Sega CD manifest, BIOS recipe or 68000 discovery model.
* `platforms/sega-cd/runtime/scd_overlay.c` tracks writes and view changes,
  revalidates the whole candidate and checks the exact instruction. Use the
  same principle for both CPUs, on-chip and SCU DMA, and loader writes. Select
  exactly one live mapping and compiled PC. A stale continuation, mixed image,
  ambiguous selection or unmatched replacement must stop. Re-entry after
  replacement requires a verified root. No runtime decoding or generation.
* ADR 0363 separates an external disc from declared changed byte ranges.
  Preserve that separation if mods are added. Measure Saturn executable
  discovery independently before adopting any file-first policy.

The two caches do not snoop one another (**D** §7). Shared physical RAM can
differ from what a particular instruction fetch sees. Guard the instruction
view of the selected CPU. Restrict initial fixtures to proven coherent views.
Cache-through aliases, cache-as-RAM and stale instruction lines require explicit
visibility tests before admission. A host buffer comparison alone is insufficient.

## Real boot decision and qualification

Run a comparison using redistributable probes and authorized private inputs
before choosing a real boot path.

| Candidate | Evidence needed to proceed |
| --- | --- |
| AOT of user-supplied BIOS | Bound reachable ROM and copied RAM code for each CPU, exception behavior, required peripherals, build cost and unsupported services. Verify handoff against the same firmware revision without distributing it. |
| Documented native services | Inventory the service ABI, observable side effects and callback ordering. Require independent tests for each used service, explicit stops for missing calls and a maintainable provenance record. |
| Verified post-BIOS profile | Compare both register files, vectors, memory, device state and subsequent service use against authentic handoff. Limit acceptance to the verified software and firmware envelope. |

Compare licensing constraints, coverage, cost of revisions and maintenance.
A firmware choice on another platform supplies no Saturn evidence. Keep BIOS,
SDK and disc material out of source, tests and published evidence.

Qualify licensed public homebrew headlessly and through SDL3 with input and
repeatable frames before commercial investigation. The proposed first target
is **Cotton 2 for Sega Saturn**, excluding ST-V. With authorized media, privately
inventory boot layout, file placement and module replacement, both CPU roles,
BIOS dependencies, SCU and CD Block transactions, VDP1/2 usage and sound startup.
Measure title screen, attract mode and controlled gameplay separately. Follow
[commercial evidence policy](../testing/commercial-games.md). Report only
bounded classifications and milestone results. Recommend a target change only
with evidence. No game-specific code belongs in shared behavior.

## Implemented synthetic replay

The [machine](../../platforms/saturn/machine.c) is a strict C11 consumer of
one generated dispatcher. Build the dev preset and run the focused selection
from the repository root.

```sh
cmake --preset dev
cmake --build --preset dev --target sh2_fixture saturn-aot saturn_runtime
ctest --test-dir build/dev --no-tests=error --output-on-failure -R 'saturn|sh2|architecture_dependency_test|codegen_c11_layering_test|executable_image_forbidden_identifiers_test'
```

The test generates the authored `--saturn` set in sh2_fixture.cpp. Images 1
and 2 start at 0x8000, call identical read-only code at 0x8020 in their own
views and poll. Images 3 and 4 start at 0x9000 with handlers at 0x900c.
Images 5 and 6 guard two versions of high RAM at 0x06000000. Image 7 writes RAM streams and image 8 exercises byte updates and traps. No firmware is loaded.
The caller owns one stationary board with two embedded bus contexts.

* Use **M** table 1.1 at 28,636,400 Hz after synthetic startup. Zero RAM
  and registers except for explicit inputs. Master and slave VBR are
  0x00200000 and 0x00200400. Their descending 4 KiB frame stacks start at
  0x06100000 and 0x060ff000. R3 and R4 point to 0x00200800 and 0x06000010.
  R5 targets the peer. The IRQ master gets SSHON in R6 and COMREG in R7.
  Slave release restores its vector inputs. Reset clears the slave slot,
  timing history and capture latch. Diagnostic totals survive. Sound stays held.
* The only shared CPU data windows are 1 MiB each at 0x00200000 and
  0x06000000. Require natural alignment and big-endian byte order. Other
  device accesses depend on the attached CD, video and SCU resources.
  Frame entry validates the private stack and vector before either push.
* One budget unit issues one CPU boundary or consumes one device edge.
  Compare integer next-ready ticks. Ties resolve in order of SMPC completion
  (including reset), on-chip edges (master first), video, SCU DMA, master
  and slave. A held slave cannot fetch. A CPU operation is atomic at
  issue, including its bus effects. Nominal states and a scripted one-shot
  additive wait determine its next ready tick. This simplifies the proposed
  bus completion model above. No in-flight arbitration is inferred.
  A deadline refusal retains the pending slot and wait. Sleeping CPUs
  begin recovery at the later of their ready tick and the signal. No runnable CPU
  or device edge returns SH2_SLEEPING. The scheduler reserves twelve ticks plus
  the wait near integer overflow and refuses an unsafe step.
* **M** pp. 23–24 supplies SSHON and SSHOFF. Only master byte writes 2 and
  3 at 0x2010001f are accepted. Completion defaults to one tick.
  The command latch and completion counter stand in for the full SMPC protocol.
  **D** §§5–6 supplies the peer capture ports. Each chip has one coalescing
  input, assigned level 8 and vector 0x60 here. A successful CPU frame
  acknowledges one source. The generated CPU owns masking, slot deferral,
  SLEEP and RTE. This omits timer counts and software FRT status clearing.
* [SCU User's Manual](https://antime.kapsi.fi/sega/files/ST-97-R5-072694.pdf)
  chapter 2, direct mode and DMA end interrupts, supplies the A-bus to
  high work RAM route and level-0 end vector 0x4b at priority 5. The host
  supplies an aligned descriptor within a 1 KiB authored cartridge aperture
  at 0x02000000. Each tick copies four bytes. The next tick latches completion.
  Masking retains it. Capture wins a simultaneous request. Slave reset leaves
  DMA running. SCU reset cancels outstanding beats and completion, preserves
  committed bytes and restores the mask. No same-bus work RAM copy is offered.

### Guest-driven dual-CPU replay

The [dual_cpu guest](../../tests/saturn_guest.py) runs through the production
`saturn-aot` and `sat_start` path. Both processors enter the same guarded
resident image at 0x00201000. The synthetic initial R15 selects the role.
The [replay](../../tests/saturn_dual.c) provides the clock profile and four
cartridge bytes, then observes the machine. All command, mailbox, interrupt
configuration, acknowledgement and DMA register writes come from the guest.

The master starts the slave twice. Each slave configures its own FRT and
INTC, installs a capture handler and posts readiness. The master polls
readiness, posts 41 in low RAM, signals the slave and sleeps. The slave
handler reads and clears FTCSR, increments the message, writes 42 in high
RAM and signals the master. Both return through RTE with a slot. The master
stops the slave after each exchange. It then programs one level-0 direct
transfer, polls the masked completion, unmasks it and reads 0x11223344 in
the interrupt handler.

| Synthetic observation | First exchange | Second exchange |
| --- | ---: | ---: |
| SSHON write / first slave instruction | 23 / 26 | 119 / 122 |
| Slave notification / entry / first handler instruction | 58 / 65 / 74 | 154 / 161 / 170 |
| Master notification / entry / first handler instruction | 84 / 91 / 100 | 180 / 187 / 196 |
| SSHOFF write | 113 | 209 |

The last DMA write is visible at tick 228. The guest observes completion
at 230, unmasks at 235 and enters the handler at 236. Its first instruction
issues at 245. The FRT keeps ticking after SLEEP, so compare exactly 512
scheduled boundaries in chunks of 1, 7 and 512. The common digest is
`171dc5330d243b48`. The 524-byte input includes 260 bytes of code and
has SHA-256 `964835be3d44f2d3a437fc46fee2c13bd2d59b69d8aa5c5006f5775fef2067d7`.

To retain the synthetic timeline, run from the project root after building
`saturn-aot`. The guest assumes the authored stack and vector layout.

```sh
out=$(mktemp -d)
PYTHONPATH=tests:tools python3 -c 'from saturn_guest import dual_cpu
import sys
sys.stdout.buffer.write(dual_cpu()[0])' > "$out/dual.bin"
build/dev/platforms/saturn/saturn-aot "$out/dual.bin" 260 > "$out/dual.c"
cc -std=c11 -Ilibs/codegen/c11/include -Iplatforms/saturn \
  "$out/dual.c" tests/saturn_dual.c platforms/saturn/machine.c \
  platforms/saturn/cache.c platforms/saturn/chip.c platforms/saturn/cd.c \
  platforms/saturn/smpc.c platforms/saturn/scu.c platforms/saturn/video.c platforms/saturn/headless.c \
  -o "$out/replay"
"$out/replay" --trace > "$out/synthetic.csv"
```

CPU records give tick, processor, PC, next PC, next ready tick, intrinsic
states and SH-2 result. Bus records give tick, requester, address, width,
write flag and value. Addresses, PCs and bus values are hexadecimal.
The optional `sat_machine.boundary` callback runs once per successful CPU
boundary after issue. It reports the original request, grant delay, explicit
wait and bus-controller wait separately. The grant delay is already in
the issue tick. Refusals produce no CPU records. A successful reset discards
a pending grant and wake recovery. A refused reset retains them.

### Bounded timing and visibility probes

The following inputs are authored scenarios. They exercise the machine
boundary while physical measurements remain outstanding.

* With `sat_plan`, declare one fetch, read or write for the next image and
  PC. Each RAM bank tracks its next available tick. Occupancy starts at the
  grant. Only the time waiting for that grant adds CPU cycles. For example,
  a load requested at tick 1 after a five-tick reservation at tick 0 issues
  at tick 5. Its four wait states plus one intrinsic state leave it ready at
  tick 6. Deadline retries consume neither the reservation nor the wait.
  A declared operation must match the generated access. Omit the plan for
  ordinary uncontended execution. The grant matrix exercises both chips,
  both banks and fetch, read and write, with zero or four extra ticks.
  A scheduled unplanned access to occupied RAM or an external reservation
  for a cached hit stops with SH2_TIMING_UNAVAILABLE.
  Multi-access overlap and collisions
  requiring a DMA beat to move are outside this model.
* `sat_fill` snapshots 16 bytes at 0x06000000 for one chip. The explicit
  cache-through alias 0x26000000 accesses backing RAM for that line.
  Peer and DMA writes leave a snapshot stale. `sat_purge` discards only
  that chip's view. The fixture checks the original ADD #1 slot, a refused
  mid-slot image change, and ADD #2 from the replacement image after a
  clean handoff. The explicit snapshot has no replacement policy.
  A separate test uses automatic CCR fills and associative purge after
  peer and DMA writes. A failed scheduled instruction restores the LRU
  byte and any cache line replaced by its guard. This rollback applies
  to sat_run, which owns the attempted board transaction.
* The command, release, capture, SCU and wake tick inputs are external
  to CPU issue costs. The test scripts command completion at tick 3 and
  release four ticks later. A capture arrives at tick 5 or a DMA completion
  at tick 2 reaches the CPU at tick 8. Seven recovery ticks and nine nominal
  CPU entry states put the first handler fetch at tick 21 or 24, respectively.
  The test checks these times after repeated deadline refusals under all
  three budget sizes. Reset wins a tie with recovery. Ordinary SLEEP recovery is
  separate from the bounded watchdog standby test.

### Evidence limits

The native test compares budgets 1, 7 and 128 (uninterrupted for these
inputs). Ordered bus fields and terminal state yield polling
`d8c72bf29f69f66d`, capture `9b8b37f7187bff79` and DMA `943372df45a2914f`.
The digests freeze this convention. Independent assertions check 41 and 42,
stacked return PCs, issue and acknowledgement order, restored stacks and
byte visibility. See **H** §§4–5 and **D** §§3–7 for the CPU and board
boundaries. Retain the full SH-2 qualification exclusions.

No measured arbitration, cache, standby or physical delay profile
is admitted. Unknown waits and control or wake delays stop with
SH2_TIMING_UNAVAILABLE. Unknown instruction visibility stops with SH2_CHANGED
even for matching RAM. A matching visible slot must retain its original
image. Hardware qualification requires independent Japanese 352 board
traces separating intrinsic cycles from fetch, data and DMA occupancy,
peer and DMA writes before and after purge on each chip, and signal edges
through first visible fetch for release, capture and SCU wake. Synthetic
digests cannot supply these measurements.

## Authored disc and dual video replay

Run the focused selection above, or run the following against the built
generator. The same test preserves the three original board digests.

```sh
python3 tests/saturn_native_test.py build/dev/tests/sh2_fixture gcc g++ build/dev/platforms/saturn/saturn-aot
python3 tests/sh2_native_test.py build/dev/tests/sh2_fixture gcc
```

All inputs originate in the test sources. The Python driver builds a
22-sector MODE1/2048 track in a temporary directory. The generated writer
at 0xa000 consumes address/value pairs from low RAM using SH-2 loads,
MOV.W, DT and BF. Device writes pass through the board bus. The host
supplies register arguments, SCU transfer requests and interrupt masks.
There is no BIOS or commercial payload.

### One-sector overlays

See the [technical bulletins](https://antime.kapsi.fi/sega/files/Sattechs.pdf)
for the IP header and the [CD communication interface](https://antime.kapsi.fi/sega/files/ST-162-062094.pdf)
for the command vocabulary. This synthetic profile admits aligned IP
sizes from 256 through 32768, the two fixture stacks at E8/EC, first
destination at F0 and zero first-file size override at F4. The system
area is metadata only. The shared directory reader checks a one-block
root at LBA 18. An ordered external claim binds each file, address and
SHA-256. The producer preserves the disc identity and file evidence.
The test independently checks both eight-byte digests with hashlib.

The guest issues single-sector Play and Get Then Delete requests at
CR1–4 with FAD = LBA + 150. Replies and HIRQ latches are synchronous
and polled. There is no drive latency, filter network or external CD IRQ
delivery. The SCU reads the fixed data port in four-byte beats for the
declared payload only. The completion edge publishes EHST and the DMA
interrupt latch. An interrupted DMA leaves no selectable image. Require
an explicit root handoff per CPU, no pending slot and no overlapping
cache snapshot. Check the entire live range again on guarded fetch.
LBAs 19 and 20 select images 1 and 2 at 0x06000000 and leave R1 at 5
and 6. The third file has no execution authority. This replay binds
runtime sectors by compiled payload, without authenticating unrelated
disc contents.

### Display profile

Register and command references are Sega's [VDP2 manual](https://antime.kapsi.fi/sega/files/ST-058-R2-060194.pdf)
chapters 2, 4 and 11, [VDP1 manual](https://antime.kapsi.fi/sega/files/ST-013-R3-061694.pdf)
chapters 5–6 and [SCU manual](https://antime.kapsi.fi/sega/files/ST-097-R5-072694.pdf)
interrupt tables. The following timing and raster rules are fixture conventions.

* Attach an initialized video device to opt into continuous edges. Start
  at VBlank-out. Use 263 lines of 1408 active and 408 blank ticks, sample
  each visible row at HBlank-in, then enter VBlank at line 224. Equal-time
  order is draw completion, scan edge, SMPC, DMA, CPU. Master vectors
  40/41/42/4D (hex) use levels 15/14/13/2. Pending bits coalesce.
* Aligned VRAM accesses use 1, 2 or 4 bytes, palette accesses 2 or 4,
  registers 2. Synthetic readback includes configuration shadows.
  NBG0 uses a 512 by 256 indexed bitmap at zero. NBG1 repeats the same
  64 by 64 map at 0x20000 across four planes with 4-bit 8 by 8 patterns
  at 0x28000. Scroll wraps, index zero is transparent and priority zero
  hides a layer. Equal priorities favor direct RGB sprites, then NBG0.
* A PTMR trigger clears and rasterizes the back buffer immediately.
  Schedule completion one tick per visited record. Exchange a completed
  buffer only at VBlank-out. Support NEXT, ASSIGN, system clip, normal
  and distorted sprites with horizontal top and bottom, then END within
  64 records. Interpolate inclusive edges with truncation toward zero
  and use nearest lower texel indices. Bit 15 marks opaque direct color.
  Invalid lists cannot publish a buffer. This fixture excludes blending, general perspective,
  automatic erase timing, cycle-pattern arbitration or hardware pixel claim.

The reference is a sparse literal pixel grid padded with black to
352 by 224. Compare every big-endian RGB555 byte at budgets 1, 7 and 64.
The background SHA-256 is
`89fa9ca3bee77470f52597a6cb641d9d45d56e25d8f057b0f8c753bf6720b25b`.
The composed result is
`0b04be51dbb5f1bce786e4c7cd7563e8b376905989988f6fd51881663368fbc7`.
The replay also lowers sprite priority, exchanges an empty second list
and disables display. All prior physical qualification exclusions remain.

## Guest-driven headless profile

Build `saturn-aot` and `saturn_runtime` with the dev preset. The compiler
accepts a raw big-endian SH-2 resident (up to 64 KiB, entry 0x00201000)
and a decimal byte count for the contiguous executable prefix. Remaining
bytes are data. Only declare proven code. This is post-firmware input.
With no disc, omit the CUE, claims and runtime BIN. With a disc, pass
ordered pairs of ISO name and lowercase SHA-256 for the approved modules.
The one-track MODE1/2048 profile caps the BIN at 64 MiB, uses one sector
per module and overlays at 0x06000000. Run in a new output directory
and check compiler exit status before invoking the next step.

```sh
build/dev/platforms/saturn/saturn-aot resident.bin "$code_bytes" disc.cue 'BOOT.BIN;1' "$digest" > program.c
cmake --preset dev -DSATURN_PROGRAM="$PWD/program.c"
cmake --build --preset dev --target saturn-headless
build/dev/platforms/saturn/saturn-headless 2 disc.bin
```

The runner checks the entire BIN identity. It reports frame number, selected
image, decimal PC and the SHA-256 of big-endian RGB555. One million board
boundaries per frame is a runaway limit. Embedders link one generated unit
to `segarecomp::saturn_runtime`, verify the external resource, allocate a
stationary sat_headless and call sat_start once and sat_frame
with a budget. Keep the program and disc alive. SH2_BUDGET permits resume.
Unsupported MMIO and a missing compiled target stop execution.

The automated example in tests/saturn_guest.py assembles its own input.
It programs video, consumes two CD sectors through SCU level 0, polls the
first completion, takes the second interrupt and returns through RTE.
The first overlay sets R10 to 14. The IRQ slot increments it. The second
overlay writes 15 to colour RAM and sleeps. The pixel beside it changes
from black to 31 after exchange. The runner never supplies a guest jump,
interrupt mask, transfer, palette write or replacement decision.

## SH7604 board resources (S06A)

The original replay above still selects its scripted contention inputs and
one-line snapshot. The register-driven path uses per-CPU state in
[chip.h](../../platforms/saturn/chip.h). See the
[capability inventory](saturn-capabilities.md) for proof boundaries.
References H and D are in the [evidence ledger](../references/sh2.md).

* H §§7–8 and D §7. Both processors see low and high work RAM through
  the physical and +0x20000000 windows. CPU aliases do not expand SCU or
  local DMA permissions. The optional borrowed 512 KiB ROM and 1 KiB
  authored cartridge are read-only. Odd bytes at 0x00180001 through
  0x0018ffff map to 32 KiB of battery RAM. Unconnected lanes and widths
  refuse access. No open-bus value or BIOS execution is inferred.
* Each cache has 64 sets of four 16-byte lines. CCR controls replacement
  and two-way RAM. Stores write through on hits. The other CPU and DMA
  leave stale lines until replacement or purge. Check the entire candidate
  module in RAM and against resident cache lines before selecting it.
  The generated instruction guard checks the current fetch view.
  The prefetch pipeline and physical fill costs remain unmeasured.
* H §§4–6 and 9–13. Each enabled chip event consumes one board boundary.
  At equal ticks a command precedes local devices, then video, SCU and
  CPU issue. Master local events win a tie with slave events. This order
  and the single-tick DMA grant are synthetic. At one local edge validate
  DMA before advancing FRT, capture, watchdog, serial and refresh state.
  INTC uses table 5.4 priority order and device flags survive acceptance
  until cleared at the source. The original unconfigured capture fixture
  still uses its fixed external vector. The first FRT access selects the
  register path. External timer clocks, DMA bursts and unmodelled device
  windows remain unsupported.
* The divider computes immediately. The 39-cycle busy interval is open.
  A partial overflow remainder and an interrupt-enabled partial quotient
  cannot be read as final results. The watchdog uses keyed writes and a
  synthetic oscillator recovery interval. SCI supports internal-clock
  asynchronous 8N1 with a transmit callback and explicit peer characters.
  BSC covers basic data waits and refresh comparison. UBC covers CPU
  data conditions, including optional channel B data matching.
  Instruction breakpoints, real bus ownership and pin timing remain open.

### Battery file and verification

Append `--backup battery.sbr` after the frame count and optional disc.
A missing file initializes all lanes to FF. Existing files must contain
ASCII SBR1, 64 lowercase SHA-256 hex digits over the payload, then
exactly 32768 bytes. The runner replaces a save only after a successful
run via a sibling staging directory. Use one writer per file. This is a
raw lane store without BIOS filesystem formatting.

Run the focused tests above. The disc-free second program in
[the guest probe](../../tests/saturn_guest.py) uses the product compiler
and runner twice. It increments a battery byte and records cache RAM,
a copied longword, division, timer, watchdog, serial, wait and breakpoint
register observations. The Python side checks every lane and rejects
truncation, trailing bytes, bad magic and changed contents.

On Linux with GCC run `python3 tests/saturn_divu.py "$YABAUSE"` using the
clean pinned checkout described in tests/sh2_oracle.py. The independent
process compiles unmodified sh2core.c. Compare 2048 signed cases per
dividend width to both the board registers and integer arithmetic. This
checks defined in-range quotient, remainder and overflow status only.
The emulator is external and never linked into the product.
