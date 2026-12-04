#!/usr/bin/env python3
"""SEG-153-T043 (ADR 0338 production constraints): counted-constructor recognition extending the ADR 0271 static work-RAM `JMP (xxx).L` producer.

Project-authored synthetic Genesis images only; no commercial data. A table of thunk slots is built by one closed counted loop:

    LEA table(PC),A0 ; LEA $F000.W,A1 ; MOVE.W (A0)+,D0
  L: MOVE.W #$4EF9,(A1)+ ; MOVEQ #0,D1 ; MOVE.W (A0)+,D1 ; MOVE.L D1,(A1)+ ; DBRA D0,L

Fixtures:
P  positive: every slot of the loop has a static entry in the first emission; emission is deterministic; the guard compares the
   opcode word only and the operand stays live (never a fixed successor).
R  run-time semantics of an admitted slot: a destination changed after construction reaches the new compiled target with the
   same timing; an odd destination, a destination outside the admitted execution authority (device space, beyond the image,
   work RAM), a corrupted opcode word, and a never-installed slot all stop with the existing typed stops, nothing committed.
N  negatives: unbounded or unrecognized constructor shapes admit nothing (extra prologue instruction, non-constant register,
   different opcode, other moveq value, missing DBRA, foreign entry into the sequence, odd or non-RAM destination, a count that
   exceeds the bound or runs past the work RAM); a slot whose opcode word is overwritten by another reachable store is excluded
   while its neighbours remain; a store that only changes a slot's operand excludes nothing.
Also: the existing ADR 0271 vector-root producer is unchanged (see genesis_static_ram_jmp_thunk_generated_test.py).
"""
import hashlib
import pathlib
import struct
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import genesis_static_ram_jmp_thunk_generated_test as base  # noqa: E402  (shared helpers: image, emit, compile_and_run, has_entry)

TABLE = 0x1800
DEST = 0x00FFF000            # LEA $F000.W,A1 sign-extends to $FFFFF000 = work RAM $FFF000
SLOTS = [DEST + 6 * k for k in range(4)]
HANDLER_A, HANDLER_B = 0x2000, 0x3000


def loop_code(*, start=0x200, count_reg_load=True, extra_prologue=(), dest_lea=(0x43F8, 0xF000), opcode=0x4EF9, moveq=0x7200, tail_op=0x51C8,
              non_constant_dest=False):
    """The constructor placed at `start` (words); the table is placed by `table_words`."""
    code = [0x41FA, (TABLE - (start + 2)) & 0xFFFF]                           # LEA d16(PC),A0 (PC = its extension word)
    code += [0x2242] if non_constant_dest else list(dest_lea)                  # LEA abs.W,A1 (or MOVEA.L D2,A1: not a constant)
    code += list(extra_prologue)
    if count_reg_load:
        code += [0x3018]                                                       # MOVE.W (A0)+,D0
    loop = start + 2 * len(code)
    code += [0x32FC, opcode, moveq, 0x3218, 0x22C1]                            # MOVE.W #op,(A1)+ ; MOVEQ #0,D1 ; MOVE.W (A0)+,D1 ; MOVE.L D1,(A1)+
    dbra_at = start + 2 * len(code)
    code += [tail_op, (loop - (dbra_at + 2)) & 0xFFFF]
    return code


def loop_address(start=0x200, count_reg_load=True):
    return start + 2 * (2 + 2 + (1 if count_reg_load else 0))


def table_words(count_minus_one=3, targets=(HANDLER_A, HANDLER_B, 0x1000, 0x2000)):
    return {TABLE: [count_minus_one] + list(targets)}


def construct(code, table=None, vectors=False, keep=True):
    return base.image(base.spin(code) if keep else code, vectors=vectors, extra=table if table is not None else table_words())


HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "runtime.h"
#define main generated_bridge_main
#include "generated.c"
#undef main

static GenesisRuntime fresh(uint32_t pc) {
  GenesisRuntime r = {0};
  r.pc = pc; r.a[7] = UINT32_C(0x00FFFE00); r.sr = UINT16_C(0x2700);
  return r;
}
static void thunk(GenesisRuntime *r, uint32_t at, uint16_t opcode, uint32_t operand) {
  uint8_t b[6] = {(uint8_t)(opcode >> 8), (uint8_t)opcode, (uint8_t)(operand >> 24), (uint8_t)(operand >> 16), (uint8_t)(operand >> 8), (uint8_t)operand};
  memcpy(&r->work_ram[at - UINT32_C(0x00FF0000)], b, 6);
}
static void assert_untouched(const GenesisRuntime *r, const GenesisRuntime *before) {
  assert(r->pc == before->pc && r->sr == before->sr && memcmp(r->d, before->d, sizeof r->d) == 0 && memcmp(r->a, before->a, sizeof r->a) == 0);
  assert(r->scheduler.master_ticks == before->scheduler.master_ticks);
  assert(memcmp(r->work_ram, before->work_ram, sizeof r->work_ram) == 0);
}

int main(void) {
  GenesisRuntime r, before; GenesisControlTransfer t;
  const uint32_t slot[4] = {UINT32_C(0x00FFF000), UINT32_C(0x00FFF006), UINT32_C(0x00FFF00C), UINT32_C(0x00FFF012)};
  uint64_t ticks = 0;
  /* every slot of the loop dispatches through its own static entry to the live operand: the operand is never a fixed successor */
  for (unsigned i = 0; i < 4; ++i) {
    r = fresh(slot[i]); thunk(&r, slot[i], 0x4EF9, UINT32_C(0x00002000)); before = r;
    t = genesis_bridge_dispatch(&r);
    assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == UINT32_C(0x2000) && r.pc == UINT32_C(0x2000));
    const uint64_t cost = r.scheduler.master_ticks - before.scheduler.master_ticks;
    assert(cost != 0U);
    if (i == 0U) ticks = cost; else assert(cost == ticks);
  }
  /* a destination changed after construction (a valid retarget) reaches the new target with identical timing */
  r = fresh(slot[1]); thunk(&r, slot[1], 0x4EF9, UINT32_C(0x00002000));
  t = genesis_bridge_dispatch(&r); assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == UINT32_C(0x2000));
  r = fresh(slot[1]); thunk(&r, slot[1], 0x4EF9, UINT32_C(0x00003000)); before = r;
  t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == UINT32_C(0x3000) && r.scheduler.master_ticks - before.scheduler.master_ticks == ticks);
  /* the operand's high byte is masked to the 24-bit program bus */
  r = fresh(slot[2]); thunk(&r, slot[2], 0x4EF9, UINT32_C(0xAB002000)); before = r;
  t = genesis_bridge_dispatch(&r); assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == UINT32_C(0x2000));
  /* odd, device-space, beyond-the-image and work-RAM destinations: the existing typed stop, nothing committed */
  const uint32_t bad[] = {UINT32_C(0x00002001), UINT32_C(0x00A10000), UINT32_C(0x00500000), UINT32_C(0x00FF0100), UINT32_C(0x00000001), UINT32_C(0xFFFFFFFF)};
  for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
    r = fresh(slot[3]); thunk(&r, slot[3], 0x4EF9, bad[i]); before = r;
    t = genesis_bridge_dispatch(&r);
    assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_UNRESOLVED_INDIRECT_TARGET);
    assert_untouched(&r, &before);
  }
  /* a corrupted opcode word (JSR, JMP.W, NOP, JMP (A0), a flipped bit) and a never-installed slot: the guard refuses */
  const uint16_t other[] = {0x4EB9, 0x4EF8, 0x4E71, 0x4ED0, 0xCEF9, 0x4EFB, 0x4EF1, 0x0000};
  for (unsigned i = 0; i < sizeof other / sizeof other[0]; ++i) {
    r = fresh(slot[0]); thunk(&r, slot[0], other[i], UINT32_C(0x00002000)); before = r;
    t = genesis_bridge_dispatch(&r);
    assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET);
    assert_untouched(&r, &before);
  }
  r = fresh(slot[2]); before = r;
  t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET);
  assert_untouched(&r, &before);
  /* an address between two slots (the operand of a slot) is not an entry */
  r = fresh(slot[0] + 2U); thunk(&r, slot[0], 0x4EF9, UINT32_C(0x00002000)); before = r;
  t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_STOP);
  return 0;
}
'''


def entries(result, slots=SLOTS):
    return [base.has_entry(result.stdout, s) for s in slots]


def main():
    cli, compiler, root = sys.argv[1:4]
    with tempfile.TemporaryDirectory() as temporary:
        work = pathlib.Path(temporary)

        # P: positive recognition, determinism, guard shape.
        good = construct(loop_code())
        first, second = base.emit(cli, work, "good", good), base.emit(cli, work, "good2", good)
        assert first.returncode == 0 and first.stdout == second.stdout, first.stderr
        assert entries(first) == [True] * 4, "every slot of the constructor has a static entry in the first emission"
        assert not base.has_entry(first.stdout, DEST + 2) and not base.has_entry(first.stdout, DEST + 24), "only the opcode word addresses of the loop's slots"
        body = first.stdout.split("genesis_aot_00FFF000(GenesisRuntime *runtime)")[1].split("genesis_aot_00FFF006")[0]
        assert "work_ram[UINT32_C(61440)] != UINT8_C(0x4E)" in body and "work_ram[UINT32_C(61441)] != UINT8_C(0xF9)" in body
        assert "work_ram[UINT32_C(61442)] != " not in body and "genesis_compiled_entry_lookup(m68k_indirect_ea) == NULL" in body
        assert "pc = UINT32_C(" not in body, "the live operand is never a fixed successor"

        # R: run-time semantics through the generated program.
        ran = base.compile_and_run(root, compiler, work, "run_bin", first.stdout, HARNESS)
        assert ran.returncode == 0, (ran.stdout, ran.stderr)

        # A destination that the program changes after construction is not a conflict (the operand is live): the slot stays admitted.
        retarget = construct(loop_code() + [0x21FC, 0x0000, 0x3000, 0xF008])  # MOVE.L #$3000,($F008).W: slot 1's operand
        out = base.emit(cli, work, "retarget_operand", retarget)
        assert out.returncode == 0 and entries(out) == [True] * 4, out.stderr

        # N: unbounded or unrecognized constructor shapes and ambiguity admit nothing for the affected slots.
        none = [False] * 4
        shapes = {
            "extra_prologue_instruction": construct(loop_code(extra_prologue=[0x4E71])),                 # NOP between the loads: not the closed prologue
            "no_count_load": construct(loop_code(count_reg_load=False)),
            "non_constant_destination": construct(loop_code(non_constant_dest=True)),
            "different_opcode": construct(loop_code(opcode=0x4EB9)),                                      # JSR is not a thunk form
            "different_moveq_value": construct(loop_code(moveq=0x7201)),                                  # not a zero extension
            "no_dbra": construct(loop_code(tail_op=0x6000)),                                                # BRA instead of DBRA: unbounded
            "odd_destination": construct(loop_code(dest_lea=(0x43F8, 0xF001))),
            "destination_not_work_ram": construct(loop_code(dest_lea=(0x43F8, 0x1000))),                 # a ROM address
            "count_exceeds_bound": construct(loop_code(), table={TABLE: [0x0100] + [0x2000] * 4}),         # 257 slots
            "count_unbounded": construct(loop_code(), table={TABLE: [0xFFFF] + [0x2000] * 4}),             # 65,536 slots: past the work RAM
        }
        for name, rom in shapes.items():
            out = base.emit(cli, work, f"neg_{name}", rom)
            assert out.returncode == 0, (name, out.stderr)
            assert entries(out) == none, name
        # A foreign entry into the closed sequence (a second reachable branch to the loop head) breaks the shape.
        start = 0x202                                                   # one NOP first, then the constructor
        shifted = [0x4E71] + loop_code(start=start)
        jumper = [0x6000 | ((loop_address(start) - (0x200 + 2 * len(shifted) + 2)) & 0xFF)]   # BRA.S to the loop head
        out = base.emit(cli, work, "neg_foreign_entry", base.image(shifted + jumper + [0x60FE], extra=table_words()))
        assert out.returncode == 0 and entries(out) == none, out.stderr

        # An overwritten opcode word excludes exactly that slot; its neighbours stay admitted.
        conflict = construct(loop_code() + [0x31FC, 0x4E71, 0xF006])    # MOVE.W #$4E71,($F006).W over slot 1's opcode word
        out = base.emit(cli, work, "neg_conflict_slot", conflict)
        assert out.returncode == 0 and entries(out) == [True, False, True, True], out.stderr
        straddle = construct(loop_code() + [0x21FC, 0x4E71, 0x4E71, 0xF00A])  # a long store over $F00A-$F00D covers slot 2's opcode word ($F00C)
        out = base.emit(cli, work, "neg_conflict_long", straddle)
        assert out.returncode == 0 and entries(out) == [True, True, False, True], out.stderr

        # Unreachable construction (the loop is only data) is not evidence.
        data_only = base.image([0x60FE], extra={0x1900: loop_code()})
        out = base.emit(cli, work, "neg_unreachable", data_only)
        assert out.returncode == 0 and entries(out) == none

        # The ADR 0271 vector-root producer is unchanged next to the new one.
        both = base.image(base.spin(loop_code() + base.stores()), extra=table_words())
        out = base.emit(cli, work, "with_vector_roots", both)
        assert out.returncode == 0 and entries(out) == [True] * 4 and base.has_entry(out.stdout, base.V_STUB) and base.has_entry(out.stdout, base.H_STUB)
    print("genesis_static_ram_jmp_thunk_constructor_generated_test: OK")


if __name__ == "__main__":
    main()
