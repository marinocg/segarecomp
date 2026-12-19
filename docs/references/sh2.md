# SH-2 and Saturn evidence ledger

Consulted 2026-12-17. These references support the [CPU contract](../architecture/sh2.md)
and [Saturn outline](../architecture/saturn.md). Only project-authored fixtures belong
in the tree. A source comparison is weaker evidence than executing an independent test.

## Primary references

* **H** · Hitachi, [SH7604 Hardware Manual](https://antime.kapsi.fi/sega/files/sh7604.pdf),
  ADE-602-085C, rev 4.0, September 19, 2001. §2.1, figures 2.1–2.3 define the register file.
  Tables 2.12–2.17 give instruction fields, effects and minimum states with qualifications.
  Table 2.18 (printed pp. 42–44) is the SH7604 operation code map. Cross-check the
  second conditional branch row against table 2.16 and **S** for the high bytes
  `8D` and `8F`. For the delay property use table 4.1 and **S**. The descriptions
  of BT and BT/S in table 2.16 appear swapped. §2.5 distinguishes power and execution states. Table 4.1 notes 1–2
  distinguish delayed transfers from all PC writers, §§4.5.2–4.5.4 distinguish trap,
  illegal slot and ordinary illegal entry. §5 covers interrupt control. §1 lists
  the chip modules, §7 covers external bus access.
* **S** · Renesas, [SH-1/SH-2/SH-DSP Software Manual](https://www.renesas.com/en/document/mas/sh-1sh-2sh-dsp-software-manual),
  REJ09B0171, rev 5.00, June 30, 2004. Use only the SH-2 column of §§5–6.
  §§6.1.6–6.1.13 cover conditional branches and relative transfers, including which
  processors have delayed conditional forms. §6.1 JMP and JSR (printed pp. 173–176)
  describe register capture and link ordering. ADD, SUB, AND, OR, XOR, CMP/EQ,
  EXTS, MOV, NOP and RTS entries specify the initial data path and return semantics.
* **P** · Hitachi, [SH-1/SH-2/SH-DSP Programming Manual](https://retrocdn.net/images/3/35/Hitachi_SuperH_Programming_Manual.pdf),
  ADE-602-063C, rev 4.0, May 13, 1999. MOV immediate description, p. 189,
  specifies unsigned scaled literal displacement, long alignment and the special
  delayed-branch base discussed below.
* **A** · Renesas, [SH-2A, SH2A-FPU Software Manual](https://www.renesas.com/en/document/mas/sh-2a-sh2a-fpu-software-manual),
  rev 3.00, July 8, 2005, §§6.3.16, 6.3.21, 6.3.31. Negative examples include
  JSR/N @Rm (`4m4B`), MOVI20 (32 bits) and RTS/N (`006B`, detailed instruction
  entry). The summary table disagrees on RTS/N. Neither candidate is valid in **H**.
* **F** · Renesas, [SH-4 Software Manual](https://www.renesas.com/en/document/mas/sh-4-software-manual#page=181),
  rev 6.00, September 13, 2006, floating-point instruction table, FADD FRm,FRn
  (`Fnm0`). This encoding is outside the SH7604 map.
* **O** · Sega, [Saturn Overview Manual](https://antime.kapsi.fi/sega/files/ST-103-R1-040194.pdf),
  ST-103-R1-040194, §§2.1–2.3. Hardware partition, main CPUs, memory, sound CPU,
  video and control devices. This preliminary overview does not settle bus timing.
* **M** · Sega, [SMPC User's Manual](https://antime.kapsi.fi/sega/files/ST-169-R1-072694.pdf),
  ST-169-R1-072694, tables 1.1–1.2, p. 3. Reset holds, clock selection,
  NTSC 352 mode and controller responsibilities.
* **D** · Sega, [Sega Saturn Dual CPU User's Guide](https://antime.kapsi.fi/sega/files/ST-202-R1-120994.pdf),
  ST-202-R1-120994, §§1, 3–7. External contention, independent stacks, clock-change
  reset, slave release, FRT signalling, cache-through access and invalidation.
* **X** · Sega, [32X Hardware Manual](https://consolemods.org/wiki/images/e/e9/32X_Hardware_Manual_1994_Sega_text.pdf#page=62),
  1994 edition, shared bus and boot descriptions (PDF pp. 62, 79–80). The two
  SH-2s have platform-specific bus and startup requirements.

## Independent checks and disagreements

* **Executed reference** · [Yabause](https://github.com/Yabause/yabause/blob/7e38821dbac265490f115e163c523a939acda759/yabause/src/sh2int.c)
  `7e38821dbac265490f115e163c523a939acda759`, GPL-2.0-or-later. The test-only
  [generator](../../tests/sh2_oracle.py) can drive the interpreter's SH-2 decode,
  register state and memory callbacks in isolation. Keep this executable separate.
  In SH2bra, SH2delay, SH2movwi and SH2movli a taken slot literal uses target + 4
  before alignment. Exclude that shape from the Yabause comparison. Independent
  replay checks nominal CPU cycle deltas. Hardware timing, waits and exceptions
  remain unverified.
* **Source check** · [MAME](https://github.com/mamedev/mame/tree/a2b4e547abd9ac3ddc58fa78adcde8d08960f759/src/devices/cpu/sh)
  `a2b4e547abd9ac3ddc58fa78adcde8d08960f759`, BSD-3-Clause headers on the inspected
  files. In `sh2.cpp` lines 288–319 the interpreter updates PC to the pending
  destination before executing the slot. In `sh.cpp` lines 1129–1141 MOVWI and MOVLI
  add two before any long alignment. The zero delay sentinel limits that observation
  to nonzero targets. The framework exposes state and exception entry but requires
  a device and address-space setup. No DRC result was used.
* **Source check** · [Beetle Saturn, Mednafen-derived SH7095](https://github.com/libretro/beetle-saturn-libretro/tree/0094b49fc0c01acb6d6636506559ed6c7378ae1f/mednafen/ss)
  `0094b49fc0c01acb6d6636506559ed6c7378ae1f`, GPL (see COPYING).
  `sh7095.inc` lines 4794–4886 set up the destination and slot pipeline.
  `sh7095_ops.inc` line 2183 advances PC by two, lines 123–138 use that
  base for the literal. Its pipeline, cache and pending exceptions make it a useful
  second reference, with considerably more board state needed for isolated replay.

Use **P** and the two agreeing source checks for the taken slot base. The untaken
case follows sequential execution in **S**, BF/S and BT/S operation descriptions.
Hardware confirmation is open. A distinguishing probe should place different word
values at target + 2 and target + 4, test long literals with a four-byte-aligned
target, and repeat with both T values. Record the observed architectural results
and board revision before promoting this to a hardware-backed claim. No source
inspection settles interrupt or exception priority on an untaken delayed branch.

**Encoding discrepancy.** In Yabause's `decode` group zero, the fixed instructions
CLRT, NOP, RTS, SETT, DIV0U, SLEEP, CLRMAC and RTE are also accepted with a
nonzero bits 11–8 field (120 extra words). **H** table 2.18 fixes that field to
zero. Treat the aliases as reserved. Whether any physical stepping executes an
undocumented alias remains outside the supported ISA.

## Addressing evidence

Use **S** §6 MOV, MOV.L and MOVA, and **H** tables 2.12–2.18 for operand
fields, scaling and nominal states. The [Hitachi SH-1/SH-2 Programming Manual,
third edition (1995), §6.36](https://www.bitsavers.org/components/hitachi/superH/1995_SH1_SH2_Programming_Manual_3rd_Edition.pdf#page=118)
explicitly gives destination + 2 for a delayed MOVA before alignment.
The native fixture distinguishes this from destination + 4. Keep this
context outside the Yabause agreement count for the same reason as literals.

The pinned Yabause sh2int.c functions SH2movbm, SH2movbp, SH2movlm,
SH2movlp and SH2mova cover update ordering and ordinary address formation.
The expanded replay compares R0 as well as R1–R3 and preserves the original
31 instruction pairs and seeds. The additional 50 pairs include displacement
limits, overlapping operands and wraparound. Use tests/sh2_oracle.py with
--fixture to compare the catalog and regenerate expectations in memory.
Manual negative tests exercise access failures separately from emulator replay.

## Register arithmetic evidence

Use **S** (rev 5.00) §§5–6, SH-2 data transfer, arithmetic, logic, shift and
system control rows. Check the individual ADDC, SUBC, NEGC, ADDV, SUBV, CMP,
DT, MOVT, CLRT, SETT, SWAP, XTRCT, EXTU, NEG, NOT, TST, AND, OR, XOR, ROT
and SH instruction descriptions for T and width rules.

The pinned Yabause sh2int.c routines include SH2addc, SH2addv, SH2cmpstr,
SH2negc, SH2rotcr, SH2shar, SH2subc, SH2subv and SH2xtrct. Replay appends
63 pairs to the 81 existing pairs, each with eight trials. Tests compare all
registers, SR, successor PC and nominal cycles and require no data access.
The authored alu_edges fixture independently checks both T inputs, carry and
borrow across boundary pairs, byte-lane matches, bit positions 0/15/16/31,
DT reaching zero, negative immediate comparison and high-half preservation.
Hardware pipeline timing remains open.

## Byte and special-register evidence

Use **H** tables 2.14 and 2.17 and **S** §6 descriptions of AND.B,
OR.B, XOR.B, TST.B, TAS.B, LDS, STS, LDC and STC. **H** §2.1 defines
the SR fields. Figure 5.12 covers enabling interrupts after clearing an
external source. Its synchronization example is specific to that pipeline.

The pinned Yabause sh2int.c handlers SH2andm, SH2orm, SH2xorm, SH2tstm,
SH2tas and the LDC/LDS and STC/STS groups supply 33 additional pairs
with eight trials each. Four pairs exercise PR and SR in slots. Compare
MACH, MACL, VBR and GBR explicitly on every row. Trace kind 2 requires
one byte read of the seeded payload followed by a write to the same address
and records the final byte. The oracle checks values and nominal cycles.
The authored bus fixture checks lock requests, refusal, faults and retry.
Hardware contention and interrupt delivery remain unverified.

## Multiply, accumulate and division evidence

Use **H** tables 2.13 and 2.17 and **S** §6, DIV0S, DIV0U, DIV1, MUL,
DMUL, CLRMAC and MAC instructions. Cross-check [Hitachi SH-1/SH-2
Programming Manual, September 3, 1996](https://antime.kapsi.fi/sega/files/h12p0.pdf)
§§6.29 and 6.31. Distinguish the following evidence.

* Pinned Yabause sh2int.c lines 656–865, 1084–1230 and 1667–1701 supply
  division, double products, MAC and single products. Compile the external
  probe with GCC -fwrapv for signed minima. The 33 new pairs include
  matched one-step and two-step DIV1 sequences covering eight Q/M/T inputs,
  four operand sign pairs, zero divisors and aliases. Trace kind 3 records
  both read addresses in order in the address and value columns. The
  two data values come from the shared input seed.
* **S** MAC.L and MAC.W operations and Yabause read Rn first. In contrast,
  [Beetle Saturn SH7095, 0094b49](https://github.com/libretro/beetle-saturn-libretro/blob/0094b49fc0c01acb6d6636506559ed6c7378ae1f/mednafen/ss/sh7095_ops.inc#L929-L1010)
  reads Rm first (source inspection only). Limit admission to memory where
  the order cannot change guest-visible effects.
* For saturated MAC.W, **S** PDF pp. 209–211 mentions an overflow flag,
  but its operation marks setting MACH bit 0 as SH-1 only. Follow the
  SH-2 annotation and Yabause. Beetle sets that bit. Hardware confirmation
  remains open.
* For saturated MAC.L, use the signed limits in **S** PDF pp. 205–207.
  The negative clamp in the pseudocode leaves the high bits ambiguous.
  Use the sign-extended minimum as in the description and Beetle.
  The external probe reproduces a separate Yabause discrepancy on 012F
  with S set, zero accumulator and factors 1 and 1. Yabause returns
  0x00007FFFFFFFFFFF. The authored fixture requires 1 and checks both
  limits and overflow directions. Keep saturated MAC.L outside the
  Yabause agreement count. Noncanonical inputs and silicon behavior
  remain unverified.

Nominal cycle agreement excludes multiplier interlocks, bus stalls and
overlap. The execution profile requires the multiplier to be enabled.

## Register-relative branches and events

Use **S** §6 BRAF, BSRF, TRAPA, RTE and SLEEP and **H** tables 2.16–17
for nominal instruction costs. **H** tables 4.1–4.4 define priorities,
vectors and reset fetch order. Sections 4.3.2, 4.4.3 and 4.5.2–4.5.4
and table 4.11 define saved state. Sections 4.6 and 4.8 cover inhibition
and stacking hazards. Section 14.3 defines ordinary sleep and wake sources.

The pinned Yabause sh2int.c lines 432–444, 462–471, 1881–1894 and
2301–2315 supply BRAF, BSRF, RTE and TRAPA. Seven additional pairs
exercise link visibility, source changes, restored SR, SP movement and
trap vectors 32 and 255. The generator verifies both stack writes before
recording the vector read. Native replay checks the staged addresses and
values. RTE reuses the paired-read trace. The corpus now covers 141 forms.

SH2sleep at line 2419 only increments cycles in the isolated handler.
Use the separate authored event fixture for SLEEP, masked polling, wake,
reset, nesting, level ties, deferral and address or illegal entry. These
are manual-derived checks. Keep hardware timing, partially visible stack
faults and untaken slot exception priority open. No machine routing,
peripheral reset or physical wake latency is inferred from this replay.

## Timing evidence

Use Hitachi's [SH-1/SH-2 Programming Manual, September 3, 1996](https://antime.kapsi.fi/sega/files/h12p0.pdf),
chapter 7. The following counts assume single-state accesses, no extra
fetch contention and an available multiplier. They describe the bounded
counter profile. Physical timing remains unqualified.

| Context | Reference | Independent expectation |
| --- | --- | --- |
| Isolated instruction | Table 7.2, printed pp. 177–183 | The lists in sh2_native_test.py specify deviations from one state for all 142 forms. MAC uses 3, long products 2 and word products 1 in isolation. |
| Conditional and slot | Table 7.2, printed p. 181 | BT and BF take 3 states when taken, BT/S and BF/S take 2. All four take 1 on fall-through. Add the separate slot where applicable. |
| Immediate load dependency | §7.5, figure 7.9 | MOV.W into R1 followed by ADD from R1 splits MA and EX. Under one-state IF and MA the pair costs 3. Inserting NOP also costs 3 overall. |
| Load successor matrix | §7.5, figure 7.9 | Compare register inputs and destinations against the preceding load. Exclude an overwrite by another load unless its address also depends on the loaded register. |
| Multiplier spacing | §7.7, SH-2 figures 7.23–33, 7.34–44, 7.53–73 and 7.88 | Under uncontended access the SH-2 diagrams give two multiplier cycles for word products and four for long products. Compare the next first or second MA stage with the final multiplier cycle. CLRMAC shares the register LDS pipeline. Exclude SH-1 diagrams and memory transfers while busy. |
| Multi-access and sleep | Table 7.2 and figures 7.92–94 | RTE takes 4 before the slot, TRAPA takes 8 including entry and SLEEP takes 3. Polling a sleeping CPU adds no retired work. |
| Interrupt, address and illegal entry | §7.7.7, figures 7.95–97 | The handler fetch overlaps the last EX. Count 9 fetch intervals for the ten-stage interrupt/address path and 8 for the nine-stage illegal path. Wake uses the interrupt path after acceptance. |
| External waits and deadline | Project convention | Added states are synthetic inputs. Retry, overflow and equality with the deadline are checked before observable accesses. |

The pinned Yabause comparison remains a nominal check for 141 forms.
The manual-derived cases in sh2_timing.c exercise the counter separately.
No board captures are included. Keep the completion gate blocked for
unverified hardware latencies, dependencies, contention, exception
contexts and execution exclusions listed in the JSON report.
