#!/usr/bin/env python3
"""SEG-153-T046 (ADR 0343): `MOVEA.L (abs).W,An ; JSR/JMP (An)` through a longword pointer stored in the owned immutable cartridge image, on
project-authored synthetic Genesis images (no commercial data).

Mechanism (ADR 0343): the existing finite-An lattice gains one producer, the same bounded immutable-cartridge read the ADR-0022 table producer
uses (one covering mapping claim, all four bytes). The loaded big-endian longword becomes the proven An value; the existing `(An)` producer turns
it into the candidate and the existing run-time membership guard checks the register before any side effect. No new evaluator.

P  positive: a ROM pointer yields exactly the proven candidate; JSR and JMP.
R  run time: the call reaches the callee through the generated program, pushes the continuation once, has the timing of the equivalent absolute
   call; JMP does not push.
M  runtime register mismatch: typed stop, nothing committed.
N  negatives (no candidate): a RAM pointer, a pointer read across the ownership boundary, an odd source address, an odd target, a target outside
   the 24-bit space, a word-size load, a register overwrite between the load and the call, a non-pointer load; `JSR (A7)` stays rejected.
Also: deterministic emission; no run-time opcode decoding.
"""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import genesis_d16_an_control_target_generated_test as d16  # noqa: E402

POINTER_AT = 0x300
CALLEE = d16.CALLEE
LOAD = [0x2478, POINTER_AT]                       # MOVEA.L ($0300).W,A2
JSR_A2, JMP_A2 = 0x4E92, 0x4ED2
REF_CALL, REF_JMP = 0x604, 0x614                    # the JSR/JMP (A2) of the reference sequences (JSR (An) has its own timing: not the absolute form's)


def rom(code, pointer=CALLEE, callee=d16.CALLEE_CODE, at=POINTER_AT, words=2):
    extra = {at: [(pointer >> 16) & 0xFFFF, pointer & 0xFFFF][:words]}   # words=1 stops at the image end: the longword crosses it
    extra.update(callee)
    extra[REF_CALL - 4] = [0x45F8, CALLEE, JSR_A2, 0x4E71]    # the same transfer with the register set by LEA: the identical JSR (A2) site, proven
    extra[REF_JMP - 4] = [0x45F8, CALLEE, JMP_A2]
    return d16.base.image(code, vectors=False, extra=extra)


def harness(is_call, ref):
    # the d16 harness with the register (A2 instead of A5) and the continuation ($206: a two-byte JSR) of this shape
    text = d16.HARNESS.replace("r.a[5] = a5", "r.a[2] = a5").replace("r.work_ram[sp + 2U] == 0x02 && r.work_ram[sp + 3U] == 0x08",
                                                                        "r.work_ram[sp + 2U] == 0x02 && r.work_ram[sp + 3U] == 0x06")
    assert "a[2] = a5" in text and "sp + 3U] == 0x06" in text
    out = text.replace("@OTHERS@", d16.TIER1_OTHERS).replace("fresh(UINT32_C(@REF@), 0U)", "fresh(UINT32_C(@REF@), UINT32_C(0x410))")
    for key, value in {"@BASE@": f"0x{CALLEE:08X}", "@IS_CALL@": "1" if is_call else "0", "@REF@": f"0x{ref:X}"}.items():
        out = out.replace(key, value)
    return out


def main():
    cli, compiler, root = sys.argv[1:4]
    with tempfile.TemporaryDirectory() as temporary:
        work = pathlib.Path(temporary)
        site = 0x204

        positive = {
            "jsr_rom_pointer": (LOAD + [JSR_A2] + d16.FRONTIER, d16.CALLEE_CODE, True, REF_CALL),
            "jmp_rom_pointer": (LOAD + [JMP_A2], d16.JMP_CALLEE_CODE, False, REF_JMP),
        }
        for name, (code, callee, is_call, ref) in positive.items():
            image = rom(code, callee=callee)
            first, second = d16.emit(cli, work, name, image), d16.emit(cli, work, name + "2", image)
            assert first.returncode == 0 and first.stdout == second.stdout, (name, first.stderr)
            assert not first.stdout.startswith("/* translation rejected"), (name, first.stdout[:120])
            assert d16.candidates(first.stdout, site) == [CALLEE], (name, d16.candidates(first.stdout, site))
            assert "decode" not in first.stdout.lower(), "no run-time opcode decoding"
            ran = d16.run_generated(root, compiler, work, "run_" + name, first.stdout, harness(is_call, ref))
            assert ran.returncode == 0, (name, ran.stdout, ran.stderr)

        negatives = {
            "ram_pointer": (LOAD[:1] + [0xFF00, JSR_A2] + d16.FRONTIER, {}),                                   # ($FF00).W = $FFFFFF00: work RAM
            "across_ownership_boundary": (LOAD[:1] + [0x3FFE, JSR_A2] + d16.FRONTIER, {"at": 0x3FFE, "words": 1}),   # the longword runs past the image
            "odd_source_address": (LOAD[:1] + [POINTER_AT + 1, JSR_A2] + d16.FRONTIER, {}),
            "odd_target": (LOAD + [JSR_A2] + d16.FRONTIER, {"pointer": CALLEE + 1}),
            "target_outside_image": (LOAD + [JSR_A2] + d16.FRONTIER, {"pointer": 0x00200000}),                  # even, 24-bit, not a compiled entry
            "target_outside_24_bits": (LOAD + [JSR_A2] + d16.FRONTIER, {"pointer": 0x01000000 + CALLEE}),
            "word_size_load": ([0x3478, POINTER_AT, JSR_A2] + d16.FRONTIER, {}),                               # MOVEA.W ($0300).W,A2
            "register_overwritten": (LOAD + [0x2440, JSR_A2] + d16.FRONTIER, {}),                              # MOVEA.L D0,A2 between
            "non_pointer_load": ([0x2478, 0xFF04, JSR_A2] + d16.FRONTIER, {}),                                 # a RAM longword
        }
        for name, (code, options) in negatives.items():
            out = d16.emit(cli, work, "neg_" + name, rom(code, **options))
            assert not out.stdout.startswith("/* translation rejected"), (name, out.stdout[:160])
            if out.returncode == 0:
                assert all(d16.candidates(out.stdout, a) == [] for a in range(0x200, 0x220, 2)), name
            # a refused generation (an unresolved frontier typed at generation time) is also a fail-closed outcome; never a candidate

        out = d16.emit(cli, work, "a7", rom([0x2E78, POINTER_AT, 0x4E97] + d16.FRONTIER))                    # MOVEA.L ($0300).W,A7 ; JSR (A7)
        # A7 is excluded from the finite-An proof and from the Tier-2 shape: no candidate and no guard is produced for it
        assert out.returncode != 0 or (all(d16.candidates(out.stdout, a) == [] for a in range(0x200, 0x220, 2)) and
                                       "GENESIS_DIAG_TIER2_COMPUTED_TARGET_NOT_EMITTED" not in out.stdout)
    print("genesis_immutable_rom_pointer_control_target_generated_test: OK")


if __name__ == "__main__":
    main()
