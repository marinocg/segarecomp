# ADR 0349: A computed JMP/JSR target is the 24-bit program-bus address of its register/EA value

- Status: Accepted.
- Task: SEG-153-T050.
- Predecessors: ADR 0039 (compiled-address existence query), ADR 0047 (runtime-owned `(d8,An,Xn)` control transfer),
  ADR 0271 (live work-RAM `JMP (xxx).L`, already masked to the 24-bit program bus).

## 1. Question

An original, DAT-matched Genesis image stops with `unresolved_indirect_target` / `reached_unresolved_direct_edge` about 120
frames into its first level when the player is idle, and again at the start of its second level, while an independent
reference plays on.

## 2. Attribution (aggregate; local diagnostics only)

- Stage: generated-native run, control transfer. Owner: the runtime-EA computed-control lowering of the C11 emitter
  (`m68k.cpp` runtime-EA `JMP`/`JSR` and the Tier-2 existence check in `frontend.cpp`).
- Mechanism class: a data-driven animation-script interpreter loads a callback with `MOVEA.L (An)+,Am` and calls it with
  `JSR (Am)`. The script command byte is the high byte of the same long, so the register holds `<command byte>:<24-bit code
  address>`. The low 24 bits name a compiled entry; the full 32-bit value does not.
- The MC68000 drives only address lines A1-A23: the call reaches the low-24-bit address on hardware. The generated program
  looked the full 32-bit value up in the compiled-entry set and stopped. No other mechanism (table, stack manipulation,
  RAM code) is involved.

## 3. Decision

Every runtime-EA computed `JMP`/`JSR` (register-indirect, displacement, indexed, PC-indexed; shared compiled-entry lookup and
proven candidate sets alike) forms its target as `EA & 0x00FFFFFF` before the membership check, exactly as ADR 0271 already
does for the live work-RAM `JMP`. The membership check and the new PC use that 24-bit address; the JSR pushes its own static continuation, only after the
membership check succeeds.

- The source register is not modified (only the program counter is the 24-bit address).
- The generated program already models the PC as a 24-bit address everywhere else: every pushed continuation, every static
  target and every compiled entry is a 24-bit value. A later `JSR` from the callee therefore pushes a 24-bit continuation;
  a program that inspected the high byte of a stacked return address after jumping through a tagged pointer would observe
  `0x00` where a 32-bit PC model keeps the tag. No such dependence is known and none is introduced by this change.
- A value whose low 24 bits are not a compiled entry keeps the unchanged typed `unresolved_indirect_target` stop, failure-
  atomically (no push, no A7 or PC change).
- No discovery change, no new roots or rounds, no RTS change, no per-title code.

## 4. Evidence

- `genesis_immutable_rom_aot_jmp_an_indirect_generated_test` (project-authored image, production AOT route, strict C11):
  `JSR (A4)` with A4 = `0xFA001008` reaches `0x1008`, pushes the 24-bit continuation and leaves A4 unchanged; `JMP (A3)` with a
  tagged high byte reaches its target; `JMP (16,A3)` masks the computed EA; a tagged value whose low 24 bits are not compiled
  stops atomically. The tagged cases stop with `unresolved_indirect_target` on the previous emitter.
- `m68k_index8_indirect_jsr_musashi_differential_test` (pinned Musashi `313ebf1`): a tagged base (`A0 = 0xFA000DFC`) and a
  24-bit wrap (`A0 = 0x00FFFFFC`, `D0.W = 0x0E00`) give the same program-bus PC, A0, A7 and pushed continuation as the reference;
  the comparison is on `PC & 0x00FFFFFF` because Musashi keeps the high byte in its 32-bit PC register (the limitation in section 3).
  Fails on the previous emitter (the generated program stops).
- `genesis_d16_an_control_target_generated_test`: tagged A5 bases whose low 24 bits name the callee reach it with identical
  continuation and timing; bases whose low 24 bits are work RAM or unmapped still stop.
- Original image (aggregate): before, the START route stops about 120 frames into level 1 (idle player) and the level-select
  route stops at the start of level 2, both with this class; after, both routes run their full windows with player-visible
  play, non-silent audio and no sound fault.
