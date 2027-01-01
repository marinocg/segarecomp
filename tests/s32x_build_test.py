#!/usr/bin/env python3
"""`segarecomp 32x build` end to end with an authored cartridge: every processor runs compiled code, and what is not in the map stops by name.

usage: s32x_build_test.py SEGARECOMP CC
"""
import hashlib
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
SIZE = 0x10000
SUB, SOUND = 0x1000, 0x600


def code(text):
    return bytes.fromhex("".join(line.split(";")[0] for line in text.splitlines()).replace(" ", ""))


def cartridge():
    rom = bytearray(SIZE)

    def put(at, data):
        rom[at:at + len(data)] = data

    put(0, bytes.fromhex("00fffe00 00000400"))
    put(0x100, b"SEGA 32X        ")
    put(0x18e, b"\x12\x34")
    put(0x3c0, b"MARS TEST       " + bytes.fromhex("00000000 00001000 00000000 00000100 06000000 06000080 06000000 06000000"))
    put(0x400, code("""
        41f8 0480            ; lea $480.w,a0        the adapter takes the cartridge away from
        43f9 00ff 0000       ; lea $ff0000,a1       address 0, so the switch runs from work RAM
        7007                 ; moveq #7,d0
        32d8                 ; move.w (a0)+,(a1)+
        51c8 fffc            ; dbra d0,-2
        4ef9 00ff 0000       ; jmp $ff0000"""))
    put(0x480, code("""
        13fc 0003 00a1 5101  ; move.b #3,$a15101    adapter on, SH-2 released
        4ef9 0088 0500       ; jmp $880500
        4e71"""))
    put(0x500, code("""
        3039 00a1 512e       ; move.w $a1512e,d0    what the first SH-2 says
        0c40 1234            ; cmpi.w #$1234,d0
        66f4                 ; bne -12
        33fc fc1f 00a1 5202  ; move.w #$fc1f,$a15202  colour 1: magenta, in front
        33fc 0040 00a1 5184  ; fill 65 unused words of the frame buffer
        33fc ff00 00a1 5186
        33fc 0101 00a1 5188
        0839 0001 00a1 518b  ; btst #1,$a1518b      it takes time
        67fe                 ; beq *                silence if it does not
        0839 0001 00a1 518b
        66f6                 ; bne -10              and ends
        33fc 4000 00c0 0004  ; half a command of the picture chip, and half with a bit that means nothing:
        33fc 0004 00c0 0004  ; it is taken, and what is written after it goes nowhere
        33fc 1234 00c0 0000
        33fc 0100 00a1 1100  ; the sound processor's bus
        33fc 0100 00a1 1200
        41f9 0088 0600       ; lea $880600,a0
        43f9 00a0 0000       ; lea $a00000,a1
        7006                 ; moveq #6,d0
        12d8                 ; move.b (a0)+,(a1)+
        51c8 fffc            ; dbra d0,-2
        33fc 0000 00a1 1200  ; reset it
        33fc 0100 00a1 1200
        33fc 0000 00a1 1100  ; and let it run
        323c 2000            ; move.w #$2000,d1
        51c9 fffe            ; dbra d1,*
        33fc 0100 00a1 1100
        1039 00a0 1000       ; move.b $a01000,d0    what it left
        13c0 00a1 512b       ; move.b d0,$a1512b
        3039 00a1 5128       ; move.w $a15128,d0    what the second SH-2 says
        0c40 005a            ; cmpi.w #$5a,d0
        66f4                 ; bne -12
        0c39 00a5 00a1 512b  ; cmpi.b #$a5,$a1512b
        66fe                 ; bne *                silence: the picture stays as it was
        33fc 83e0 00a1 5202  ; move.w #$83e0,$a15202  green: everything answered
        33fc 8164 00c0 0004  ; picture chip: on, with its interrupt
        46fc 2000            ; move #$2000,sr
        60fe                 ; bra *"""))
    put(0x2ae, code("4e73"))   # rte: where the adapter's vector for it leads
    put(SOUND, code("3ea5 320010 18fe"))   # ld a,$a5; ld ($1000),a; jr *
    put(SUB, code("""
        d110 e080 2100       ; r1=$20004000, the picture is the SH-2's
        d210 9016            ; r2=the frame buffer, r0=$0100: every line starts at word 256
        e370 4300            ; 224 lines
        2201 7202 4310 8bfb
        d20e 900f            ; r2=line data, r0=$0101
        e350 4300            ; 160 words
        2201 7202 4310 8bfb
        d40c e001 8041 804b  ; r4=$20004100: packed pixels, show the other buffer
        e000 2100            ; the picture is the 68000's
        d50b 9004 2501       ; r5=$2000402e, r0=$1234
        affe 0009            ; bra *
        0100 0101 1234 0009 0009"""))
    literals = {0x44: 0x20004000, 0x48: 0x24000000, 0x4c: 0x24000200, 0x50: 0x20004100, 0x54: 0x2000402e}
    for at, value in literals.items():
        put(SUB + at, value.to_bytes(4, "big"))
    # The second SH-2 rewrites the number in its own instruction before it runs it.
    put(SUB + 0x80, code("""
        d103 e02d 4000 2100  ; r1=$0600008b; r0=$2d*2; mov.b r0,@r1
        0009
        e000                 ; becomes mov #$5a,r0
        d202 2201            ; r2=$20004028; mov.w r0,@r2
        affd 0009            ; bra -2               and again, for ever
        0009 0009"""))
    put(SUB + 0x94, bytes.fromhex("0600008b 20004028"))
    put(SIZE - 2, b"\x4e\xf9")   # half a jump
    return bytes(rom)


def pad_cartridge(rom):
    """ADR 0426: the same cartridge with another 68000 program, which makes the backdrop of what a pad answers: red is X and Z, blue the mark of a six-button pad. Its header names one."""
    rom = bytearray(rom)
    rom[0x190:0x1a0] = b"J6              "
    program = code("""
        13fc 0040 00a1 0003  ; move.b #$40,$a10003  TH high
        13fc 0040 00a1 0009  ; move.b #$40,$a10009  and an output
        33fc 8144 00c0 0004  ; move.w #$8144,$c00004  picture on
        7202                 ; moveq #2,d1
        13fc 0000 00a1 0003  ; move.b #0,$a10003    TH falls three times
        1639 00a1 0003       ; move.b $a10003,d3    low
        13fc 0040 00a1 0003  ; move.b #$40,$a10003
        1039 00a1 0003       ; move.b $a10003,d0    high
        51c9 ffe2            ; dbra d1,-30
        0240 000f            ; andi.w #$f,d0
        0a40 000f            ; eori.w #$f,d0        Mode, X, Y, Z: 1 = held
        d040                 ; add.w d0,d0
        0803 0000            ; btst #0,d3           up is released and reads held: the mark
        6604                 ; bne +4
        0040 0e00            ; ori.w #$e00,d0
        23fc c000 0000 00c0 0004  ; move.l #$c0000000,$c00004
        33c0 00c0 0000       ; move.w d0,$c00000
        343c 1000            ; move.w #$1000,d2     longer than the pad counts
        51ca fffe            ; dbra d2,*
        60b4                 ; bra""")
    at = 0x418                                                      # the seventh word pair: where the loop starts
    program = program[:-1] + bytes([(at - (0x400 + len(program))) & 0xff])
    rom[0x400:0x400 + len(program)] = program
    return bytes(rom)


def fix(rom):
    """PC-relative operands of the SH-2 code, from where things are."""
    rom = bytearray(rom)

    def literal(at, target, word=False):
        base = (at + 4) if word else (at + 4) & ~3
        step = 2 if word else 4
        rom[SUB + at + 1] = (target - base) // step

    tail = 0x3c
    for at, target in ((0, 0x44), (6, 0x48), (0x16, 0x4c), (0x26, 0x50), (0x32, 0x54), (0x80, 0x94), (0x8c, 0x98)):
        assert rom[SUB + at] & 0xf0 == 0xd0, hex(at)
        literal(at, target)
    for at, target in ((8, tail), (0x18, tail + 2), (0x34, tail + 4)):
        assert rom[SUB + at] & 0xf0 == 0x90, hex(at)
        literal(at, target, True)
    return bytes(rom)


def sealed(state):
    """The state with the checksum of its bytes (platforms/32x/state.c)."""
    def mix(data):
        mask, k = (1 << 64) - 1, 0xff51afd7ed558ccd
        h = 0x9e3779b97f4a7c15 ^ len(data)
        whole = len(data) // 8 * 8
        for (word,) in struct.iter_unpack("<Q", data[:whole]):
            h = (h ^ word) * k & mask
            h ^= h >> 32
        for byte in data[whole:]:
            h = (h ^ byte) * k & mask
        return h ^ h >> 29
    return state[:88] + struct.pack("<Q", mix(state[:88]) ^ mix(state[96:])) + state[96:]


def document(rom):
    sha = hashlib.sha256(rom).hexdigest()
    return {"format": "segarecomp-recompilation-map", "schema": 1, "platform": "32x", "identity": {"cartridge": sha},
            "provenance": {"tool": "test", "tool_version": "1", "human_reviewed": True, "evidence": "static-proven"},
            "sources": [{"id": "rom", "kind": "cartridge", "size": hex(len(rom)), "sha256": sha}],
            "main": [{"address": "0x0", "offset": "0x0", "length": hex(len(rom)), "roots": ["0x400"]},
                     {"address": "0x880000", "offset": "0x0", "length": hex(len(rom)), "roots": ["0x8802ae", "0x880500"]},
                     {"address": "0xff0000", "offset": "0x480", "length": "0x10", "roots": ["0xff0000"]}],
            "jumps": [], "sub": [{"offset": hex(SUB), "length": "0x94", "ranges": ["0x0", "0x3c", "0x80", "0x14"], "patched": ["0x8a"]}],
            "sound": [{"parts": [{"address": "0x0", "length": "0x7", "offset": hex(SOUND)}]}]}


def main():
    tool, cc = sys.argv[1], sys.argv[2]
    with tempfile.TemporaryDirectory() as name:
        tmp = pathlib.Path(name)
        rom = fix(cartridge())
        (tmp / "game.32x").write_bytes(rom)

        def info(doc):
            (tmp / "map.json").write_text(json.dumps(doc) if isinstance(doc, dict) else doc)
            run = subprocess.run([tool, "32x", "map-info", "--map", tmp / "map.json"], capture_output=True, text=True, timeout=20)
            return run.returncode, json.loads(run.stdout)

        good = document(rom)
        assert info(good) == (0, {"ok": True, "platform": "32x", "cartridge": good["identity"]["cartridge"]})
        # A map is refused whole for anything it should not say.
        spoil = [
            lambda d: d.update(platform="genesis"), lambda d: d.update(extra=1), lambda d: d.pop("jumps"), lambda d: d.update(jumps=["0x880500"]),
            lambda d: d.update(sub=[]), lambda d: d["sources"][0].update(sha256="0" * 64), lambda d: d["sources"][0].update(size="0x10001"),
            lambda d: d["main"][0].update(roots=["0x401"]), lambda d: d["main"][0].update(roots=["0x402", "0x400"]), lambda d: d["main"][1].update(offset="0x2"),
            lambda d: d["main"][1].update(length="0x10002"), lambda d: d["main"][2].update(address="0xfffff8"), lambda d: d["sub"][0].update(length="0x10000"),
            lambda d: d["sub"][0].update(ranges=["0x0"]), lambda d: d["sub"][0].update(ranges=["0x80", "0x14", "0x0", "0x3c"]),
            lambda d: d["sub"][0].update(ranges=["0x0", "0x96"]), lambda d: d["sub"][0].update(patched=["0x40"]), lambda d: d["sub"][0].update(patched=["0x8b"]),
            lambda d: d["sound"][0]["parts"][0].update(value="0x1"), lambda d: d["sound"][0]["parts"][0].update(address="0x1ffa"),
            lambda d: d["sound"][0]["parts"][0].update(offset="0xfffa"), lambda d: d["sound"][0]["parts"][0].update(length="0x07"),
        ]
        for i, change in enumerate(spoil):
            bad = json.loads(json.dumps(good))
            change(bad)
            status, said = info(bad)
            assert status == 8 and not said["ok"] and said["error"], i
        assert info("[" * 100)[0] == 8

        def build(doc, out, cartridge="game.32x"):
            (tmp / "map.json").write_text(json.dumps(doc))
            run = subprocess.run([tool, "32x", "build", "--rom", tmp / cartridge, "--map", tmp / "map.json", "--output", tmp / out, "--runtime-dir", ROOT,
                                  "--cache-dir", tmp / "cache", "--cc", cc, "--optimize", "1"], capture_output=True, text=True, timeout=600)
            return run.returncode, json.loads((tmp / out / "status.json").read_text()), run.stdout + (tmp / out / "build.log").read_text()

        def play(out, *more, cartridge="game.32x"):
            program = next(p for p in (tmp / out).iterdir() if p.stem == "program")
            run = subprocess.run([program, tmp / cartridge, *more], capture_output=True, text=True, timeout=120)
            return run.returncode, json.loads(run.stdout) if run.stdout else run.stderr

        status, said, log = build(good, "whole")
        assert status == 0 and said["status"] == "ok" and said["sound_images"] == 1, log
        picture, wave = tmp / "last.ppm", tmp / "sound.wav"
        full = ["--instruction-budget", "2000000", "--frames", "12", "--picture", picture, "--sound", wave]
        status, first = play("whole", *full)
        assert status == 0 and first["end"] == "frames" and first["frames"] == 12 and first["unknown_sound_images"] == 0, first
        pixels = picture.read_bytes()
        assert pixels.startswith(b"P6\n320 224\n255\n")
        pixels = pixels[len(b"P6\n320 224\n255\n"):]
        # Green only when the 68000, both SH-2 and the sound processor have all done their part.
        assert pixels == b"\x00\xff\x00" * (320 * 224), pixels[:3].hex()
        assert wave.stat().st_size == 44 + 4 * (wave.stat().st_size // 4 - 11) and wave.read_bytes()[:4] == b"RIFF"
        status0 = status
        assert play("whole", *full) == (status, first), "a run is not reproducible"
        status, short = play("whole", "--instruction-budget", "1000")
        assert status == 0 and short["end"] == "budget" and 1000 <= short["instructions"] < 1100, short
        assert play("whole", "--frames", "2")[0] == 2, "a run without a budget was accepted"
        (tmp / "other.32x").write_bytes(rom[:-1] + b"\x01")
        assert play("whole", "--instruction-budget", "1000", cartridge="other.32x")[0] == 2

        # A state: going on from it ends as if nothing had happened, in the picture, the processors and the sound.
        state, again, rest = tmp / "a.state", tmp / "b.state", tmp / "rest.wav"
        assert play("whole", *full, "--save-state", f"3:{state}") == (status0, first), "saving a state changed the run"
        play("whole", *full[:4], "--save-state", f"3:{again}")
        assert state.read_bytes() == again.read_bytes(), "a state is not reproducible"
        assert play("whole", *full[:6], "--sound", rest, "--load-state", state) == (status0, first)
        tail = rest.read_bytes()[44:]
        assert len(tail) > 8 * 735 * 4 and wave.read_bytes().endswith(tail), "the sound does not go on"
        assert play("whole", *full[:4], "--load-state", state, "--save-state", f"7:{again}") == (status0, first)

        # A damaged one, or one of another program, is refused; one with a right checksum and wrong contents does no harm.
        good_state = state.read_bytes()
        bad = tmp / "bad.state"

        def refused(data, why):
            bad.write_bytes(data)
            code, said = play("whole", *full[:4], "--load-state", bad)
            assert code == 2 and why in said, (code, said)

        refused(b"", "not a 32X save state")
        refused(good_state[:-1], "damaged")
        refused(good_state[:200] + bytes([good_state[200] ^ 1]) + good_state[201:], "damaged")
        refused(good_state[:8] + b"\x09" + good_state[9:], "another version")
        refused(sealed(good_state[:40] + b"\x00\x01" + good_state[42:]), "another build")
        refused(sealed(good_state[:12] + b"\xff\xff\xff\xff" + good_state[16:]), "damaged")
        refused(sealed(good_state + b"\x00"), "damaged")
        for i in range(24):
            at = 96 + (len(good_state) - 96) * i // 24
            bad.write_bytes(sealed(good_state[:at] + bytes([good_state[at] ^ (1 << i % 8)]) + good_state[at + 1:]))
            assert play("whole", *full[:4], "--load-state", bad)[0] in (0, 2, 3), at

        # ADR 0426: a six-button pad, from the environment, by the game's header or for one port; without it the three-button pad of before.
        pad_rom = pad_cartridge(rom)
        (tmp / "pads.32x").write_bytes(pad_rom)
        status, said, log = build(document(pad_rom), "pads", "pads.32x")
        assert status == 0, log
        (tmp / "held").write_text("0 500\n")   # X and Z
        for pads, colour in ((None, 0), ("3", 0), ("3,6", 0), ("6", 0xe0a), ("auto", 0xe0a), ("6,3", 0xe0a)):
            program = next(p for p in (tmp / "pads").iterdir() if p.stem == "program")
            environment = {k: v for k, v in os.environ.items() if k != "SEGARECOMP_GENESIS_PADS"} | ({"SEGARECOMP_GENESIS_PADS": pads} if pads else {})
            subprocess.run([program, tmp / "pads.32x", *full[:6], "--pads", tmp / "held"], check=True, capture_output=True, timeout=120, env=environment)
            r, g, b = picture.read_bytes()[-3:]
            assert ((r > 0) == (colour & 0xe > 0), g, (b > 0) == (colour >> 8 > 0)) == (True, 0, True), (pads, r, g, b)

        # Code the map leaves out is a stop with its name, on each side.
        less = json.loads(json.dumps(good))
        less["main"].pop(1)
        status, said, log = build(less, "main")
        assert status == 0, log
        assert play("main", *full[:4], "--load-state", state)[0] == 2, "a state of another program was taken"
        status, end = play("main", *full[:4])
        assert status == 3 and end["end"] == "main_missing" and end["pc"] == "0x880500", end
        less = json.loads(json.dumps(good))
        less["sub"][0].pop("patched")
        status, said, log = build(less, "sub")
        assert status == 0, log
        status, end = play("sub", *full[:4])
        assert status == 3 and end["end"] == "sub_missing" and end["pc"] == "0x600008a" and end["processor"] == 1, end

        # Nothing is built for another cartridge, or from a root that is no instruction.
        assert build(good, "other", "other.32x")[1]["stage"] == "analyze"
        odd = json.loads(json.dumps(good))
        odd["main"][0]["roots"] = ["0xfffe"]
        status, said, log = build(odd, "odd")
        assert (status, said["stage"]) == (3, "generate"), log
    print("32x build test passed")


if __name__ == "__main__":
    main()
