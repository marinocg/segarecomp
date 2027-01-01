"""Synthetic version 5 CD CHDs: every supported hunk form, and refusals of damaged or unsupported input."""
import hashlib
import lzma
import pathlib
import random
import struct
import subprocess
import sys
import tempfile
import zlib

HUNK_FRAMES = 8
HUNK = HUNK_FRAMES * 2448


def crc16(data):
    crc = 0xffff
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021 if crc & 0x8000 else crc << 1) & 0xffff
    return crc


class Bits:
    def __init__(self):
        self.text = []

    def put(self, value, count):
        self.text.append(format(value & ((1 << count) - 1), f"0{count}b") if count else "")

    def bytes(self):
        text = "".join(self.text)
        text += "0" * (-len(text) % 8)
        return int(text, 2).to_bytes(len(text) // 8, "big") if text else b""


def deflate(data):
    z = zlib.compressobj(9, zlib.DEFLATED, -15)
    return z.compress(data) + z.flush()


def lzma1(data):
    return lzma.compress(data, lzma.FORMAT_RAW, filters=[
        {"id": lzma.FILTER_LZMA1, "dict_size": 1 << 20, "lc": 3, "lp": 0, "pb": 2}])


def flac(data, mode):
    """One 16-bit stereo block a hunk: verbatim, constant, or a first-order fixed predictor (mid/side)."""
    samples = [int.from_bytes(data[i:i + 2], "big", signed=True) for i in range(0, len(data), 2)]
    left, right = samples[::2], samples[1::2]
    b = Bits()
    b.put(0x7ffc, 15), b.put(0, 1), b.put(7, 4), b.put(0, 4)
    b.put(10 if mode == "fixed" else 1, 4), b.put(4, 3), b.put(0, 1), b.put(0, 8)
    b.put(len(left) - 1, 16), b.put(0, 8)
    channels = [left, right]
    if mode == "fixed":
        channels = [[(x + y) >> 1 for x, y in zip(left, right)], [x - y for x, y in zip(left, right)]]
    for c, channel in enumerate(channels):
        width = 17 if mode == "fixed" and c == 1 else 16
        b.put(0, 1)
        if mode == "constant":
            assert len(set(channel)) == 1
            b.put(0, 6), b.put(0, 1), b.put(channel[0], width)
        elif mode == "verbatim":
            b.put(1, 6), b.put(0, 1)
            for x in channel:
                b.put(x, width)
        else:
            b.put(9, 6), b.put(0, 1), b.put(channel[0], width), b.put(0, 2), b.put(0, 4), b.put(10, 4)
            for i in range(1, len(channel)):
                delta = channel[i] - channel[i - 1]
                folded = delta * 2 if delta >= 0 else -delta * 2 - 1
                b.put(1, (folded >> 10) + 1), b.put(folded, 10)
    return b.bytes() + b"\0\0"


def image(sectors, kinds, codecs=(b"cdlz", b"cdzl", b"cdfl", b"\0\0\0\0"), track="MODE1_RAW", extra=(), length=None, tag=b"CHT2", texts=None):
    """`sectors` are 2352-byte frames; `kinds` name one form a hunk; `texts` replace the whole track list."""
    padded = [*sectors, *[bytes(2352)] * (-len(sectors) % HUNK_FRAMES)]
    hunks = [b"".join(s + bytes(96) for s in padded[i:i + HUNK_FRAMES]) for i in range(0, len(padded), HUNK_FRAMES)]
    body, entries = b"", []
    for hunk, kind in zip(hunks, kinds, strict=True):
        raw = b"".join(hunk[i:i + 2352] for i in range(0, HUNK, 2448))
        if isinstance(kind, int):
            entries.append((5, kind, 0))
            continue
        if kind == "stored":
            code, data = 4, hunk
        elif kind in ("cdlz", "cdzl"):
            packed = lzma1(raw) if kind == "cdlz" else deflate(raw)
            code, data = (0 if kind == "cdlz" else 1), bytes(1) + struct.pack(">H", len(packed)) + packed + deflate(bytes(8 * 96))
        else:
            code, data = 2, flac(raw, kind) + deflate(bytes(8 * 96))
        entries.append((code, len(data), crc16(hunk)))
        body += data
    bits = Bits()
    for _ in range(16):
        bits.put(4, 4)
    for code, _, _ in entries:
        bits.put(code, 4)
    for code, value, crc in entries:
        if code == 5:
            bits.put(value, 16)
        elif code == 4:
            bits.put(crc, 16)
        else:
            bits.put(value, 24), bits.put(crc, 16)
    packed_map = bits.bytes()
    texts = texts or [f"TRACK:1 TYPE:{track} SUBTYPE:NONE FRAMES:{length or len(sectors)} PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0", *extra]
    start = 124
    meta_at = start + len(body)
    meta = b""
    for i, text in enumerate(texts):
        data = text.encode() + b"\0"
        end = meta_at + len(meta) + 16 + len(data)
        meta += tag + bytes([1]) + len(data).to_bytes(3, "big") + (end if i + 1 < len(texts) else 0).to_bytes(8, "big") + data
    map_at = meta_at + len(meta)
    head = len(packed_map).to_bytes(4, "big") + start.to_bytes(6, "big") + bytes(2) + bytes([24, 16, 0, 0])
    header = (b"MComprHD" + struct.pack(">II", 124, 5) + b"".join(codecs) + struct.pack(">QQQ", len(hunks) * HUNK, map_at, meta_at)
              + struct.pack(">II", HUNK, 2448) + bytes(60))
    return header + body + meta + head + packed_map, map_at


def ecc(sector):
    """Sync and P/Q parity of a Mode 1 sector, written from ECMA-130 (GF(2^8), polynomial 0x11D)."""
    def double(x):
        return ((x << 1) ^ (0x11D if x & 0x80 else 0)) & 0xFF
    third = {x ^ double(x): x for x in range(256)}
    out = bytearray(sector)
    out[:12] = b"\0" + b"\xff" * 10 + b"\0"
    for majors, minors, major_step, minor_step, at in ((86, 24, 2, 86, 0x81C), (52, 43, 86, 88, 0x8C8)):
        for major in range(majors):
            index, a, b = (major >> 1) * major_step + (major & 1), 0, 0
            for _ in range(minors):
                byte = out[12 + index]
                index = (index + minor_step) % (majors * minors)
                a, b = double(a ^ byte), b ^ byte
            a = third[double(a) ^ b]
            out[at + major], out[at + majors + major] = a, a ^ b
    return bytes(out)


def bcd(value):
    return (value // 10) << 4 | value % 10


def unpacking(tool, tmp, rng):
    """A data track whose sync and parity were removed, and an audio track with a stored pregap."""
    data = []
    for lba in range(HUNK_FRAMES):
        msf = lba + 150
        header = bytes([bcd(msf // 4500), bcd(msf // 75 % 60), bcd(msf % 75), 1])
        data.append(ecc(bytes(12) + header + rng.randbytes(2048) + bytes(288)))
    audio = [rng.randbytes(2352) for _ in range(HUNK_FRAMES)]  # as a CHD stores it: big-endian samples
    stripped = [s[:0x81C] + bytes(2352 - 0x81C) for s in data]
    stripped = [bytes(12) + s[12:] for s in stripped]
    image_bytes, _ = image(stripped + audio, ["cdzl", "cdzl"], length=HUNK_FRAMES,
                           extra=["TRACK:2 TYPE:AUDIO SUBTYPE:NONE FRAMES:8 PREGAP:2 PGTYPE:VAUDIO PGSUB:NONE POSTGAP:0"])
    # Mark every frame of the first hunk as stripped, and give the hunk the CRC of the whole sectors.
    whole = b"".join(s + bytes(96) for s in data)
    packed = deflate(b"".join(stripped))
    old = bytes(1) + struct.pack(">H", len(packed)) + packed
    at = image_bytes.index(old)
    image_bytes = image_bytes[:at] + b"\xff" + image_bytes[at + 1:]
    part = b"".join(s + bytes(96) for s in stripped)
    bad_crc = crc16(part).to_bytes(2, "big")
    map_start = int.from_bytes(image_bytes[40:48], "big") + 16
    bits = int.from_bytes(image_bytes[map_start:], "big")
    size = (len(image_bytes) - map_start) * 8
    crc_at = 16 * 4 + 2 * 4 + 24  # the code tree, two hunk codes, the first hunk's length
    shift = size - crc_at - 16
    assert (bits >> shift) & 0xFFFF == int.from_bytes(bad_crc, "big")
    bits = bits & ~(0xFFFF << shift) | crc16(whole) << shift
    image_bytes = image_bytes[:map_start] + bits.to_bytes(size // 8, "big")
    path = tmp / "game (test).chd"
    path.write_bytes(image_bytes)
    cache = tmp / "cache"

    def run():
        ran = subprocess.run([tool, path, cache], capture_output=True, text=True, timeout=60)
        if ran.returncode:
            raise AssertionError(f"unpack refused: {ran.stderr}")
        return ran.stdout.splitlines()

    cue, identity = run()
    cue = pathlib.Path(cue)
    swapped = b"".join(bytes(x for i in range(0, 2352, 2) for x in (s[i + 1], s[i])) for s in audio)
    if cue.with_suffix(".bin").read_bytes() != b"".join(data) + swapped:
        raise AssertionError("the unpacked BIN is not the disc")
    if cue.read_text().splitlines() != ['FILE "game (test).bin" BINARY', "  TRACK 01 MODE1/2352", "    INDEX 01 00:00:00",
                                        "  TRACK 02 AUDIO", "    INDEX 00 00:00:08", "    INDEX 01 00:00:10"]:
        raise AssertionError(cue.read_text())
    if run() != [str(cue), identity]:
        raise AssertionError("a second unpack is not the first")


def main(tool):
    rng = random.Random(7)
    sectors = []
    for i in range(6 * HUNK_FRAMES):
        if i // 8 == 2:                    # text-like
            user = (b"SEGARECOMP SYNTHETIC %05d " % i * 100)[:2352]
        elif i // 8 == 4:                  # constant
            user = b"\x12\x34" * 1176
        elif i // 8 == 5:                  # a smooth wave, for the predictor
            user = b"".join(((x * 7 + i) % 3000 - 1500).to_bytes(2, "big", signed=True) * 2 for x in range(588))
        else:
            user = rng.randbytes(1176) + bytes(1176)
        sectors.append(user)
    kinds = ["cdlz", "cdzl", "cdlz", "verbatim", "constant", "fixed"]
    with tempfile.TemporaryDirectory() as tmp:
        path = pathlib.Path(tmp) / "disc.chd"

        def run(data):
            path.write_bytes(data)
            return subprocess.run([tool, path], capture_output=True, text=True, timeout=60)

        def expect(data, frames, offset=16, tracks=1):
            ran = run(data)
            digest = hashlib.sha256(b"".join(s[offset:offset + 2048] for s in frames)).hexdigest()
            if ran.returncode or ran.stdout != f"{tracks} {digest}\n":
                raise AssertionError(f"wrong track: {ran.stdout} {ran.stderr}")

        unpacking(tool, pathlib.Path(tmp), random.Random(11))
        good, map_at = image(sectors, kinds)
        expect(good, sectors)
        expect(image(sectors, ["stored"] * 6)[0], sectors)
        repeated = sectors[:8] + sectors[8:16] + sectors[:8]
        expect(image(repeated, ["cdlz", "stored", 0])[0], repeated)
        expect(image(sectors, kinds, track="MODE1")[0], sectors, offset=0)
        expect(image(sectors, kinds, extra=["TRACK:2 TYPE:AUDIO SUBTYPE:NONE FRAMES:4 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"])[0],
               sectors, tracks=2)

        def refuse(data, why):
            ran = run(bytes(data))
            if ran.returncode != 1 or not ran.stderr or ran.stdout:
                raise AssertionError(f"{why} admitted: {ran.returncode}")

        refuse(image(sectors, kinds, track="AUDIO")[0], "audio first track")
        refuse(image(sectors, kinds, tag=b"CHGD", texts=[f"TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:{len(sectors)} PAD:0 PREGAP:0 PGTYPE:MODE1 PGSUB:NONE POSTGAP:0"])[0],
               "GD-ROM")
        refuse(image(sectors, kinds, codecs=(b"cdzs", b"cdzl", b"cdfl", bytes(4)))[0], "Zstandard hunk")
        refuse(b"MComprHD" + good[8:12] + struct.pack(">I", 4) + good[16:], "version 4")
        refuse(good[:104] + b"\1" + good[105:], "parent image")
        refuse(b"RIFF" + good[4:], "another format")
        refuse(b"", "empty file")
        for cut in (60, 124, 500, map_at + 8, len(good) - 4):
            refuse(good[:cut], f"file cut at {cut}")
        # One changed bit anywhere in the hunks or their map never yields another track.
        for _ in range(150):
            bad = bytearray(good)
            bad[rng.randrange(124, len(good))] ^= 1 << rng.randrange(8)
            ran = run(bytes(bad))
            if ran.returncode not in (0, 1):
                raise AssertionError(f"damaged image crashed: {ran.returncode}")
            if ran.returncode == 0 and ran.stdout.split()[1] != hashlib.sha256(b"".join(s[16:2064] for s in sectors)).hexdigest():
                raise AssertionError("a damaged image changed the track")


if __name__ == "__main__":
    main(*sys.argv[1:])
