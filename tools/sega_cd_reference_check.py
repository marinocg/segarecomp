#!/usr/bin/env python3
"""Reference conformance of the native Sega CD firmware's main boot-ROM library (SEG-154-T008, docs/testing/sega-cd-native-firmware-reference.md).

    sega_cd_reference_check.py --local <ignored directory> --tool <segarecomp> [--report <json>] [--results <json>] [--jobs N] [case ...]

Every case is one project-written probe disc (sega_cd_reference_probe.py). It runs under the operator's original BIOS on an independent emulator and under the native firmware in our generated
program, from the same patterned memories. `--local` holds what is never committed: `reference` (tools/sega_cd_reference_harness.c built against the emulator), `sys/` (the BIOS), `security-us.bin`.

The rules, fixed before the comparison:
  * equal: the changes of VRAM, CRAM, VSRAM, the probe window, work RAM $FFF700-$FFFBFF and $FFFD00-$FFFFFF, VDP registers 0-18, the main side's communication registers, and the registers a case
    names as outputs. A case is `equal` only with all of them.
  * not compared, and counted: other registers (the original destroys some, the native firmware keeps them), the condition codes unless a case names them.
  * `accepted`: a difference a case names beforehand with its reason. It is reported, never hidden.
  * `not_comparable`: the case needs the disc's sub program and the original never started it. Nothing was compared.
The report has names, verdicts and counts only: no byte of the BIOS, no trace.
"""
import argparse
import concurrent.futures
import hashlib
import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import sega_cd_fixture_disc as F  # noqa: E402
import sega_cd_native_mainlib_fixture as ML  # noqa: E402
import sega_cd_reference_probe as P  # noqa: E402
from sega_cd_reference_probe import NAMES, VDP_CTRL, vdp_cmd  # noqa: E402

GA = 0xA12000
CASES = {}


def vw(address):
    return vdp_cmd("vram_w", address)


def case(name, out=(), sub="boot", accepted=None, z=False, pads=(), xc=False):
    def add(f):
        CASES[name] = {"build": f, "out": out, "sub": sub, "accepted": accepted or {}, "z": z, "pads": pads, "xc": xc}
        return f
    return add


def simple(name, entry, out=(), tables=(), pokes=(), repeat=1, **regs):
    options = {k: regs.pop(k) for k in ("sub", "accepted", "z", "xc") if k in regs}

    def build(p):
        for size, value, address in pokes:
            p.poke(size, value, address)
        for label, words in tables:
            p.table(label, words)
        for _ in range(repeat):
            p.call(entry, **regs)
    case(name, out, **options)(build)


# ---- clears, fills, copies
simple("clear_vram", 0x2A0)
simple("clear_tables", 0x2A4)
simple("clear_vsram", 0x2A8)
for n in (0, 4, 599):
    simple(f"vdp_fill_{n + 1}", 0x2B4, D0=vw(0x4000), D1=n, D2=0x1234)
    simple(f"vdp_fill_clear_{n + 1}", 0x2B8, D0=vw(0x4000), D1=n)
for n in (1, 5, 0x400, 0x1001):
    simple(f"dma_fill_{n:x}", 0x2C0, D0=vw(0x4000), D1=n, D2=0x1234)
    simple(f"dma_fill_clear_{n:x}", 0x2BC, D0=vw(0x4000), D1=n)
simple("dma_copy_5", 0x374, D0=vw(0x4000), D1=0x100, D2=5)
simple("dma_copy_overlap", 0x374, D0=vw(0x102), D1=0x100, D2=6)
simple("dma_copy_800", 0x374, D0=vw(0x4000), D1=0x1000, D2=0x800)
for n in (0, 3, 300):
    simple(f"clear_ram_{n + 1}", 0x2F8, A0=0xFF9000, D7=n)
simple("clear_ram_count_is_a_word", 0x2F8, A0=0xFF9000, D7=0x10003)

# ---- the time addition: two BCD bytes minutes:seconds at (A1) take those below A2, and the X flag
for i, (augend, addend, x) in enumerate(((0x0000, 0x0000, 0), (0x0059, 0x0001, 0), (0x0059, 0x0059, 1), (0x5959, 0x0101, 1), (0x9900, 0x0100, 0), (0x1074, 0x2001, 0), (0x9974, 0x9974, 0))):
    def add_time(p, augend=augend, addend=addend, x=x):
        p.poke("w", augend, 0xFF9000)
        p.poke("w", addend, 0xFF9010)
        p.m.w(0x44FC, x << 4)                                      # MOVE #x,CCR
        p.call(0x39C, A1=0xFF9000, A2=0xFF9012)
    case(f"add_time_{i}", ("A1", "A2"), xc=True)(add_time)

# ---- the caller's auto-increment
INC4 = (("w", 0x8F04, 0xFFFDD2),)


WRAM = tuple(("w", 0x3200 + i, 0x200100 + 2 * i) for i in range(8))


def inc4(name, entry, tables=(), pokes=(), **regs):
    @case(name)
    def build(p):
        p.m.move("w", F.imm(0x8F04), F.absl(VDP_CTRL))
        for q in INC4 + pokes:
            p.poke(*q)
        for label, words in tables:
            p.table(label, words)
        p.call(entry, **regs)


WORDS = [0x100 + i for i in range(40)]
inc4("inc4_load_map", 0x2C4, (("m", WORDS),), D0=vw(0xC104), D1=2, D2=1, A1="m")
inc4("inc4_vdp_fill", 0x2B4, D0=vw(0x4000), D1=3, D2=0x1234)
inc4("inc4_dma_fill", 0x2C0, D0=vw(0x4000), D1=8, D2=0x12)
inc4("inc4_dma_xfer", 0x2D0, (("m", WORDS),), D0=vw(0x4000), D1="m", D2=4)

inc4("inc4_copy_pal", 0x2E8, D0=0)
inc4("inc4_dma_xfer_word_ram", 0x2D4, pokes=WRAM, D0=vw(0x4000), D1=0x200100, D2=3)
inc4("inc4_dma_queue", 0x394, (("q", [4, vw(0x4100) >> 16, vw(0x4100) & 0xFFFF, 0x0020, 0x0100, 0]),), pokes=WRAM, A1="q")
inc4("inc4_clear_vsram", 0x2A8)
inc4("inc4_clear_tables", 0x2A4)


@case("inc4_copy_sprite_list")
def _(p):
    p.m.move("w", F.imm(0x8F04), F.absl(VDP_CTRL))
    p.poke("w", 0x8F04, 0xFFFDD2)
    p.poke("b", 1, 0xFFFE26)
    for i in range(0x140):
        p.poke("w", 0x246 + i, 0xFFF900 + 2 * i)
    p.call(0x30C)


inc4("inc4_clear_vram", 0x2A0)
inc4("inc4_load_font", 0x324, D0=vw(0x8000), D1=0x22233233)
CASES["inc4_load_font"]["accepted"] = {"vram": "the glyphs are drawn for this project"}
inc4("inc4_load_1bpp", 0x320, (("b", [0x8142, 0x3C18, 0xFF00, 0x5AA5]),), D0=vw(0x4000), D1=0x00011011, D2=1, A1="b")
inc4("inc4_print", 0x31C, (("s", [0x4142, 0x43FF]),), D0=vw(0xC104), A1="s")

# ---- registers
simple("default_vdp", 0x2AC)
simple("load_vdp", 0x2B0, ("A1",), (("v", [0x8F04, 0x8B03, 0x0000, 0x1111]),), A1="v")
simple("display_on", 0x2D8)
simple("display_off", 0x2DC)
simple("blank_display", 0x384, pokes=(("w", 0x246, 0xFFFB80),))
for e, n in ((0x294, "set_hblank"), (0x314, "set_hblank_work_ram"), (0x368, "set_vblank")):
    simple(n, e, A1=0xFF9000)


@case("disable_hblank")
def _(p):
    p.call(0x294, A1=0xFF9000)
    p.call(0x318)


# ---- tile maps
for w, h in ((3, 2), (0, 0), (39, 1)):
    simple(f"load_map_{w}_{h}", 0x2C4, ("A1", "D0"), (("m", [0x100 + i for i in range(80)]),), D0=vw(0xC104), D1=w, D2=h, A1="m")
simple("load_map_template", 0x2C8, ("A1", "D0"), (("m", [0x0102, 0x0304, 0x0506, 0x0708]),), D0=vw(0xC104), D1=2, D2=1, D3=0xA500, A1="m")
simple("plane_fill", 0x2CC, ("D0",), D0=vw(0xC104), D1=2, D2=1, D3=0x777)
simple("load_map_horiz", 0x36C, ("D0",), D0=vw(0xC104), D1=2, D2=1, D3=0x777)
simple("load_stamp_map", 0x334, ("D0",), D0=vw(0xC104), D1=2, D2=1, D3=0x777)
simple("load_map_partial", 0x370, ("A1", "D0"), D0=vw(0xC104), D1=2, D2=1, D3=0x10, A1=0xFF9000)
for w in (0x40, 0x100):
    simple(f"plane_fill_row_{w:x}", 0x2CC, ("D0",), pokes=(("w", w, 0xFFFE2E),), D0=vw(0xC104), D1=1, D2=2, D3=0x777)

# ---- transfers
simple("dma_xfer", 0x2D0, tables=(("m", WORDS),), D0=vw(0x4000), D1="m", D2=4)
for n in (1, 3, 8):
    simple(f"dma_xfer_word_ram_{n}", 0x2D4, pokes=WRAM, D0=vw(0x4000), D1=0x200100, D2=n)


def queue(*entries):
    words = []
    for n, address, source in entries:
        words += [n, vw(address) >> 16, vw(address) & 0xFFFF, source >> 16, source & 0xFFFF]
    return words + [0]


simple("dma_queue", 0x394, ("A1",), (("q", queue((6, 0x4000, 0xFF9000), (4, 0x4100, 0x200100))),), WRAM, A1="q")

# ---- palettes
PAL = [0x0803, 0x0E0, 0x00E, 0xE00, 0x222]
simple("load_pal", 0x2E0, ("A1",), (("m", PAL),), A1="m")
simple("load_pal_update", 0x2E4, ("A1",), (("m", PAL),), A1="m")
CACHE = tuple(("w", (i * 0x1B7) & 0xEEE, 0xFFFB80 + 2 * i) for i in range(64))
simple("copy_pal", 0x2E8, pokes=CACHE + (("b", 1, 0xFFFE29),))
simple("copy_pal_flag_clear", 0x2E8, pokes=CACHE + (("b", 0, 0xFFFE29),))
FADE = tuple(("w", v, 0xFFFBC0 + 2 * i) for i, v in enumerate((0xEEE, 0x204, 0, 0x060, 0x8A2)))
for n in (1, 2, 3, 8):
    simple(f"fade_out_{n}", 0x388, pokes=FADE, repeat=n, z=True, D0=0x40, D1=4)


def fade_in(n):
    @case(f"fade_in_{n}", ("A1",))
    def build(p):
        p.table("g", [0x4004, 0xEEE, 0x204, 0, 0x060, 0x8A2])
        for i in range(5):
            p.poke("w", 0xAAA, 0xFFFBC0 + 2 * i)
        p.call(0x390, A1="g")
        for i in range(n):
            p.call(0x38C, A1=0)


for n in (0, 1, 2, 5, 8, 9):
    fade_in(n)

# ---- sprites
SPRITES = tuple(("w", 0x246 + i, 0xFFF900 + 2 * i) for i in range(320))
simple("copy_sprite_list", 0x30C, pokes=SPRITES + (("b", 1, 0xFFFE26),))
simple("copy_sprite_list_flag_clear", 0x30C, pokes=SPRITES + (("b", 0, 0xFFFE26),))
TWO = [(-16, 0x05, 0x0123, -8, 3), (4, 0x0F, 0x2801, 16, -40)]


def layout(p, name, maps, result=5):
    words = [(len(maps) - 1) << 8 | result]
    for ry, size, attribute, rx, mirrored in maps:
        words += [(ry & 255) << 8 | size, attribute, (rx & 255) << 8 | (mirrored & 255)]
    p.table(name, words)


def entity(p, at, flags=0, head=0x8004, x=0x00A00000, y=0x00900000, mx=0x00018000, my=0xFFFF0000):
    p.poke("w", head, at)
    p.poke("w", flags << 8, at + 2)
    p.poke("l", "layout", at + 4)
    for i, v in enumerate((x, y, mx, my)):
        p.poke("l", v, at + 8 + 4 * i)
    p.poke("w", 0x4077, at + 24)


def sprite_object(name, maps, entities):
    @case(name, ("A2", "D6"))
    def build(p):
        layout(p, "layout", maps)
        for e in entities:
            entity(p, 0xFF9000, **e)
            p.call(0x300, A0=0xFF9000, A2=0xFF9800, D6=5)


for label, e in (("plain", {}), ("mirrored", {"flags": 0x80}), ("hidden", {"flags": 2}), ("other_flags", {"flags": 0x7D}), ("fraction", {"x": 0xA0FFFF, "y": 0x90FFFF}), ("outside", {"x": 0, "y": 0})):
    sprite_object("sprobj_" + label, TWO, [e])
ONE = [(0, 5, 0x123, 0, 0)]
EDGES = [0, 1, 0x40, 0x41, 0x42, 0x80, 0x17F, 0x180, 0x181, 0x1BE, 0x1BF, 0x1C0, 0x1FF, 0x200, 0x8000, 0xFF80]
for axis in "xy":
    for k in (0, 4, 8, 12):
        sprite_object(f"sprobj_clip_{axis}{k // 4}", ONE, [{axis: v << 16} for v in EDGES[k:k + 4]])


def entities(name, items, stride, count=None, clear=False):
    @case(name, ("A0", "A2"))
    def build(p):
        m = p.m
        m.bra("over")
        m.label("routine0")
        m.w(0x23C8)                                                # MOVE.L A0,(xxx).L: the entity the routine gets
        m.lw(0xFF9C00)
        m.w(0x23E8, 8)                                             # MOVE.L 8(A0),(xxx).L: its position at that moment
        m.lw(0xFF9C04)
        if clear:
            m.w(0x4250)                                            # CLR.W (A0): the routine removes its entity
        m.rts()
        m.label("routine1")
        m.quick("add", "w", 1, F.absl(0xFF9C08))
        m.rts()
        m.label("table")
        m.lw("routine0")
        m.lw("routine1")
        m.label("over")
        p.poke("l", "table", 0xFFFE34)
        layout(p, "layout", TWO)
        for i, e in enumerate(items):
            entity(p, 0xFF9000 + stride * i, **e)
        p.call(0x2F4, A0=0xFF9000, A1=0xFF9800, D0=(count or len(items)) - 1, D1=stride)


FIVE = [{"head": 0x8000}, {"x": 0xB00000}, {"head": 0x0004}, {"flags": 2}, {"flags": 0x80}]
entities("entities_five", FIVE, 0x20)
entities("entities_none", [{"head": 0}, {"head": 0}], 0x20)
entities("entities_routine_clears", [{"head": 0x8000}, {}], 0x20, clear=True)
entities("entities_fifty", [{"mx": 0, "my": 0}], 0, count=50)

# ---- decompression, text
TILES = b"".join(bytes([(t * 17 + y) & 0xFF, 0x11 * (t % 16), 0 if y & 1 else 0xFF, (y * 3) & 0xFF]) for t in range(20) for y in range(8))
for k, xor in enumerate((False, True)):
    words = ML.data_words(ML.nemesis_encode(TILES, xor))

    def nemesis(p, words=words):
        p.table("n", words)
        p.m.move("l", F.imm(vw(0x1000)), F.absl(VDP_CTRL))
        p.call(0x2EC, A1="n")
    case(f"nemesis_{'xor' if xor else 'plain'}")(nemesis)
    simple(f"nemesis_ram_{'xor' if xor else 'plain'}", 0x2F0, (), (("n", words),), A1="n", A2=0xFF9000)
STREAM = [0x8000 | 0x1CA5, 0xA5A5, 0x5A5A, 0xC3C3, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF]
for w in (1, 7, 11, 12, 13, 14, 15):
    simple(f"enigma_width_{w}", 0x330, ("A1", "A2"), (("e", [w << 8 | 3, 0x0123, 0x2000] + STREAM),), D0=0, A2=0xFF9000, A1="e")
for mask in (0, 1, 2, 3, 4, 0x1C, 0xE0):
    simple(f"enigma_mask_{mask:x}", 0x330, ("A1", "A2"), (("e", [0x0700 | mask, 0x0123, 0x2000, 0xFCAF, 0x5A5A, 0xC3C3, 0x9DB6, 0xFFFF, 0xFFFF, 0xFFFF]),), D0=0xFFFFFFF0, A2=0xFF9000, A1="e")


@case("enigma_packets", ("A1", "A2"))
def _(p):
    blob, _ = ML.enigma_encode([("inc", 5), ("common", 16), ("inc", 2), ("common", 1)] * 12, 7, 0, 0x0123, 0x2000)
    p.table("e", ML.data_words(blob))
    p.call(0x330, D0=0x10, A1="e", A2=0xFF9000)


TEXT = [0x4142, 0x4300, 0x4420, 0x007A, 0xFF00]
simple("print", 0x31C, (), (("s", TEXT),), D0=vw(0xC104), A1="s")
simple("print_font_base", 0x31C, (), (("s", TEXT),), (("w", 0x8100, 0xFFFE2C),), D0=vw(0xC104), A1="s")
BITS = [0x8142, 0x3C18, 0xFF00, 0x5AA5] * 3
simple("load_1bpp", 0x320, ("A1",), (("b", BITS),), D0=vw(0x4000), D1=0x00011011, D2=2, A1="b")
simple("load_font", 0x324, accepted={"vram": "the glyphs are drawn for this project; only their place and extent are the original's"}, D0=vw(0x8000), D1=0x22233233)
simple("load_font_defaults", 0x328, pokes=(("w", 0x7777, 0xFFFE2C),), accepted={"vram": "as load_font"})

# ---- numbers
for seed in (0, 1, 2, 0x1234, 0xFFFF):
    @case(f"prng_{seed:x}", ("D0",))
    def _(p, seed=seed):
        p.poke("w", seed, 0xFFFE2A)
        for _ in range(3):
            p.call(0x33C)

    @case(f"prng_mod_{seed:x}", ("D0", "D1"))
    def _(p, seed=seed):
        p.poke("w", seed, 0xFFFE2A)
        for n in (9, 0xFFFF, 1, 0x100, 0, 0x7FFF):
            p.call(0x338, D0=n)


@case("bcd", ("D1",))
def _(p):
    for v in (0, 0x42, 99, 100, 0x1FF):
        p.call(0x37C, D1=v)
    for v in (0, 1234, 9999):
        p.call(0x380, D1=v)


@case("bcd_large", ("D1",))
def _(p):
    for v in (10000, 0xFFFF, 0x12345678):
        p.call(0x380, D1=v)


# ---- pads
simple("read_joypad", 0x298, repeat=2)


def repeat(name, pad, sequence):
    @case(name)
    def build(p):
        m = p.m
        p.poke("w", 0, 0xFFFE24)
        p.poke("l", 0xFF9000, 0xFF9F00)
        for k, (held, hit, calls) in enumerate(sequence):
            m.move("w", F.imm(calls - 1), F.d(6))
            m.label(f"repeat{k}")
            p.poke("l", ((held << 8) | hit) << (0 if pad else 16), 0xFFFE20)
            m.move("l", F.imm(pad), F.d(0))
            m.move("l", F.absl(0xFF9F00), F.a(1))
            m.jsr(F.absl("nothing" if p.baseline else 0x32C))
            m.quick("add", "l", 1, F.absl(0xFF9F00))
            m.dbra(6, f"repeat{k}")


repeat("input_repeat_pad1", 0, [(0x01, 0x01, 1), (0x01, 0, 60), (0, 0, 3), (0x41, 0x41, 1), (0x41, 0, 30), (0x49, 0x08, 1), (0x49, 0, 30)])
repeat("input_repeat_pad2", 1, [(0xC2, 0x02, 1), (0xC2, 0, 60), (0, 0, 3), (0xC2, 0, 9)])

# ---- communication
COMMANDS = tuple(("w", 0x4100 + i, 0xFFFDE0 + 2 * i) for i in range(8))


@case("clear_comm")
def _(p):
    for q in COMMANDS:
        p.poke(*q)
    p.poke("w", 0xFFFF, 0xFFFDDE)
    p.poke("b", 0xFF, GA + 0x0E)
    for i in range(8):
        p.poke("w", 0x77, GA + 0x10 + 2 * i)
    p.call(0x340)


simple("trigger_ifl2", 0x360)
for e in (0x350, 0x354, 0x358, 0x35C):
    simple(f"set_comcmd_{e:x}", e, pokes=COMMANDS, D0=0x55, D1=0x66)
simple("comm_wait_bit6", 0x34C, sub="mainlib_more", pokes=(("b", 0xFF, GA + 0x0E), ("b", 0xFF, 0xFFFDDE)))


def answers(table):
    """The sub program: COMSTAT words, then its flag byte as a function of main's flag bits 1-0, for ever."""
    def emit(c):
        sub = 0xFF8000
        for i in range(8):
            c.move("w", F.imm(0x5500 + i), F.absl(sub + 0x20 + 2 * i))
        c.move("l", F.imm("answers"), F.a(0))
        c.move("l", F.imm(sub + 0x0F), F.a(1))
        c.move("l", F.imm(sub + 0x0E), F.a(2))
        c.label("answer")                                          # a short loop: the original samples the answer about 10 microseconds after its own flag
        c.w(0x1012)                                                # MOVE.B (A2),D0
        c.alu("and", "w", F.imm(3), 0)
        c.w(0x12B0, 0x0000)                                        # MOVE.B (0,A0,D0.W),(A1)
        c.bra("answer")
        c.label("answers")
        c.w(table[0] << 8 | table[1], table[2] << 8 | table[3])
    return emit


for t in ((0, 0, 0, 0), (0, 0, 0, 1), (0, 0, 0, 2), (0, 0, 0, 3), (0, 1, 0, 0), (0, 3, 0, 0), (0, 3, 0, 1), (0, 3, 0, 2), (0, 3, 0, 3)):
    simple("comm_sync_" + "".join(map(str, t)), 0x344, pokes=COMMANDS + (("b", 0, GA + 0x0E), ("b", 0, 0xFFFDDE)), repeat=2, sub=answers(t))


# ---- interrupts
def idle(p, rounds=40000):
    """The interrupt level is the effect under test: the baseline waits with interrupts masked."""
    m, label = p.m, f"idle{len(p.m.words)}"
    m.move_sr(0x2700 if p.baseline else 0x2000)
    m.move("l", F.imm(rounds), F.d(0))
    m.label(label)
    m.alu("sub", "l", F.imm(1), 0)
    m.bcc("ne", label)
    m.move_sr(0x2700)


def frame(name, flags, fast, update, handler=True):
    @case(name)
    def build(p):
        m = p.m
        m.bra("over")
        m.label("hook")
        m.quick("add", "w", 1, F.absl(0xFF9C00))
        m.move("b", F.absl(0xFFFE26), F.absl(0xFF9C02))
        m.rts()
        m.label("over")
        p.poke("l", "hook", 0xFFFDAA)
        for q in CACHE + SPRITES[:8]:
            p.poke(*q)
        for value, address in ((update, 0xFFFE29), (fast, 0xFFFE28), (flags, 0xFFFE26), (0x10, 0xFFFE27), (0, 0xFFFDDE), (0, GA + 0x0E)):
            p.poke("b", value, address)
        if handler:
            p.call(0x368, A1=0x290)
        idle(p)


for flags, fast, update in ((0, 0, 0), (0, 0, 1), (1, 0, 1), (2, 0, 0), (3, 0, 1), (3, 1, 1), (4, 0, 0)):
    frame(f"vblank_handler_{flags}{fast}{update}", flags, fast, update)
frame("default_vint", 3, 0, 1, handler=False)


@case("vblank_wait", accepted={"ram": "$FFFE2A: how often the generator runs while waiting depends on the firmware's own speed"})
def _(p):
    m = p.m
    m.bra("over")
    m.label("vint")
    m.quick("add", "w", 1, F.absl(0xFF9C00))
    m.move("b", F.absl(0xFFFE26), F.absl(0xFF9C02))
    m.clr("b", F.absl(0xFFFE26))
    m.rte()
    m.label("over")
    p.call(0x368, A1="vint")
    p.call(0x308)
    p.call(0x304, D0=5)
    p.call(0x304, D0=0)
    m.move_sr(0x2700)


def build_probe(name, baseline):
    spec = CASES[name]
    p = P.Probe(baseline=baseline)
    spec["build"](p)
    return p


def changes(result, base, registers):
    out = dict(result.effects())
    out["ram"] = {a + i for a, b, _ in P.ram_changes(result, base) for i in range(b - a)}
    out["vdp"] = result.vdp[:19]
    out["comm"] = registers
    return out


def run_case(name, local, tool, variant, reuse):
    spec, sides = CASES[name], {}
    for side in ("reference", "native"):
        pair = []
        for baseline in (False, True):
            p, tag = build_probe(name, baseline), name + ("-base" if baseline else "")
            sub = spec["sub"]
            if side == "native" and sub != "boot" and not P.sub_started(sides["reference"][0].out):
                row = {"case": name, "verdict": "not_comparable", "returns": sides["reference"][0].done, "registers_not_compared": [], "reason": P.NOT_STARTED}
                return row, ({}, {}, sides["reference"][0], sides["reference"][0])
            pair.append(P.reference(p, local, tag, variant, sub_case=sub, pads=spec["pads"]) if side == "reference" else P.native(p, local, tag, tool, variant, sub_case=sub, reuse=reuse))
        sides[side] = (pair[0], changes(pair[0], pair[1], pair[0].comm))
    (r, er), (n, en) = sides["reference"], sides["native"]
    touched = er["ram"] | en["ram"]                                # what either side's call changed, by its final value
    er["ram"], en["ram"] = ([(hex(a), side.work[a & 0xFFFF]) for a in sorted(touched)] for side in (r, n))
    different = [k for k in sorted(set(er) | set(en)) if (er.get(k) or []) != (en.get(k) or [])]
    if r.done != n.done:
        different.append("returns")
    kept = set()
    if r.done and n.done:
        for a, b, sa, sb in zip(r.regs, n.regs, r.sr, n.sr):
            for i, (x, y) in enumerate(zip(a, b)):
                if x != y:
                    (different.append(NAMES[i]) if NAMES[i] in spec["out"] else kept.add(NAMES[i]))
            if spec["z"] and (sa ^ sb) & 4:
                different.append("Z")
            if spec["xc"] and (sa ^ sb) & 0x11:
                different.append("X/C")
    different = sorted(set(different))
    unexpected = [d for d in different if d not in spec["accepted"]]
    verdict = "different" if unexpected else "accepted" if different else "equal"
    row = {"case": name, "verdict": verdict, "returns": r.done, "registers_not_compared": sorted(kept)}
    if different:
        row["differences"] = {d: spec["accepted"].get(d, "unexplained") for d in different}
    return row, (er, en, r, n)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--local", required=True, type=pathlib.Path)
    ap.add_argument("--tool", required=True, type=pathlib.Path)
    ap.add_argument("--report", type=pathlib.Path)
    ap.add_argument("--results", type=pathlib.Path, help="the committed results file to update (a run of every case)")
    ap.add_argument("--variant", default="us110", help="which original BIOS of <local>/variants.json")
    ap.add_argument("--reuse-native", action="store_true", help="compare with the native dumps of the last run (they depend on the variant's firmware profile only)")
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--details", action="store_true", help="print both sides of a difference (local diagnosis only: may show BIOS data)")
    ap.add_argument("case", nargs="*")
    args = ap.parse_args(argv)
    unknown = [c for c in args.case if c not in CASES]
    if unknown:
        ap.error(f"unknown case {unknown}")
    F.IP_PREFIX = (args.local / "security-us.bin").read_bytes()
    variant = P.Variant(args.local.resolve(), args.variant)
    names = args.case or list(CASES)
    rows = []
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        for row, (er, en, r, n) in pool.map(lambda c: run_case(c, args.local.resolve(), args.tool.resolve(), variant, args.reuse_native), names):
            rows.append(row)
            if row["verdict"] != "equal":
                print(json.dumps(row))
            if args.details and row["verdict"] == "different":
                for k in row["differences"]:
                    if k in er or k in en:
                        print("   ", k, "reference", str(er.get(k))[:400], "\n   ", k, "native   ", str(en.get(k))[:400])
                    elif k in NAMES:
                        print("   ", k, [f"{a[NAMES.index(k)]:x}/{b[NAMES.index(k)]:x}" for a, b in zip(r.regs, n.regs)])
                if not n.done:
                    print("    native stop", n.report.get("stop"), n.report.get("firmware", {}).get("fault"))
    count = {v: sum(r["verdict"] == v for r in rows) for v in ("equal", "accepted", "different", "not_comparable")}
    bios = variant.bios.read_bytes()
    report = {"schema": 1, "reference": {"bios_sha256": hashlib.sha256(bios).hexdigest(), "machine": "Genesis Plus GX"}, "cases": len(rows), "verdicts": count, "results": rows}
    if args.report:
        args.report.write_text(json.dumps(report, indent=1) + "\n")
    if args.results and not args.case:
        P.write_results(args.results, "library", rows, variant)
    print(json.dumps({"cases": len(rows), **count}))
    return 1 if count["different"] else 0


if __name__ == "__main__":
    sys.exit(main())
