# ADR 0367: Sega CD file-first covers the boot area and assertions, and is the default of native-firmware builds

- Status: Accepted (SEG-154). Amends ADR 0221 and 0224 (candidate policy: `file_first.v2`), ADR 0363 (default of `sega-cd build`) and ADR 0366 (lookup order).
- Privacy: two locally held titles were measured; only round counts, classes and aggregate counts appear here.

## 1. Question

With the native firmware no build round is spent on a BIOS. File-first (ADR 0221) compiles a disc's files before the first run, so a native file-first build
should need almost no discovery. Both measured titles still took three rounds. Why?

| title | native firmware | native + file-first |
| --- | --- | --- |
| A | 12 rounds | 3 |
| B | 4 rounds | 3 |

The causes, from each round's own evidence (none of them the files larger than 512 KiB, which are streamed data that no processor's RAM can hold):

1. A boot program (IP) copies a routine of itself elsewhere in RAM and runs it there. The boot area is no file, so nothing compiled it without a base.
2. A module contains an assertion: a conditional branch over one deliberate trap word. The structural filter counts a faulting word as a defect of every
   flow that reaches it, so most of the module, its interrupt handler included, was left out.
3. The native main reset starts the Z80 on a two-byte idle program. Each build "discovered" it as a Z80 image: one round for every native title.
4. The generated lookup asked the file-first binder before the native table, so each firmware vector or continuation caused a fruitless image search.
   This cost time, not rounds.

## 2. Decision

- **The boot area is a candidate image.** The 16 system sectors (header, IP, SP) are one more dynamic image at track offset 0, under the same filter,
  appended after the files. The run-time rule is unchanged (an exact copy of delivered sectors, at least 64 bytes); when a file and the boot area
  explain the bytes equally well the file wins, and the boot area answers only when it identifies the bytes uniquely. When it does not, the result is what
  the files alone gave, so no binding that worked before becomes ambiguous. `status.json` reports `boot_area` (`compiled`, `no_structure`, `duplicate`, `over_budget`,
  `unreadable`; the last two make the inventory incomplete) and `boot_area_offsets`.
- **An assertion is code.** A faulting word is a valid end of flow when, and only when, a conditional branch falls through to it and its target is the
  word after it. This is a property of the bytes; any other faulting word remains a defect. It adds 0.04 % and 0.3 % candidate offsets on the two
  titles. The existing evaluation option that accepts every faulting word would multiply them by 17.
- **The idle Z80 program is compiled into the first native build** from the constants the firmware writes (`scd_native_abi.h`).
- **Native entries are looked up first.** The live-marker rule (ADR 0366 section 2.2) still decides whether one runs.
- **`--firmware native` builds default to `--file-first auto`.** `--file-first off` is the control. Builds with `--firmware original` keep their default.

None of this is executable authority: every instruction still verifies its own bytes at its live address before it runs.

## 3. Consequences

- File-first programs, with or without the native firmware, have a new policy identity (`file_first.v2`) and one more image.
- What can still cost a round: a Z80 driver the game loads (found by the first run), and code a program writes or patches at run time.
- Regressions: `sega_cd_native_file_first_test` (a copied boot routine with an assertion: one round), `sega_cd_file_candidates_test`.
