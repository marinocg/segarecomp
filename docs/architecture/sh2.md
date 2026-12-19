# SH-2 static recompilation contract

Status: bounded SH7604 instruction slice. This is a CPU library and a generated C11
execution interface. No Saturn or 32X machine is required. Lettered references point
to the [evidence ledger](../references/sh2.md).

## Decode and admission

The SH7604 map (**H** tables 2.12–2.18) is authoritative. Fetch a complete aligned
16-bit instruction from the producer's big-endian image at build time. Keep the
execution address and byte offset alongside the decoded form. Bits 11–8 and 7–4
are encoding fields, so e.g. JMP uses bits 11–8 even though its operand is called
Rm in the manual. Only operands relevant to the specific form are meaningful.

The [independent form inventory](../../tests/sh2_forms.txt) expands to 8 fixed words, 47 forms with four variable bits,
79 with eight, and 8 with twelve. This gives 142 distinct forms, 53,752 legal
words and 11,784 holes. A form identifies opcode and addressing mode, independent
of register numbers and displacement values. The map contains no unresolved
words under the documented-encoding policy. Silicon aliases are a separate question.

* SH-1 shares much of the encoding space. SH-2 adds e.g. BT/S, BF/S, BRAF,
  BSRF and the long multiply instructions (**S**). Never select SH-1 by inference.
* SH-2A has non-delayed calls and returns and some 32-bit instructions (**A**).
  SH-4 includes floating point (**F**). Selected counterexamples carry an explicit
  other-variant tag. All holes, including unlabelled later encodings, stop as
  illegal on SH7604. A second word cannot rescue an illegal first word.
* The decoder in `libs/cpu/sh2` assigns a typed effect, transfer kind, slot
  permission and nominal state counts. Legal forms without lowering retain
  their name and reject effect. Classifying an encoding never proves that an
  address contains code or that its execution has independent validation.

The C11 emitter consumes [executable images](executable-image-contract.md).
Only pass mappings certified as executable by the producer. Keep literal pools,
compressed resources, jump tables and disc extents outside those ranges. Literal
reads use the data bus. Runtime selection uses the active build-local image ID
and exact 32-bit PC. Pages partition emitted functions for compilation. Within
a page each PC selects a compiled case or a diagnostic. Direct targets are
constants, indirect targets come from guest registers, and both must resolve
through that same finite set. No dispatch consumes an instruction stream.

## Execution and ownership

| Owner | State and contract |
| --- | --- |
| SH-2 architectural state (**H** §2.1) | R0–R15 (R15 is also the exception SP), PC, PR, GBR, VBR, MACH and MACL are 32-bit values. SR has T at 0, S at 1, interrupt mask at 4–7, Q at 8 and M at 9. Supply zero for reserved bits. CMP/EQ updates T alone. |
| SH-2 continuation | PC denotes the next instruction to execute. The pending flag and captured destination survive a budget stop. A zero destination is representable. Cycle accounting belongs to the individual CPU. |
| SH-2 events | The core owns instruction-boundary sampling, masks, pending slots, exception frames, RTE and sleep. See **H** §§4–5 and 14.3. |
| SH7604 integration, deferred | Per-chip cache and internal RAM, bus state controller, interrupt controller, free-running timer, division unit, DMAC, watchdog, serial, break and standby registers. Keep MMIO division distinct from DIV instructions. Keep on-chip DMA distinct from board DMA. |
| Machine adapter | Supplies the bus, active image, instruction visibility check, clocks, reset, external interrupt wiring and event order. Unmodelled peripheral accesses must fail. Neither board-specific register maps nor processor roles belong in the decoder. |

The initial data path covers NOP, MOV register and signed immediate, indirect
byte/word/long loads and stores, PC-relative word/long loads, EXTS.B/W, ADD
register and immediate, SUB, AND, OR, XOR and CMP/EQ register forms (**H**, **S**).
Compute register results modulo 2³². Loads sign-extend narrow values. Stores
truncate to width. The bus exchanges guest integers and a width in bytes.
An unsuccessful operation must leave memory and devices unchanged. Alignment
is checked before calling the bus. A failed load cannot modify the destination.

## Addressing extensions

MOV predecrement stores read the original data register, compute the decremented
address modulo 2³² and commit the base update after a successful access.
A self-store therefore writes the original value. Postincrement loads use the
original address. If both operands name one register the loaded result wins.
A rejected bus operation leaves the registers, slot and cycle count resumable.
These are retryable project stops, when no defined bus cycle has completed.

Indexed transfers add R0 to the register base before any destination write.
Displacement transfers scale the unsigned four-bit field by width. Byte and
word forms use R0 for data, long forms encode both registers. GBR forms use
R0 and an unsigned eight-bit displacement scaled by width. MOVA writes the
aligned PC base plus four times the displacement to R0 without touching the
bus. Its delayed base follows the same rule as MOV.L literals below.

## Byte operations and special registers

TST.B reads one byte at GBR + R0 and sets T on a zero masked result.
AND.B, OR.B and XOR.B preserve SR. They request an ordered byte read and
write through `update_byte`. The decoder supplies masks for the replacement
`(old & keep) ^ flip`. TAS.B uses Rn, requires the bus lock, sets bit 7 and
sets T if the entire original byte was zero. The bus owns arbitration.
A bus unable to provide the required transaction must return
`SH2_UPDATE_UNAVAILABLE` before effects. A failed operation commits neither
read side effects nor a write. No retry through separate bus calls is safe.

LDS/STS transfer MACH, MACL and PR. LDC/STC transfer SR, GBR and VBR.
Only SR is masked (0x3F3). Longword transfers commit predecrement stores
and postincrement loads after a successful aligned access. A call slot sees
the link. An RTS slot may replace PR without changing the captured target.

A successful LDC to SR publishes the new interrupt mask at retirement.
All register and memory forms of LDC, STC, LDS and STS inhibit interrupt
acceptance at the next instruction boundary (**H** table 4.10). The
inhibition survives a budget stop. A failed instruction cannot consume
it. A slot write to T cannot redirect the transfer. Device synchronization
and pipeline latencies in **H** §5, figure 5.12 remain open.

## Multiply, accumulate and divide steps

MUL.L, MULS.W and MULU.W replace MACL alone. Word products ignore the
upper operand halves. DMULS.L and DMULU.L replace both halves. CLRMAC
clears both. Widen signed operands by subtracting the sign bias after
flipping the sign bit. The product fits in signed 64 bits, including the
square of the signed minimum. Use unsigned addition for wrapping MAC.

MAC.W and MAC.L use an ordered pair of stable, side-effect-free reads.
The fixture follows **S** operation order (Rn then Rm). Equal registers
select consecutive addresses and advance twice, including at address wrap.
Precheck alignment of both addresses. Reject device reads, changing views
or unsupported restart semantics with `SH2_PAIR_UNAVAILABLE` before effects.
A failed second read can repeat the first only under this contract. Commit
register increments, accumulator and cycles together after success. This
models a resumable host stop. Architectural fault entry and observable
hardware read order are still open.

With S clear, accumulate modulo 2⁶⁴. With S set, clamp MAC.W to signed
32 bits and preserve MACH per the SH-2 operation annotation. Clamp MAC.L
to signed 48 bits and sign-extend the result. Require the initial high
half to be the sign extension of its low 16 bits, otherwise stop with
`SH2_MAC_CONTEXT` before access. The [ledger](../references/sh2.md)
records the disputed contexts and separates manual and emulator evidence.

DIV0U clears Q, M and T. DIV0S sets Q and M from the Rn and Rm signs and
T from their difference. DIV1 shifts T into Rn before reading Rm, including
when they alias. Subtract if old Q equals M, otherwise add. New Q is the
original Rn sign XOR M XOR borrow or carry. T reports equality of new Q
and M. Zero divisors follow these same steps. No host division is involved.

## Register arithmetic and T

The decoder assigns CPU effects and normalizes implicit R0 operands and shift
counts before C11 emission. CMP/EQ sign-extends the immediate. AND, OR, XOR
and TST use eight unsigned bits. CMP/STR compares corresponding byte lanes.
SWAP.B preserves the source's high half and XTRCT takes the middle word pair
from the concatenation of source and destination.

ADDC, SUBC and NEGC consume the original T. The generated unsigned 64-bit
intermediate holds either an exact sum or a modular difference. A result above
UINT32_MAX indicates carry or borrow for these operand ranges. ADDV and SUBV
use original and result sign bits. Signed comparisons bias the sign bit before
unsigned comparison. No guest signed overflow is evaluated in host C.

Single-bit shifts and rotates publish the outgoing bit. ROTCL and ROTCR read
the prior T before replacing it. SHAR explicitly reinserts bit 31. Shifts by
2, 8 and 16 preserve T. No operation in this group modifies any other SR bit
or touches the data bus. See the [register checks](../references/sh2.md#register-arithmetic-evidence).

## Transfers and stops

For an instruction at P, BF and BT either continue at P + 2 or jump to
P + 4 + twice the signed 8-bit displacement. BF/S and BT/S select their
destination using the original T, including P + 4 for fall-through after
the slot. BRA and BSR use signed 12-bit displacement with the same scale
and base. JMP and JSR capture the register, RTS captures PR. BSR and JSR
set PR to P + 4 before the slot. BRAF and BSRF capture P + 4 + Rn modulo
2³². BSRF publishes the same link as BSR. The next instruction at P + 2 runs once
and cannot redirect that saved target by changing a register or T (**S**).

For a PC-relative literal use instruction address + 4 ordinarily, or captured
destination + 2 in a slot. Align this base down to four for MOV.L, then add
the unsigned displacement times the access width. See the [disagreement
and independent checks](../references/sh2.md#independent-checks-and-disagreements).

Undefined words and PC writers in a taken slot cause illegal slot entry
(**H** tables 4.1 and 4.11). If an untaken delayed conditional has an
illegal slot or an otherwise eligible event at the slot boundary, stop
with `SH2_UNSUPPORTED_SLOT`. Priority in that context is unresolved.
Distinguish a missing compiled slot, unsupported legal slot, changed bytes, and access fault.
A stop before slot retirement preserves the branch's effects, including PR
and pending destination. Capture the active image ID and slot PC when scheduling a delayed transfer.
On resume compare both before dispatch or byte verification. A mismatch returns
`SH2_SLOT_MISMATCH` without retiring or discarding the pending transfer.
The caller can restore the original selection and PC and retry. After the slot
retires the caller can select the target image at the captured destination.
Its own byte guard still applies. These identities are local to one compiled set.
Never service an interrupt or grant another instruction in place of that slot.

Immutable mappings rely on producer immutability. For byte identity, the
guard must compare the expected word with instruction-visible bytes at every
entry without MMIO side effects. A missing guard or mismatch stops before
execution. This detects a modified instruction on entry. It does not prove
whole-module coherence. Limit this profile to a single selected mapping at
a time with an unambiguous fetch view. Reject cache-sensitive or overlapping
live replacement until [platform selection](saturn.md) can prove that view.

## Exception and event boundaries

Use the CPU state inputs at positive-budget instruction boundaries. An
accepted event returns `SH2_EVENT` before the first handler instruction.
The caller selects a compiled image for the handler and resumes. Missing
code still returns a missing-entry stop. A zero budget leaves requests
untouched. Event delivery and reset have no hardware timing claim.

| Source in priority order | Saved PC or reset action | Vector |
| --- | --- | --- |
| Power-on or manual reset | Read PC then SP at absolute addresses 0/4 or 8/12 | 0/1 or 2/3 |
| CPU address error | Next PC after the last completed instruction | 9 |
| NMI | Next PC, raise mask to 15 | 11 |
| Accepted maskable interrupt | Next PC, raise mask to supplied level | Supplied byte |
| TRAPA | P + 2 | Unsigned immediate |
| Undefined word | P | 4 |
| Illegal slot after a taken transfer | Captured destination | 6 |

The machine presents one arbitrated maskable level (0 deasserted, 1–15
active) and vector. An equal or lower level stays masked. Level requests
remain asserted until the machine changes them. NMI is a latched edge.
Reset clears pending transfers, sleep, inhibition and latched requests.
Clear VBR and set SR to 0xF0. Clearing unspecified SR bits and retaining
other unspecified registers is a deterministic project convention.

The frame callback must stage SR at SP − 4, saved PC at SP − 8 and
then read the handler at VBR + 4 × vector, including any write alias.
Commit all three accesses or none. Reject misaligned frames, partial
writes and faults during entry with `SH2_FRAME_ERROR`. Never recursively
construct another frame for a host failure. RTE reads PC and SR through
the ordered pair contract. It restores masked SR and advances SP by 8
before its slot, then dispatches the captured PC through the active image.

An odd fetch address raises vector 9 with the offending PC. A regular
data bus may return `SH2_ADDRESS_ERROR` only for a completed access with
defined effects and a defined read value. Retire the instruction and latch
the error until the next eligible boundary. Unaligned data accesses
rejected before the bus, unknown device effects and host failures remain
diagnostic stops. Without a frame callback, retain the original illegal
instruction and alignment diagnostics.

SLEEP in ordinary sleep mode advances PC once and returns `SH2_SLEEPING`.
Repeated calls consume no cycles until an eligible interrupt or reset.
A latched DMA address fault uses vector 10 after CPU address errors and
before interrupt sampling (H table 4.3). Refused frame entry retains the
request. Reset discards prior transfer identity as well as pending events.
The board owns standby recovery. SLEEP inside a slot remains unsupported.

In tests/sh2_native.c, conditional_events distinguishes taken and untaken
BT/S and BF/S even with identical successors. wake_retry checks deadline
refusal, NMI against a masked line and both failed RTE reads. The
accumulator_boundaries cases complement mac_faults and saturation using
aliased registers, upper-bit corruption and unsaturated carry and borrow.
These are authored checks. Untaken illegal-slot priority, partial frame
writes, noncanonical saturated MAC.L and order-sensitive reads remain open.

### Transaction replay and independent capture

A committed slot, exception or reset clears the saved slot identity and
destination. A refused frame preserves the continuation and the request.
The Saturn adapter preflights both operands or all three frame addresses
against occupied RAM before touching data or cache state. Retry after the
reservation expires. The observer sees successful transactions in logical
order at one scheduler timestamp. This includes cache hits. These records
describe the adapter contract only. They cannot establish external bus order
or elapsed hardware cycles. The IRQ and DMA replay digests now include the
pushes, vector reads and RTE pops.

Build the [standalone probes](../../tests/sh2_probes.py) with
`python3 tests/sh2_probes.py /tmp/sh7604`. The output contains 37 authored
big-endian RAM images and a SHA-256 manifest. The native Saturn test compiles
only the first 32 bytes of each image, loads its data unchanged and checks
the state through the test instruction or handler entry. The existing oracle
count excludes these probes.

For independent capture, use an isolated SH7604 debugger target with writable
high RAM, cache disabled, multiplier enabled, slave held and other bus masters
idle. Start each image from a fresh setup. Load 2048 bytes at B = 0x060ff800
and execute at B with interrupts masked. The probe replaces VBR, SP and SR.
It has no return path. Use external observation without single-stepping
between branch and slot. The instruction under test starts at B+0x18.
A normal exit loops at B+0x1c. Each installed exception vector v loops at
B+0x500+4v. Record the first entry before letting the loop run.

| Input | Distinguishing observations |
| --- | --- |
| bt/bf, both T values | The displacement is zero. Compare ordinary illegal entry (4) with slot illegal entry (6), and saved PC B+0x1a with B+0x1c. Capture the saved PC and SR at B+0x7f8 and B+0x7fc. Record any other outcome separately. |
| sleep and sleep slots | Record whether sleep or a vector comes first. After confirmed sleep, pulse NMI once and inspect vector 11 and the saved PC. Repeat with the pulse before SLEEP as an early-wake control. |
| mac2/mac4 | Capture MACH, MACL, SR, R1, R2 and both operand addresses in order. With S clear check full-width carry or borrow. With S set distinguish preserved MACH from setting bit 0 for MAC.W, and sign extension from truncated high bits for MAC.L. The flip cases invert MACH bit 31 before execution. |
| alias0/alias1 | Distinct operands start at B+0x80 and B+0x90. Aliased reads use consecutive elements from B+0x80. Check both increments. A product alone cannot establish read order. |

Keep raw traces separate from predictions. Include the binary digest, board
revision, region, clock, initial state, event edges, capture method, cycle
uncertainty and repeated observations. No physical capture is bundled.
Keep disputed stops until independently reviewed.

## Timing and qualification

The finite instruction budget can split a delayed branch from its slot.
The default counter charges nominal states for each retirement. Each
conditional has a taken and a fall-through cost. Each slot pays its own
cost. The [timing evidence](../references/sh2.md#timing-evidence)
distinguishes issue distance from measured hardware latency.

Set `deadline_enabled` for an inclusive absolute `deadline`. A step that
would exceed it returns `SH2_DEADLINE` before bus or architectural effects.
Arithmetic overflow takes priority. A retry preserves slot identity, load
history and unconsumed waits. The caller supplies aggregate extra states
for the next instruction or accepted event in `wait_states`. A successful
commit consumes them once. For variable latency, step one instruction
at a time and supply a new estimate before each boundary. If the mapping
or event changes on retry the caller must recompute the wait. Only use
known additive waits. Overlapping bus occupancy remains unmodelled.

The interlock switches are per CPU. Set them at initialization and keep
them fixed across calls and image changes. Both assume one-state fetch
and data access with no competition between them. The default Saturn
scheduler continues to use nominal instruction costs.

- `load_interlock` tracks the destination of memory and literal MOV loads
  and register STS from MACH or MACL. The next supported register ALU,
  shift, move or store adds one state for a matching source or destination.
  The next load checks only the address registers. A NOP clears the hazard.
  Unsupported ordinary pairs return `SH2_TIMING_UNAVAILABLE`.
- `multiplier_interlock` models issue spacing with the multiplier enabled.
  MULS/U.W and MAC.W leave one state of delay before a first-MA consumer.
  MUL.L, DMULS/U.L and MAC.L leave three. Each intervening NOP removes one.
  A consumer accessing the unit in its second MA stage needs one fewer
  state, down to zero. This applies to long products and both MAC widths.
  Register STS, LDS, CLRMAC and word products use the first MA stage.
  This profile counts two issue states for the two-MA MAC pipeline before
  stalls. The default isolated MAC cost remains three. Enable both switches
  for a register STS followed by a GPR consumer. Memory transfers of MACH
  or MACL and additional waits while the unit is busy are unqualified and
  return `SH2_TIMING_UNAVAILABLE`.

A successful retirement advances the countdown. Budget stops, refused
accesses and deadlines preserve it. Successful reset clears both histories.
Reset with a deadline or pending waits stops before reading either vector
word. The event tests count from accepted CPU boundary to handler entry,
before fetching the handler. They vary stack and vector waits as a single
additive charge. These checks exclude signal delivery and oscillator delays.

### Reproducing timing inputs

Run the fixture with an existing empty output directory.

```sh
mkdir -p /tmp/sh2-rows
build/dev/tests/sh2_fixture /tmp/sh2-rows tests/sh2_oracle.txt
```

The [fixture](../../tests/sh2_fixture.cpp) emits `sh2-timing.bin` alongside
the C11 sources. Its 402 big-endian rows are 16 bytes each. Row i starts
at 0x06040000 + 16i. Load the binary at that base. A row is a debugger
snippet. Stop after the successor with an execution breakpoint at row
offset 2 × (gap + 2). Never run through into the literal at offset 12.
The native mapping ends at the same breakpoint.

| Rows | Outer index | Middle index | Inner index |
| --- | --- | --- | --- |
| 0–149 | MOV.B/W/L indirect, MOV.W/L literal | SUB, MOV, unrelated ADD, SHLL, XOR, store, load by address, overwrite load, CMP/EQ, ADD immediate | 0–2 NOPs |
| 150–401 | MULS.W, MULU.W, MUL.L, DMULS.L, DMULU.L, MAC.W, MAC.L | STS MACH/MACL, LDS MACH/MACL, CLRMAC, MULS.W, DMULS.L, MAC.W, MAC.L | 0–3 NOPs |

Use aligned scratch memory for R0–R4, distinct addresses for the paired
reads, zero initial accumulator and SR.S clear. For load rows ensure the
loaded value is also a readable aligned address for the dependent load.
Check the mapping of low addresses 4 and 0x40000 before using the literal
rows. Use the same initial conditions across spacing controls. Record
external waits separately and compare issue distances with the
[manual-derived predictions](../../tests/sh2_timing.c). Keep physical
measurements separate from generated replay.

### Completion check

The fast native test emits a JSON matrix for every form. It checks all
word classifications and both nominal costs, reconciles generated cases
with admission counts and replay addresses, and compares independent
trial totals. The separate completion check runs the same test and
returns nonzero while any required evidence is missing.

```sh
python3 tests/sh2_native_test.py build/dev/tests/sh2_fixture cc --require-complete
```

## Conformance boundary

Keep the full-word classification gate separate from semantic replay. Compare
the generated program against independently produced numeric cases from
[the pinned oracle](../../tests/sh2_oracle.py), including register preservation,
flags, PC, PR, nominal cycles, bus addresses, widths and values. The reproducible inputs use
seed `0x7604 + 17 * row + trial` and explicit signed-boundary values. Use [manual fixtures](../../tests/sh2_native.c)
for slot literals, exclusions and negative stops. Never count source comparisons or
a successful C compilation as timing or exception validation.

All 142 forms have bounded native fixtures. Completion still requires independent
evidence for each relevant context, including aliasing and update order, interrupt boundaries, exact exception frames,
sleep/resume and timing under documented conditions. Keep gaps visible even
when a fixture reaches its expected final PC.
