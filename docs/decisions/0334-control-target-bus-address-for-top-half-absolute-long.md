# ADR 0334: Control-target bus address of a sign-extended top-half absolute-long

- Status: Accepted
- Date: 2026-12-02
- Task: SEG-153-T005 (delivery G02)
- Amends: the control-target clause of ADR 0121 ("control targets keep `m68k_canonical_ea_address`"). ADR 0049 and ADR 0270 (copy aliases and RAM thunks) are unchanged.

## Context

Two qualified commercial images (Gunstar Heroes, Dynamite Headdy; SEG-153-T002 baseline) execute a `JMP abs.L` whose operand is the sign-extended top-half
spelling of a work-RAM address (aggregate: high byte `$FF`, bit 23 set). The MC68000 drives only A1..A23, so for instruction fetch `$FFFF2058` and `$FF2058` are
the same location; the product runtime already fetches from `pc & $00FFFFFF`, and ADR 0121 already applies the same reading to **data** operands
(`m68k_data_access_ea_address`). Control targets deliberately kept the raw value, so the target never matched the work-RAM copy alias or RAM thunk the
build-time preparation derived: the preparation reported `no_work_ram_frontier` (its range test is on the work-RAM window) and the program stopped
fail-closed with `known_but_unemitted_target`.

## Decision

Add `m68k_control_target_address(ea)`: `m68k_canonical_ea_address(ea)` plus the sign-extended top-half absolute-long spelling masked to 24 bits, exactly the data-access
predicate. Use it at the static control-flow consumers (direct-target effect, static discovery target, static program successors, stacked pushed code address,
static call-target validation). `m68k_canonical_ea_address` is unchanged (its pins hold), LEA/PEA still use the raw 32-bit value, and any other nonzero upper
byte is returned unchanged and rejected downstream (`effective_address_not_24bit`).

## Consequences

- A statically spelled top-half control target resolves to the work-RAM execution identity, so the existing alias/thunk preparation can see it; nothing new is
  executed, decoded or admitted at run time and unsupported forms still fail closed.
- **Reference comparison (observable PC and continuation).** The reference cores (Musashi and its Genesis Plus GX derivative: `m68ki_jump` assigns the raw 32-bit
  operand to PC, `JSR` pushes the raw PC, and only bus accesses are masked with `0x00FFFFFF`) keep the **upper byte** of a jump target in PC: after `JMP $FFFF800A` the reference PC
  is `$FFFF800A`, the product's is `$00FF800A`. The instruction stream that executes (bus address), the registers, the memory and the pushed continuation are identical
  (the continuation is derived from the call site's own address, which is 24-bit in a mapped program). The product's established contract already
  canonicalizes sign-extended control targets to the 24-bit identity (the absolute-word `JSR`/`JMP` canonicalization, pinned since SEG-007-T023, and the work-RAM execution
  identities of ADR 0049), so this decision extends an existing convention to the absolute-long spelling; the only observable difference is the upper byte of a PC-derived value
  (`LEA (d16,PC)`, a stacked exception PC, a `JSR` executed from the RAM routine), which cannot influence the bus. Generated-native coverage
  (`genesis_compat_repairs_generated_differential_test`, JMP and JSR scenarios at `$FF8000`) executes both forms and checks registers, the continuation slot and the RTS return;
  its optional Musashi comparison (pinned checkout, not available in this workspace) compares the 24-bit PC. LEA/PEA still produce the raw `$FFFF....` value
  (unchanged scenario) and a non-sign-extended upper byte (`$01FF....`) stays fail-closed for data operands, JMP and JSR (negative cases).
- Evidence (aggregate): Gunstar Heroes' preparation now finds the work-RAM copy (one 1,008-byte alias); the next frontier is a different mechanism (see the T005
  disposition: self-modified RAM code, `frontier_not_verbatim_copy`), so this decision is necessary and not sufficient for that image.

## Non-goals

No runtime decoding, no change to the alias identity rules, no new discovery.
