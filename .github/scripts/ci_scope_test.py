#!/usr/bin/env python3
"""Exercise the scope selector against real Git history and file modes."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from ci_scope import scope


def git(*args):
    return subprocess.check_output(
        ["git", "-c", "user.name=CI", "-c", "user.email=ci@example.invalid",
         "-c", "commit.gpgsign=false", *args],
        text=True,
    ).strip()


class ScopeTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        working_directory = os.getcwd()
        os.chdir(directory.name)
        self.addCleanup(os.chdir, working_directory)
        git("init", "-q")
        Path("README.md").write_text("base", encoding="utf-8")
        self.base = self.commit()

    def commit(self):
        git("add", "-A")
        git("commit", "-qm", "test")
        return git("rev-parse", "HEAD")

    def test_docs_and_isolated_policy_tool(self):
        Path("README.md").write_text("changed", encoding="utf-8")
        Path("docs/decisions").mkdir(parents=True)
        Path("docs/decisions/9999-new decision.md").write_text("new", encoding="utf-8")
        Path("tools").mkdir()
        Path("tools/check_product_truth.py").touch()
        self.commit()
        self.assertEqual(scope(self.base), "documentation")

    def test_saturn_prose_and_mixed_changes(self):
        Path("docs/architecture").mkdir(parents=True)
        Path("docs/architecture/sh2.md").touch()
        self.commit()
        self.assertEqual(scope(self.base), "documentation")
        Path("libs/cpu/sh2").mkdir(parents=True)
        Path("libs/cpu/sh2/decode.cpp").touch()
        self.commit()
        self.assertEqual(scope(self.base), "full")

    def test_release_documentation(self):
        Path("docs/product").mkdir(parents=True)
        Path("README.md").write_text("changed", encoding="utf-8")
        for name in ("compatibility-ledger.json", "compatibility-ledger.md", "mod-projects.md",
                     "public-beta-readiness.md", "release-readiness.md"):
            Path("docs/product", name).touch()
        self.commit()
        self.assertEqual(scope(self.base), "documentation")
        Path("tests").mkdir()
        Path("tests/CMakeLists.txt").touch()
        self.commit()
        self.assertEqual(scope(self.base), "full")

    def test_standalone_python_and_test_only_changes(self):
        paths = ("tools/analysis_hints_path.py", "tests/analysis_hints_path_tool_test.py",
                 "tools/compat_genesis_schema.py", "tests/compat_genesis_schema_test.py",
                 "tests/perf_report_test.py")
        for name in paths:
            path = Path(name)
            path.parent.mkdir(exist_ok=True)
            path.write_text("original", encoding="utf-8")
        base = self.commit()
        for name in paths:
            before = git("rev-parse", "HEAD")
            Path(name).write_text("replacement", encoding="utf-8")
            self.commit()
            self.assertEqual(scope(before), "python", name)
        self.assertEqual(scope(base), "python")
        Path("tools/perf_report.py").touch()
        self.commit()
        self.assertEqual(scope(base), "full")

    def test_mixed_documentation_and_python_uses_full_ci(self):
        Path("tests").mkdir()
        path = Path("tests/perf_report_test.py")
        path.touch()
        base = self.commit()
        self.assertEqual(scope(self.base), "full")  # an added test needs full CI
        path.write_text("replacement", encoding="utf-8")
        Path("README.md").write_text("changed", encoding="utf-8")
        self.commit()
        self.assertEqual(scope(base), "full")

    def test_diff_includes_earlier_commits(self):
        Path("CMakeLists.txt").touch()
        self.commit()
        Path("README.md").write_text("changed", encoding="utf-8")
        self.commit()
        self.assertEqual(scope(self.base), "full")

    def test_executable_documentation_inputs(self):
        for name in ("docs/product/sdk-sample/provider.c",
                     "docs/product/migration-schema-2-to-3.md",
                     "docs/decisions/0043-mc68000-exception-privilege-and-machine-hook-contract.md"):
            with self.subTest(path=name):
                before = git("rev-parse", "HEAD")
                path = Path(name)
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
                self.commit()
                self.assertEqual(scope(before), "full")

    def test_remove_rename_or_change_mode(self):
        git("mv", "README.md", "CONTRIBUTING.md")
        self.commit()
        self.assertEqual(scope(self.base), "full")
        before = git("rev-parse", "HEAD")
        git("update-index", "--chmod=+x", "CONTRIBUTING.md")
        git("commit", "-qm", "mode change")
        self.assertEqual(scope(before), "full")

    def test_unknown_or_empty_base(self):
        self.assertEqual(scope(self.base), "full")
        self.assertEqual(scope("f" * 40), "full")
        self.assertEqual(scope(""), "full")


if __name__ == "__main__":
    unittest.main()
