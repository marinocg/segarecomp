# Mod determinism, replay, save-state and rewind regression suite (SEG-144-T004)

**Contract.** What this suite supports is the determinism contract of the [Luau trust policy](../architecture/luau-trust-policy.md), section 7: same package, build, host and input from the same start; state kept in `save()`; no weak tables or address-ordered iteration; no `memory` or `watchdog` fault. It does not certify arbitrary scripts or equality across CPU architectures.

The suite is the CTest label `mod-determinism`. It selects suites that also run in the `fast`/`full` tiers; nothing in it is optional or separate. Every fixture is synthetic.

```sh
ctest --test-dir build/dev -L '^mod-determinism$' -j 6 --output-on-failure
ctest --test-dir build/dev -L '^mod-determinism$' -j 6 --repeat until-fail:3 --output-on-failure   # same repeats as the nightly Mod determinism CI job
```

## What covers what

| Row | Tests |
|---|---|
| `MODSTATE` container, restore, rewind, incompatible and crafted states | `genesis_mod_state_tests`, `genesis_mod_replay_tests` |
| replay equivalence, restore into a fresh session, faults during replay | `genesis_mod_replay_tests` (native and Luau twins) |
| Luau and native identical under one scheduler | `luau_phase_scheduler_test` |
| **soak**, one mod: 600 frames, a save every 60, restored newest first, each segment reproduced | `genesis_mod_replay_tests` |
| multi-mod sets: order, state per member, save and load only into the same set, recording and replay | `genesis_mod_set_tests`, `mod_set_build_test` |
| **soak**, built multi-mod program: the synthetic fixture's whole life three times, then a mid-run state continued in a fresh process, sample for sample (the fixture ends by itself after about 90 frames; the long run is the row above) | `mod_set_build_test` |
| Master System scheduler state, restore, rewind | `sms_mod_scheduler_tests`, `mod_sms_lifecycle_test` |
| Master System mod-set composition: deterministic set, state bound to the set | `mod_set_sms_test` |
| Sega CD scheduler state, restore, rewind, replay | `sega_cd_mod_scheduler_tests`, `mod_scd_gameplay_test`, `mod_scd_gameplay_workflow_test`, `mod_scd_gameplay_faults_test` |
| Sega CD multi-mod sets are **rejected** (`E_SET_PLATFORM_UNSUPPORTED`) | `mod_set_engine_test` |
| the developer workflow's replay on Genesis | `mod_gameplay_example_test` |
| platform state codecs under the mod rows | `genesis_rewind_test`, `sega_cd_snapshot_test` |
| virtual-sprite state (SDL3 configuration only) | `mod_vsprite_state_test` |

**Not in the label** (every test of the label must run on a host without SDL3): the played-viewer state tests that need it (`genesis_states_test`, which no CI job runs today and which reports itself Skipped without SDL3; `sms_viewer_states_test`, `sega_cd_viewer_states_test`, `sms_viewer_mod_test`, `mod_scd_viewer_sdl_test`, the last four of which the Linux SDL3 CI job runs). Cross-host equality of arbitrary floating-point scripts is not claimed ([Luau trust policy](../architecture/luau-trust-policy.md), section 9.2).

## Triage

**An intermittent failure is a defect until it is explained. Do not rerun until green, add a retry, raise a timeout to hide it, or delete the case.** `--repeat until-fail` is here to find flakiness, not to absorb it.

1. Keep the first failure's output (`--output-on-failure`); the failing check names the platform, the mod kind and the frame or segment.
2. Rerun that one test with `--repeat until-fail:20 -j 1`, then under load (`-j 16`).
   * Fails serially too: it is deterministic. Bisect.
   * Fails only under load: look for a **host-time** dependency. A `watchdog` fault or `"nondeterministic":true` in a summary means a host-time-dependent fault happened: the session is not replay-verifiable by contract, and a determinism test must treat it as a failure. Restore-refusal lines and `mod test` results carry the marker too. The reverse does not hold: some reports lack it and it does not detect every source of divergence ([trust policy](../architecture/luau-trust-policy.md) section 4, "Marking and reporting"), so check the fault cause and message too. Find why a conforming mod ran that long; do not raise the watchdog in the test unless the test is not about it.
   * Fails only on one host: compare the first differing frame digest and committed-write witness (`write_digest`) between hosts. A differing witness with an equal guest means the mod diverged; equal witnesses with a differing picture means the platform did.
3. An intermittent `memory` fault in a script is outside the supported determinism contract: near the quota the upstream collector depends on host time, and the VM is marked non-deterministic. A determinism fixture must not run near the quota; if one does, fix the fixture, never retry it.
4. For a script, suspect state outside `save()`: module locals, weak tables, iteration order over table keys (trust policy, sections 3 and 9.2).
5. For a native provider, suspect uninitialized memory, host pointers in state, or a `load_state` that does not reset everything. Run the build with `SEGARECOMP_SANITIZE=ON`.
6. Record the cause with the fix and add the case that would have caught it.
