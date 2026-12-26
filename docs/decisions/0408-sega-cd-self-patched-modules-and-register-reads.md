# ADR 0408: Sega CD self-patched modules, the font generator, sound register reads and the explicit assertion

- Status: Accepted (SEG-175-T003). Amends ADR 0223 (binding), ADR 0233 (PCM reads) and ADR 0367 (candidate policy, now `file_first.v3`).

## 1. Context

Further titles stopped on the sub processor: modules that patch a few of their own words, or write a bare return into RAM; the font registers;
a byte read of a write-only sound register; and a routine the default policy rejected because one of its paths ends in `ILLEGAL`.

## 2. Decisions

- **Identification steps over short patches.** When the contiguous run is below the minimum, bytes matching again after a gap of at most 4 bytes
  (at least 16 matching) count towards it. A PC just before a run of at least the minimum is accepted when at most 4 bytes before the run differ.
  Two more anchor windows before the PC and one after it are tried. The exact run recorded on the binding stays contiguous, and the instruction at
  the PC is still compared with the image before it runs.
- **Written returns.** A live `RTE` or `RTS` word that no file explains runs the compiled body of that exact encoding. Bodies take the PC from the
  processor, so the body is the live instruction. Ambiguity stays a stop.
- **Font generator** (`$FF804C-$FF8057`), as the reference emulator (GPGX) implements it. Save states append the two registers only when nonzero,
  so earlier states still load.
- **Write-only PCM registers** (chip offsets below `$10`) read as `$FF` on a byte read at an odd address, as GPGX's `pcm_read`. Not
  hardware-verified. Other previously refused reads stay typed stops.
- **`ILLEGAL` (`$4AFC`) ends a flow** in the `structural` policy, like `TRAP`. It is the processor's explicit assertion instruction. Other
  always-faulting words remain evidence of data.

- **The boot area is compiled in full** under either policy (amends ADR 0367). Boot programs copy its pieces to bases unrelated to their disc
  offsets, so a PC-relative flow read at the disc position can end in header text and reject a real routine. The area is 32 KB.

## 3. Consequences

- File-first programs have a new policy identity and compile somewhat more offsets. No execution authority changes.
