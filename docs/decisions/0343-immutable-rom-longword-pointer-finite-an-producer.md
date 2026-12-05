# ADR 0343: `MOVEA.L (abs).W,An ; JSR/JMP (An)` through an immutable cartridge longword pointer (SEG-153-T046)

- Status: **Accepted** (one additional producer in the existing finite-An lattice; focused generated-native fixtures; no ceiling is raised)
- Date: 2026-12-05
- Task: SEG-153-T046. Follows: ADR 0342 (the T036 frontier it exposed), ADR 0006 (owned cartridge regions), ADR 0009/0022/0030 (finite value proof). Unchanged: the compiled-entry authority, the run-time membership guard, the typed stops, every other addressing mode.

Aggregate evidence only: no ROM bytes, addresses, register dumps or traces from a commercial image are recorded.

## Attribution

The frontier after ADR 0342 was `MOVEA.L (abs).W,An ; JSR (An)` in an interrupt-handler stub, the pointer word lying in cartridge space. The finite-An lattice had exactly two address-register producers, `LEA` of a statically foldable control EA and `ADDA.W #imm`; every other write to `An`, including this load, folded the register to `unknown`. The `(An)` producer therefore had nothing to turn into a candidate. The existing ADR 0022 immutable-read facility was reachable only from the `Dn` table producer. The image has three such sites (aggregate count), all with a cartridge-resident absolute source.

## Decision

Extend the existing lattice with one producer, reusing the existing immutable read (no new evaluator, no interprocedural or global analysis):

- Shape: `MOVEA.L (xxx).W,An`, `An` not A7 (the A7 exclusion of the finite-An proof is unchanged).
- The word is sign-extended and taken on the 24-bit bus; an odd source address is an address error and yields `unknown`.
- The four bytes come from `read_immutable_cartridge_bytes` (ADR 0022 facility): exactly one covering mapping claim, all four bytes covered, structurally valid mapping, no overlap. RAM, device space, a read crossing the ownership boundary, or an unmapped or ambiguous range yields `unknown`. The value is the big-endian longword.
- The value must be a 24-bit even address; otherwise `unknown`. A valid value is the finite `An` value; the existing `(An)` producer makes it the candidate and the existing guard checks the live register against the candidate set before any side effect (call continuation, timing and failure atomicity unchanged). A value that is not a compiled code entry keeps the existing refusal.
- **Ownership invariant (review correction).** `read_immutable_cartridge_bytes` previously proved only "one structurally valid mapping claim covers the range" and trusted every program builder to name only cartridge storage. The Genesis builders do create exactly one `raw_cartridge_rom` claim, but the bridge builder accepts an arbitrary `--mapping-base` and the generic frontend CLI accepts arbitrary claims, so a claim could sit over work-RAM addresses (a falsifying fixture admitted a "RAM" longword as the candidate). The owner now also requires the claim to lie wholly inside the cartridge window (`target_end <= 0xA00000`, below the Z80/I-O/VDP/work-RAM space). A claim-name requirement was tried and dropped: synthetic pipeline fixtures legitimately name their cartridge claim otherwise, and the address bound is what separates cartridge from RAM and device space. Full four-byte coverage by exactly one claim and overlap rejection are unchanged. The correction is in the existing owner and serves the ADR 0022 producer equally; no new mapping abstraction.
- Cartridge mapping: the proof uses the generation-time mapping claims, like the ADR 0022 producer. An image whose mapping is ambiguous at that range gets no value; the run-time guard additionally compares the live register, so a runtime remap could only make the check fail closed, never admit another target.

## Evidence

The fixture executes the guest `MOVEA.L ($0300).W,A2` against the attached synthetic cartridge and then the JSR/JMP through the generated program (initial register, flag and stack state are distinctive): the loaded A2 equals the statically discovered candidate, only A2 (and A7 for JSR) changes, SR is untouched, the continuation is pushed once, and the timing equals the proven `LEA ; JSR/JMP (A2)` site plus 56 master ticks (16 - 8 cycles). Negative outcomes are pinned: either generation succeeds with no candidate and the Tier-2 run-time guard, or it is refused with the exact typed category reported at the load (`unmapped_data_access` for a longword crossing the image end, `odd_effective_address` for an odd source); any other failure fails the test. Ownership: the same image mapped at `0x4000` yields the candidate and mapped over the work-RAM range yields none.

Fixture `genesis_immutable_rom_pointer_control_target_generated_test` (project-authored images, strict C11, `-Werror`): positive JSR/JMP with exactly the proven candidate, the continuation pushed once, timing equal to a proven `LEA ; JSR (A2)` site, JMP pushing nothing, five runtime register mismatches stopping typed with nothing committed; no candidate for a RAM pointer, a longword crossing the image end, an odd source address, an odd target, a target outside 24 bits, a word-size load, a register overwrite between load and call, a non-pointer load; A7 produces neither candidate nor guard. Unrelated images emit byte-identical output.

## Consequences

Taz-Mania generation advances past this frontier. The next frontier is a call through a **work-RAM function pointer** (`MOVEA.L d16(A5),A0 ; JSR (A0)` with the pointer in the mutable constant-base frame). That is not an immutable load and is not claimed here.
