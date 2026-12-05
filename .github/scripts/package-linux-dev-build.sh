#!/usr/bin/env bash
set -euo pipefail

bundle=$1
mkdir -p "$bundle"
staging=$(mktemp -d)
trap 'rm -rf "$staging"' EXIT

# Keep test and product programs, including their executable mode. CMake
# regenerates CTest commands for the consumer's checkout and toolchain paths.
find build/dev -type f -executable ! -path '*/CMakeFiles/*' -print0 > "$staging/executables"
test -s "$staging/executables"
find build/dev -type l ! -path '*/CMakeFiles/*' -print0 > "$staging/symlinks"
tar --null -T "$staging/executables" -T "$staging/symlinks" -cf - | tar -xf - -C "$staging"
(cd "$staging" && xargs -0 -P 4 -a executables strip --strip-debug)
tar -C "$staging" -cf - build/dev | zstd -1 -q -o "$bundle/binaries.tar.zst"
git rev-parse HEAD > "$bundle/commit"
du -h "$bundle/binaries.tar.zst"
