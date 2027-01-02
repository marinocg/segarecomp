# Performance profiling and observability

Design: [ADR 0273](../decisions/0273-performance-profiling-and-observability.md). This page is the how-to. Everything here measures **host** time (how long this computer
takes); it never changes the game, and with nothing requested nothing is collected. Nothing is uploaded: reports are local files.

What it answers:

| question | where to look |
|---|---|
| Where is compilation time spent? | build report `stages` / `operations` (exclusive time), `compile.categories` |
| How much compile work is repeated or thrown away? | `compile.phases` (initial vs preparation rounds), `superseded`, `wasted_ms`, `reuse_saved_ms` |
| Which generated translation units are expensive? | `compile.slowest_units` / `largest_units` (private report) |
| Is gameplay limited by CPU, devices, rendering, audio or presenting? | runtime `spans` (emulation, vdp_compose, rgb_convert, present, audio_present, pacing_wait) and the *measured shares* lines |
| Does the game keep its intended speed? | emulation speed (derived), `frame_interval` p50/p95/p99/max, `pacing.missed_deadlines` |
| What changed between two builds or sessions? | `perf_report.py compare` |
| Can players see it without developer tools? | the in-game overlay (F3) |
| What does online play cost, and how is the connection? | [online play](#online-play): the `net_*` spans, `runtime.netplay`, `tools/netplay_perf.py`, and Shift+F3 in the game |

## Commands

All paths are examples. `tools/perf_report.py` needs only Python 3.11+.

**1. Profile a compilation**

```
segarecomp build --rom game.bin --output out --cc cc --runtime-dir platforms/genesis --performance-report build.json
python3 tools/perf_report.py summary build.json
```

The report is written on every exit, marked `complete` or `failed` (with the failing stage). `status.json`, the launcher's `@stage` lines and the generated program are
unchanged. Add `--jobs N` to see the effect of compiler concurrency: batch wall time and the aggregate of the concurrent jobs are reported separately.

**2. Profile a headless run** (the generated program, no window)

```
SEGARECOMP_PERF_REPORT=run.json ./out/game --instruction-budget 50000000
SEGARECOMP_PERF_REPORT=run.json SEGARECOMP_PERF_MODE=detailed ./out/game --instruction-budget 50000000
```

`SEGARECOMP_PERF_MODE` is `summary` (default) or `detailed` (adds the last 1024 frames as a frame-indexed timeline). The run uses the same runner in bounded slices
(`SEGARECOMP_PERF_SLICE`, default 4096 dispatches); the guest result, sound digest and stop class are identical with and without it. Always pass a finite
`--instruction-budget` to a headless run.

**3. Profile in the viewer**

```
SEGARECOMP_PERF_REPORT=viewer.json SEGARECOMP_PERF_MODE=detailed ./out/game          # a viewer build; the report is written when the session ends
```

Without a report, switch the overlay on while playing: **F3** cycles Off - Player - Developer, or use *Pause menu > Video > Performance Overlay* (the setting is saved in
the viewer settings file as `video.perf_overlay`). *Player*: emulation speed, presented FPS, frame-time p95 and missed deadlines, the render backend and a graph of the
last 120 frames (green = on time, red = more than 12.5% over the console's frame time). *Developer* adds the average per-frame cost of emulation, VDP composition,
present, texture upload, audio and the pacing wait. Nothing is drawn unless you ask; the pause menu is excluded from frame times; Genesis, Master System and Sega CD
use the same shared viewer.

**4. Compare two builds**

```
python3 tools/perf_report.py compare before.json after.json
python3 tools/perf_report.py compare vanilla.json patched.json --mod     # a modded/patched build compiles a different program: expected, noted
```

**5. Compare runtime performance**

```
python3 tools/perf_report.py compare run-before.json run-after.json
```

Output shows `before -> after`, absolute and percentage change, and flags a change as significant only when it is at least 10% *and* above an absolute floor (50 ms for
builds, 0.1 ms for frame times). Reports that are not comparable (different platform, renderer, pacing mode, slice size, optimization level, jobs, compiler, ...)
produce `WARNING` lines; different kinds or platforms print no numbers and exit with status 3. Repeat each side a few times and compare similar medians: one run is one
sample of a noisy host.

**6. Offline HTML report**

```
python3 tools/perf_report.py html build.json -o build.html
python3 tools/perf_report.py html run-before.json run-after.json -o compare.html
python3 tools/perf_report.py compare before.json after.json --html compare.html
```

One self-contained file: inline CSS and SVG, no script, no network, no external font. Charts: build stages, operations, compile cost by category, slowest units,
kept-vs-discarded and compiled-vs-reused work, runtime frame timeline, subsystem breakdown and before/after differences. Every value is labelled *measured*,
*derived* (computed from measured values by a stated rule) or *unavailable*.

**7. Share safely**

```
python3 tools/perf_report.py sanitize build.json -o build-shareable.json
python3 tools/perf_report.py check-shareable build-shareable.json
SEGARECOMP_PERF_PRIVACY=shareable SEGARECOMP_PERF_REPORT=run.json ./out/game --instruction-budget 50000000   # runtime: shareable at the source
```

`sanitize` rebuilds the report from an allow-list: aggregates and categories only. It drops unit names, the compiler version line, the frame timeline and any text that
looks like a path; unknown fields are never copied. A **private** report (the default) is for you: it may name generated translation units and holds the per-frame
timeline. Reports never contain ROM bytes, addresses, PCs, ROM paths or hashes, or game titles, because those are never collected - but for commercial games follow
[`commercial-games.md`](commercial-games.md): commit nothing derived from a commercial game, and quote only the shareable form (class-level numbers) in durable evidence.

## Reading a report

- **Exclusive vs inclusive.** A stage or operation's *exclusive* time excludes the spans nested in it; exclusive times plus the unattributed remainder equal the wall
  time. Runtime `vdp_compose` is *inside* `emulation`; `texture_upload` is inside `present`. Do not add an inclusive row to its parent.
- **Wall vs aggregate.** Compile jobs run concurrently. `batch_wall_ms` is the time the build waited; `aggregate_job_ms` is the sum of the jobs' own times; their ratio is
  the achieved parallelism. A serial build has a ratio near 1.
- **Used vs discarded.** After the final link every compiled object is `final`, `pass_only` (needed by the build-time observation program) or `superseded` (replaced by a
  later alias-preparation round: discarded work, counted in `wasted_ms`).
- **Exact frames vs estimated frames.** A frame time is only reported where one frame boundary was observed. When a guest slice crosses several boundaries (or profiling starts, or a pause
  ends, mid-frame) the frames are counted under `estimated` and their wall time is kept whole; they are not in the percentiles, and the timeline/HTML draw them as an average labelled
  "not a per-frame measurement". `frames.virtual = frame_interval.count + frames.estimated`. Percentiles are bucket upper edges: <= 50 us above the true value below 64 ms, <= 19% in
  the 64 ms - 8.2 s tail, the exact maximum beyond.
- **Missed deadlines** are paced frame boundaries whose pacer wait did not sleep; the aggregate, the timeline's `missed` column, the overlay's red bars and the HTML timeline all read that one
  count. Unthrottled and headless sessions have none.
- **Failed and skipped compiler jobs** are reported apart: `failed` jobs consumed real time/CPU (included in the aggregate and CPU figures) but produced no object; `not_started` jobs only
  count; dispositions (final/pass_only/superseded) exist only for successfully compiled objects and only after the final link.
- **Host time vs guest time.** `guest.master_ticks`, virtual frames and dispatch counts are deterministic guest quantities. Speed = virtual frames x the console's native
  frame period / host wall time. A headless or unthrottled run shows how much *faster* than real time this computer can emulate; a paced session shows ~100%.
- **Frequency vs cost.** Counters (`m68k_dispatches`, `z80_epochs`, `audio_frames`, ...) say how often something happened; spans say how much host time a stage took.
- **Smooth Motion** (ADR 0436). `smooth_pictures_planned`, `_shown` and `_skipped` count the pictures between two game frames. Skipped ones were not ready when they were due, or the display took fewer. A picture presented while the
  next frame's pictures are made lies inside `emulation` as well as in `present`.
  They are different quantities and are reported separately. A per-address execution profile is not collected (the existing execution-coverage tooling is untouched and
  can be joined to the frame timeline by frame number in future work).
- **`present` is not GPU time.** It is the host submission call; the report lists `gpu_time` as unavailable.
- **Unavailable** measurements are listed with the reason: separate M68K/Z80 time (they interleave inside one retirement loop; a clock read per instruction is not
  acceptable), DMA/interrupt counts (no cheap existing counter), Sega CD main/sub split, Windows peak RSS.

## Online play

Design: [ADR 0428](../decisions/0428-what-online-play-costs-and-what-the-player-is-told.md). Genesis viewer programs only.

**In a report.** Four spans inside `emulation`: `net_save` (keep the machine), `net_load` (put it back), `net_again` (one frame run again), `net_check` (the comparison every 60 frames). `runtime.netplay` has the
session's counts: frames, corrections by depth, waiting time, ping, datagrams and bytes while playing, lost and late ones, and the handover of the game to the player who joined.
`perf_report.py summary`, `compare` and `html` show them, and they are part of the shareable form. No address and no code is in a report.

**Rehearse, without a second player:**

```
SEGARECOMP_NET_REHEARSE=8 SEGARECOMP_VIEWER_UNTHROTTLED=1 SEGARECOMP_PERF_REPORT=run.json ./out/game
```

Every frame is put back that many frames (1 to 8) and run again. It is the worst that online play can ask of this computer, and `NETPLAY_REHEARSAL` at the end says how many frames came out `different`: 0, or the
machine or a mod keeps something outside its saved state.

**Measure everything at once** (Linux and macOS, about a minute; loopback only):

```
python3 tools/netplay_perf.py out --json before.json
python3 tools/netplay_perf.py out --lines home,wireless --delay 2 --compare before.json
```

It rehearses 0, 1, 4 and 8 frames, then plays the program against itself over lines with a delay, a variation and a loss (`--lines`, one of `lan`, `good`, `home`, `far`, `wireless`, `bad`). `--pads` takes your own
button scripts, and `--keep` the reports of every run.

### Figures (2026-12-31)

Sonic 2, translated without a mod, software renderer, dummy video and sound, a shared Linux x86-64 virtual machine with 4 processors. One frame of the console lasts 16.7 ms. A run of the same program varies by
10 to 30 %.

| every frame goes back | time per frame, average | p99 |
|---|---|---|
| not at all | 1.9 ms | 2.3 ms |
| 1 frame | 2.5 ms | 3.1 ms |
| 4 frames | 4.3 ms | 5.8 ms |
| 8 frames, the most there is | 6.6 ms | 11.2 ms |

One operation: saving 0.03 ms, loading 0.07 ms, one frame again 0.55 to 0.8 ms. With a mod that draws a picture for each player the row for 8 frames is 7.5 and 14.9 ms.

What the changes of ADR 0428 gave, 20 seconds on each line with a delay of 1, before and after:

| line, one way | datagrams for each 1000 frames | sent | cost of online play per frame | ping shown |
|---|---|---|---|---|
| 15 ms +4 | 1909 → 1003 | -47 % | -18 % host, -40 % joined | 48 → 39 ms |
| 30 ms +10, 0.5 % lost | 1931 → 1004 | -47 % | -14 %, -25 % | 84 → 74 ms |
| 60 ms +15, 1 % lost | 1915 → 1003 | -46 % | -22 %, -19 % | 147 → 138 ms |
| 25 ms +40, 3 % lost | 1923 → 1003 | -46 % | -20 %, -20 % | 86 → 85 ms |

Online play costs 0.08 to 0.15 ms per frame on these lines and sends about 5 kB a second each way. On the first line the joined side had 24 corrections for each 1000 frames before and none after, because buttons leave earlier.
On the other lines the number of corrections is the same: it depends on the line.

Not measured: a real connection between two places, Windows, macOS, a weak computer, a graphics processor.

## Status of a report

`complete`: the session or build ended as requested. `incomplete`: a typed guest stop ended the session (numbers are valid up to it), or the report is the start-of-session
marker of a session that never finished. `failed`: the build or the host failed (a build report names the stage). A report is still written for each.

## Measured cost of the collector

Method (`tools/perf_overhead_bench.py`, reproduces everything below): one synthetic spinning Genesis image built at `-O2`; every variant is run interleaved
(off, summary, detailed, ... rotated each round, 11 rounds for runs, 5 for builds) so host drift hits all variants alike; runtime children are pinned to one CPU; the median
and the min-max spread of each variant are reported, and a collector microbenchmark gives its direct cost. Linux x86-64, GCC, 16 hardware threads, otherwise idle;
the workload is a spinning guest, i.e. the *worst case* for a relative figure (a real game spends longer per frame in the same emulation).

| variant (median of 11 / 5) | time | vs off | run-to-run spread |
|---|---|---|---|
| headless, collector off | 5.720 s | - | 6.4% |
| headless, summary | 5.809 s | +1.56% | 2.9% |
| headless, detailed | 5.821 s | +1.77% | 5.5% |
| viewer (unthrottled, dummy driver), off | 1.470 s | - | 12.7% |
| viewer, report summary | 1.514 s | +3.01% | 10.9% |
| viewer, report detailed | 1.478 s | +0.54% | 10.9% |
| viewer, overlay player | 1.472 s | +0.11% | 10.7% |
| viewer, overlay developer | 1.428 s | -2.90% | 9.7% |
| `segarecomp build`, off | 3.855 s | - | 2.4% |
| `segarecomp build --performance-report` | 3.926 s | +1.84% | 4.9% |

Platform: Linux x86-64 (16 hardware threads), GCC 13.3, otherwise idle; the same benchmark run before the correction commits (previous table in the PR history) gave headless summary +0.75% / detailed -0.15%
and an earlier repetition -1.10% / -1.95%: the sign of every difference changes between repetitions.

Reading: every difference is within the spread between repeated runs of the *same* variant (2-13%), so this method cannot resolve an overhead below roughly 2-3%, and it does **not** show
that the 1% summary target is met - only that no overhead above the noise floor is observable. The direct cost is measured instead: a clock read is ~18 ns, a begin/end span pair ~36 ns,
a frame-boundary observation ~23 ns, an *idle* collector (nothing requested) ~0.2 ns per frame-loop visit. The headless run makes 9,766 slices for 3,125 frames, i.e. ~134 ns of
collector work per frame = **0.0075%** of a frame's host time. The viewer adds ~4 clock reads per slice (500 dispatches) plus the host's own present/upload spans: ~0.1% of a 2 ms frame by the
same arithmetic. "Disabled" means the wrapper callbacks are installed but idle: no clock is read and no memory is written (verified by `sv_perf_test` and `sv_perf_overlay_test`: zero clock
reads, bit-identical picture).

Not measured: Windows/macOS, a hardware (non-software) renderer, or a real game; none of those was available. Run the bench there before relying on the numbers.

## For developers

- Collector: `libs/viewer/include/sv_perf.h` (header-only C11, fixed-size, no allocation, idle = one branch). Console adapters wrap their existing host callbacks:
  `platforms/genesis/runtime/genesis_sound_hook.c` (headless), `platforms/genesis/viewer/viewer_main_hook.c`, `platforms/master-system/viewer/sms_viewer_main.c`,
  `platforms/sega-cd/viewer/scd_viewer.c`; the shared host (`libs/viewer/src/sv_host.c`) times its own present/upload and draws the overlay.
- Build profiler: `apps/segarecomp/build_profile.hpp` (+ the stage markers and `ProfileSpan` call sites in `build_command.cpp`; per-process CPU/RSS from `process_run.cpp`).
- Tests: `sv_perf_test`, `sv_perf_overlay_test`, `sv_net_info_test`, `build_profile_test`, `perf_report_test`, `perf_integration_test`.
- Adding a metric: add it to the collector, give it a name in the adapter's `counter_names` (or a span id), list it in the ADR table, and make the reader validate it. If it
  cannot be measured cheaply on some platform, report it under `unavailable` with the reason instead of a zero.

## Benchmarking a change (SEG-126)

`tools/perf_baseline_bench.py` runs the interleaved build / runtime matrices of the SEG-125 reports and compares two result files; `runtime --image LABEL=PATH@ROOT` builds a variant from another checkout so a runtime change can be A/B-measured against `main` with the same CLI, and `equivalence` compares captured frames, the sound summary and the stop class of two programs. Method, baseline and limits: `docs/testing/performance-baseline-seg126.md`.

## Luau multi-script and multi-mod cost (SEG-144-T007, 2026-12-01)

A bounded check of the Luau hardening's effect on real mod shapes, not a benchmark suite. It compares this tree with `593430e` (before that hardening), both **Release** builds, programs built with `--optimize 2 --runtime-optimize 2`, headless, unpaced, on one Linux x86-64 host (AMD Ryzen 7 5800X, GCC 13.3). The image is the gameplay example's synthetic fixture with its turn count raised from 90 to 3,000 (2,999 published frames), a fixed pad script, an explicit instruction budget, 7 alternating runs per case, process CPU time (medians).

Cases: no mod; the **gameplay example** (one script); the **same example split into four scripts** (rules, gameplay, HUD, saved state), whose constants and counter become globals read across scripts, written for this measurement because neither repository has a multi-script mod; and the **four-mod set** built from the existing set-test members (one native, two Luau) plus the gameplay example.

| Case | CPU per frame, `593430e` (ms) | CPU per frame, now (ms) | Callbacks per run |
| --- | ---: | ---: | --- |
| no mod | 1.964 | 1.971 | none |
| gameplay example, one script | 1.987 | 1.971 | 6,002 |
| same, four scripts | 1.991 | 1.964 | 6,002 |
| four-mod set | 1.964 | 1.981 | 28,051 |

Run-to-run spread within a case is about 0.02 ms per frame (1%). Every difference above, including mod against no mod, is **inside that noise**: for these mods the callback cost per frame is too small to resolve from whole-program time (at most a few hundredths of a millisecond, under 0.3% of a 60 Hz frame). No regression against the earlier revision is visible, and nothing was optimized. In every case the mod witnesses (callbacks, committed writes, write digests) were identical across repeats and both revisions, no mod faulted or was marked non-deterministic, and the four-script mod ended with the same work RAM as the one-script mod.

**What this does not show.** These mods do little per frame. A script that reads cross-script globals in a hot loop can still pay the cost the hardening introduced (about 45% in an earlier memory-access-only proxy, not repeated here); bind hot functions to a `local` ([changelog](../../CHANGELOG.md)). No game, no viewer, no other host.
