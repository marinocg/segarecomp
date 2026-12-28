#!/usr/bin/env bash
# usage: ci-validated.sh <git tree> <tier>...
# Succeeds if a green complete run (ci.yml, job `result`) recorded this exact tree at one of the tiers. Only records made by this
# repository's own branches count, never a fork's. Any doubt, such as a failed query, means "not validated". Needs GH_TOKEN with actions: read.
set -euo pipefail
tree=$1; shift
for tier in "$@"; do
  records=$(gh api "repos/$GITHUB_REPOSITORY/actions/artifacts?name=ci-validated-$tier-$tree&per_page=100" --jq \
    '[.artifacts[] | select((.expired | not) and .workflow_run.head_repository_id == .workflow_run.repository_id)] | length') || records=0
  if [[ "$records" =~ ^[1-9][0-9]*$ ]]; then echo "tree $tree already passed the $tier tier"; exit 0; fi
done
echo "tree $tree has no record"
exit 1
