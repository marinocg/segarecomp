#!/usr/bin/env python3
"""Generated-native coverage of the statically-pushed immediate return authority (SEG-153-T048, ADR 0345).

Project-authored synthetic images only, driven through the production emit route (`emit-general-startup-bridge-c
--immutable-rom-aot`), compiled as strict C11 and executed.

`MOVE.L #imm,-(A7)` pushes exactly what `PEA imm` pushes (ADR 0049), so a manual call `MOVE.L #continuation,-(A7); JMP callee`
whose callee ends in `RTS` returns to the pushed address.  The popped value joins the whole-program return set only when the
immediate is itself a final emitted code address; the RTS still pops the real stack slot.  Everything else keeps failing closed:
a non-code immediate, a store through a non-A7 pointer followed by an A7 switch (the task-entry idiom, SEG-153-T038/T040), a value
that only reaches the stack through a register, and the in-place `(A7)` form.  An ordinary JSR/RTS is unchanged.
"""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import genesis_cartridge_sram_generated_test as sram  # noqa: E402

MISMATCH = ("unsupported_memory_region", "return_target_mismatch")
STACK = 0x00FFFE00        # the initial SP of the synthetic image
OTHER_STACK = 0x00FF8000  # a work-RAM block used as a second stack
UNREPRESENTED = 0x00001000  # even, aligned, and beyond the 0x400-byte synthetic image: never an emitted code identity


def assemble(items):
  """Two-pass assembly: a str is literal hex, a ('label', name) marks the address, a callable gets the label table."""
  labels = {}
  for _ in range(2):
    address, parts = 0x200, []
    for item in items:
      if isinstance(item, tuple):
        labels[item[1]] = address
        continue
      text = item(labels, address) if callable(item) else item
      parts.append(text)
      address += len(text) // 2
  return "".join(parts)


def label(name):
  return ("label", name)


def long_with(opcode, name, add=0):  # <opcode> <label address + add>
  return lambda l, a=0: f"{opcode}{l.get(name, 0) + add:08X}"


def push_imm(name, add=0):    # MOVE.L #label,-(A7)
  return long_with("2F3C", name, add)


def push_imm_literal(value):  # MOVE.L #value,-(A7) with an absolute immediate
  return f"2F3C{value:08X}"


def store_imm_ind(name):      # MOVE.L #label,(A7)
  return long_with("2EBC", name)


def store_imm_predec_a1(name):  # MOVE.L #label,-(A1)
  return long_with("233C", name)


def move_imm_d0(name):        # MOVE.L #label,D0
  return long_with("203C", name)


def jmp(name):
  return long_with("4EF9", name)


def jsr(name):
  return long_with("4EB9", name)


def beq_w(name):  # BEQ.W label (never taken at run time here; it makes the label a statically discovered block)
  return lambda l, a=0: f"6700{(l.get(name, 0) - (a + 2)) & 0xFFFF:04X}"


def moveq(dn, value):
  return f"{0x7000 | (dn << 9) | value:04X}"


RTS = "4E75"
SKIP_CALLEE = "6004"      # BRA.S over the 4-byte callee
PUSH_D0 = "2F00"          # MOVE.L D0,-(A7)
SUBQ_4_A7 = "598F"        # SUBQ.L #4,A7
A1_TO_A7 = "2E49"         # MOVEA.L A1,A7


def first_call():
  """An ordinary JSR to the shared callee first (D3 <- 1 once it returned): as in every real image, the routine is also reached by a
  call, so the block route has a return context for its RTS; only the manual call below needs the new authority."""
  return [jsr("callee"), moveq(3, 1), "4A43", beq_w("cont")]  # ..., TST.W D3, BEQ.W cont (D3 is 1)


def tail():
  return [label("cont"), moveq(1, 1), SKIP_CALLEE, label("callee"), moveq(2, 5), RTS]


def run(cli, compiler, root, work, name, items):
  _, sanitized, full = sram.exercise(cli, compiler, root, work, name, sram.build_rom(assemble(items), header=None))
  return sanitized, full


def a7(full):
  return int(full["runtime"]["a"][7], 16)


def main() -> None:
  cli, compiler, root = sys.argv[1:]
  with tempfile.TemporaryDirectory() as temp:
    work = pathlib.Path(temp)

    # 1. Manual call: the pushed immediate is an emitted code address, so the callee's RTS returns to it with SP net unchanged.
    sanitized, full = run(cli, compiler, root, work, "manual_call", first_call() + [push_imm("cont"), jmp("callee")] + tail())
    assert sanitized["result"] == "runner_resource_limit", sanitized
    d = sram.regs(full)
    assert d[1] == 1 and d[2] == 5 and d[3] == 1, d
    assert a7(full) == STACK, hex(a7(full))

    # 2. An ordinary JSR/RTS is unchanged: the genuine continuation still returns.
    sanitized, full = run(cli, compiler, root, work, "ordinary_jsr", first_call() + tail())
    assert sanitized["result"] == "runner_resource_limit", sanitized
    d = sram.regs(full)
    assert d[2] == 5 and d[3] == 1 and a7(full) == STACK, (d, hex(a7(full)))

    # 3. Fail closed with the RTS uncommitted: the callee ran, the pushed-address code did not, and A7 still addresses the
    #    unpopped slot.
    refusals = {
        # the immediate is not a code address (odd, so never an instruction boundary)
        "non_code_immediate": (first_call() + [push_imm("cont", 1), jmp("callee")] + tail(), STACK - 4),
        # an EVEN immediate (aligned, as an instruction address would be) that lies beyond the image, so no final emitted
        # identity exists there: only emitted identities may become return targets
        "unrepresented_even_immediate": (first_call() + [push_imm_literal(UNREPRESENTED), jmp("callee")] + tail(), STACK - 4),
        # a code address stored through a non-A7 pointer and then A7 switched to it (SEG-153-T038/T040, not this correction)
        "non_a7_store_then_switch": (first_call() + [sram.movea_l_imm(1, OTHER_STACK), store_imm_predec_a1("cont"), A1_TO_A7, jmp("callee")]
                                     + tail(), OTHER_STACK - 4),
        # the value reaches the stack only through a register: no static immediate is pushed
        "via_register": (first_call() + [move_imm_d0("cont"), PUSH_D0, jmp("callee")] + tail(), STACK - 4),
        # the in-place store at (A7), not the push form
        "in_place": (first_call() + [SUBQ_4_A7, store_imm_ind("cont"), jmp("callee")] + tail(), STACK - 4),
    }
    for name, (items, expected_a7) in refusals.items():
      sanitized, full = run(cli, compiler, root, work, "refuse_" + name, items)
      assert sram.stop(sanitized) == MISMATCH, (name, sanitized)
      d = sram.regs(full)
      assert d[2] == 5 and d[3] == 1 and d[1] == 0, (name, d)
      assert a7(full) == expected_a7, (name, hex(a7(full)))
  print("genesis_pushed_immediate_return_generated_test: OK")


if __name__ == "__main__":
  main()
