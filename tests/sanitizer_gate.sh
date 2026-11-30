#!/bin/sh
# SEG-144-T002: run a command built with AddressSanitizer + UndefinedBehaviorSanitizer so that NO sanitizer finding can leave it green.
# usage: sanitizer_gate.sh <report dir> <command> [args...]
#
# Three independent stops: (1) the build is nonrecovering (CMakeLists.txt, SEGARECOMP_SANITIZE); (2) halt_on_error=1 ends a process at its first finding even in a recovering build, with exit
# status 99; (3) every report is written to <report dir> and any report fails this script, whatever the command's exit status was. (3) is what catches a finding in a child process whose failure
# a test expects (a refusal test accepts a nonzero exit) or ignores. The reports are printed and left in place.
# (3) needs a UBSan runtime that honors `log_path`: Clang's does; GCC's does only when linked statically (CMakeLists.txt adds -static-libubsan). Verify with an intentional finding after a toolchain change.
set -u
if [ "$#" -lt 2 ]; then
  echo "usage: sanitizer_gate.sh <report dir> <command> [args...]" >&2
  exit 2
fi
mkdir -p "$1" || exit 2
base=$(cd "$1" && pwd) || exit 2
shift
reports=$(mktemp -d "$base/run-XXXXXX") || exit 2   # a fresh directory each run: nothing is ever deleted, and an old report can neither fail nor hide this run
ASAN_OPTIONS="detect_leaks=1:abort_on_error=0:exitcode=99:log_path=$reports/asan"
UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1:exitcode=99:log_path=$reports/ubsan"
export ASAN_OPTIONS UBSAN_OPTIONS
"$@"
status=$?
found=0
for report in "$reports"/asan.* "$reports"/ubsan.*; do
  [ -f "$report" ] || continue
  found=1
  echo "== sanitizer report: $report"
  cat "$report"
done
if [ "$found" -ne 0 ]; then
  echo "sanitizer_gate: FAIL (a sanitizer reported; the command itself exited $status)"
  exit 1
fi
exit "$status"
