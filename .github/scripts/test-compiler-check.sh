#!/usr/bin/env bash
# usage: test-compiler-check.sh <directory with cc and c++>
# The wrapper must reuse a compile across temporary directories, notice changed content and report a failure as the compiler itself does.
set -euo pipefail
bin=$1
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
export CCACHE_DIR="$work/cache"; unset CCACHE_RECACHE
build() { "$bin/$2" -O1 -Wall -I "$work/$1" -c "$work/$1/unit.$3" -o "$work/$1/unit.o"; }
hits() { ccache --print-stats | awk '$1 ~ /^(direct|preprocessed)_cache_hit$/ { n += $2 } END { print n + 0 }'; }
expect() { [[ "$1" == "$2" ]] || { echo "test compiler: $3 (got '$1', expected '$2')"; exit 1; }; }

for dir in one two changed; do
  mkdir "$work/$dir"
  echo '#define VALUE 3' > "$work/$dir/unit.h"
  printf '#include "unit.h"\nint unit(void) { return VALUE; }\n' | tee "$work/$dir/unit.c" > "$work/$dir/unit.cpp"
done
echo '#define VALUE 4' > "$work/changed/unit.h"
for language in "cc c" "c++ cpp"; do
  read -r driver suffix <<< "$language"
  before=$(hits)
  build one "$driver" "$suffix"; build two "$driver" "$suffix"
  expect "$(hits)" "$((before + 1))" "$driver did not reuse the same source from another directory"
  cmp "$work/one/unit.o" "$work/two/unit.o"
  build changed "$driver" "$suffix"
  expect "$(hits)" "$((before + 1))" "$driver reused an object although an included header differs"
done
echo 'int broken(' > "$work/one/unit.c"
if build one cc c 2> "$work/wrapped"; then echo "test compiler: a broken source compiled"; exit 1; fi
if /usr/bin/cc -O1 -Wall -I "$work/one" -c "$work/one/unit.c" -o "$work/one/unit.o" 2> "$work/direct"; then exit 1; fi
cmp "$work/wrapped" "$work/direct"
expect "$("$bin/cc" --version)" "$(/usr/bin/cc --version)" "the compiler does not identify itself as the real one"
echo "test compiler: ok"
