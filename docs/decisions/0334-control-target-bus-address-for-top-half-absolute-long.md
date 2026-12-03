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
- **Deliberate compatibility limitation (raw PC upper byte).** The reference cores (Musashi and its Genesis Plus GX derivative: `m68ki_jump` assigns the raw 32-bit operand to PC, `JSR` pushes the raw PC, and only
  bus accesses are masked with `0x00FFFFFF`) keep the **upper byte** of a jump target in PC: after `JMP $FFFF800A` the reference PC is `$FFFF800A`; the product's is `$00FF800A`. This decision keeps the product's
  24-bit execution-identity convention (the absolute-word `JSR`/`JMP` canonicalization pinned since SEG-007-T023 and the work-RAM execution identities of ADR 0049 already behave this way) and does **not** claim
  full architectural equivalence. A PC-derived value is observable by the guest and can reach arithmetic, comparisons, memory and control flow even though the instruction fetch uses the same bus address: examples are
  `LEA (d16,PC),An`, a stacked exception PC, and the continuation pushed by a `JSR` that executes from the routine at the canonicalized address (the upper byte is `$00`, not `$FF`). A program that compares such a value
  with the raw spelling, or stores it and later uses it as a 32-bit quantity, would observe the difference. No program in the authorized corpus is known to do so, but that is an absence of evidence, not a proof;
  a later counter-example would be a defect of this decision, to be handled by preserving the raw PC alongside the 24-bit identity (a broader PC change that is explicitly out of scope here).
- **Evidence and what was not executed.** Generated-native coverage (`genesis_compat_repairs_generated_differential_test`, JMP and JSR scenarios at `$FF8000`) executes both forms and checks registers, the continuation
  slot (derived from the call site's own 24-bit address) and the RTS return; LEA/PEA still produce the raw `$FFFF....` value (unchanged scenario) and a non-sign-extended upper byte (`$01FF....`) stays fail-closed for
  data operands, JMP and JSR (negative cases). The optional comparison with the **pinned Musashi checkout was not executed**: that checkout is not available in this workspace (the test's oracle path compares the 24-bit PC when
  the checkout is provided, so even there the raw-PC difference is normalized, not eliminated).

## Non-goals

No runtime decoding, no change to the alias identity rules, no new discovery.
