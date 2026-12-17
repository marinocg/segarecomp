#!/usr/bin/env python3
"""ADR 0372: the external backup RAM cartridge of the Sega CD (--ram-cartridge) and the native firmware's _mburam, on the discs of tools/sega_cd_ram_cart_fixture.py.

Expectations come from a model of the service written here over the independent Python format model (tools/sega_cd_bram_model.py), never from the code under test:
  - every selector, on blank, formatted, full, large and foreign cartridges of every size, and on an empty slot: carry, D0, D1, A0, the display string, the caller's buffers, the preserved registers, and
    the final cartridge byte for byte;
  - damaged media: one wrong byte is corrected, more is refused, and nothing is written to a medium that does not reconcile;
  - the device alone: identification, odd byte lane, mirrors, write protection; an empty slot is open bus and the report has no cartridge;
  - files of no supported size, an output without an input: refused before the guest runs;
  - calls interrupted between their steps, identical reports under scheduler partitions, the typed firmware faults.
usage: sega_cd_ram_cartridge_test.py <segarecomp> <cc> <source-root>
"""
import json
import pathlib
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from sega_cd_native_common import ROOT, BramModel, backup_ram_tool, be16, be32, build_program, check, failures, run  # noqa: E402
import sega_cd_ram_cart_fixture as R  # noqa: E402

NAMES = ["BRMINIT", "BRMSTAT", "BRMSERCH", "BRMREAD", "BRMWRITE", "BRMDEL", "BRMFORMAT", "BRMDIR", "BRMVERIFY"]
SIZES = [0x4000 << k for k in range(6)]
formatted = backup_ram_tool.formatted_empty


class Service:
    """The documented answers of each selector, with the choices observed on an original firmware (ADR 0372). `image`: the cartridge, or None."""

    def __init__(self, image):
        self.m = BramModel(image) if image is not None else None
        self.memory = {}                                           # what the calls write to work RAM: offset -> byte

    def put(self, address, data):
        self.memory.update({(address & 0xFFFF) + i: x for i, x in enumerate(data)})

    def known(self):
        return self.m is not None and self.m.b[-32:-20] == b"SEGA_CD_ROM\0"

    def entry(self, name):
        return next((e for e in self.m.entries() if e[0] == name), None) if self.known() else None

    def call(self, fn, text, a1, d1):
        """(carry, {register part: value})"""
        m = self.m
        name = text[:11].decode("ascii", "replace") if text else ""
        if fn == R.INIT:
            if m is None:
                self.put(a1, b"NOT_EXIST__\0")
                return 1, {"D0.W": 0, "D1.W": 0}
            self.put(a1, b"SEGA_CD_ROM\0" if self.known() else b"UNFORMAT___\0")
            return (0, {"D0.W": m.blocks // 64}) if self.known() else (1, {"D0.W": m.blocks // 64, "D1.W": 1})
        if fn == R.STAT:
            self.put(a1, b"SEGA_CD_ROM\0")
            return 0, {"D0.W": max(m.free(), 0) if m else 0, "D1.W": m.counter(0x18) if m else 0}
        if fn == R.FORMAT:
            if m is None:
                return 1, {}
            m.b[-64:] = formatted(len(m.b))[-64:]
            return 0, {}
        if fn == R.DIR:
            if not self.known():
                return 0, {}
            match = [e for e in m.entries() if all(p == ord("*") or p == c or b"*" in text[:i] for i, (p, c) in enumerate(zip(text[:11], e[0].encode())))]
            rest = match[d1 >> 16:]
            self.put(a1, b"".join(n.encode() + bytes([mode]) + struct.pack(">HH", start, size) for n, mode, start, size in rest[:d1 & 0xFFFF]))
            return int(len(rest) > (d1 & 0xFFFF)), {}
        e = self.entry(name)
        flag, size = (text[11], be16(text, 12)) if fn in (R.WRITE, R.VERIFY) else (0, 0)
        unit = 64 if flag == 0 else 32
        if fn == R.WRITE:
            if not self.known() or size > m.free() + (e[3] if e else 0):
                return 1, {}
            if e:
                m.delete(name)
            m.append(name, flag, self.source(a1, unit * size))
            return 0, {}
        if e is None:
            return 1, {"D0.W": 0} if fn == R.VERIFY else {}
        if fn == R.SERCH:
            return 0, {"D0.W": e[3], "D1.B": e[1], "A0": 0x600000 + 128 * e[2]}
        if fn == R.READ:
            self.put(a1, m.read(name)[1])
            return 0, {"D0.W": e[3], "D1.B": e[1]}
        if fn == R.DEL:
            m.delete(name)
            return 0, {}
        same = (e[1], e[3]) == (flag, size) and m.read(name)[1] == self.source(a1, unit * size)
        return (0, {}) if same else (1, {"D0.W": 0xFFFF})

    @staticmethod
    def source(address, length):
        return bytes(length) if address == R.ZEROS else R.source(address - R.SOURCE, length)


class Disc:
    def __init__(self, tmp, case):
        self.tmp, self.case, self.disc = tmp, case, tmp / case
        self.expect = json.loads(subprocess.run([sys.executable, str(ROOT / "tools" / "sega_cd_ram_cart_fixture.py"), "build", "--case", case, "--out", str(self.disc)],
                                                check=True, capture_output=True, text=True).stdout)
        out, done, status = build_program(tmp, self.disc, case)
        check(status.get("program") is not None, f"{case}: the program builds" + ("" if status.get("program") else ": " + (done.stdout + done.stderr)[-300:]))
        self.program = out / status.get("program", "program")

    def args(self, image):
        path = self.tmp / "in.bin"
        if image is None:
            return []
        path.write_bytes(image)
        return ["--ram-cartridge", str(path)]

    def run(self, image, *extra):
        dump, out = self.tmp / "dump", self.tmp / "out.bin"
        dump.mkdir(exist_ok=True)
        for old in [*dump.glob("*.bin"), *self.tmp.glob("out.bin")]:
            old.unlink()
        args = self.args(image)
        report = run(self.program, self.disc, "--dump-dir", str(dump), *args, *(["--ram-cartridge-out", str(out)] if image is not None else []), *extra)
        work = (dump / "work_ram.bin").read_bytes() if (dump / "work_ram.bin").exists() else bytes(65536)
        return report, work, out.read_bytes() if out.exists() else None

    def model(self, label, image):
        """One run held against the model, call by call."""
        report, work, after = self.run(image)
        service, expect, wrong = Service(image), self.expect, []
        for k, (fn, text, a1, d1) in enumerate(R.sequence(self.case)):
            carry, want = service.call(fn, text, R.STR + 16 * k if a1 is None else a1, d1)
            at = expect["res"] + k * expect["rec"]
            sr, d0, d1_, a0 = be16(work, at), be32(work, at + 4), be32(work, at + 8), be32(work, at + 12)
            got = {"D0.W": d0 & 0xFFFF, "D1.W": d1_ & 0xFFFF, "D1.B": d1_ & 0xFF, "A0": a0}
            if sr & 0x1F != carry or any(got[key] != value for key, value in want.items()):
                wrong.append(f"call {k} {NAMES[fn]}: SR {sr:#x} {got}, expected carry {carry} {want}")
        check(report.get("result") == "idle" and be16(work, expect["done"]) == 0xA55A and not wrong, f"{label}: every call answers as the model ({report.get('result')}, {report.get('firmware', {}).get('fault')}, {wrong[:3]})")
        areas = [(at, size) for ats, size in ((expect["rbuf"], R.RBUF_BYTES), (expect["dirbuf"], R.DIRBUF_BYTES)) for at in ats] + [(expect["str"] + 16 * k, 12) for k, fn in enumerate(expect["sequence"]) if fn < 2]
        bad = [hex(at) for at, size in areas if work[at:at + size] != bytes(service.memory.get(i, 0) for i in range(at, at + size))]
        check(not bad, f"{label}: directory and read buffers and display strings hold the model's bytes and nothing else ({bad})")
        check([be32(work, expect["sentinels"] + 4 * i) for i in range(11)] == [0x11111111 * i for i in range(2, 8)] + [0x0A0A0000 + i * 0x101 for i in range(2, 7)], f"{label}: D2-D7 and A2-A6 survive")
        if image is not None:
            diff = [i // 64 for i in range(len(image)) if after is None or after[i] != service.m.b[i]][:4]
            check(after is not None and not diff, f"{label}: the cartridge equals the format model byte for byte (first differing blocks {diff})")
            check(report.get("ram_cartridge", {}).get("bytes") == len(image) and report["ram_cartridge"]["write_enabled"] is False, f"{label}: it is left write-protected ({report.get('ram_cartridge')})")
        return report, work, after


def files(size, count=2):
    m = BramModel(formatted(size))
    for name, mode, data in (("SAVE_PROT__", 0xFF, R.source(0x100, 96)), ("SAVE_THIRD_", 0x00, R.source(0, 128)))[:count]:
        m.append(name, mode, data)
    return m


def main(tmp):
    cart = Disc(tmp, "cart")
    results = {size: cart.model(f"a blank cartridge of {size >> 10} KiB", bytes(size)) for size in SIZES}
    report, _, written = results[0x20000]
    base = run(cart.program, cart.disc, *cart.args(bytes(0x20000)))
    for extra in (["--slice-ticks", "1000000000"], ["--slice-ticks", "123456789011"], ["--slice-seed", "1"], ["--slice-seed", "99"]):
        check(run(cart.program, cart.disc, *cart.args(bytes(0x20000)), *extra) == base, "the report (cartridge digest included) is the same under the partition " + " ".join(extra))

    vint = Disc(tmp, "cart_vint")
    report, work, after = vint.model("calls interrupted by V-INT", bytes(0x20000))
    check(be16(work, vint.expect["frames"]) >= 1 and after == written, f"the interrupts ran during the calls and changed nothing ({be16(work, vint.expect['frames'])} frames)")

    edit = Disc(tmp, "cart_edit")
    edit.model("a cartridge the program wrote before", written)
    edit.model("a cartridge of the Python model, 512 KiB", bytes(files(0x80000).b))

    every = Disc(tmp, "cart_all")
    report, _, _ = every.model("an empty slot", None)
    check("ram_cartridge" not in report, "an empty slot: the report has no cartridge")
    every.model("an unformatted cartridge", bytes(0x20000))
    full = Disc(tmp, "cart_full")
    full.model("a cartridge filled to the last block", formatted(0x4000))

    Disc(tmp, "cart_large").model("files of more than 255 blocks", formatted(0x20000))
    Disc(tmp, "cart_move").model("a delete in front of files of more than 255 blocks", formatted(0x20000))
    big, model = Disc(tmp, "cart_big"), BramModel(formatted(0x80000))
    for name, mode, blocks in R.BIG:
        size = blocks * (64 if mode == 0 else 32)
        model.append(name, mode, R.source(0, size) if name == "THIRD______" else bytes((i * 7 + blocks) & 0xFF for i in range(size)))
    big.model("large files at high block numbers", bytes(model.b))

    # damage: `cart_info` reads, `cart_edit` also writes
    info, good = Disc(tmp, "cart_info"), files(0x20000)
    _, clean, _ = info.model("an undamaged cartridge", bytes(good.b))
    records = slice(info.expect["res"], info.expect["res"] + info.expect["rec"] * len(info.expect["sequence"]))
    buffers = slice(R.RBUF & 0xFFFF, (R.DIRBUF & 0xFFFF) + 4 * R.DIRBUF_BYTES)

    def damaged(at, data, flip=False):
        m = bytearray(good.b)
        at %= len(m)
        m[at:at + len(data)] = bytes(a ^ b for a, b in zip(m[at:at + len(data)], data)) if flip else data
        return bytes(m)
    for label, image in (("one wrong byte in the directory", damaged(-128 + 9, b"\xFF", True)), ("one wrong byte in a protected file", damaged(128 + 17, b"\xFF", True)),
                         ("one wrong copy of a counter", damaged(-64 + 0x10, b"\x12\x34"))):
        report, work, after = info.run(image)
        check(work[records] == clean[records] and work[buffers] == clean[buffers] and after == image, f"{label}: read as if undamaged, the medium untouched")
    lost = {"a directory block beyond correction": (damaged(-128, b"\xA5" * 64), [0, 0, 1, 1, 1, 1, 1, 1]), "a protected data block beyond correction": (damaged(128, b"\xA5" * 64), [0, 0, 0, 0, 1, 0, 1, 0]),
            "a free counter without a majority": (damaged(-64 + 0x10, b"\x12\x34\x12\x34"), [0, 1, 0, 1, 1, 1, 1, 1]), "a file count without a majority": (damaged(-64 + 0x18, bytes(range(8))), [0, 1, 0, 1, 1, 1, 1, 1]),
            "another format's name": (damaged(-32 + 3, b"0"), [1, 0, 0, 1, 1, 1, 1, 1]), "no format name": (damaged(-32 + 3, b"a"), [1, 0, 0, 1, 1, 1, 1, 1])}
    for label, (image, want) in lost.items():
        report, work, after = info.run(image)
        got = [be16(work, info.expect["res"] + info.expect["rec"] * k) & 1 for k in range(len(want))]
        check(got == want and after == image, f"{label}: the calls that need it answer with the carry ({got})")
        if "data" in label:
            check(work[R.RBUF & 0xFFFF:(R.RBUF & 0xFFFF) + R.RBUF_BYTES] == bytes(R.RBUF_BYTES), f"{label}: none of it reaches the caller")
    at = info.expect["str"]
    for label, text, kind in (("another format's name", b"SEG0_CD_ROM\0", 2), ("no format name", b"UNFORMAT___\0", 1)):
        _, work, _ = info.run(lost[label][0])
        check(work[at:at + 12] == text and be16(work, info.expect["res"] + 10) == kind, f"{label}: BRMINIT says which ({work[at:at + 12]}, {be16(work, info.expect['res'] + 10)})")

    def counters(free, count):
        m = files(0x20000)
        m.put_counters(free, count)
        return bytes(m.b)
    right = good.free(), good.counter(0x18)
    for label, image in (("free counter too high", counters(right[0] + 3, right[1])), ("free counter too low", counters(right[0] - 3, right[1])), ("file count too low", counters(right[0], right[1] - 1)),
                         ("more files than the medium can hold", counters(right[0], 0x7FFF))):
        _, work, after = edit.run(image)
        writes = [be16(work, edit.expect["res"] + edit.expect["rec"] * k) & 1 for k, fn in enumerate(edit.expect["sequence"]) if fn in (R.WRITE, R.DEL)]
        check(be16(work, edit.expect["done"]) == 0xA55A and writes == [1, 1, 1] and after == image, f"{label}: no write, overwrite or delete, the medium is byte-identical ({writes})")

    # the device without the firmware; a 16 KiB cartridge
    device = Disc(tmp, "cart_device")
    want = [0x01, 0x01, 0xFF01, 0xFF, 0x01, 0x01, 0xA1, 0xFF, 0xFFB2, 0xFFC3FFD4, 0xA1, 0xB2, 0xE5, 0x01, 0xFF01, 0xFF01, 0xE6, 0xFFE6FFB2, 0x00, 0x81, 0x99, 0x99, 0x02]
    report, work, after = device.run(bytes(0x4000))
    reads = [be32(work, device.expect["res"] + 4 * k) for k in range(len(want))]
    check(len(want) == len(device.expect["reads"]) and reads == want, f"device: write-enabled at power-on, identification, odd lane, mirrors and write protection ({[hex(x) for x in reads]})")
    check(after == b"\x99\xB2\xC3\xD4" + bytes(0x4000 - 4), "device: the memory holds the writes the register let through")
    for size in SIZES[1:]:
        _, work, _ = device.run(bytes(size))
        ident, top = be32(work, device.expect["res"] + 4), be32(work, device.expect["res"] + 4 * 10)
        check(ident == SIZES.index(size) + 1 and top == 0, f"device: {size >> 10} KiB: identification {ident}, no mirror at 16 KiB")
    report, work, _ = device.run(None)
    plain = [be32(work, device.expect["res"] + 4 * k) for k in range(len(want))]
    check(report.get("result") == "idle" and "ram_cartridge" not in report and plain[6] != 0xA1 and plain[1] != 1, f"device: an empty slot is open bus, its writes go nowhere ({[hex(x) for x in plain[:7]]})")

    # the options
    for size in (0, 1, 0x2000, 0x3FFF, 0x4001, 0x6000, 0x7FFFF, 0x80001, 0x100000):
        r = run(device.program, device.disc, *device.args(bytes(size)), "--ram-cartridge-out", str(tmp / "never.bin"))
        check(r.get("result") == "ram_cartridge_refused" and r.get("error") == "length" and not (tmp / "never.bin").exists(), f"a cartridge file of {size} bytes is refused and nothing is written ({r})")
    r = run(device.program, device.disc, "--ram-cartridge", str(tmp / "missing.bin"))
    check(r.get("result") == "ram_cartridge_refused" and r.get("error") == "unreadable", f"a missing cartridge file is refused ({r})")
    done = subprocess.run([str(device.program), "--disc-dir", str(device.disc), "--instruction-budget", "1000", "--ram-cartridge-out", str(tmp / "never.bin")], capture_output=True, timeout=60)
    check(done.returncode == 2 and not (tmp / "never.bin").exists(), "an output without a cartridge is a usage error")

    for case in R.FAULTS:
        disc = Disc(tmp, case)
        r, _, _ = disc.run(formatted(0x4000))
        fault = r.get("firmware", {}).get("fault") or {}
        check(r.get("stop", {}).get("class") == "firmware_fault" and all(fault.get(key) == value for key, value in disc.expect["fault"].items()), f"{case}: the typed fault {disc.expect['fault']} ({fault})")


with tempfile.TemporaryDirectory() as t:
    main(pathlib.Path(t))
print(f"{len(failures)} failure(s)")
sys.exit(1 if failures else 0)
