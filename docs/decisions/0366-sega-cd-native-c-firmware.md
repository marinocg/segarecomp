# ADR 0366: Sega CD native firmware as host C11 - native entries in a recompiled program, no firmware image

- Status: Accepted (SEG-154 slice 1; slice 2 adds section 2.8; slice "CD-DA" adds section 2.9; slice 4 adds section 2.10; slice 3 adds section 2.11; file-first builds: ADR 0367). Supersedes ADR 0365 sections 3.1-3.3 and 8-10 (the project-owned MC68000 firmware image); ADR 0365 sections 3.4-3.6
  (selection without fallback, static knowledge, typed failures) and 4-7 (provenance, discovery, capability measurement, future ROM) stand as amended here.
- Builds on: ADR 0291 (native GEMS: host C operating on guest-visible state, the precedent), 0142-0145 (BIOS-image profile, sub epoch, handoff), 0257
  (static boot images). Contract: `docs/architecture/sega-cd-machine-contract.md` section 24. ABI inventory: `platforms/sega-cd/firmware/abi/inventory.json`.
- Privacy: no BIOS byte, commercial routine address, disassembly or trace appears here; the firmware ABI facts are the inventory's public ones.

## 1. Question

ADR 0365 replaced the proprietary BIOS with a project-authored MC68000 firmware image that a cross toolchain built and the BIOS-image profile then
recompiled like any BIOS. The operator requirement is that the replacement must fit the description of a recompiler: *no hidden emulator but a native
program*. A firmware image that the build disassembles, recompiles and executes is firmware code inside the product that is neither the game nor the
recompiler's output of the game. How is the firmware provided instead?

## 2. Decision

The firmware is **host C11 in the runtime** (`platforms/sega-cd/runtime/scd_native.c`), exactly as the native GEMS driver (ADR 0291): it operates on
guest-visible state (guest memory, device registers, processor registers) and no firmware instruction exists anywhere - none is recompiled,
interpreted or emulated. The game's own code (IP, SP and every module) is still statically recompiled; the firmware is the platform the game calls.

### 2.1 Native entries and their marker encoding

The firmware ABI is the documented set of addresses a game can reach: main vectors and the boot-ROM library table at `$280`, the main JMP-slot page
`$FFFD00-$FFFDB3`, the sub vectors and the documented jump table `$5F0A-$5FFF`. Every documented path ends at a **native entry**: a 4-byte marker
`$4AFC <service word>` (the MC68000 `ILLEGAL` opcode followed by the service number) in one of three constant runs of a sorted ABI table
(`scd_native_abi.h`, shared by the C++ emitter and the runtime):

| run | processor | addresses | content |
| --- | --- | --- | --- |
| boot-ROM library | main | `$280` + 4n, 73 entries | the documented library entries (`$364` = the logo entry) |
| main fixed | main | `$400` + 4n | reset, V-INT, continuations, RTE/RTS, unexpected exception, one fault entry per main slot |
| sub fixed | sub | `$400` + 4n (below `$5E80`) | reset, `_SETJMPTBL`, `_WAITVSYNC`, `_BURAM`/`_CDBOOT`/`_CDBIOS`, usercall defaults, level 2/4/5, RTE, kernel continuations, exception and trap entries |

The main `$000000-$000FFF` window is a **ROM shape** the runtime builds (`scd_native_rom_build`): vectors (reset PC = the native reset entry, SSP
`$FFFD00`, interrupt vectors through the documented `$FFFD00` slots), an identification header at `$100`, `ILLEGAL` words elsewhere, markers in the
runs. It contains no code. The sub page (vectors, identification, marker block, the 41 `JMP abs.L` slots) is written into PRG RAM by the native main
reset through the PRG window, like any data a firmware writes; `$5E80`, `$5EA0`, `$5EA4`, `$5EA6` (status, boot status, `_INT2FLAG`, `_USERMODE`) stay
free for their documented use.

### 2.2 Lookup authority and the live-marker rule

`scd_native_lookup(cpu, pc)` answers whether `(cpu, pc)` is a native entry of the table. It is a fallback of the generated `pN_lookup` (so operand
templates, return guards and indirect jumps treat a native entry as a valid target) and of `scd_compiled` (so exception handlers may be native).

The scheduler runs a native step **only when** the program is native, the PC is a table entry **and the live guest bytes at the PC equal that entry's
marker**. Anything else - a guest that overwrote the marker, an address that is not an entry - reaches the generated dispatch unchanged, which stops
typed (`entry_not_compiled` / `code_bytes_mismatch`). So a game can never make the firmware run under bytes it wrote, and the firmware never runs code.

The 71 documented slots (30 main, 41 sub) are emitted as **static operand templates** from the ABI table (no build round): the `JMP` opcode is guarded,
the operand is read live (a game may redirect a slot, which is documented ABI), and its target must be an entry (compiled code or a native entry).

### 2.3 Steps, continuations and RTE

A native step is atomic on the single scheduler: it reads and writes guest memory and devices only through the ordinary bus (`scd_read`/`scd_write`,
the entry address as provenance PC), changes processor registers as an instruction would, consumes one instruction-budget unit and retires a fixed
cycle cost. No host thread, host loop over guest time or host clock is involved.

- Longer work (main reset, sub boot, disc reads) is a bounded state machine whose phase lives in `ScdNativeFirmware`; the PC stays on the entry until
  the machine is done.
- Waits are guest time: a wait that finds nothing to do retires the wait cost with the PC unchanged, or the processor `STOP`s with its PC on a
  continuation entry until an interrupt (kernel loop, `_WAITVSYNC`).
- Calls into guest code push a **continuation entry** as the return address and jump to the documented slot (`_USERCALL0..2`, `_vint_ex`), so the
  guest's `RTS` lands on native code again. Interrupt handlers (main V-INT, sub level 2) save registers on the guest stack, call the guest routine
  through its slot with a continuation, restore and `RTE` through the ordinary exception-return path.
- The sub's Word RAM wait/retry is respected: the scheduler snapshots the processor and the native sub step its `ScdNativeFirmware` state; both are restored
  when the step met a Word RAM wait, so a step is retried whole (every native step performs its guarded access before any side effect it could not
  repeat, or is idempotent under retry).

### 2.4 Per-step cycle costs

| step | cycles |
| --- | --- |
| a step that did work | 20 + 4 x bus accesses (a long access counts 2) |
| a wait that found nothing to do | 40 |
| bulk copies | at most `$200` bytes per step |
| disc read timeout | 600 drive ticks of guest time per block |

These are documented firmware choices, not BIOS timing (section 4).

### 2.5 State placement and identity

Every game-observable firmware state is in guest memory (slots, VDP register cache `$FFFDB4`, V-INT counter `$FFFE27`, `_INT2FLAG`, `_USERMODE`, the
sub jump table). Private control state is `ScdNativeFirmware` inside `ScdMachine`: plain integers, no pointers, so the snapshot section of
section 2.12 carries it whole.

The program identity hashes `firmware native abi <N> implementation <V> profile <P>` instead of a BIOS digest; status, `--describe` and the report name
the native firmware (`bios: null`, `firmware.kind = native`, ABI and implementation version, identity digest).

### 2.6 What the build drops

`--firmware native` reads and writes no firmware file. The native program has no `bios` code image, no BIOS copies, no sub epoch image and no epoch
round; the sub's first runnable transition only checks that the PRG RAM reset vector names the live native reset entry (else
`materialized_image_unverified`). The static boot contract's native profile (`segarecomp_native_us_model1`, `verified_native`) is selected only by the
native firmware record, never by a file's bytes. `--firmware native` with `--bios` is refused by the build, the emitter and the program; there is no
fallback in either direction. The MC68000 sources, linker scripts, committed image, its generator and its CI job are removed.

### 2.7 Typed stops

Every firmware service without an implementation is the existing `firmware_fault` stop, never a silent success. The report's `firmware.fault` names
`{cpu, class, entry, selector, detail}`:

| class | meaning |
| --- | --- |
| 1 | documented but unimplemented (a `_CDBIOS`/`_CDBOOT`/`_BURAM` selector, a boot-ROM library entry, `_USERCALL3` absent, a warm reset) |
| 2 | unknown selector (not in the documented set) |
| 3 | invalid request (a malformed or unsatisfiable call: queue overflow, DRVINIT/ROMREADN/ROMREADE/FDRSET out of range, CDCSETMODE Mode 2 / CD-DA, odd CDCTRN buffers, a CD-DA track or time outside the disc, an FDRCHG target/rate outside the documented values, a malformed library call: section 2.11) |
| 4 | unexpected exception (detail = the stacked PC) |
| 5 | failed boot (detail = the boot result: `$8001` no disc, `$8002` read timeout, `$8003` not bootable, `$8004` bad header, `$8005` bad SP) |

Slice 1 implements the main reset (work RAM clear, slot page, Z80 idle program with the bus released, VDP defaults and cache, sub page, sub release,
boot handshake, IP copy and entry with SR `$2000`), V-INT (IFL2, frame counter, `_vint_ex`), the sub boot (through the real CDD/CDC registers: drive
play, decoder, header match, DMA to Word RAM; validation as documented), `_SETJMPTBL`, `_WAITVSYNC`, the kernel usercall loop and level 2.

Slice 2 implements the sub kernel's CD layer (section 2.8): the `_CDBIOS` dispatcher with the CD-ROM / CDC / status subset (`$02`, `$08`, `$09`,
`$10`, `$17`, `$18`, `$20`, `$21`, `$80`, `$81`, `$83`, `$85`, `$87`, `$89`, `$8A`-`$8D`, `$95`, `$96`), the level-4 drive process and the level-5 CDC
process; the sub reset enables IEN4 (with HOCK and a queued initial TOC read) before `_USERCALL0`, and a read enables IEN5 while it decodes. Every other
documented `_CDBIOS` selector (CD-DA play/seek/scan, the fader change, subcode, the test entries) and every `_CDBOOT` selector stays a class 1
fault (class 2 when undocumented); the CD-DA play/seek/pause selectors and FDRCHG were added afterwards (section 2.10), `_BURAM` in slice 4 (section 2.10); the boot-ROM library is slice 3 (section 2.11).

Startup presentation (`$364`). Every disc's security block calls this entry during boot (both locally held commercial titles reach it first), so it
is a required service. The native firmware implements it as an empty presentation: no Sega artwork, sound or text, no frames, registers untouched,
then a return. This is deliberate, documented behaviour (inventory: `implemented`, `synthetic`), not a stub standing in for unimplemented work; a
project-authored presentation is SEG-154-T012. The slice-1 review briefly made it a typed stop; the commercial runs showed that blocks every disc at
boot, so it was restored as this native service.

### 2.8 The sub kernel's CD layer (slice 2)

Ported from the project-authored CD layer of ADR 0365 section 9 (superseded firmware image) into host C, with the same observable rules
(contract section 24):

- **State** is `ScdNativeCd` inside `ScdNativeFirmware`: the request queue (4), the TOC (first/last track, lead-out, per-track start and data flag),
  the data-read cursor and the ring of decoded blocks (6 entries of buffer pointer and header), volumes. It is bookkeeping of what the firmware asked
  the devices; the drive, decoder and disc models are never read directly - every observation is a CDD status register or CDC register read.
- **Level 4** (one atomic step per drive interrupt, then RTE): RS0/RS1 (and the absolute time of a status answer), then exactly one of: the next TOC
  request, the resume of a held read once the ring drained (CTRL0 `$84`, play from two blocks before the next wanted block), the DRVINIT settle (150
  ticks; auto-play of startTNO when bit 7), the next queued request, or status request 0. ROMPAUSEOFF while undelivered blocks remain does not
  resume at once: it converts to the same drain-then-resume hold, so the CDC never writes over an undelivered block. A queued ROMREAD / ROMSEEK /
  ROMREADN / ROMREADE whose sectors leave the disc is re-checked when it starts (the TOC may have been read since it was queued) and is the typed
  invalid request.
- **Level 5** (one atomic step per CDC interrupt, then RTE): DTACK for an ended transfer; a decoded block's pointer and header; the block enters the
  ring only when it is the next expected one (any data block after CDCSTART); at 3 undelivered blocks the drive pauses and CTRL0 = 0 so no
  undelivered block is overwritten in the CDC buffer. Such a hold is the kernel's, not the caller's: CDCSTART after it (typically after CDCSTOP)
  resumes the drive at the next level-4 step; a drive the caller paused (ROMPAUSEON) or stopped stays so and CDCSTAT keeps answering "no block".
- CDCREAD consumes: it takes the oldest decoded block out of the buffer and prepares it; CDCACK only ends that block's transfer. The BIOS manual's own
  load sample calls CDCREAD again after a header mismatch without a CDCACK, so a game skipping unwanted blocks must receive the next block, never the
  same one forever (a locally held commercial title loops exactly this way; slice 2 originally consumed on CDCACK and stalled it).
- **`_CDBIOS`** runs as one step and returns with the result in the carry (other condition codes clear), D0-D1/A0-A1 per call and every other register
  untouched; queued requests are taken by the next level-4 step. CDCTRN moves its `$800` bytes (a Mode 1 block's user data; the manual's 2336 bytes is the buffer the caller provides, and its load sample keeps the returned A0 as the next load pointer) on a continuation entry at most `$200` bytes per step;
  its progress (words left, a ring generation, A0 at the call) is a 10-byte frame on the guest stack, not firmware state. The CDC data stream is one
  per machine, so the guarantee is consistency, not re-entrancy: every change of the prepared block or of the stream between two copy steps (CDCREAD,
  CDCTRN, CDCACK, CDCSTART or CDCSTOP from an interrupt handler; a queued read started by a drive tick, which clears the ring) bumps the generation,
  and the interrupted transfer then returns carry set with A0 as at the call (as when DSR falls) - a carry-clear CDCTRN always stored the data and
  header of the block its CDCREAD prepared. Calls that do not touch the ring (CDBSTAT, CDCSTAT, CDBCHK, ...) nest freely. A step touches a 2M Word RAM
  destination before reading host data, so a Word RAM wait retries it with no data lost.
- **Requests are validated, never silently widened**: ROMREAD / ROMSEEK sector, ROMREADN sector + count (count >= 1) and ROMREADE first..last must lie
  inside the disc (the TOC's lead-out once read, else the MSF range, LBA < 449850, so LBA + 150 never wraps and no request becomes an open-ended
  read); LEDSET takes modes 0-7; CDBTOCREAD answers only tracks the last completed TOC read covered (carry set, D0 = 0 for a track beyond the disc
  or DRVINIT's endTNO, or while the TOC is being re-read - a re-read never mixes with the previous TOC). Every refusal of a malformed call is the
  typed invalid request (class 3), the request queue's overflow included.
- The firmware state snapshot for the Word RAM retry is taken by the native sub step itself (generated instructions never change it).

### 2.9 CD-DA and the fader change (slice "CD-DA")

The music selectors run through the same queue and level-4 drive process as the CD-ROM requests (section 2.8); the drive is reached only through
its command / status registers, the audio output is the existing CD-DA path (ADR 0244: what the drive plays, scaled by the `$FF8034` fader).

- **Selectors** (queued, carry clear on acceptance): MSCPLAY `$11` (play from the track's TOC start on through the later tracks - the drive moves on
  by itself), MSCPLAY1 `$12` (that track once, then pause), MSCPLAYR `$13` (that track repeatedly), MSCPLAYT `$14` (play from a time, on through the
  later tracks), MSCSEEK `$15` / MSCSEEKT `$16` (seek and pause: drive command 4), MSCSEEK1 `$19` (seek and pause; the play that MSCPAUSEOFF resumes
  is a once-play), MSCPAUSEON `$03` (drive pause, command 6), MSCPAUSEOFF `$04` (drive resume, command 7). Starting a music request stops a data
  read's decoder; a data read (ROMREAD*, ROMSEEK), MSCSTOP and DRVINIT end the music position. DRVINIT's auto-play is a continuous music play.
- **Validation (class 3, detail = the TNO or the time long)**: a TNO must be an audio track of the last completed TOC read (checked at the call when
  a TOC is known, 1-99 otherwise, and always again when the drive process starts the request); a data track is refused (the manual's TNO is a song
  number). A time is BCD `mm:ss:ff:00` (the low byte is padding and ignored) with ss < 60, ff < 75, not in the lead-in, and inside the disc (the TOC
  lead-out, else the MSF range) and, once the TOC is known, inside an audio track (a time inside a data track is refused like a data track's TNO).
  MSCPAUSEON and MSCPAUSEOFF have no precondition: they are always the drive's pause and resume commands. Games issue them as a matter of course with
  nothing playing or paused (a locally held title does both; refusing either stopped that title). A stopped drive then reports pause, and a resume
  with no music position runs the drive from where it stands (after a stop: the start of the disc, a silent data track) until the next request.
- **End of a track (once / repeat)**: in a one-track mode the drive process's idle poll alternates the drive's report requests "current track"
  (command 2, code 2) and "absolute time" (code 0) instead of status request 0. The track counts as ended once the drive, after having reported the
  track itself, reports another track (the next track's INDEX 00 pregap already carries the next number) or the end of the disc (status `$0C`). A
  once-play then pauses the drive there (the mode becomes continuous, so MSCPAUSEOFF continues from the pause point); a repeat replays from the
  track's TOC start. Interpretation: the reported track lags one or two drive ticks, so up to about three sectors after the track's end are under
  the head before the pause; with a pregap (the usual case) they are silent pregap sectors, which the CD-DA output never plays. The real BIOS's
  exact end detection is not documented; reference qualification may refine it.
- **FDRCHG `$86`** (immediate): D1.L = target volume (high word, `$0`-`$400`) : rate (low word, `$1`-`$200`, or `$400` = set at once); anything
  else is class 3 (detail = D1). The hardware fader has no programmable rate (it moves to the register's value by itself, about 22 us per step),
  so the ramp is the firmware's: the level-4 drive process moves the volume by `rate` toward the target once per drive tick (13.3 ms, the inventory's
  "steps per interrupt") and writes `$FF8034` at each step (the lower of volume and master volume, as FDRSET). FDRSET of the volume ends a ramp; a
  master-volume FDRSET does not.
- **`_CDSTAT`** additionally reports the song number (BP3) under the last reported absolute time (from the TOC) and the flags (BP15) of that report;
  bios_status follows the drive status read live (playing `$01`, seeking `$08`, paused `$05`, scanning `$03`; the end of the disc and stop are `$00`).
  In a one-track mode the absolute time is refreshed every second drive tick.
- **Not implemented (class 1)**: MSCSCANFF / MSCSCANFR / MSCSCANOFF (the drive model has no scan command: a scan would be an unsupported CDD
  command stop), CDBPAUSE (no standby mode is modelled: a pause never becomes standby, so MSCPAUSEOFF never re-seeks), CDBTOCWRITE (its terminator
  value is unresolved), DRVOPEN (no tray model).

### 2.10 The backup RAM service `_BURAM` (slice 4)

`_BURAM` (sub slot `$5F16`, D0.W = selector) serves the internal 8 KiB backup RAM - the existing runtime device (`--backup-ram <file>`; media byte
i at sub `$FE0001 + 2i`) - in the public on-media format. Sources: the BIOS manual's backup RAM chapter, the technical bulletins, and the format
math of the MIT `buram` tool, cross-checked byte for byte by independent research (no BIOS image, disassembly or trace).

- **Format codec** (`platforms/sega-cd/runtime/scd_native_bram.c/.h`): pure C11 functions over byte arrays, no machine state. 64-byte blocks;
  block 0 reserved; the last block is the plain footer (11 x `_`, `00 00 00 00 40`, free blocks and file count each as a 16-bit repeat code in 4
  word slots, `SEGA_CD_ROM 00 01 00 00 00`, `RAM_CARTRIDGE___`); 16-byte directory entries {name[11], mode `$00`/`$FF`, start.w, size.w}, two per
  block, always ECC-encoded, growing down from the footer (entry k in block `blocks - 2 - k/2`, decoded bytes 16-31 for even k, 0-15 for odd k);
  data contiguous from block 1 in directory order (plain: 64 bytes per block; protected: 32 bytes, ECC-encoded). ECC: frame {CRC-16/XMODEM, 32
  bytes, NOT CRC} -> 48 six-bit symbols -> 8 interleaved RS codewords over GF(2^6) (x^6+x+1) -> 8 bit-plane RS codewords over GF(2^8) (`0x11D`).
  Decoding is the product code: RS8 corrects bit errors, a column it cannot correct is left to RS6 (which corrects a whole-byte symbol), and the
  CRC (either copy) is the verdict - any single corrupted byte of a block is corrected. Free blocks = blocks - 2 - (files/2 + 1) - sum(sizes),
  maintained incrementally (formatted: blocks - 3 = 125). Every image is validated before use (formatted, counters valid, directory decodable,
  entries contiguous from block 1 and inside the data area); anything else is a corrupt medium, never trusted.
- **Service** (`scd_native.c`): the `_BURAM` entry checks the selector and preconditions and records the arguments; the call continues on a
  continuation entry (`SCD_NSVC_S_BURAM_STEP`) as steps whose progress is `ScdNativeBram` (plain integers, inside `ScdNativeFirmware`): ARGS (name
  or table from guest memory), LOAD (the medium through the bus into the call's image, at most 8 blocks = `$200` bytes per step; footer only for
  BRMINIT/BRMSTAT, nothing for BRMFORMAT, the whole medium otherwise), WORK (the codec operation on the image), COPY_IN/COMMIT (BRMWRITE data,
  then the directory entry), COMPARE (BRMVERIFY), COPY_OUT (BRMREAD data, BRMDIR records), FLUSH (changed blocks back through the bus, ascending:
  data, directory, footer; at most 8 blocks per step), RETURN (outputs, carry, other condition codes clear, D2-D7/A2-A6 untouched, RTS). Each call
  starts with nothing loaded (the guest may have written the medium). A Word RAM destination is probed before a step's first write; a Word RAM
  wait restores `ScdNativeFirmware` (the image included) and retries the step. The medium is reached only by guest reads/writes: without
  `--backup-ram` the first access is the typed stop `backup_ram_unsupported` (the firmware never answers "no RAM" from a peek at device state).
- **Typed faults**: selectors 9 and 10 (no public contract) and above are class 2. Class 3 (detail): a `_BURAM` call while one is in progress,
  e.g. from an interrupt handler (`$0100`); any selector but BRMINIT before BRMINIT (`$0200`; the bulletins require BRMINIT first); a
  BRMWRITE/BRMVERIFY flag other than `$00`/`$FF` (`$0300` | flag) or a block count of 0 (`$0400`); the continuation reached outside its call
  (`$0500`). The original system is not interrupt-safe during a call either.
- **Choices for disputed or unresolved items** (each a documented firmware choice pending reference qualification, ADR 0365 section 6):
  1. BRMWRITE/BRMVERIFY table word = **block count** (disputed; the manual's sample `$0008`, megadev, and the table mirroring the directory entry);
     BRMWRITE D1.L (bulletins: must be 0) is ignored.
  2. BRMDIR D1 low word = buffer capacity in **entries**, high word = matching entries to skip (disputed; the manual reading); record byte 11 is
     `0` (megadev; the mode-byte reading is unresolved); carry set when more entries match than the capacity.
  3. Footer repeat codes accept a value present in **at least 3 of the 4** slots (the research recommendation; `buram` states this rule but
     effectively requires 4 of 4); writes store all 4. An invalid counter makes the medium unusable: BRMSTAT answers D0.W = D1.W = `$FFFF` (the
     manual: negative means format needed), search/read/delete/directory/write answer carry set.
  4. BRMINIT classification: formatted when footer bytes `$20-$3F` equal the format id (the GPGX heuristic); `SEGA_CD_ROM` alone is "other format"
     (D1.W = 2); anything else unformatted (D1.W = 1); D0.W = 2 (8 KiB in `$1000` units) in every case. "No RAM" (D1.W = 0) is never answered: an
     absent medium is the typed stop. The `$640` scratch area is not used. Write protect is not modelled (no retail register).
  5. BRMINIT/BRMSTAT display string (12 bytes at A1, content unresolved): the footer's 11-byte volume field and a 0, written only for a formatted
     medium.
  6. BRMSERCH A0 = the sub address of the file's first data byte, `$FE0001 + $80 x start` (unresolved which address the original returns); D1.B =
     mode with the upper bytes kept (unresolved).
  7. BRMREAD decodes every protected block before writing any byte: an uncorrectable block is carry set with the buffer untouched; corrected
     errors are not written back (both unresolved).
  8. Same-name BRMWRITE: the old file is credited (deleted, then the new one appended) when the result fits, otherwise carry set with nothing
     changed (the `buram` rule; the bulletins' "cannot overwrite when full" is consistent with it). Admission keeps the free counter >= 0,
     counting the directory block an odd file count needs: **stricter than `buram`**, which can store -1 (a value a reader treats as unformatted).
  9. BRMVERIFY: carry set with D0.W = `$FFFF` when the mode, block count or data differ or a protected block is uncorrectable; D0.W = 0 when the
     file is not found or the medium unusable.
  10. BRMFORMAT writes the footer only (directory and data blocks untouched; whether the original clears them is unresolved). Directory blocks a
     write or delete rewrites hold zero in every slot at or beyond the file count (a vacated slot is cleared; `buram` leaves stale bytes there -
     readers ignore both). Data blocks beyond the end after a delete keep their old bytes.
- **Interoperability** (release-blocking): the codec reproduces the five public test vectors byte for byte; the native firmware's image after a
  format/write/delete/overwrite sequence equals an independent Python model of the format byte for byte, the model parses it, and an image the
  model writes is read by the firmware (`tests/sega_cd_bram_codec_test.c`, `tests/sega_cd_native_bram_test.py` cases `bram`, `bram_import`).
  The choices above that differ from `buram` (zeroed vacated slots, the stricter admission) produce images every reader of the format accepts.

- **Mutations need a consistent medium.** Before a write, overwrite or delete the footer is reconciled with the directory: free = blocks - 2 - (files / 2 + 1) -
  the files' sizes, no two files of one name, contiguous files below the directory (`scd_bram_reconcile`). A medium that contradicts itself, however
  correctly each block is encoded, can still be searched and read; a mutation answers carry set and leaves every byte as it was, because new counters
  derived from a wrong one could give away another file's blocks.
- **Reference check** (an authorized US Model 1 BIOS and one locally held title; local evidence only, no image or byte is retained here): after the same
  unattended run from the same formatted medium, the title's save written through the native firmware equals the one written through the original in every
  data, directory and footer block. The only difference is the reserved block 0, which the original uses as scratch and the native firmware leaves alone.
  Each firmware reads the other's medium and leaves the files unchanged. This supports choice 1 (the table word is a block count) and the directory layout
  for the cases that title uses; the other choices are still unqualified.

### 2.11 The main boot-ROM library (slice 3)

`$280`-`$3A3` is a table of 73 documented addresses that a game calls with JSR. The contracts come from the public megadev headers and documentation,
the technical bulletins and the hardware manual; no BIOS image or disassembly is a source. 39 entries with a usable contract are native; the others
(below) stay class 1.

- **Execution.** An entry runs as bounded steps: at most 256 VDP words (or the matching amount of RAM) per step. A call that needs more keeps a 12-byte
  frame on the guest stack (entry, tag, two progress longs) and continues on one continuation entry, as CDCTRN does; there is no firmware state, so
  a library call inside an interrupt handler is safe. Every step addresses the VDP afresh, so a handler that moves the VDP address between two steps
  does not misplace the rest. The main
  processor never waits for Word RAM: an access it does not own is the machine's ordinary result (a read is a typed stop, a write is ignored and counted).
- **Registers.** Only documented outputs change. The documented clobber lists are permissions, not effects: a preserved register is always safe.
- **VDP state** goes through the register cache `$FFFDB4` as documented; DMA entries enable DMA from the cached register 1 and restore it. Fills, maps and
  text advance by the cached auto-increment (register 15), which each step also writes to the VDP: a program that changes register 15 without the cache gets
  the cached value. The clears, the sprite list and the palette have a fixed layout: they work at increment 2 and restore the cached value.
- **Implemented:** SET_HBLANK, READ_JOYPAD, DETECT_CONTROLLER, CLEAR_VRAM, CLEAR_TABLES, CLEAR_VSRAM, LOAD_DEFAULT_VDP_REGS, LOAD_VDP_REGS, VDP_FILL,
  VDP_FILL_CLEAR, DMA_FILL_CLEAR, LOAD_MAP, LOAD_MAP_TEMPLATE, PLANE_FILL, DMA_XFER, DMA_XFER_WORD_RAM, VDP_DISP_ENABLE/DISABLE, LOAD_PAL,
  LOAD_PAL_UPDATE, COPY_PAL, CLEAR_RAM, VBLANK_WAIT, VBLANK_WAIT_DEFAULT, COPY_SPRLIST, SET_HBLANK_WORK_RAM, DISABLE_HBLANK, PRINT, LOAD_1BPP_TILES,
  LOAD_STAMP_MAP, PRNG_MOD, PRNG, CLEAR_COMM, TRIGGER_IFL2, SET_VBLANK, LOAD_MAP_HORIZ, TO_BCD_BYTE, TO_BCD, BLANK_DISPLAY (and `$364`, section 2.7).
- **Choices for disputed or undocumented items**, each pending reference qualification:
  1. Counts: fills, DMA, maps and tiles take a count; LOAD_STAMP_MAP (documented), CLEAR_RAM and the palette record take count - 1.
  2. The PRNG is our own 16-bit xorshift (7, 9, 8) over `$FFFE2A`, never 0: a game's random sequence differs from the original's.
  3. DMA_FILL_CLEAR and the VRAM clears write through the data port: the same memory result as a DMA fill at auto-increment 2, without its device time.
  4. CLEAR_TABLES clears planes A and B (`$C000`-`$FFFF`), the window (`$A000`, 4 KiB) and the first sprite entry. CLEAR_COMM leaves the COMSTAT cache.
  5. TO_BCD(_BYTE) above 9999 (99), PRNG_MOD 0, an odd or oversized CLEAR_RAM, a palette record past colour 63, a rectangle of 2^32 cells, and an H-INT handler outside work RAM
     (SET_HBLANK_WORK_RAM) are class 3.
- **The frame protocol.** VBLANK_WAIT stores flags in `$FFFE26` and sleeps until a V-INT handler clears them. A program that installed no handler of its
  own would sleep forever, so the native default V-INT handler serves it: when the flags are not 0 it copies the sprite list (bit 0) and the palette
  (update flag), calls `_vint_ex`, reads the pads and clears the flags. With the flags 0 it touches neither the VDP nor the controller ports.
- **Not implemented (class 1):** the system entries `$280`-`$28C` (BIOS user interface, resets), VBLANK_HANDLER `$290` (RTE or RTS return and register
  rules unresolved), DMA_FILL, the decompressors, the sprite-object entries, the fonts (glyphs must be project-authored), INPUT_REPEAT_DELAY,
  COMM_SYNC and the COMM helpers, DMA_COPY, the palette fades, DMA_QUEUE, and the entries with no public description.

### 2.12 Snapshots

A state of a native program (save states, rewind) carries one more section, `NATIVE` (id 20), and the machine flag `$0040` (ADR 0279's container, unchanged
otherwise; a program with an original BIOS writes exactly the container it wrote before). The section holds a schema word and every execution-affecting
field of `ScdNativeFirmware` in a fixed order owned by the firmware (`scd_native_state_visit`). Not saved: the fault record (a stopped machine is never
saved) and the step counters. Compile-time size checks fail the build when a new field is not added.

A correct digest says that a file is undamaged, not that the console can be in that state. `scd_native_state_valid` therefore judges the staged machine, before
anything is replaced, by what the firmware's own steps can produce:

- **The boot**: the index range of each phase, the processor on its reset entry while its bootstrap runs, the order the two processors' handshake imposes, the
  SP descriptor and the number of boot blocks that follows from it, and the disc read each phase performs.
- **The CD layer**: queued requests the dispatcher could have queued; `busy` exactly when a TOC is read or DRVINIT's pause runs; a TOC whose tracks ascend below
  the lead-out, and nothing outside it; a hold only on a running read; ring blocks with a Mode 1 header, at most as many as the hold allows; a one-track
  music mode only on an audio track of a valid TOC. Before the sub program runs the layer does not exist (all zero).
- **`_BURAM`**: the phases each selector has; the blocks it has loaded and may have changed; and, once its work is done, an image that agrees with the call: the
  file it reads, compares or has written, at the position and size the directory gives, in a medium that reconciles.

Guest addresses carry no condition: they are only used through the bus. The state is bound to the firmware identity (in place of the BIOS digest), so a state
of another firmware version is refused. Evidence: `sega_cd_native_snapshot_test` (round trips, accepted mid-call states built from the independent format model,
and impossible states with recomputed digests).

### 2.13 Profiles, versions and eligibility

- **One version.** `scd_native_abi.h` holds the implementation version and the ABI version. The ROM shape's serial field (`$180`, `FW mm.nn-ABI vv`), `--describe`,
  `status.json` and the identity are derived from them; `sega_cd_firmware_report.py check` refuses an inventory that states another version, or whose
  implemented selectors, library entries or profiles are not the runtime source's.
- **One regional rule.** `select_firmware_profile` (`firmware_profiles.hpp`) maps the disc header's region field (letters J, U, E, or one hexadecimal digit of region
  bits) to a supported profile. The build, the emitter, the boot contract and the launcher all ask it. A field that is empty or no region code is
  `firmware_region_unrecognized`; regions without a supported profile are `firmware_region_unsupported`. `--firmware-profile <id>` asks for a profile by name
  and is refused when it is unknown, unsupported or for another region. Nothing is ever assumed to be a US disc.
- **A program's firmware statement** is genuine when its identity is the one of its stated version, ABI and profile (`judge_native_firmware`). A genuine program
  of another implementation version carries its own firmware whole: it stays playable, and a rebuild replaces the firmware (save states of the old program do
  not load in the new one; backup RAM does). Another ABI, another profile or a statement that does not add up is not a program to run.
- **Backup RAM moves between versions of one disc.** The launcher judges a medium with the runtime's own codec (`scd_native_bram.c`, section 2.10), copies it whole and byte for byte
  only when it is formatted, reconciled and holds a file, and keeps what it replaces. Save states and recordings stay with their firmware.

## 3. Consequences

- The product contains no firmware code; "the program is the recompiled game plus native platform services" holds literally.
- A game that executes firmware code as data (copies, checksums, jumps into the middle of a routine) cannot work and stops typed; the documented ABI is
  the whole contract.
- Each service is reviewable C next to its contract row and tested with project-authored synthetic discs (`tests/sega_cd_native_*_test.py`).

## 4. Risks

- **Timing fidelity versus the BIOS.** Step costs are fixed firmware choices; a game whose behavior depends on exact BIOS instruction timing (busy
  loops calibrated against a BIOS call, races with the sub kernel) may diverge. Mitigation: costs are documented and deterministic; reference
  qualification (ADR 0365 section 6) measures divergence per title.
- **Undocumented entry points.** Games that call undocumented BIOS addresses stop typed (entry not compiled); they are inventoried, not guessed.
- **Atomic steps.** A native step cannot be interrupted midway; interrupt latency inside long firmware work is coarser than on hardware (bounded by the
  per-step chunk size).
