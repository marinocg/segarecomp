#!/usr/bin/env python3
"""Report the slowest tests of a CI job, and refuse a new slow test that nobody listed.

usage: ci_slow_tests.py [--enforce] <CTest JUnit file>...

Writes a table to the job summary (GITHUB_STEP_SUMMARY, else standard output) and a warning for each test that took over twice its listed cost
(tests/ci_test_costs.cmake). With --enforce, a test without an entry that took longer than UNLISTED_LIMIT seconds fails the job: make it
shorter, or list it, so that the shards stay balanced and the cost shows in review.
"""
import os
import pathlib
import sys
import xml.etree.ElementTree as ElementTree

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from ci_test_costs import TABLE, read_table  # noqa: E402

UNLISTED_LIMIT = 120
WARN_ABOVE = 60
SHOWN = 15


def durations(paths):
    times = {}
    for path in paths:
        if not pathlib.Path(path).exists():   # that selection had no test, or CTest did not get that far
            continue
        for case in ElementTree.parse(path).getroot().iter("testcase"):
            times[case.get("name")] = max(float(case.get("time") or 0), times.get(case.get("name"), 0))
    return times


def assess(times, table):
    """Returns (tests over twice their listed cost, unlisted tests over the limit), slowest first."""
    order = sorted(times, key=lambda name: (-times[name], name))
    slower = [n for n in order if n in table and times[n] > WARN_ABOVE and times[n] > 2 * table[n]]
    unlisted = [n for n in order if n not in table and times[n] > UNLISTED_LIMIT]
    return slower, unlisted


def main(arguments):
    enforce = "--enforce" in arguments
    times = durations(a for a in arguments if a != "--enforce")
    table = read_table(TABLE.read_text(encoding="utf-8"))
    slower, unlisted = assess(times, table)
    lines = ["### Slowest tests (%d tests, %.0f s in total)" % (len(times), sum(times.values())), "", "| Test | Seconds | Listed cost |", "|---|---:|---:|"]
    for name in sorted(times, key=lambda n: (-times[n], n))[:SHOWN]:
        lines.append("| %s | %.0f | %s |" % (name, times[name], table.get(name, "")))
    text = "\n".join(lines) + "\n"
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a", encoding="utf-8") as out:
            out.write(text)
    else:
        print(text)
    for name in slower:
        print("::warning::%s took %.0f s, listed as %d s in tests/ci_test_costs.cmake" % (name, times[name], table[name]))
    for name in unlisted:
        print("::%s::%s took %.0f s and has no entry in tests/ci_test_costs.cmake: make it shorter or list its cost" % (
            "error" if enforce else "warning", name, times[name]))
    return 1 if enforce and unlisted else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
