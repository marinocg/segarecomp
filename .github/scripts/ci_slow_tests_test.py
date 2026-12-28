#!/usr/bin/env python3
"""Checks of the test duration report and of the cost table updater."""
import pathlib
import tempfile
import unittest

from ci_slow_tests import assess, durations
from ci_test_costs import measured, read_table, render, update


class SlowTestsTest(unittest.TestCase):
    def test_reads_junit_and_ignores_a_missing_file(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "junit.xml"
            path.write_text('<testsuite><testcase name="a" time="1.5"/><testcase name="b" time="130"/></testsuite>', encoding="utf-8")
            self.assertEqual(durations([path, path.with_name("missing.xml")]), {"a": 1.5, "b": 130.0})

    def test_assess(self):
        times = {"listed": 500, "grown": 130, "new": 121, "new_short": 119, "short_listed": 50}
        self.assertEqual(assess(times, {"listed": 400, "grown": 60, "short_listed": 10}), (["grown"], ["new"]))

    def test_costs_are_medians_and_short_tests_are_dropped(self):
        logs = ["1/3 Test  #7: a_test ....   Passed   10.00 sec\n2/3 Test #8: b_test ...   Passed    1.00 sec\n", "1/3 Test #7: a_test ....   Passed   20.00 sec\n"]
        table = update({"b_test": 9, "kept_test": 33}, measured(logs))
        self.assertEqual(table, {"a_test": 15, "kept_test": 33})
        self.assertEqual(read_table(render(table)), table)


if __name__ == "__main__":
    unittest.main()
