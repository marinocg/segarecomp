#!/usr/bin/env bash
set -euo pipefail

bundle=$1
mkdir -p "$bundle"
staging=$(mktemp -d)
trap 'rm -rf "$staging"' EXIT

# CMake regenerates CTest commands for the consumer's checkout and toolchain.
# Keep the programs plus any built data passed explicitly to a test. For
# example, luau_build_test inspects a static library as well as executables.
find build/dev -type f -executable ! -path '*/CMakeFiles/*' -print0 > "$staging/executables"
test -s "$staging/executables"
find build/dev -type l ! -path '*/CMakeFiles/*' -print0 > "$staging/inputs"
ctest --test-dir build/dev --show-only=json-v1 > "$staging/ctest.json"
python3 - "$staging/ctest.json" "$staging/inputs" <<'PYTHON'
import json
import os
from pathlib import Path
import sys

build = Path("build/dev").absolute()
tests = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))["tests"]
inputs = set()
for test in tests:
    for argument in test.get("command", []):
        path = Path(argument)
        if path.is_relative_to(build) and path.is_file():
            inputs.add(path.relative_to(Path.cwd()))
with open(sys.argv[2], "ab") as manifest:
    for path in sorted(inputs):
        manifest.write(os.fsencode(path) + b"\0")
PYTHON
cat "$staging/executables" "$staging/inputs" | sort -zu > "$staging/files"
tar --null -T "$staging/files" -cf - | tar -xf - -C "$staging"
(cd "$staging" && xargs -0 -P 4 -a executables strip --strip-debug)
tar -C "$staging" -cf - build/dev | zstd -1 -q -o "$bundle/binaries.tar.zst"
git rev-parse HEAD > "$bundle/commit"
du -h "$bundle/binaries.tar.zst"
