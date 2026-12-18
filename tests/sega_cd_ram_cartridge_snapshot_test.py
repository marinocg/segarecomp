#!/usr/bin/env python3
"""ADR 0372: snapshots of a machine with a backup RAM cartridge. Host, log and comparisons are tests/sega_cd_snapshot_test.py's, the sweeps and forgeries tests/sega_cd_native_snapshot_test.py's.

  - snapshot and restore windows over _mburam calls on a 512 KiB cartridge (some of them taken inside a call) leave every state, picture and RAM equal to a run that never restored; a state carries the
    cartridge's memory and write-protect register, and loads in another process;
  - a state with a cartridge is refused without one, with one of another size, and the other way round;
  - impossible states with a correct digest are refused and leave the machine unchanged.
usage: sega_cd_ram_cartridge_snapshot_test.py <segarecomp> <cc> <source-root>
"""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_native_snapshot_test as N  # noqa: E402  (same arguments)
import sega_cd_ram_cart_fixture as R  # noqa: E402

S = N.S
SEC_CART, SIZE, BLOCKS = 21, 0x80000, 0x80000 // 64
FIXTURE = S.ROOT / "tools" / "sega_cd_ram_cart_fixture.py"
CALL = N.FIELDS["mburam_blocks"][0]
LOADED = N.FIELDS["mburam_name_11"][0] + 1                       # inside a call: a byte per block loaded, a byte per block changed, then the 64 bytes of each such block


def big():
    m = N.BramModel(N.backup_ram_tool.formatted_empty(SIZE))
    for name, mode, blocks in R.BIG:
        m.append(name, mode, bytes((i * 7 + blocks) & 0xFF for i in range(blocks * (64 if mode == 0 else 32))))
    return bytes(m.b)


def main():
    with tempfile.TemporaryDirectory(prefix="scd-cart-snap-") as tmp:
        tmp = pathlib.Path(tmp)
        image = tmp / "cartridge.bin"
        image.write_bytes(big())
        plain = N.build(tmp, "cart_busy", FIXTURE)
        with_cart = lambda path: {**plain, "args": [*plain["args"], "--ram-cartridge", str(path)]}
        prog = with_cart(image)
        ref, frames = N.sweep(tmp, prog, "cart_busy", 4, 80)

        # ---- states at every frame of the run ----
        S.session(prog, [line for k in range(2, frames - 1) for line in ("%d snap 1" % k, "%d dump 1 %s" % (k, tmp / ("s%d.scd" % k)))] + ["%d quit" % (frames - 1)], 0, tmp, "dump")
        states = {k: (tmp / ("s%d.scd" % k)).read_bytes() for k in range(2, frames - 1) if (tmp / ("s%d.scd" % k)).exists()}
        value = lambda data, name: N.field(data, "mburam_" + name)
        inside = {k: d for k, d in states.items() if value(d, "busy")}
        seen = {(value(d, "busy") - 1, value(d, "phase")) for d in inside.values()}
        S.check(len(inside) >= 2 and len(seen) >= 2, "%d of %d states are inside an _mburam call, as (selector, phase): %s" % (len(inside), len(states), sorted(seen)))
        carts = {k: d[S.sections(d)[SEC_CART][0]:][:S.sections(d)[SEC_CART][1]] for k, d in states.items()}
        S.check(all(len(c) == 5 + SIZE and int.from_bytes(c[:4], "little") == SIZE for c in carts.values()) and len({c[5:] for c in carts.values()}) >= 2 and {c[4] & 1 for c in carts.values()} >= {0},
                "every state carries the size, the write-protect register and the memory, and the memory changes over the run")

        # ---- a new directory block flushed before its call ends (an empty medium, a first file of 7 blocks) ----
        empty = tmp / "empty.bin"
        empty.write_bytes(bytes(N.backup_ram_tool.formatted_empty(0x20000)))
        flush = {**N.build(tmp, "cart_flush", FIXTURE)}
        flush["args"] = [*flush["args"], "--ram-cartridge", str(empty)]
        S.session(flush, [line for k in range(2, 80) for line in ("%d snap 1" % k, "%d dump 1 %s" % (k, tmp / ("f%d.scd" % k)))] + ["80 quit"], 0, tmp, "flush")
        dumped = [tmp / ("f%d.scd" % k) for k in range(2, 80) if (tmp / ("f%d.scd" % k)).exists()]
        _, obs = S.session(flush, [line for f in dumped for line in ("1 slurp 1 %s" % f, "1 validate 1")] + ["2 quit"], 0, tmp, "flush-validate")
        texts = [x for x in obs["S"] if "validate" in x] if obs else []
        flushing = sum(1 for f in dumped if value(f.read_bytes(), "busy") and value(f.read_bytes(), "index") % 8 != 0)
        S.check(len(dumped) > 40 and len(texts) == len(dumped) and all(" ok" in t for t in texts) and flushing > 0,
                "every one of %d states of a repeated first write loads (%s)" % (len(dumped), [t for t in texts if " ok" not in t][:2]))

        # ---- another process, another cartridge file: the state's contents count ----
        blank = tmp / "blank.bin"
        blank.write_bytes(bytes(SIZE))
        deep = max(inside)
        _, other = S.session(with_cart(blank), ["1 slurp 1 %s" % (tmp / ("s%d.scd" % deep)), "2 restore 1", "%d quit" % (frames - 1)], 0, tmp, "load")
        S.check(other is not None and " ok" in other["S"][-1] and max(other["H"]) >= frames - 2, "a state from inside a call loads in a process with other cartridge contents (%s)" % (other["S"] if other else None))
        later = {kind: {k: v[-1:] for k, v in other[kind].items() if k > deep} if kind in ("H", "R") else other[kind] for kind in other} if other else None
        S.check(bool(later and later["H"]), "it runs on")
        S.consistent(later, ref, "and continues as the reference", kinds=("H", "R"))

        # ---- presence and size are part of what a state belongs to ----
        small = tmp / "small.bin"
        small.write_bytes(bytes(0x20000))
        S.session(plain, ["5 snap 1", "5 dump 1 %s" % (tmp / "none.scd"), "6 quit"], 0, tmp, "none")
        S.check(SEC_CART not in S.sections((tmp / "none.scd").read_bytes()), "a machine without a cartridge has no such section")
        for label, p, path in (("with a cartridge, into a machine without", plain, tmp / ("s%d.scd" % deep)), ("without a cartridge, into a machine with one", prog, tmp / "none.scd"),
                               ("of a 512 KiB cartridge, into a machine with 128 KiB", with_cart(small), tmp / ("s%d.scd" % deep))):
            _, obs = S.session(p, ["4 slurp 3 %s" % path, "5 restore 3", "7 quit"], 0, tmp, "foreign")
            texts = [x for x in obs["S"] if "restore 3" in x] if obs else []
            S.check(len(texts) == 1 and " ok" not in texts[0], "a state %s is refused (%s)" % (label, texts))
            S.check(obs is not None and len(obs["H"]) >= 6 and all(len(set(v)) == 1 for v in obs["H"].values()), "  ... and the machine runs on")

        # ---- impossible states ----
        def refused(where, data, changes):
            start, cart = S.sections(data)[N.SEC_NATIVE][0], S.sections(data)[SEC_CART][0]
            for label, edits in changes.items():
                bad = bytearray(data)
                for at, blob in edits:
                    at = cart - 1 - at if at < 0 else start + at         # negative: -1 - offset in the cartridge section
                    bad[at:at + len(blob)] = blob
                if bytes(bad) == data:
                    S.check(False, "%s: %s changes nothing" % (where, label))
                    continue
                (tmp / "bad.scd").write_bytes(S.sha_fix(bad))
                _, obs = S.session(prog, ["4 slurp 3 %s" % (tmp / "bad.scd"), "5 validate 3", "5 restore 3", "9 quit"], 0, tmp, "bad")
                texts = [x for x in obs["S"] if "validate 3" in x or "restore 3" in x] if obs else []
                S.check(len(texts) == 2 and all("values the console cannot have" in x for x in texts), "%s: refused (%s): %s" % (where, label, [x.split(" ", 4)[-1][:60] for x in texts]))
                S.check(obs is not None and all(v[0] == ref["H"][k][0] for k, v in obs["H"].items() if k in ref["H"]), "%s: refused (%s): the machine is unchanged" % (where, label))
        word = lambda name, v: (N.FIELDS["mburam_" + name][0], v.to_bytes(4, "little"))
        idle = next(d for k, d in sorted(states.items()) if not value(d, "busy") and value(d, "initialized"))
        refused("between calls", idle, {"another size in the cartridge's section": [(-1, (0x20000).to_bytes(4, "little"))], "an initialization that is neither": [word("initialized", 2)], "a selector that does not exist": [word("busy", 10)]})
        early = next(d for k, d in sorted(states.items()) if N.field(d, "main_phase") < 15) if any(N.field(d, "main_phase") < 15 for d in states.values()) else None
        S.check(early is not None, "a state from inside main's bootstrap")
        if early:
            refused("during the boot", early, {"a cartridge service before the program": [word("initialized", 1)]})
        for (fn, phase) in sorted(seen):
            data = next(d for k, d in sorted(inside.items()) if (value(d, "busy") - 1, value(d, "phase")) == (fn, phase))
            base = N.FIELDS["mburam_name_0"][0]
            section = data[S.sections(data)[N.SEC_NATIVE][0]:][:S.sections(data)[N.SEC_NATIVE][1]]
            loaded, dirty = section[LOADED:LOADED + BLOCKS], section[LOADED + BLOCKS:LOADED + 2 * BLOCKS]
            present = [i for i in range(BLOCKS) if loaded[i] or dirty[i]]
            changes = {"a medium of another size": [word("blocks", 2048)], "a selector that does not exist": [word("busy", 10)], "a phase that does not exist": [word("phase", 9)], "a call before BRMINIT": [word("initialized", 0)] if fn else [word("initialized", 2)],
                       "a terminator in the name": [(base + 11, b"\1")], "a load flag that is none": [(LOADED + BLOCKS - 1, b"\2")]}
            if loaded[BLOCKS - 1]:
                changes["a footer that was never loaded"] = [(LOADED + BLOCKS - 1, b"\0"), (LOADED + 2 * BLOCKS - 1, b"\1")] if not dirty[BLOCKS - 1] else [(LOADED + BLOCKS - 1, b"\0")]
            if phase == 1 and len(present) > 1 and BLOCKS - 1 in present:         # (a lost footer alone is a possible state: nothing more is loaded then)
                at = LOADED + 2 * BLOCKS + 64 * present.index(BLOCKS - 1)
                changes["a footer that does not describe what was loaded"] = [(at + 0x18, bytes(range(8)))]
            if phase == 7:
                at = LOADED + 2 * BLOCKS + 64 * present.index(BLOCKS - 1)
                changes["a free counter that contradicts the directory"] = [(at + 0x10, b"\x00\x03" * 4)]
            refused("_mburam selector %d phase %d" % (fn, phase), data, changes)
    print("%d failure(s)" % len(S.failures))
    return 1 if S.failures else 0


if __name__ == "__main__":
    sys.exit(main())
