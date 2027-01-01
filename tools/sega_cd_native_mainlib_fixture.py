#!/usr/bin/env python3
"""SEG-154 slice 3 (ADR 0366 section 2.11): the project-authored IP that exercises the native main boot-ROM library. Stdlib only; no BIOS byte.

Imported by tools/sega_cd_native_firmware_fixture.py (cases `mainlib`, `mainlib_invalid`); the disc, the SP and the command line live there.

Every library call is made with all of D0-D7/A0-A6 loaded with per-call sentinels (inputs overriding them), and stores D0-D7/A0-A7 with one
MOVEM.L right after it returns: the test checks that every register except the entry's documented outputs is unchanged and that SP is
balanced. The documented effect of each entry is read back through the VDP ports (VRAM / VSRAM / CRAM read commands), from work RAM, from the
gate array or from the registers, into one result word per check. Expected values are derived here from the public contracts, never from the
firmware's code.

`mainlib` ends, after DONE, with a call of $2EC (Nemesis decompression: documented but not in this slice) - the run ends with the typed class-1
fault naming it. `mainlib_invalid` calls PRNG_MOD with a modulus of 0 - the typed class-3 fault (detail 0).
"""
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_fixture_disc as F  # noqa: E402

GA_MAIN = 0xA12000
VDP_DATA, VDP_CTRL = 0xC00000, 0xC00004
MLRES = 0xFFC100           # result words (one per check)
SNAP = 0xFFD000            # one 64-byte register snapshot (D0-D7, A0-A7) per library call
DONE = 0xFFC0FE
WRAM_SRC = 0x210000        # main-owned 2M Word RAM: DMA_XFER_WORD_RAM source
CLEAR_RAM_AT = 0xFFE000
STACK = 0xFFFFFCFC         # SP at IP entry: one return address below the documented main stack top
LIB = {"set_hblank": 0x294, "read_joypad": 0x298, "detect": 0x29C, "clear_vram": 0x2A0, "clear_tables": 0x2A4, "clear_vsram": 0x2A8,
       "default_vdp": 0x2AC, "load_vdp": 0x2B0, "vdp_fill": 0x2B4, "vdp_fill_clear": 0x2B8, "dma_fill_clear": 0x2BC, "load_map": 0x2C4,
       "load_map_template": 0x2C8, "plane_fill": 0x2CC, "dma_xfer": 0x2D0, "dma_xfer_word_ram": 0x2D4, "disp_on": 0x2D8, "disp_off": 0x2DC,
       "load_pal": 0x2E0, "load_pal_update": 0x2E4, "copy_pal": 0x2E8, "gfx_decomp": 0x2EC, "clear_ram": 0x2F8, "vblank_wait": 0x304,
       "vblank_wait_default": 0x308, "copy_sprlist": 0x30C, "set_hblank_wram": 0x314, "disable_hblank": 0x318, "print": 0x31C,
       "load_1bpp": 0x320, "load_stamp_map": 0x334, "prng_mod": 0x338, "prng": 0x33C, "clear_comm": 0x340, "ifl2": 0x360, "set_vblank": 0x368,
       "gfx_decomp_ram": 0x2F0, "dma_fill": 0x2C0, "load_font": 0x324, "load_font_defaults": 0x328, "input_repeat": 0x32C, "map_decomp": 0x330, "comm_sync": 0x344,
       "comm_wait": 0x34C, "dma_copy": 0x374, "pal_fadeout": 0x388, "pal_fadein": 0x38C, "set_fadein": 0x390, "dma_queue": 0x394, "vblank_handler": 0x290, "set_comcmd2": 0x35C, "entities": 0x2F4, "init": 0x288, "load_map_horiz": 0x36C, "to_bcd_byte": 0x37C, "to_bcd": 0x380, "blank_display": 0x384}
CODES = {"vram_w": 1, "vram_r": 0, "cram_w": 3, "cram_r": 8, "vsram_w": 5, "vsram_r": 4}


def vdp_cmd(kind, address):
    code = CODES[kind]
    return ((code & 3) << 30) | ((address & 0x3FFF) << 16) | ((code >> 2) << 4) | (address >> 14)


def generator(v):
    """One step of $FFFE2A (ADR 0370)."""
    return (v * 0x3619 + 0x5D35) & 0xFFFF


def expand_1bpp(rows, cmap):
    out = []
    for b in rows:
        row = 0
        for k in range(4):
            row = (row << 8) | ((cmap >> (24 - 8 * ((b >> (6 - 2 * k)) & 3))) & 0xFF)
        out += [row >> 16, row & 0xFFFF]
    return out


class Builder:
    def __init__(self):
        self.m = F.Asm(F.ip_base())
        self.checks = []      # (result index, expected word, label)
        self.snaps = []       # {"name", "pre": [D0..D7, A0..A6], "out": {index: value}}
        self.data = []        # (label, words) appended after the code

    def res(self, k):
        return F.absl(MLRES + 2 * k)

    def expect(self, value, label, src_ea):
        k = len(self.checks)
        self.m.move("w", src_ea, self.res(k))
        self.checks.append((k, value if isinstance(value, tuple) else value & 0xFFFF, label))

    def vdp_write(self, kind, address, value):
        self.m.move("l", F.imm(vdp_cmd(kind, address)), F.absl(VDP_CTRL))
        self.m.move("w", F.imm(value), F.absl(VDP_DATA))

    def vdp_expect(self, kind, address, value, label):
        self.m.move("l", F.imm(vdp_cmd(kind, address)), F.absl(VDP_CTRL))
        self.expect(value, label, F.absl(VDP_DATA))

    def ram_expect(self, address, value, label, size="w"):
        """`value` may be (data/code label, offset): its address, resolved at assembly."""
        if size == "l":
            high, low = ((value[0], value[1], 16), (value[0], value[1], 0)) if isinstance(value, tuple) else (value >> 16, value)
            self.expect(high, label + " (high)", F.absl(address))
            self.expect(low, label + " (low)", F.absl(address + 2))
        elif size == "b":
            self.m.clr("w", F.d(0))
            self.m.move("b", F.absl(address), F.d(0))
            self.expect(value, label, F.d(0))
        else:
            self.expect(value, label, F.absl(address))

    def table(self, label, words):
        self.data.append((label, list(words)))

    def call(self, name, inputs=None, outputs=None, labels=None):
        """Sentinels in D0-D7/A0-A6 (inputs override; `labels` maps register index -> data label), JSR, MOVEM.L D0-D7/A0-A7 -> snapshot."""
        k = len(self.snaps)
        pre = [0xD0000000 | (k << 12) | (0xD0 + i) for i in range(8)] + [0xA0000000 | (k << 12) | (0xA0 + i) for i in range(7)]
        for index, value in (inputs or {}).items():
            pre[index] = value
        for i in range(15):
            if labels and i in labels:
                ea = F.imm(labels[i])
            else:
                ea = F.imm(pre[i])
            self.m.move("l", ea, F.d(i) if i < 8 else F.a(i - 8))
        self.m.jsr(F.absl(LIB[name]))
        self.m.w(0x48F9, 0xFFFF)                                  # MOVEM.L D0-D7/A0-A7,(abs).L
        self.m.lw(SNAP + 64 * k)
        self.snaps.append({"name": name, "pre": pre, "out": dict(outputs or {}), "labels": dict(labels or {})})


def mainlib_ip(case="mainlib"):
    """The IP image and its expectations ({"checks", "snaps", ...})."""
    b = Builder()
    m = b.m
    m.move_sr(0x2700)
    if case == "mainlib_endless":                                # a Nemesis header, then "nibble" bytes for ever: no end mark within any code table's size
        b.table("endless", [0x0001] + [0x8080] * 0x240)
        b.call("gfx_decomp", labels={9: "endless"})
    if case == "mainlib_invalid":
        b.table("bad", [0x0000, 0x0000, 0x0000, 0xFFFF])
        b.call("map_decomp", {10: 0xFF8000}, labels={9: "bad"})  # tile width 0: the typed invalid request
        m.move("b", F.imm(0xA5), F.absl(DONE))
        m.stop(0x2700)
        m.label("halt")
        m.bra("halt")
        return finish(b)
    D = lambda i: i
    A = lambda i: 8 + i
    # --- VDP register entries
    b.call("default_vdp")
    b.ram_expect(0xFFFE2E, 128, "LOAD_DEFAULT_VDP_REGS: plane width cache 128")
    for reg, word in ((12, 0x8C81), (2, 0x8230), (16, 0x9011), (5, 0x855C), (13, 0x8D2F), (15, 0x8F02), (1, 0x8124), (3, 0x8334)):
        b.ram_expect(0xFFFDB4 + 2 * reg, word, f"LOAD_DEFAULT_VDP_REGS: cache register {reg}")
    b.table("list1", [0x8C00, 0x8F04, 0x0000])
    b.call("load_vdp", labels={A(1): "list1"}, outputs={A(1): ("list1", 4)})
    b.ram_expect(0xFFFDB4 + 24, 0x8C00, "LOAD_VDP_REGS: cache register 12")
    b.ram_expect(0xFFFDB4 + 30, 0x8F04, "LOAD_VDP_REGS: cache register 15")
    long_list = [0x8700 | (i & 0x3F) for i in range(100)] + [0x8C81, 0x8F02, 0x0000]      # two steps (64 list words per step)
    b.table("list2", long_list)
    b.call("load_vdp", labels={A(1): "list2"}, outputs={A(1): ("list2", 2 * len(long_list) - 2)})
    b.ram_expect(0xFFFDB4 + 14, 0x8723, "LOAD_VDP_REGS (103-word list, continuation): last register 7 value cached")
    b.ram_expect(0xFFFDB4 + 30, 0x8F02, "LOAD_VDP_REGS (continuation): register 15 restored")
    b.call("disp_on")
    b.ram_expect(0xFFFDB6, 0x8164, "VDP_DISP_ENABLE: register 1 bit 6 set in the cache")
    b.call("disp_off")
    b.ram_expect(0xFFFDB6, 0x8124, "VDP_DISP_DISABLE: register 1 bit 6 cleared")
    # --- clears (interrupts masked; the IP's own VDP sequences need auto-increment 2)
    b.vdp_write("vram_w", 0x0000, 0x1234); b.vdp_write("vram_w", 0xFFFE, 0x4321); b.vdp_write("vsram_w", 0x0000, 0x0077)
    b.call("clear_vram")
    b.vdp_expect("vram_r", 0x0000, 0, "CLEAR_VRAM: VRAM $0000"); b.vdp_expect("vram_r", 0xFFFE, 0, "CLEAR_VRAM: VRAM $FFFE")
    b.vdp_expect("vsram_r", 0x0000, 0, "CLEAR_VRAM: VSRAM word 0")
    for address in (0xC000, 0xD000, 0xE000, 0xFFFE, 0xB800, 0xB802):
        b.vdp_write("vram_w", address, 0x5555)
    b.vdp_write("vram_w", 0xB804, 0x6666); b.vdp_write("vram_w", 0xA000, 0x6666); b.vdp_write("vram_w", 0x4000, 0x6666); b.vdp_write("vram_w", 0xB000, 0x6666)
    b.call("clear_tables")
    for address in (0xC000, 0xD000, 0xE000, 0xFFFE, 0xB800, 0xB802):
        b.vdp_expect("vram_r", address, 0, f"CLEAR_TABLES: VRAM ${address:04X} cleared")
    for address in (0xB804, 0x4000, 0xA000, 0xB000):
        b.vdp_expect("vram_r", address, 0x6666, f"CLEAR_TABLES: VRAM ${address:04X} (not a table) survives")
    b.vdp_write("vsram_w", 0x0002, 0x0099)
    b.call("clear_vsram")
    b.vdp_expect("vsram_r", 0x0002, 0, "CLEAR_VSRAM: VSRAM word 1")
    # --- data-port fills
    b.vdp_write("vram_w", 0x100A, 0x7777)
    b.call("vdp_fill", {D(0): vdp_cmd("vram_w", 0x1000), D(1): 0xFFFF0004, D(2): 0xFFFFABCD}, {D(1): 0xFFFFFFFF})
    b.vdp_expect("vram_r", 0x1000, 0xABCD, "VDP_FILL: first word"); b.vdp_expect("vram_r", 0x1008, 0xABCD, "VDP_FILL: fifth word")
    b.vdp_expect("vram_r", 0x100A, 0x7777, "VDP_FILL: D1.w = words - 1, the sixth survives")
    b.call("vdp_fill_clear", {D(0): vdp_cmd("vram_w", 0x1000), D(1): 1}, {D(1): 0xFFFF})
    b.vdp_expect("vram_r", 0x1002, 0, "VDP_FILL_CLEAR: second word"); b.vdp_expect("vram_r", 0x1004, 0xABCD, "VDP_FILL_CLEAR: 2 words, the third survives")
    b.call("dma_fill_clear", {D(0): vdp_cmd("vram_w", 0x1004), D(1): 3})
    b.vdp_expect("vram_r", 0x1006, 0, "DMA_FILL_CLEAR: second word"); b.vdp_expect("vram_r", 0x1008, 0xABCD, "DMA_FILL_CLEAR: a fill of 3 bytes after the first, the third word survives")
    b.call("vdp_fill", {D(0): vdp_cmd("vram_w", 0x3000), D(1): 599, D(2): 0x1111}, {D(1): 0xFFFF})
    b.vdp_expect("vram_r", 0x34AE, 0x1111, "VDP_FILL (600 words, continuation): last word"); b.vdp_expect("vram_r", 0x34B0, 0, "VDP_FILL (600 words): next word untouched")
    # --- nametable rectangles (plane width cache 128 bytes)
    row = lambda r, c, base=0xC000: base + 128 * r + 2 * c
    b.table("map", [0x0101, 0x0102, 0x0103, 0x0201, 0x0202, 0x0203])
    b.call("load_map", {D(0): vdp_cmd("vram_w", row(1, 2)), D(1): 2, D(2): 1}, {D(0): vdp_cmd("vram_w", row(3, 2)), D(2): 0xFFFF, A(1): ("map", 12)}, labels={A(1): "map"})
    for (r, c), v in {(1, 2): 0x0101, (1, 4): 0x0103, (2, 2): 0x0201, (2, 4): 0x0203, (1, 5): 0, (3, 2): 0}.items():
        b.vdp_expect("vram_r", row(r, c), v, f"LOAD_MAP: cell ({r},{c})")
    b.table("bytemap", [0x0102, 0x0304])
    b.call("load_map_template", {D(0): vdp_cmd("vram_w", row(4, 0)), D(1): 1, D(2): 1, D(3): 0xA5FF}, {D(0): vdp_cmd("vram_w", row(6, 0)), D(2): 0xFFFF, A(1): ("bytemap", 4)}, labels={A(1): "bytemap"})
    for (r, c), v in {(4, 0): 0xA501, (4, 1): 0xA502, (5, 0): 0xA503, (5, 1): 0xA504, (4, 2): 0}.items():
        b.vdp_expect("vram_r", row(r, c), v, f"LOAD_MAP_TEMPLATE: cell ({r},{c})")
    b.call("plane_fill", {D(0): vdp_cmd("vram_w", row(6, 0)), D(1): 1, D(2): 1, D(3): 0x0777}, {D(0): vdp_cmd("vram_w", row(8, 0)), D(2): 0xFFFF})
    for (r, c), v in {(6, 0): 0x0777, (7, 1): 0x0777, (6, 2): 0, (8, 0): 0}.items():
        b.vdp_expect("vram_r", row(r, c), v, f"PLANE_FILL: cell ({r},{c})")
    b.call("load_map_horiz", {D(0): vdp_cmd("vram_w", row(8, 0)), D(1): 2, D(2): 1, D(3): 0x0010}, {D(0): vdp_cmd("vram_w", row(10, 0)), D(2): 0xFFFF})
    for (r, c), v in {(8, 0): 0x10, (8, 2): 0x12, (9, 0): 0x13, (9, 2): 0x15, (8, 3): 0}.items():
        b.vdp_expect("vram_r", row(r, c), v, f"LOAD_MAP_HORIZ: cell ({r},{c})")
    b.call("load_stamp_map", {D(0): vdp_cmd("vram_w", row(10, 0)), D(1): 1, D(2): 2, D(3): 0x0020}, {D(0): vdp_cmd("vram_w", row(13, 0)), D(2): 0xFFFF})
    for (r, c), v in {(10, 0): 0x20, (10, 1): 0x23, (11, 0): 0x21, (12, 1): 0x25, (10, 2): 0, (13, 0): 0}.items():
        b.vdp_expect("vram_r", row(r, c), v, f"LOAD_STAMP_MAP (width-1, height-1, column-major): cell ({r},{c})")
    b.call("plane_fill", {D(0): vdp_cmd("vram_w", row(32, 0)), D(1): 39, D(2): 9, D(3): 0x0333}, {D(0): vdp_cmd("vram_w", row(42, 0)), D(2): 0xFFFF})
    b.vdp_expect("vram_r", row(41, 39), 0x0333, "PLANE_FILL (400 cells, continuation): last cell")
    b.vdp_expect("vram_r", row(41, 40), 0, "PLANE_FILL (400 cells): the cell right of the rectangle untouched")
    # --- DMA
    b.table("dmasrc", [0x1000 + i for i in range(8)])
    b.vdp_write("vram_w", 0x5010, 0x7777)
    b.call("dma_xfer", {D(0): vdp_cmd("vram_w", 0x5000), D(2): 8}, labels={D(1): "dmasrc"})
    for i in (0, 1, 7):
        b.vdp_expect("vram_r", 0x5000 + 2 * i, 0x1000 + i, f"DMA_XFER (work RAM source): word {i}")
    b.vdp_expect("vram_r", 0x5010, 0x7777, "DMA_XFER: 8 words, the ninth survives")
    for i in range(8):
        m.move("w", F.imm(0x2000 + i), F.absl(WRAM_SRC + 2 * i))
    b.vdp_write("vram_w", 0x5110, 0x7777)
    b.call("dma_xfer_word_ram", {D(0): vdp_cmd("vram_w", 0x5100), D(1): WRAM_SRC, D(2): 8})
    for i in (0, 1, 7):
        b.vdp_expect("vram_r", 0x5100 + 2 * i, 0x2000 + i, f"DMA_XFER_WORD_RAM (one-word Word RAM delay compensated): word {i}")
    b.vdp_expect("vram_r", 0x5110, 0x7777, "DMA_XFER_WORD_RAM: 8 words, the ninth survives")
    # --- palette
    m.clr("b", F.absl(0xFFFE29))
    m.move("w", F.imm(0x0222), F.absl(0xFFFBA6))
    b.table("pal1", [0x2002, 0x0E00, 0x00E0, 0x000E])            # CRAM byte offset $20, colours - 1 = 2
    b.call("load_pal", labels={A(1): "pal1"}, outputs={A(1): ("pal1", 8)})
    b.ram_expect(0xFFFBA0, 0x0E00, "LOAD_PAL: colour 16 in the cache"); b.ram_expect(0xFFFBA4, 0x000E, "LOAD_PAL: colour 18 (count byte = colours - 1)")
    b.ram_expect(0xFFFBA6, 0x0222, "LOAD_PAL: colour 19 untouched"); b.ram_expect(0xFFFE29, 0, "LOAD_PAL: no CRAM update requested", "b")
    b.table("pal2", [0x0000, 0x0EEE])
    b.call("load_pal_update", labels={A(1): "pal2"}, outputs={A(1): ("pal2", 4)})
    b.ram_expect(0xFFFB80, 0x0EEE, "LOAD_PAL_UPDATE: colour 0 in the cache"); b.ram_expect(0xFFFE29, 1, "LOAD_PAL_UPDATE: CRAM update requested", "b")
    b.call("copy_pal")
    b.vdp_expect("cram_r", 0x00, 0x0EEE, "COPY_PAL: CRAM colour 0"); b.vdp_expect("cram_r", 0x20, 0x0E00, "COPY_PAL: CRAM colour 16")
    b.vdp_expect("cram_r", 0x24, 0x000E, "COPY_PAL: CRAM colour 18"); b.ram_expect(0xFFFE29, 0, "COPY_PAL: update flag cleared", "b")
    b.call("disp_on")
    b.call("blank_display")
    b.vdp_expect("cram_r", 0x00, 0, "BLANK_DISPLAY: CRAM colour 0 black"); b.ram_expect(0xFFFB80, 0x0EEE, "BLANK_DISPLAY: cached colour 0 kept")
    b.ram_expect(0xFFFDB6, 0x8124, "BLANK_DISPLAY: display disabled")
    # --- sprite list
    m.move("l", F.imm(0x00800500), F.absl(0xFFF900)); m.move("l", F.imm(0x00010090), F.absl(0xFFF904))
    m.move("w", F.imm(0x1357), F.absl(0xFFFB7E))
    m.move("b", F.imm(1), F.absl(0xFFFE26))
    b.call("copy_sprlist")
    m.clr("b", F.absl(0xFFFE26))
    for address, v in ((0xB800, 0x0080), (0xB802, 0x0500), (0xB806, 0x0090), (0xBA7E, 0x1357)):
        b.vdp_expect("vram_r", address, v, f"COPY_SPRLIST: VRAM ${address:04X}")
    # --- RAM clear
    for i in range(4):
        m.move("l", F.imm(0xFFFFFFFF), F.absl(CLEAR_RAM_AT + 4 * i))
    b.call("clear_ram", {A(0): CLEAR_RAM_AT, D(7): 2})
    b.ram_expect(CLEAR_RAM_AT + 8, 0, "CLEAR_RAM (D7.l = longs - 1 = 2): third long cleared", "l")
    b.ram_expect(CLEAR_RAM_AT + 12, 0xFFFFFFFF, "CLEAR_RAM: fourth long survives", "l")
    m.move("l", F.imm(0xFFFFFFFF), F.absl(CLEAR_RAM_AT + 0x100 + 4 * 199)); m.move("l", F.imm(0xFFFFFFFF), F.absl(CLEAR_RAM_AT + 0x100 + 4 * 200))
    b.call("clear_ram", {A(0): CLEAR_RAM_AT + 0x100, D(7): 199})
    b.ram_expect(CLEAR_RAM_AT + 0x100 + 4 * 199, 0, "CLEAR_RAM (200 longs, continuation): last long", "l")
    b.ram_expect(CLEAR_RAM_AT + 0x100 + 4 * 200, 0xFFFFFFFF, "CLEAR_RAM (200 longs): next long survives", "l")
    # --- text
    m.move("w", F.imm(0x0100), F.absl(0xFFFE2C))
    b.table("text", [0x4142, 0x0043, 0xFF00])                   # "AB", newline, "C", end
    b.call("print", {D(0): vdp_cmd("vram_w", row(16, 3))}, labels={A(1): "text"}, outputs={A(1): ("text", 5)})
    for (r, c), v in {(16, 3): 0x0141, (16, 4): 0x0142, (17, 3): 0x0143, (16, 5): 0, (17, 4): 0}.items():
        b.vdp_expect("vram_r", row(r, c), v, f"PRINT: cell ({r},{c}) = character + font base")
    rows = [0x80, 0x01, 0xFF, 0x00, 0xA5, 0x0F, 0xF0, 0x3C]
    b.table("glyph", [(rows[i] << 8) | rows[i + 1] for i in range(0, 8, 2)])
    b.call("load_1bpp", {D(0): vdp_cmd("vram_w", 0x6000), D(1): 0x00011011, D(2): 1}, {D(2): 0xFFFF, A(1): ("glyph", 8)}, labels={A(1): "glyph"})
    for i, v in enumerate(expand_1bpp(rows, 0x00011011)):
        b.vdp_expect("vram_r", 0x6000 + 2 * i, v, f"LOAD_1BPP_TILES: tile word {i}")
    b.vdp_expect("vram_r", 0x6020, 0, "LOAD_1BPP_TILES: one tile, the next untouched")
    # --- a caller's auto-increment other than 2: the palette and sprite list transfers use it and leave it, the Word RAM transfer works at 2 and restores it, a fill leaves 2
    b.table("inc4", [0x8F04, 0x0000])
    b.call("load_vdp", labels={A(1): "inc4"}, outputs={A(1): ("inc4", 2)})
    b.call("dma_xfer", {D(0): vdp_cmd("vram_w", 0x7000), D(2): 4}, labels={D(1): "dmasrc"})
    b.vdp_expect("vram_r", 0x7004, 0x1001, "DMA_XFER at auto-increment 4: word 1")
    b.call("dma_xfer_word_ram", {D(0): vdp_cmd("vram_w", 0x7100), D(1): WRAM_SRC, D(2): 4})
    b.vdp_expect("vram_r", 0x7102, 0x2001, "DMA_XFER_WORD_RAM works at 2: word 1")
    m.move("l", F.imm(vdp_cmd("vram_w", 0x7200)), F.absl(VDP_CTRL)); m.move("l", F.imm(0x11112222), F.absl(VDP_DATA))
    b.vdp_expect("vram_r", 0x7204, 0x2222, "... and the caller's auto-increment 4 is in effect again")
    b.call("dma_fill_clear", {D(0): vdp_cmd("vram_w", 0x7300), D(1): 3})
    m.move("l", F.imm(vdp_cmd("vram_w", 0x7200)), F.absl(VDP_CTRL)); m.move("l", F.imm(0x33334444), F.absl(VDP_DATA))
    b.vdp_expect("vram_r", 0x7202, 0x4444, "a VRAM fill leaves auto-increment 2")
    b.table("inc2", [0x8F02, 0x0000])
    b.call("load_vdp", labels={A(1): "inc2"}, outputs={A(1): ("inc2", 2)})
    b.call("clear_ram", {A(0): STACK - 4 - 4 * 257, D(7): 256})     # up to the return address: the call's own progress frame is inside the region
    for back in (8, 12, 16):
        b.ram_expect(STACK - back, 0, f"CLEAR_RAM up to the return address (257 longs): SP-{back - 4}", "l")
    b.call("clear_ram", {A(0): STACK - 4 - 4 * 130, D(7): 129})
    for back in (8, 12, 16):
        b.ram_expect(STACK - back, 0, f"CLEAR_RAM up to the return address (130 longs): SP-{back - 4}", "l")
    # --- arithmetic
    m.move("w", F.imm(1), F.absl(0xFFFE2A))
    b.call("prng")
    p1 = generator(1)
    b.snaps[-1]["out"] = {D(0): 0x934E}
    b.ram_expect(0xFFFE2A, p1, "PRNG: the generator advanced once")
    p2 = generator(p1)
    product = (p2 - (0x10000 if p2 & 0x8000 else 0)) * 10
    b.call("prng_mod", {D(0): 0xABCD000A}, outputs={D(0): ((p2 + 0x8000) % 0x10000) * 10 >> 16, D(1): product & 0xFFFFFFFF})
    b.call("to_bcd_byte", {D(1): 0x1234562A}, outputs={D(1): 0x00040042})
    b.call("to_bcd", {D(1): 0xABCD04D2}, outputs={D(1): 0x00031234})
    # --- H-INT entries (interrupts masked; disabled again before any is unmasked)
    b.call("set_hblank", labels={A(1): "hint"})
    b.ram_expect(0xFFFD0E, ("hint", 0), "SET_HBLANK: _mlevel4 target = A1", "l")
    b.ram_expect(GA_MAIN + 6, 0xFD0C, "SET_HBLANK: GA H-INT vector names the _mlevel4 slot")
    b.ram_expect(0xFFFDB4, 0x8014, "SET_HBLANK: register 0 H-INT enable cached")
    b.call("disable_hblank")
    b.ram_expect(0xFFFDB4, 0x8004, "DISABLE_HBLANK: register 0 H-INT enable cleared")
    b.call("set_hblank_wram", labels={A(1): "hint"})
    b.ram_expect(GA_MAIN + 6, ("hint", 0), "SET_HBLANK_WORK_RAM: GA H-INT vector = the handler's low word")
    b.call("disable_hblank")
    # --- communication
    m.move("w", F.imm(0x1234), F.absl(GA_MAIN + 0x10))
    m.move("w", F.imm(0x5678), F.absl(0xFFFDE0))
    m.move("w", F.imm(0x9ABC), F.absl(0xFFFDEE))
    b.call("clear_comm")
    b.ram_expect(GA_MAIN + 0x10, 0, "CLEAR_COMM: COMCMD0"); b.ram_expect(0xFFFDE0, 0, "CLEAR_COMM: COMCMD0 cache")
    b.ram_expect(0xFFFDEE, 0, "CLEAR_COMM: COMCMD7 cache")
    m.label("sub_ready")                                          # the SP's main publishes $4444 once level 2 is enabled
    m.immop("cmp", "w", 0x4444, F.absl(GA_MAIN + 0x22))
    m.bcc("ne", "sub_ready")
    m.move("w", F.absl(GA_MAIN + 0x24), F.absl(MLRES + 0x3F4))   # the count so far (an IFL2 latched before the IP masked V-INT)
    for n in range(2):
        b.call("ifl2")
        m.label(f"acked{n}")
        m.btst(0, F.absl(GA_MAIN))
        m.bcc("ne", f"acked{n}")
    m.label("counted")                                            # the SP mirrors its usercall2 count in COMSTAT2
    m.move("w", F.absl(GA_MAIN + 0x24), F.d(1))
    m.alu("sub", "w", F.absl(MLRES + 0x3F4), 1)
    m.immop("cmp", "w", 2, F.d(1))
    m.bcc("cs", "counted")
    b.expect(2, "TRIGGER_IFL2: two level-2 usercalls on the sub (V-INT masked)", F.d(1))
    # --- VBLANK_HANDLER installed: it copies the palette, reads the pads and ends the wait; the sprite list is the hook's business
    m.move("w", F.imm(0x0468), F.absl(0xFFFB82)); m.move("b", F.imm(1), F.absl(0xFFFE29))
    b.call("set_vblank", {A(1): LIB["vblank_handler"]})
    b.call("vblank_wait_default", outputs={D(0): "any"})
    m.move_sr(0x2700)
    b.ram_expect(0xFFFE26, 0, "VBLANK_HANDLER: flags $FFFE26 cleared, VBLANK_WAIT_DEFAULT returned", "b")
    b.vdp_expect("cram_r", 0x02, 0x0468, "VBLANK_HANDLER: palette copied"); b.ram_expect(0xFFFE29, 0, "VBLANK_HANDLER: update flag cleared", "b")
    # --- V-INT entries: the IP's handler records and clears the flags, counts, and moves the VDP address away
    b.call("set_vblank", labels={A(1): "vint"})
    b.ram_expect(0xFFFD08, ("vint", 0), "SET_VBLANK: _mlevel6 target = A1", "l")
    m.clr("w", F.absl(0xFFFE2A))
    b.call("vblank_wait_default", outputs={D(0): "any"})
    m.move_sr(0x2700)
    b.ram_expect(MLRES + 0x3F0, 3, "VBLANK_WAIT_DEFAULT: the V-INT handler saw flags 3", "b")
    b.call("vblank_wait", {D(0): 0x00000005}, {D(0): "any"})
    m.move_sr(0x2700)
    b.ram_expect(MLRES + 0x3F0, 5, "VBLANK_WAIT: the V-INT handler saw flags D0.b = 5", "b")
    k_prng = len(b.checks)
    b.ram_expect(0xFFFE2A, 0, "VBLANK_WAIT: the PRNG advanced while waiting (any non-zero value)")
    # --- controllers (after the waits: the input script presses A on pad 1 at frame 1)
    b.call("detect", {A(6): 0xA10003}, outputs={D(7): 0x0D})
    b.call("detect", {A(6): 0xA10005}, outputs={D(7): 0x0D})
    m.move("l", F.imm(0), F.absl(0xFFFE20))                       # (VBLANK_HANDLER read the pads above)
    b.call("read_joypad")
    b.ram_expect(0xFFFE20, 0x4040, "READ_JOYPAD: pad 1 A held and newly pressed")
    b.ram_expect(0xFFFE22, 0x0000, "READ_JOYPAD: pad 2 nothing")
    b.call("read_joypad")
    b.ram_expect(0xFFFE20, 0x4000, "READ_JOYPAD: second read - held, no longer new")
    # --- CLEAR_VRAM with V-INT unmasked: the handler's VDP command between two steps must not misplace the rest of the clear
    for address in (0x0000, 0x7000, 0xFFFE):
        b.vdp_write("vram_w", address, 0x2468)
    m.clr("w", F.absl(MLRES + 0x3F2))
    m.move_sr(0x2000)
    b.call("clear_vram")
    m.move_sr(0x2700)
    k_vints = len(b.checks)
    b.ram_expect(MLRES + 0x3F2, 0, "CLEAR_VRAM with V-INT unmasked: V-INTs taken during the call (at least one)")
    m.move("l", F.imm(vdp_cmd("vram_r", 0)), F.absl(VDP_CTRL))
    m.moveq(0, 0)
    m.move("w", F.imm(0x7FFF), F.d(2))
    m.label("orloop")
    m.alu("or", "w", F.absl(VDP_DATA), 0)
    m.dbra(2, "orloop")
    b.expect(0, "CLEAR_VRAM with V-INTs between its steps: OR of all 32768 VRAM words is 0", F.d(0))
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.jsr(F.absl(LIB["init"]))                                    # documented by name, no usable contract: the typed class-1 fault ends the run
    m.label("halt")
    m.bra("halt")
    m.label("vint")
    m.move("b", F.absl(0xFFFE26), F.absl(MLRES + 0x3F0))
    m.clr("b", F.absl(0xFFFE26))
    m.quick("add", "w", 1, F.absl(MLRES + 0x3F2))
    m.move("l", F.imm(vdp_cmd("vsram_r", 0x0040)), F.absl(VDP_CTRL))   # leaves the VDP addressing VSRAM for reading
    m.rte()
    m.label("hint")
    m.rte()
    out = finish(b)
    out["prng_check"] = k_prng
    out["vint_check"] = k_vints
    return out


def pads_ip():
    """ADR 0421: a program that reads the pad in port 1 itself and through the library, while RIGHT, A, X and MODE are held. It never writes a direction register: the firmware
    leaves both ports ready. Each check has its value with a six-button and with a three-button pad."""
    b = Builder()
    m = b.m
    three = {}
    data = F.absl(0xA10003)
    m.move_sr(0x2700)
    for port, address in ((1, 0xA10009), (2, 0xA1000B)):
        m.clr("w", F.d(0))
        m.move("b", F.absl(address), F.d(0))
        b.expect(0x40, f"at the program's start TH of port {port} is an output", F.d(0))

    def lapse():
        """Longer than the pad's count lasts (about 12,700 cycles)."""
        k = len(b.checks)
        m.move("w", F.imm(2000), F.d(1))
        m.label(f"lapse{k}_{m.pc:x}")
        m.dbra(1, f"lapse{k}_{m.pc:x}")

    def own(when):
        """The program's own read: high, then four times low and high."""
        six = (0x77, 0x23, 0x77, 0x23, 0x77, 0x20, 0x73, 0x2F, 0x7F)
        for i, value in enumerate(six):
            m.move("b", F.imm(0x00 if i & 1 else 0x40), data)
            m.clr("w", F.d(0))
            m.move("b", data, F.d(0))
            m.immop("and", "w", 0x7F, F.d(0))
            three[len(b.checks)] = 0x23 if i & 1 else 0x77
            b.expect(value, f"{when}: the program's own read, step {i}", F.d(0))

    own("at once")
    b.call("read_joypad")
    b.ram_expect(0xFFFE20, 0x4040, "READ_JOYPAD in the middle of the sequence: A, and no direction nobody saw")
    three[len(b.checks) - 1] = 0x4848
    lapse()
    m.move("l", F.imm(0), F.absl(0xFFFE20))
    for k in range(6):
        b.call("read_joypad")
        b.ram_expect(0xFFFE20, 0x4848 if k == 0 else 0x4800, f"READ_JOYPAD, call {k + 1} in a row: RIGHT and A held, new only once")
        b.ram_expect(0xFFFE22, 0, f"READ_JOYPAD, call {k + 1} in a row: nothing in port 2")
    lapse()
    for k in range(5):
        b.call("detect", {8 + 6: 0xA10003}, outputs={7: 0x0D})
    lapse()
    own("after the library's reads")
    b.call("read_joypad")
    b.ram_expect(0xFFFE20, 0x4800, "READ_JOYPAD right after the program's own read: still RIGHT and A")
    b.call("set_vblank", {8 + 1: LIB["vblank_handler"]})
    b.call("vblank_wait_default", outputs={0: "any"})
    m.move_sr(0x2700)
    b.ram_expect(0xFFFE20, 0x4800, "VBLANK_HANDLER: RIGHT and A")
    lapse()
    own("after VBLANK_HANDLER")
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    out = finish(b)
    out["three"] = three
    return out


class Bits:
    def __init__(self):
        self.bits = ""

    def put(self, value, count):
        self.bits += format(value, "0%db" % count) if count else ""

    def bytes(self):
        bits = self.bits + "0" * (-len(self.bits) % 8)
        return bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))


def nemesis_encode(tiles, xor):
    """Tile data in the publicly documented Nemesis format: a fixed prefix code for the commonest runs, the inline form for the rest. Independent of the firmware's decoder."""
    rows = [int.from_bytes(tiles[i:i + 4], "big") for i in range(0, len(tiles), 4)]
    if xor:
        rows = [r ^ (rows[i - 1] if i else 0) for i, r in enumerate(rows)]
    nibbles = [(r >> (28 - 4 * k)) & 15 for r in rows for k in range(8)]
    runs = []
    for v in nibbles:
        if runs and runs[-1][0] == v and runs[-1][1] < 8:
            runs[-1][1] += 1
        else:
            runs.append([v, 1])
    count = {}
    for v, n in runs:
        count[(v, n)] = count.get((v, n), 0) + 1
    common = sorted(count, key=lambda k: (-count[k], k))[:5]
    codes = {c: code for c, code in zip(common, ((0b0, 1), (0b10, 2), (0b1100, 4), (0b11010, 5), (0b11011110, 8)))}   # prefix-free, none starts with 111111
    out = bytearray(struct.pack(">H", (0x8000 if xor else 0) | (len(tiles) // 32)))
    for value in sorted({v for v, _ in codes}):
        out.append(0x80 | value)
        for (v, n), (code, length) in sorted(codes.items()):
            if v == value:
                out += bytes([((n - 1) << 4) | length, code])
    out.append(0xFF)
    stream = Bits()
    for v, n in runs:
        if (v, n) in codes:
            stream.put(*codes[(v, n)])
        else:
            stream.put(0b111111, 6)
            stream.put(n - 1, 3)
            stream.put(v, 4)
    return bytes(out) + stream.bytes() + b"\0\0"


def enigma_encode(packets, width, mask, increment, common):
    """Map data in the publicly documented Enigma format; returns the bytes and the words they stand for."""
    stream, words = Bits(), []
    flags = [4, 3, 2, 1, 0]
    def inline(word):
        for i in flags:
            if mask >> i & 1:
                stream.put(word >> (11 + i) & 1, 1)
        stream.put(word & ((1 << width) - 1), width)
    for kind, arg in packets:
        if kind == "inc":
            stream.put(0b00, 2); stream.put(arg - 1, 4)
            words += [(increment + k) & 0xFFFF for k in range(arg)]
            increment += arg
        elif kind == "common":
            stream.put(0b01, 2); stream.put(arg - 1, 4)
            words += [common] * arg
        else:
            code = {"same": 0b100, "up": 0b101, "down": 0b110, "each": 0b111}[kind]
            n, values = (arg[1], [arg[0]]) if kind != "each" else (len(arg), arg)
            stream.put(code, 3); stream.put(n - 1, 4)
            for v in values:
                inline(v)
            words += list(values) if kind == "each" else [(values[0] + {"same": 0, "up": 1, "down": -1}[kind] * k) & 0xFFFF for k in range(n)]
    stream.put(0b1111111, 7)
    return bytes([width, mask]) + struct.pack(">HH", increment - sum(a for k, a in packets if k == "inc"), common) + stream.bytes() + b"\0\0", words


def data_words(blob):
    blob = bytes(blob) + (b"\0" if len(blob) & 1 else b"")
    return [(blob[i] << 8) | blob[i + 1] for i in range(0, len(blob), 2)]


DUMPS = 0xFF8000           # mainlib_more: RAM the test compares whole


def mainlib_more_ip():
    """ADR 0369: the decompressors, the font, VDP fill / copy / queue, fades, input repeat, the COMM exchange and VBLANK_HANDLER."""
    b = Builder()
    m = b.m
    D = lambda i: i
    A = lambda i: 8 + i
    dumps, at = [], DUMPS
    def vram_to_ram(source, count):
        """`count` words of VRAM to the next dump area."""
        nonlocal at
        label = "copy%x" % at
        m.move("l", F.imm(vdp_cmd("vram_r", source)), F.absl(VDP_CTRL))
        m.move("l", F.imm(at), F.a(0))
        m.move("w", F.imm(count - 1), F.d(0))
        m.label(label)
        m.move("w", F.absl(VDP_DATA), ("inc", 0))
        m.dbra(0, label)
        at += 2 * count
        return at - 2 * count
    m.move_sr(0x2700)
    b.call("default_vdp")
    # --- Nemesis: plain and XOR mode, to the data port and to RAM
    tiles = bytearray()
    for t in range(20):
        for y in range(8):
            tiles += bytes([(t * 17 + y) & 0xFF, 0x11 * (t % 16), 0x00 if y & 1 else 0xFF, (y * 3) & 0xFF])
    for k, xor in enumerate((False, True)):
        b.table("nem%d" % k, data_words(nemesis_encode(bytes(tiles), xor)))
        m.move("l", F.imm(vdp_cmd("vram_w", 0x1000 * (k + 1))), F.absl(VDP_CTRL))
        b.call("gfx_decomp", labels={A(1): "nem%d" % k})
        dumps.append([vram_to_ram(0x1000 * (k + 1), len(tiles) // 2), bytes(tiles).hex(), "GFX_DECOMP: 20 tiles, " + ("XOR mode" if xor else "plain")])
    b.call("gfx_decomp_ram", {A(2): at}, labels={A(1): "nem1"})
    dumps.append([at, bytes(tiles).hex(), "GFX_DECOMP_RAM: 20 tiles, XOR mode"])
    at += len(tiles)
    # --- Enigma
    blob, words = enigma_encode([("inc", 5), ("common", 16), ("same", (0x1005, 3)), ("up", (0x0805, 7)), ("inc", 2), ("down", (0x1845, 9)), ("each", [0x1001, 0x1802, 0x0003, 0x087F]), ("common", 1)] * 12,
                                7, 3, 0x0123, 0x2000)
    b.table("eni", data_words(blob))
    b.call("map_decomp", {D(0): 0x00000010, A(2): at}, {A(1): ("eni", len(blob) - 2 + (len(blob) & 1)), A(2): at + 2 * len(words)}, labels={A(1): "eni"})
    expected = b"".join(struct.pack(">H", (w + 0x10) & 0xFFFF) for w in words)
    dumps.append([at, expected.hex(), "MAP_DECOMP: every packet kind, D0.W added (%d words)" % len(words)])
    at += len(expected)
    # --- the font: all 96 characters, default place and colour; then one colour map at another place
    m.move("w", F.imm(0x7777), F.absl(0xFFFE2C))
    b.call("load_font_defaults")
    b.ram_expect(0xFFFE2C, 0, "LOAD_FONT_DEFAULTS: font tile base 0")
    font = vram_to_ram(0x0400, 96 * 16)
    b.call("load_font", {D(0): vdp_cmd("vram_w", 0x8000), D(1): 0x22233233})
    font2 = vram_to_ram(0x8000, 96 * 16)
    # --- VDP fill and copy at an auto-increment that is not 2
    b.table("inc4", [0x8F04, 0x0000])
    b.call("load_vdp", labels={A(1): "inc4"}, outputs={A(1): ("inc4", 2)})
    for address in (0xA7FE, 0xB000):
        b.vdp_write("vram_w", address, 0x1111)
    b.call("dma_fill", {D(0): vdp_cmd("vram_w", 0xA800), D(1): 0x7FF, D(2): 0x5678})
    for address, v in ((0xA7FE, 0x1111), (0xA800, 0x7878), (0xA802, 0x7878), (0xAFFE, 0x7878), (0xB000, 0x1111)):
        b.vdp_expect("vram_r", address, v, f"DMA_FILL: VRAM ${address:04X}")
    for i in range(4):
        b.vdp_write("vram_w", 0x9000 + 2 * i, 0x2000 + i)
    b.call("dma_copy", {D(0): vdp_cmd("vram_w", 0x9100), D(1): 0x9000, D(2): 8})
    b.call("dma_copy", {D(0): vdp_cmd("vram_w", 0x9002), D(1): 0x9000, D(2): 6})
    for address, v in ((0x9100, 0x2000), (0x9106, 0x2003), (0x9002, 0x2000), (0x9006, 0x2000)):
        b.vdp_expect("vram_r", address, v, f"DMA_COPY: VRAM ${address:04X}" + (" (overlap, upwards)" if address < 0x9100 else ""))
    b.call("load_vdp", labels={A(1): "inc2"}, outputs={A(1): ("inc2", 2)})
    b.table("inc2", [0x8F02, 0x0000])
    # --- the DMA queue: Word RAM sources
    for i in range(6):
        m.move("w", F.imm(0x3200 + i), F.absl(WRAM_SRC + 2 * i))
    def entry(words_, address, source):
        cmd = vdp_cmd("vram_w", address)
        return [words_, cmd >> 16, cmd & 0xFFFF, source >> 16, source & 0xFFFF]
    b.table("queue", entry(6, 0x9300, WRAM_SRC) + entry(1, 0x9400, WRAM_SRC + 2) + [0])
    b.call("dma_queue", labels={A(1): "queue"}, outputs={A(1): ("queue", 22)})
    for address, v in ((0x9300, 0x3200), (0x930A, 0x3205), (0x9400, 0x3201)):
        b.vdp_expect("vram_r", address, v, f"DMA_QUEUE: VRAM ${address:04X}")
    # --- fades
    def ccr_z(want, label):
        m.w(0x40C0)                                               # MOVE SR,D0
        m.alu("and", "w", F.imm(4), 0)
        b.expect(want, label, F.d(0))
    for i, v in enumerate((0x0EEE, 0x0204, 0x0000)):
        m.move("w", F.imm(v), F.absl(0xFFFBC0 + 2 * i))
    m.clr("b", F.absl(0xFFFE29))
    m.move("l", F.imm(0x40), F.d(0)); m.move("l", F.imm(2), F.d(1))
    m.jsr(F.absl(LIB["pal_fadeout"]))
    ccr_z(0, "PAL_FADEOUT: Z clear while a colour is left")
    for i, v in enumerate((0x0CCC, 0x0002, 0x0000)):
        b.ram_expect(0xFFFBC0 + 2 * i, v, f"PAL_FADEOUT: colour {i} one level darker in each component")
    b.ram_expect(0xFFFE29, 1, "PAL_FADEOUT: CRAM update requested", "b")
    for _ in range(6):
        m.move("l", F.imm(0x40), F.d(0)); m.move("l", F.imm(2), F.d(1))
        m.jsr(F.absl(LIB["pal_fadeout"]))
    ccr_z(4, "PAL_FADEOUT: Z set when all are black")
    b.table("target", [0x4002, 0x0EEE, 0x0204, 0x0060])
    b.call("set_fadein", labels={A(1): "target"}, outputs={A(1): ("target", 2)})
    b.ram_expect(0xFFFE46, 0x4002, "SET_FADEIN_PAL: range"); b.ram_expect(0xFFFE4A, ("target", 2), "SET_FADEIN_PAL: target colours", "l")
    m.clr("b", F.absl(0xFFFE29))
    b.call("pal_fadein")
    b.call("pal_fadein")
    b.call("pal_fadein")
    b.call("pal_fadein")
    b.call("pal_fadein")
    for i, v in enumerate((0x0888, 0x0000, 0x0000)):
        b.ram_expect(0xFFFBC0 + 2 * i, v, f"PAL_FADEIN: colour {i} three levels below its target")
    b.ram_expect(0xFFFE29, 1, "PAL_FADEIN: CRAM update requested", "b")
    for _ in range(3):
        b.call("pal_fadein")
    for i, v in enumerate((0x0EEE, 0x0204, 0x0060)):
        b.ram_expect(0xFFFBC0 + 2 * i, v, f"PAL_FADEIN: colour {i} reached its target")
    b.ram_expect(0xFFFE48, 0, "PAL_FADEIN: the step word is 0 at the end")
    # --- input repeat: press, hold, release
    m.clr("w", F.absl(0xFFFE24))
    def repeat(held, hit):
        m.move("w", F.imm((held << 8) | hit), F.absl(0xFFFE22))
        m.move("l", F.imm(0xFFD900), F.a(1)); m.move("l", F.imm(1), F.d(0))
        m.jsr(F.absl(LIB["input_repeat"]))
    repeat(0x41, 0x41)
    b.ram_expect(0xFFD900, 1, "INPUT_REPEAT_DELAY: the direction at the press (button A is not passed)", "b")
    m.moveq(0, 5); m.moveq(0, 4)
    m.move("w", F.imm(39), F.d(3))
    m.label("hold")
    repeat(0x01, 0x00)
    m.clr("w", F.d(2)); m.move("b", F.absl(0xFFD900), F.d(2))
    m.alu("add", "w", F.d(2), 5)                                  # D5: how often the direction came
    m.dbra(3, "hold")
    b.expect(4, "INPUT_REPEAT_DELAY: 40 more calls held: at the 21st, then every 6", F.d(5))
    repeat(0x00, 0x00)
    b.ram_expect(0xFFD900, 0, "INPUT_REPEAT_DELAY: nothing after the release", "b")
    # --- the COMM exchange with a sub that always has an answer ready (flags $43)
    m.label("sub_ready")
    m.immop("cmp", "w", 0x4444, F.absl(GA_MAIN + 0x22))
    m.bcc("ne", "sub_ready")
    for i in range(8):
        m.move("w", F.imm(0x4100 + i), F.absl(0xFFFDE0 + 2 * i))
    b.call("set_comcmd2", {D(0): 0x55, D(1): 0x66})
    b.call("comm_sync")
    b.ram_expect(GA_MAIN + 0x10, 0x4100, "COMM_SYNC: COMCMD0 from its cache"); b.ram_expect(GA_MAIN + 0x14, 0x0055, "SET_COMCMD ($35C), COMM_SYNC: COMCMD2"); b.ram_expect(GA_MAIN + 0x1E, 0x4107, "COMM_SYNC: COMCMD7")
    b.ram_expect(0xFFFDE0, 0, "COMM_SYNC: the command cache is cleared"); b.ram_expect(0xFFFDF2, 0x4444, "COMM_SYNC: COMSTAT1 into its cache"); b.ram_expect(0xFFFDDE, 0x0343, "COMM_SYNC: phase 1 in main's flag cache, the sub's flags")
    m.immop("or", "b", 0x04, F.absl(GA_MAIN + 0x0E))
    b.call("comm_wait")
    b.ram_expect(GA_MAIN + 0x0E, 0x83, "$34C: main's flag bit 2 cleared once the sub's bit 6 is set", "b")
    # --- VBLANK_HANDLER as the V-INT target: the hook runs and the frame is counted when flag bit 1 asks for it
    m.move("b", F.imm(0x01), F.absl(0xFFFDDE))                    # the phase the sub's constant answer fits
    m.immop("eor", "b", 1, F.absl(0xFFFDDE))
    m.move("l", F.imm("hook"), F.absl(0xFFFDAA))                  # _vint_ex
    m.clr("w", F.absl(0xFFD902)); m.clr("w", F.absl(0xFFFE26)); m.clr("b", F.absl(0xFFFE28))
    b.call("set_vblank", {A(1): LIB["vblank_handler"]})
    b.call("vblank_wait_default", outputs={D(0): "any"})
    m.move_sr(0x2700)
    b.ram_expect(0xFFFE26, 1, "VBLANK_HANDLER: the flags are cleared, the wait ended, one frame counted")
    b.ram_expect(0xFFD902, 1, "VBLANK_HANDLER: the user's hook ran once (flag bit 1)")
    # --- sprite objects: the edges and the entity list are the reference checker's cases; here one entity with a routine
    b.table("layout", [0x0105, 0xF005, 0x0123, 0xF803, 0x040F, 0x2801, 0x10D8])
    b.table("entity", [0x8000, 0x8000])
    b.table("entity_layout", [0, 0, 0x00A0, 0, 0x0090, 0, 0x0001, 0x8000, 0xFFFF, 0, 0x4077])
    m.move("l", F.imm("layout"), F.absl("entity_layout"))
    m.move("l", F.imm("routines"), F.absl(0xFFFE34))
    b.call("entities", {D(0): 0, D(1): 0x20, A(1): 0xFFD920}, {i: "any" for i in (D(0), D(1), D(2), D(3), D(4), D(6), A(0), A(1), A(2))}, labels={A(0): "entity"})
    for i, v in enumerate((0x007F, 0x0501, 0x4923, 0x00A4, 0x0093, 0x0F00, 0x6001, 0x0079)):
        b.ram_expect(0xFFD920 + 2 * i, v, f"PROCESS_ENTITIES: mirrored, moved once: sprite list word {i}")
    b.ram_expect(0xFFD904, 0x00A0, "PROCESS_ENTITIES: the routine runs before the entity moves")
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.jsr(F.absl(LIB["init"]))                                    # documented by name, no usable contract: the typed class-1 fault ends the run
    m.label("halt")
    m.bra("halt")
    m.label("hook")
    m.quick("add", "w", 1, F.absl(0xFFD902))
    m.rts()
    m.label("routine")
    m.w(0x33E8, 8)                                                # MOVE.W 8(A0),(xxx).L
    m.lw(0xFFD904)
    m.rts()
    m.label("routines")
    m.lw("routine")
    out = finish(b)
    out.update(dumps=dumps, font=[font, font2], prng_check=-1, vint_check=-1)
    assert at <= 0xFFC000, hex(at)
    return out


def finish(b):
    m = b.m
    for label, words in b.data:
        m.label(label)
        m.w(*words)
    image = m.assemble()

    def resolve(v):
        if isinstance(v, tuple):
            return ((m.labels[v[0]] + v[1]) >> (v[2] if len(v) > 2 else 0)) & 0xFFFFFFFF
        return v

    checks = [[k, resolve(v) & 0xFFFF, label] for k, v, label in b.checks]
    snaps = []
    for s in b.snaps:
        pre = list(s["pre"])
        for i, lab in s["labels"].items():
            pre[i] = m.labels[lab]
        out = {}
        for i, v in s["out"].items():
            out[str(i)] = None if v == "any" else resolve(v) & 0xFFFFFFFF
        snaps.append({"name": s["name"], "entry": LIB[s["name"]], "pre": pre, "out": out})
    return {"image": image, "checks": checks, "snaps": snaps, "res": MLRES, "snap": SNAP, "done": DONE, "stack": STACK}
