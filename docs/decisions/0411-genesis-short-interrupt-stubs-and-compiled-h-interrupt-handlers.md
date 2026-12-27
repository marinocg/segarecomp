# ADR 0411: Genesis short interrupt stubs in work RAM and compiled H-interrupt handlers

- Status: Accepted. Amends ADR 0049 (minimum copy length) and ADR 0097 (work-RAM IRQ6 vector).

## 1. Context

Two interrupt shapes failed although segarecomp could already compile the code they run:

1. **The level-6 vector names work RAM, and the stub there is a short verbatim copy of cartridge code** (a call and `RTE`, about ten bytes). The build-time preparation tried only the `JMP abs.L` thunk for this vector. A copy needed 16 bytes, and an alias entry at the vector's address was not accepted as a handler. The program stopped at its first V-interrupt (`irq6_vector_in_work_ram`).
2. **The level-4 vector names a cartridge routine that is compiled only as an immutable-ROM entry**, for example one that pushes an address from work RAM and returns to it. The IRQ6 vector accepts such an entry; the H-interrupt vector accepted only a retained block. Every H-interrupt was dropped and counted (`hint_undelivered`), and effects drawn line by line were wrong.

## 2. Decision

- For the stub that the level-6 vector names, the preparation tries the `JMP abs.L` thunk first, as before. If the bytes are not a thunk, a verbatim run of **8 bytes** or more is an immutable-copy alias. Eight bytes hold one absolute-long call and `RTE`. Every other work-RAM target keeps the 16-byte minimum.
- An alias entry at the address of the level-6 vector is an installed handler, as it already is for level 4.
- A level-4 handler that discovery admitted, whose block was not retained and whose body is compiled as an immutable-ROM entry, is installed. This is the existing IRQ6 rule.
- `tools/genesis_startup_bridge.py --discover-copy-aliases` follows the same order and minimum.

## 3. Why the shorter run is sound

The length never proves that bytes are code: the cartridge's vector fixes the entry. The run only finds cartridge bytes that are identical, and any occurrence decodes to the same instructions at the execution address. The byte guard of ADR 0049 still compares every instruction with work RAM before it runs, so changed bytes stop with the existing typed stop.

## 4. Consequences

- Programs of the first shape run past their first V-interrupt. Programs of the second shape receive their H-interrupts. No title-specific rule is involved.
- An installed level-4 handler that reaches code outside the program now stops with a typed stop, where the interrupt was dropped before.
- Still not supported: a work-RAM H-interrupt routine whose first instruction is rewritten between branches, and two different routines that take turns at one address. ADR 0340 admits only advance-only instruction variants. Such interrupts are still dropped and counted.

## 5. Evidence

- `genesis_m68k_alias_build_test` (project-authored images): `vector` and `hint` fail before this change and pass after it.
- `genesis_m68k_copy_alias_test`: the short run, its minimum, a changed byte, the priority of a thunk, and the unchanged minimum for other targets.
- Three commercial images, aggregates only: two that stopped at their first V-interrupt ran every scripted route without a stop. One that dropped between 17,000 and 19,000 H-interrupts in a route of 4,600 frames dropped none.
