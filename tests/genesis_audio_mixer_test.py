#!/usr/bin/env python3
"""SEG-032-T009 (ADR 0075, contract section 11): the deterministic Genesis audio mixer against an INDEPENDENT reference.

The real genesis_mixer.c is driven with scripted native deliveries (tests/tools/genesis_mixer_harness.c). The expected stream is computed
here by a separate, brute-force implementation of the frozen definition (per-window scan, Python integers) and by hand-computed
constants. Proved:
  * silence, a constant PSG level, a PSG square tone, a constant and a varying FM level, the DAC step, saturation (with the clip
    counter), the empty-window rule, the DC policy (a constant FM offset is kept: no DC removal), and the window boundaries
    (T_k = ceil(k x 53,693,175 / 44,100); a native exactly at T_k belongs to window k) equal the reference sample for sample;
  * the digest, frame count and every frame are independent of the order and chunking of the deliveries (YM-first, PSG-first,
    interleaved, shuffled in blocks) and of when the consumer reads the ring;
  * the ring drops the OLDEST frames on overrun, counts them, and neither the digest nor the observer sink sees the drop;
  * the frame-range digest equals a digest over that range alone; non-monotonic input and a source running too far ahead fault closed;
  * mutation controls (wrong output rate, swapped channels, wrong PSG gain, truncation replaced by rounding) are told apart by the digest.
usage: genesis_audio_mixer_test.py <cc> <source-root>
"""
import bisect
import hashlib
import pathlib
import random
import subprocess
import sys
import tempfile

cc, root = sys.argv[1], pathlib.Path(sys.argv[2]).resolve()
failures = []

MASTER, RATE = 53693175, 44100
YM_PERIOD, PSG_PERIOD, PSG_FULL, PSG_SCALE = 1008, 240, 131068, 16800


def check(ok, label):
    print("%-5s %s" % ("ok" if ok else "FAIL", label))
    if not ok:
        failures.append(label)


# ---------------------------------------------------------------- the independent reference
def trunc_div(a, n):
    return -((-a) // n) if a < 0 else a // n


def clip16(v):
    return max(-32768, min(32767, v))


def reference(ym, psg, rate=RATE, scale=PSG_SCALE, swap=False, rounding=False, gain=(195, 128), dc=True, weighted=True):
    """Returns (frames[(l, r)], clipped) for the natives (start, ...)."""
    def window(k):
        return -(-k * MASTER // rate)

    def mean(events, starts, period, lo, hi, channels):
        """Time-weighted mean over [lo, hi) of natives holding their value for `period` ticks; None when none covers it."""
        total, ticks = [0] * channels, 0
        for e in events[bisect.bisect_left(starts, lo - period + 1):bisect.bisect_left(starts, hi)]:
            w = min(e[0] + period, hi) - max(e[0], lo) if weighted else int(e[0] >= lo)
            if w > 0:
                ticks += w
                total = [t + v * w for t, v in zip(total, e[1:])]
        if not ticks:
            return None
        return [trunc_div(t + (ticks // 2 if rounding else 0), ticks) for t in total]

    ym = [(s, clip16(l), clip16(r)) for s, l, r in ym]
    ym_starts, psg_starts = [e[0] for e in ym], [e[0] for e in psg]
    wm = min((ym[-1][0] + YM_PERIOD) if ym else 0, (psg[-1][0] + PSG_PERIOD) if psg else 0)
    frames, clipped = [], 0
    last_ym, last_psg = (0, 0), 0
    level = None
    k = 0
    while window(k + 1) <= wm:
        lo, hi = window(k), window(k + 1)
        y = mean(ym, ym_starts, YM_PERIOD, lo, hi, 2)
        p = mean(psg, psg_starts, PSG_PERIOD, lo, hi, 1)
        if y is not None:
            last_ym = tuple(trunc_div(v * gain[0], gain[1]) for v in y)
        if p is not None:
            last_psg = p[0] * scale // PSG_FULL
        mixed = [last_ym[0] + last_psg, last_ym[1] + last_psg]
        if level is None:
            level = [v * 512 for v in mixed]
        out = []
        for ch in (0, 1):
            v = mixed[ch] - level[ch] // 512 if dc else mixed[ch]
            level[ch] += v
            c = clip16(v)
            clipped += c != v
            out.append(c)
        frames.append(tuple(reversed(out)) if swap else tuple(out))
        k += 1
    return frames, clipped


def digest_of(frames):
    h = hashlib.sha256()
    for l, r in frames:
        h.update(l.to_bytes(2, "little", signed=True) + r.to_bytes(2, "little", signed=True))
    h.update(len(frames).to_bytes(8, "little"))
    return h.hexdigest()


# ---------------------------------------------------------------- the harness
def build(tmp):
    exe = tmp / "mixer_harness"
    rt = root / "platforms/genesis/runtime"
    done = subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic", "-O1", "-I", str(rt),
                           "-I", str(root / "libs/device/sega/psg/include"), "-I", str(root / "libs/device/sega/ym2612/include"),
                           str(root / "tests/tools/genesis_mixer_harness.c"), str(rt / "genesis_mixer.c"),
                           str(rt / "runtime.c"), "-o", str(exe)], text=True, capture_output=True)
    assert done.returncode == 0, done.stderr
    return exe


class Harness:
    def __init__(self, tmp):
        self.tmp, self.exe, self.n = tmp, build(tmp), 0

    def run(self, lines, frames=True):
        self.n += 1
        path = self.tmp / ("s%d.txt" % self.n)
        path.write_text("\n".join(lines) + "\nend\n")
        out = subprocess.run([str(self.exe), str(path)] + (["frames"] if frames else []), text=True, capture_output=True, check=True).stdout
        res = {"F": [], "D": [], "W": {}}
        for ln in out.splitlines():
            parts = ln.split()
            if parts[0] == "F":
                res["F"].append((int(parts[1]), int(parts[2])))
            elif parts[0] == "D":
                res["D"].append((int(parts[1]), int(parts[2])))
            elif parts[0] == "W":
                res["W"][int(parts[1])] = int(parts[2])
            elif parts[0] == "MIX":
                res["mix"] = dict(p.split("=") for p in parts[1:])
        return res


def natives(span, ym_fn, psg_fn):
    ym = [(t, *ym_fn(t // YM_PERIOD)) for t in range(0, span, YM_PERIOD)]
    psg = [(t, psg_fn(t // PSG_PERIOD)) for t in range(0, span, PSG_PERIOD)]
    return ym, psg


def script(ym, psg, order="ym-first"):
    y = ["ym %d %d %d" % e for e in ym]
    p = ["psg %d %d" % e for e in psg]
    if order == "ym-first":
        return y + p
    if order == "psg-first":
        return p + y
    out, i, j = [], 0, 0
    while i < len(y) or j < len(p):  # interleaved by start time
        if j >= len(p) or (i < len(y) and ym[i][0] <= psg[j][0]):
            out.append(y[i]); i += 1
        else:
            out.append(p[j]); j += 1
    return out


def block_shuffled(ym, psg, seed):
    rnd = random.Random(seed)
    y = ["ym %d %d %d" % e for e in ym]
    p = ["psg %d %d" % e for e in psg]
    out, i, j = [], 0, 0
    while i < len(y) or j < len(p):
        take = rnd.randint(1, 9)
        if rnd.random() < 0.5 and i < len(y):
            out += y[i:i + take]; i += take
        elif j < len(p):
            out += p[j:j + take]; j += take
        else:
            out += y[i:i + take]; i += take
    return out


def main():
    with tempfile.TemporaryDirectory(prefix="segarecomp-mixer-") as d:
        tmp = pathlib.Path(d)
        h = Harness(tmp)
        SPAN = 60000  # ~49 output frames

        # ---- hand-computed constants (independent of the reference code above) ----
        w = h.run(["window 0", "window 1", "window 2", "window %d" % RATE, "window 100000"], frames=False)["W"]
        check(w[0] == 0 and w[1] == 1218 and w[2] == 2436 and w[RATE] == MASTER and w[100000] == -(-100000 * MASTER // RATE),
              "window starts: T_0 = 0, T_1 = ceil(1217.5) = 1218, T_2 = ceil(2435.06) = 2436, T_44100 = one second of master ticks")
        cases = {
            "silence (YM idle 0, PSG level 0)": (lambda i: (0, 0), lambda i: 0),
            "a constant PSG level is removed by the DC blocker": (lambda i: (0, 0), lambda i: PSG_FULL),
            "a constant FM offset (the YM2612's idle output) is removed": (lambda i: (-310, 275), lambda i: 0),
            "a constant FM + PSG offset is removed": (lambda i: (1000, -1000), lambda i: PSG_FULL),
        }
        for name, (yf, pf) in cases.items():
            ym, psg = natives(SPAN, yf, pf)
            res = h.run(script(ym, psg))
            ref, clipped = reference(ym, psg)
            check(res["F"] == ref and len(ref) > 40 and set(res["F"]) == {(0, 0)} and clipped == 0 and int(res["mix"]["clipped"]) == 0, name)
        # levels: the value right after a step from silence is the whole step (the blocker has not moved yet), so the gains are visible
        step_at = 20000
        def step_of(yf, pf):
            ym, psg = natives(SPAN, lambda i: yf if i * YM_PERIOD >= step_at else (0, 0), lambda i: pf if i * PSG_PERIOD >= step_at else 0)
            res = h.run(script(ym, psg))
            assert res["F"] == reference(ym, psg)[0]
            return next(f for f in res["F"][step_at * RATE // MASTER + 2:])
        near = lambda got, want: all(0 <= w - g <= w // 256 + 1 if w >= 0 else 0 <= g - w <= -w // 256 + 1 for g, w in zip(got, want))
        check(near(step_of((0, 0), PSG_FULL), (16800, 16800)), "PSG full scale steps by 16,800 in both channels")
        check(near(step_of((0, 0), 65534), (8400, 8400)), "PSG half scale steps by 8,400")
        check(near(step_of((5376, -5376), 0), (8190, -8190)), "FM gain 195/128: one full-scale channel (5,376) steps by 8,190")
        ym, psg = natives(SPAN, lambda i: (32767, -32768) if i * YM_PERIOD >= step_at else (0, 0), lambda i: 0)
        res = h.run(script(ym, psg))
        ref, clipped = reference(ym, psg)
        check(res["F"] == ref and clipped > 0 and int(res["mix"]["clipped"]) == clipped and max(res["F"])[0] == 32767 and min(f[1] for f in res["F"]) == -32768,
              "saturation is clipped and counted per channel sample")
        ym, psg = natives(MASTER, lambda i: (0, 0), lambda i: PSG_FULL if i * PSG_PERIOD >= step_at else 0)
        res = h.run(script(ym, psg, "interleaved"))
        check(res["F"] == reference(ym, psg)[0] and res["F"][-1] == (0, 0) and res["F"][step_at * RATE // MASTER + 500][0] > 0,
              "a held PSG step decays to exactly zero")

        # ---- tones, DAC steps, windows with several natives and empty windows ----
        def psg_square(i):
            return PSG_FULL if (i // 7) % 2 else 0           # a square tone
        def fm_wave(i):
            v = int(20000 * ((i % 11) - 5) / 5)
            return (v, -v // 2)
        def dac_step(i):
            return (-12000, -12000) if i < 20 else (9000, 9000)
        for name, yf, pf in (("PSG tone", lambda i: (0, 0), psg_square), ("FM tone", fm_wave, lambda i: 0),
                             ("DAC step", dac_step, lambda i: 0), ("FM tone + PSG tone (clipping likely)", fm_wave, psg_square)):
            ym, psg = natives(900000, yf, pf)
            res = h.run(script(ym, psg))
            ref, clipped = reference(ym, psg)
            check(res["F"] == ref and res["mix"]["sha"] == digest_of(ref) and int(res["mix"]["frames"]) == len(ref) and int(res["mix"]["clipped"]) == clipped
                  and res["mix"]["nonsilent"] == "1" and int(res["mix"]["changes"]) >= 1, "%s: stream, digest, frame count and clip counter equal the reference (non-silent)" % name)
        ym, psg = natives(SPAN, lambda i: (500, 500), lambda i: 0)
        check(h.run(script(ym, psg))["mix"]["nonsilent"] == "0", "a constant stream (even a non-zero DC offset) is not non-silent")

        # empty window: a source with a gap repeats its last decimated value
        ym = [(t, 100, 100) for t in range(0, 40000, YM_PERIOD)]
        psg = [(t, PSG_FULL) for t in range(0, 6000, PSG_PERIOD)] + [(t, 0) for t in range(30000, 40000, PSG_PERIOD)]
        res = h.run(script(ym, psg))
        check(res["F"] == reference(ym, psg)[0] and res["F"][10] == (0, 0), "a window no native covers repeats the last decimated value of that source (PSG gap)")
        # weighting by covered ticks: window 0 is [0, 1218); the second native covers 210 of its ticks
        assert -(-2 * MASTER // RATE) == 2436
        ym = [(0, 0, 0), (1008, 1218, -1218)] + [(t, 1218, -1218) for t in range(2016, 6000, 1008)]
        psg = [(t, 0) for t in range(0, 6000, PSG_PERIOD)]
        res = h.run(script(ym, psg))
        # means: window 0 = 210 (x195/128 = 319), window 1 = 1218 (= 1855); frame 0 primes the blocker, so frame 1 is 1855 - 319
        check(res["F"][:2] == [(0, 0), (1536, -1536)], "a window is the mean of what each native covers of it (210 then 1218), truncated, then scaled")

        # ---- order / chunk independence ----
        ym, psg = natives(900000, fm_wave, psg_square)
        ref, clipped = reference(ym, psg)
        outs = {o: h.run(script(ym, psg, o), frames=False)["mix"] for o in ("ym-first", "psg-first", "interleaved")}
        for seed in range(6):
            outs["shuffled-%d" % seed] = h.run(block_shuffled(ym, psg, seed), frames=False)["mix"]
        check(len({(m["sha"], m["frames"], m["clipped"], m["changes"]) for m in outs.values()}) == 1 and outs["ym-first"]["sha"] == digest_of(ref),
              "digest, frame count and counters are independent of delivery order and chunking (%d variants)" % len(outs))
        # reading the ring in pieces changes nothing
        lines = script(ym, psg, "interleaved")
        mid = lines[: len(lines) // 2] + ["read 50"] + lines[len(lines) // 2:] + ["read 100000"]
        piece = h.run(mid, frames=False)
        check(piece["mix"]["sha"] == digest_of(ref) and piece["D"] == ref[: len(piece["D"])] and len(piece["D"]) == len(ref),
              "draining the consumer ring in pieces yields the whole stream in order and the same digest")

        # ---- frame count is a pure function of what was delivered ----
        ym, psg = natives(100000, lambda i: (0, 0), lambda i: 0)
        n_all = len(reference(ym, psg)[0])
        n_less = len(reference(ym[:-3], psg)[0])
        res = h.run(script(ym[:-3], psg), frames=False)
        check(int(res["mix"]["frames"]) == n_less and n_less < n_all, "a frame is produced only once both sources passed its window end (frames %d < %d)" % (n_less, n_all))

        # ---- ring overrun ----
        ym, psg = natives(MASTER, lambda i: (i % 3000, 0), lambda i: 0)  # one guest second
        res = h.run(script(ym, psg, "interleaved") + ["read 100000"])
        ref, _ = reference(ym, psg)
        dropped = len(ref) - 8192
        check(int(res["mix"]["dropped"]) == dropped and len(res["D"]) == 8192 and res["D"] == ref[dropped:] and len(res["F"]) == len(ref)
              and res["mix"]["sha"] == digest_of(ref), "ring overrun: the oldest %d frames are dropped and counted; the observer sink and the digest still see all %d" % (dropped, len(ref)))

        # ---- range digest ----
        ym, psg = natives(900000, fm_wave, psg_square)
        ref, _ = reference(ym, psg)
        res = h.run(["range 100 50"] + script(ym, psg, "interleaved"), frames=False)
        sub = digest_of(ref[100:150])
        check(res["mix"]["range_sha"] == sub and res["mix"]["range_frames"] == "50" and res["mix"]["sha"] == digest_of(ref),
              "the frame-range digest equals a digest over that range alone; the run digest is unaffected")

        # ---- faults ----
        res = h.run(["ym 0 0 0", "ym 1008 0 0", "ym 1008 1 1", "psg 0 0"], frames=False)
        check(res["mix"]["fault"] == "2" and res["mix"]["frames"] == "0", "a native that starts before the previous one ended faults closed (non-monotonic)")
        ym, psg = natives(MASTER, lambda i: (0, 0), lambda i: 0)
        res = h.run(["ym %d 0 0" % t for t, _, _ in ym], frames=False)
        check(res["mix"]["fault"] == "1" and res["mix"]["frames"] == "0", "a source that runs 2,048 windows ahead of the other faults closed (the host must synchronize)")

        # ---- mutation controls ----
        ym, psg = natives(900000, lambda i: (fm_wave(i)[0] + i % 7 - 3, fm_wave(i)[1] - i % 5), psg_square)
        real = h.run(script(ym, psg, "interleaved"), frames=False)["mix"]["sha"]
        check(real == digest_of(reference(ym, psg)[0]), "control baseline: the reference digest equals the mixer's")
        for label, kwargs in (("wrong output rate (48,000 Hz)", {"rate": 48000}), ("swapped channels", {"swap": True}),
                              ("wrong PSG gain (8192 instead of 16800)", {"scale": 8192}), ("rounding instead of truncating means", {"rounding": True}),
                              ("unity FM gain", {"gain": (1, 1)}), ("no DC blocker", {"dc": False}), ("unweighted (start-in-window) means", {"weighted": False})):
            check(digest_of(reference(ym, psg, **kwargs)[0]) != real, "mutation control fails the comparison: %s" % label)
        print("METRIC mixer frames=%s clipped=%s span=%s sha_stable=%s" % (outs["ym-first"]["frames"], outs["ym-first"]["clipped"], outs["ym-first"]["span"],
                                                                   len({m["sha"] for m in outs.values()}) == 1))
    print("genesis audio mixer: %s" % ("FAILED (%d)" % len(failures) if failures else "ok"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
