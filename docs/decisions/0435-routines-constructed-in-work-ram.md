# ADR 0435 · Genesis: routines that the cartridge writes into work RAM from constants

- Status: accepted
- Date: 2027-01-02
- Extends: ADR 0049 (verified copies in work RAM), 0271 and 0338 (constructed `JMP` thunks)
- Answers: the "constructed routine" left open by ADR 0336

## Context

A program may unroll a copy loop: a short loop writes the same move instruction many times into work RAM and ends it with an RTS. Such a
routine is no copy of anything in the cartridge and no thunk, so nothing compiled it, and the program stopped where it called it. Some
programs also rewrite the displacement in each instruction before every use, to read from another place.

## Decision

1. **The constructor is carried out at build time.** It is straight code with closed loops whose every stored value, count and condition is a
   constant: immediate, read through the PC, or made from those. A small, closed set of forms is followed (constant loads, LEA, register
   moves, ADDQ and SUBQ, TST, BEQ, BNE, BRA, DBRA, and stores that follow one another), for at most 4,096 steps and 4,096 bytes, until the
   store of the RTS. Any other instruction or any unknown value gives nothing.
2. **A caller may bring one thing, a loop count**: a constant `MOVEQ` shortly before the call, and only when all direct calls agree.
3. **The result must be instructions we compile.** From its first word to the RTS the routine is decoded, lifted and checked like cartridge
   code. One unknown or unsafe instruction refuses all of it.
4. **The run-time guard is the authority**, as for every routine in work RAM: before an instruction runs, its bytes in memory are compared
   with the compiled ones. What the build believed about the constructor is never trusted.
5. **One live operand.** The displacement word of a `d16(An)` source is read from memory when the instruction runs and is not guarded, for
   that is the word programs rewrite. The opcode word is guarded. Every other form keeps all its bytes guarded.
6. No interpreter, no compilation at run time and no decoding of opcodes at run time.

## Consequences

- Found without running the game, with no option and no list of titles.
- A routine whose length depends on play, or whose instructions come from a table that is no constant, still stops with the typed stop.
- Tests: `genesis_constructed_ram_routine_generated_test` (two constructors, a changed displacement, every guard, eight refusals).
