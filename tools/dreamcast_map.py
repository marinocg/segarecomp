"""Completes a Dreamcast recompilation map by running the game: build, play, add the code a run stopped for, again.

  dreamcast_map.py --tool SEGARECOMP --disc GAME.chd --map MAP.json --runs RUNS.txt --work FOLDER [--cc CC] [--cxx CXX] [--jobs N]

MAP.json is made by `segarecomp dreamcast map-new` and changed in place. Every line of RUNS.txt is one run: options of the built program, such as
`--fields 6000 --pad 900:S --pad 910:-`. The runs are made at the same time; all must reach their end without a stop.
"""
import argparse
import concurrent.futures
import json
import pathlib
import re
import shlex
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
BASE = 0x8C010000


def save(path, doc):
    path.write_text(json.dumps(doc, separators=(",", ":")) + "\n")


def adopt(doc, text):
    """Takes what a run's stop says into the map. True if that was something new."""
    main = doc["main"][0]
    size = int(next(s for s in doc["sources"] if s["id"] == main["source"])["size"], 16)
    stop = re.search(r"^stop: missing code 0x([0-9a-f]{8}) ", text, re.M)
    if not stop:
        return False
    at = int(stop[1], 16)
    at = at & 0x1FFFFFFF | 0x80000000
    inside = lambda c: int(c["address"], 16) <= at < int(c["address"], 16) + int(c["length"], 16)
    if not (BASE <= at < BASE + size or any(map(inside, main["copies"]))):
        copy = re.search(r"^copy 0x([0-9a-f]+) 0x([0-9a-f]+) 0x([0-9a-f]+)$", text, re.M)
        if not copy:
            return False
        address, source, length = (int(copy[k], 16) for k in (1, 2, 3))
        for c in main["copies"]:  # up to the next one
            if address < int(c["address"], 16) < address + length:
                length = int(c["address"], 16) - address
        main["copies"] = sorted(main["copies"] + [{"address": hex(address), "offset": hex(source - BASE), "length": hex(length)}], key=lambda c: int(c["address"], 16))
        return True
    if at & 1 or hex(at) in main["roots"]:
        return False
    main["roots"] = sorted(main["roots"] + [hex(at)], key=lambda r: int(r, 16))
    return True


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("tool", "disc", "map", "runs", "work"):
        p.add_argument(f"--{name}", required=True, type=pathlib.Path)
    p.add_argument("--cc", default="cc")
    p.add_argument("--cxx", default="c++")
    p.add_argument("--jobs", type=int, default=4)
    p.add_argument("--timeout", type=int, default=3600, help="seconds for a run")
    a = p.parse_args()
    runs = [shlex.split(line, comments=True) for line in a.runs.read_text().splitlines() if line.strip() and not line.startswith("#")]
    a.work.mkdir(parents=True, exist_ok=True)

    def play(k):
        command = [next(f for f in a.work.iterdir() if f.stem == "program"), a.disc, "--instruction-budget", str(10 ** 13), "--sparse", "1", *runs[k]]
        ran = subprocess.run(command, capture_output=True, text=True, timeout=a.timeout)
        (a.work / f"run-{k}.txt").write_text(ran.stdout + ran.stderr)
        return ran.returncode, ran.stdout + ran.stderr

    for turn in range(200):
        built = subprocess.run([a.tool, "dreamcast", "build", "--disc", a.disc, "--map", a.map, "--output", a.work, "--runtime-dir", HERE.parent, "--cc", a.cc, "--cxx", a.cxx, "--optimize", "1"], capture_output=True, text=True)
        if built.returncode:
            sys.exit((built.stdout + built.stderr)[-3000:])
        doc = json.loads(a.map.read_text())
        with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
            results = list(pool.map(play, range(len(runs))))
        if all(code == 0 for code, _ in results):
            doc["provenance"]["evidence"] = "mixed"
            save(a.map, doc)
            print(f"turn {turn}: {len(runs)} runs without a stop; {len(doc['main'][0]['roots'])} roots, {len(doc['main'][0]['copies'])} copies")
            return
        new = [adopt(doc, text) for code, text in results if code]
        print(f"turn {turn}: {sum(code != 0 for code, _ in results)} runs stopped, {sum(new)} places new", flush=True)
        if not any(new):
            for k, (code, text) in enumerate(results):
                if code:
                    print(f"run {k} ({code}): " + "\n".join(line for line in text.splitlines() if line.startswith("stop") or code not in (3, 4)))
            sys.exit(1)
        save(a.map, doc)


if __name__ == "__main__":
    main()
