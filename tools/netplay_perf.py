#!/usr/bin/env python3
"""ADR 0421: what online play costs and how it holds up, measured on a BUILT Genesis program (its output directory or its executable), on this computer alone.

  netplay_perf.py <program> [--seconds S] [--lines good,home,...] [--depths 1,4,8] [--delay N] [--pads P1 P2] [--jobs N] [--json OUT.json] [--keep DIR] [--compare OLDER.json]

Two parts, both from the program's own performance reports (docs/testing/performance-profiling.md):
  rehearsal  one program as fast as it goes, every frame put back N frames and run again: the time a correction of that depth takes, whether it fits into a frame, and whether the game (and its mods)
             comes out the same each time
  lines      two programs at the console's speed through a line made here, with a delay, a variation and a loss: the corrections, the waits and the traffic a player would have

Figures are observations of this computer, nothing is asserted; the exit status is 1 when a program did not run, the two came apart, or a rehearsed frame came out different. The programs run with the dummy video and
sound drivers, their own settings and saves, a finite --instruction-budget and a time limit. Nothing leaves the computer (loopback only). Needs Linux or macOS."""
import argparse
import heapq
import json
import os
import pathlib
import random
import select
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor

LINES = {   # one way: milliseconds, up to so many more, share lost
    "lan": (1, 1, 0.0), "good": (15, 4, 0.0), "home": (30, 10, 0.005), "far": (60, 15, 0.01), "wireless": (25, 40, 0.03), "bad": (90, 40, 0.08)}
BUDGET = 4_000_000_000   # finite (the largest the programs take is 32 bits), never reached: each run is ended after its seconds


class Line:
    """A UDP line to 127.0.0.1:<to> that is slow, uneven and loses datagrams. The same seed gives the same line."""

    def __init__(self, to, delay_ms, jitter_ms, loss, seed=1):
        self.to, self.delay, self.jitter, self.loss = ("127.0.0.1", to), delay_ms / 1e3, jitter_ms / 1e3, loss
        self.random = random.Random(seed)
        self.near, self.far = (socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(2))
        for s in (self.near, self.far):
            s.bind(("127.0.0.1", 0))
        self.port = self.near.getsockname()[1]
        self.stop = False
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def run(self):
        waiting, count, peer = [], 0, None
        while not self.stop:
            wait = min(0.05, max(0.0, waiting[0][0] - time.monotonic())) if waiting else 0.05
            for s in select.select([self.near, self.far], [], [], wait)[0]:
                try:
                    data, sender = s.recvfrom(4096)
                except OSError:
                    continue
                if s is self.near:
                    peer = sender
                count += 1
                if self.random.random() >= self.loss:
                    heapq.heappush(waiting, (time.monotonic() + self.delay + self.random.uniform(0, self.jitter), count, s is self.near, data))
            while waiting and waiting[0][0] <= time.monotonic():
                _, _, onward, data = heapq.heappop(waiting)
                try:
                    if onward:
                        self.far.sendto(data, self.to)
                    elif peer:
                        self.near.sendto(data, peer)
                except OSError:
                    pass

    def close(self):
        self.stop = True
        self.thread.join()
        self.near.close()
        self.far.close()


def presses(seed, frames=20000):
    """Buttons as a player presses them: held for a sixth of a second to a second, walking right most of the time. The same for the same seed. At most 1000 lines (the viewer reads 1024)."""
    r = random.Random(seed)
    at, out = 60, ["0 -"]
    while at < frames and len(out) < 1000:
        out.append(f"{at} {r.choice(['R', 'R', 'RB', 'RB', 'R', 'L', 'LB', 'D', 'B', '-', 'S' if at < 1200 else 'R'])}")
        at += r.randint(8, 60)
    return "\n".join(out) + "\n"


def free_port():
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Program:
    def __init__(self, game, directory, pads, **more):
        directory.mkdir(parents=True)
        self.report = directory / "report.json"
        (directory / "settings.cfg").write_text("video.widescreen=0\n")
        (directory / "pads").write_text(pads)
        env = {k: v for k, v in os.environ.items() if not k.startswith("SEGARECOMP_")}
        env.update(SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SDL_RENDER_DRIVER="software", SEGARECOMP_VIEWER_MUTE="1", SEGARECOMP_VIEWER_NO_STOP_SCREEN="1", SEGARECOMP_REWIND="off", HOME=str(directory),
                   XDG_CONFIG_HOME=str(directory / "config"), XDG_DATA_HOME=str(directory / "data"), SEGARECOMP_SAVE_DIR=str(directory), SEGARECOMP_VIEWER_SETTINGS=str(directory / "settings.cfg"),
                   SEGARECOMP_VIEWER_PAD_SCRIPT=str(directory / "pads"), SEGARECOMP_PERF_REPORT=str(self.report), **more)
        self.log = directory / "log"
        with open(self.log, "wb") as log:
            self.process = subprocess.Popen([str(game), "--instruction-budget", str(BUDGET)], env=env, cwd=directory, stdout=log, stderr=log)

    def end(self):
        if self.process.poll() is None:
            self.process.send_signal(signal.SIGTERM)   # the window is closed: the program writes its report

    def result(self):
        try:
            self.process.wait(timeout=20)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        try:
            r = json.loads(self.report.read_text())
            return r if r["runtime"]["outcome"] != "running" and r["runtime"]["frames"]["virtual"] > 0 else None   # a game may end by itself; "running" = it never came to an end
        except (OSError, ValueError, KeyError):
            return None

    def why(self):
        return self.log.read_text(errors="replace")[-600:]


def figures(report):
    """The part of a performance report this tool speaks about; times in milliseconds."""
    r = report["runtime"]
    frames = max(r["frames"]["virtual"], 1)
    spans = {s["name"][4:]: s for s in r["spans"] if s["name"].startswith("net_")}
    out = {"frames": frames, "seconds": round((r["wall_ns"] - r["paused_ns"]) / 1e9, 2), **{f"work_{k}": round(r["frame_work"][f"{k}_ns"] / 1e6, 3) for k in ("avg", "p95", "p99", "max")},
           "missed": r["pacing"]["missed_deadlines"], "net_ms_per_frame": round(sum(s["total_ns"] for s in spans.values()) / frames / 1e6, 4),
           "one": {k: round(s["total_ns"] / s["count"] / 1e6, 4) for k, s in spans.items() if s["count"]}}
    out["net"] = r.get("netplay", {})
    return out


def rehearse(game, directory, depth, seconds, pads):
    p = Program(game, directory, pads, SEGARECOMP_VIEWER_UNTHROTTLED="1", **({"SEGARECOMP_NET_REHEARSE": str(depth)} if depth else {}))
    time.sleep(seconds)
    p.end()
    r = p.result()
    return figures(r) if r else {"error": p.why()}


def online(game, directory, line, seconds, pads, delay):
    port = free_port()
    host = Program(game, directory / "host", pads[0], SEGARECOMP_VIEWER_UNTHROTTLED="0", SEGARECOMP_NET_HOST=str(port), SEGARECOMP_NET_DELAY=str(delay))
    between = Line(port, *line)
    time.sleep(0.5)
    join = Program(game, directory / "join", pads[1], SEGARECOMP_VIEWER_UNTHROTTLED="0", SEGARECOMP_NET_JOIN=f"127.0.0.1:{between.port}")
    time.sleep(seconds)
    host.end()
    join.end()
    out = {}
    for name, p in (("host", host), ("join", join)):
        r = p.result()
        out[name] = figures(r) if r else {"error": p.why()}
    between.close()
    out["apart"] = any("no longer the same" in p.log.read_text(errors="replace") for p in (host, join))
    return out


def table(rows):
    widths = [max(len(str(r[i])) for r in rows) for i in range(len(rows[0]))]
    return "\n".join("  " + "  ".join(str(c).ljust(w) if i == 0 else str(c).rjust(w) for i, (c, w) in enumerate(zip(r, widths))) for r in rows)


def text(d):
    out = []
    if d["rehearsal"]:
        rows = [("frames back", "frames", "work avg", "p95", "p99", "max ms", "save", "load", "one frame again", "different")]
        for depth, f in d["rehearsal"].items():
            if "error" in f:
                rows.append((depth, "did not run", *[""] * 8))
                continue
            one = f["one"]
            rows.append((depth if depth != "0" else "0 (plain)", f["frames"], *(f"{f['work_' + k]:.2f}" for k in ("avg", "p95", "p99", "max")), *(f"{one[k]:.3f}" if k in one else "-" for k in ("save", "load", "again")),
                         f["net"].get("frames_different", "-")))
        out += ["Rehearsal: every frame run again, as fast as it goes (a frame of the console lasts 16.7 ms)", table(rows), ""]
    if d["lines"]:
        rows = [("line (one way)", "side", "ping", "corrections/min", "frames again/s", "deepest", "waited ms/min", "net ms/frame", "work p99", "missed", "sent kB/s", "datagrams/s", "lost", "compared")]
        for name, pair in d["lines"].items():
            delay, jitter, loss = LINES[name]
            for side in ("host", "join"):
                f = pair[side]
                label = f"{name}: {delay} ms +{jitter}, {100 * loss:g}%" if side == "host" else ""
                n = f.get("net", {})
                if not n.get("frames"):
                    rows.append((label, side, "did not play", *[""] * 11))
                    continue
                s = n["frames"] / 59.92
                rows.append((label, side, n["ping_avg_ms"], f"{60 * n['rollbacks'] / s:.0f}", f"{n['frames_again'] / s:.1f}", n["deepest"], f"{60 * n['wait_ms'] / s:.0f}", f"{f['net_ms_per_frame']:.3f}", f"{f['work_p99']:.2f}",
                             f["missed"], f"{n['sent_bytes'] / s / 1000:.1f}", f"{n['sent'] / s:.0f}", n["missing"], n["checks"]))
        out += [f"Two programs at the console's speed, delay {d['delay']} (ping in ms)", table(rows), ""]
    return "\n".join(out)


def compare(old, new):
    rows = [("", "before", "after", "")]

    def row(label, a, b):
        if a is not None and b is not None:
            rows.append((label, f"{a:.3f}", f"{b:.3f}", f"{100 * (b - a) / a:+.0f}%" if a else ""))
    for depth, f in new["rehearsal"].items():
        g = old["rehearsal"].get(depth, {})
        if "error" not in f and "work_avg" in g:
            for k in ("avg", "p95", "p99"):
                row(f"rehearsal {depth}: work {k} ms", g["work_" + k], f["work_" + k])
            for k in f["one"]:
                row(f"rehearsal {depth}: one {k} ms", g["one"].get(k), f["one"][k])
    for name, pair in new["lines"].items():
        for side in ("host", "join"):
            f, g = pair[side], old["lines"].get(name, {}).get(side, {})
            if f.get("net", {}).get("frames") and g.get("net", {}).get("frames"):
                per = [x["net"]["frames"] / 1000 for x in (g, f)]
                for k, label in (("rollbacks", "corrections"), ("frames_again", "frames again"), ("wait_ms", "ms waited"), ("sent", "datagrams"), ("sent_bytes", "bytes sent")):
                    row(f"{name} {side}: {label} per 1000 frames", g["net"][k] / per[0], f["net"][k] / per[1])
                row(f"{name} {side}: net ms/frame", g["net_ms_per_frame"], f["net_ms_per_frame"])
    return "Before and after (runs differ by themselves: repeat before you believe a small difference)\n" + table(rows)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("program", type=pathlib.Path)
    ap.add_argument("--seconds", type=float, default=15.0, help="of each online run (a rehearsal takes a third)")
    ap.add_argument("--lines", default="lan,home,far,wireless", help=f"of {', '.join(LINES)}, or none")
    ap.add_argument("--depths", default="0,1,4,8", help="rehearsals: frames to go back, 0 = the plain game, or none")
    ap.add_argument("--delay", type=int, default=1, help="frames between a button and its effect")
    ap.add_argument("--pads", nargs=2, type=pathlib.Path, metavar=("P1", "P2"), help="files of '<frame> <buttons>' for the two players (default: made-up play)")
    ap.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 3), help="pairs at a time; rehearsals always run alone")
    ap.add_argument("--json", type=pathlib.Path)
    ap.add_argument("--keep", type=pathlib.Path, help="keep the reports (perf_report.py reads them) and logs in this new directory")
    ap.add_argument("--compare", type=pathlib.Path, help="an earlier --json")
    a = ap.parse_args(argv)
    if sys.platform == "win32":
        ap.error("needs Linux or macOS")
    game = (a.program / "game" if a.program.is_dir() else a.program).resolve()
    lines = [] if a.lines == "none" else a.lines.split(",")
    depths = [] if a.depths == "none" else [int(x) for x in a.depths.split(",")]
    if not game.is_file() or any(x not in LINES for x in lines) or any(not 0 <= x <= 8 for x in depths) or not 0 <= a.delay <= 8 or a.seconds < 2 or a.jobs < 1:
        ap.error("no such program, line, depth, delay or time")
    if a.keep and a.keep.exists():
        ap.error(f"{a.keep} exists")
    before = json.loads(a.compare.read_text()) if a.compare else None
    pads = [p.read_text() for p in a.pads] if a.pads else [presses(1), presses(2)]
    with tempfile.TemporaryDirectory(prefix="netplay-perf-") as t:
        base = a.keep.resolve() if a.keep else pathlib.Path(t)
        d = {"schema": "segarecomp.netplay-perf", "schema_version": 1, "delay": a.delay, "rehearsal": {str(n): rehearse(game, base / f"rehearsal-{n}", n, max(2.0, a.seconds / 3), pads[0]) for n in depths}}
        with ThreadPoolExecutor(a.jobs) as pool:
            jobs = {name: pool.submit(online, game, base / name, LINES[name], a.seconds, pads, a.delay) for name in lines}
            d["lines"] = {name: job.result() for name, job in jobs.items()}
    print(text(d))
    if before:
        print(compare(before, d))
    if a.json:
        a.json.write_text(json.dumps(d, indent=1) + "\n")
    bad = [f"rehearsal {n}: did not run: {f['error']}" for n, f in d["rehearsal"].items() if "error" in f] + [f"rehearsal {n}: {f['net']['frames_different']} frames came out different" for n, f in d["rehearsal"].items()
           if f.get("net", {}).get("frames_different")]
    bad += [f"{name}: {why}" for name, pair in d["lines"].items() for why in [*(f"the {s} did not play: {pair[s].get('error', '')}" for s in ("host", "join") if not pair[s].get("net", {}).get("frames")),
                                                                             *(["the two came apart"] if pair["apart"] else [])]]
    for line in bad:
        print("FAILED", line, file=sys.stderr)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
