#!/usr/bin/env python3
"""Reference conformance of the native firmware's backup RAM cartridge service, _mburam (SEG-154, ADR 0372, docs/testing/sega-cd-native-firmware-reference.md).

    sega_cd_reference_cart_check.py --local <ignored directory> --tool <segarecomp> [--report <json>] [--results <json>] [--variant <name>] [--details] [case ...]

The discs of tools/sega_cd_ram_cart_fixture.py run under the operator's original BIOS on the independent emulator and under the native firmware, each with the same cartridge image, or none.

The rules, fixed before the comparison:
  * every call: the carry. Carry clear: the results of its selector (BRMINIT D0.W; BRMSTAT D0.W and D1.W; BRMSERCH D0.W, D1.B, A0.L; BRMREAD D0.W, D1.B). Carry set: BRMINIT D0.W and D1.W, BRMSTAT D0.W
    and D1.W, BRMVERIFY D0.W. Not compared: what the original leaves in registers that are no result of the selector, BRMSTAT's D1.W without a cartridge among them;
  * the 12 bytes of the display string BRMINIT and BRMSTAT leave at A1;
  * the device case: every value read, and the medium byte for byte;
  * D2-D7 and A2-A6 after the whole sequence, the directory and read buffers, byte for byte;
  * the medium: every block in use (files, directory, footer); block 0, free blocks and the empty half of the last directory block of an odd number of files hold leftovers (the original leaves a deleted
    entry there, the native firmware writes zeros); and the write-protect state at the end.
A case that differs on purpose has its reason in ACCEPTED and is reported as `accepted` when exactly the named items differ. Only names, verdicts and counts are reported.
"""
import argparse
import concurrent.futures
import json
import pathlib
import struct
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import sega_cd_backup_ram as B  # noqa: E402
import sega_cd_fixture_disc as F  # noqa: E402
import sega_cd_ram_cart_fixture as R  # noqa: E402
import sega_cd_reference_cdbios_check as C  # noqa: E402
import sega_cd_reference_probe as P  # noqa: E402
from sega_cd_bram_model import BramModel  # noqa: E402

NAMES = ["BRMINIT", "BRMSTAT", "BRMSERCH", "BRMREAD", "BRMWRITE", "BRMDEL", "BRMFORMAT", "BRMDIR", "BRMVERIFY"]
CLEAR = {R.INIT: ("D0.W",), R.STAT: ("D0.W", "D1.W"), R.SERCH: ("D0.W", "D1.B", "A0"), R.READ: ("D0.W", "D1.B")}
SET = {R.INIT: ("D0.W", "D1.W"), R.STAT: ("D0.W", "D1.W"), R.VERIFY: ("D0.W",)}


def files(size):
    m = BramModel(B.formatted_empty(size))
    m.append("SAVE_PROT__", 0xFF, R.source(0x100, 96))
    m.append("SAVE_THIRD_", 0x00, R.source(0, 128))
    return m


def big(size=0x80000):
    m = BramModel(B.formatted_empty(size))
    for name, mode, blocks in R.BIG:
        unit = 64 if mode == 0 else 32
        data = bytes((i * 7 + blocks) & 0xFF for i in range(unit * blocks))
        m.append(name, mode, data if name != "THIRD______" else R.source(0, unit * blocks))
    return bytes(m.b)


def footer(*patches, size=0x20000):
    m = files(size)
    for at, data in patches:
        m.b[size - 64 + at:size - 64 + at + len(data)] = data
    return bytes(m.b)


def damaged(block, at, mask, size=0x20000):
    """A block of the files' medium (negative: from the end) with bytes inverted from `at` on."""
    m = files(size)
    for i, x in enumerate(mask):
        m.b[64 * (block % m.blocks) + at + i] ^= x
    return bytes(m.b)


# case: (sequence of the fixture, cartridge image or None)
CASES = {
    "device": ("cart_device", lambda: bytes(0x4000)),
    "blank-16k": ("cart", lambda: bytes(0x4000)), "blank-32k": ("cart", lambda: bytes(0x8000)), "blank-64k": ("cart", lambda: bytes(0x10000)), "blank-128k": ("cart", lambda: bytes(0x20000)),
    "blank-256k": ("cart", lambda: bytes(0x40000)), "blank-512k": ("cart", lambda: bytes(0x80000)), "interrupted": ("cart_vint", lambda: bytes(0x20000)),
    "edit-16k": ("cart_edit", lambda: bytes(files(0x4000).b)), "edit-128k": ("cart_edit", lambda: bytes(files(0x20000).b)),
    "none": ("cart_all", None), "unformatted": ("cart_all", lambda: bytes(0x20000)),
    "full": ("cart_full", lambda: B.formatted_empty(0x4000)), "big": ("cart_big", big), "large": ("cart_large", lambda: B.formatted_empty(0x20000)), "move": ("cart_move", lambda: B.formatted_empty(0x20000)),
    "read": ("cart_info", lambda: footer()),
    "version": ("cart_info", lambda: footer((0x2C, b"XXXX"))), "name-tail-1": ("cart_info", lambda: footer((0x34, b"X" * 12))), "name-tail-3": ("cart_info", lambda: footer((0x30, b"X" * 8))),
    "name-tail-4": ("cart_info", lambda: footer((0x30, b"X" * 12))), "other-format": ("cart_info", lambda: footer((0x23, b"0"))), "other-end": ("cart_info", lambda: footer((0x2B, b"X"))),
    "no-name": ("cart_info", lambda: footer((0x23, b"a"))), "volume": ("cart_info", lambda: footer((0, b"HELLO"))),
    "counter-1-bad": ("cart_info", lambda: footer((0x10, b"\x12\x34"))), "counter-last-bad": ("cart_info", lambda: footer((0x16, b"\x12\x34"), (0x1A, b"\x55\x55"))),
    "counter-2-2": ("cart_info", lambda: footer((0x10, b"\x12\x34\x12\x34"))), "files-bad": ("cart_info", lambda: footer((0x18, bytes(range(8))))),
    "directory-byte": ("cart_info", lambda: damaged(-2, 9, b"\xFF")), "directory-lost": ("cart_info", lambda: damaged(-2, 0, b"\xA5" * 64)),
    "data-byte": ("cart_info", lambda: damaged(2, 17, b"\xFF")), "data-lost": ("cart_info", lambda: damaged(2, 0, b"\xA5" * 64)),
}
# The native firmware reads files only from a medium whose footer is right, and never hands out data that failed its check.
FILES = ("call 3 (BRMSERCH): C", "call 3 (BRMSERCH): D0.W", "call 3 (BRMSERCH): D1.B", "call 3 (BRMSERCH): A0", "call 4 (BRMREAD): C", "call 4 (BRMREAD): D1.B", "call 5 (BRMREAD): C", "call 5 (BRMREAD): D0.W",
         "call 5 (BRMREAD): D1.B", "call 6 (BRMVERIFY): C", "call 7 (BRMVERIFY): C", "directory buffer 0", "read buffer 0", "read buffer 1")
NO_FORMAT = ("BRMINIT has reported no Sega format; the original goes on to find files there, the native firmware does not", FILES)
ACCEPTED = {
    "name-tail-4": NO_FORMAT, "other-format": NO_FORMAT, "other-end": NO_FORMAT, "no-name": NO_FORMAT,
    "counter-2-2": ("BRMSTAT has reported a lost counter; the original goes on to find files there, the native firmware does not", FILES),
    "directory-lost": ("an unreadable directory block: the original lists what it decoded, the native firmware answers with the carry", ("call 2 (BRMDIR): C", "directory buffer 0")),
    "move": ("a delete in front of files of 256 blocks or more, which the bulletins tell developers to avoid: the original does not move them right, the native firmware does", ("call 14 (BRMSERCH): A0", "medium: 257 blocks")),
    "data-lost": ("both answer with the carry; the original has already copied the undecodable data", ("read buffer 0",)),
}


def rows(work, expect):
    out = []
    for k, fn in enumerate(expect["sequence"]):
        sr, d0, d1, a0 = struct.unpack_from(">HxxIII", work, expect["res"] + k * expect["rec"])
        out.append({"C": sr & 1, "D0.W": d0 & 0xFFFF, "D1.B": d1 & 0xFF, "D1.W": d1 & 0xFFFF, "A0": a0, "string": work[expect["str"] + 16 * k:expect["str"] + 16 * k + 12]})
    return out


def in_use(image):
    m = BramModel(image)
    free, n = m.free(), m.counter(0x18)
    if m.b[-32:-20] != b"SEGA_CD_ROM\0" or n < 0 or free < -1:
        return range(m.blocks)
    directory = (n + 1) // 2
    return list(range(1, m.blocks - 2 - free - n // 2)) + list(range(m.blocks - 1 - directory, m.blocks))


def same_block(a, b, i):
    """Both media agree on block i, the last directory block judged by the entry it holds."""
    if a.b[64 * i:64 * i + 64] == b.b[64 * i:64 * i + 64]:
        return True
    n = a.counter(0x18)
    if n % 2 == 0 or i != a.dir_block(n - 1):
        return False
    halves = [m.decode(m.b[64 * i:64 * i + 64]) for m in (a, b)]
    return None not in halves and halves[0][16:] == halves[1][16:]


def compare(expect, works, media, protect):
    different = []
    done = [w[expect["done"]:expect["done"] + 2] == b"\xA5\x5A" for w in works]
    if not all(done):
        return [("the sequence does not complete", done[0], done[1])]
    if expect["reads"]:
        ats = [(k, expect["res"] + 4 * k) for k in range(len(expect["reads"]))]
        return [(f"read {k}", works[0][at:at + 4].hex(), works[1][at:at + 4].hex()) for k, at in ats if works[0][at:at + 4] != works[1][at:at + 4]] + ([("medium", "", "")] if media[0] != media[1] else [])
    a, b = (rows(w, expect) for w in works)
    for k, fn in enumerate(expect["sequence"]):
        keys = ("C",) + (SET if a[k]["C"] else CLEAR).get(fn, ()) + (("string",) if fn in (R.INIT, R.STAT) else ())
        for key in keys:
            if key == "D1.W" and fn == R.STAT and media[0] is None:
                continue
            if a[k][key] != b[k][key]:
                different.append((f"call {k} ({NAMES[fn]}): {key}", a[k][key], b[k][key]))
    for name, ats, size in (("directory buffer", expect["dirbuf"], R.DIRBUF_BYTES), ("read buffer", expect["rbuf"], R.RBUF_BYTES), ("registers", [expect["sentinels"]], 44)):
        for i, at in enumerate(ats):
            if works[0][at:at + size] != works[1][at:at + size]:
                different.append((f"{name} {i}", works[0][at:at + size].hex(), works[1][at:at + size].hex()))
    if media[0] is not None:
        models = [BramModel(m) for m in media]
        blocks = [i for i in in_use(media[0]) if not same_block(*models, i)]
        if blocks:
            different.append((f"medium: {len(blocks)} blocks", blocks[:8], ""))
        if protect[0] != protect[1]:
            different.append(("write protection", *protect))
    return different


def run_case(name, local, tool, variant, reuse):
    case, image = CASES[name]
    shared, home = variant.native(local, "cart") / name, local / ("cart-" + variant.name) / name
    with P.LOCK:                                                   # the assembler's IP prefix and the fixture's SP are module settings
        expect = json.loads(json.dumps(R.build(case, shared)))
        R.build(case, home)
    medium = shared / "cartridge.bin"
    if image is not None:
        medium.write_bytes(image())
    C.run_reference(home / "disc.cue", local, home / "reference", variant, 9000, ("--until", "%X=A55A" % expect["done"], "--cart", str(medium) if image is not None else "none"))
    out = shared / "native"
    final = out / "final.bin"
    report = C.run_native(shared / "disc.cue", local, out, tool, variant, 2000000000, ("--ram-cartridge", str(medium), "--ram-cartridge-out", str(final)) if image is not None else (), reuse=reuse)
    if report:
        (out / "report.json").write_text(json.dumps(report))
    report = json.loads((out / "report.json").read_text())
    if report.get("firmware", {}).get("fault"):
        return [("native stops", "", json.dumps(report["firmware"]["fault"]))]
    works = [(d / "work_ram.bin").read_bytes() for d in (home / "reference", out)]
    if image is None:
        return compare(expect, works, (None, None), (0, 0))
    regs = json.loads((home / "reference" / "regs.json").read_text())
    return compare(expect, works, ((home / "reference" / "cart.bin").read_bytes(), final.read_bytes()), (regs["cart_write"] & 1, int(report["ram_cartridge"]["write_enabled"])))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--local", required=True, type=pathlib.Path)
    ap.add_argument("--tool", required=True, type=pathlib.Path)
    ap.add_argument("--report", type=pathlib.Path)
    ap.add_argument("--results", type=pathlib.Path, help="the committed results file to update (a run of every case)")
    ap.add_argument("--variant", default="us110", help="which original BIOS of <local>/variants.json")
    ap.add_argument("--reuse-native", action="store_true", help="compare with the native dumps of the last run")
    ap.add_argument("--jobs", type=int, default=6)
    ap.add_argument("--details", action="store_true", help="print both sides of a difference (local diagnosis only)")
    ap.add_argument("case", nargs="*")
    args = ap.parse_args(argv)
    local, tool = args.local.resolve(), args.tool.resolve()
    F.IP_PREFIX = (local / "security-us.bin").read_bytes()
    variant = P.Variant(local, args.variant)
    names = args.case or list(CASES)
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = dict(zip(names, pool.map(lambda n: run_case(n, local, tool, variant, args.reuse_native), names)))
    out = []
    for name, different in results.items():
        reason, items = ACCEPTED.get(name, ("", ()))
        verdict = "equal" if not different else "accepted" if items and {d[0] for d in different} == set(items) else "different"
        out.append({"case": name, "verdict": verdict, **({"reason": reason} if verdict == "accepted" else {}), **({"differences": [d[0] for d in different]} if different else {})})
        print(json.dumps(out[-1]))
        if args.details:
            for what, a, b in different:
                print("   ", what, "\n      reference", a, "\n      native   ", b)
    count = {v: sum(r["verdict"] == v for r in out) for v in ("equal", "accepted", "different")}
    if args.report:
        args.report.write_text(json.dumps({"schema": 1, "cases": len(out), "verdicts": count, "results": out}, indent=1) + "\n")
    if args.results and not args.case:
        P.write_results(args.results, "mburam", out, variant)
    print(json.dumps({"cases": len(out), **count}))
    return 1 if count["different"] else 0


if __name__ == "__main__":
    sys.exit(main())
