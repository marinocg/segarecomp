"""MPL-2.0 authored SH-2 probe. No firmware, SDK, host MMIO or state injection."""
from hashlib import sha256
from pathlib import Path
import subprocess
from host_cc import STRICT_C11

ENTRY = 0x201000
SCU = 0x25fe0000
HIRQ = 0x25890008
CR1 = 0x25890018
TV = 0x25f80000
V1 = 0x25c00000


def probe():
    words, literals = [], []

    def load(reg, value):
        literals.append((len(words), value))
        words.append(0xd000 | reg << 8)  # MOV.L @(disp,PC),Rn

    def store(address, value, long=False):
        load(1, address)
        load(2, value)
        words.append(0x2122 if long else 0x2121)

    def await_bit(address, bit, long=False):
        load(1, address)
        load(2, bit)
        words.extend([0x6012 if long else 0x6011, 0x2028, 0x89fc])  # MOV / TST / BT

    def transfer(block):
        for command, fad, mode, ready in [(0x1080, 150 + block, 0x8000, 4), (0x6300, 0, 0, 2)]:
            for i, value in enumerate((command, fad, mode, 1)):
                store(CR1 + i * 4, value)
            await_bit(HIRQ, ready)
            store(HIRQ, ready & 2)
        for offset, value in [(0, 0x05818000), (4, 0x06000000), (8, 8),
                              (12, 2), (20, 7), (16, 0x101)]:
            store(SCU + offset, value, True)
        await_bit(HIRQ, 128)
        store(HIRQ, 0)

    # Enable an indexed background and a one-line direct RGB sprite at X=1.
    for address, value in [(TV, 0x8001), (TV+0x20, 1), (TV+0x28, 0x12),
                           (TV+0xf8, 1), (TV+0xf0, 2), (TV+0xe0, 0x20),
                           (0x25e00000, 0x0100), (0x25d00002, 3), (V1, 0), (V1+4, 0xa8),
                           (V1+8, 64), (V1+10, 0x101), (V1+12, 1),
                           (V1+32, 0x8000), (V1+512, 0x801f), (0x25d00004, 1)]:
        store(address, value)
    await_bit(SCU + 0xa4, 1 << 13, True)
    store(SCU + 0xa4, 0xffffdfff, True)

    load(1, 0xfffffe92)
    words.extend([0xe210, 0x2120])  # MOV #16,R2 / MOV.B R2,@R1 (CCR purge)
    load(6, 0x25f00002)
    load(7, 0x06000000)
    transfer(19)
    await_bit(SCU + 0xa4, 0x800, True)
    store(SCU + 0xa4, 0xfffff7ff, True)
    load(8, ENTRY + (len(words) + 3) * 2)
    words.extend([0x472b, 9])  # JMP @R7 / NOP. First overlay returns through R8.

    load(11, SCU + 0xa4)
    load(12, 0xfffff7ff)
    store(0x200000 + 4 * 0x4b, lambda: handler, True)
    store(SCU + 0xa0, 0xb7ff, True)
    transfer(20)
    words.extend([0x472b, 9])
    handler = ENTRY + len(words) * 2
    words.extend([0x2bc2, 0x002b, 0x7a01])  # clear IST, RTE / ADD #1,R10
    return finish(words, literals)


def dual_cpu():
    """Both chips enter the same resident image. Only the initial stacks differ."""
    words, literals = [], []
    ready, request, reply = 0x200800, 0x200804, 0x6000010
    command, timer = 0x2010001f, 0xfffffe10

    def load(reg, value):
        literals.append((len(words), value))
        words.append(0xd000 | reg << 8)

    def put(address, value, size=2):
        load(1, address)
        load(2, value)
        words.append(0x2120 + size)

    def capture(vbr, handler):
        put(vbr + 4 * 97, handler)
        put(0xfffffe60, 0x900, 1)   # IPRB
        put(0xfffffe66, 0x6100, 1)  # VCRC
        put(timer, 0x80, 0)         # TIER

    def acknowledge():
        load(6, timer + 1)
        words.extend([0x6760, 0xe700, 0x2670])  # read FTCSR then clear ICF

    load(1, 0x06100000)
    words.append(0x3f10)  # CMP/EQ R1,R15
    branch = len(words)
    words.append(0x8b00)
    capture(0x200000, lambda: master_handler)
    put(0x200000 + 4 * 0x4b, lambda: dma_handler)
    for _ in range(2):
        put(ready, 0)
        put(command, 2, 0)
        load(1, ready)
        words.extend([0x6012, 0x8801, 0x8bfc])  # poll until slave initialized
        put(request, 41)
        put(0x21000000, 0, 1)
        words.append(0x001b)  # wait for reply via FRT
        put(command, 3, 0)
    # Start a masked level-0 direct transfer and observe completion before unmasking.
    for offset, value in [(0, 0x2000000), (4, reply + 4), (8, 4), (12, 0x102),
                          (20, 7), (16, 0x101)]:
        put(SCU + offset, value)
    load(1, SCU + 0xa4)
    load(2, 0x800)
    words.extend([0x6012, 0x2028, 0x89fc])
    put(SCU + 0xa0, 0xb7ff)
    words.extend([0x60b3, 0x8801, 0x8bfc, 0x001b])  # wait for R11 == 1
    master_handler = ENTRY + 2 * len(words)
    acknowledge()
    load(6, reply)
    words.extend([0x6862, 0x002b, 0x7901])  # read reply, RTE / increment R9
    dma_handler = ENTRY + 2 * len(words)
    load(6, reply + 4)
    words.extend([0x6a62, 0x002b, 0x7b01])
    displacement = len(words) - branch - 2
    if not 0 <= displacement <= 127:
        raise ValueError("slave entry out of range")
    words[branch] |= displacement
    capture(0x200400, lambda: slave_handler)
    put(ready, 1)
    words.extend([0x001b, 0x001b])
    slave_handler = ENTRY + 2 * len(words)
    acknowledge()
    load(6, request)
    words.extend([0x6762, 0x7701])
    load(6, reply)
    words.append(0x2672)
    load(6, 0x21800000)
    words.extend([0x2671, 0x002b, 0x7901])
    return finish(words, literals)


def resources():
    # A separate, disc-free guest. Report registers through battery RAM only.
    words, literals = [], []

    def load(reg, value):
        literals.append((len(words), value))
        words.append(0xd000 | reg << 8)

    def put(a, x, size=2):
        load(1, a)
        load(2, x)
        words.append(0x2120 + size)

    def observe(a, lane, size=0):
        load(1, a)
        words.append(0x6210 + size)
        load(1, 0x20180001 + 2 * lane)
        words.append(0x2120)

    # Increment an existing cell. Fresh backing reads FF, the second run sees 00.
    load(1, 0x180001)
    words.extend([0x6210, 0x7201, 0x2120])
    put(0xfffffe92, 0x19, 0)
    put(0xc0000000, 0x55)
    observe(0xc0000000, 1, 2)
    put(0x06001000, 0x12345678)
    put(0xffffff80, 0x06001000)
    put(0xffffff84, 0x00200800)
    put(0xffffff88, 1)
    put(0xffffff8c, 0xa01)
    put(0xffffffb0, 1)
    observe(0x20200800, 2, 2)
    put(0xffffff00, 7)
    put(0xffffff04, 100)
    observe(0xffffff14, 3, 2)
    observe(0xffffff10, 4, 2)
    put(0xfffffe14, 1, 1)
    put(0xfffffe12, 0, 1)
    words.extend([9] * 10)
    observe(0xfffffe11, 5)
    put(0xfffffe80, 0x5aff, 1)
    put(0xfffffe80, 0xa520, 1)
    observe(0xfffffe80, 6)
    put(0xfffffe01, 0, 0)
    put(0xfffffe02, 32, 0)
    observe(0xfffffe04, 7)
    put(0xffffffE8, 0xa55a0001)
    observe(0xffffffe8, 8, 2)
    put(0xffffff40, 0x06001004)
    put(0xffffff48, 0x67, 1)
    observe(0xffffff48, 9, 1)
    words.append(0x001b)
    return finish(words, literals)


def finish(words, literals):
    size = 2 * len(words)
    if len(words) % 2:
        words.append(0)
    pool = bytearray()
    for pos, value in literals:
        offset = (2 * len(words) + len(pool) - ((pos * 2 + 4) & ~3)) // 4
        if not 0 <= offset <= 255:
            raise ValueError("literal outside MOV.L range")
        words[pos] |= offset
        pool.extend((value() if callable(value) else value).to_bytes(4, "big"))
    return b"".join(w.to_bytes(2, "big") for w in words) + pool, size


def run(out, cc, cxx, aot, root, media):
    board = root / "platforms/saturn"
    data = media()
    # MOV #14,R10 / JMP @R8 / NOP. The second overlay writes R10 to CRAM.
    data[19*2048:19*2048+8] = bytes.fromhex("ea0e482b00090009")
    data[20*2048:20*2048+8] = bytes.fromhex("26a1001b00090009")
    binary = out / "fixture.bin"
    binary.write_bytes(data)
    image, code = probe()
    guest = out / "resident.bin"
    guest.write_bytes(image)
    cmd = [aot, guest, str(code), out / "fixture.cue"]
    for block, name in [(19, "BOOT.BIN;1"), (20, "NEXT.BIN;1")]:
        cmd += [name, sha256(data[block*2048:block*2048+8]).hexdigest()]
    program = out / "program.c"
    program.write_bytes(subprocess.check_output(cmd, timeout=15))
    for bad in ([aot, guest, "3"], cmd[:-1] + ["0"*64]):
        result = subprocess.run(bad, capture_output=True, timeout=15)
        if result.returncode != 2 or result.stdout:
            raise RuntimeError("invalid input emitted code")
    flags = ["-I", root / "libs/codegen/c11/include", "-I", board]
    sources = [board / (name + ".c") for name in ("machine", "cache", "chip", "cd", "scu", "video", "headless")]
    subprocess.run([cc, *STRICT_C11, *flags, "-c", *sources, program], cwd=out, check=True, timeout=60)
    objects = sorted([*out.glob("*.o"), *out.glob("*.obj")])
    chunks = out / "chunks.exe"
    subprocess.run([cc, *STRICT_C11, *flags, root / "tests/saturn_chunks.c", *objects,
                    "-o", chunks], check=True, timeout=60)
    subprocess.run([chunks, binary], check=True, timeout=15)
    exe = out / "headless.exe"
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    result = subprocess.check_output([exe, "2", binary], text=True, timeout=15)
    for frame, pixels in enumerate(("000f0000", "000f001f"), 1):
        digest = sha256(bytes.fromhex(pixels) + bytes(352*224*2-4)).hexdigest()
        if result.splitlines()[frame-1] != f"{frame} 2 100663300 {digest}":
            raise RuntimeError(result)
    data[-1] ^= 1
    binary.write_bytes(data)
    if subprocess.run([exe, "1", binary], timeout=15).returncode != 2:
        raise RuntimeError("changed disc identity accepted")


    # Compile a second production image with its own dispatcher.
    image, code = resources()
    guest.write_bytes(image)
    program.write_bytes(subprocess.check_output([aot, guest, str(code)], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    save = out / "battery"
    command = [exe, "1", "--backup", save]
    for count in range(2):
        subprocess.run(command, check=True, timeout=10)
        lanes = bytes([count, 0x55, 0x78, 14, 2, 8, 0xb8, 0x84, 1, 0x67]) + bytes([255])*32758
        expected = b"SBR1" + sha256(lanes).hexdigest().encode() + lanes
        actual = save.read_bytes()
        if actual != expected:
            raise AssertionError((actual[68:78], lanes[:10]))
    for bad in [expected[:-1], expected + b"x", b"XXXX" + expected[4:], expected[:-1] + b"x"]:
        save.write_bytes(bad)
        if subprocess.run(command, timeout=10).returncode != 2 or save.read_bytes() != bad:
            raise AssertionError("invalid backup overwritten")

    # One dispatcher, two independently reset states, no per-step host input.
    image, code = dual_cpu()
    if code != 260 or sha256(image).hexdigest() != "964835be3d44f2d3a437fc46fee2c13bd2d59b69d8aa5c5006f5775fef2067d7":
        raise RuntimeError("dual-CPU guest identity changed")
    guest.write_bytes(image)
    program.write_bytes(subprocess.check_output([aot, guest, str(code)], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    dual = out / "dual.exe"
    subprocess.run([cc, *STRICT_C11, *flags, root / "tests/saturn_dual.c", *objects,
                    "-o", dual], check=True, timeout=60)
    subprocess.run([dual], check=True, timeout=15)
