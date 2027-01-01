#!/usr/bin/env python3
"""SEG-154 (ADR 0366): project-authored synthetic discs for the native Sega CD firmware. Stdlib only; no BIOS or commercial byte.

The disc's IP and SP are written against the documented firmware ABI, not against a BIOS-specific layout: the SP starts with the documented
module header ("MAIN-SUBCPU", start offset to a jump-offset table of usercall entries), the IP runs at $FF0000.

Cases:
  boot        IP marks main work RAM, waits for the SP's main routine to publish COMSTAT1 = $5A5A, writes DONE, stops. SP: usercall0 marks PRG
              RAM $8000, usercall1 publishes COMSTAT1 and stops. Expected: both markers, DONE, the firmware placed IP/SP from the disc.
  large_ip    the same with an IP area that spills into sector 1 and the SP at $1000 (the larger-security-block header form).
  not_bootable  sector 0 lacks the disc identification: the firmware must refuse with BOOT_NOT_BOOTABLE (a firmware fault, no game code runs).
  bad_sp      the SP descriptor's size is absurd (larger than PRG RAM): BOOT_BAD_HEADER.
  bad_sp_table  the SP header's start offset points outside the module: BOOT_SP_INVALID.
  bad_sp_wrap   the SP start offset is $FFFFFFFE (a wrap-around attempt): BOOT_SP_INVALID.
  kernel      the kernel's interrupt processing under load: the SP's init installs its own level-3 handler by rewriting the documented
              _LEVEL3 jump slot ($5F82) and its usercall2 counts level-2 interrupts; main starts the timer (IEN3 added with OR, as documented)
              and runs the cdbios read sequence while the IP raises IFL2 three times. Expected: 5 timer interrupts through the guest slot,
              every level 2 (the IP's 3 and the firmware V-INT's) counted by usercall2 and in _INT2FLAG, and the read data intact (levels 2,
              3, 4 and 5 interleave).
  mod_game    a per-frame game (the rules and work-RAM cells of the BIOS-loader fixture's `mod_game`) whose step word the SP reads from LBA 16: the target
              of the mod tests (ADR 0373).
  add_time    $39C (ADR 0370 section 7) over ADD_TIMES, then a digit that is none: the typed invalid request.
  marker      the IP clears the PRG-RAM write protection ($A12002), then the SP's main routine overwrites the first word of the native entry its _WAITVSYNC slot names (a guest write to firmware
              memory) and calls _WAITVSYNC: the entry is no longer the firmware's, so it must reach the generated dispatch and stop typed (entry_not_compiled).
  protected   the same without the IP clearing the protection: the sub's write below $5400 is ignored, _WAITVSYNC is the firmware's and the program finishes (ADR 0370 section 7).
  bad_selector  the SP's main routine calls _CDBIOS with an undocumented selector ($0001): the typed firmware fault (unknown selector).
  bad_request   the SP calls ROMREADN with a sector no MSF time can name: the typed firmware fault (invalid request, detail = the sector).
  cdda_selector the SP calls MSCSCANFF (documented, CD-DA scan: not implemented - the drive model has no scan command): the typed firmware
              fault (unimplemented), never a silent success.
  cdbios      the SP's main routine uses the documented CD-BIOS calls the way a game does: DRVINIT {1,$FF} then CDBCHK until done,
              CDBTOCREAD track 1, ROMREADN {16, 4} with the CDC destination set to the sub CPU and CDCSTAT / CDCREAD / CDCTRN / CDCACK per
              block into PRG RAM, CDBCHK until done, FDRSET $0200, CDBSTAT. Expected: the four blocks' user data and headers in PRG RAM, the
              TOC answer, the CDBSTAT table address, then the handshake.
  cdrom       the other CD-ROM / CDC / LED / drive calls: LEDSET, CDCSETMODE $000C, ROMSEEK {20}, ROMREAD {20} for one block, ROMPAUSEON,
              ROMPAUSEOFF and the next block, ROMREADE {22, 23} for two blocks, CDCSTOP, CDCSTART and one block (whatever the drive delivers
              next: the caller checks its header), MSCSTOP, CDBSTAT. Expected: blocks 20, 21, 22, 23 and a block whose data matches its own
              header, the LED mode and the drive stopped in _CDSTAT.
  ring        DRVINIT {$81, $FF} (auto-play track 1), CDBSTAT after the documented settle, then ROMREAD {16}, a stall of many drive ticks
              without reading (the kernel must hold the drive without losing a block), then 16 blocks.
  hold_pause  ROMREAD {16}, a stall until the kernel holds the ring (drive paused, three blocks undelivered), ROMPAUSEON, ROMPAUSEOFF, a second
              stall, then 10 blocks: ROMPAUSEOFF must not resume over the undelivered blocks (blocks 16-25 intact, in order).
  skip        ROMREADN {16, 4}; CDCREAD, then CDCREAD again with no CDCACK in between (the manual's load sample does this after a header
              mismatch): the second must return block 17's header, never block 16 again (CDCREAD consumes the block, CDCACK only ends it).
  hold_cdcstart ROMREAD {16}, a stall until the kernel's ring hold pauses the drive, CDCSTOP, CDCSTART: a block must arrive (the kernel's own
              hold is resumed), never a silent forever-wait.
  hdr_race    40 trials: ROMREADN {16, 2}, block 16 taken, block 17 prepared (CDCREAD), a ROMREAD {30} queued just after a drive tick, then a
              growing delay before CDCTRN so the drive tick that starts the read (and clears the ring) lands inside the multi-step copy in some
              trials. A CDCTRN that returns carry clear must have stored block 17's header; the others return carry set.
  toc         CDBTOCREAD of a track beyond the disc (carry set, D0 = 0), CDBTOCREAD while a DRVINIT re-read is reading the TOC (carry set),
              then after it (carry clear, track 1).
  regs        the register / condition-code contract of the 20 implemented selectors: D2-D7 / A2-A6 sentinels survive every call, the CCR
              returns with only the carry (set only for the second CDCTRN of one CDCREAD), A0 / A1 as documented.
  replace     five ROMSEEK requests back to back: a newer request takes the place of one that waits, so the drive ends at the last one's sector.
  wram        CDCTRN whose destination crosses from PRG RAM into 2M Word RAM the main CPU has not yet given to the sub: the copy waits and
              completes intact (A0 advanced by $800).
  nest        the cdbios sequence while a guest level-3 timer handler calls _CDBIOS (CDBSTAT, CDCSTAT, CDBCHK) at a high rate.
  bad_open    ROMREADN {16, $FFFFFFEF} (sector + count = $FFFFFFFF): the typed invalid request (detail = the count), never an open-ended read.
  leds        _CDSTAT's LED word with the drive paused, then LEDSET 5 (both on / red only, blinking) and the LED register.
  CD-DA cases (disc: data track 1 of 48 sectors, audio track 2 = LBA 48-67, audio track 3 = an in-file INDEX 00 pregap at 68-77 then
  INDEX 01 at LBA 78-97, lead-out 98; _CDSTAT snapshots of 32 bytes at RES+$20, +$40, +$60, +$80, +$A0):
  cdda_once   CDBTOCREAD 2 and 3 (D0.L / D1.B at RES+$10 / +$14 and +$18 / +$1C); MSCPLAY1 {2}: playing with song 2 in _CDSTAT (+$20),
              then paused at its end (+$40); MSCPAUSEOFF only resumes to pause again, MSCSTOP; MSCSEEK1 {3}:
              paused at track 3 (+$60); MSCPAUSEOFF plays it once and pauses at the disc's end (+$80).
  cdda_repeat MSCPLAYR {3} for many drive ticks, MSCPAUSEON (+$20), MSCSTOP; MSCPLAYT {00:02:58} (LBA 58) on to the disc's end (+$40).
  cdda_seek_fader  MSCSEEK {2} (+$20: paused at 00:02:48), MSCSEEKT {00:03:05} (+$40: paused at LBA 80, song 3), MSCPAUSEOFF; FDRCHG
              {$0100, $0040} until the volume reaches $100 (+$60), FDRCHG {$0300, $0400} (at once, +$80), FDRSET master $0200 (+$A0), MSCSTOP.
  Each of the three ends, after its results, with one invalid request (the typed class-3 fault): cdda_once (after MSCSTOP and a MSCPAUSEOFF with no
  music position, the drive's resume: playing, +$A0) MSCSEEK {100} (no track number, detail 100), cdda_repeat MSCPLAY1 {100},
  cdda_seek_fader MSCPLAYT with a second that is none.
  cdda_bad_track  MSCPAUSEON with nothing playing (accepted), then MSCPLAY {4} on a 3-track disc: the drive plays from the disc's start (ADR 0370).
  cdda_bad_time   MSCPLAYT {00:10:00} beyond the disc: the drive goes to its end and rests there.
  cdda_data_time  MSCPLAYT {00:02:10} (LBA 10, inside the data track): plays on from there; the data is silent.
  bram        (_BURAM, slice 4) run with --backup-ram <all-zero 8 KiB image> --backup-ram-out <file>: BRMINIT reports the medium unformatted,
              BRMFORMAT, BRMINIT, BRMSTAT (125 free), BRMWRITE of a plain, a protected and a second plain file, BRMSTAT, BRMSERCH (found and
              missing), BRMREAD of the protected and a plain file, BRMDIR (all, and skip 1 / capacity 1: carry set), BRMVERIFY (match, data
              mismatch, missing), BRMDEL (compaction; missing), BRMSTAT, BRMREAD of the moved file, BRMSERCH of the moved file, BRMWRITE over
              an existing name, BRMSTAT, BRMVERIFY. One 32-byte record per call (SR, D0, D1, A0, A1); D2-D7 / A2-A6 sentinels at the end. The
              test compares the final image with an independent Python implementation of the public format. Without --backup-ram the first
              call is the typed stop backup_ram_unsupported.
  bram_import the medium is written by the test's Python format model (a plain and a protected file): BRMINIT, BRMSTAT, BRMDIR, BRMREAD of
              both, BRMSERCH - the native firmware reads an image it did not write.
  bram_mutate _BURAM on a medium the test supplies (the Python model's files, correct or with contradictory counters): search and read, then a new write,
              an overwrite and a delete, and the read again.
  bram_selector _BURAM selector 9 (no public contract): the typed fault class 2.
  bram_noinit BRMSTAT before BRMINIT: the typed invalid request (class 3, detail $0200).
  boot_copy   (file-first, ADR 0367) the disc has an ISO9660 volume (one data-only file); the IP copies a routine of its own to work RAM $FF9000 and
              calls it there. The routine holds an assertion (a conditional branch over one trap word). It stores $A0A0 at RESULT+4.
  mainlib     (boot-ROM library, slice 3; tools/sega_cd_native_mainlib_fixture.py) the IP calls the implemented library entries with
              sentinel registers and a register snapshot after each call, and reads every documented effect back (VDP ports, work RAM, gate
              array); run with an input script holding A on pad 1. After DONE it calls $2EC (documented, not implemented): class-1 fault.
  mainlib_more (boot-ROM library, ADR 0369) the decompressors, font, VDP fill / copy / queue, fades, input repeat, COMM exchange and VBLANK_HANDLER.
  mainlib_endless  GFX_DECOMP of a code table that never ends: the typed invalid request after $400 bytes, never an endless step.
  pads        (ADR 0426) a program reads a six-button pad itself and through the library, in every order.
  mainlib_invalid  MAP_DECOMP of data whose tile width is 0: the typed invalid request (class 3, detail 0).

usage: sega_cd_native_firmware_fixture.py build --case CASE --out DIR [--variant cooked|raw]   -> DIR/disc.cue, DIR/track01.bin; prints expected JSON
"""
import argparse
import json
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_bios_loader_fixture as LF  # noqa: E402  (the minimal ISO9660 volume)
import sega_cd_fixture_disc as F  # noqa: E402

F.BIOS_HEADER = True
SUB_HOOK = None          # tools/sega_cd_reference_probe.py: a function(assembler) that emits the end of the sub program
import sega_cd_native_mainlib_fixture as ML  # noqa: E402

RESULT = 0xFFC000          # main work RAM result block (IP)
DONE = RESULT + 0xFE
SUB_MARK = 0x008000        # PRG RAM marker (SP)
GA_MAIN, GA_SUB = 0xA12000, 0xFF8000
SECTORS = 48
STRIDE = 2048             # CDCTRN advances A0 by a Mode 1 block's $800 user bytes: consecutive blocks load contiguously
CASES = ("boot", "large_ip", "not_bootable", "bad_sp", "bad_sp_table", "bad_sp_wrap", "cdbios", "cdrom", "kernel", "marker", "protected", "ring", "mainlib", "bad_selector",
         "bad_request", "cdda_selector", "hold_pause", "hold_cdcstart", "hdr_race", "toc", "regs", "replace", "wram", "nest", 
         "bad_open", "leds", "skip", "mainlib_invalid", "cdda_once", "cdda_repeat", "cdda_seek_fader", "cdda_bad_track", "cdda_bad_time", "cdda_data_time", "bram", "bram_import", "bram_selector", "bram_noinit", "bram_mutate", "boot_copy", "mainlib_more", "mainlib_endless", "mod_game", "handoff", "add_time", "pads")
CDSTAT = 0x5E80
AUDIO2, AUDIO2_N = SECTORS, 20                     # track 2: INDEX 01 at LBA 48, 20 sectors
AUDIO3_PRE, AUDIO3_N = 10, 20                      # track 3: 10 in-file INDEX 00 sectors, then INDEX 01 and 20 sectors
AUDIO3 = AUDIO2 + AUDIO2_N + AUDIO3_PRE            # LBA 78
LEADOUT = AUDIO3 + AUDIO3_N                        # LBA 98
AUDIO_CASES = ("cdda_once", "cdda_repeat", "cdda_seek_fader", "cdda_bad_track", "cdda_bad_time", "cdda_data_time")
WAITVSYNC = 0x5F10
RING_FIRST, RING_COUNT = 16, 16
COUNT3, COUNT2 = 0x008300, 0x008302
CDBIOS = 0x5F22
BUF, HDR, PARAM, RES = 0x010000, 0x020000, 0x008100, 0x008200   # PRG RAM: read buffer, headers, request tables, results
READ_FIRST, READ_COUNT = 16, 4
SNAP = 0x009000            # regs: one 64-byte register snapshot per call
WRAM_DEST = 0x07FD00       # wram: a CDCTRN destination $300 bytes below 2M Word RAM (sub $080000)
HDR_TRIALS, HDR_DELAY0, HDR_DELAY_STEP = 40, 15000, 60
REGS_ORDER = (0x95, 0x96, 0x85, 0x80, 0x10, 0x83, 0x81, 0x18, 0x20, 0x8A, 0x8B, 0x8C, 0x8C, 0x8D, 0x21, 0x17, 0x08, 0x09, 0x89, 0x87, 0x89, 0x02)


def ip_program(pad, ifl2=0, order=None):
    m = F.Asm(F.ip_base())
    if ifl2:
        m.move_sr(0x2700)                                        # only the explicit IFL2s below (the firmware enters with V-INT unmasked)
    if not F.IP_PREFIX:                                           # a real security block has called it with its own arguments
        m.jsr(F.absl(0x000364))                                     # the startup presentation entry every disc's security block calls: returns
    m.move("w", F.imm(0x1111), F.absl(RESULT))                  # (reached only after it returned)
    if order is not None:                                        # marker: the SP's main routine writes on this order, after (or without) the protection is cleared
        if order:
            m.clr("b", F.absl(GA_MAIN + 2))
        m.move("w", F.imm(1), F.absl(GA_MAIN + 0x10))
    if ifl2:
        m.move("w", F.imm(ifl2 - 1), F.d(2))
        m.label("pulse")
        m.move("b", F.imm(0x01), F.absl(GA_MAIN))                # IFL2: level 2 to the sub
        m.label("acked")
        m.btst(0, F.absl(GA_MAIN))
        m.bcc("ne", "acked")
        m.dbra(2, "pulse")
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(GA_MAIN + 0x22))      # COMSTAT1
    m.bcc("ne", "wait")
    m.move("w", F.imm(0x2222), F.absl(RESULT + 2))
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    code = m.assemble()
    return code + bytes(pad)


BOOT_COPY_DEST, BOOT_COPY_AT, BOOT_COPY_FILE = 0xFF9000, 0x400, 24     # boot_copy: the copy's address, its source offset in the IP, the LBA of the one ISO9660 file


def boot_copy_ip():
    """The IP copies a routine of itself (position independent, 80 bytes) to BOOT_COPY_DEST, calls it, then goes on as ip_program's end does."""
    r = F.Asm(BOOT_COPY_DEST)
    r.moveq(1, 0)
    r.bcc("ne", "past")                                          # an assertion: never taken path = one line-A word
    r.w(0xA000)
    r.label("past")
    r.move("w", F.imm(0xA0A0), F.absl(RESULT + 4))
    for _ in range(32):
        r.nop()
    r.rts()
    routine = r.assemble()
    assert b"\xA0\x00" in routine and 64 <= len(routine) <= 0x100
    m = F.Asm(F.ip_base())
    if not F.IP_PREFIX:                                           # a real security block has called it with its own arguments
        m.jsr(F.absl(0x000364))
    m.move("w", F.imm(0x1111), F.absl(RESULT))
    m.move("l", F.imm(F.ip_base() + BOOT_COPY_AT), F.a(0))
    m.move("l", F.imm(BOOT_COPY_DEST), F.a(1))
    m.move("w", F.imm(len(routine) // 2 - 1), F.d(0))
    m.label("copy")
    m.move("w", ("inc", 0), ("inc", 1))
    m.dbra(0, "copy")
    m.jsr(F.absl(BOOT_COPY_DEST))
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(GA_MAIN + 0x22))
    m.bcc("ne", "wait")
    m.move("w", F.imm(0x2222), F.absl(RESULT + 2))
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    code = m.assemble()
    assert len(code) <= BOOT_COPY_AT
    return code + bytes(BOOT_COPY_AT - len(code)) + routine


def handoff_ip():
    """What the program finds at its start (ADR 0370 section 1): the memory mode register at the first instruction (RESULT+4), then main's Word RAM bank against the IP
    image in work RAM (RESULT+6: the count of long words that differ); then ip_program's handshake."""
    m = F.Asm(F.ip_base())
    m.move("w", F.absl(GA_MAIN + 2), F.absl(RESULT + 4))
    if not F.IP_PREFIX:
        m.jsr(F.absl(0x000364))
    m.move("w", F.imm(0x1111), F.absl(RESULT))
    m.lea(F.absl(0xFF0000), 0)
    m.lea(F.absl(0x200000), 1)
    m.moveq(0, 1)
    m.move("w", F.imm(0x600 // 4 - 1), F.d(0))
    m.label("compare")
    m.move("l", ("inc", 0), F.d(2))
    m.alu("cmp", "l", ("inc", 1), 2)
    m.bcc("eq", "same")
    m.quick("add", "w", 1, F.d(1))
    m.label("same")
    m.dbra(0, "compare")
    m.move("w", F.d(1), F.absl(RESULT + 6))
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(GA_MAIN + 0x22))
    m.bcc("ne", "wait")
    m.move("w", F.imm(0x2222), F.absl(RESULT + 2))
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    return m.assemble()


ADD_TIME = 0x00039C
ADD_TIMES = ((0x0059, 0x0001, 0, 0x0100, 0), (0x0059, 0x0059, 1, 0x0159, 0), (0x5959, 0x0101, 1, 0x6101, 0), (0x9900, 0x0100, 0, 0x0000, 1), (0x1074, 0x2001, 0, 0x3115, 0),
             (0x9974, 0x9974, 0, 0x9988, 1))          # (word at (A1), word below A2, X in, result, X out)


def add_time_ip():
    """$39C on each row of ADD_TIMES (result word, SR and A2 per row at RESULT+$10 + 8k), then a digit that is none: the typed invalid request."""
    m = F.Asm(F.ip_base())
    for k, (augend, addend, x, _, _) in enumerate(ADD_TIMES):
        at = RESULT + 0x10 + 8 * k
        m.move("w", F.imm(augend), F.absl(at))
        m.move("w", F.imm(addend), F.absl(at + 6))
        m.move("l", F.imm(at), F.a(1))
        m.move("l", F.imm(at + 8), F.a(2))
        m.w(0x44FC, x << 4)                                      # MOVE #x,CCR
        m.jsr(F.absl(ADD_TIME))
        m.w(0x40F9)                                              # MOVE SR,(xxx).L
        m.lw(at + 2)
        m.move("l", F.a(2), F.d(0))
        m.move("w", F.d(0), F.absl(at + 4))
    m.move("w", F.imm(0x1111), F.absl(RESULT))
    m.move("w", F.imm(0x0A00), F.absl(RESULT + 0x80))
    m.move("l", F.imm(RESULT + 0x80), F.a(1))
    m.move("l", F.imm(RESULT + 0x82), F.a(2))
    m.jsr(F.absl(ADD_TIME))
    m.stop(0x2700)
    return m.assemble()


def mod_game_ip():
    """ADR 0373: the per-frame game of tools/sega_cd_bios_loader_fixture.py (`mod_game`: same rules, same work-RAM cells) started by the native firmware: the sub CPU
    reads the step word from the disc through _CDBIOS and publishes it in COMSTAT2, the IP plays GAME_LENGTH frames, writes DONE and stops."""
    m = F.Asm(F.ip_base())
    m.jsr(F.absl(0x000364))
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(GA_MAIN + 0x22))          # COMSTAT1
    m.bcc("ne", "wait")
    m.move("w", F.absl(GA_MAIN + 0x24), F.absl(LF.GAME_STEP))
    LF.game_loop(m)
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    return m.assemble()


def call(code, fn):
    code.move("w", F.imm(fn), F.d(0))
    code.jsr(F.absl(CDBIOS))


def cdbios_main(code):
    """The CD-BIOS sequence a game's SP performs (documented calling conventions only)."""
    code.move("w", F.imm(0x01FF), F.absl(PARAM))                 # DRVINIT {startTNO 1, endTNO $FF}
    code.lea(F.absl(PARAM), 0)
    call(code, 0x0010)
    code.label("toc")
    call(code, 0x0080)                                            # CDBCHK: carry set while busy
    code.bcc("cs", "toc")
    code.move("w", F.imm(1), F.d(1))
    call(code, 0x0083)                                            # CDBTOCREAD track 1
    code.move("l", F.d(0), F.absl(RES))
    code.move("b", F.d(1), F.absl(RES + 4))
    code.move("l", F.imm(READ_FIRST), F.absl(PARAM + 4))           # ROMREADN {sector, count}
    code.move("l", F.imm(READ_COUNT), F.absl(PARAM + 8))
    code.lea(F.absl(PARAM + 4), 0)
    call(code, 0x0020)
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))               # CDC destination (DD): sub CPU read
    code.lea(F.absl(BUF), 2)
    code.lea(F.absl(HDR), 3)
    code.move("w", F.imm(READ_COUNT - 1), F.d(5))
    code.label("block")
    call(code, 0x008A)                                            # CDCSTAT
    code.bcc("cs", "block")
    call(code, 0x008B)                                            # CDCREAD
    code.bcc("cs", "block")
    code.move("l", F.a(2), F.a(0))
    code.move("l", F.a(3), F.a(1))
    call(code, 0x008C)                                            # CDCTRN
    code.bcc("cs", "fail")
    code.move("l", F.a(0), F.a(2))
    code.move("l", F.a(1), F.a(3))
    call(code, 0x008D)                                            # CDCACK
    code.dbra(5, "block")
    code.label("idle")
    call(code, 0x0080)
    code.bcc("cs", "idle")
    code.move("w", F.imm(0x0200), F.d(1))
    call(code, 0x0085)                                            # FDRSET
    call(code, 0x0081)                                            # CDBSTAT (after FDRSET: the table shows the new volume)
    code.move("l", F.a(0), F.absl(RES + 8))
    code.move("w", F.imm(0x600D), F.absl(RES + 12))
    code.bra("publish")
    code.label("fail")
    code.move("w", F.imm(0xBAD0), F.absl(RES + 12))
    code.label("publish")


def read_block(code, tag):
    """CDCSTAT / CDCREAD / CDCTRN / CDCACK for one block into (A2) with its header at (A3); A2/A3 advance."""
    code.label(tag)
    call(code, 0x008A)
    code.bcc("cs", tag)
    call(code, 0x008B)
    code.bcc("cs", tag)
    code.move("l", F.a(2), F.a(0))
    code.move("l", F.a(3), F.a(1))
    call(code, 0x008C)
    code.bcc("cs", "fail")
    code.move("l", F.a(0), F.a(2))
    code.move("l", F.a(1), F.a(3))
    call(code, 0x008D)


def wait_idle(code, tag):
    code.label(tag)
    call(code, 0x0080)
    code.bcc("cs", tag)


def request(code, fn, *longs):
    for i, v in enumerate(longs):
        code.move("l", F.imm(v), F.absl(PARAM + 4 * i))
    code.lea(F.absl(PARAM), 0)
    call(code, fn)


def cdrom_main(code):
    code.move("w", F.imm(0x0005), F.d(1))
    call(code, 0x0095)                                            # LEDSET mode 5
    code.move("w", F.imm(0x000C), F.d(1))
    call(code, 0x0096)                                            # CDCSETMODE: Mode 1, deliver error blocks, re-read
    wait_idle(code, "toc")                                        # the kernel's initial TOC read
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))               # CDC destination (DD): sub CPU read
    code.lea(F.absl(BUF), 2)
    code.lea(F.absl(HDR), 3)
    request(code, 0x0018, 20)                                     # ROMSEEK 20
    wait_idle(code, "seek")
    request(code, 0x0017, 20)                                     # ROMREAD 20
    read_block(code, "b20")
    request(code, 0x0008)                                         # ROMPAUSEON
    wait_idle(code, "pause")
    wait_cdstat(code, "held", 1, 0x05)                            # CDBSTAT while paused: rom status byte
    code.lea(F.absl(0x5E81), 1)
    code.move("b", ("ind", 1), F.absl(RES + 16))
    request(code, 0x0009)                                         # ROMPAUSEOFF
    read_block(code, "b21")
    request(code, 0x0021, 22, 23 + 150)                           # ROMREADE 22..23 (the last one as an absolute frame number, ADR 0370)
    read_block(code, "b22")
    read_block(code, "b23")
    call(code, 0x0089)                                            # CDCSTOP
    request(code, 0x0017, 17)                                     # ROMREAD 17: the drive plays again ...
    wait_idle(code, "replay")
    call(code, 0x0089)                                            # ... CDCSTOP: no data kept ...
    call(code, 0x0087)                                            # ... CDCSTART: the next block, whichever it is
    read_block(code, "bany")
    call(code, 0x0089)
    request(code, 0x0002)                                         # MSCSTOP
    wait_idle(code, "stop")
    wait_cdstat(code, "halted", 0, 0x00)
    call(code, 0x0081)                                            # CDBSTAT
    code.move("l", F.a(0), F.absl(RES + 8))
    code.move("w", F.imm(0x600D), F.absl(RES + 12))
    code.bra("publish")
    code.label("fail")
    code.move("w", F.imm(0xBAD0), F.absl(RES + 12))
    code.label("publish")


def ring_main(code):
    code.move("w", F.imm(0x81FF), F.absl(PARAM))                 # DRVINIT {$81: auto-play track 1, $FF}
    code.lea(F.absl(PARAM), 0)
    call(code, 0x0010)
    wait_idle(code, "drvinit")
    code.label("seeking")                                         # auto-play: the drive seeks, then plays
    call(code, 0x0081)
    code.move("b", ("ind", 0), F.absl(RES + 18))
    code.immop("cmp", "b", 0x01, F.absl(RES + 18))
    code.bcc("ne", "seeking")                                     # until auto-play plays
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))
    code.lea(F.absl(BUF), 2)
    code.lea(F.absl(HDR), 3)
    request(code, 0x0017, RING_FIRST)                             # ROMREAD (continuous)
    code.move("w", F.imm(15), F.d(6))                             # stall: many drive ticks without taking a block
    code.label("stall_o")
    code.move("w", F.imm(0xFFFF), F.d(7))
    code.label("stall_i")
    code.dbra(7, "stall_i")
    code.dbra(6, "stall_o")
    code.move("w", F.imm(RING_COUNT - 1), F.d(5))
    code.label("rblock")
    read_block(code, "rb")
    code.dbra(5, "rblock")
    call(code, 0x0089)
    code.move("w", F.imm(0x600D), F.absl(RES + 12))
    code.bra("publish")
    code.label("fail")
    code.move("w", F.imm(0xBAD0), F.absl(RES + 12))
    code.label("publish")


def stall(code, tag, outer=15):
    """Many drive ticks without taking a block."""
    code.move("w", F.imm(outer), F.d(6))
    code.label(tag + "_o")
    code.move("w", F.imm(0xFFFF), F.d(7))
    code.label(tag + "_i")
    code.dbra(7, tag + "_i")
    code.dbra(6, tag + "_o")


def carry_to(code, tag, ea):
    """Store the carry (1 / 0) as a word at ea (branch first: MOVE clears the carry)."""
    code.bcc("cs", tag + "_set")
    code.move("w", F.imm(0), ea)
    code.bra(tag + "_end")
    code.label(tag + "_set")
    code.move("w", F.imm(1), ea)
    code.label(tag + "_end")


def ok_or_fail(code):
    code.move("w", F.imm(0x600D), F.absl(RES + 12))
    code.bra("publish")
    code.label("fail")
    code.move("w", F.imm(0xBAD0), F.absl(RES + 12))
    code.label("publish")


def hold_pause_main(code):
    wait_idle(code, "toc0")
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))
    code.lea(F.absl(BUF), 2)
    code.lea(F.absl(HDR), 3)
    request(code, 0x0017, RING_FIRST)
    stall(code, "s1")                                             # the kernel holds the ring: drive paused, blocks undelivered
    request(code, 0x0008)                                         # ROMPAUSEON
    wait_idle(code, "wp")
    request(code, 0x0009)                                         # ROMPAUSEOFF: must not resume over the held blocks
    wait_idle(code, "wq")
    stall(code, "s2")
    code.move("w", F.imm(9), F.d(5))
    code.label("rblock")
    read_block(code, "rb")
    code.dbra(5, "rblock")
    call(code, 0x0089)
    ok_or_fail(code)


def skip_main(code):
    wait_idle(code, "toc0")
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))
    request(code, 0x0020, 16, 4)                                  # ROMREADN {16, 4}
    for k in range(2):
        code.label(f"st{k}")
        call(code, 0x008A)                                        # CDCSTAT
        code.bcc("cs", f"st{k}")
        call(code, 0x008B)                                        # CDCREAD (no CDCACK after the first)
        code.bcc("cs", "fail")
        code.move("l", F.d(0), F.absl(RES + 4 * k))
    call(code, 0x008D)                                            # CDCACK
    call(code, 0x0089)
    ok_or_fail(code)


def hold_cdcstart_main(code):
    wait_idle(code, "toc0")
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))
    request(code, 0x0017, RING_FIRST)
    stall(code, "s1")                                             # the kernel's ring hold paused the drive
    call(code, 0x0089)                                            # CDCSTOP
    call(code, 0x0087)                                            # CDCSTART: the next block, wherever the drive is
    code.move("w", F.imm(0x7FFF), F.d(5))
    code.label("st")
    call(code, 0x008A)
    code.bcc("cc", "got")
    code.dbra(5, "st")
    code.bra("fail")
    code.label("got")
    call(code, 0x0089)
    ok_or_fail(code)


def hdr_race_main(code):
    wait_idle(code, "toc0")
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))
    code.lea(F.absl(HDR), 3)
    code.move("w", F.imm(HDR_DELAY0), F.d(4))
    code.move("w", F.imm(HDR_TRIALS), F.d(5))
    code.label("trial")
    request(code, 0x0020, 16, 2)
    code.label("st")
    call(code, 0x008A)
    code.bcc("cs", "st")
    call(code, 0x008B)
    code.lea(F.absl(BUF + 0x8000), 0)
    code.lea(F.absl(BUF + 0xA000), 1)
    call(code, 0x008C)
    call(code, 0x008D)                                            # block 16 consumed
    code.label("st2")
    call(code, 0x008A)
    code.bcc("cs", "st2")
    call(code, 0x008B)                                            # block 17 prepared
    request(code, 0x0018, 0)                                      # ROMSEEK {0}: synchronise with a drive tick
    wait_idle(code, "sync")
    request(code, 0x0017, 30)                                     # started (ring cleared) at the next drive tick
    code.move("w", F.d(4), F.d(7))
    code.label("dl")
    code.dbra(7, "dl")
    code.lea(F.absl(BUF), 0)
    code.move("l", F.a(3), F.a(1))
    call(code, 0x008C)
    code.bcc("cs", "skip")
    code.move("l", F.a(1), F.a(3))                                # carry clear: header stored, then the trial's delay tag
    code.move("w", F.d(4), ("ind", 3))
    code.quick("add", "l", 4, F.a(3))
    code.label("skip")
    call(code, 0x008D)
    call(code, 0x0089)
    request(code, 0x0002)
    wait_idle(code, "stp")
    code.immop("add", "w", HDR_DELAY_STEP, F.d(4))
    code.dbra(5, "trial")
    code.move("w", F.imm(0x600D), F.absl(RES + 12))


def toc_main(code):
    wait_idle(code, "toc0")
    code.move("w", F.imm(2), F.d(1))
    call(code, 0x0083)                                            # track 2 of a one-track disc
    carry_to(code, "c0", F.absl(RES + 20))
    code.move("l", F.d(0), F.absl(RES + 24))
    code.move("w", F.imm(0x01FF), F.absl(PARAM))
    code.lea(F.absl(PARAM), 0)
    call(code, 0x0010)                                            # DRVINIT: the TOC is read again
    code.label("reading")
    call(code, 0x0081)
    code.immop("cmp", "b", 0x20, ("ind", 0))                    # CDBSTAT: reading the TOC
    code.bcc("ne", "reading")
    code.move("w", F.imm(1), F.d(1))
    call(code, 0x0083)                                            # during the re-read: not answered
    carry_to(code, "c1", F.absl(RES + 28))
    wait_idle(code, "toc1")
    code.move("w", F.imm(1), F.d(1))
    call(code, 0x0083)                                            # after it: track 1
    carry_to(code, "c2", F.absl(RES + 30))
    code.move("l", F.d(0), F.absl(RES + 32))
    code.move("w", F.imm(0x600D), F.absl(RES + 12))


def regs_main(code):
    """Each call with every condition code set beforehand and sentinels in D2-D7 / A2-A6; a snapshot after it (SR first)."""
    k = [0]

    def snap():
        base = SNAP + k[0] * 64
        code.w(0x40F9)                                            # MOVE.W SR,abs.L
        code.lw(base + 48)
        for i in range(2, 8):
            code.move("l", F.d(i), F.absl(base + 4 * (i - 2)))
        for i in range(2, 8):
            code.move("l", F.a(i), F.absl(base + 24 + 4 * (i - 2)))
        code.move("l", F.a(0), F.absl(base + 52))
        code.move("l", F.a(1), F.absl(base + 56))
        k[0] += 1

    def c(fn, setup=None):
        if setup:
            setup()
        code.move_sr(0x201F)
        call(code, fn)
        snap()

    def req(*longs):
        def f():
            for i, v in enumerate(longs):
                code.move("l", F.imm(v), F.absl(PARAM + 4 * i))
            code.lea(F.absl(PARAM), 0)
        return f

    wait_idle(code, "toc0")
    for i in range(2, 8):
        code.move("l", F.imm(0x11111111 * i), F.d(i))
    for i in range(2, 7):
        code.move("l", F.imm(0x0A0A0000 + i * 0x101), F.a(i))
    c(0x95, lambda: code.move("w", F.imm(5), F.d(1)))
    c(0x96, lambda: code.move("w", F.imm(0), F.d(1)))
    c(0x85, lambda: code.move("w", F.imm(0x200), F.d(1)))
    c(0x80)
    c(0x10, lambda: (code.move("w", F.imm(0x01FF), F.absl(PARAM)), code.lea(F.absl(PARAM), 0)))
    wait_idle(code, "toc1")
    c(0x83, lambda: code.move("w", F.imm(1), F.d(1)))
    c(0x81)
    c(0x18, req(20))
    wait_idle(code, "w18")
    c(0x20, req(16, 2))
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))
    code.label("st")
    code.move_sr(0x201F)
    call(code, 0x8A)
    code.bcc("cs", "st")
    snap()
    code.label("rd")
    call(code, 0x8B)
    code.bcc("cs", "rd")
    snap()
    c(0x8C, lambda: (code.lea(F.absl(BUF), 0), code.lea(F.absl(HDR), 1)))
    c(0x8C, lambda: (code.lea(F.absl(BUF + 0x4000), 0), code.lea(F.absl(HDR + 0x40), 1)))   # the same CDCREAD's transfer is over: carry
    c(0x8D)
    c(0x21, req(22, 22))
    wait_idle(code, "w21")
    c(0x17, req(24))
    wait_idle(code, "w17")
    c(0x08)
    wait_idle(code, "w08")
    c(0x09)
    wait_idle(code, "w09")
    c(0x89)
    c(0x87)
    c(0x89)
    c(0x02)
    wait_idle(code, "w02")
    assert k[0] == len(REGS_ORDER)
    code.move("w", F.imm(0x600D), F.absl(RES + 12))


def wram_main(code):
    code.move("b", F.imm(0x01), F.absl(GA_SUB + 0x03))           # the program starts in 1M (ADR 0370 section 1): back to 2M, main's
    wait_idle(code, "toc0")
    request(code, 0x0020, 16, 1)
    code.move("b", F.imm(3), F.absl(GA_SUB + 0x04))
    code.label("st")
    call(code, 0x008A)
    code.bcc("cs", "st")
    call(code, 0x008B)
    code.move("w", F.imm(0x7777), F.absl(GA_SUB + 0x24))         # COMSTAT2: the main CPU may hand over Word RAM now
    code.lea(F.absl(WRAM_DEST), 0)
    code.lea(F.absl(HDR), 1)
    call(code, 0x008C)
    code.bcc("cs", "fail")
    code.move("l", F.a(0), F.absl(RES))
    code.move("l", F.a(1), F.absl(RES + 4))
    call(code, 0x008D)
    ok_or_fail(code)


def wram_ip():
    m = F.Asm(F.ip_base())
    m.move_sr(0x2700)
    m.label("w7")
    m.immop("cmp", "w", 0x7777, F.absl(GA_MAIN + 0x24))
    m.bcc("ne", "w7")
    m.move("w", F.imm(0x3FFF), F.d(2))
    m.label("dl")                                                 # the sub reaches the Word RAM part of the copy first
    m.dbra(2, "dl")
    m.move("b", F.imm(0x02), F.absl(GA_MAIN + 0x03))              # DMNA: 2M Word RAM to the sub
    m.label("wait")
    m.immop("cmp", "w", 0x5A5A, F.absl(GA_MAIN + 0x22))
    m.bcc("ne", "wait")
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    return m.assemble()


NEST_SAVE = 0x008400


def nest_handler(code):
    """The guest's level-3 handler: nested _CDBIOS calls (D0-D1/A0-A1 saved around them), counted."""
    code.label("int3")
    for i, r in enumerate((F.d(0), F.d(1), F.a(0), F.a(1))):
        code.move("l", r, F.absl(NEST_SAVE + 4 * i))
    call(code, 0x0081)
    call(code, 0x008A)
    call(code, 0x0080)
    for i, r in enumerate((F.d(0), F.d(1), F.a(0), F.a(1))):
        code.move("l", F.absl(NEST_SAVE + 4 * i), r)
    code.quick("add", "w", 1, F.absl(COUNT3))
    code.rte()


def bcd_time(lba):
    """BCD mm:ss:ff:00 of `lba` (+150 frames), the MSCPLAYT / MSCSEEKT table format."""
    msf = lba + 150
    return (F.bcd(msf // 4500) << 24) | (F.bcd((msf // 75) % 60) << 16) | (F.bcd(msf % 75) << 8)


def request_word(code, fn, value):
    code.move("w", F.imm(value), F.absl(PARAM))
    code.lea(F.absl(PARAM), 0)
    call(code, fn)


def wait_cdstat(code, tag, offset, value, size="b"):
    """CDBSTAT until the _CDSTAT field at `offset` equals `value` (bounded: about 3 x 65536 polls, then `fail`)."""
    code.move("w", F.imm(3), F.d(4))
    code.label(tag + "_o")
    code.move("w", F.imm(0xFFFF), F.d(3))
    code.label(tag + "_i")
    call(code, 0x0081)
    code.immop("cmp", size, value, F.absl(CDSTAT + offset))
    code.bcc("eq", tag + "_ok")
    code.dbra(3, tag + "_i")
    code.dbra(4, tag + "_o")
    code.bra("fail")
    code.label(tag + "_ok")


def snapshot(code, at):
    """CDBSTAT, then the 32-byte _CDSTAT table to RES + at."""
    call(code, 0x0081)
    for i in range(0, 32, 4):
        code.move("l", F.absl(CDSTAT + i), F.absl(RES + at + i))


def cdda_once_main(code):
    wait_idle(code, "toc0")
    for k, track in enumerate((2, 3)):
        code.move("w", F.imm(track), F.d(1))
        call(code, 0x0083)                                        # CDBTOCREAD
        code.move("l", F.d(0), F.absl(RES + 0x10 + 8 * k))
        code.move("b", F.d(1), F.absl(RES + 0x14 + 8 * k))
    request_word(code, 0x0012, 2)                                 # MSCPLAY1 {2}
    wait_idle(code, "w1")
    wait_cdstat(code, "song2", 7, 2)                              # playing song 2
    snapshot(code, 0x20)
    wait_cdstat(code, "end2", 0, 0x05)                            # paused at the end of track 2
    snapshot(code, 0x40)
    request(code, 0x0004)                                         # MSCPAUSEOFF after the end: pauses again
    wait_idle(code, "w2")
    stall(code, "s1", outer=8)
    request(code, 0x0002)                                         # MSCSTOP
    wait_idle(code, "w3")
    request_word(code, 0x0019, 3)                                 # MSCSEEK1 {3}
    wait_idle(code, "w4")
    wait_cdstat(code, "seek3", 0, 0x05)
    wait_cdstat(code, "song3", 10, F.bcd((AUDIO3 + 150) % 75))   # the drive process has read the seek target (frame digits; was 00:03:2x)
    wait_cdstat(code, "track3", 7, 3)
    snapshot(code, 0x60)
    request(code, 0x0004)                                         # MSCPAUSEOFF: track 3 once
    wait_idle(code, "w5")
    wait_cdstat(code, "play3", 0, 0x01)
    wait_cdstat(code, "end3", 0, 0x05)
    snapshot(code, 0x80)
    request(code, 0x0002)                                         # MSCSTOP ends the music position ...
    wait_idle(code, "w6")
    wait_cdstat(code, "stop", 0, 0x00)
    request(code, 0x0004)                                         # ... and MSCPAUSEOFF is still the drive's resume (games issue it with nothing paused)
    wait_idle(code, "w7")
    wait_cdstat(code, "resume", 0, 0x01)
    snapshot(code, 0xA0)
    ok_or_fail(code)
    request_word(code, 0x0015, 100)                               # MSCSEEK {100}: no track number (typed invalid request)


def cdda_repeat_main(code):
    wait_idle(code, "toc0")
    request_word(code, 0x0013, 3)                                 # MSCPLAYR {3}
    wait_idle(code, "w1")
    stall(code, "s1", outer=30)                                   # many drive ticks: several passes of track 3
    request(code, 0x0003)                                         # MSCPAUSEON
    wait_idle(code, "w2")
    wait_cdstat(code, "pause", 0, 0x05)
    snapshot(code, 0x20)
    request(code, 0x0002)                                         # MSCSTOP
    wait_idle(code, "w3")
    request(code, 0x0014, bcd_time(AUDIO2 + 10))                  # MSCPLAYT {00:02:58}
    wait_idle(code, "w4")
    wait_cdstat(code, "play", 0, 0x01)
    wait_cdstat(code, "end", 0, 0x05)                             # on through track 3 to the disc's end
    snapshot(code, 0x40)
    ok_or_fail(code)
    request_word(code, 0x0012, 100)                               # MSCPLAY1 {100}: no track number (typed invalid request)


def cdda_seek_fader_main(code):
    wait_idle(code, "toc0")
    request_word(code, 0x0015, 2)                                 # MSCSEEK {2}
    wait_idle(code, "w1")
    wait_cdstat(code, "seek2", 0, 0x05)
    wait_cdstat(code, "song2", 7, 2)                              # the drive process has read the paused position
    wait_cdstat(code, "at2", 10, F.bcd((AUDIO2 + 150) % 75))
    snapshot(code, 0x20)
    request(code, 0x0016, bcd_time(80))                           # MSCSEEKT {00:03:05}
    wait_idle(code, "w2")
    wait_cdstat(code, "seekt", 10, F.bcd((80 + 150) % 75))        # the absolute time's frame digit pair
    wait_cdstat(code, "songt", 7, 3)
    snapshot(code, 0x40)
    request(code, 0x0004)                                         # MSCPAUSEOFF
    wait_idle(code, "w3")
    wait_cdstat(code, "play", 0, 0x01)
    code.move("l", F.imm(0x01000040), F.d(1))
    call(code, 0x0086)                                            # FDRCHG {$0100, $0040}
    wait_cdstat(code, "fade", 26, 0x1000, "w")                    # volume.w (vvvf) reaches $100
    snapshot(code, 0x60)
    code.move("l", F.imm(0x03000400), F.d(1))
    call(code, 0x0086)                                            # FDRCHG {$0300, $0400}: the whole way with the next drive tick
    wait_cdstat(code, "jump", 26, 0x3000, "w")
    snapshot(code, 0x80)
    code.move("w", F.imm(0x8200), F.d(1))
    call(code, 0x0085)                                            # FDRSET master $0200
    snapshot(code, 0xA0)
    request(code, 0x0002)                                         # MSCSTOP
    wait_idle(code, "w4")
    ok_or_fail(code)
    request(code, 0x0014, 0x00FF0000)                             # MSCPLAYT with a second that is none: the typed invalid request
BURAM = 0x5F16
BRAM_RES, BRAM_REC = 0x00B000, 32          # one record per _BURAM call: SR.w, pad.w, D0.l, D1.l, A0.l, A1.l
BRAM_SENTINELS = 0x00B800                  # D2-D7, A2-A6 after the last call
BRAM_SCRATCH, BRAM_STR = 0x00C000, 0x00C800
BRAM_RBUF = (0x00D000, 0x00D400, 0x00D800)
BRAM_DIRBUF = (0x00E000, 0x00E400)
BRAM_DATA = {"A": bytes(((i * 3 + 1) & 0xFF) for i in range(128)), "B": bytes((0xA0 ^ (i * 5)) & 0xFF for i in range(96)),
             "C": bytes(((0x40 + i * 7) & 0xFF) for i in range(64))}
BRAM_IMPORT = [("PYFILE_PLN_", 0x00, bytes(((i * 11 + 5) & 0xFF) for i in range(128))), ("PYFILE_PRT_", 0xFF, bytes(((0x33 + i * 13) & 0xFF) for i in range(64)))]


def bram_call(code, k, fn, a0=None, a1=None, d1=None):
    """One _BURAM call with every condition code set beforehand; then its record (SR first: the stores do not change memory's copy)."""
    if a0 is not None:
        code.lea(F.absl(a0), 0)
    if a1 is not None:
        code.lea(F.absl(a1), 1)
    if d1 is not None:
        code.move("l", F.imm(d1), F.d(1))
    code.move("w", F.imm(fn), F.d(0))
    code.move_sr(0x201F)
    code.jsr(F.absl(BURAM))
    base = BRAM_RES + BRAM_REC * k
    code.w(0x40F9)                                                # MOVE.W SR,abs.L
    code.lw(base)
    code.move("l", F.d(0), F.absl(base + 4))
    code.move("l", F.d(1), F.absl(base + 8))
    code.move("l", F.a(0), F.absl(base + 12))
    code.move("l", F.a(1), F.absl(base + 16))


def bram_sentinels(code, store):
    for i in range(2, 8):
        if store:
            code.move("l", F.d(i), F.absl(BRAM_SENTINELS + 4 * (i - 2)))
        else:
            code.move("l", F.imm(0x11111111 * i), F.d(i))
    for i in range(2, 7):
        if store:
            code.move("l", F.a(i), F.absl(BRAM_SENTINELS + 24 + 4 * (i - 2)))
        else:
            code.move("l", F.imm(0x0A0A0000 + i * 0x101), F.a(i))


def bram_table(name, flag, blocks):
    return name.encode("ascii") + bytes([flag]) + struct.pack(">H", blocks)


BRAM_SEQUENCE = [  # (selector, a0 label/address, a1, d1) - the bram case, in order
    (0, None, None, None), (6, None, None, None), (0, None, None, None), (1, None, None, None),
    (4, "t_plain", "d_A", 0), (4, "t_prot", "d_B", 0), (4, "t_third", "d_C", 0), (1, None, None, None),
    (2, "n_prot", None, None), (2, "n_missing", None, None), (3, "n_prot", BRAM_RBUF[0], None), (3, "n_plain", BRAM_RBUF[1], None),
    (7, "n_pattern", BRAM_DIRBUF[0], 8), (7, "n_pattern", BRAM_DIRBUF[1], (1 << 16) | 1),
    (8, "t_prot", "d_B", None), (8, "t_prot", "d_C", None), (8, "t_missing", "d_A", None),
    (5, "n_plain", None, None), (5, "n_missing", None, None), (1, None, None, None), (3, "n_third", BRAM_RBUF[2], None), (2, "n_prot", None, None),
    (4, "t_third2", "d_A", 0), (1, None, None, None), (8, "t_third2", "d_A", None),
]
BRAM_IMPORT_SEQUENCE = [(0, None, None, None), (1, None, None, None), (7, "n_all", BRAM_DIRBUF[0], 8), (3, "n_ipln", BRAM_RBUF[0], None),
                        (3, "n_iprt", BRAM_RBUF[1], None), (2, "n_iprt", None, None)]
# bram_mutate, on a medium the test supplies: search, read and verify a file, then a new write, an overwrite and a delete
BRAM_MUTATE_SEQUENCE = [(0, None, None, None), (1, None, None, None), (2, "n_ipln", None, None), (3, "n_ipln", BRAM_RBUF[0], None),
                        (4, "t_third", "d_C", 0), (4, "t_ipln", "d_A", 0), (5, "n_ipln", None, None), (3, "n_ipln", BRAM_RBUF[1], None)]
BRAM_STRINGS = {"t_ipln": bram_table(BRAM_IMPORT[0][0], 0x00, 2), "t_plain": bram_table("SAVE_PLAIN_", 0x00, 2), "t_prot": bram_table("SAVE_PROT__", 0xFF, 3), "t_third": bram_table("SAVE_THIRD_", 0x00, 1),
                "t_third2": bram_table("SAVE_THIRD_", 0x00, 2), "t_missing": bram_table("MISSING____", 0x00, 1),
                "n_plain": b"SAVE_PLAIN_\0", "n_prot": b"SAVE_PROT__\0", "n_third": b"SAVE_THIRD_\0", "n_missing": b"MISSING____\0",
                "n_pattern": b"SAVE_*\0\0\0\0\0\0", "n_all": b"*\0\0\0\0\0\0\0\0\0\0\0",
                "n_ipln": BRAM_IMPORT[0][0].encode() + b"\0", "n_iprt": BRAM_IMPORT[1][0].encode() + b"\0",
                "d_A": BRAM_DATA["A"], "d_B": BRAM_DATA["B"], "d_C": BRAM_DATA["C"]}


def bram_main(code, sequence):
    bram_sentinels(code, False)
    for k, (fn, a0, a1, d1) in enumerate(sequence):
        if fn == 0:
            a0, a1 = BRAM_SCRATCH, BRAM_STR
        if fn == 1:
            a1 = BRAM_STR
        bram_call(code, k, fn, a0, a1, d1)
    bram_sentinels(code, True)
    code.move("w", F.imm(0x600D), F.absl(RES + 12))


def bram_data(code):
    for label, data in BRAM_STRINGS.items():
        code.label(label)
        data = data + (b"\0" if len(data) & 1 else b"")
        for i in range(0, len(data), 2):
            code.w((data[i] << 8) | data[i + 1])


def sp_program(bad_table=False, case="boot", wrap=False):
    table_offset = 0x20
    code = F.Asm(0x6000 + table_offset + 8)
    code.label("init")
    code.move("w", F.imm(0x3333), F.absl(SUB_MARK))
    if case == "handoff":
        code.lea(F.absl(SUB_MARK + 4), 0)                        # the first start's record; a restarted program's lies $20 further on
        code.immop("cmp", "w", 0xC0DE, F.absl(SUB_MARK + 0x44))
        code.bcc("ne", "first")
        code.lea(F.absl(SUB_MARK + 0x24), 0)
        code.label("first")
        code.move("w", F.imm(0xC0DE), F.absl(SUB_MARK + 0x44))
        code.move("w", F.absl(GA_SUB + 2), ("inc", 0))             # +0: write protection and memory mode as the SP's init finds them
        code.move("w", F.absl(GA_SUB + 0x0E), ("inc", 0))          # +2: the two communication flag bytes
        for i in range(8):
            code.move("w", F.absl(GA_SUB + 0x20 + 2 * i), ("inc", 0))  # +4: what the firmware left in the status words
    if case in ("kernel", "nest"):
        code.clr("w", F.absl(COUNT3))
        code.clr("w", F.absl(COUNT2))
        code.move("w", F.imm(0x4EF9), F.absl(0x5F82))               # _LEVEL3 slot: JMP int3 (the documented way to own a level)
        code.move("l", F.imm("int3"), F.absl(0x5F84))
    code.rts()
    code.label("main")
    if case == "kernel":
        code.move("b", F.imm(9), F.absl(GA_SUB + 0x31))             # timer: every 10 x 384 sub cycles
        code.immop("or", "b", 0x08, F.absl(GA_SUB + 0x33))          # IEN3, keeping the kernel's IEN2/IEN4
    if case in ("marker", "protected"):
        code.label("order")
        code.immop("cmp", "w", 1, F.absl(GA_SUB + 0x10))
        code.bcc("ne", "order")
        code.move("l", F.absl(WAITVSYNC + 2), F.a(0))               # the entry the _WAITVSYNC slot names ...
        code.move("w", F.imm(0x4E71), ("ind", 0))                   # ... gets a guest word over its first word
        code.jsr(F.absl(WAITVSYNC))
    if case in ("cdbios", "kernel", "mod_game"):
        cdbios_main(code)
    if case == "mod_game":
        code.move("w", F.absl(BUF), F.absl(GA_SUB + 0x24))          # COMSTAT2: the step word of the disc's data block
    if case == "kernel":
        code.label("w3")
        code.immop("cmp", "w", 5, F.absl(COUNT3))
        code.bcc("cs", "w3")
        code.label("w2")
        code.immop("cmp", "w", 3, F.absl(COUNT2))
        code.bcc("cs", "w2")
    if case == "nest":
        code.move("b", F.imm(1), F.absl(GA_SUB + 0x31))             # timer: every 2 x 384 sub cycles
        code.immop("or", "b", 0x08, F.absl(GA_SUB + 0x33))
        cdbios_main(code)
        code.move("b", F.imm(0), F.absl(GA_SUB + 0x31))
        code.immop("and", "b", 0xF7, F.absl(GA_SUB + 0x33))
    mains = {"hold_pause": hold_pause_main, "hold_cdcstart": hold_cdcstart_main, "hdr_race": hdr_race_main, "toc": toc_main, "regs": regs_main,
             "wram": wram_main, "skip": skip_main, "cdda_once": cdda_once_main, "cdda_repeat": cdda_repeat_main, "cdda_seek_fader": cdda_seek_fader_main}
    if case in mains:
        mains[case](code)
    if case == "replace":
        wait_idle(code, "toc0")
        for k in range(5):
            request(code, 0x0018, 20 + k)
        wait_idle(code, "taken")
        wait_cdstat(code, "there", 1, 0x05)
        wait_cdstat(code, "where", 10, F.bcd((24 + 150) % 75))
        snapshot(code, 0x20)
        ok_or_fail(code)
    if case == "bad_open":
        wait_idle(code, "toc0")
        request(code, 0x0020, READ_FIRST, 0xFFFFFFFF - READ_FIRST)
    if case == "leds":
        wait_idle(code, "toc0")
        wait_cdstat(code, "still", 0, 0x05)
        snapshot(code, 0x20)                                      # the drive state's LEDs
        code.move("w", F.imm(5), F.d(1))
        call(code, 0x0095)
        snapshot(code, 0x40)
        ok_or_fail(code)
    if case == "cdrom":
        cdrom_main(code)
    if case == "ring":
        ring_main(code)
    if case == "bad_selector":
        call(code, 0x0001)
    if case == "bad_request":
        request(code, 0x0020, 0x00FFFFFF, 1)                      # ROMREADN from a sector no MSF time names
    if case == "bram":
        bram_main(code, BRAM_SEQUENCE)
    if case == "bram_import":
        bram_main(code, BRAM_IMPORT_SEQUENCE)
    if case == "bram_mutate":
        bram_main(code, BRAM_MUTATE_SEQUENCE)
    if case == "bram_selector":
        code.move("w", F.imm(9), F.d(0))
        code.jsr(F.absl(BURAM))
    if case == "bram_noinit":
        code.lea(F.absl(BRAM_STR), 1)
        code.move("w", F.imm(1), F.d(0))
        code.jsr(F.absl(BURAM))
    if case == "cdda_selector":
        wait_idle(code, "toc0")
        call(code, 0x001E)                                        # TESTENTRY (named in the sources, no contract: not implemented)
    if case in ("cdda_bad_track", "cdda_bad_time", "cdda_data_time"):
        wait_idle(code, "toc0")
        if case == "cdda_bad_track":
            request(code, 0x0003)                                 # MSCPAUSEON with nothing playing: the drive's pause, never a fault
            wait_idle(code, "pz")
            request_word(code, 0x0011, 4)                         # MSCPLAY {4}: the disc has 3 tracks
        elif case == "cdda_data_time":
            request(code, 0x0014, bcd_time(10))                   # MSCPLAYT at LBA 10: inside the data track
        else:
            request(code, 0x0014, 0x00100000)                     # MSCPLAYT {00:10:00}: beyond the disc
        wait_idle(code, "taken")
        if case != "cdda_bad_time":
            wait_cdstat(code, "song2", 7, 2)
        wait_cdstat(code, "end", 0, 0x05)
        ok_or_fail(code)
    code.move("w", F.imm(0x4444), F.absl(SUB_MARK + 2))
    if SUB_HOOK is not None:
        SUB_HOOK(code)
    if case == "mainlib_more":                                   # flags $43 for ever: an exchange is always wanted, in phase 1
        code.move("w", F.imm(0x4444), F.absl(GA_SUB + 0x22))
        code.move("b", F.imm(0x43), F.absl(GA_SUB + 0x0F))
        code.label("stay")
        code.bra("stay")
    if case == "mainlib":                                        # stay alive with level 2 enabled: usercall2 counts the IP's IFL2s
        code.move("w", F.imm(0x4444), F.absl(GA_SUB + 0x22))
        code.label("alive")                                      # (forever: a V-INT IFL2 latched before the IP masked V-INT counts too)
        code.stop(0x2000)
        code.bra("alive")
    code.move("w", F.imm(0x5A5A), F.absl(GA_SUB + 0x22))     # COMSTAT1
    code.stop(0x2700)
    code.label("int2")
    if case == "mainlib":
        code.quick("add", "w", 1, F.absl(GA_SUB + 0x24))            # COMSTAT2: usercall2 count
    if case == "kernel":
        code.quick("add", "w", 1, F.absl(COUNT2))
    code.rts()
    if case == "nest":
        nest_handler(code)
    if case == "kernel":
        code.label("int3")
        code.quick("add", "w", 1, F.absl(COUNT3))
        code.immop("cmp", "w", 5, F.absl(COUNT3))
        code.bcc("ne", "int3_done")
        code.move("b", F.imm(0), F.absl(GA_SUB + 0x31))
        code.immop("and", "b", 0xF7, F.absl(GA_SUB + 0x33))
        code.label("int3_done")
        code.rte()
    if case.startswith("bram"):
        bram_data(code)
    body = code.assemble()
    base = 0x6000 + table_offset
    offsets = [code.labels[k] - base for k in ("init", "main", "int2")] + [0]
    table = b"".join(struct.pack(">H", o) for o in offsets)
    size = table_offset + len(table) + len(body)
    header = b"MAIN-SUBCPU" + b"\x00" + struct.pack(">HHIII I", 0x0100, 0, 0, size, (0xFFFFFFFE if wrap else 0x7FF0) if bad_table else table_offset, 0)
    assert len(header) == table_offset
    return header + table + body


def user_data(lba):
    return bytes(((i * 7 + lba) & 0xFF) for i in range(2048))


def header(lba):
    msf = lba + 150
    return bytes([F.bcd(msf // 4500), F.bcd((msf // 75) % 60), F.bcd(msf % 75), 1])


def audio_sector(lba):
    """A closed-form, non-silent 2352-byte CD-DA sector."""
    return bytes(((i * 13 + lba * 7 + 1) & 0xFF) for i in range(2352))


def build(case, out, variant="cooked"):
    if case not in CASES:
        raise SystemExit(f"unknown case {case}")
    lib = ML.pads_ip() if case == "pads" else ML.mainlib_more_ip() if case == "mainlib_more" else ML.mainlib_ip(case) if case in ("mainlib", "mainlib_invalid", "mainlib_endless") else None
    ip = lib["image"] if lib else boot_copy_ip() if case == "boot_copy" else mod_game_ip() if case == "mod_game" else handoff_ip() if case == "handoff" else add_time_ip() if case == "add_time" else wram_ip() if case == "wram" else ip_program(0x700 if case == "large_ip" else 0, ifl2=3 if case == "kernel" else 0, order={"marker": True, "protected": False}.get(case))
    sp = sp_program(bad_table=(case in ("bad_sp_table", "bad_sp_wrap")), case=case, wrap=(case == "bad_sp_wrap"))
    area, extents = F.system_area(ip, sp, case.upper()[:11])
    area = bytearray(area)
    if case == "not_bootable":
        area[0:16] = b"NOT A BOOT DISC "
    if case == "bad_sp":
        struct.pack_into(">I", area, 0x44, 0x00100000)
    users = [bytes(area[i * 2048:(i + 1) * 2048]) for i in range(16)] + [user_data(lba) for lba in range(16, SECTORS)]
    if case == "mod_game":
        users[READ_FIRST] = struct.pack(">H", LF.GAME_STEP_VALUE) + users[READ_FIRST][2:]
    if case == "boot_copy":
        for lba, sector in LF.iso_sectors({"DATA.BIN;1": (BOOT_COPY_FILE, 2048)}, SECTORS).items():
            users[lba] = sector
    out.mkdir(parents=True, exist_ok=True)
    track = b"".join(F.raw_sector(lba, u) if variant == "raw" else u for lba, u in enumerate(users))
    (out / "track01.bin").write_bytes(track)
    mode = "MODE1/2352" if variant == "raw" else "MODE1/2048"
    cue = 'FILE "track01.bin" BINARY\n  TRACK 01 %s\n    INDEX 01 00:00:00\n' % mode
    if case in AUDIO_CASES:
        (out / "track02.bin").write_bytes(b"".join(audio_sector(AUDIO2 + i) for i in range(AUDIO2_N)))
        (out / "track03.bin").write_bytes(b"\x55" * 2352 * AUDIO3_PRE + b"".join(audio_sector(AUDIO3 + i) for i in range(AUDIO3_N)))
        cue += 'FILE "track02.bin" BINARY\n  TRACK 02 AUDIO\n    INDEX 01 00:00:00\n'
        cue += 'FILE "track03.bin" BINARY\n  TRACK 03 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:00:%02d\n' % AUDIO3_PRE
    (out / "disc.cue").write_text(cue, newline="\n")
    expect = {"case": case, "extents": extents, "ip": ip.hex(), "sp": sp.hex(), "result": RESULT, "done": DONE, "sub_mark": SUB_MARK,
              "boot_result": {"not_bootable": 0x8003, "bad_sp": 0x8004, "bad_sp_table": 0x8005, "bad_sp_wrap": 0x8005}.get(case, 1),
              "slots": {"setjmptbl": 0x5F0A, "cdbios": 0x5F22, "usercall0": 0x5F28, "level2": 0x5F7C, "level3": 0x5F82}}
    if case in ("marker", "protected"):
        expect["marker"] = {"slot": WAITVSYNC}
    if case in ("cdbios", "kernel", "nest"):
        lead = SECTORS + 150
        expect["cdbios"] = {"leadout": [F.bcd(lead // 4500), F.bcd((lead // 75) % 60), F.bcd(lead % 75)], "stride": STRIDE, "buf": BUF, "hdr": HDR, "res": RES, "data": b"".join(user_data(l) for l in range(READ_FIRST, READ_FIRST + READ_COUNT)).hex(),
                            "headers": b"".join(header(l) for l in range(READ_FIRST, READ_FIRST + READ_COUNT)).hex(),
                            "toc_track1": (F.bcd(0) << 24) | (F.bcd(2) << 16) | (F.bcd(0) << 8) | F.bcd(1), "track1_data": 0xFF,
                            "cdstat": 0x5E80, "ok": 0x600D}
    if lib:
        expect["mainlib"] = {k: v for k, v in lib.items() if k != "image"}
        expect["mainlib"]["script"] = "segarecomp-input-script 1\n1 1 press A\n" if case != "pads" else "segarecomp-input-script 1\npads 6 3\n1 1 press RIGHT,A,X,MODE\n"
    if case in ("mainlib", "mainlib_more"):   # after DONE: a documented entry without a usable contract
        expect["fault"] = {"cpu": "main", "class": 1, "entry": ML.LIB["init"], "selector": 0, "detail": 0}
    if case == "mainlib_endless":
        expect["fault"] = {"cpu": "main", "class": 3, "entry": ML.LIB["gfx_decomp"], "selector": 0, "detail": 0x401}
    if case == "mainlib_invalid":
        expect["fault"] = {"cpu": "main", "class": 3, "entry": ML.LIB["map_decomp"], "selector": 0, "detail": 0}
    if case == "ring":
        expect["ring"] = {"buf": BUF, "hdr": HDR, "res": RES, "ok": 0x600D, "first": RING_FIRST, "count": RING_COUNT, "stride": STRIDE,
                          "data": {str(l): users[l][:2048].hex() for l in range(SECTORS)}, "playing": 0x01}
    if case == "kernel":
        expect["kernel"] = {"count3": COUNT3, "count2": COUNT2, "timer": 5, "int2": 3, "int2flag": 0x5EA4, "level2_vector": 0x5F7C}
    if case == "cdrom":
        expect["cdrom"] = {"stride": STRIDE, "paused": 0x05, "buf": BUF, "hdr": HDR, "res": RES, "blocks": [20, 21, 22, 23], "cdstat": 0x5E80, "ok": 0x600D, "led": 5,
                           "data": {str(l): users[l].hex() for l in range(SECTORS)}, "headers": {header(l).hex(): l for l in range(SECTORS)}}
    if case in ("hold_pause", "hold_cdcstart", "hdr_race", "toc", "regs", "wram", "nest", "skip", "replace", "leds"):
        expect["cd"] = {"buf": BUF, "hdr": HDR, "res": RES, "ok": 0x600D, "stride": STRIDE, "first": RING_FIRST, "blocks": 10,
                        "data": {str(l): users[l][:2048].hex() for l in range(SECTORS)}, "header16": header(16).hex(), "header17": header(17).hex(), "trials": HDR_TRIALS + 1,
                        "toc_track1": (F.bcd(0) << 24) | (F.bcd(2) << 16) | (F.bcd(0) << 8) | F.bcd(1), "snap": SNAP, "order": list(REGS_ORDER),
                        "wram_dest": WRAM_DEST, "count3": COUNT3, "cdstat": 0x5E80}
    faults = {"bad_open": (0x0020, 0xFFFFFFFF - READ_FIRST)}
    if case in faults:
        expect["fault"] = {"cpu": "sub", "class": 3, "entry": CDBIOS, "selector": faults[case][0], "detail": faults[case][1]}
    if case == "bad_selector":
        expect["fault"] = {"cpu": "sub", "class": 2, "entry": CDBIOS, "selector": 1}
    if case == "bad_request":
        expect["fault"] = {"cpu": "sub", "class": 3, "entry": CDBIOS, "selector": 0x0020, "detail": 0x00FFFFFF}
    if case == "cdda_selector":
        expect["fault"] = {"cpu": "sub", "class": 1, "entry": CDBIOS, "selector": 0x001E, "detail": 0}
    cdda_faults = {"cdda_once": (0x0015, 100), "cdda_repeat": (0x0012, 100),
                   "cdda_seek_fader": (0x0014, 0x00FF0000)}   # the three sequences end with one invalid request each, after their results
    if case in cdda_faults:
        expect["fault"] = {"cpu": "sub", "class": 3, "entry": CDBIOS, "selector": cdda_faults[case][0], "detail": cdda_faults[case][1]}
    if case in ("cdda_once", "cdda_repeat", "cdda_seek_fader"):
        expect["cdda"] = {"res": RES, "ok": 0x600D, "track2": AUDIO2, "track2_end": AUDIO2 + AUDIO2_N, "track3": AUDIO3, "leadout": LEADOUT,
                          "toc2": bcd_time(AUDIO2) | 2, "toc3": bcd_time(AUDIO3) | 3, "playt": AUDIO2 + 10, "seekt": 80,
                          "abs_track2": bcd_time(AUDIO2) >> 8, "abs_seekt": bcd_time(80) >> 8, "abs_track3": bcd_time(AUDIO3) >> 8, "abs_leadout": bcd_time(LEADOUT) >> 8,
                          "fader": [0x400 - 0x40 * k for k in range(1, 13)] + [0x300, 0x180]}
    if case == "bram_selector":
        expect["fault"] = {"cpu": "sub", "class": 2, "entry": BURAM, "selector": 9, "detail": 0}
    if case == "bram_noinit":
        expect["fault"] = {"cpu": "sub", "class": 3, "entry": BURAM, "selector": 1, "detail": 0x0200}
    if case in ("bram", "bram_import", "bram_mutate"):
        expect["bram"] = {"res": BRAM_RES, "rec": BRAM_REC, "sentinels": BRAM_SENTINELS, "str": BRAM_STR, "rbuf": list(BRAM_RBUF), "dirbuf": list(BRAM_DIRBUF),
                          "data": {k: v.hex() for k, v in BRAM_DATA.items()}, "import": [[n, m, d.hex()] for n, m, d in BRAM_IMPORT],
                          "sequence": [fn for fn, *_ in {"bram": BRAM_SEQUENCE, "bram_import": BRAM_IMPORT_SEQUENCE, "bram_mutate": BRAM_MUTATE_SEQUENCE}[case]], "ok": 0x600D, "flag_res": RES + 12}
    return expect


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("build",))
    ap.add_argument("--case", required=True, choices=CASES)
    ap.add_argument("--out", required=True, type=pathlib.Path)
    ap.add_argument("--variant", choices=("cooked", "raw"), default="cooked")
    ap.add_argument("--security", type=pathlib.Path, help="local reference runs only (SEG-154-T008): a file an original BIOS wants in front of the program; never commit the disc")
    args = ap.parse_args(argv)
    if args.security:
        F.IP_PREFIX = args.security.read_bytes()
    print(json.dumps(build(args.case, args.out, args.variant), sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
