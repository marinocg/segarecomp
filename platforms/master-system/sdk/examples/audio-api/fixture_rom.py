#!/usr/bin/env python3
"""The synthetic cartridge of the Master System audio-API example (SEG-145-T013). Project-authored bytes only: a tiny INVENTED sound driver, not a game and not any real game's format.

Once per frame, in its VBlank interrupt, the program serves its OWN sound interface, three work-RAM bytes:
  $C020  effect mailbox   0 = none; 3, 4 or 5 play an effect on PSG square channel 1 for 8 frames
  $C021  music mailbox    0 = none; 1 or 2 play a theme on PSG square channel 0, 127 stops it
  $C022  accepted         the last command the driver forwarded (an observable level)
A mailbox holds one value; the driver clears it when it forwards it. The program starts theme 1 itself through the same mailbox.

usage: fixture_rom.py <output.sms>"""
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[5] / "tools"))
import sms_fixture_rom as builder  # noqa: E402


def source():
    def reg(number, value):
        return ["        ld a,0x%02X" % value, "        out (0xBF),a", "        ld a,0x%02X" % (0x80 | number), "        out (0xBF),a"]

    def psg(value):
        return ["        ld a,0x%02X" % value, "        out (0x7F),a"]

    def tone(latch):   # C = command value: period low nibble = value, high bits = 8 + value
        return ["        ld a,c", "        and 0x0F", "        or 0x%02X" % latch, "        out (0x7F),a", "        ld a,c", "        and 0x0F", "        add a,8", "        out (0x7F),a"]

    lines = [".org 0x0000", "        di", "        im 1", "        ld sp,0xDFF0", "        jp main",
             ".org 0x0038", "        jp vblank",
             ".org 0x0066", "        retn",
             ".org 0x0100", "main:", "        ld hl,0xC000", "        ld de,0xC001", "        ld bc,0x00FF", "        ld (hl),0", "        ldir",
             "        ld a,1", "        ld (0xC021),a"]
    for value in (0x9F, 0xBF, 0xDF, 0xFF):
        lines += psg(value)
    for number, value in {0: 0x06, 1: 0x80, 2: 0x0E, 5: 0x7E, 6: 0x00, 7: 0x00, 8: 0x00, 9: 0x00, 10: 0xFF}.items():
        lines += reg(number, value)
    lines += ["        in a,(0xBF)"] + reg(1, 0xE0)
    lines += ["        ei", "idle:   halt", "        jr idle",
              "vblank:", "        push af", "        push bc", "        in a,(0xBF)",
              "        ld a,(0xC021)", "        or a", "        jr z,no_music", "        ld c,a", "        xor a", "        ld (0xC021),a", "        ld a,c", "        ld (0xC022),a",
              "        cp 127", "        jr nz,play_music"]
    lines += psg(0x9F) + ["        jr no_music", "play_music:"] + tone(0x80) + psg(0x92)
    lines += ["no_music:", "        ld a,(0xC023)", "        or a", "        jr z,sfx_idle", "        dec a", "        ld (0xC023),a", "        jr nz,sfx_idle"] + psg(0xBF)
    lines += ["sfx_idle:", "        ld a,(0xC020)", "        or a", "        jr z,no_sfx", "        ld c,a", "        xor a", "        ld (0xC020),a", "        ld a,c", "        ld (0xC022),a"]
    lines += tone(0xA0) + psg(0xB1) + ["        ld a,8", "        ld (0xC023),a", "no_sfx:", "        pop bc", "        pop af", "        ei", "        reti"]
    return "\n".join(lines) + "\n"


def build():
    image, _ = builder.Assembler(source()).assemble()
    return builder.build_rom(0x8000, image, {})


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    pathlib.Path(sys.argv[1]).write_bytes(build())
