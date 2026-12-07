#!/usr/bin/env bash
set -euo pipefail

# Usage: run-ci-shard.sh <job j/J> <shard list "a|b|...">. ci_shard_guard_test.py
# checks that each host's lists in ci.yml select every shard exactly once.
(( $# == 2 )) || { echo "usage: $0 <job> <shards>" >&2; exit 1; }
shards=$2
[[ "$shards" =~ ^[0-9]+(\|[0-9]+)*$ ]] || { echo "Invalid explicit shard list for job $1: $shards" >&2; exit 1; }
labels="^shard-($shards)$"
echo "ctest label selection: $labels"

# SEG-152-T012 (ADR 0322): run ABI 2 parity first, then the rest of the same
# shard selection, including ABI 1 compatibility. Report both sets of failures.
status=0
ctest --test-dir build/dev -L "$labels" -L '^abi2-parity$' -j 4 --output-on-failure || status=1
ctest --test-dir build/dev -L "$labels" -LE '^abi2-parity$' -j 4 --output-on-failure --no-tests=error || status=1
exit "$status"
