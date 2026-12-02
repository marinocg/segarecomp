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
- The observable `pc` after such a jump is the 24-bit value; no program in the corpus relies on the upper byte, and the runtime fetch masks it already.
- Evidence (aggregate): Gunstar Heroes' preparation now finds the work-RAM copy (one 1,008-byte alias); the next frontier is a different mechanism (see the T005
  disposition: self-modified RAM code, `frontier_not_verbatim_copy`), so this decision is necessary and not sufficient for that image.

## Non-goals

No runtime decoding, no change to the alias identity rules, no new discovery.
