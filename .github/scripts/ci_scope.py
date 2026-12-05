#!/usr/bin/env python3
"""Select the documentation checks for an audited subset of changes."""
import re
import subprocess
import sys


DOC_CHECK_FILES = {
    b"README.md",
    b"CHANGELOG.md",
    b"CONTRIBUTING.md",
    # Reporting inputs audited against the product documentation checks.
    b"docs/product/compatibility-ledger.json",
    b"docs/product/mod-projects.md",
    b"docs/product/public-beta-readiness.md",
    b"docs/product/release-readiness.md",
    b"tools/check_product_truth.py",
    b"tools/check_api_stability.py",
    b"tests/product_truth_test.py",
    b"tests/api_stability_test.py",
}
TESTED_DECISION = b"docs/decisions/0043-mc68000-exception-privilege-and-machine-hook-contract.md"


def scope(base: str) -> str:
    if not re.fullmatch(r"[0-9a-f]{40}", base):
        return "full"
    diff = subprocess.run(
        ["git", "diff", "--raw", "-z", "--no-renames", base, "HEAD", "--"],
        check=False, capture_output=True,
    )
    if diff.returncode or not diff.stdout.endswith(b"\0"):
        return "full"
    entries = diff.stdout[:-1].split(b"\0")
    if len(entries) % 2:
        return "full"
    for metadata, path in zip(entries[::2], entries[1::2]):
        # Accept regular-file additions and modifications. Removals, renames
        # and mode changes can break consumers outside this check's scope.
        if not (metadata.startswith(b":000000 100644 ") and metadata.endswith(b" A")
                or metadata.startswith(b":100644 100644 ") and metadata.endswith(b" M")):
            return "full"
        if path in DOC_CHECK_FILES:
            continue
        if path == TESTED_DECISION or not re.fullmatch(rb"docs/decisions/[^/]+\.md", path):
            return "full"
    return "documentation"


if __name__ == "__main__":
    print(scope(sys.argv[1]))
