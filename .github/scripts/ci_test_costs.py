#!/usr/bin/env python3
"""Refresh tests/ci_test_costs.cmake, the per-test durations that balance the CI shards.

usage: ci_test_costs.py <job log>...

Each argument is the log of one finished Linux job of the `ci` workflow (`gh api repos/<owner>/<repo>/actions/jobs/<id>/logs`), from one or,
better, several green runs without the compiler cache (the full tier). The new cost of a test is the median of its durations in those logs. A
test that is absent from them keeps its entry, and one that takes less than MIN_LISTED seconds needs none (see SEGARECOMP_CI_DEFAULT_COST).
"""
import collections
import pathlib
import re
import statistics
import sys

TABLE = pathlib.Path(__file__).resolve().parents[2] / "tests" / "ci_test_costs.cmake"
MIN_LISTED = 5
RESULT = re.compile(r"Test\s+#\d+: (\S+) \.+\s+Passed\s+([0-9.]+) sec")
HEADER = """\
# Seconds each CI test takes beside three others on a 4-core Linux runner, without the compiler cache. ci_shards.cmake balances the shards with it;
# a stale entry only unbalances them. Generated: run .github/scripts/ci_test_costs.py on the job logs of a full CI run instead of editing by hand
# (a new test may be added with an estimate). Unlisted tests are taken to be short.
set(SEGARECOMP_CI_TEST_COSTS
"""


def read_table(text):
    return {name: int(cost) for name, cost in re.findall(r"^  ([A-Za-z0-9_]+)=([0-9]+)$", text, re.M)}


def measured(logs):
    seen = collections.defaultdict(list)
    for log in logs:
        for name, seconds in RESULT.findall(log):
            seen[name].append(float(seconds))
    return {name: statistics.median(values) for name, values in seen.items()}


def render(table):
    return HEADER + "".join("  %s=%d\n" % item for item in sorted(table.items())) + ")\n"


def update(table, times):
    merged = dict(table)
    for name, seconds in times.items():
        if seconds >= MIN_LISTED:
            merged[name] = round(seconds)
        else:
            merged.pop(name, None)
    return merged


def main(paths):
    if not paths:
        print(__doc__)
        return 2
    times = measured(pathlib.Path(p).read_text(encoding="utf-8", errors="replace") for p in paths)
    table = read_table(TABLE.read_text(encoding="utf-8")) if TABLE.exists() else {}
    TABLE.write_text(render(update(table, times)), encoding="utf-8", newline="\n")
    print("%d measured tests, %d listed" % (len(times), len(read_table(TABLE.read_text(encoding="utf-8")))))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
