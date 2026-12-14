# ADR 0362: scenery rows a provider answers approximately are presented and not credited

- Status: Accepted (SEG-148-T019). Extends native ABI 2 minor 7 (unreleased; append-only): `SegaGenesisRenderApi::scenery_approximate` on the Genesis and Sega CD
  tables. Refines the authored-provenance rules of ADR 0310 and ADR 0314 for one new, opt-in case.

## 1. Question

A provider can know a plane's content exactly on one plane and only approximately on the other (for example a repeated background). The producer credits a row as
authored when any provider word answers it and none fails, for both planes together, so the approximation was counted as authored. No existing contract expresses
"use these words, do not credit them": `decline` drops the whole scenery component, exact plane included; a plane without a window (ADR 0314) shows the generic
extension instead of the provider's words; a generic row (`scenery_generic_rows`) is credited as a provider word; a missing cell is a failure.

## 2. Decision

1. A `render` callback (needs `scenery.words`) calls `scenery_approximate(plane, mask, rows, mask_bytes)`: the mask layout, limits, one-submission-per-plane rule and
   fault statuses are those of `scenery_generic_rows`. It marks produced screen rows of one plane, is committed with the callback's output and lives for one frame.
2. **Pixels are unchanged.** A marked cell shows the window word, or the VDP's own word of a generic row, exactly as without the mark.
3. **Credit is withheld for exactly that plane and row.** A marked word never counts for the plane's row credit. A frame that presents at least one marked word is
   not `authored` (the strict whole-frame verdict, so window coverage does not count its scenery either).
4. **The other plane keeps its credit.** The result carries the row provenance per plane (`plane_authored_rows[2]`) and the presented approximate rows per plane
   (`approximate_rows[2]`). `authored_rows` stays the union of the two planes, as in ADR 0314: a row with exact words of one plane is an authored row, a row whose
   provider words are all marked (or otherwise absent) is not, and under Comfort it takes the side treatment like any unauthored row.
5. Not a fault, not a decline, and it hides none: an unanswered cell of a marked row still fails. A mark alone serves nothing; on a plane left to the generic
   extension it has no effect.
6. The adapter returns the answer with a host-private flag (`GENESIS_COMPAT_WORD_APPROXIMATE`), honoured only on the trusted attach (`compat_private_words`), like the
   VDP-word answer of ADR 0320. ABI 1 providers cannot use it and are unchanged.
7. Reporting: the Sega CD `present.jsonl` / `present.frames` records add `plane_authored_rows` and `approximate_rows` (two counts each, plane A then B) and `totals`
   adds `approximate` (presented frames that showed approximate scenery).

## 3. Consequences

A provider that never calls it gets identical pixels, credit and verdicts. A consumer that shows a row on `authored_rows` still shows the exact plane's content; one that
needs to know which plane was exact reads the per-plane provenance. Per-cell provenance is deliberately not added.
