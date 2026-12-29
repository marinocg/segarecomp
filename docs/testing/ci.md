# How CI works

`.github/workflows/ci.yml` has two tiers.

| | `pr` | `full` |
|---|---|---|
| Runs for | pull requests that are not drafts, pushes to `main` | every night (`nightly.yml`), releases (`release.yml`) |
| Linux | every hermetic test, all viewer and launcher suites, Luau sanitizers | the same, plus the determinism suite three times and coverage-guided fuzzing |
| Windows | tests labelled `quick`, the launcher suites | every hermetic test, the launcher suites |
| macOS | tests labelled `quick` | every hermetic test, the launcher suites |

A fault that only a long test shows, and only on Windows or macOS, can therefore reach `main` and is found the next night. For a change to
host-specific code, run the relevant tests on that host or start the `nightly` workflow on the branch by hand.

## When nothing is tested again

* A complete green run records the Git tree it tested (artifact `ci-validated-<tier>-<tree>`, kept 30 days, job `CI result`).
* A push to `main` whose tree is already recorded is not tested again. That is the usual case for a pull request that was up to date.
* Pushes to `main` wait for the run in progress, and only the newest waiting one is kept.
* The nightly run is skipped when `main` has a record at the `full` tier. A failed night leaves no record, so it is repeated the next night.
* Releases always run the full tier.

## Shards and costs

`tests/ci_shards.cmake` gives every hermetic test one `shard-N` label, balanced by the durations in `tests/ci_test_costs.cmake`, and labels
tests shorter than 30 s `quick`. `ci_shard_guard_test` checks that no test is left out. When jobs of one host drift apart, refresh
the durations from the logs of a full run with `.github/scripts/ci_test_costs.py`.

**Adding a test.** Keep it under a minute. The job summary of every shard job lists its slowest tests. On a pull request, a test that takes longer than
120 s on Linux and has no entry in the cost table fails the job: make it shorter, split it, or add an entry. No entry may exceed 600 s. A test
listed above 60 s is not part of `ctest --preset fast`, whatever label it asks for.

## The compile cache

Most of the test time is spent compiling the same generated programs and runtime sources. On Linux the `pr` tier therefore runs the tests with
GCC behind ccache (`.github/scripts/test-compiler.sh`). A compile is reused only when the compiler, the options and the preprocessed
content are the same; linking and running always happen. Only `main` writes the cache, and pull requests read it.

The `full` tier starts with an empty cache, so a wrong cache entry cannot stay hidden for longer than a day, and the nightly run leaves a fresh
cache for the next day. Within the run a repeated compile is still reused: without that, the longest tests exceed their time limits.

**A run that is red without a failed test.** "The job was not acquired by Runner" means that GitHub had no machine for the job (almost always macOS): re-run the failed jobs.
Every test job has a time limit well above its normal duration, so a machine that hangs ends the job instead of holding it for six hours. Ubuntu packages are installed
with `.github/scripts/apt-install.sh`, which gives up on a stalled mirror and tries again.
