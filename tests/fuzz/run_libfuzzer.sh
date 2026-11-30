#!/bin/sh
# SEG-144-T002: the bounded coverage-guided run. usage: run_libfuzzer.sh <build dir configured with SEGARECOMP_FUZZ=ON> <work dir> <seconds per target>
# Writes the synthetic seed corpus, runs every target for the given time and exits nonzero if any target failed. Crash inputs are left in <work dir>/artifacts, full logs in <work dir>/<target>.log,
# sanitizer reports in <work dir>/reports/<target>. Every process runs under tests/sanitizer_gate.sh, so a sanitizer finding fails the run even if the process exited 0.
set -eu
build=$1
work=$2
seconds=$3
root=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$work/corpus" "$work/artifacts"
gate="$root/tests/sanitizer_gate.sh"
"$gate" "$work/reports/corpus" "$build/tests/fuzz/segarecomp_fuzz" "$root" corpus "$work/corpus"
failed=""
ran=0
# Every target by name: the run must not shrink because a target disappeared from the C++ table (its seed corpus would simply not be written).
targets="archive package manifest project bps rom-edits guest-asm native-source set-definition wav luau-source luau-stored luau-state headers"
for dir in "$work/corpus"/*; do
  case " $targets " in
    *" $(basename "$dir") "*) ;;
    *) echo "the seed corpus has a target this script does not list: $(basename "$dir")"; exit 1 ;;
  esac
done
for target in $targets; do
  dir="$work/corpus/$target"
  if [ ! -d "$dir" ]; then
    echo "no seed corpus for the target $target"
    exit 1
  fi
  ran=$((ran + 1))
  echo "== $target ($seconds s)"
  status=0
  SEGARECOMP_FUZZ_ROOT="$root" "$gate" "$work/reports/$target" "$build/tests/fuzz/fuzz_$target" -max_total_time="$seconds" -timeout=25 -rss_limit_mb=3000 -print_final_stats=1 \
       -artifact_prefix="$work/artifacts/$target-" "$dir" >"$work/$target.log" 2>&1 || status=$?
  # A last net over the whole log (a successful target's log is not otherwise shown): a sanitizer diagnostic printed anywhere is a failure.
  if [ "$status" -eq 0 ] && grep -Eq 'runtime error:|ERROR: [A-Za-z]*Sanitizer|SUMMARY: [A-Za-z]*Sanitizer' "$work/$target.log"; then
    echo "$target exited 0 but its log holds a sanitizer diagnostic:"
    grep -En 'runtime error:|ERROR: [A-Za-z]*Sanitizer|SUMMARY: [A-Za-z]*Sanitizer' "$work/$target.log" | head -20
    status=1
  fi
  if [ "$status" -eq 0 ]; then
    grep -E "stat::number_of_executed_units" "$work/$target.log" || true
  else
    echo "== $target FAILED (status $status); full log: $work/$target.log; last lines:"
    tail -n 80 "$work/$target.log"
    failed="$failed $target"
  fi
done
if [ -n "$failed" ]; then
  echo "failed targets:$failed"
  exit 1
fi
echo "all $ran fuzz targets ran clean"
