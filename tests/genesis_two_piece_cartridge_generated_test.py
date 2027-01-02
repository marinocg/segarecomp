#!/usr/bin/env python3
"""ADR 0433: a cartridge whose header declares two ROM pieces with a gap between them, through the production emit route.

Project-authored synthetic images only. Code in the first piece stores a word into ROM (discarded), clears a serial control register (a
byte CLR reads it first), jumps to the second piece at its own address and reads both pieces and a mirror of the first one in the gap.
The licence register's long store stands behind a version test that is never true. Negative: the same image without the declaration has no
code at that address and is refused, and the strict ROM-write policy keeps its typed stop at the static store.
"""
import pathlib
import struct
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import genesis_cartridge_sram_generated_test as t  # noqa: E402  (project-authored program helpers)

PIECE, SECOND = 0x10000, 0x40000


def rom(first, second, declared=True):
    image = bytearray(t.build_rom(first, size=2 * PIECE, header=None))
    image[PIECE + 0x200:PIECE + 0x200 + len(second)] = second
    image[PIECE + 0x1000:PIECE + 0x1004] = b"TWO!"
    image[0x1000:0x1004] = b"ONE!"
    if declared:
        image[0x1A0:0x1A8] = struct.pack(">II", 0, SECOND + PIECE - 1)
        image[0x1E0:0x1E8] = struct.pack(">II", PIECE, SECOND - 1)
    return bytes(image)


def main():
    cli, compiler, root = sys.argv[1:4]
    second = bytes.fromhex("2039" f"{SECOND + 0x1000:08X}"        # MOVE.L second piece,D0
                           "2239" "00001000"                      # MOVE.L first piece,D1
                           "247C" f"{2 * PIECE + 0x1000:08X}"     # MOVEA.L #a mirror of the first piece,A2
                           "2412"                                 # MOVE.L (A2),D2
                           "267C" f"{SECOND + 0x200 + 26:08X}" "4ED3")  # MOVEA.L #itself,A3 ; JMP (A3)
    first = ("33FC" "1234" "00001000"                             # MOVE.W #$1234,$1000.L: a store into ROM
             "23FC" "41424344" "00001000"                         # MOVE.L #...,$1000.L
             "4239" "00A10013"                                    # CLR.B $A10013
             "1639" "00A10001" "0203000F" "670A"                  # MOVE.B version,D3 ; ANDI.B #15,D3 ; BEQ past the licence
             "23FC" "53454741" "00A14000"                         # MOVE.L #'SEGA',$A14000
             "4EF9" f"{SECOND + 0x200:08X}")                      # JMP the second piece
    with tempfile.TemporaryDirectory() as temporary:
        work = pathlib.Path(temporary)
        source, stop, full = t.exercise(cli, compiler, root, work, "two", rom(first, second))
        assert t.stop(stop) == ("unresolved_indirect_target", "reached_unresolved_direct_edge"), stop   # the closing JMP (A3), which nothing compiled
        d = t.regs(full)
        assert d[:3] == [int.from_bytes(b, "big") for b in (b"TWO!", b"ONE!", b"ONE!")], d
        assert "runtime.owned_region_count = UINT32_C(5);" in source.read_text()   # two pieces, three mirrors in the gap
        # Without the declaration nothing stands at that address, as before.
        try:
            t.emit(cli, rom(first, second, declared=False), work, "undeclared", aot=False)
        except AssertionError as refused:
            assert "translation rejected" in str(refused), refused
        else:
            raise AssertionError("an image without the declaration has no second piece")
        # The strict policy keeps its typed stop at the same static store.
        source = t.emit(cli, rom(first, second), work, "strict", aot=False)
        stop, _ = t.run_program(compiler, root, source, work, "strict", env={"SEGARECOMP_GENESIS_ROM_WRITES": "strict"})
        assert t.stop(stop) == ("unsupported_memory_region", "rom_write_prohibited"), stop
    print("genesis_two_piece_cartridge_generated_test: OK")


if __name__ == "__main__":
    main()
