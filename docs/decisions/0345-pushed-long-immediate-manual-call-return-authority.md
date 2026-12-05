# ADR 0345: A long immediate pushed with `MOVE.L #imm,-(A7)` has the return authority of `PEA`

- Status: Accepted.
- Predecessors: ADR 0011 (whole-program return set), ADR 0048 (push-then-RTS computed jump), ADR 0049 (statically-foldable `PEA`
  manual call), ADR 0121 section 5 (block-route RTS keeps static continuation authority), ADR 0335 D4/D5 (stack-switch return
  authority, kept independent).

## 1. Question

After ADR 0344 an original, DAT-matched Genesis image runs its startup and reaches its title screen, then stops after the scripted
START input at about frame 1,811 with `unsupported_memory_region` / `return_target_mismatch` (an `RTS` whose popped long is not in
the whole-program return set).

## 2. Attribution (aggregate; local diagnostics only)

- Stage: generated-native run, control transfer; owner: the whole-program return-target set of the C11 emitter (ADR 0011).
- The stopping `RTS` sits in a routine that is reached by ordinary calls and by a manual call. The popped long is a code address
  inside the cartridge image, at an instruction boundary that is a compiled identity. The architectural stack is legitimate: the
  slots above it hold genuine call continuations (a `BSR` and an indirect `JSR`).
- The pushed long was written by `MOVE.L #imm,-(A7)` immediately before a table-computed `JMP (An)` that enters the routine: a
  manual call whose continuation is a fixed, statically known code address. There is no stack switch, no guest-rewritten slot and
  no generated call/return bookkeeping fault; the runtime guard is working as designed, the set simply never contained this
  continuation.
- Mechanism class: the immediate-push form of the ADR 0049 manual call. ADR 0049 admits `PEA <foldable>` pushed values; `MOVE.L
  #imm,-(A7)` pushes exactly the same long and was not recognised.
- Relation to Comix Zone (T038/T040): different mechanism. There the code addresses are stored through a non-A7 pointer and A7 is
  switched to it afterwards; nothing here involves a second stack. No Comix-specific change is made and T038/T040 are untouched.

## 3. Decision

When the emitter builds the whole-program return-target set it additionally admits the immediate of every `MOVE.L #imm,-(A7)`
(long, A7 pre-decrement destination, immediate source) whose value is itself a final emitted code address. This is the existing
`PEA` rule applied to the second spelling of the same push; the authority class, the "must be an emitted code address" condition
and the runtime check are unchanged:

- The `RTS` still reads the real stack slot (alignment, range and bus guards unchanged); the popped value must still be a member of
  the set, otherwise the existing `return_target_mismatch` stop fires with the `RTS` uncommitted.
- Not admitted (unchanged fail-closed): an immediate that is not an emitted code address; a code address stored through any
  non-A7 pointer and reached by switching A7 (ADR 0335 D5); a value that reaches the stack through a register; the in-place
  `MOVE.L #imm,(A7)` form (ADR 0048 handles the push-then-`RTS` jump); any other width.
- The admitted values are a subset of compiled identities that the program itself pushes as constants; a corrupted or
  attacker-chosen stack value that is not one of them still stops, and one that is another admitted identity is followed exactly as
  a `PEA`-pushed or JSR-continuation value would be.
- No timing, interrupt, bus or device behaviour changes: only the membership set grows. Nothing is decoded at run time and no
  per-title code, fingerprint or ceiling is involved.

## 4. Evidence

`genesis_pushed_immediate_return_generated_test` (project-authored images, production `emit-general-startup-bridge-c
--immutable-rom-aot` route, strict C11, deterministic): the manual call returns to the pushed address with SP net unchanged and
an ordinary `JSR`/`RTS` is unchanged; a non-code immediate (an odd value, and an aligned even value beyond the image that is not an emitted identity), a non-A7 store followed by an A7 switch, a register-sourced push and the
in-place `(A7)` form each stop with `return_target_mismatch`, the `RTS` uncommitted, A7 at the unpopped slot and the
pushed-address code not run. The test fails before this change at the manual call (`return_target_mismatch`).

Scope: the extension applies exactly where the `PEA` rule applies (the immutable-ROM AOT identity set, `aot_entries`); the non-AOT execution contract is not widened.
