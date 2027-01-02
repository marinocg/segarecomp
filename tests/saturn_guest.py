"""MPL-2.0 authored SH-2 probe. No firmware, SDK, host MMIO or state injection."""
from hashlib import sha256
from pathlib import Path
import os
import sys
import subprocess
import tempfile
from host_cc import STRICT_C11

ENTRY = 0x201000
SCU = 0x25fe0000
HIRQ = 0x25890008
CR1 = 0x25890018
TV = 0x25f80000
V1 = 0x25c00000


def probe(choose=False, entry=ENTRY, audio_fad=None, loader=None):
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

    if loader is not None:
        # The ROM reads the IP sector. The IP finds the first file by
        # directory ID. Both use polled CD commands and SCU DMA.
        def request(*registers):
            store(HIRQ, 0)
            for i, value in enumerate(registers):
                store(CR1 + i * 4, value)
            await_bit(HIRQ, 1)
        if loader == "rom":
            request(0x3000, 0, 0, 0)
            request(0x1080, 150, 0x8000, 1)
            await_bit(HIRQ, 4)
            address, target = 0x06002000, 0x06002100
        else:
            request(0x7000, 0, 255, 65535)
            request(0x7400, 0, 0, 2)
            address = target = 0x06004000
        request(0x6300, 0, 0, 1)
        store(HIRQ, 2)
        for offset, value in [(0, 0x05818000), (4, address), (8, 2048),
                              (12, 2), (20, 7), (16, 0x101)]:
            store(SCU + offset, value, True)
        await_bit(HIRQ, 128)
        store(SCU + 0xa4, 0xfffff7ff, True)
        load(7, target)
        words.extend([0x472b, 9])
        return finish(words, literals)

    if audio_fad is not None:
        for i, value in enumerate((0x1080, audio_fad, 0x8000, 2)):
            store(CR1 + i * 4, value)
        words.extend([0x001b, 9])
        return finish(words, literals)

    if choose:
        # INTBACK. Select ISO file number 2 or 3 from active-low A.
        for address, value in [(0x20100001, 0), (0x20100003, 8), (0x2010001f, 16)]:
            load(1, address)
            words.extend([0xe200 | value, 0x2120])
        load(1, 0x20100063)
        words.extend([0x6010, 0x2008, 0x8bfc])
        load(1, 0x20100025)
        words.extend([0x6010, 0xe502, 0xc804, 0x8b00, 0x7501])

        # Change to the root, read the selected file into partition 0,
        # then get and delete that sector through the host data port.
        for command, selector, last in [(0x7000, 255, 65535), (0x7400, 0, None), (0x6300, 0, 1)]:
            store(HIRQ, 0)
            store(CR1, command)
            store(CR1 + 4, 0)
            store(CR1 + 8, selector)
            if last is None:
                load(1, CR1 + 12)
                words.append(0x2151)
            else:
                store(CR1 + 12, last)
            await_bit(HIRQ, 1)
        store(HIRQ, 2)
        load(1, 0x25818000)
        words.append(0x6011)
        load(1, 0x25f00002)
        words.append(0x2101)
        for address, value in [(TV, 0x8001), (TV+0x20, 1), (TV+0xf8, 1), (0x25e00000, 0x100)]:
            store(address, value)
        words.extend([0x001b, 9])
        return finish(words, literals)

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
    load(8, entry + (len(words) + 3) * 2)
    words.extend([0x472b, 9])  # JMP @R7 / NOP. First overlay returns through R8.

    load(11, SCU + 0xa4)
    load(12, 0xfffff7ff)
    store(0x200000 + 4 * 0x4b, lambda: handler, True)
    store(SCU + 0xa0, 0xb7ff, True)
    transfer(20)
    words.extend([0x472b, 9])
    handler = entry + len(words) * 2
    words.extend([0x2bc2, 0x002b, 0x7a01])  # clear IST, RTE / ADD #1,R10
    return finish(words, literals)


def pad_display():
    """MPL-2.0. One INTBACK packet, first pad byte as an RGB555 marker."""
    words, literals = [], []

    def address(a):
        literals.append((len(words), a))
        words.append(0xd100)

    for a, value in [(0x20100001, 0), (0x20100003, 8), (0x2010001f, 16)]:
        address(a)
        words.extend([0xe200 | value, 0x2120])
    address(0x20100063)
    words.extend([0x6010, 0x2008, 0x8bfc])  # MOV.B / TST / BF
    address(0x20100025)
    words.extend([0x6010, 0x600c])  # MOV.B / EXTU.B
    address(0x25f00002)
    words.append(0x2101)
    for a, value in [(TV, 0x8001), (TV + 0x20, 1), (TV + 0xf8, 1),
                     (TV + 0x22, 0x1101), (0x25e00000, 0x0100)]:
        address(a)
        literals.append((len(words), value))
        words.extend([0xd200, 0x2121])
    words.extend([0x001b, 9])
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


def recompilation_map(aot, out, firmware, rom, track, expected):
    """A byte-free map rebuilds the staged claims exactly from the disc (ADR 0384)."""
    import copy
    import json
    h = lambda b: sha256(bytes(b)).hexdigest()
    sector = lambda n: track[n * 2048:(n + 1) * 2048]
    document = {
        "format": "segarecomp-recompilation-map", "schema": 1, "platform": "saturn",
        "identity": {"disc": h(track), "firmware": h(rom)},
        "provenance": {"tool": "saturn_guest", "tool_version": "1", "human_reviewed": True,
                       "evidence": "static-proven"},
        "sources": [
            {"id": "ip", "kind": "system-area", "size": "0x800", "sha256": h(sector(0))},
            {"id": "boot", "kind": "iso-file", "path": "/BOOT.BIN;1", "size": "0x8", "sha256": h(sector(19)[:8])},
            {"id": "data", "kind": "iso-file", "path": "/DATA.BIN;1", "size": "0x8", "sha256": h(sector(21)[:8])},
        ],
        "stages": [
            {"images": [
                {"base": "0x6002000", "segments": [{"source": "ip", "offset": "0x0", "length": "0x800"}],
                 "sha256": h(sector(0))},
                # The stale code the first stage sees at the second entry: four bytes of another file.
                {"base": "0x6004000", "segments": [{"source": "data", "offset": "0x4", "length": "0x4"}],
                 "sha256": h(sector(21)[4:8])}],
             "roots": ["0x6002100", "0x6004000"]},
            {"entry": "0x6004000", "images": [
                # The loaded sector: the file, then the rest of its block.
                {"base": "0x6004000", "segments": [{"source": "boot", "offset": "0x0", "length": "0x8"},
                                                   {"zero": "0x7f8"}],
                 "sha256": h(sector(19))}]},
        ],
    }
    path, track_file = out / "fixture.map.json", out / "fixture.track"
    track_file.write_bytes(bytes(track))

    def build(doc, media=track_file):
        path.write_text(json.dumps(doc))
        return subprocess.run([aot, "--map", path, firmware, media], capture_output=True, timeout=15)

    made = build(document)
    if made.returncode or made.stdout != expected:
        raise AssertionError(f"map differs from the equivalent claims: {made.stderr}")
    # The same image split into more segments composes identically.
    split = copy.deepcopy(document)
    split["stages"][1]["images"][0]["segments"] = [
        {"source": "boot", "offset": "0x0", "length": "0x4"},
        {"source": "boot", "offset": "0x4", "length": "0x4"}, {"zero": "0x400"}, {"zero": "0x3f8"}]
    if build(split).stdout != expected:
        raise AssertionError("segmented image differs")

    def refuse(change, why):
        doc = copy.deepcopy(document)
        change(doc)
        bad = build(doc)
        if bad.returncode != 2 or bad.stdout or not bad.stderr:
            raise AssertionError(why)

    image = lambda d, s=0, i=0: d["stages"][s]["images"][i]
    refuse(lambda d: d.update(bytes="00"), "unknown member admitted")
    refuse(lambda d: d.update(schema=2), "future schema admitted")
    refuse(lambda d: image(d).update(base="0x06002000"), "non-canonical hexadecimal admitted")
    refuse(lambda d: d["stages"][0].update(roots=["0x6004000", "0x6002100"]), "unsorted roots admitted")
    refuse(lambda d: d["stages"][0].update(entry="0x6002000"), "first stage entry admitted")
    refuse(lambda d: d["stages"][1].pop("entry"), "later stage without entry admitted")
    refuse(lambda d: image(d).update(sha256=h(b"x")), "image digest mismatch admitted")
    refuse(lambda d: d["sources"][1].update(path="/NEXT.BIN;1"), "another file admitted")
    refuse(lambda d: d["sources"][1].update(size="0x10"), "another file size admitted")
    refuse(lambda d: image(d, 1).update(segments=[{"source": "boot", "offset": "0x6", "length": "0x4"}]),
           "segment outside its source admitted")
    refuse(lambda d: image(d, 1).update(segments=[{"source": "nope", "offset": "0x0", "length": "0x4"}]),
           "undeclared source admitted")
    refuse(lambda d: d["identity"].update(firmware=h(b"other")), "other firmware admitted")
    # An image the producer cannot admit (overlapping RAM) fails after resolution.
    refuse(lambda d: image(d).update(base="0x6003c00"), "overlapping images admitted")
    # Bytes the guest computes before running them are a derivation (ADR 0386):
    # the map holds its call and output digest; the program built without it
    # runs the call isolated and supplies the bytes.
    def tail(text):
        return text[:text.index(b"const unsigned sat_derivation_count")]
    later = copy.deepcopy(document)
    later["derived"] = [{"id": "d0", "stage": 0, "entry": "0x6002100", "registers": ["0x0"] * 16,
                         "sr": "0xf0", "gbr": "0x0", "inputs": [],
                         "output": {"address": "0x6004000", "length": "0x4"},
                         "budget": "0x100", "sha256": h(sector(21)[4:8])}]
    image(later, 0, 1)["segments"] = [{"source": "d0", "offset": "0x0", "length": "0x4"}]
    pending = build(later)
    if (pending.returncode or b"derivation d0 pending" not in pending.stderr
            or tail(pending.stdout) == tail(expected)):
        raise AssertionError("pending derived image not left out")
    outputs = out / "fixture.derived"
    path.write_text(json.dumps(later))
    command = [aot, "--map", path, firmware, track_file, outputs]
    outputs.write_bytes(bytes(4))
    if b"pending" not in subprocess.run(command, capture_output=True, timeout=15).stderr:
        raise AssertionError("an output without the declared digest supplied an image")
    outputs.write_bytes(bytes(sector(21)[4:8]))
    made = subprocess.run(command, capture_output=True, timeout=15)
    if made.returncode or tail(made.stdout) != tail(expected) or made.stderr:
        raise AssertionError("derived image differs from the equivalent claims")
    def derived(change, why):
        doc = copy.deepcopy(later)
        change(doc["derived"][0])
        bad = build(doc)
        if bad.returncode != 2 or bad.stdout or not bad.stderr:
            raise AssertionError(why)
    derived(lambda d: d.update(registers=["0x0"] * 15), "short register file admitted")
    derived(lambda d: d.update(entry="0x6002101"), "odd derivation entry admitted")
    derived(lambda d: d.update(stage=2), "undeclared derivation stage admitted")
    derived(lambda d: d.update(id="ip"), "derivation id reusing a source admitted")
    derived(lambda d: d["output"].update(address="0x5000000"), "derivation output outside Work RAM admitted")
    derived(lambda d: d.update(budget="0x0"), "derivation without budget admitted")
    derived(lambda d: d.update(sr="0x10000"), "reserved sr bits admitted")
    derived(lambda d: d.update(inputs=[{"address": "0x6008000", "words": ["0x1"]},
                                       {"address": "0x6008000", "words": ["0x2"]}]), "overlapping inputs admitted")
    derived(lambda d: d.update(inputs=[{"address": "0x6008000", "source": "boot", "offset": "0x4",
                                        "length": "0x8"}]), "input outside its source admitted")
    changed = bytearray(track)
    changed[-1] ^= 1
    other = out / "other.track"
    other.write_bytes(bytes(changed))
    if build(document, other).returncode != 2:
        raise AssertionError("another disc admitted")
    # A directory may hold an interleaved file, as movies are, but none can be a source.
    movies = bytearray(track)
    at = movies.index(b"NEXT.BIN;1", 18 * 2048) - 33
    movies[at + 26:at + 28] = b"\x04\x04"
    other.write_bytes(bytes(movies))
    mixed = copy.deepcopy(document)
    mixed["identity"]["disc"] = h(movies)
    if build(mixed, other).returncode:
        raise AssertionError("a disc with an interleaved file refused")
    mixed["sources"][1]["path"] = "/NEXT.BIN;1"
    if build(mixed, other).returncode != 2:
        raise AssertionError("an interleaved file admitted")
    # Position-independent code (ADR 0385): roots are source offsets, the
    # source must exist, roots must be even, sorted and inside it, and an
    # unreachable or data-overlapping root refuses the build.
    refuse(lambda d: d.update(code=[{"source": "none", "roots": ["0x0"]}]), "undeclared code source admitted")
    refuse(lambda d: d.update(code=[{"source": "ip", "roots": ["0x101"]}]), "odd code root admitted")
    refuse(lambda d: d.update(code=[{"source": "ip", "roots": ["0x800"]}]), "code root outside its source admitted")
    refuse(lambda d: d.update(code=[{"source": "ip", "roots": ["0x102", "0x100"]}]), "unsorted code roots admitted")
    refuse(lambda d: d.update(code=[{"source": "ip", "roots": ["0x100"]}, {"source": "ip", "roots": ["0x100"]}]),
           "duplicate code entry admitted")
    refuse(lambda d: d.update(code=[{"source": "ip", "roots": ["0x100"], "base": "0x0"}]), "code base admitted")
    return document


def mapped_programs(aot, sound_aot, out, cc, root, flags, objects, firmware, document, track):
    """Sound and SCU DSP programs named by source equal the ones built from whole images (ADR 0387)."""
    import copy
    import json
    h = lambda b: sha256(bytes(b)).hexdigest()
    # NOP / BRA back to it / a second routine only a computed jump reaches; then two DSP programs.
    code = bytes.fromhex("4e7160fc" "4e714e7160fa0000")
    first, second = bytes.fromhex("f0000000"), bytes.fromhex("00000000f8000000")
    media = bytearray(track)
    media[0x700:0x700 + len(code)] = code
    media[0x740:0x740 + 12] = first + second
    disc = out / "programs.track"
    disc.write_bytes(media)
    doc = copy.deepcopy(document)
    doc["identity"]["disc"] = h(media)
    doc["sources"][0]["sha256"] = h(media[:2048])
    doc["stages"][0]["images"][0]["sha256"] = h(media[:2048])
    doc["sound"] = [{"segments": [{"address": "0x0", "words": ["0x7fffc", "0x400"]},
                                  {"address": "0x400", "source": "ip", "offset": "0x700", "length": "0xc"}],
                     "roots": ["0x404"]}]
    doc["dsp"] = [{"source": "ip", "offset": "0x740", "length": "0x4"},
                  {"source": "ip", "offset": "0x744", "length": "0x8"}]
    path = out / "programs.map.json"

    def make(tool, option, document=doc):
        path.write_text(json.dumps(document))
        return subprocess.run([tool, option, path, firmware, disc], capture_output=True, timeout=30)

    ram = bytearray(524288)
    ram[0:8] = bytes.fromhex("0007fffc00000400")
    ram[0x400:0x40c] = code
    image = out / "programs.ram"
    image.write_bytes(ram)
    whole = subprocess.run([sound_aot, image, "404"], capture_output=True, timeout=30)
    named = make(sound_aot, "--map")
    if named.returncode or whole.returncode or named.stdout != whole.stdout or b"case 1028:" not in named.stdout:
        raise AssertionError(f"mapped sound program differs from its image: {named.stderr}")
    # A declared operand value adds a guarded form of that one instruction and changes nothing else.
    moved = copy.deepcopy(doc)
    media[0x700:0x70c] = bytes.fromhex("383c030060fa4e714e7160fa")  # MOVE.W #$300,D4 / BRA back
    disc.write_bytes(media)
    moved["identity"]["disc"] = h(media)
    moved["sources"][0]["sha256"] = moved["stages"][0]["images"][0]["sha256"] = h(media[:2048])
    moved["sound"][0]["roots"] = []
    plain = make(sound_aot, "--map", moved).stdout.decode()
    moved["sound"][0]["variants"] = [{"address": "0x402", "values": ["0x0", "0x100"]}]
    varied = make(sound_aot, "--map", moved).stdout.decode()
    guards = [f"(const uint8_t[]){{56,60,{v},0,}},4)" for v in (3, 0, 1)]
    if plain.count(guards[0]) != 1 or guards[1] in plain or [varied.count(g) for g in guards] != [1, 1, 1]:
        raise AssertionError("operand variants not compiled")
    if plain.split("case 1028:")[1] != varied.split("case 1028:")[1]:
        raise AssertionError("an operand variant changed another instruction")
    (out / "variants.c").write_text(varied)
    subprocess.run([cc, *STRICT_C11, *flags, "-I", root / "libs/cpu/m68k/include", "-c", out / "variants.c", "-o", out / "variants.obj"],
                   cwd=out, check=True, timeout=60)
    for bad in ([{"address": "0x403", "values": ["0x0"]}], [{"address": "0x402", "values": []}], [{"address": "0x402", "values": ["0x10000"]}],
                [{"address": "0x402", "values": ["0x1", "0x0"]}]):
        moved["sound"][0]["variants"] = bad
        if make(sound_aot, "--map", moved).returncode != 2:
            raise AssertionError(f"invalid operand variant admitted: {bad}")
    media[0x700:0x700 + len(code)] = code
    disc.write_bytes(media)
    dsp = make(aot, "--map-dsp")
    if dsp.returncode:
        raise AssertionError(f"mapped DSP programs refused: {dsp.stderr}")
    # Each program starts when the guest has loaded exactly its words, in any order.
    (out / "programs_dsp.c").write_bytes(dsp.stdout)
    exe = out / "programs_dsp.exe"
    subprocess.run([cc, *STRICT_C11, *flags, "-DTEST_SELECT", root / "tests/saturn_dsp.c", out / "programs_dsp.c",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    subprocess.run([exe], cwd=out, check=True, timeout=15)
    # A reserved X-bus selector needs the map to say so.
    odd = copy.deepcopy(doc)
    media[0x750:0x758] = bytes.fromhex("00800000f0000000")
    disc.write_bytes(media)
    odd["identity"]["disc"] = h(media)
    odd["sources"][0]["sha256"] = odd["stages"][0]["images"][0]["sha256"] = h(media[:2048])
    odd["dsp"] = [{"source": "ip", "offset": "0x750", "length": "0x8"}]
    if make(aot, "--map-dsp", odd).returncode != 2:
        raise AssertionError("undeclared reserved DSP selector admitted")
    odd["dsp"][0]["reserved_x"] = True
    if make(aot, "--map-dsp", odd).returncode:
        raise AssertionError("declared reserved DSP selector refused")
    media[0x750:0x758] = bytes(8)
    disc.write_bytes(media)
    for change, why in ((lambda d: d["sound"][0].update(roots=["0x405"]), "odd sound root admitted"),
                        (lambda d: d["sound"][0].update(roots=["0x406", "0x404"]), "unsorted sound roots admitted"),
                        (lambda d: d["sound"][0]["segments"][1].update(address="0x4"), "overlapping sound segments admitted"),
                        (lambda d: d["sound"][0]["segments"][1].update(address="0x7fffc"), "sound segment past sound RAM admitted"),
                        (lambda d: d["sound"][0]["segments"][1].update(length="0x200"), "sound segment outside its source admitted"),
                        (lambda d: d["sound"][0]["segments"][0].update(words=["0x0"] * 65), "too many sound words admitted"),
                        (lambda d: d["sound"][0]["segments"][0].update(words=["0x7fffc", "0x401"]), "odd reset vector admitted"),
                        (lambda d: d["dsp"][0].update(length="0x6"), "partial DSP word admitted"),
                        (lambda d: d["dsp"][0].update(length="0x0"), "empty DSP program admitted"),
                        (lambda d: d["dsp"][0].update(source="none"), "undeclared DSP source admitted"),
                        (lambda d: d["dsp"][0].update(reserved_x="yes"), "non-boolean DSP profile admitted")):
        bad = copy.deepcopy(doc)
        change(bad)
        for tool, option in ((sound_aot, "--map"), (aot, "--map-dsp")):
            ran = make(tool, option, bad)
            # A reset vector is judged where the program is compiled.
            if tool is aot and "reset vector" in why:
                continue
            if ran.returncode != 2 or ran.stdout or not ran.stderr:
                raise AssertionError(why)


def dynamic_code(aot, out, cc, cxx, root, board, flags, objects, firmware, document, track, expected):
    """The IP code compiled without a guest base runs where live RAM holds it (ADR 0385)."""
    import copy
    import json
    doc = copy.deepcopy(document)
    # Stage 0 keeps only the stale image; the loaded IP is bound by its live bytes.
    doc["stages"][0]["images"] = doc["stages"][0]["images"][1:]
    doc["stages"][0]["roots"] = ["0x6004000"]
    doc["code"] = [{"source": "ip", "roots": ["0x100"]}]
    path = out / "dynamic.map.json"
    path.write_text(json.dumps(doc))
    track_file = out / "fixture.track"
    made = subprocess.run([aot, "--map", path, firmware, track_file], capture_output=True, timeout=15)
    if made.returncode:
        raise AssertionError(f"dynamic map refused: {made.stderr}")
    if b"sh2_w" not in made.stdout or f"case {0x6002100}u:".encode() in made.stdout:
        raise AssertionError("dynamic code carries a guest address")
    work = out / "dynamic"
    work.mkdir(exist_ok=True)
    (work / "program.c").write_bytes(made.stdout)
    exe = out / "dynamic.exe"
    subprocess.run([cc, *STRICT_C11, *flags, "-c", work / "program.c"], cwd=work, check=True, timeout=60)
    compiled = sorted([*work.glob("*.o"), *work.glob("*.obj")])
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "reset.cpp", root / "libs/media/src/sha256.cpp", *compiled,
                    *[o for o in objects if o.stem != "program"], "-o", exe], cwd=out, check=True, timeout=60)
    ran = subprocess.run([exe, firmware, "600000", track], text=True, capture_output=True, timeout=15)
    if ran.returncode or ran.stderr or ran.stdout != expected:
        raise AssertionError(f"dynamic code diverged: {ran.stdout} {ran.stderr}")
    # Without the code entry nothing owns the loaded IP: the same build must stop.
    del doc["code"]
    path.write_text(json.dumps(doc))
    (work / "program.c").write_bytes(subprocess.check_output([aot, "--map", path, firmware, track_file], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-c", work / "program.c"], cwd=work, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "reset.cpp", root / "libs/media/src/sha256.cpp", *compiled,
                    *[o for o in objects if o.stem != "program"], "-o", exe], cwd=out, check=True, timeout=60)
    ran = subprocess.run([exe, firmware, "600000", track], text=True, capture_output=True, timeout=15)
    if ran.stdout == expected:
        raise AssertionError("the dynamic case ran without dynamic code")


def isolated_derivation(aot, out, cc, cxx, root, board, flags, objects, firmware, document, track, expected):
    """The next program comes from an isolated firmware call, not from a run (ADR 0386)."""
    import copy
    import json
    track_bytes = (out / "fixture.track").read_bytes()
    sector = track_bytes[19*2048:20*2048]
    doc = copy.deepcopy(document)
    call = {"id": "next", "stage": 0, "entry": "0x1000",
            "registers": ["0x0", "0x0", "0x0", "0x0", "0x6004000", "0x1100", "0x2"] + ["0x0"] * 8 + ["0x6001000"],
            "sr": "0xf0", "gbr": "0x0", "inputs": [],
            "output": {"address": "0x6004000", "length": "0x800"},
            "budget": "0x100", "sha256": sha256(sector).hexdigest()}
    doc["derived"] = [call]
    doc["stages"][1]["images"][0]["segments"] = [{"source": "next", "offset": "0x0", "length": "0x800"}]
    path = out / "derived.map.json"
    work = out / "derived"
    work.mkdir(exist_ok=True)
    exe = out / "derived.exe"

    def build(*outputs):
        path.write_text(json.dumps(doc))
        made = subprocess.run([aot, "--map", path, firmware, out / "fixture.track", *outputs],
                              capture_output=True, timeout=15)
        if made.returncode:
            raise AssertionError(f"derived map refused: {made.stderr}")
        (work / "program.c").write_bytes(made.stdout)
        subprocess.run([cc, *STRICT_C11, *flags, "-c", work / "program.c"], cwd=work, check=True, timeout=60)
        compiled = sorted([*work.glob("*.o"), *work.glob("*.obj")])
        subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                        board / "reset.cpp", root / "libs/media/src/sha256.cpp", *compiled,
                        *[o for o in objects if o.stem != "program"], "-o", exe], cwd=out, check=True, timeout=60)
        return made.stderr

    if b"derivation next pending" not in build():
        raise AssertionError("the derived stage was not left pending")
    outputs = out / "derived.bin"
    ran = subprocess.run([exe, firmware, "600000", track, f"--derive={outputs}"], capture_output=True, timeout=15)
    if ran.returncode or outputs.read_bytes() != sector:
        raise AssertionError(f"isolated derivation failed: {ran.stderr}")
    if build(outputs):
        raise AssertionError("a supplied derivation left something pending")
    final = subprocess.run([exe, firmware, "600000", track], text=True, capture_output=True, timeout=15)
    if final.returncode or final.stdout != expected:
        raise AssertionError(f"derived program diverged: {final.stdout} {final.stderr}")
    # Isolation: memory nobody declared or wrote, a device, or the wrong digest refuse.
    for registers, why, message in (([5, "0x6008000"], "read of undeclared memory", "undeclared read"),
                                    ([5, "0x25fe0000"], "device access", "device read"),
                                    ([4, "0x100"], "write to the firmware", "firmware write")):
        doc["derived"] = [copy.deepcopy(call)]
        doc["derived"][0]["registers"][registers[0]] = registers[1]
        build()
        ran = subprocess.run([exe, firmware, "600000", track, f"--derive={outputs}"], capture_output=True, timeout=15)
        if ran.returncode != 2 or why.encode() not in ran.stderr or any(outputs.read_bytes()):
            raise AssertionError(f"{message} admitted: {ran.stderr}")
    # Declared words make the same memory readable.
    doc["derived"] = [copy.deepcopy(call)]
    doc["derived"][0]["registers"][5] = "0x6008000"
    doc["derived"][0]["inputs"] = [{"address": "0x6008000", "words": [
        "0x" + sector[0:4].hex().lstrip("0") or "0x0", "0x" + sector[4:8].hex().lstrip("0") or "0x0"]}]
    build()
    ran = subprocess.run([exe, firmware, "600000", track, f"--derive={outputs}"], capture_output=True, timeout=15)
    if ran.returncode or outputs.read_bytes() != sector:
        raise AssertionError(f"declared input words not readable: {ran.stderr}")


def rewritten_code(aot, out, cc, cxx, root, board, flags, objects, firmware, document, track):
    """Code that rewrites an instruction of its own runs both forms its map declares, and no other (ADR 0385)."""
    import copy
    import json
    h = lambda b: sha256(bytes(b)).hexdigest()
    # Calls a routine that counts in R3, turns its first instruction from NOP into RTS, calls it again.
    program = bytes.fromhex("082ab00d00092451b00a00092632482a000b0009").ljust(32, b"\0") + bytes.fromhex("000900097301000b0009")
    media = bytearray(track)
    media[0x400:0x480] = program + bytes(range(0x80 - len(program)))
    media[0x4c0:0x4c4] = bytes.fromhex("472b0009")  # JMP @R7
    doc = copy.deepcopy(document)
    doc["identity"]["disc"] = h(media)
    doc["sources"][0]["sha256"] = h(media[:2048])
    images = doc["stages"][0]["images"]
    images[0]["sha256"] = h(media[:2048])
    images.insert(1, {"base": "0x6003800", "sha256": h(media[0x4c0:0x4c4]),
                      "segments": [{"source": "ip", "offset": "0x4c0", "length": "0x4"}]})
    registers = ["0x0"] * 16
    registers[4:8] = ["0x6003020", "0xb", "0x6008000", "0x6003000"]
    doc["derived"] = [{"id": "count", "stage": 0, "entry": "0x6003800", "registers": registers, "sr": "0xf0", "gbr": "0x0",
                       "inputs": [{"address": "0x6003800", "source": "ip", "offset": "0x4c0", "length": "0x4"},
                                  {"address": "0x6003000", "source": "ip", "offset": "0x400", "length": "0x80"}],
                       "output": {"address": "0x6008000", "length": "0x4"}, "budget": "0x100",
                       "sha256": h((1).to_bytes(4, "big"))}]
    path, disc, work, outputs = out / "rewritten.map.json", out / "rewritten.track", out / "rewritten", out / "rewritten.bin"
    disc.write_bytes(media)
    work.mkdir(exist_ok=True)
    exe = out / "rewritten.exe"

    def make(code):
        doc["code"] = [code]
        path.write_text(json.dumps(doc))
        return subprocess.run([aot, "--map", path, firmware, disc], capture_output=True, timeout=15)

    def derive(code):
        made = make(code)
        if made.returncode:
            raise AssertionError(f"rewritten code refused: {made.stderr}")
        (work / "program.c").write_bytes(made.stdout)
        subprocess.run([cc, *STRICT_C11, *flags, "-c", work / "program.c"], cwd=work, check=True, timeout=60)
        subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include", board / "reset.cpp",
                        root / "libs/media/src/sha256.cpp", *sorted([*work.glob("*.o"), *work.glob("*.obj")]),
                        *[o for o in objects if o.stem != "program"], "-o", exe], cwd=out, check=True, timeout=60)
        return subprocess.run([exe, firmware, "600000", disc, f"--derive={outputs}"], capture_output=True, timeout=15)

    declared = {"source": "ip", "roots": ["0x400"], "variants": [{"offset": "0x420", "values": ["0xb"]}]}
    if derive({"source": "ip", "roots": ["0x400"]}).returncode != 2:
        raise AssertionError("a rewritten instruction ran undeclared")
    ran = derive(declared)
    if ran.returncode or outputs.read_bytes() != b"\0\0\0\1":
        raise AssertionError(f"rewritten code diverged: {ran.stderr}")
    for variants, why in (([{"offset": "0x430", "values": ["0xb"]}], "a variant of data"),
                          ([{"offset": "0x421", "values": ["0xb"]}], "an odd variant"),
                          ([{"offset": "0x420", "values": ["0xffff"]}], "a variant that is no instruction"),
                          ([{"offset": "0x420", "values": ["0xb", "0xb"]}], "a repeated value"),
                          ([{"offset": "0x420", "values": []}], "a variant without values"),
                          ([{"address": "0x420", "values": ["0xb"]}], "a variant by address")):
        if make({**declared, "variants": variants}).returncode != 2:
            raise AssertionError(f"{why} was admitted")


def wide_edges(aot, out, cc, cxx, root, board, flags, objects, firmware, document, track):
    """A comparison that the map calls a screen edge moves with the host's `sh2_side`, and nothing else does (ADR 0401)."""
    import copy
    import json
    h = lambda b: sha256(bytes(b)).hexdigest()
    # R4 is the edge, R5 and R7 places: @R6 = (R4 > R5) | (R4 > R7) << 1 | (R4 == 176) << 2.
    # Then @(4,R6) = (32 + 3) + R7 where the constant is added, @(8,R6) = R4 + R5 (ADR 0404)
    # and @(12,R6) = R4 - R5, an edge kept from a centre (ADR 0433). @(16,R6) = @(4,R6), an edge
    # that is loaded (ADR 0434).
    program = bytes.fromhex("3457" "0129" "3477" "0229" "322c" "212b" "6043" "88b0" "0229" "4208" "212b" "2612"
                            "e320" "7303" "337c" "1631" "6343" "335c" "1632" "6343" "3358" "1633" "5461" "1644" "000b" "0009")
    media = bytearray(track)
    media[0x400:0x480] = program + bytes(range(0x80 - len(program)))
    doc = copy.deepcopy(document)
    doc["identity"]["disc"] = h(media)
    doc["sources"][0]["sha256"] = h(media[:2048])
    images = doc["stages"][0]["images"]
    images[0]["sha256"] = h(media[:2048])
    media[0x4c0:0x4c4] = bytes.fromhex("402b0009")  # JMP @R0
    doc["identity"]["disc"] = h(media)
    doc["sources"][0]["sha256"] = images[0]["sha256"] = h(media[:2048])
    images.insert(1, {"base": "0x6003800", "sha256": h(media[0x4c0:0x4c4]), "segments": [{"source": "ip", "offset": "0x4c0", "length": "0x4"}]})
    registers = ["0x0"] * 16
    registers[0], registers[4:8] = "0x6003000", ["0x50", "0x60", "0x6008000", "0x60"]
    path, disc, work, outputs = out / "wide.map.json", out / "wide.track", out / "wide", out / "wide.bin"
    disc.write_bytes(media)
    work.mkdir(exist_ok=True)
    exe = out / "wide.exe"

    def make(code, expected=(0, 131, 176, 0xfffffff0, 131)):
        doc["code"] = [code]
        doc["derived"] = [{"id": "edge", "stage": 0, "entry": "0x6003800", "registers": registers, "sr": "0xf0", "gbr": "0x0",
                           "inputs": [{"address": "0x6003800", "source": "ip", "offset": "0x4c0", "length": "0x4"},
                                      {"address": "0x6003000", "source": "ip", "offset": "0x400", "length": "0x80"}],
                           "output": {"address": "0x6008000", "length": "0x14"}, "budget": "0x100", "sha256": h(words(expected))}]
        path.write_text(json.dumps(doc))
        return subprocess.run([aot, "--map", path, firmware, disc], capture_output=True, timeout=15)

    words = lambda v: b"".join(w.to_bytes(4, "big") for w in v)
    plain = {"source": "ip", "roots": ["0x400"]}
    edge = {**plain, "wide": [{"offset": "0x400", "register": "r4", "scale": "+1"}, {"offset": "0x41a", "register": "r3", "scale": "-2", "per": "8"},
                              {"offset": "0x422", "register": "r5", "scale": "+1"}, {"offset": "0x428", "register": "r3", "scale": "+1"},
                              {"offset": "0x42c", "register": "r4", "scale": "+1"}]}
    # 80 + 17 > 96 there, and still 80 at the second comparison. The sum keeps two for each of three started steps of eight; R5 is itself again after its own.
    for side, expected in ((0, (0, 131, 176, 0xfffffff0, 131)), (16, (0, 127, 192, 0, 143)), (17, (1, 125, 193, 1, 142))):
        made = make(edge, expected)
        if made.returncode or made.stdout.count(b"extern int32_t sh2_side;") != 1:
            raise AssertionError(f"a screen edge was refused: {made.stderr}")
        (work / "program.c").write_bytes(made.stdout)
        (work / "side.cpp").write_text(f'extern "C" int sh2_side; namespace {{ struct S {{ S() {{ sh2_side = {side}; }} }} s; }}\n')
        subprocess.run([cc, *STRICT_C11, *flags, "-c", work / "program.c"], cwd=work, check=True, timeout=60)
        subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include", board / "reset.cpp", work / "side.cpp",
                        root / "libs/media/src/sha256.cpp", *sorted([*work.glob("*.o"), *work.glob("*.obj")]),
                        *[o for o in objects if o.stem != "program"], "-o", exe], cwd=out, check=True, timeout=60)
        ran = subprocess.run([exe, firmware, "600000", disc, f"--derive={outputs}"], capture_output=True, timeout=15)
        if ran.returncode or outputs.read_bytes() != words(expected):
            raise AssertionError(f"side {side}: {outputs.read_bytes().hex()} {ran.stderr}")
    if b"sh2_side" in make(plain).stdout:
        raise AssertionError("a map without screen edges mentions them")
    good = edge["wide"][0]
    for bad, why in (({"offset": "0x401"}, "an odd offset"), ({"offset": "0x402"}, "an instruction that compares nothing"), ({"register": "r6"}, "a register the comparison does not read"),
                     ({"register": "r16"}, "a register that is none"), ({"register": "4"}, "a bare number"), ({"scale": "1"}, "a scale without sign"), ({"scale": "+0"}, "a scale of nothing"),
                     ({"scale": "+1048577"}, "a scale out of range"), ({"scale": "+01"}, "a scale with a leading zero"), ({"offset": "0x434"}, "data"), ({"per": "1"}, "a step of one dot"),
                     ({"per": "257"}, "a step out of range"), ({"per": "08"}, "a step with a leading zero")):
        if make({**plain, "wide": [{**good, **bad}]}).returncode != 2:
            raise AssertionError(f"{why} was admitted as a screen edge")
    if make({**plain, "wide": [{"offset": "0x418", "register": "r3", "scale": "+1"}]}).returncode != 2:
        raise AssertionError("a move was admitted as a screen edge")
    if make({**plain, "wide": [{"offset": "0x42c", "register": "r6", "scale": "+1"}]}).returncode != 2:
        raise AssertionError("the address of a load was admitted as a screen edge")
    for side, code in (("0x40", 0), ("0x0", 2), ("0x201", 2), ("64", 2)):
        doc["machine"] = {"region": "0x4", "side": side}
        made = make(edge)
        del doc["machine"]
        if made.returncode != code or (not code and b"sat_profile[]={4u,0u,0u,0u,64u,0u}" not in made.stdout):
            raise AssertionError(f"a limit of {side} dots beside the picture")
    if b"sat_room[]={0u,0u,0u,0u}" not in make(edge).stdout:
        raise AssertionError("a map without a room has one")
    room = {"layer": "1", "position": "0x6000010", "left": "0x200002", "right": "0x60ffffe"}
    for change, code in (({}, 0), ({"layer": "4"}, 2), ({"layer": 1}, 2), ({"left": "0x200001"}, 2), ({"right": "0x6100000"}, 2), ({"position": "0x10"}, 2), ({"top": "0x200000"}, 2)):
        doc["machine"] = {"region": "0x4", "room": {**room, **change}}
        made = make(edge)
        del doc["machine"]
        if made.returncode != code or (not code and b"sat_room[]={2u,100663312u,2097154u,101711870u}" not in made.stdout):
            raise AssertionError(f"a room with {change}")
    if make({**plain, "wide": [good, good]}).returncode != 2 or make({**plain, "wide": []}).returncode != 2:
        raise AssertionError("a repeated screen edge, or none, was admitted")


def product_build(cli, out, cc, cxx, root, firmware, disc, expected):
    """`segarecomp saturn build` makes the same program from every disc container (ADR 0389)."""
    import json
    import chd_test
    path = out / "derived.map.json"  # left by isolated_derivation: the next program is a derivation
    document = json.loads(path.read_text())
    document["derived"][0]["registers"][5] = "0x1100"
    document["derived"][0]["inputs"] = []
    document["machine"] = {"region": "0x4", "defer_slot_irq": True}
    path.write_text(json.dumps(document))
    iso, cue, chd = out / "build.iso", out / "build.cue", out / "build.CHD"
    iso.write_bytes(disc)
    cue.write_text('FILE "build.iso" BINARY\n TRACK 01 MODE1/2048\n INDEX 01 00:00:00\n')
    frames = [bytes(16) + bytes(disc[i:i + 2048]) + bytes(288) for i in range(0, len(disc), 2048)]
    # Two audio tracks, the first with a stored and the second with an implied gap. A CHD pads tracks to four frames and
    # keeps samples big-endian; the CUE has one file a track, which is how such discs are usually kept.
    import random
    noise = random.Random(3)
    songs = [noise.randbytes(2352 * 7), noise.randbytes(2352 * 5)]
    swap = lambda data: b"".join(data[i + 1:i + 2] + data[i:i + 1] for i in range(0, len(data), 2))
    cut = lambda data: [data[i:i + 2352] for i in range(0, len(data), 2352)]
    pad = lambda sectors: [*sectors, *[bytes(2352)] * (-len(sectors) % 4)]
    # Then a second data track of raw Mode 2 sectors, whose bytes are kept as they are.
    end = 150 + len(frames)
    bcd = lambda n: n // 10 * 16 + n % 10
    movie = b"".join(b"\0" + b"\xff" * 10 + b"\0" + bytes([bcd(fad // 4500), bcd(fad // 75 % 60), bcd(fad % 75), 2])
                     + noise.randbytes(2336) for fad in range(end + 19, end + 23))
    stored = (pad(frames) + pad([bytes(2352)] * 2 + cut(swap(songs[0]))) + pad(cut(swap(songs[1])))
              + pad([bytes(2352)] * 2 + cut(movie)))
    hunks = -(-len(stored) // chd_test.HUNK_FRAMES)
    chd.write_bytes(chd_test.image(stored, ["cdlz", *["cdzl", "stored", "verbatim"] * hunks][:hunks], length=len(frames), extra=[
        "TRACK:2 TYPE:AUDIO SUBTYPE:NONE FRAMES:9 PREGAP:2 PGTYPE:VAUDIO PGSUB:NONE POSTGAP:0",
        "TRACK:3 TYPE:AUDIO SUBTYPE:NONE FRAMES:5 PREGAP:3 PGTYPE:AUDIO PGSUB:NONE POSTGAP:0",
        "TRACK:4 TYPE:MODE2_RAW SUBTYPE:NONE FRAMES:6 PREGAP:2 PGTYPE:VMODE2_RAW PGSUB:NONE POSTGAP:0"])[0])
    (out / "build2.bin").write_bytes(bytes(2352 * 2) + songs[0])
    (out / "build3.bin").write_bytes(songs[1])
    (out / "build4.bin").write_bytes(bytes(2352 * 2) + movie)
    cue.write_text('FILE "build.iso" BINARY\n TRACK 01 MODE1/2048\n INDEX 01 00:00:00\n'
                   'FILE "build2.bin" BINARY\n TRACK 02 AUDIO\n INDEX 00 00:00:00\n INDEX 01 00:00:02\n'
                   'FILE "build3.bin" BINARY\n TRACK 03 AUDIO\n PREGAP 00:00:03\n INDEX 01 00:00:00\n'
                   'FILE "build4.bin" BINARY\n TRACK 04 MODE2/2352\n INDEX 00 00:00:00\n INDEX 01 00:00:02\n')
    numbers = [0x31414453, 4, end + 23, 150, 150, 0, end, end + 2, 0, end + 9, end + 12, 7,
               end + 17, end + 19, 0x80000000 + 12]
    audio = b"".join(n.to_bytes(4, "little") for n in numbers).ljust(2352, b"\0") + b"".join(songs) + movie
    digest = sha256(disc).hexdigest()
    for source in (iso, cue, chd):
        told = json.loads(subprocess.check_output([cli, "saturn", "identify", "--disc", source], timeout=30))
        if told["disc"] != digest or told["platform"] != "saturn":
            raise AssertionError(f"{source.suffix}: wrong identity {told}")
        work = out / ("built" + source.suffix)
        command = [cli, "saturn", "build", "--disc", source, "--firmware", firmware, "--map", path, "--output", work,
                   "--runtime-dir", root, "--cc", cc, "--cxx", cxx, "--cache-dir", out / "saturn-objects", "--optimize", "0"]
        built = subprocess.run(command, capture_output=True, text=True, timeout=300)
        if built.returncode or not built.stdout.endswith("@result ok\n"):
            raise AssertionError(f"build refused: {built.stdout} {built.stderr} {(work / 'build.log').read_text()}")
        program = work / ("program.exe" if os.name == "nt" else "program")
        said = json.loads(subprocess.check_output([program, "--describe"], timeout=15))
        if (said["disc"], said["firmware"], said["viewer"]) != (digest, sha256(firmware.read_bytes()).hexdigest(), False):
            raise AssertionError(f"program describes another build: {said}")
        ran = subprocess.run([program, firmware, "600000", work / "disc.track"], text=True, capture_output=True, timeout=15)
        if ran.returncode or ran.stdout != expected:
            raise AssertionError(f"built program diverged: {ran.stdout} {ran.stderr}")
        tracks = work / "disc.audio"
        if tracks.exists() != (source != iso) or (tracks.exists() and tracks.read_bytes() != audio):
            raise AssertionError(f"{source.suffix}: wrong later tracks")
        kept = ["disc.audio"] if source != iso else []
        if sorted(p.name for p in work.iterdir()) != sorted([program.name, "build.log", "cc-version.txt", "disc.track", "status.json", *kept]):
            raise AssertionError(f"build left {sorted(p.name for p in work.iterdir())}")
    tracks.write_bytes(audio[:-1])
    if subprocess.run([program, firmware, "600000", work / "disc.track"], capture_output=True, timeout=15).returncode != 2:
        raise AssertionError("damaged audio tracks accepted")
    tracks.write_bytes(audio)
    # A new save starts formatted and is read back.
    save = out / "build.save"
    for _ in range(2):
        subprocess.run([program, firmware, "600000", work / "disc.track", f"--backup={save}"], capture_output=True, check=True, timeout=15)
        if save.read_bytes()[68:84] != b"BackUpRam Format":
            raise AssertionError("new backup RAM is not formatted")

    def refused(change, why, text):
        arguments = [str(a) for a in command]
        change(arguments)
        bad = subprocess.run(arguments, capture_output=True, text=True, timeout=300)
        if bad.returncode != 3 or text not in bad.stdout:
            raise AssertionError(f"{why}: {bad.returncode} {bad.stdout}")

    def put(option, value):
        return lambda arguments: arguments.__setitem__(arguments.index(option) + 1, str(value))
    other = bytearray(disc)
    other[-1] ^= 1
    (out / "other.iso").write_bytes(other)
    (out / "other.bin").write_bytes(bytes(524288))
    (out / "bad.map.json").write_text("{}")
    refused(put("--disc", out / "other.iso"), "another disc built", "another disc")
    refused(put("--firmware", out / "other.bin"), "another firmware built", "another firmware")
    refused(put("--map", out / "bad.map.json"), "invalid map built", "map was refused")
    refused(put("--disc", work / "disc.track"), "an output was read as input", "among the build's outputs")
    refused(put("--disc", firmware), "a firmware image was read as a disc", ".chd, .cue or .iso")

    def with_mod(work, extra):
        arguments = [*(str(a) for a in command), *map(str, extra)]
        arguments[arguments.index("--disc") + 1], arguments[arguments.index("--output") + 1] = str(iso), str(work)
        return subprocess.run(arguments, capture_output=True, text=True, timeout=600)
    mods(cli, out, root, firmware, disc, with_mod)
    mod_set(cli, out, firmware, disc, path, with_mod)
    disc_set(cli, out, root, firmware, disc, path, with_mod)


def without_map(cli, out, cc, cxx, root, firmware, disc, expected):
    """A disc nobody made a map for builds from a profile of its firmware alone, in both modes (ADR 0424)."""
    import json
    import re
    import shutil
    runtime = out / "runtime"   # the product's sources with the profile of the authored firmware
    for part in ("platforms/saturn", "platforms/sdk", "libs"):
        shutil.copytree(root / part, runtime / part)
    profiles = runtime / "platforms/saturn/firmware"
    shutil.rmtree(profiles)
    profiles.mkdir()
    rom = firmware.read_bytes()
    profile = {
        "format": "segarecomp-recompilation-map", "schema": 1, "platform": "saturn",
        "identity": {"disc": "0" * 64, "firmware": sha256(rom).hexdigest()},
        "provenance": {"tool": "saturn_guest", "tool_version": "1", "human_reviewed": True, "evidence": "static-proven"},
        "sources": [{"id": "firmware", "kind": "firmware", "size": "0x80000", "sha256": sha256(rom).hexdigest()}],
        "stages": [{"images": [], "roots": ["0x200"]}], "machine": {"region": "0x4", "defer_slot_irq": True}}
    (profiles / "authored.map.json").write_text(json.dumps(profile))
    disc = bytearray(disc)
    disc[0x40:0x4a] = b"JTU       "
    image = out / "mapless.iso"
    image.write_bytes(disc)
    high = bytearray(1048576)
    high[0x2000:0x2800] = disc[:2048]
    high[0x4000:0x4800] = disc[19*2048:20*2048]
    expected = re.sub(r"high=[0-9a-f]{64}", "high=" + sha256(high).hexdigest(), expected)

    def build(work, *extra, source=image):
        return subprocess.run([cli, "saturn", "build", "--disc", source, "--firmware", firmware, "--output", out / work, "--runtime-dir", runtime,
                               "--cc", cc, "--cxx", cxx, "--cache-dir", out / "saturn-objects", "--optimize", "0", *extra],
                              capture_output=True, text=True, timeout=300)

    maps = []
    for mode in ("optimized", "compatibility", None):
        work = out / f"mapless-{mode}"
        built = build(work, *(["--mode", mode] if mode else []))
        if built.returncode:
            raise AssertionError(f"build without a map refused: {built.stdout} {built.stderr} {(work / 'build.log').read_text()}")
        status = json.loads((work / "status.json").read_text())
        if (status["map_origin"], status["mode"]) != ("automatic", mode or "compatibility"):
            raise AssertionError(f"wrong build record {status}")
        maps.append((work / "automatic.map.json").read_bytes())
        program = work / ("program.exe" if os.name == "nt" else "program")
        ran = subprocess.run([program, firmware, "600000", work / "disc.track"], text=True, capture_output=True, timeout=15)
        if ran.returncode or ran.stdout != expected:
            raise AssertionError(f"{mode} without a map diverged: {ran.stdout} {ran.stderr}\n{expected}")
    if len(set(maps)) != 1:
        raise AssertionError("the automatic map is not deterministic")

    # A program the disc only holds scrambled. The build runs the disc, meets it, and compiles it; without that run the
    # program stops there, and what it leaves behind serves the next build as well.
    loader = bytes.fromhex("d106d207d307d408" "6016204a2202720443108bf9" "d505452b00090009"
                           "06004040" "26010000" "00000020" "5a5aa5a5" "06010000")
    hidden = bytes.fromhex("d102e25a2122affe" "00090009" "06020000") + bytes(k * 7 + 3 & 255 for k in range(112))
    scrambled = b"".join((int.from_bytes(hidden[k:k + 4], "big") ^ 0x5a5aa5a5).to_bytes(4, "big") for k in range(0, 128, 4))
    packed = bytearray(disc)
    packed[19*2048:20*2048] = (loader.ljust(64, b"\0") + scrambled).ljust(2048, b"\0")
    entry = packed.index(b"BOOT.BIN;1", 18*2048) - 33   # its size, in both byte orders
    packed[entry + 10:entry + 18] = (2048).to_bytes(4, "little") + (2048).to_bytes(4, "big")
    (out / "packed.iso").write_bytes(packed)
    high[0x2000:0x2800] = packed[:2048]
    high[0x4000:0x4800] = packed[19*2048:20*2048]
    high[0x10000:0x10080] = hidden
    high[0x20003] = 0x5a
    met = out / "met"
    for work, extra, found, works in (("packed", [], 1, True), ("packed-blind", ["--explore", "0"], 0, False),
                                      ("packed-met", ["--explore", "0", "--found", met], 1, True)):
        built = build(work, *extra, source=out / "packed.iso")
        if built.returncode or json.loads((out / work / "status.json").read_text())["found"] != found:
            raise AssertionError(f"{work}: {built.stdout} {(out / work / 'build.log').read_text()}")
        program = out / work / ("program.exe" if os.name == "nt" else "program")
        ran = subprocess.run([program, firmware, "600000", out / work / "disc.track", f"--found={met}"], text=True, capture_output=True, timeout=60)
        if (ran.returncode == 0, "high=" + sha256(high).hexdigest() in ran.stdout) != (works, works) or len(list(met.glob("*.found"))) != (work != "packed"):
            raise AssertionError(f"{work}: {ran.stdout} {ran.stderr}")

    def refused(text, change):
        other = bytearray(disc)
        change(other)
        (out / "refused.iso").write_bytes(other)
        bad = build("mapless-refused", source=out / "refused.iso")
        if bad.returncode != 3 or text not in bad.stdout:
            raise AssertionError(f"expected '{text}': {bad.returncode} {bad.stdout}")
    refused("another area", lambda d: d.__setitem__(slice(0x40, 0x4a), b"E         "))
    refused("names no program", lambda d: d.__setitem__(slice(0xf0, 0xf4), bytes(4)))
    refused("file system", lambda d: d.__setitem__(16 * 2048 + 1, 0))
    (profiles / "authored.map.json").unlink()
    refused("this BIOS version", lambda d: None)


def mods(cli, out, root, firmware, disc, build):
    """The SDK's examples become programs that run them: scripts and native code alike (ADR 0403)."""
    import json
    import shutil
    seen = []
    for kind, example in (("luau", "gameplay"), ("native", "gameplay-native")):
        project, package = out / f"mod-{kind}", out / f"{kind}.segapatch"
        shutil.copytree(Path(root) / "platforms/saturn/sdk/examples" / example, project)
        text = (project / "mod.toml").read_text()
        (project / "mod.toml").write_text(text.replace("1" * 64, sha256(disc).hexdigest()).replace("2" * 64, sha256(firmware.read_bytes()).hexdigest()))
        packed = subprocess.run([cli, "mod", "pack", project, "--out", package], capture_output=True, text=True, timeout=60)
        if packed.returncode:
            raise AssertionError(f"{kind}: the package was refused: {packed.stdout}")
        identity = json.loads(packed.stdout)["package_identity"]
        if build(out / f"built-{kind}", ["--mod-package", package, "--mod-identity", "0" * 64]).returncode == 0:
            raise AssertionError(f"{kind}: a package nobody approved was built")
        work = out / f"built-{kind}"
        built = build(work, ["--mod-package", package, "--mod-identity", identity])
        if built.returncode:
            raise AssertionError(f"{kind}: {built.stdout} {(work / 'build.log').read_text()}")
        if json.loads((work / "status.json").read_text())["mod"]["package_identity"] != identity or not (work / "disc.images").exists():
            raise AssertionError(f"{kind}: the build does not say what it holds")
        program = work / ("program.exe" if os.name == "nt" else "program")
        run = lambda *extra: subprocess.run([program, firmware, "900000000", work / "disc.track", *extra], text=True, capture_output=True, timeout=60)
        state = out / f"{kind}.state"
        first = run("--fields=6", f"--save-state=3:{state}")
        if first.returncode or "read 5a000201" not in first.stderr or '"faulted":false' not in first.stderr or '"writes":6' not in first.stderr:
            raise AssertionError(f"{kind}: the mod did not run: {first}")
        again = run("--fields=6", f"--load-state={state}")
        if again.stdout != first.stdout:   # its count came back with the state
            raise AssertionError(f"{kind}: another end after a state: {first.stdout} {again.stdout}")
        seen.append(first.stdout)
        (work / "disc.images").write_bytes(b"SIM1")
        if run("--fields=2").returncode != 2:
            raise AssertionError(f"{kind}: damaged images were accepted")
    if seen[0] != seen[1]:
        raise AssertionError(f"the same mod in Luau and C11 ends differently: {seen}")


def mod_set(cli, out, firmware, disc, path, make):
    """Several mods in one program: any number that edit files of the disc, and one that runs (ADR 0435)."""
    import json
    record = disc.index(b"BOOT.BIN;1", 18 * 2048) - 33
    start, size = (int.from_bytes(disc[record + at:record + at + 4], "little") for at in (2, 10))
    file = disc[start * 2048:start * 2048 + size]
    document = json.loads(path.read_text())   # with the code from the disc: the derivation has it from the firmware, which no mod edits
    del document["derived"]
    document["stages"][1]["images"][0]["segments"] = [{"source": "boot", "offset": "0x0", "length": "0x8"}, {"zero": "0x7f8"}]
    (out / "set.map.json").write_text(json.dumps(document))
    build = lambda work, packages: make(work, [*packages, "--map", out / "set.map.json"])

    def pack(name, at, length, new, original=None, extra=""):
        project, package = out / f"set-{name}", out / f"set-{name}.segapatch"
        (project / "disc").mkdir(parents=True, exist_ok=True)
        (project / "disc/new.bin").write_bytes(new)
        (project / "mod.toml").write_text(f"""[mod]
id = "{name}"
version = "1.0.0"
name = "{name}"
license = "CC0-1.0"
{extra}[target]
platform = "saturn"
disc_identity = "{sha256(disc).hexdigest()}"
[bios]
requirement = "digest"
sha256s = ["{sha256(firmware.read_bytes()).hexdigest()}"]
[[source]]
kind = "disc-extent-edit"
path = "disc/new.bin"
target = 0
iso_file = "/BOOT.BIN;1"
start = {at}
original_sha256 = "{original or sha256(file[at:at + length]).hexdigest()}"
""")
        told = subprocess.run([cli, "mod", "pack", project, "--out", package], capture_output=True, text=True, timeout=60)
        if told.returncode:
            raise AssertionError(f"{name}: {told.stdout} {told.stderr}")
        return ["--mod-package", package, "--mod-identity", json.loads(told.stdout)["package_identity"]]

    script = out / "luau.segapatch"
    runs = ["--mod-package", script, "--mod-identity", json.loads(subprocess.check_output([cli, "mod", "inspect", "--json", script], timeout=60))["package_identity"]]
    native = out / "native.segapatch"
    runs_too = ["--mod-package", native, "--mod-identity", json.loads(subprocess.check_output([cli, "mod", "inspect", "--json", native], timeout=60))["package_identity"]]
    first, second = pack("first", 3, 1, b"\x05"), pack("second", 6, 2, b"\xe2\0")
    wanted = bytearray(disc)
    wanted[start * 2048 + 3], wanted[start * 2048 + 6:start * 2048 + 8] = 5, b"\xe2\0"   # an immediate, and the instruction behind the last
    ends = {}
    for name, packages in (("alone", first + second), ("runs", first + runs + second)):
        work = out / f"built-set-{name}"
        built = build(work, packages)
        if built.returncode:
            raise AssertionError(f"{name}: {built.stdout} {(work / 'build.log').read_text()}")
        status = json.loads((work / "status.json").read_text())
        if status["disc"] != sha256(disc).hexdigest() or [m["package_identity"] for m in status["mods"]] != packages[3::4] or ("mod" in status) != (name == "runs"):
            raise AssertionError(f"{name}: the build does not say what it holds: {status}")
        if (work / "disc.track").read_bytes() != wanted:
            raise AssertionError(f"{name}: another disc than the mods describe")
        program = work / ("program.exe" if os.name == "nt" else "program")
        ran = subprocess.run([program, firmware, "900000000", work / "disc.track", "--fields=6"], text=True, capture_output=True, timeout=60)
        if ran.returncode or ("read 5a000201" in ran.stderr) != (name == "runs"):
            raise AssertionError(f"{name}: {ran}")
        ends[name] = ran.stdout
        (work / "disc.track").write_bytes(disc)
        if subprocess.run([program, firmware, "900000000", work / "disc.track", "--fields=2"], capture_output=True, timeout=60).returncode != 2:
            raise AssertionError(f"{name}: the program took the disc without its edits")
    plain = subprocess.run([out / "built.iso" / program.name, firmware, "900000000", out / "built.iso/disc.track", "--fields=6"], text=True, capture_output=True, timeout=60)
    if plain.returncode or plain.stdout == ends["alone"]:
        raise AssertionError("the edits never reached the game's memory")
    clash, needy = pack("clash", 2, 2, b"\x71\6"), pack("needy", 6, 2, b"\xe2\0", extra='[[dependency]]\nid = "absent"\n')
    for why, packages, text in (("two that run", runs + runs_too, "E_SET_RUNTIME"), ("edits of one place", first + clash, "E_SET_EDIT_OVERLAP"),
                                ("one package twice", first + first, "E_"), ("a mod that is missing", needy, "E_"),
                                ("another original", pack("wrong", 6, 2, b"\xe2\0", "0" * 64), "E_")):
        bad = build(out / "set-refused", packages)
        if bad.returncode != 3 or "stage=mod" not in bad.stdout or text not in bad.stdout:
            raise AssertionError(f"{why}: {bad.returncode} {bad.stdout}")


def disc_set(cli, out, root, firmware, disc, map_path, build):
    """One program of a game on two discs: a mod puts the other one in, and a state knows its disc (ADR 0433)."""
    import json
    second = bytearray(disc)
    second[0x38:0x40] = b"CD-2/2  "   # in the system area, which the console copies to its memory
    other = out / "second.iso"
    other.write_bytes(second)
    document = json.loads(map_path.read_text())
    document["identity"]["discs"] = [{"sha256": sha256(second).hexdigest()}]
    document["sources"].append({"id": "ip2", "disc": 2, "kind": "system-area", "size": "0x800", "sha256": sha256(second[:2048]).hexdigest()})
    document.setdefault("code", []).append({"source": "ip2", "roots": ["0x100"]})
    both = out / "both.map.json"

    def made(doc, *extra):
        both.write_text(json.dumps(doc))
        return build(out / "built-set", ["--map", both, *extra])

    def refused(text, change, *extra):
        doc = json.loads(json.dumps(document))
        change(doc)
        bad = made(doc, *extra)
        if bad.returncode != 3 or text not in bad.stdout:
            raise AssertionError(f"expected '{text}': {bad.returncode} {bad.stdout}")
    refused("needs all of them", lambda d: None)
    refused("first disc alone", lambda d: (d["identity"].pop("discs"), d["sources"].pop(), d["code"].pop()), "--disc", other)
    refused("in its order", lambda d: None, "--disc", out / "other.iso")
    refused("of no further disc", lambda d: d["sources"][-1].update(disc=3), "--disc", other)
    refused("listed twice", lambda d: d["identity"]["discs"].append(d["identity"]["discs"][0]), "--disc", other)

    project, package = out / "mod-discs", out / "discs.segapatch"
    (project / "scripts").mkdir(parents=True)
    (project / "mod.toml").write_text(f"""[mod]
id = "discs"
version = "1.0.0"
name = "discs"
license = "CC0-1.0"
[target]
platform = "saturn"
disc_identity = "{sha256(disc).hexdigest()}"
[bios]
requirement = "digest"
sha256s = ["{sha256(firmware.read_bytes()).hexdigest()}"]
[capabilities]
required = ["disc.change", "host.log"]
[[source]]
kind = "luau-source"
path = "scripts/main.luau"
""")
    (project / "scripts/main.luau").write_text("""function reset()
    sega.log("disc " .. sega.disc.number() .. " of " .. sega.disc.count())
end
function frame_end(frame)
    if frame == 2 and sega.disc.number() == 1 then
        sega.disc.change(2)
    end
end
""")
    packed = json.loads(subprocess.check_output([cli, "mod", "pack", project, "--out", package], timeout=60))
    built = made(document, "--disc", other, "--mod-package", package, "--mod-identity", packed["package_identity"])
    work = out / "built-set"
    if built.returncode or (work / "disc2.track").read_bytes() != second:
        raise AssertionError(f"two discs: {built.stdout} {(work / 'build.log').read_text()}")
    program = work / ("program.exe" if os.name == "nt" else "program")
    run = lambda *extra: subprocess.run([program, firmware, "900000000", work / "disc.track", *extra], text=True, capture_output=True, timeout=60)
    state = [out / f"set{n}.state" for n in (1, 2)]
    first = run("--fields=9", f"--save-state=1:{state[0]}")
    lines = [line for line in first.stderr.splitlines() if "disc" in line]
    if first.returncode or lines[:3] != ["disc 1 of 2", "saturn-reset: disc 2 is in the drive", "disc 2 of 2"]:
        raise AssertionError(f"the disc was not changed: {first}")
    if run("--fields=9", f"--save-state=6:{state[1]}").stdout != first.stdout:
        raise AssertionError("another end with the same discs")
    # The second disc's own header is in the guest's memory, as after a start with that disc.
    started = run("--fields=6", "--disc=2")
    memory = lambda text: text[text.index("high="):text.index("high=") + 69]
    if started.returncode or "disc 2 of 2" not in started.stderr or memory(started.stdout) != memory(first.stdout):
        raise AssertionError(f"another memory: {started} {first}")
    if run("--fields=9", f"--load-state={state[0]}").stdout != first.stdout:
        raise AssertionError("a state of the first disc ends differently")
    if memory(run("--fields=6", f"--load-state={state[1]}").stdout) != memory(first.stdout):
        raise AssertionError("a state of the second disc did not bring it back")
    (work / "disc2.track").write_bytes(disc)
    missing = run("--fields=9")
    if missing.returncode != 2 or "cannot be put in" not in missing.stderr or run("--fields=6", f"--load-state={state[1]}").returncode != 2:
        raise AssertionError(f"another second disc was accepted: {missing}")


def waiting_pair(cached):
    """Both SH-2s, forever waiting for each other: the master polls a word of RAM, the slave its timer
    status, and each does some work before it answers. Every wait has another length."""
    words, literals, labels, jumps = [], [], {}, []

    def load(n, value):
        literals.append((len(words), value))
        words.append(0xd000 | n << 8)

    def branch(op, label):
        jumps.append((len(words), op, label))
        words.append(0)

    base = 0x06000100 if cached else 0x26000100
    if cached:  # CCR: purge, then enable
        load(1, 0xfffffe92)
        words.extend([0xe011, 0x2100])
    load(1, 0xffffffe0)
    words.extend([0x6112, 0x4118, 0x4118, 0x4100])  # MOV.L @R1,R1; SHLL8 twice; SHLL: T = BCR1 bit 15, set on the slave
    branch(0x8900, "slave")  # BT
    # Master.
    load(1, 0x2010001f)
    words.extend([0xe002, 0x2100])  # SSHON
    load(8, base)
    load(9, base + 16 | 0x20000000)  # the answer comes from outside this cache
    load(10, 0x21000000)
    words.extend([0xe400, 0x2842, 0x2942])  # R4 = 0, both words 0
    labels["round"] = len(words)
    words.extend([0x7401, 0x2842, 0x2a41])  # ADD #1,R4; MOV.L R4,@R8; MOV.W R4,@R10 (slave FTI)
    labels["poll"] = len(words)
    words.extend([0x6092, 0x3040])  # MOV.L @R9,R0; CMP/EQ R4,R0
    branch(0x8b00, "poll")
    words.extend([0x6043, 0xc91f, 0x7001])  # R0 = (R4 & 31) + 1
    labels["work"] = len(words)
    words.extend([0x4010])  # DT R0
    branch(0x8b00, "work")
    branch(0xa000, "round")
    words.append(0x0009)
    labels["slave"] = len(words)
    load(8, base)
    load(9, base + 16)
    load(10, 0xfffffe11)
    labels["flag"] = len(words)
    words.extend([0x60a0, 0xc880])  # MOV.B @R10,R0; TST #128,R0
    branch(0x8900, "flag")
    words.extend([0xe000, 0x2a00])  # clear the capture flag
    if cached:  # what the master wrote is behind this cache: read it uncached
        load(8, base | 0x20000000)
    words.extend([0x6482, 0x6043, 0xc90f, 0x7003])
    labels["think"] = len(words)
    words.append(0x4010)
    branch(0x8b00, "think")
    words.append(0x2942)  # answer
    branch(0xa000, "flag")
    words.append(0x0009)
    for pos, op, label in jumps:
        words[pos] = op | (labels[label] - pos - 2) & (0xfff if op == 0xa000 else 0xff)
    return finish(words, literals)[0]


def handover():
    """The master empties a list, tells the slave, puts one entry in and tells it again; the slave must have seen the empty list between."""
    words, literals, labels, jumps = [], [], {}, []

    def load(reg, value):
        literals.append((len(words), value))
        words.append(0xd000 | reg << 8)

    def branch(op, label):
        jumps.append((len(words), op, label))
        words.append(0)

    load(1, 0xffffffe0)
    words.extend([0x6112, 0x4118, 0x4118, 0x4100])  # T = BCR1 bit 15, set on the slave
    branch(0x8900, "slave")  # BT
    load(1, 0x2010001f)
    words.extend([0xe002, 0x2100])  # SSHON
    load(8, 0x26000100)  # the length of the list
    load(9, 0x26000110)  # entries done
    load(10, 0x21000000)
    words.extend([0xe500, 0xe601, 0x2862, 0x2952])  # R5 = 0, R6 = 1: one entry, none done
    load(0, 20000)
    labels["settle"] = len(words)
    words.append(0x4010)  # DT R0
    branch(0x8b00, "settle")
    labels["round"] = len(words)
    words.extend([0x6792, 0x2852, 0x2a51, 0xe028])  # R7 = done; empty the list; MOV.W R5,@R10; R0 = 40
    labels["prepare"] = len(words)
    words.append(0x4010)
    branch(0x8b00, "prepare")
    words.extend([0x2862, 0x2a51])  # one entry again
    labels["poll"] = len(words)
    words.extend([0x6092, 0x3070])  # MOV.L @R9,R0; CMP/EQ R7,R0
    branch(0x8900, "poll")
    branch(0xa000, "round")
    words.append(0x0009)
    labels["slave"] = len(words)
    load(8, 0x26000100)
    load(9, 0x26000110)
    load(10, 0xfffffe11)
    words.append(0xeb01)  # R11 = 1, the length last seen
    labels["flag"] = len(words)
    words.extend([0x60a0, 0xc880])  # MOV.B @R10,R0; TST #128,R0
    branch(0x8900, "flag")
    words.extend([0xe000, 0x2a00, 0x6482, 0x3b43])  # clear it; R4 = length; CMP/GE R4,R11
    branch(0x8900, "seen")  # not longer than before
    words.extend([0x6092, 0x7001, 0x2902])  # one more done
    labels["seen"] = len(words)
    words.append(0x6b43)  # MOV R4,R11
    branch(0xa000, "flag")
    words.append(0x0009)
    for pos, op, label in jumps:
        words[pos] = op | (labels[label] - pos - 2) & (0xfff if op == 0xa000 else 0xff)
    return finish(words, literals)[0]


def schedulers(aot, out, cc, cxx, root, board, flags, objects):
    """The inner loop of the scheduler ends every field exactly where the reference does (ADR 0391)."""
    for case in range(3):
        cached = case == 1
        work = out / f"schedulers-{case}"
        work.mkdir()
        rom = bytearray(524288)
        rom[:16] = bytes.fromhex("20000200 06100000") * 2
        # MOV.L target,R1 / JMP @R1 / NOP: the cacheable view of the program, or the other one.
        rom[512:524] = bytes.fromhex("d101 412b 0009 0009") + (0x300 if cached else 0x20000300).to_bytes(4, "big")
        code = handover() if case == 2 else waiting_pair(cached)
        rom[0x300:0x300 + len(code)] = code
        guest, program, exe = work / "rom.bin", work / "program.c", work / "reset.exe"
        guest.write_bytes(rom)
        program.write_bytes(subprocess.check_output([aot, "--firmware", guest, sha256(rom).hexdigest(), "300" if cached else "20000300"], timeout=15))
        subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=work, check=True, timeout=60)
        subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include", board / "reset.cpp",
                        root / "libs/media/src/sha256.cpp", *(work / o.name if o.stem == "program" else o for o in objects),
                        "-o", exe], cwd=work, check=True, timeout=60)
        seen = set()
        for fields in (1, 2, 5):
            ends = [subprocess.run([exe, guest, f"--fields={fields}", *extra], text=True, capture_output=True, timeout=60)
                    for extra in (["--lockstep"], ["--reference"])]
            if any(e.returncode or e.stderr for e in ends) or ends[0].stdout != ends[1].stdout:
                raise AssertionError(f"the schedulers differ after {fields} fields: {ends}")
            seen.add(ends[0].stdout.split("high=")[1])
            if case == 2:  # also when one may run ahead of the other
                quick = subprocess.run([exe, guest, f"--fields={fields}"], text=True, capture_output=True, timeout=60)
                if quick.returncode or quick.stderr:
                    raise AssertionError(quick)
                seen.add((fields, quick.stdout.split("high=")[1].split()[0]))
        if len(seen) != 3 * (1 + (case == 2)) or len({x[1] for x in seen if isinstance(x, tuple)}) not in (0, 3):
            raise AssertionError("the pair of processors stopped working")


def sound_beside(sound, aot, out, cc, cxx, root, board, flags, objects):
    """A sound CPU keeps its speed beside an SH-2 that runs ahead of it (ADR 0412): the count it reaches meanwhile is the reference's."""
    work = out / "sound-beside"
    work.mkdir()
    image68k = bytearray(524288)
    image68k[:8] = bytes.fromhex("0007fffc 00000400")
    image68k[0x400:0x406] = bytes.fromhex("52b8 1000 60fa")  # ADDQ.L #1,$1000 / BRA back
    words, literals = [], []

    def load(reg, value):
        literals.append((len(words), value))
        words.append(0xd000 | reg << 8)

    for address in (0, 4, 0x400, 0x404, 0x1000):
        load(1, 0x25a00000 + address)
        load(0, int.from_bytes(image68k[address:address + 4], "big"))
        words.append(0x2102)  # MOV.L R0,@R1
    load(1, 0x2010001f)
    words.extend([0xe006, 0x2100])  # SNDON
    load(1, 0x26000200)
    load(0, 60000)
    words.extend([0x2102, 0x4010, 0x8bfc])  # MOV.L R0,@R1 / DT R0 / BF back
    load(2, 0x25a01000)
    words.extend([0x6022, 0x4019, 0x2102, 0xaffe, 0x0009])  # MOV.L @R2,R0 / SHLR8 R0 / MOV.L R0,@R1 / BRA itself
    rom = bytearray(524288)
    rom[:16] = bytes.fromhex("20000200 06100000") * 2
    code = finish(words, literals)[0]
    rom[512:512 + len(code)] = code
    guest, program, tone, unit, exe = (work / n for n in ("rom.bin", "program.c", "tone.bin", "tone.c", "reset.exe"))
    guest.write_bytes(rom)
    tone.write_bytes(image68k)
    program.write_bytes(subprocess.check_output([aot, "--firmware", guest, sha256(rom).hexdigest()], timeout=15))
    unit.write_bytes(subprocess.check_output([sound, tone], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-I", root / "libs/cpu/m68k/include", "-c", program, unit], cwd=work, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", "-DSATURN_SOUND_PROGRAM", *flags, "-I", root / "libs/media/include", board / "reset.cpp",
                    root / "libs/media/src/sha256.cpp", *(work / o.name if o.stem == "program" else o for o in objects),
                    *work.glob("tone.o"), *work.glob("tone.obj"), "-o", exe], cwd=work, check=True, timeout=60)
    ends = []
    for extra in ([], ["--lockstep"], ["--reference"]):
        end = subprocess.run([exe, guest, "--fields=8", *extra], text=True, capture_output=True, timeout=120)
        if end.returncode or end.stderr:
            raise AssertionError(end)
        ends.append(end.stdout.split("high=")[1].split()[0])
    if len(set(ends)) != 1:
        raise AssertionError(f"the sound CPU's speed depends on the SH-2s: {ends}")


def run(out, cc, cxx, aot, root, media, sound, cli=None):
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
    sources = [board / (name + ".c") for name in ("machine", "cache", "chip", "cd", "smpc", "scu", "video", "headless", "derive", "synth", "state")]
    subprocess.run([cc, *STRICT_C11, *flags, "-c", *sources, program], cwd=out, check=True, timeout=60)
    objects = sorted([*out.glob("*.o"), *out.glob("*.obj")])
    # MOVE.B mailbox,D0 / BSR / STOP / MOVE.B D0,reply / RTS.
    audio = out / "audio.bin"
    image68k = bytearray(524288)
    image68k[:24] = bytes.fromhex("00070000 00000008 1038 0100 6104 4e72 2000 11c0 0101 4e75")
    image68k[100:104] = (128).to_bytes(4, "big")  # level-one autovector
    image68k[128:130] = bytes.fromhex("4e73")  # RTE
    audio.write_bytes(image68k)
    sound_unit = out / "audio.c"
    sound_unit.write_bytes(subprocess.check_output([sound, audio, "80"], timeout=15))
    sound_test = out / "audio.exe"
    subprocess.run([cc, *STRICT_C11, *flags, "-I", root / "libs/cpu/m68k/include",
                    root / "tests/saturn_sound.c", sound_unit, *objects, "-o", sound_test],
                   check=True, timeout=60)
    subprocess.run([sound_test, audio], check=True, timeout=10)
    # A second program uploaded over the first: image 0 compiles different
    # bytes at the shared entry, so every PC falls through to image 1.
    other = out / "audio_other.bin"
    replaced = bytearray(524288)
    replaced[:12] = bytes.fromhex("00070000 00000008 4e71 60fe")
    other.write_bytes(replaced)
    dual_unit = out / "audio_dual.c"
    dual_unit.write_bytes(subprocess.check_output([sound, other, "--", audio, "80"], timeout=15))
    dual_test = out / "audio_dual.exe"
    subprocess.run([cc, *STRICT_C11, *flags, "-I", root / "libs/cpu/m68k/include",
                    root / "tests/saturn_sound.c", dual_unit, *objects, "-o", dual_test],
                   check=True, timeout=60)
    subprocess.run([dual_test, audio], check=True, timeout=10)
    for bad in ([sound, audio, "--"], [sound, audio, "--", "--", audio]):
        result = subprocess.run(bad, capture_output=True, timeout=15)
        if result.returncode != 2 or result.stdout:
            raise RuntimeError("invalid sound images emitted code")
    chunks = out / "chunks.exe"
    subprocess.run([cc, *STRICT_C11, *flags, root / "tests/saturn_chunks.c", *objects,
                    "-o", chunks], check=True, timeout=60)
    subprocess.run([chunks, binary], check=True, timeout=15)
    exe = out / "headless.exe"
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    result = subprocess.check_output([exe, "2", binary], text=True, timeout=15)
    for frame, pixels in enumerate(("780000000000", "780000f80000"), 1):
        digest = sha256(bytes.fromhex(pixels) + bytes(352*224*3-6)).hexdigest()
        if result.splitlines()[frame-1] != f"{frame} 2 100663300 {digest}":
            raise RuntimeError(result)
    # Preserve both payloads while moving only the second directory entry.
    from saturn_native_test import both, record
    nested = data + bytearray(2048)
    nested[16*2048+80:16*2048+88] = both(23)
    folder = record(b"OVERLAYS", 22, 2048, 2)
    listing = (record(bytes(1), 18, 2048, 2) + record(bytes([1]), 18, 2048, 2)
            + record(b"BOOT.BIN;1", 19) + folder)
    nested[18*2048:19*2048] = listing.ljust(2048, bytes(1))
    child = record(bytes(1), 22, 2048, 2) + record(bytes([1]), 18, 2048, 2)
    leaf = record(b"NEXT.BIN;1", 20)
    nested[22*2048:] = (child + leaf).ljust(2048, bytes(1))
    binary.write_bytes(nested)
    nested_cmd = cmd[:-2] + ["/OVERLAYS/NEXT.BIN;1", cmd[-1]]
    program.write_bytes(subprocess.check_output(nested_cmd, timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    nested_exe = out / "nested.exe"
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", nested_exe], cwd=out, check=True, timeout=60)
    if subprocess.check_output([nested_exe, "2", binary], text=True, timeout=15) != result:
        raise AssertionError("nested overlay replay")
    for bad in (cmd, cmd[:-2] + ["/OVERLAYS//NEXT.BIN;1", cmd[-1]],
                nested_cmd[:4] + nested_cmd[-2:]):
        if subprocess.run(bad, capture_output=True, timeout=15).returncode != 2:
            raise AssertionError("invalid ISO path")
    for entries in (leaf + leaf, leaf + record(b"ALIAS", 20)):
        nested[22*2048:] = (child + entries).ljust(2048, bytes(1))
        binary.write_bytes(nested)
        if subprocess.run(nested_cmd, capture_output=True, timeout=15).returncode != 2:
            raise AssertionError("ambiguous nested overlay")
    binary.write_bytes(data)
    schedule = out / "input.txt"
    schedule.write_text("400 none")
    if subprocess.check_output([exe, "2", binary, "--inputs", schedule], text=True, timeout=15) != result:
        raise AssertionError("unused input affected guest")
    if subprocess.run([exe, "1", binary, "--inputs", schedule], timeout=15).returncode != 2:
        raise AssertionError("input length mismatch")
    data[-1] ^= 1
    binary.write_bytes(data)
    if subprocess.run([exe, "1", binary], timeout=15).returncode != 2:
        raise RuntimeError("changed disc identity accepted")


    # Rebuild a second container independently. Invalid headers and code
    # claims fail before emitting even a partial dispatcher.
    data[-1] ^= 1
    raw = bytearray()
    for block in range(len(data) // 2048):
        fad = block + 150
        header = bytes.fromhex("00" + "ff" * 10 + "00") + bytes((0, 2, int(str(fad % 75), 16), 1))
        raw += header + data[block*2048:(block+1)*2048] + bytes(288)
    raw_file = out / "raw.bin"
    raw_file.write_bytes(raw)
    cue = out / "raw.cue"
    cue.write_text('FILE "raw.bin" BINARY\n TRACK 01 MODE1/2352\n INDEX 01 00:00:00\n')
    raw_cmd = [*cmd[:3], cue, *cmd[4:]]
    raw_cmd[-1] += ":06000000:4"
    raw_program = subprocess.check_output(raw_cmd, timeout=15)
    program.write_bytes(raw_program)
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    if subprocess.check_output([exe, "2", raw_file], text=True, timeout=15) != result:
        raise AssertionError("raw sector replay diverged")
    for suffix in (":06000000:10", ":06000000:3", ":06000002:4"):
        rejected = subprocess.run([*raw_cmd[:-1], cmd[-1] + suffix], capture_output=True, timeout=15)
        if rejected.returncode != 2 or rejected.stdout:
            raise AssertionError("invalid code boundary")
    # Keep the data payload identical while adding a stored audio track.
    mixed = out / "mixed.bin"
    mixed.write_bytes(raw + bytes(2352 * 2))
    frames = len(raw) // 2352
    cue.write_text('FILE "mixed.bin" BINARY\n TRACK 01 MODE1/2352\n INDEX 01 00:00:00\n'
                   f' TRACK 02 AUDIO\n PREGAP 00:00:01\n INDEX 01 00:{frames // 75:02}:{frames % 75:02}\n')
    program.write_bytes(subprocess.check_output(raw_cmd, timeout=15))
    mixed_exe = out / "mixed"
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", mixed_exe], cwd=out, check=True, timeout=60)
    if subprocess.check_output([mixed_exe, "2", mixed], text=True, timeout=15) != result:
        raise AssertionError("mixed sector replay diverged")
    mixed.write_bytes(mixed.read_bytes()[:-1] + b"X")
    if subprocess.run([mixed_exe, "2", mixed], capture_output=True, timeout=15).returncode != 2:
        raise AssertionError("changed audio admitted")
    cue.write_text('FILE "raw.bin" BINARY\n TRACK 01 MODE1/2352\n INDEX 01 00:00:00\n')
    raw[2352 + 14] = 0xff
    raw_file.write_bytes(raw)
    for invalid in (raw_cmd, [exe, "1", raw_file]):
        rejected = subprocess.run(invalid, capture_output=True, timeout=15)
        if rejected.returncode != 2 or rejected.stdout:
            raise AssertionError("invalid raw header")

    # Boot the same authored probe from the disc IP with a separate
    # whole-IP claim. Its own DMA and delayed jump enter the first file.
    ip = bytearray(data)
    initial, extent = probe(entry=0x06002e00)
    length = 0xe00 + len(initial)
    ip[0xe0:0xe4] = length.to_bytes(4, "big")
    ip[0xe00:length] = initial
    binary.write_bytes(ip)
    ip_cmd = [aot, "--ip=" + sha256(ip[:length]).hexdigest() + ":e00", str(extent), *cmd[3:]]
    program.write_bytes(subprocess.check_output(ip_cmd, timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    if subprocess.check_output([exe, "2", binary], text=True, timeout=15) != result:
        raise AssertionError("IP handoff diverged")
    ip[length-1] ^= 1
    binary.write_bytes(ip)
    for bad in (ip_cmd, [exe, "1", binary]):
        rejected = subprocess.run(bad, capture_output=True, timeout=15)
        if rejected.returncode != 2 or rejected.stdout:
            raise AssertionError("unverified IP admitted")
    binary.write_bytes(data)

    # Post-firmware IP branches to a preloaded first file. The two-block
    # directory is after the first file. Only a short prefix is code.
    from saturn_native_test import both, record
    boot = bytearray(data[:19*2048]) + bytearray(5*2048)
    boot[224:228] = (4096).to_bytes(4, "big")
    boot[240:244] = (0x06004000).to_bytes(4, "big")
    boot[0xe00:0xe0c] = bytes.fromhex("d101 412b 0009 0000 06004000")
    boot[16*2048+80:16*2048+88] = both(24)
    root_record = record(bytes(1), 22, 4096, 2)
    boot[16*2048+156:16*2048+190] = root_record
    boot[22*2048:22*2048+68] = root_record + record(bytes([1]), 22, 4096, 2)
    first, code_length = probe(audio_fad=174)
    boot[19*2048:19*2048+len(first)] = first
    boot[21*2048:21*2048+4] = b"TAIL"
    file = record(b"BOOT.BIN;1", 19, 4100)
    boot[23*2048:23*2048+len(file)] = file
    binary.write_bytes(boot)
    audio = out / "audio.bin"
    audio.write_bytes(bytes([7])*2352 + bytes([13])*2352)
    split = out / "split.cue"
    split.write_text('FILE "fixture.bin" BINARY\n TRACK 01 MODE1/2048\n INDEX 01 00:00:00\n'
                     'FILE "audio.bin" BINARY\n TRACK 02 AUDIO\n INDEX 01 00:00:00\n')
    # Descriptors may count audio, but it never grants an executable extent.
    boot[232:240] = bytes(8)
    boot[16*2048+80:16*2048+88] = both(26)
    boot[0xe00:0xe04] = bytes.fromhex("a006 0009")
    boot[0xe10:0xe1c] = bytes.fromhex("d101 412b 0009 0000 06004000")
    binary.write_bytes(boot)
    digest = sha256(boot[19*2048:21*2048+4]).hexdigest()
    generate = [aot, "--boot=" + sha256(boot[:4096]).hexdigest() + ":e00", "4,e10+6",
                split, "BOOT.BIN;1", f"{digest}:06004000:{code_length}"]
    for mappings in ("4,e02+6", "4,e11+6", "4,e10+6,e10+2", "4,e10+6,", "4,ffe+6"):
        bad = subprocess.run([*generate[:2], mappings, *generate[3:]], capture_output=True, timeout=15)
        assert bad.returncode == 2 and not bad.stdout
    for offset, value in ((232, bytes.fromhex("06100000")), (16*2048+80, both(25))):
        invalid = boot.copy()
        invalid[offset:offset+len(value)] = value
        binary.write_bytes(invalid)
        bad = subprocess.run([aot, "--boot=" + sha256(invalid[:4096]).hexdigest() + ":e00",
                              *generate[2:]], capture_output=True, timeout=15)
        assert bad.returncode == 2 and not bad.stdout
    binary.write_bytes(boot)
    program.write_bytes(subprocess.check_output(generate, timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    play = [exe, "3", binary, audio, "--cdda"]
    fields = subprocess.check_output(play, text=True, timeout=15).splitlines()
    packets = [line.split()[4] for line in fields if line.split()[3] == "1"]
    if packets != [sha256(bytes([x])*2352).hexdigest() for x in (7, 13)]:
        raise AssertionError(fields)
    for bad in ([exe, "1", binary], [exe, "1", audio, binary]):
        if subprocess.run(bad, capture_output=True, timeout=15).returncode != 2:
            raise AssertionError("incorrect file set accepted")
    audio.write_bytes(bytes(4704))
    if subprocess.run(play, capture_output=True, timeout=15).returncode != 2:
        raise AssertionError("changed audio admitted")
    boot[21*2048+3] ^= 1
    binary.write_bytes(boot)
    rejected = subprocess.run(generate, capture_output=True, timeout=15)
    if rejected.returncode != 2 or rejected.stdout:
        raise AssertionError("unverified first-file tail admitted")

    # Run a third resident program on the same verified disc. Only
    # guest I/O selects the sector and emits the first RGB555 word.
    binary.write_bytes(data)
    selection, length = probe(choose=True)
    guest.write_bytes(selection)
    program.write_bytes(subprocess.check_output([aot, guest, str(length), *cmd[3:]], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    for pressed, color in [("0", "7080d0"), ("400", "08a848")]:
        result = subprocess.check_output([exe, "1", binary, "--pad1", pressed], text=True, timeout=15)
        if result.split()[-1] != sha256(bytes.fromhex(color) + bytes(352*224*3-3)).hexdigest():
            raise AssertionError(result)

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
    extended = lanes + bytes([1, 2, 3, 4])
    save.write_bytes(b"SBR2" + sha256(extended).hexdigest().encode() + extended)
    subprocess.run(command, check=True, timeout=10)
    stored = save.read_bytes()
    if stored[-4:] != extended[-4:] or stored[:68] != b"SBR2" + sha256(stored[68:]).hexdigest().encode():
        raise AssertionError("SMEM did not survive power cycle")
    for bad in [stored[:-1], expected[:-1], expected + b"x", b"XXXX" + expected[4:], expected[:-1] + b"x"]:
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

    image, code = pad_display()
    if code != 70 or sha256(image).hexdigest() != "ebf5b50e3e0ebe1648db6c395adbc2d32322ca40229df4642354325d8dd166db":
        raise RuntimeError("pad guest identity changed")
    guest.write_bytes(image)
    generated = subprocess.check_output([aot, guest, str(code)], timeout=15)
    with tempfile.TemporaryDirectory() as second:
        other = Path(second) / "pad.bin"
        other.write_bytes(pad_display()[0])
        if subprocess.check_output([aot, other, str(code)], timeout=15) != generated:
            raise AssertionError("path-dependent guest")
    program.write_bytes(generated)
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "runner.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    for mask, color in (("400", 251), ("0", 255), (None, 0)):
        args = [exe, "2"] + (["--pad1", mask] if mask else [])
        output = subprocess.check_output(args, text=True, timeout=15)
        pixels = bytearray(352 * 224 * 3)
        for at in (0, 1, 352, 353):
            pixels[3 * at:3 * at + 2] = bytes([(color & 31) << 3, color >> 5 << 3])
        expected = sha256(pixels).hexdigest()
        if output != "".join(f"{frame} 1 {ENTRY+68} {expected}\n" for frame in (1, 2)):
            raise AssertionError(output)

    dsp = out / "dsp.bin"
    dsp_file = out / "compiled_dsp.c"
    for hex_words in ("c0009401 f0000000", "c0008501 f0000000", "c0000000 f0000000", "c000a008 f0000000", "d0000004 00000000 f0000000", "e8000000 f0000000",
                      "94000005 00060000 a8000002 e8000000 10043109 f8000000"):
        data = bytes.fromhex(hex_words)
        dsp.write_bytes(data)
        proc = subprocess.run([aot, "--dsp", dsp, sha256(data).hexdigest()], capture_output=True, timeout=15)
        if len(data) != 24:
            if proc.returncode != 2 or proc.stdout:
                raise AssertionError("invalid DSP image")
            continue
        proc.check_returncode()
        dsp_file.write_bytes(proc.stdout)
    subprocess.run([cc, *STRICT_C11, *flags, root / "tests/saturn_dsp.c", dsp_file, *objects,
                    "-o", exe], cwd=out, check=True, timeout=60)
    subprocess.run([exe], check=True, timeout=15)

    # Isolate compatibility behavior. Unassigned X select leaves P alone.
    data = bytes.fromhex("00800000 99700000 9d680000 c0012300 00001f00 c000b300 f0000000")
    dsp.write_bytes(data)
    args = [dsp, sha256(data).hexdigest()]
    rejected = subprocess.run([aot, "--dsp", *args], capture_output=True, timeout=15)
    assert rejected.returncode == 2 and not rejected.stdout
    dsp_file.write_bytes(subprocess.check_output([aot, "--dsp-compat", *args], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-DTEST_BBUS", root / "tests/saturn_dsp.c",
                    dsp_file, *objects, "-o", exe], cwd=out, check=True, timeout=60)
    subprocess.run([exe], check=True, timeout=15)

    # Program DMA overwrites the next compiled instruction before fetch.
    data = bytes.fromhex("98080000 c0008403 f8000000")
    dsp.write_bytes(data)
    dsp_file.write_bytes(subprocess.check_output([aot, "--dsp", dsp, sha256(data).hexdigest()], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-DTEST_PROGRAM", root / "tests/saturn_dsp.c",
                    dsp_file, *objects, "-o", exe], cwd=out, check=True, timeout=60)
    subprocess.run([exe], check=True, timeout=15)

    # Generated DSP. Transfer two low RAM words, reset CT0 and write
    # both words into high RAM. Each transfer consumes two board edges.
    data = bytes.fromhex("98080000 9d800000 c0008002 00001c00 c0009002 f0000000")
    dsp.write_bytes(data)
    dsp_file.write_bytes(subprocess.check_output([aot, "--dsp", dsp, sha256(data).hexdigest()], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-DTEST_TRANSFER", root / "tests/saturn_dsp.c",
                    dsp_file, *objects, "-o", exe], cwd=out, check=True, timeout=60)
    subprocess.run([exe], check=True, timeout=15)

    # MC1 provides the read count and advances. M1 then reads the
    # next count without incrementing. Both transfers hold their base.
    data = bytes.fromhex("98080000 9d800000 c000e005 00001c00 c000f001 f0000000")
    dsp.write_bytes(data)
    dsp_file.write_bytes(subprocess.check_output([aot, "--dsp", dsp, sha256(data).hexdigest()], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-DTEST_TRANSFER", "-DTEST_COUNTER",
                    root / "tests/saturn_dsp.c", dsp_file, *objects, "-o", exe],
                   cwd=out, check=True, timeout=60)
    subprocess.run([exe], check=True, timeout=15)

    # X and Y share MC0. MUL feeds P, AD2 stores 49 in MC1.
    data = bytes.fromhex("02490000 01000000 18043109 f0000000")
    dsp.write_bytes(data)
    dsp_file.write_bytes(subprocess.check_output([aot, "--dsp", dsp, sha256(data).hexdigest()], timeout=15))
    subprocess.run([cc, *STRICT_C11, *flags, "-DTEST_PARALLEL", root / "tests/saturn_dsp.c",
                    dsp_file, *objects, "-o", exe], cwd=out, check=True, timeout=60)
    subprocess.run([exe], check=True, timeout=15)

    # Synthetic ROM with an unclaimed literal, a delayed jump and a
    # deliberately unproved target. Real firmware never enters CI.
    rom = bytearray(524288)
    rom[:16] = bytes.fromhex("20000200 06002000") * 2
    rom[512:524] = bytes.fromhex("d101 412b 0009 ffff 20000210")
    rom[528:530] = bytes.fromhex("001b")
    guest.write_bytes(rom)
    reset = [aot, "--firmware", guest, sha256(rom).hexdigest()]
    program.write_bytes(subprocess.check_output(reset, timeout=15))
    for bad in (["20000208"], ["201"], ["6000000@200+10", "6000008@300+10"], ["20000206"]):
        rejected = subprocess.run([*reset, *bad], capture_output=True, timeout=15)
        if rejected.returncode != 2 or rejected.stdout:
            raise AssertionError(bad)
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "reset.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    stopped = subprocess.run([exe, guest], text=True, capture_output=True, timeout=15)
    if stopped.returncode != 1 or "stop=2 " not in stopped.stdout or "pc=536871440 " not in stopped.stdout:
        raise AssertionError(stopped)
    schedulers(aot, out, cc, cxx, root, board, flags, objects)
    sound_beside(sound, aot, out, cc, cxx, root, board, flags, objects)
    table = subprocess.check_output([*reset, "table@208+4"], timeout=15)
    explicit = subprocess.check_output([*reset, "20000210"], timeout=15)
    if table != explicit or table == program.read_bytes():
        raise AssertionError("table root did not resolve exactly one indirect target")
    # Staged firmware repeats its ROM claims per stage: 65536 claims are admitted.
    # Only Linux's argument space carries the boundary (Windows limits the command
    # line to 32 KiB, macOS argv plus environment to 1 MiB), so elsewhere check a
    # count that fits.
    boundary = sys.platform.startswith("linux")
    limit = 65536 if boundary else 3000
    if subprocess.check_output([*reset, *(["20000210"] * limit)], timeout=15) != explicit:
        raise AssertionError("bounded firmware roots must deduplicate")
    if boundary and subprocess.run([*reset, *(["20000210"] * 65537)], capture_output=True,
                                          timeout=15).returncode != 2:
        raise AssertionError("too many firmware claims")
    inferred = subprocess.check_output([*reset, "calls@20000210+2"], timeout=15)
    unrelated = subprocess.check_output([*reset, "calls@20000212+2"], timeout=15)
    if inferred != explicit or unrelated != program.read_bytes():
        raise AssertionError("incorrect literal target scope")
    for spec in ("calls@20000211+2", "calls@2007fffe+4", "calls@6000000+4"):
        if subprocess.run([*reset, spec], capture_output=True, timeout=15).returncode != 2:
            raise AssertionError(spec)
    variant = out / "variant.bin"
    for slot in ("e203", "e103"):
        other = bytearray(rom)
        other[512:522] = bytes.fromhex(f"d103 8f00 {slot} 412b 0009")
        other[528:532] = bytes.fromhex("20000220")
        other[544:546] = bytes.fromhex("001b")
        variant.write_bytes(other)
        generate = [aot, "--firmware", variant, sha256(other).hexdigest()]
        inferred = subprocess.check_output([*generate, "calls@20000220+2"], timeout=15)
        # Overwriting R1 in the conditional slot kills the pointer.
        expected = [*generate, "20000220"] if slot == "e203" else generate
        if inferred != subprocess.check_output(expected, timeout=15):
            raise AssertionError("incorrect call through conditional slot")
    for opcode in ("0103", "0123"):  # BSRF and BRAF via R1
        for target in (0x1f0, 0x220):
            other = bytearray(rom)
            other[512:522] = bytes.fromhex(f"d103 0009 {opcode} 0009 001b")
            other[528:532] = (target - 0x208).to_bytes(4, "big", signed=True)
            other[target:target + 2] = bytes.fromhex("001b")
            variant.write_bytes(other)
            generate = [aot, "--firmware", variant, sha256(other).hexdigest()]
            dest = f"{0x20000000 + target:x}"
            inferred = subprocess.check_output([*generate, f"calls@{dest}+2"], timeout=15)
            if inferred != subprocess.check_output([*generate, dest], timeout=15):
                raise AssertionError("incorrect register-relative target")
            outside = subprocess.check_output([*generate, "calls@20000230+2"], timeout=15)
            if outside != subprocess.check_output(generate, timeout=15):
                raise AssertionError("register-relative target outside declared range")
    block = out / "snapshot.bin"
    block.write_bytes(bytes.fromhex("001b 0009"))
    claim = "ram@6000100+" + sha256(block.read_bytes()).hexdigest() + "=" + str(block)
    command = [*reset, claim, "26000100"]
    subprocess.run(command, capture_output=True, check=True, timeout=15)
    block.write_bytes(bytes.fromhex("001b 0000"))
    if subprocess.run(command, capture_output=True, timeout=15).returncode != 2:
        raise AssertionError("changed RAM snapshot")
    # Resolve a RAM pointer table through either mirror, in either
    # declaration order. The table itself must never become executable.
    block.write_bytes(bytes.fromhex("06000104 001b 0009"))
    claim = "ram@6000100+" + sha256(block.read_bytes()).hexdigest() + "=" + str(block)
    expected = subprocess.check_output([*reset, claim, "6000104"], timeout=15)
    for specs in ([claim, "table@6000100+4"], ["table@26000100+4", claim]):
        if subprocess.check_output([*reset, *specs], timeout=15) != expected:
            raise AssertionError("mapped table did not recover the declared target")
    for spec in ("26000100", "table@26000100+4", "table@6000104+8"):
        bad = subprocess.run([*reset, claim, "table@6000100+4", spec], capture_output=True, timeout=15)
        if bad.returncode != 2 or bad.stdout:
            raise AssertionError("invalid or overlapping table admitted")

    rom[-1] ^= 1
    guest.write_bytes(rom)
    for invalid in (reset, [exe, guest]):
        rejected = subprocess.run(invalid, capture_output=True, timeout=15)
        if rejected.returncode != 2 or rejected.stdout:
            raise AssertionError("changed firmware")

    # Reset vectors and both programs are authored here. The runtime
    # never installs the RAM snapshots used to build the dispatcher.
    boot_rom = bytearray(524288)
    boot_rom[:16] = bytes.fromhex("20000200 06100000") * 2
    loader, _ = probe(loader="rom")
    boot_rom[512:512+len(loader)] = loader
    guest.write_bytes(boot_rom)
    disc = media()
    disc[240:244] = (0x06004000).to_bytes(4, "big")
    loader, _ = probe(loader="ip")
    disc[256:256+len(loader)] = loader
    binary.write_bytes(disc)
    # A firmware routine copies R6 words from @R5 to @R4: MOV.L @R5+,R0 /
    # MOV.L R0,@R4 / ADD #4,R4 / DT R6 / BF loop / RTS / NOP. Its source words
    # are the next program's first eight bytes (ADR 0386 derivations).
    boot_rom[0x1000:0x100e] = bytes.fromhex("6056 2402 7404 4610 8bfa 000b 0009")
    boot_rom[0x1100:0x1108] = disc[19*2048:19*2048+8]
    guest.write_bytes(boot_rom)
    args = [aot, "--firmware", guest, sha256(boot_rom).hexdigest(),
            "disc@" + sha256(disc).hexdigest()]
    for lba, address, root_pc in [(0, "6002000", "6002100"), (19, "6004000", "6004000")]:
        block = out / f"sector-{lba}.bin"
        sector = disc[lba*2048:(lba+1)*2048]
        block.write_bytes(sector)
        args.extend([f"ram@{address}+{sha256(sector).hexdigest()}={block}", root_pc])
    for extra in ("disc@invalid", args[4]):
        rejected = subprocess.run([*args, extra], capture_output=True, timeout=15)
        if rejected.returncode != 2 or rejected.stdout:
            raise AssertionError("ambiguous disc identity")
    # The first image has stale bytes at the second entry. Only the guest
    # transfer selects the next image, whose mapping must match live RAM.
    stale = out / "stale.bin"
    stale.write_bytes(bytes.fromhex("001b 0009"))
    old = f"ram@6004000+{sha256(stale.read_bytes()).hexdigest()}={stale}"
    for invalid in ("stage@6004001", "stage@6008000", "stage@20000000", "stage@"):
        rejected = subprocess.run([*args[:-2], invalid, args[-2]], capture_output=True, timeout=15)
        assert rejected.returncode == 2 and not rejected.stdout
    args = [*args[:-2], old, "6004000", "stage@6004000", args[-2]]
    program.write_bytes(subprocess.check_output(args, timeout=15))
    document = recompilation_map(aot, out, guest, boot_rom, disc, program.read_bytes())
    subprocess.run([cc, *STRICT_C11, *flags, "-c", program], cwd=out, check=True, timeout=60)
    subprocess.run([cxx, "-std=c++20", *flags, "-I", root / "libs/media/include",
                    board / "reset.cpp", root / "libs/media/src/sha256.cpp",
                    *objects, "-o", exe], cwd=out, check=True, timeout=60)
    run_reset = [exe, guest, "600000", binary]
    first = subprocess.run(run_reset, text=True, capture_output=True, timeout=15)
    high = bytearray(1048576)
    high[0x2000:0x2800] = disc[:2048]
    high[0x4000:0x4800] = disc[19*2048:20*2048]
    if (first.returncode or first.stderr or f"pc={0x06004006} " not in first.stdout
            or f"high={sha256(high).hexdigest()}" not in first.stdout):
        raise AssertionError(first)
    if subprocess.check_output(run_reset, text=True, timeout=15) != first.stdout:
        raise AssertionError("reset checkpoint diverged")
    mapped_programs(aot, sound, out, cc, root, flags, objects, guest, document, disc)
    dynamic_code(aot, out, cc, cxx, root, board, flags, objects, guest, document, binary, first.stdout)
    isolated_derivation(aot, out, cc, cxx, root, board, flags, objects, guest, document, binary, first.stdout)
    rewritten_code(aot, out, cc, cxx, root, board, flags, objects, guest, document, (out / "fixture.track").read_bytes())
    wide_edges(aot, out, cc, cxx, root, board, flags, objects, guest, document, (out / "fixture.track").read_bytes())
    if cli:
        product_build(cli, out, cc, cxx, root, guest, bytes(disc), first.stdout)
        without_map(cli, out, cc, cxx, root, guest, bytes(disc), first.stdout)
    if subprocess.check_output([*run_reset, "--clock-set", "--region=1"], text=True, timeout=15) != first.stdout:
        raise AssertionError("unused clock input changed reset")
    for flags in (["--region=0"], ["--region=16"], ["--region=1", "--region=4"],
                  ["--region=1x"], ["--clock-set", "--clock-set"]):
        if subprocess.run([*run_reset, *flags], capture_output=True, timeout=15).returncode != 2:
            raise AssertionError("invalid machine profile")
    disc[-1] ^= 1
    binary.write_bytes(disc)
    for bad in (run_reset, [exe, guest]):
        rejected = subprocess.run(bad, capture_output=True, timeout=15)
        if rejected.returncode != 2 or rejected.stdout:
            raise AssertionError("unverified reset media")
