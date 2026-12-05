#!/usr/bin/env python3
"""Generated-native coverage for the Sega/SSF-style cartridge bank registers $A130F3-$A130FF (SEG-153-T010, ADR 0344).

Synthetic, project-authored images only.  Identity page writes are accepted without state; any other page is a typed refusal;
the other shapes of the range keep the unchanged unmapped-data stop; $A130F1 SRAM behaviour is unaffected.
"""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import genesis_cartridge_sram_generated_test as sram  # noqa: E402

LOOP = sram.LOOP
UNSUPPORTED_REMAP = ("unsupported_device_access", "unsupported_cartridge_bank_remap")
UNMAPPED = ("unsupported_memory_region", "unmapped_data_access")


def main() -> None:
  cli, compiler, root = sys.argv[1:]
  with tempfile.TemporaryDirectory() as temp:
    work = pathlib.Path(temp)
    registers = list(range(0xA130F3, 0xA13100, 2))

    # 1. Identity page numbers (page k in window k) are accepted, on a cartridge with and without SRAM; the program then runs on
    #    and a later SRAM access still works (the control register is not disturbed).
    identity = "".join(sram.move_b_imm_abs(0x01 + index, address) for index, address in enumerate(registers))
    for label, header in (("sram", (0xF8, 0x20, sram.SRAM_START, sram.SRAM_END)), ("no_sram", None)):
      body = identity + (sram.move_b_imm_abs(0xA5, 0x200001) + sram.move_b_abs_dn(0x200001, 1) if header else "")
      _, sanitized, full = sram.exercise(cli, compiler, root, work, "identity_" + label, sram.build_rom(body + LOOP, header=header))
      assert sanitized["result"] == "runner_resource_limit", (label, sanitized)
      if header:
        assert sram.regs(full)[1] & 0xFF == 0xA5, "SRAM unaffected by the identity writes"

    # 2. The same write through an address register (runtime-computed operand) reaches the same owner.
    indirect = sram.movea_l_imm(0, 0xA130F5) + sram.move_b_imm_ind(0x02, 0)
    _, sanitized, _ = sram.exercise(cli, compiler, root, work, "identity_indirect", sram.build_rom(indirect + LOOP))
    assert sanitized["result"] == "runner_resource_limit", sanitized

    # 3. Fail closed: a non-identity page, a value with extra bits, and the indirect form each stop with the typed remap refusal.
    refusals = {
        "other_page": sram.move_b_imm_abs(0x00, 0xA130F3),            # window 1 -> page 0
        "other_page_high": sram.move_b_imm_abs(0x09, 0xA130FF),       # window 7 -> page 9
        "extra_bits": sram.move_b_imm_abs(0x42, 0xA130F5),            # page 2 with a stray bit
        "indirect": sram.movea_l_imm(0, 0xA130F7) + sram.move_b_imm_ind(0x01, 0),
    }
    for name, body in refusals.items():
      for label, header in (("sram", (0xF8, 0x20, sram.SRAM_START, sram.SRAM_END)), ("no_sram", None)):
        _, sanitized, _ = sram.exercise(cli, compiler, root, work, f"rej_{name}_{label}", sram.build_rom(body + LOOP, header=header))
        assert sram.stop(sanitized) == UNSUPPORTED_REMAP, (name, label, sanitized)

    # 4. Shapes outside the admitted one keep the unchanged unmapped-data stop: WORD write, even address (other than $A130F1), read
    #    (register-indirect forms: the static seam rejects the absolute forms at translation time as before).
    others = {
        "word_write": sram.movea_l_imm(0, 0xA130F2) + "30BC0001",
        "even_byte": sram.movea_l_imm(0, 0xA130F2) + sram.move_b_imm_ind(0x01, 0),
        "read": sram.movea_l_imm(0, 0xA130F3) + sram.move_b_ind_dn(0, 1),
    }
    for name, body in others.items():
      _, sanitized, _ = sram.exercise(cli, compiler, root, work, "other_" + name, sram.build_rom(body + LOOP, header=None))
      assert sram.stop(sanitized) == UNMAPPED, (name, sanitized)


if __name__ == "__main__":
  main()
