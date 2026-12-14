# ADR 0363: Sega CD File-first by default, and patched programs that read the user's disc through an overlay

- Status: Accepted (SEG-148-T020). Amends ADR 0221-0226 (File-first was opt-in), ADR 0328 (the patched disc was kept in the build folder), ADR 0359 and ADR 0361 (with File-first on by default, `disc-build` admits a file-first code patch without any flag; the eligibility rules are unchanged). A `disc-build` that is killed part-way can leave its temporary disc copy in the build folder; the launcher clears its partial folder.

## 1. Questions

A Compatibility build compiles only what its own no-input run reaches, so it can stop early in play. And a mod with disc edits kept a whole patched copy of
the user's disc, although play differs from the original only in the declared byte ranges.

## 2. File-first is the default

The launcher (original game and mods) and `mod disc-build` build File-first unless the user says otherwise.

* `sega-cd build --file-first auto` is `structural` where the disc's ISO9660 files can be listed. Otherwise it builds without File-first and records
  `file_first_unavailable` in `status.json`. `sega-cd build` without the option is unchanged.
* `mod disc-build` defaults to the same rule; `--file-first off` opts out. Its record names the mode (`structural`, `all`, `off`, `unavailable`).
* An explicit File-first choice never falls back: the build fails with its reason.
* The launcher stores an explicit Compatibility choice (`compatibility_chosen`). Earlier releases stored none, so their games take the new default at the
  next Build. Nothing is rebuilt by itself; existing programs keep playing and are labelled with how they were built.
* An incomplete File-first inventory is reported and never blocks play.

Acceptance of a build says nothing about completeness: code outside the inventory still stops with a typed stop.

## 3. No patched disc is kept

`mod disc-build` still materializes and verifies a patched copy, builds and judges the patched program from it, then writes `disc-overlay.bin` and removes the
copy, the generated C, the pass folders and its own object cache. The folder keeps the two programs, their `status.json` and logs, the record, the package copy
(runtime mods) and the overlay.

The overlay holds exactly the planned writes (a replaced track is one write), each disc file's size and original and patched SHA-256, and a closing SHA-256.
The record stores the SHA-256 of the whole overlay.

The patched program takes `--disc-overlay <file>` beside `--disc-dir <original folder>`. Before the first guest instruction it checks the overlay's structure and
closing digest, hashes each file once as stored (it must be the overlay's original digest) and once with the ranges laid over it (it must be the overlay's
patched digest and the program's own table). So the program still verifies the **effective** disc, as in ADR 0328, and now the original too. Reads apply the
ranges in memory; no user file is ever written. The launcher and `disc-diff-run` additionally require the overlay whose digest the build recorded.
Without the overlay the patched program refuses the original disc; the Vanilla program refuses the overlay.

`mod apply` is unchanged: a patched copy is written only when the user asks for one.

## 4. Consequences and limits

* A build still needs temporary space for one copy of the disc (and File-first compiles more, so it takes longer and makes larger programs).
* A replaced audio track is stored whole in the overlay; the overlay is as large as the data that changed.
* Start-up hashes each file once; with an overlay it computes two digests over it.
* A patched program built before this decision has no `--disc-overlay`; its build folder keeps its full copy and still plays. Preparing again drops the copy.
