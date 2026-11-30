#!/bin/sh
# SEG-144-T002: the bounded coverage-guided run. usage: run_libfuzzer.sh <build dir configured with SEGARECOMP_FUZZ=ON> <work dir> <seconds per target>
# Writes the synthetic seed corpus, runs every target for the given time and exits nonzero if any target failed. Crash inputs are left in <work dir>/artifacts.
set -eu
build=$1
work=$2
seconds=$3
root=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$work/corpus" "$work/artifacts"
"$build/tests/fuzz/segarecomp_fuzz" "$root" corpus "$work/corpus"
failed=""
for dir in "$work/corpus"/*; do
  target=$(basename "$dir")
  echo "== $target ($seconds s)"
  if SEGARECOMP_FUZZ_ROOT="$root" "$build/tests/fuzz/fuzz_$target" -max_total_time="$seconds" -timeout=25 -rss_limit_mb=3000 -print_final_stats=1 \
       -artifact_prefix="$work/artifacts/$target-" "$dir" >"$work/$target.log" 2>&1; then
    grep -E "stat::number_of_executed_units" "$work/$target.log" || true
  else
    tail -n 60 "$work/$target.log"
    failed="$failed $target"
  fi
done
if [ -n "$failed" ]; then
  echo "failed targets:$failed"
  exit 1
fi
echo "all fuzz targets ran clean"
