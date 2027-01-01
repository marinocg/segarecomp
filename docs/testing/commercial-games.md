# Local Commercial Game Corpus

The repository-root `games/` directory is reserved for local, user-provided commercial game images
used for exploratory compatibility and adversarial testing. It is ignored in its entirety and must
never contain a Git-tracked file. Documentation lives here rather than under `games/` so there is no
ignore exception that a ROM could exploit.

## Expected Layout

Developers may keep legally held local copies under platform directories such as:

```text
games/
  genesis/
  master-system/
  game-gear/
  saturn/
  dreamcast/
```

Genesis / Mega Drive images may use `.md`, not only `.bin` or `.rom`. The root `/games/` ignore rule
therefore applies to every file regardless of extension, name, or nesting. Do not add exceptions for
README files, `.gitkeep`, manifests, hashes, archives, patches, or generated output inside this tree.

## Developer Rules

- Treat every commercial image as untrusted and potentially copyrighted.
- Use a commercial image only when the user confirms they are legally entitled to analyze that local copy and the task defines a bounded compatibility question.
- Developers (and any local analysis tooling they run) may read the bounded portions required by the task and may run approved local analysis, discovery, recompilation, tracing, or diagnostic tools against the image.
- The developer may consume detailed command output—including addresses, instruction words, byte spans, or disassembly—inside a private, user-authorized development session when that detail is necessary to classify or diagnose the current frontier and the execution environment permits it.
- Raw commercial-derived information must remain ephemeral. Store it only in ignored temporary or cache paths when storage is necessary, remove it when the bounded diagnosis is complete, and never use it as a committed fixture.
- Never commit, push, publish, attach to a pull request, include in commit messages or CI output, or deliberately upload:
  - ROM data or extracted byte sequences;
  - disassembly or reconstructed source;
  - raw traces or complete diagnostic reports;
  - extracted assets;
  - generated commercial source, binaries, screenshots, framebuffers, or RAM dumps;
  - local paths identifying the user’s commercial corpus.

- Do not deliberately upload a ROM, a substantial extracted portion, or a bulk raw report to an external service. Bounded values consumed through an explicitly authorized local analysis workflow are not permission to disclose or redistribute the underlying image.
- Before recording or communicating a result outside the private diagnostic session, reduce it to the minimum actionable derived classification, such as:
  - instruction family, operand size, and addressing-mode class;
  - CPU or device frontier class;
  - normalized memory or device region;
  - access width and direction;
  - compiler stage and stable diagnostic category;
  - deterministic advancement or no-advancement result.

- Derived classifications that contain no reconstructable commercial content may be committed when necessary to define, plan, or validate a task. Raw addresses, offsets, instruction words, byte sequences, disassembly, and local paths remain excluded from committed evidence.
- **Narrow scalar compatibility-metadata carve-out (SEG-007-T206 / ADR-0034; record-count rationale corrected by SEG-007-T218 / ADR-0036).** `platforms/genesis/compat/<rom-sha256>.json` is the one committed (not ignored) exception to the "raw addresses... remain excluded from committed evidence" rule directly above, and it is narrow by construction: **not** by an implicit "handful of records" limit, but by field shape. Each record may carry only exactly `rom_sha256`, `kind` (currently only `"logical_table_descriptor"`), `base_address`, `entry_width_bytes`, `stride_bytes`, `entry_count`, and `provenance` — the same minimal scalar surface already required to reproduce a compatibility build via `--external-hints`, and nothing else. This carve-out exists because a `logical_table_descriptor`'s `entry_count` is, by ADR-0023's own design, a **trusted, non-structurally-provable semantic assertion**: without a committed home it would silently evaporate the moment a contributor regenerates `.tools/analysis-hints/` from scratch. A ROM-bound file may legitimately contain the **complete set** of bounded scalar `logical_table_descriptor` assertions required for that ROM — record count alone is not a semantic restriction, and a large but fully compliant per-ROM inventory (e.g. a whole-ROM harvest of one governed table shape) is exactly what this carve-out exists to hold; only a defensive corruption/runaway-generation ceiling (`tools/compat_genesis_schema.py`'s `MAX_RECORDS_PER_FILE`, currently `1024`) bounds it, never a "small curated set" design limit. The carve-out does **not** loosen any other prohibition in this document, and this correction does not loosen it either: `platforms/genesis/compat/` may never contain ROM bytes or extracted byte sequences; disassembly or reconstructed source; raw instruction words; extracted assets, screenshots, framebuffers, or RAM dumps; raw traces or complete diagnostic reports; or any bulk address inventory or raw Ghidra dump (the ignored `.tools/analysis-hints/` `code_entry_candidate` / `address_table_candidate` regenerable exports remain fully excluded from `compat/`, no matter how small or large a subset). `tests/compat_genesis_schema_test.py` enforces this exact narrow shape and fails the build on any future widening beyond it.
- Never modify, rename, delete, move, archive, or duplicate files under `games/`.
- Never force-add anything under `games/`, and never make CI or a required test depend on the local commercial corpus.
- Keep committed tests synthetic, homebrew, or otherwise explicitly redistributable.
- If a tool or hosting environment independently refuses access, stop and report that limitation. Repository policy does not override an external platform’s safety, privacy, or permission controls.

For this policy, a “private diagnostic session” means the user-authorized, non-public working context used to complete the bounded task. It distinguishes ephemeral analysis from commits, pull requests, CI, published logs, and other durable project evidence; it does not override the data-handling rules of any analysis-tool provider or execution environment.

For Ghidra, do not weaken the container mount policy or mount `games/` wholesale. A user must explicitly place an authorized analysis input in `.tools/ghidra/input/` under the security and evidence rules in `docs/testing/ghidra-analysis.md`.

## Promotional screenshot exception (SEG-129)

The prohibition on committing generated commercial-game screenshots above has **one narrow exception**. The maintainer, on his own responsibility, authorized publishing a small number of individually reviewed promotional
captures of generated-native gameplay so the project's widescreen and patch capabilities are visible. The exception covers exactly the files listed in [`docs/assets/showcase/README.md`](../assets/showcase/README.md) and nothing else:

- reduced-size captures that are unmodified apart from cropping, uniform resizing and palette quantization from the real viewer output, each with its game, revision, patch, setting and attribution recorded in that README;
- at most ten images (Genesis widescreen captures, Sega CD originals, by a further individual authorization on 2026-12-22 one Saturn original, and, by a further individual authorization on 2026-11-07 (SEG-131), one capture of the viewer's own rewind screen over a Genesis game, and, by a further individual authorization on 2027-01-01, two Dreamcast originals), each at most 512 KiB, PNG or WebP, with no local path or diagnostic text and, except for that rewind-screen capture, no overlay;
- **not** permitted under it: ROMs, BIOS files, extracted sprite sheets, textures, tile or palette dumps, complete or sequential gameplay captures, video, framebuffers, RAM dumps, raw traces, disassembly, or any private-corpus
  material; the exception does not extend to the private harness, to CI output or to any other screenshot. Adding an image requires a new individual review and an entry in the showcase README.
- no upload to an external image host; the images live in this repository only. Game names and artwork remain the property of their owners and are credited there.

`tests/product_truth_test.py` (through `tools/check_product_truth.py`) fails when `docs/assets/showcase/` holds a file that is not listed, is not PNG/WebP, exceeds the size or count limit, or when the README refers to a missing image.

## Efficient Frontier Diagnosis

Use the sanitized commercial route for durable evidence and the diagnostic route for private
attribution:

```sh
python3 tools/genesis_startup_bridge.py \
  --segarecomp build/dev/segarecomp --cc /usr/bin/cc \
  --rom "<authorized-local-rom>" --mode commercial \
  --expect-sha256 "<expected-sha256>" --diagnose-frontier
```

Stdout remains the canonical sanitized report. Stderr emits one bounded `EPHEMERAL_FRONTIER` record
with the reached instruction/access provenance and the ignored debug-binary path; it is private-session
diagnostic material and must not be copied into commits, PRs, CI, task evidence, or capability maps.
If device state rather than the access itself is ambiguous, run:

Ordinary `--diagnose-frontier` runs may use quick/optimized compilation (no debug info). For LLDB/GDB
local-variable inspection, rerun the same route with `--build-profile debug`, then pass that run's
`EPHEMERAL_FRONTIER.debug_binary`:

```sh
python3 tools/genesis_frontier_debug.py --binary "<debug_binary from EPHEMERAL_FRONTIER>"
```

The helper uses LLDB/GDB to stop at the generated runtime's access failure and print the failing access
plus the relevant VDP pointer/register/DMA state. Its output is equally ephemeral. Use one diagnostic
execution while investigating and reserve `--compare-runs` for the final determinism handoff.

## Immutable-ROM-to-work-RAM copies (ADR 0049)

When a title copies immutable ROM code to a fixed work-RAM address and executes it there, add
`--discover-copy-aliases` (requires `--immutable-rom-aot`) to the same route. It is the normal high-level helper;
`--immutable-copy-alias <execution>:<source>:<length>` is the low-level emitter descriptor input (tests, future
static analyzers, preparation artifacts) and no game-specific descriptor is committed.

The invocation has two phases. An optional, bounded **preparation phase** (only with the flag) iterates
generate/compile/run rounds of the headless capture executable, deriving each verbatim-copy alias from the
private, ephemeral work-RAM dump of a fail-closed work-RAM stop. It prints exactly one aggregate
`COPY_ALIAS_DISCOVERY` line even when no alias is found (`rounds`, `generation_attempts`, `compile_attempts`,
`run_attempts`, `alias_count`, `alias_total_bytes`, `termination_reason`); descriptors and the dump stay in the
ignored output directory and are never durable evidence. An incomplete preparation (`max_rounds`,
`tool_failure`) exits nonzero and builds no final program. Then the canonical **final one-shot phase** builds and
runs the final program exactly once (one generation, one compile, one run); `ONE_SHOT_SUMMARY` describes that
final phase only, so an invocation with discovery costs N preparation builds plus one final build. Without the
flag there is no preparation at all.

Discovery is workload/path dependent: it finds only ROM-to-RAM executable copies reached by the preparation runs.
A boot-attract-copy-execute path is discovered; a title that waits for START and only then loads a level and
copies code is not discovered unless that path is exercised. The final executable contains only the aliases known
before emission, a later unseen executable RAM copy stays fail-closed, and a run without a stop is not proof of
complete alias coverage. The helper is temporary and explicit.

## Enforcement

`tests/restricted_files_test.py` verifies that Git tracks no path under `games/` and that representative
Genesis `.md` and other filenames remain ignored. This catches accidental policy changes and forced
additions when the required gates run.

## Headless Compatibility Driver (SEG-068-T007)

`tools/genesis_compat_driver.py` is the repeatable, SDL/X-free route for compatibility sweeps: it builds one game with the existing
`segarecomp build`, runs the executable **once** with a deterministic frame-keyed pad script, captures chosen frames and reports the
existing sound summary. It adds no renderer, exporter, audio summary or clock: frames come from the capture module
(`platforms/genesis/viewer/frame_capture.c`, SEG-021-T031), the sound summary from the sound hook
(`platforms/genesis/runtime/genesis_sound_hook.c`, SEG-032-T009), which delegates its run loop to the capture when
`SEGARECOMP_CAPTURE_DIR` is set so both come from one guest execution. Host-side it only converts PPM to PNG, tiles a contact sheet and
prints an aggregate-only report. Outputs go outside the repository or under an ignored directory (the default is `build/compat-driver`);
the driver refuses an in-repository path that Git does not ignore, and frames are never committed.

```sh
python3 tools/genesis_compat_driver.py run \
  --segarecomp build/dev/apps/segarecomp/segarecomp --cc "$CC" --cxx "$CXX" \
  --rom "<authorized-local-rom>" --out-dir build/compat-driver \
  --budget 400000000 --capture-first 60 --capture-count 8 --capture-stride 30 \
  --pad-script 120:1:0x80,140:1:0 --png --contact-sheet
```

Every run needs a finite `--budget` (the program is never run unbounded) and has a wall-clock limit (`--run-timeout`). The report
(`report.json`, also printed) carries only: result and stop classification, frames captured/published, dispatch count, pad entries
applied, frame digests and the sound aggregates (non-silence, audio frames, digest). The capture observes only until its window is
complete, so a late window (`--capture-first 3000 --capture-count 1`) classifies where a title ends (guest stop class, or budget exhausted,
plus the frames reached). To record the eight-title baseline (`--reuse-build` skips rebuilding an output directory's earlier build):

```sh
python3 tools/genesis_compat_driver.py matrix --games build/matrix-games.json --out-dir build/compat-matrix \
  --segarecomp build/dev/apps/segarecomp/segarecomp --cc "$CC" --cxx "$CXX" --budget 400000000 --capture-count 4
# matrix-games.json (ignored, local): [{"label": "title-1", "rom": "<path>", "pad_script": "120:1:0x80"}, ...]
```

**Pad script.** `"<frame>:<player>:<mask>[,...]"`: a virtual frame number (guest time, `master_ticks / GENESIS_NTSC_MASTER_TICKS_PER_FRAME`),
player 1 or 2 and the host mask (`GENESIS_PAD_*`: UP 1, DOWN 2, LEFT 4, RIGHT 8, B 16, C 32, A 64, START 128). Entries are applied through
`genesis_runtime_set_pad1/2` **only between runner slices**, at the first slice boundary at or after the keyed frame; nothing else about the
guest changes, so the same script and slice size reproduce identical frame and audio digests, a script that is never reached leaves the run
byte-identical to no script, and nothing depends on host timing. The application point has slice granularity (`--capture-slice`
dispatches, default 65536): a smaller slice applies it earlier within the keyed frame; frames before the key and steady frames after it
are slice independent, the one frame in which the change lands is not. Use a small slice (for example 256) for frame-accurate input.
