# ADR 0368: Sega CD native firmware - drive scan, tray, stand-by, subcode, `_CDBOOT`, return to the firmware and sub reset

- Status: Accepted (SEG-154). Extends ADR 0366 (firmware 0.8.0) and the machine contract's CDD and Gate Array sections; no existing behaviour of a program with an
  original BIOS changes except that four former typed stops are now devices (section 2).
- Sources: the BIOS manual (`_CDBIOS` $03-$0A, $82-$94; `_CDBOOT`), the technical bulletins, the Red Book's description of the Q channel, and the reference emulator for
  the scan speed and the subcode buffer's addressing. No BIOS image, disassembly or trace.

> **Corrected by ADR 0370** (observed on an original firmware): where a count, register, status word, request rule or default below differs from ADR 0370, ADR 0370 holds.

## 1. Question

The documented `_CDBIOS` services that were still typed stops need drive commands and a subcode channel the machine did not have; `_CDBOOT` and a second start of either
processor were missing. What do the devices do, and what does the firmware promise where the sources are silent?

## 2. The machine

- **Scan** (CDD commands 8 and 9, status 3): the head jumps 30 sectors per drive tick, enters the next track at its start and the one before at its end, stops at the start of
  the disc and ends past the last track. The sector it lands on is heard when it is music.
- **Tray** (commands `$D` open, `$C` close, status 5): an open drive answers every other command with "open". The user's hand is a machine input: `--tray-close <tick>` closes an
  open tray at that time; the same disc is found again. Without it the tray stays open. (Changing the disc is SEG-154-T012.)
- **Subcode** (`scd_subcode.c`): while level 6 is enabled (IEN6) each sector that passes the head leaves its 96 symbols in the buffer at `$FF8100` (64 words, seen twice), the address of
  the first in `$FF8069` (it advances by 98), and requests level 6. The disc images the product reads hold no subcode: P and Q (mode 1: track, index, track time - counting down in a
  pause - absolute time, CRC) are computed from the disc's layout, R-W is zero. Without IEN6 nothing changes at all.
- A native program's snapshot carries the buffer in its `NATIVE` section (section schema 2). A program with an original BIOS keeps its snapshot format, so it cannot be saved once it has used the
  buffer.

## 3. The firmware

- **MSCSCANFF / MSCSCANFR / MSCSCANOFF**: a data read ends; the scan's end plays on, or pauses again when the scan began in a pause (manual).
- **CDBPAUSE**: after the given number of drive ticks a music pause stops the drive ("stand-by"); MSCPAUSEOFF then seeks the position and plays. `$1194`-`$FFFE`, `$FFFF` = never,
  anything else is class 3. Until the first call no delay is set.
- **DRVOPEN**: the TOC, the music position and any read are forgotten with the open command.
- **CDBTOCWRITE** needs a completed TOC read. The table ends at the first entry that names no track, which covers any plausible end mark. It is checked whole first: tracks of this disc,
  ascending below the lead-out, no gap; otherwise class 3 and nothing is written.
- **Subcode**: SCDSTART 0-3, level 6 gathers the Q code and checks its CRC; SCDPQ takes from a queue of 8, SCDPQL gives the last. A full queue loses its oldest code, and SCDSTAT counts that.
  SCDREAD always answers "no pack": true of every readable disc, and reported as unsupported, not implemented.
- **`_CDBOOT` 0-5**: CBTINT works one step per call through the same queue, decoder and host port a program uses. The check waits for the tray, reads the TOC when none is known, answers "music" for a
  first track that is audio, and otherwise reads block 0 into the caller's `$800` bytes and maps its identifier to types 4-7, or 2 / 3 without one. $06-$09 have no public contract (class 2).
- **Return to the firmware** (the `_reset` slot's default, `$280`, `$284`): the sub is held at once, then the bootstrap runs again with work RAM, video RAM, colours, scroll, PSG, PCM channels,
  interrupts, decoder and Word RAM mode as after power-on, and the disc in the drive is booted. The original shows a control panel; this firmware has none.
- **A sub reset by main after the boot**: the program is still in PRG RAM, so the kernel starts again: interrupts and decoder off, jump table and status area as after the boot, usercalls installed
  from the program's header, user initialization called. A header that no longer names a jump table inside the program is the typed boot fault.

The choices are listed with their status in `abi/inventory.json` (`open_questions`). None is validated against an original firmware yet (SEG-154-T008).

## 4. Evidence

`sega_cd_native_services_test` (each service on a project-authored disc, results from the disc layout and the Red Book, four scheduler partitions) and
`sega_cd_native_snapshot_test` (round trips through level 6 and through all three returns to the firmware).
