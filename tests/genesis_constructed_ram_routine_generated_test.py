#!/usr/bin/env python3
"""ADR 0435: a routine that the cartridge constructs in work RAM from constants (an unrolled copy routine written by counted loops).

Project-authored synthetic Genesis images only; no commercial data. The constructed routines are `MOVE.B d16(A1),(A2)+` repeated, then RTS.

P  the production emit route gives every constructed instruction a static entry, deterministically, for a loop that is counted by its
   caller and adds to the displacement (shape 1), and for nested loops with constants read through the PC (shape 2);
R  the generated program constructs and runs the routine; a displacement that is changed afterwards is the one that is used, every other
   changed byte and a routine that was never constructed stop with the existing typed stop, nothing committed;
N  a loop count that no caller brings or on which two callers disagree, a stored value that is no constant, a routine without an end,
   one that is longer than the bound, and an odd or non-work-RAM destination give no entry.
"""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import genesis_static_ram_jmp_thunk_generated_test as base  # noqa: E402  (shared helpers: image, emit, compile_and_run, has_entry)

CTOR, TABLE = 0x600, 0x800
ROUTINE = 0x00FF9000
CALL_ROUTINE = [0x267C, 0x00FF, 0x9000, 0x4E93]              # MOVEA.L #routine,A3 ; JSR (A3)
POINTERS = [0x227C, 0x00FF, 0xB800, 0x247C, 0x00FF, 0xA000]  # MOVEA.L #$FFB800,A1 ; MOVEA.L #$FFA000,A2


def one_loop(lea=(0x41F8, 0x9000), instruction=(0x203C, 0x14E9, 0x0000), count=(), end=(0x30BC, 0x4E75), tail=0x51CF):
    """LEA routine,A0 ; MOVE.L #$14E90000,D0 ; L: MOVE.L D0,(A0)+ ; ADDQ.W #4,D0 ; DBRA D7,L ; MOVE.W #$4E75,(A0) ; RTS"""
    return [*lea, *instruction, *count, 0x20C0, 0x5840, tail, 0xFFFA, *end, 0x4E75]


def nested(table=TABLE):
    """MOVEM.L table(PC),D0-D1 ; LEA routine,A0 ; MOVEQ #1,D6 ; O: MOVEQ #2,D5 ; I: MOVE.L D0,(A0)+ ; SUBQ.W #1,D5 ; BNE I ; MOVE.L D1,(A0)+ ; DBRA D6,O ; end"""
    return [0x4CFA, 0x0003, (table - (CTOR + 4)) & 0xFFFF, 0x41F8, 0x9000, 0x7C01, 0x7A02, 0x20C0, 0x5345, 0x66FA, 0x20C1, 0x51CE, 0xFFF4, 0x30BC, 0x4E75, 0x4E75]


def call(count=2, at=0x200, before=0):
    """(MOVEQ #count,D7 ;) BSR.W constructor"""
    words = [] if count is None else [0x7E00 | count]
    return words + [0x6100, (CTOR - (at + 2 * (before + len(words)) + 2)) & 0xFFFF]


def program(ctor, main=None, extra=None):
    main = call() if main is None else main
    return base.image(base.spin(main + POINTERS + CALL_ROUTINE), vectors=False,
                      extra={CTOR: ctor, TABLE: [0x14E9, 0x0001, 0x14E9, 0x0005], **(extra or {})})


HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "runtime.h"
#define main generated_bridge_main
#include "generated.c"
#undef main

static const uint8_t expected[] = {EXPECTED};
#define N ((uint32_t)sizeof expected)
int main(void) {
  GenesisRuntime made = {0}, r, before; GenesisControlTransfer t;
  uint32_t k, slot;
  static const GenesisOwnedCartridgeRegion cartridge[] = {{UINT32_C(0), UINT32_C(0x4000), genesis_owned_region_data_0, UINT32_C(0x4000)}};
  made.owned_regions = cartridge; made.owned_region_count = 1U;
  made.pc = UINT32_C(0x200); made.a[7] = UINT32_C(0x00FFFE00); made.sr = UINT16_C(0x2700);
  for (k = 0; k < 16U; ++k) made.work_ram[0xB800U + k] = (uint8_t)(0x10U + k);
  before = made; before.pc = UINT32_C(0x00FF9000); r = before;
  t = genesis_bridge_dispatch(&r);   /* never constructed */
  assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET && memcmp(r.work_ram, before.work_ram, sizeof r.work_ram) == 0);
  for (k = 0; k < 400U && memcmp(&made.work_ram[0xA000], expected, N) != 0; ++k) {
    t = genesis_bridge_dispatch(&made);
    assert(t.kind != GENESIS_STOP);
    made.pc = t.next_pc;
  }
  assert(k < 400U);                  /* the program itself constructs and runs it */
  for (slot = 0; slot < N; ++slot) {
    const uint32_t at = UINT32_C(0x9000) + 4U * slot;
    uint32_t b;
    before = made; before.pc = UINT32_C(0x00FF0000) + at; before.a[1] = UINT32_C(0x00FFB800); before.a[2] = UINT32_C(0x00FFB000);
    r = before; r.work_ram[at + 3U] = 9U;   /* another displacement: the live one is used */
    t = genesis_bridge_dispatch(&r);
    assert(t.kind != GENESIS_STOP && r.work_ram[0xB000] == 0x19U);
    for (b = 0; b < 2U; ++b) {              /* another instruction: the guard refuses */
      r = before; r.work_ram[at + b] ^= 1U;
      t = genesis_bridge_dispatch(&r);
      assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET && r.pc == before.pc && r.work_ram[0xB000] == 0U);
    }
  }
  before = made; before.pc = UINT32_C(0x00FF9000) + 4U * N; r = before; r.work_ram[0x9001U + 4U * N] ^= 2U;   /* the RTS at the end */
  t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_STOP && r.a[7] == before.a[7]);
  return 0;
}
'''


def main():
    cli, compiler, root = sys.argv[1:4]
    with tempfile.TemporaryDirectory() as temporary:
        work = pathlib.Path(temporary)
        for name, rom, expected in (("one_loop", program(one_loop()), (0x10, 0x14, 0x18)),
                                    ("nested", program(nested(), main=call(None)), (0x11, 0x11, 0x15) * 2)):
            first, second = base.emit(cli, work, name, rom), base.emit(cli, work, name + "_again", rom)
            assert first.returncode == 0 and first.stdout == second.stdout, first.stderr
            n = len(expected)
            assert [base.has_entry(first.stdout, ROUTINE + 4 * k) for k in range(n + 2)] == [True] * (n + 1) + [False], name
            assert not base.has_entry(first.stdout, ROUTINE + 2), "an operand is not an entry"
            ran = base.compile_and_run(root, compiler, work, name + "_run", first.stdout, HARNESS.replace("EXPECTED", ", ".join(map(str, expected))))
            assert ran.returncode == 0, (name, ran.stdout, ran.stderr)

        agree = program(one_loop(), main=call() + call(before=3))
        assert base.has_entry(base.emit(cli, work, "agree", agree).stdout, ROUTINE), "two callers with the same count"
        refused = {
            "no_count": program(one_loop(), main=call(None)),
            "callers_disagree": program(one_loop(), main=call() + call(3, before=3)),
            "value_not_constant": program(one_loop(instruction=(0x2038, 0x8000))),       # MOVE.L ($8000).W,D0
            "no_end": program(one_loop(end=(0x30BC, 0x4E71))),                             # NOP instead of RTS
            "too_long": program(one_loop(count=(0x3E3C, 0x0FFF))),                         # MOVE.W #$0FFF,D7: 16 KiB
            "odd_destination": program(one_loop(lea=(0x41F8, 0x9001))),
            "not_work_ram": program(one_loop(lea=(0x41F8, 0x1000))),
            "table_outside_the_cartridge": program(nested(table=CTOR + 4 + 0x7FFE)),
        }
        for name, rom in refused.items():
            out = base.emit(cli, work, name, rom)
            assert out.returncode == 0, (name, out.stderr)
            assert not any(base.has_entry(out.stdout, ROUTINE + d) for d in range(0, 16, 2)), name
    print("genesis_constructed_ram_routine_generated_test: OK")


if __name__ == "__main__":
    main()
