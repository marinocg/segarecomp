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
import hashlib
import json
import pathlib
import subprocess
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


E_BLOCK = r"""
  /* E: the guest MOVEA.L ($0300).W,A2 itself executes against the attached cartridge, then the JSR/JMP (A2): the run-time loaded pointer is the
     statically proven candidate, the load changes only A2 (and the continuation push, JSR), and the timing is the proven LEA ; JSR/JMP (A2) site's
     plus the load-versus-LEA difference (16 - 8 = 8 cycles = 56 master ticks). */
  {
    GenesisRuntime e = fresh(UINT32_C(0x00000200), 0U), ref;
    for (unsigned i = 0; i < 8; ++i) { e.d[i] = UINT32_C(0x11110001) * (i + 1U); if (i != 7U) e.a[i] = UINT32_C(0x00000100) * (i + 1U); }
    e.a[2] = UINT32_C(0xDEADBEEF);                        /* must be replaced by the loaded pointer */
    e.sr = UINT16_C(0x2715);
    before = e;
    t = genesis_bridge_dispatch(&e);
    assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == UINT32_C(@PTR@) && e.pc == UINT32_C(@PTR@));
    assert(e.a[2] == UINT32_C(@PTR@));                   /* the loaded longword equals the statically discovered candidate */
    for (unsigned i = 0; i < 8; ++i) { assert(e.d[i] == before.d[i]); if (i != 2U && i != 7U) assert(e.a[i] == before.a[i]); }
    assert(e.sr == before.sr);                            /* MOVEA affects no flag */
    assert(@IS_CALL@ ? e.a[7] == before.a[7] - 4U : e.a[7] == before.a[7]);
    if (@IS_CALL@) {
      const uint32_t sp = e.a[7] - UINT32_C(0x00FF0000);
      assert(e.work_ram[sp] == 0x00 && e.work_ram[sp + 1U] == 0x00 && e.work_ram[sp + 2U] == 0x02 && e.work_ram[sp + 3U] == 0x06);
    }
    ref = fresh(UINT32_C(@REF@) - 4U, 0U); ref.a[2] = 0U;   /* LEA ($0410).W,A2 ; JSR/JMP (A2) */
    const GenesisRuntime ref_before = ref;
    for (unsigned step = 0; step < 2U && ref.pc != UINT32_C(@PTR@); ++step) {   /* the LEA and the JSR/JMP are separate compiled entries */
      t = genesis_bridge_dispatch(&ref);
      assert(t.kind == GENESIS_CONTINUE_AT_PC);
    }
    assert(t.kind == GENESIS_CONTINUE_AT_PC && ref.pc == UINT32_C(@PTR@));
    assert(e.scheduler.master_ticks - before.scheduler.master_ticks == ref.scheduler.master_ticks - ref_before.scheduler.master_ticks + 56U);
  }
"""


def typed_refusal(result):
    """The structured refusal the CLI writes after its enumeration summary line (stderr); None when it is anything else (a tool failure)."""
    for line in result.stderr.splitlines():
        if line.startswith("{"):
            try:
                value = json.loads(line)
            except ValueError:
                return None
            return value if value.get("result") == "rejected" and "category" in value and "source_address" in value else None
    return None


def harness(is_call, ref):
    # the d16 harness with the register (A2 instead of A5) and the continuation ($206: a two-byte JSR) of this shape
    text = d16.HARNESS.replace("r.a[5] = a5", "r.a[2] = a5").replace("r.work_ram[sp + 2U] == 0x02 && r.work_ram[sp + 3U] == 0x08",
                                                                        "r.work_ram[sp + 2U] == 0x02 && r.work_ram[sp + 3U] == 0x06")
    assert "a[2] = a5" in text and "sp + 3U] == 0x06" in text
    text = text.replace("  return 0;\n}\n", E_BLOCK + "  return 0;\n}\n")
    assert "E: the guest" in text
    out = text.replace("@OTHERS@", d16.TIER1_OTHERS).replace("fresh(UINT32_C(@REF@), 0U)", "fresh(UINT32_C(@REF@), UINT32_C(0x410))")
    for key, value in {"@PTR@": f"0x{CALLEE:08X}", "@BASE@": f"0x{CALLEE:08X}", "@IS_CALL@": "1" if is_call else "0", "@REF@": f"0x{ref:X}"}.items():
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

        # N: no candidate. Every outcome is pinned: either generation succeeds with the fail-closed Tier-2 guard (the run-time membership check against
        # the compiled entries, nothing admitted statically), or it is refused with the exact typed category the existing owner reports at the load.
        TIER2, REFUSED = "tier2", "refused"
        negatives = {
            "ram_pointer": (LOAD[:1] + [0xFF00, JSR_A2] + d16.FRONTIER, {}, TIER2),                              # ($FF00).W = $FFFFFF00: work RAM
            "across_ownership_boundary": (LOAD[:1] + [0x3FFE, JSR_A2] + d16.FRONTIER, {"at": 0x3FFE, "words": 1}, (REFUSED, "unmapped_data_access")),
            "odd_source_address": (LOAD[:1] + [POINTER_AT + 1, JSR_A2] + d16.FRONTIER, {}, (REFUSED, "odd_effective_address")),
            "odd_target": (LOAD + [JSR_A2] + d16.FRONTIER, {"pointer": CALLEE + 1}, TIER2),
            "target_outside_image": (LOAD + [JSR_A2] + d16.FRONTIER, {"pointer": 0x00200000}, TIER2),            # even, 24-bit, not a compiled entry
            "target_outside_24_bits": (LOAD + [JSR_A2] + d16.FRONTIER, {"pointer": 0x01000000 + CALLEE}, TIER2),
            "word_size_load": ([0x3478, POINTER_AT, JSR_A2] + d16.FRONTIER, {}, TIER2),                         # MOVEA.W ($0300).W,A2
            "register_overwritten": (LOAD + [0x2440, JSR_A2] + d16.FRONTIER, {}, TIER2),                         # MOVEA.L D0,A2 between
            "non_pointer_load": ([0x2478, 0xFF04, JSR_A2] + d16.FRONTIER, {}, TIER2),                            # a RAM longword
        }
        for name, (code, options, expected) in negatives.items():
            out = d16.emit(cli, work, "neg_" + name, rom(code, **options))
            if expected == TIER2:
                assert out.returncode == 0 and out.stdout.startswith("#define _POSIX_C_SOURCE"), (name, out.returncode, out.stderr[-300:])
                assert all(d16.candidates(out.stdout, a) == [] for a in range(0x200, 0x220, 2)), name
                assert "GENESIS_DIAG_TIER2_COMPUTED_TARGET_NOT_EMITTED" in out.stdout, name
            else:
                refusal = typed_refusal(out)
                assert out.returncode == 1 and out.stdout == "" and refusal is not None, (name, out.returncode, out.stderr[-300:])
                assert (refusal["category"], refusal["source_address"]) == (expected[1], "0x00000200"), (name, refusal["category"], refusal["source_address"])

        # A7 is excluded from the finite-An proof and from the Tier-2 shape: generation succeeds with neither a candidate nor a guard for it.
        out = d16.emit(cli, work, "a7", rom([0x2E78, POINTER_AT, 0x4E97] + d16.FRONTIER))                    # MOVEA.L ($0300).W,A7 ; JSR (A7)
        assert out.returncode == 0 and all(d16.candidates(out.stdout, a) == [] for a in range(0x200, 0x220, 2))
        assert "GENESIS_DIAG_TIER2_COMPUTED_TARGET_NOT_EMITTED" not in out.stdout

        # O: ownership. Only the cartridge image is immutable-constant storage: the same code and pointer mapped inside the cartridge window yields the
        # candidate, mapped over the work-RAM address range it yields none (the owner requires the `raw_cartridge_rom` claim below the Z80/I-O space).
        for name, base, expected_targets in (("cartridge_window", 0x4000, [0x4410]), ("work_ram_range", 0xFFC000, [])):
            image = bytearray(0x4000)
            for at, values in {0x200: LOAD[:1] + [(base + POINTER_AT) & 0xFFFF, JSR_A2] + d16.FRONTIER,
                               0x300: [(base + CALLEE) >> 16 & 0xFFFF, (base + CALLEE) & 0xFFFF], CALLEE: [0x4E75]}.items():
                for i, word in enumerate(values):
                    image[at + 2 * i:at + 2 * i + 2] = word.to_bytes(2, "big")
            path = work / f"mapped_{name}.bin"
            path.write_bytes(bytes(image))
            mapped = subprocess.run([cli, "emit-general-startup-bridge-c", "--rom", str(path), "--entry", f"{base + 0x200:08X}", "--mapping-base", f"{base:08X}",
                                     "--rom-sha256", hashlib.sha256(bytes(image)).hexdigest()], text=True, capture_output=True, timeout=300)
            assert mapped.returncode == 0, (name, mapped.stderr[-300:])
            assert d16.candidates(mapped.stdout, base + 0x204) == expected_targets, (name, d16.candidates(mapped.stdout, base + 0x204))
    print("genesis_immutable_rom_pointer_control_target_generated_test: OK")


if __name__ == "__main__":
    main()
