#!/usr/bin/env python3
"""One boot-ROM library call (or a short sequence) under an original BIOS on an independent emulator, with every effect measured (SEG-154-T008,
docs/testing/sega-cd-native-firmware-reference.md). A library used by tools/sega_cd_reference_check.py and by hand; nothing here runs in the product build or CI.

The probe disc is written for this project. Its program fills VRAM, CRAM, VSRAM and a work RAM window with address-derived patterns, runs the setup, loads the registers, calls the entry and stores
all registers. `effects()` is the difference between the memories after the call and the patterns. The security block an original BIOS wants is taken from the operator's own image; the disc, the BIOS
and the dumps stay in ignored local storage.
"""
import json
import pathlib
import struct
import subprocess
import sys
import threading

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import sega_cd_fixture_disc as F  # noqa: E402
import sega_cd_native_firmware_fixture as N  # noqa: E402
from sega_cd_native_mainlib_fixture import vdp_cmd  # noqa: E402

LOCK = threading.Lock()
REGS, DONE, WIN, WIN_END = 0xFFC000, 0xFFC0FE, 0xFF8000, 0xFFC000
DATA = 0x8F00                 # offset of the program's tables in the IP area is free; tables follow the code
NAMES = [f"D{i}" for i in range(8)] + [f"A{i}" for i in range(8)]
VDP_DATA, VDP_CTRL = 0xC00000, 0xC00004


def pattern(address):
    return (address * 0x9E37 + 0x1234) & 0xFFFF


class Variant:
    """An original BIOS to compare with. `<local>/variants.json` describes the operator's images: {name: {"system": directory with bios_CD_<region>.bin, "security": file, "region": "U" | "E" | "J",
    "press": [frames "from-to" START is held], "profile": the native firmware profile to compare with it ("us-model1")}}. Without it the US 1.10 one of the documentation. Every variant's probe program lies at the same address: a shorter security block is filled up."""
    LENGTH = 0x584

    def __init__(self, local, name="us110"):
        table = json.loads((local / "variants.json").read_text()) if (local / "variants.json").exists() else {}
        spec = table.get(name) or {"system": "sys", "security": "security-us.bin", "region": "U", "press": ["600-640"]}
        self.name, self.region, self.profile = name, spec["region"], spec.get("profile", "us-model1")
        self.system, self.press = local / spec["system"], spec["press"]
        block = (local / spec["security"]).read_bytes()
        gap = self.LENGTH - len(block)
        self.prefix = block if gap == 0 else block + struct.pack(">HH", 0x6000, gap - 2) + bytes(gap - 4)   # BRA.W over the filler
        self.bios = next(self.system.glob("bios_CD_?.bin"))

    def pads(self):
        return [x for p in self.press for x in ("--pad", p + ":80")]

    def sub_case(self, case):
        """The sub program of a case's disc, the same on both sides. A Japanese security block takes the sub's bus, which a STOPped sub does not grant (ADR 0371), so the default program loops instead
        (the Japanese originals never start it)."""
        return busy_sub if self.region == "J" and case == "boot" else case

    def native(self, local, name):
        """The native side's directory of that name: one per firmware profile, shared by the BIOS revisions compared with it."""
        return local / (name if self.profile == "us-model1" else f"{name}-native-{self.profile}")

    def dress(self, cue):
        """Give a disc that was built with the US block this variant's block and region."""
        track = cue.parent / "track01.bin"
        data = bytearray(track.read_bytes())
        data[0x200:0x200 + self.LENGTH] = self.prefix
        data[0x1F0:0x1F3] = self.region.ljust(3).encode("ascii")
        track.write_bytes(data)
        return cue


class Probe:
    """p = Probe(); p.m is the assembler; p.table(name, words); p.call(entry, D0=..., A1="name"); then run()."""

    def __init__(self, vram=True, window=True, baseline=False):
        self.m = m = F.Asm(F.ip_base())
        self.baseline = baseline
        self.tables, self.calls = [], 0
        m.move_sr(0x2700)                                          # IFL2 for about half a second: not every original has run the sub program's start by now, or raises IFL2 by itself
        m.move("w", F.imm(39), F.d(1))
        m.label("settle")
        m.move("b", F.imm(1), F.absl(0xA12000))
        m.move("w", F.imm(6000), F.d(0))
        m.label("settling")
        m.dbra(0, "settling")
        m.dbra(1, "settle")
        m.move("w", F.imm(0x8F02), F.absl(VDP_CTRL))
        if vram:
            self.fill(vdp_cmd("vram_w", 0), 0x8000)
            self.fill(vdp_cmd("cram_w", 0), 64)
            self.fill(vdp_cmd("vsram_w", 0), 40)
        if window:
            m.move("l", F.imm(WIN), F.a(0))
            m.move("w", F.imm((WIN_END - WIN) // 2 - 1), F.d(7))
            m.move("w", F.imm(pattern(0)), F.d(0))
            m.label("win")
            m.move("w", F.d(0), ("inc", 0))
            m.immop("add", "w", (0x9E37 * 2) & 0xFFFF, F.d(0))
            m.dbra(7, "win")

    def fill(self, command, words):
        m, name = self.m, f"fill{len(self.m.words)}"
        m.move("l", F.imm(command), F.absl(VDP_CTRL))
        m.move("w", F.imm(words - 1), F.d(7))
        m.move("w", F.imm(pattern(0)), F.d(0))
        m.label(name)
        m.move("w", F.d(0), F.absl(VDP_DATA))
        m.immop("add", "w", (0x9E37 * 2) & 0xFFFF, F.d(0))
        m.dbra(7, name)

    def table(self, name, words):
        self.tables.append((name, words))

    def poke(self, size, value, address):
        self.m.move(size, F.imm(value), F.absl(address))

    def call(self, entry, keep=True, **regs):
        """Registers not named get D<i>=$D<call>00D<i>, A<i>=$A<call>00A<i>. The registers after the call go to REGS + $40 * n."""
        m, n = self.m, self.calls
        for i in range(8):
            v = regs.get(f"D{i}", 0xD00000D0 + (n << 16) + i)
            m.move("l", F.imm(v), F.d(i))
        for i in range(7):
            v = regs.get(f"A{i}", 0xA00000A0 + (n << 16) + i)
            m.move("l", F.imm(v), F.a(i))
        target = "nothing" if self.baseline else entry
        m.jsr(F.absl(target) if not isinstance(target, tuple) else target)
        if keep:
            m.w(0x48F9, 0xFFFF)                                    # MOVEM.L D0-A7,(xxx).L
            m.lw(REGS + 0x40 * n)
            m.w(0x40F9)                                            # MOVE SR,(xxx).L
            m.lw(REGS + 0x200 + 2 * n)
            self.calls += 1

    def image(self):
        m = self.m
        m.move("w", F.imm(0xA55A), F.absl(DONE))
        m.label("halt")
        m.bra("halt")
        m.label("nothing")
        m.rts()
        for name, words in self.tables:
            m.label(name)
            m.w(*words)
        return m.assemble()

    def disc(self, out, sub_case="boot"):
        with LOCK:                                                 # the sub program's end is a module setting of the fixture
            N.SUB_HOOK = sub_case if callable(sub_case) else None
            sp = N.sp_program(case="boot" if callable(sub_case) else sub_case)
            N.SUB_HOOK = None
        area, _ = F.system_area(self.image(), sp, "PROBE")
        out.mkdir(parents=True, exist_ok=True)
        (out / "track01.bin").write_bytes(area + bytes(2048 * 300))
        (out / "disc.cue").write_text('FILE "track01.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n')
        return out / "disc.cue"


class Result:
    def __init__(self, out, labels, calls):
        self.out, self.labels = out, labels
        r = lambda name: (out / name).read_bytes() if (out / name).exists() else b""
        self.work, self.vram, self.vsram, self.vdp = r("work_ram.bin"), r("vram.bin"), r("vsram.bin"), r("vdp_regs.bin")
        self.cram = [((c & 7) << 1) | ((c >> 3 & 7) << 5) | ((c >> 6 & 7) << 9) for c in struct.unpack("<64H", r("cram.bin")[:128])] if r("cram.bin") else []
        if not self.cram and r("cram_be.bin"):
            self.cram = [v & 0xEEE for v in struct.unpack(">64H", r("cram_be.bin")[:128])]
        self.regs = [struct.unpack_from(">16I", self.work, (REGS & 0xFFFF) + 0x40 * n) for n in range(calls)]
        self.sr = [struct.unpack_from(">H", self.work, (REGS & 0xFFFF) + 0x200 + 2 * n)[0] for n in range(calls)]
        info = json.loads((out / "regs.json").read_text()) if (out / "regs.json").exists() else {}
        self.comm = [info["gate_array"][7] >> 8] + info["gate_array"][8:16] if info else []   # main's flags and COMCMD0-7
        self.done = self.work[DONE & 0xFFFF:][:2] == b"\xa5\x5a"

    def word(self, address):
        return struct.unpack_from(">H", self.work, address & 0xFFFF)[0]

    @staticmethod
    def runs(data, first, changed):
        out, o = [], 0
        while o < len(data):
            if changed(o):
                s = o
                while o < len(data) and changed(o):
                    o += 1
                out.append((first + s, first + o, bytes(data[s:o])))
            else:
                o += 1
        return out

    def effects(self):
        """Changed byte runs of each memory as (first, end, bytes)."""
        pat = lambda o: (pattern(o & ~1) >> (0 if o & 1 else 8)) & 0xFF
        w = self.work[WIN & 0xFFFF:WIN_END & 0xFFFF]
        out = {"vram": self.runs(self.vram, 0, lambda o: self.vram[o] != pat(o)), "window": self.runs(w, WIN, lambda o: w[o] != pat(o)),
               "cram": [(i, c) for i, c in enumerate(self.cram) if c != pattern(2 * i) & 0xEEE],
               "vsram": [(i, v) for i, v in enumerate(struct.unpack(">40H", self.vsram[:80])) if (v ^ pattern(2 * i)) & 0x7FF] if self.vsram else []}
        return {k: v for k, v in out.items() if v}


def reference(probe, local, tag, variant, frames=3000, pads=(), sub_case="boot", extra=()):
    out = local / ("probe-" + variant.name) / tag
    sub_case = variant.sub_case(sub_case)
    cue = variant.dress(probe.disc(out, sub_case))
    args = [str(local / "reference"), str(variant.system), str(local / "save"), str(cue), str(frames), str(out), "--until", "%X=A55A" % (DONE & 0xFFFF), *variant.pads()]
    for p in pads:
        args += ["--pad", p]
    subprocess.run(args + list(extra), check=True, timeout=300, capture_output=True)
    return Result(out, probe.m.labels, probe.calls)


NOT_STARTED = "the original's sub processor never started the disc's sub program while this main program ran"


def sub_started(out):
    """Whether the reference run installed the sub program's entry table: _USERCALL0 ($5F28, JMP abs.L) leads into the program at $6000. The Japanese originals leave it to something a real disc does
    and the probe does not (ADR 0371): a case that needs the sub program then compares nothing, and its verdict is `not_comparable`, never `equal`."""
    return struct.unpack_from(">I", (out / "prg_ram.bin").read_bytes(), 0x5F2A)[0] >= 0x6000


def native_comm(out):
    data = (out / "main_comm.bin").read_bytes() if (out / "main_comm.bin").exists() else bytes(18)
    return [data[0]] + list(struct.unpack(">8H", data[2:18]))


def busy_sub(c):
    """The end of a sub program that stays runnable: the status word the fixture's own end writes, then a loop."""
    c.move("w", F.imm(0x5A5A), F.absl(0xFF8022))
    c.label("busy_sub")
    c.bra("busy_sub")


def native(probe, local, tag, tool, variant, pads=(), sub_case="boot", budget=60000000, extra=(), reuse=False):
    """The same disc, for the variant's region, under the native firmware of the variant's profile in our generated program. `reuse`: the dumps of the last run."""
    sub_case = variant.sub_case(sub_case)
    out = variant.native(local, "native") / tag
    if reuse and (out / "work_ram.bin").exists():
        probe.disc(out, sub_case)                                  # its labels
        result = Result(out, probe.m.labels, probe.calls)
        result.comm, result.report = native_comm(out), {}
        return result
    cue = variant.dress(probe.disc(out, sub_case))
    for old in list(out.glob("*.bin")):
        if old.name != "track01.bin":
            old.unlink()
    root = HERE.parent
    subprocess.run([str(tool), "sega-cd", "build", "--firmware", "native", "--firmware-profile", variant.profile, "--cue", str(cue), "--output", str(out / "build"), "--runtime-dir", str(root), "--cc", "cc", "--budget", "3000000",
                    "--cache-dir", str(local / "cache")], capture_output=True, text=True, timeout=900)
    status = json.loads((out / "build" / "status.json").read_text())
    script = out / "in.txt"
    script.write_text("segarecomp-input-script 1\n" + "".join(f"{p}\n" for p in pads))
    done = subprocess.run([str(out / "build" / status.get("program", "program")), "--disc-dir", str(out), "--instruction-budget", str(budget), "--input-script", str(script), "--dump-dir", str(out), *extra],
                          capture_output=True, text=True, timeout=300)
    result = Result(out, probe.m.labels, probe.calls)
    result.comm = native_comm(out)
    result.report = json.loads(done.stdout) if done.stdout.startswith("{") else {"raw": done.stdout[-300:] + done.stderr[-300:]}
    return result


def ram_changes(result, base):
    """Work RAM bytes that differ from the baseline run (every call replaced by a bare return), without the register records and the stack below the program's level."""
    a, b = result.work, base.work
    skip = lambda o: (REGS & 0xFFFF) <= o < (REGS & 0xFFFF) + 0x300 or 0xFC00 <= o < 0xFCFC or o < 0x8000 or (WIN & 0xFFFF) <= o < (WIN_END & 0xFFFF)
    return Result.runs(a, 0xFF0000, lambda o: a[o] != b[o] and not skip(o))


def write_results(path, section, rows, variant):
    """Replace one section of the committed results file: verdicts by case for the firmware version of this source tree and the BIOS used. No difference is spelled out."""
    import hashlib
    import re
    abi = (HERE.parent / "platforms" / "sega-cd" / "runtime" / "scd_native_abi.h").read_text()
    version = ".".join(re.search(rf"#define SCD_NATIVE_VERSION_{part} (\d+)", abi).group(1) for part in ("MAJOR", "MINOR", "PATCH"))
    data = json.loads(path.read_text()) if path.exists() else {}
    if data.get("firmware_version") != version:
        data = {"schema": 1, "firmware_version": version, "sections": {}}                # results of another version say nothing about this one
    data["sections"][f"{section}/{variant.name}"] = {"bios_sha256": hashlib.sha256(variant.bios.read_bytes()).hexdigest(), "machine": "Genesis Plus GX", "cases": {r["case"]: r["verdict"] for r in rows}}
    path.write_text(json.dumps(data, indent=1) + "\n")


def show(result, limit=24, base=None):
    print("done", result.done, json.loads((result.out / "regs.json").read_text()) if not result.done else "")
    for n, regs in enumerate(result.regs):
        print(f"call {n}: sr {result.sr[n]:04x} " + " ".join(f"{NAMES[i]}={v:x}" for i, v in enumerate(regs) if v != ((0xD00000D0 if i < 8 else 0xA00000A0) + (n << 16) + i % 8)))
    for memory, runs in result.effects().items():
        if memory in ("cram", "vsram"):
            print(memory, [(i, f"{v:x}") for i, v in runs][:64])
            continue
        merged = []
        for a, b, d in runs:                                       # a byte that equals its pattern by chance does not split a run
            if merged and a - merged[-1][1] <= 2:
                merged[-1][1] = b
            else:
                merged.append([a, b])
        data = result.vram if memory == "vram" else result.work
        print(memory, len(merged), [(f"{a:x}-{b:x}", data[(a & 0xFFFF):(b & 0xFFFF) or 0x10000][:limit].hex(" ", 2)) for a, b in merged][:40])
    print("vdp", result.vdp[:24].hex(" "))
    if base is not None:
        print("ram", [(f"{a:x}", d[:limit].hex(" ", 2)) for a, b, d in ram_changes(result, base)][:40])
