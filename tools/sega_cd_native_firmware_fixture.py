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
  marker      the SP's init overwrites the first word of the native entry its _WAITVSYNC slot names (a guest write to firmware memory) and calls
              _WAITVSYNC: the entry is no longer the firmware's, so it must reach the generated dispatch and stop typed (entry_not_compiled).
  bad_selector  the SP's main routine calls _CDBIOS with an undocumented selector ($0001): the typed firmware fault (unknown selector).
  bad_request   the SP calls ROMREADN with a count of 0: the typed firmware fault (invalid request, detail = the count).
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
  queue_overflow  five ROMSEEK requests back to back: the fifth overflows the 4-entry request queue - the typed invalid request.
  wram        CDCTRN whose destination crosses from PRG RAM into 2M Word RAM the main CPU has not yet given to the sub: the copy waits and
              completes intact (A0 advanced by $800).
  nest        the cdbios sequence while a guest level-3 timer handler calls _CDBIOS (CDBSTAT, CDCSTAT, CDBCHK) at a high rate.
  bad_range   ROMREAD {1000} on a 48-sector disc (after the TOC read): the typed invalid request (detail 1000), never a silent forever-wait.
  bad_open    ROMREADN {16, $FFFFFFEF} (sector + count = $FFFFFFFF): the typed invalid request (detail = the count), never an open-ended read.
  bad_led     LEDSET mode 8 (modes are 0-7): the typed invalid request (detail 8).
  CD-DA cases (disc: data track 1 of 48 sectors, audio track 2 = LBA 48-67, audio track 3 = an in-file INDEX 00 pregap at 68-77 then
  INDEX 01 at LBA 78-97, lead-out 98; _CDSTAT snapshots of 32 bytes at RES+$20, +$40, +$60, +$80, +$A0):
  cdda_once   CDBTOCREAD 2 and 3 (D0.L / D1.B at RES+$10 / +$14 and +$18 / +$1C); MSCPLAY1 {2}: playing with song 2 in _CDSTAT (+$20),
              then paused at its end (+$40); MSCPAUSEOFF continues (through track 3's silent pregap into track 3), MSCSTOP; MSCSEEK1 {3}:
              paused at track 3 (+$60); MSCPAUSEOFF plays it once and pauses at the disc's end (+$80).
  cdda_repeat MSCPLAYR {3} for many drive ticks, MSCPAUSEON (+$20), MSCSTOP; MSCPLAYT {00:02:58} (LBA 58) on to the disc's end (+$40).
  cdda_seek_fader  MSCSEEK {2} (+$20: paused at 00:02:48), MSCSEEKT {00:03:05} (+$40: paused at LBA 80, song 3), MSCPAUSEOFF; FDRCHG
              {$0100, $0040} until the volume reaches $100 (+$60), FDRCHG {$0300, $0400} (at once, +$80), FDRSET master $0200 (+$A0), MSCSTOP.
  Each of the three ends, after its results, with one invalid request (the typed class-3 fault): cdda_once MSCSTOP then MSCPAUSEOFF (no
  music position: refused when the drive process starts it, detail 0), cdda_repeat MSCPLAY1 {1} (the data track is not a song, detail 1),
  cdda_seek_fader FDRCHG with rate 0 (detail = D1).
  cdda_bad_track  MSCPAUSEON with nothing playing (accepted: the fault is MSCPLAY's), then MSCPLAY {4} on a 3-track disc: class 3 (detail 4).    cdda_bad_time   MSCPLAYT {00:10:00} beyond the disc: class 3.
  cdda_data_time  MSCPLAYT {00:02:10} (LBA 10, inside the data track): class 3.
  bram        (_BURAM, slice 4) run with --backup-ram <all-zero 8 KiB image> --backup-ram-out <file>: BRMINIT reports the medium unformatted,
              BRMFORMAT, BRMINIT, BRMSTAT (125 free), BRMWRITE of a plain, a protected and a second plain file, BRMSTAT, BRMSERCH (found and
              missing), BRMREAD of the protected and a plain file, BRMDIR (all, and skip 1 / capacity 1: carry set), BRMVERIFY (match, data
              mismatch, missing), BRMDEL (compaction; missing), BRMSTAT, BRMREAD of the moved file, BRMSERCH of the moved file, BRMWRITE over
              an existing name, BRMSTAT, BRMVERIFY. One 32-byte record per call (SR, D0, D1, A0, A1); D2-D7 / A2-A6 sentinels at the end. The
              test compares the final image with an independent Python implementation of the public format. Without --backup-ram the first
              call is the typed stop backup_ram_unsupported.
  bram_import the medium is written by the test's Python format model (a plain and a protected file): BRMINIT, BRMSTAT, BRMDIR, BRMREAD of
              both, BRMSERCH - the native firmware reads an image it did not write.
  bram_selector _BURAM selector 9 (no public contract): the typed fault class 2.
  bram_noinit BRMSTAT before BRMINIT: the typed invalid request (class 3, detail $0200).
  mainlib     (boot-ROM library) the IP exercises the main boot-ROM library; until it exists (slice 3) the first call is the typed fault in `first_stop`.

usage: sega_cd_native_firmware_fixture.py build --case CASE --out DIR [--variant cooked|raw]   -> DIR/disc.cue, DIR/track01.bin; prints expected JSON
"""
import argparse
import json
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_fixture_disc as F  # noqa: E402

RESULT = 0xFFC000          # main work RAM result block (IP)
DONE = RESULT + 0xFE
SUB_MARK = 0x008000        # PRG RAM marker (SP)
GA_MAIN, GA_SUB = 0xA12000, 0xFF8000
SECTORS = 48
STRIDE = 2048             # CDCTRN advances A0 by a Mode 1 block's $800 user bytes: consecutive blocks load contiguously
CASES = ("boot", "large_ip", "not_bootable", "bad_sp", "bad_sp_table", "bad_sp_wrap", "cdbios", "cdrom", "kernel", "marker", "ring", "mainlib", "bad_selector",
         "bad_request", "cdda_selector", "hold_pause", "hold_cdcstart", "hdr_race", "toc", "regs", "queue_overflow", "wram", "nest", "bad_range",
         "bad_open", "bad_led", "skip", "cdda_once", "cdda_repeat", "cdda_seek_fader", "cdda_bad_track", "cdda_bad_time", "cdda_data_time", "bram", "bram_import", "bram_selector", "bram_noinit")
CDSTAT = 0x5E80
AUDIO2, AUDIO2_N = SECTORS, 20                     # track 2: INDEX 01 at LBA 48, 20 sectors
AUDIO3_PRE, AUDIO3_N = 10, 20                      # track 3: 10 in-file INDEX 00 sectors, then INDEX 01 and 20 sectors
AUDIO3 = AUDIO2 + AUDIO2_N + AUDIO3_PRE            # LBA 78
LEADOUT = AUDIO3 + AUDIO3_N                        # LBA 98
AUDIO_CASES = ("cdda_once", "cdda_repeat", "cdda_seek_fader", "cdda_bad_track", "cdda_bad_time", "cdda_data_time")
WAITVSYNC = 0x5F10
LIB = {"vblank_wait": 0x304, "vblank_wait_default": 0x308, "read_joypad": 0x298, "detect": 0x29C, "clear_vram": 0x2A0, "clear_tables": 0x2A4,
       "clear_vsram": 0x2A8, "default_vdp": 0x2AC, "load_vdp": 0x2B0, "disp_on": 0x2D8, "disp_off": 0x2DC, "clear_comm": 0x340, "ifl2": 0x360,
       "set_vblank": 0x368}
RING_FIRST, RING_COUNT = 16, 16
COUNT3, COUNT2 = 0x008300, 0x008302
CDBIOS = 0x5F22
BUF, HDR, PARAM, RES = 0x010000, 0x020000, 0x008100, 0x008200   # PRG RAM: read buffer, headers, request tables, results
READ_FIRST, READ_COUNT = 16, 4
SNAP = 0x009000            # regs: one 64-byte register snapshot per call
WRAM_DEST = 0x07FD00       # wram: a CDCTRN destination $300 bytes below 2M Word RAM (sub $080000)
HDR_TRIALS, HDR_DELAY0, HDR_DELAY_STEP = 40, 15000, 60
REGS_ORDER = (0x95, 0x96, 0x85, 0x80, 0x10, 0x83, 0x81, 0x18, 0x20, 0x8A, 0x8B, 0x8C, 0x8C, 0x8D, 0x21, 0x17, 0x08, 0x09, 0x89, 0x87, 0x89, 0x02)


def ip_program(pad, ifl2=0):
    m = F.Asm(0xFF0000)
    if ifl2:
        m.move_sr(0x2700)                                        # only the explicit IFL2s below (the firmware enters with V-INT unmasked)
    m.jsr(F.absl(0x000364))                                     # the startup presentation entry every disc's security block calls: returns
    m.move("w", F.imm(0x1111), F.absl(RESULT))                  # (reached only after it returned)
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


def mainlib_ip():
    """IP: results are words at RESULT + 2*k (k listed in MAINLIB_RESULTS)."""
    m = F.Asm(0xFF0000)
    R = lambda k: F.absl(RESULT + 2 * k)
    lib = lambda name: m.jsr(F.absl(LIB[name]))
    vram_read = lambda cmd, k: (m.move("l", F.imm(cmd), F.absl(0xC00004)), m.move("w", F.absl(0xC00000), R(k)))
    vram_write = lambda cmd, v: (m.move("l", F.imm(cmd), F.absl(0xC00004)), m.move("w", F.imm(v), F.absl(0xC00000)))
    m.move_sr(0x2700)
    lib("default_vdp")
    m.move("w", F.absl(0xFFFE2E), R(0))                           # 0: plane width cache (128)
    m.move("w", F.absl(0xFFFDB4 + 2 * 0x0C), R(1))                # 1: cached reg $0C ($8C81)
    m.lea(F.absl(0xFF0F00), 1)
    m.move("l", F.imm(0x8C008F04), F.absl(0xFF0F00))               # LOAD_VDP_REGS list: $8C00, $8F04, 0
    m.clr("w", F.absl(0xFF0F04))
    lib("load_vdp")
    m.move("l", F.a(1), F.absl(RESULT + 0x40))                    # A1 after the terminator ($FF0F06)
    m.move("w", F.absl(0xFFFDB4 + 2 * 0x0C), R(2))                # 2: $8C00
    m.move("w", F.absl(0xFFFDB4 + 2 * 0x0F), R(3))                # 3: $8F04
    lib("disp_on")
    m.move("w", F.absl(0xFFFDB4 + 2), R(4))                       # 4: reg 1 with bit 6
    lib("disp_off")
    m.move("w", F.absl(0xFFFDB4 + 2), R(5))                       # 5: reg 1 without bit 6
    # VRAM / VSRAM clears (auto-increment 2 set by CLEAR_VRAM; set it for the writes first)
    m.move("w", F.imm(0x8F02), F.absl(0xC00004))
    vram_write(0x40000000, 0x1234); vram_write(0x7FFE0003, 0x4321); vram_write(0x40000010, 0x0077)
    lib("clear_vram")
    vram_read(0x00000000, 6); vram_read(0x3FFE0003, 7); vram_read(0x00000010, 8)   # 6-8: VRAM $0000, $FFFE, VSRAM 0 -> 0
    vram_write(0x40000003, 0x5555); vram_write(0x60000003, 0x5555); vram_write(0x60000002, 0x5555); vram_write(0x78000002, 0x5555)
    vram_write(0x40000001, 0x6666)                                # VRAM $4000: not a table, must survive
    lib("clear_tables")
    vram_read(0x00000003, 9); vram_read(0x20000003, 10); vram_read(0x20000002, 11); vram_read(0x38000002, 12); vram_read(0x00000001, 13)
    vram_write(0x40020010, 0x0099)
    lib("clear_vsram")
    vram_read(0x00020010, 14)                                     # 14: VSRAM word 1 -> 0
    m.lea(F.absl(0xA10003), 6)
    lib("detect")
    m.move("w", F.d(7), R(15))                                    # 15: port 1 type
    m.lea(F.absl(0xA10005), 6)
    lib("detect")
    m.move("w", F.d(7), R(16))                                    # 16: port 2 type
    lib("read_joypad")
    m.move("w", F.absl(0xFFFE20), R(17))                          # 17: hold1/hit1 after the first read
    lib("read_joypad")
    m.move("w", F.absl(0xFFFE20), R(18))                          # 18: after the second read (hit cleared)
    m.move("w", F.imm(0x1234), F.absl(GA_MAIN + 0x10))
    m.move("w", F.imm(0x5678), F.absl(0xFFFDE0))
    lib("clear_comm")
    m.move("w", F.absl(GA_MAIN + 0x10), R(19))                    # 19: COMCMD0 -> 0
    m.move("w", F.absl(0xFFFDE0), R(20))                          # 20: its cache -> 0
    m.label("sub_ready")                                          # the SP's main publishes $4444 once level 2 is enabled
    m.immop("cmp", "w", 0x4444, F.absl(GA_MAIN + 0x22))
    m.bcc("ne", "sub_ready")
    lib("ifl2")
    m.label("acked")
    m.btst(0, F.absl(GA_MAIN))
    m.bcc("ne", "acked")
    lib("ifl2")
    m.label("acked2")
    m.btst(0, F.absl(GA_MAIN))
    m.bcc("ne", "acked2")
    m.label("counted")                                            # the SP mirrors its usercall2 count in COMSTAT2
    m.immop("cmp", "w", 2, F.absl(GA_MAIN + 0x24))
    m.bcc("cs", "counted")
    m.move("w", F.absl(GA_MAIN + 0x24), R(21))                    # 21: 2 level-2 usercalls (V-INT masked)
    m.lea(F.absl(0), 1)
    m.move("l", F.imm("vint"), F.d(0))
    m.move("l", F.d(0), F.a(1))
    lib("set_vblank")
    m.move("l", F.absl(0xFFFD08), F.absl(RESULT + 0x44))           # the _mlevel6 target = vint
    m.clr("w", F.absl(0xFFFE2A))
    lib("vblank_wait_default")
    m.move("w", F.absl(RESULT + 0x50), R(22))                     # 22: flags value the handler saw (3)
    m.moveq(5, 0)
    lib("vblank_wait")
    m.move("w", F.absl(RESULT + 0x50), R(23))                     # 23: 5
    m.move("w", F.absl(0xFFFE2A), R(24))                          # 24: PRNG advanced (non-zero)
    m.move_sr(0x2700)
    m.move("b", F.imm(0xA5), F.absl(DONE))
    m.stop(0x2700)
    m.label("vint")                                               # the IP's V-INT: record and clear the flags
    m.move("b", F.absl(0xFFFE26), F.absl(RESULT + 0x51))
    m.clr("b", F.absl(0xFFFE26))
    m.rte()
    image = m.assemble()
    global MAINLIB_VINT
    MAINLIB_VINT = m.labels["vint"]
    return image


MAINLIB_VINT = None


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
    call(code, 0x0081)                                            # CDBSTAT while paused: rom status byte
    code.lea(F.absl(0x5E81), 1)
    code.move("b", ("ind", 1), F.absl(RES + 16))
    request(code, 0x0009)                                         # ROMPAUSEOFF
    read_block(code, "b21")
    request(code, 0x0021, 22, 23)                                 # ROMREADE 22..23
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
    code.immop("cmp", "b", 0x08, F.absl(RES + 18))
    code.bcc("eq", "seeking")                  # drive status byte after the settle (auto-play: playing)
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
    m = F.Asm(0xFF0000)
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
    request(code, 0x0004)                                         # MSCPAUSEOFF: on from the pause point
    wait_idle(code, "w2")
    stall(code, "s1", outer=8)
    request(code, 0x0002)                                         # MSCSTOP
    wait_idle(code, "w3")
    request_word(code, 0x0019, 3)                                 # MSCSEEK1 {3}
    wait_idle(code, "w4")
    wait_cdstat(code, "seek3", 0, 0x05)
    wait_cdstat(code, "song3", 10, F.bcd((AUDIO3 + 150) % 75))   # the drive process has read the seek target (frame digits; was 00:03:2x)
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
    request_word(code, 0x0015, 1)                                 # MSCSEEK {1}: the data track is not a song (typed invalid request)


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
    wait_cdstat(code, "end", 0, 0x00)                             # on through track 3 to the disc's end
    snapshot(code, 0x40)
    ok_or_fail(code)
    request_word(code, 0x0012, 1)                                 # MSCPLAY1 {1}: the data track is not a song (typed invalid request)


def cdda_seek_fader_main(code):
    wait_idle(code, "toc0")
    request_word(code, 0x0015, 2)                                 # MSCSEEK {2}
    wait_idle(code, "w1")
    wait_cdstat(code, "seek2", 0, 0x05)
    wait_cdstat(code, "song2", 7, 2)                              # the drive process has read the paused position
    snapshot(code, 0x20)
    request(code, 0x0016, bcd_time(80))                           # MSCSEEKT {00:03:05}
    wait_idle(code, "w2")
    wait_cdstat(code, "seekt", 10, F.bcd((80 + 150) % 75))        # the absolute time's frame digit pair
    snapshot(code, 0x40)
    request(code, 0x0004)                                         # MSCPAUSEOFF
    wait_idle(code, "w3")
    wait_cdstat(code, "play", 0, 0x01)
    code.move("l", F.imm(0x01000040), F.d(1))
    call(code, 0x0086)                                            # FDRCHG {$0100, $0040}
    wait_cdstat(code, "fade", 26, 0x1000, "w")                    # volume.w (vvvf) reaches $100
    snapshot(code, 0x60)
    code.move("l", F.imm(0x03000400), F.d(1))
    call(code, 0x0086)                                            # FDRCHG {$0300, $0400}: at once
    snapshot(code, 0x80)
    code.move("w", F.imm(0x8200), F.d(1))
    call(code, 0x0085)                                            # FDRSET master $0200
    snapshot(code, 0xA0)
    request(code, 0x0002)                                         # MSCSTOP
    wait_idle(code, "w4")
    ok_or_fail(code)
    code.move("l", F.imm(0x01000000), F.d(1))
    call(code, 0x0086)                                            # FDRCHG rate 0: the typed invalid request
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
BRAM_STRINGS = {"t_plain": bram_table("SAVE_PLAIN_", 0x00, 2), "t_prot": bram_table("SAVE_PROT__", 0xFF, 3), "t_third": bram_table("SAVE_THIRD_", 0x00, 1),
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
    if case in ("kernel", "nest"):
        code.clr("w", F.absl(COUNT3))
        code.clr("w", F.absl(COUNT2))
        code.move("w", F.imm(0x4EF9), F.absl(0x5F82))               # _LEVEL3 slot: JMP int3 (the documented way to own a level)
        code.move("l", F.imm("int3"), F.absl(0x5F84))
    if case == "marker":
        code.move("l", F.absl(WAITVSYNC + 2), F.a(0))               # the entry the _WAITVSYNC slot names ...
        code.move("w", F.imm(0x4E71), ("ind", 0))                   # ... gets a guest word over its first word
        code.jsr(F.absl(WAITVSYNC))
    code.rts()
    code.label("main")
    if case == "kernel":
        code.move("b", F.imm(9), F.absl(GA_SUB + 0x31))             # timer: every 10 x 384 sub cycles
        code.immop("or", "b", 0x08, F.absl(GA_SUB + 0x33))          # IEN3, keeping the kernel's IEN2/IEN4
    if case in ("cdbios", "kernel"):
        cdbios_main(code)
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
    if case == "queue_overflow":
        wait_idle(code, "toc0")
        for _ in range(5):
            request(code, 0x0018, 20)
    if case == "bad_range":
        wait_idle(code, "toc0")
        request(code, 0x0017, 1000)
    if case == "bad_open":
        wait_idle(code, "toc0")
        request(code, 0x0020, READ_FIRST, 0xFFFFFFFF - READ_FIRST)
    if case == "bad_led":
        code.move("w", F.imm(8), F.d(1))
        call(code, 0x0095)
    if case == "cdrom":
        cdrom_main(code)
    if case == "ring":
        ring_main(code)
    if case == "bad_selector":
        call(code, 0x0001)
    if case == "bad_request":
        request(code, 0x0020, READ_FIRST, 0)                      # ROMREADN with a count of 0
    if case == "bram":
        bram_main(code, BRAM_SEQUENCE)
    if case == "bram_import":
        bram_main(code, BRAM_IMPORT_SEQUENCE)
    if case == "bram_selector":
        code.move("w", F.imm(9), F.d(0))
        code.jsr(F.absl(BURAM))
    if case == "bram_noinit":
        code.lea(F.absl(BRAM_STR), 1)
        code.move("w", F.imm(1), F.d(0))
        code.jsr(F.absl(BURAM))
    if case == "cdda_selector":
        wait_idle(code, "toc0")
        call(code, 0x0005)                                        # MSCSCANFF (documented, CD-DA scan: not implemented)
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
    code.move("w", F.imm(0x4444), F.absl(SUB_MARK + 2))
    if case == "mainlib":                                        # stay alive with level 2 enabled: usercall2 counts the IP's IFL2s
        code.move("w", F.imm(0x4444), F.absl(GA_SUB + 0x22))
        code.label("alive")
        code.stop(0x2000)
        code.immop("cmp", "w", 2, F.absl(GA_SUB + 0x24))
        code.bcc("cs", "alive")
        code.stop(0x2700)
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
    ip = mainlib_ip() if case == "mainlib" else wram_ip() if case == "wram" else ip_program(0x700 if case == "large_ip" else 0, ifl2=3 if case == "kernel" else 0)
    sp = sp_program(bad_table=(case in ("bad_sp_table", "bad_sp_wrap")), case=case, wrap=(case == "bad_sp_wrap"))
    area, extents = F.system_area(ip, sp, case.upper()[:11])
    area = bytearray(area)
    if case == "not_bootable":
        area[0:16] = b"NOT A BOOT DISC "
    if case == "bad_sp":
        struct.pack_into(">I", area, 0x44, 0x00100000)
    users = [bytes(area[i * 2048:(i + 1) * 2048]) for i in range(16)] + [user_data(lba) for lba in range(16, SECTORS)]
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
    first_stop = {"mainlib": ("main", LIB["default_vdp"], 0)}
    if case in first_stop:   # the documented service is not implemented yet - the typed firmware fault (class 1), never a silent success
        cpu, entry, selector = first_stop[case]
        expect["first_stop"] = {"cpu": cpu, "class": 1, "entry": entry, "selector": selector}
    if case == "marker":
        expect["marker"] = {"slot": WAITVSYNC}
    if case in ("cdbios", "kernel", "nest"):
        lead = SECTORS + 150
        expect["cdbios"] = {"leadout": [F.bcd(lead // 4500), F.bcd((lead // 75) % 60), F.bcd(lead % 75)], "stride": STRIDE, "buf": BUF, "hdr": HDR, "res": RES, "data": b"".join(user_data(l) for l in range(READ_FIRST, READ_FIRST + READ_COUNT)).hex(),
                            "headers": b"".join(header(l) for l in range(READ_FIRST, READ_FIRST + READ_COUNT)).hex(),
                            "toc_track1": (F.bcd(0) << 24) | (F.bcd(2) << 16) | (F.bcd(0) << 8) | F.bcd(1), "track1_data": 0xFF,
                            "cdstat": 0x5E80, "ok": 0x600D}
    if case == "mainlib":
        expect["mainlib"] = {"result": RESULT, "done": DONE, "script": "segarecomp-input-script 1\n1 1 press A\n",
                             "words": {"0": 128, "1": 0x8C81, "2": 0x8C00, "3": 0x8F04, "4": 0x8164, "5": 0x8124, "6": 0, "7": 0, "8": 0, "9": 0,
                                       "10": 0, "11": 0, "12": 0, "13": 0x6666, "14": 0, "15": 0x0D, "16": 0x0D, "17": 0x4040, "18": 0x4000,
                                       "19": 0, "20": 0, "21": 2, "22": 3, "23": 5},
                             "a1_after": 0xFF0F06, "vint_target": MAINLIB_VINT}
    if case == "ring":
        expect["ring"] = {"buf": BUF, "hdr": HDR, "res": RES, "ok": 0x600D, "first": RING_FIRST, "count": RING_COUNT, "stride": STRIDE,
                          "data": {str(l): users[l][:2048].hex() for l in range(SECTORS)}, "playing": 0x01}
    if case == "kernel":
        expect["kernel"] = {"count3": COUNT3, "count2": COUNT2, "timer": 5, "int2": 3, "int2flag": 0x5EA4, "level2_vector": 0x5F7C}
    if case == "cdrom":
        expect["cdrom"] = {"stride": STRIDE, "paused": 0x05, "buf": BUF, "hdr": HDR, "res": RES, "blocks": [20, 21, 22, 23], "cdstat": 0x5E80, "ok": 0x600D, "led": 5,
                           "data": {str(l): users[l].hex() for l in range(SECTORS)}, "headers": {header(l).hex(): l for l in range(SECTORS)}}
    if case in ("hold_pause", "hold_cdcstart", "hdr_race", "toc", "regs", "wram", "nest", "skip"):
        expect["cd"] = {"buf": BUF, "hdr": HDR, "res": RES, "ok": 0x600D, "stride": STRIDE, "first": RING_FIRST, "blocks": 10,
                        "data": {str(l): users[l][:2048].hex() for l in range(SECTORS)}, "header16": header(16).hex(), "header17": header(17).hex(), "trials": HDR_TRIALS + 1,
                        "toc_track1": (F.bcd(0) << 24) | (F.bcd(2) << 16) | (F.bcd(0) << 8) | F.bcd(1), "snap": SNAP, "order": list(REGS_ORDER),
                        "wram_dest": WRAM_DEST, "count3": COUNT3, "cdstat": 0x5E80}
    faults = {"queue_overflow": (0x0018, 4), "bad_range": (0x0017, 1000), "bad_open": (0x0020, 0xFFFFFFFF - READ_FIRST), "bad_led": (0x0095, 8)}
    if case in faults:
        expect["fault"] = {"cpu": "sub", "class": 3, "entry": CDBIOS, "selector": faults[case][0], "detail": faults[case][1]}
    if case == "bad_selector":
        expect["fault"] = {"cpu": "sub", "class": 2, "entry": CDBIOS, "selector": 1}
    if case == "bad_request":
        expect["fault"] = {"cpu": "sub", "class": 3, "entry": CDBIOS, "selector": 0x0020, "detail": 0}
    if case == "cdda_selector":
        expect["fault"] = {"cpu": "sub", "class": 1, "entry": CDBIOS, "selector": 0x0005, "detail": 0}
    cdda_faults = {"cdda_bad_track": (0x0011, 4), "cdda_bad_time": (0x0014, 0x00100000), "cdda_data_time": (0x0014, bcd_time(10)), "cdda_once": (0x0015, 1), "cdda_repeat": (0x0012, 1),
                   "cdda_seek_fader": (0x0086, 0x01000000)}   # the three sequences end with one invalid request each, after their results
    if case in cdda_faults:
        expect["fault"] = {"cpu": "sub", "class": 3, "entry": CDBIOS, "selector": cdda_faults[case][0], "detail": cdda_faults[case][1]}
    if case in ("cdda_once", "cdda_repeat", "cdda_seek_fader"):
        expect["cdda"] = {"res": RES, "ok": 0x600D, "track2": AUDIO2, "track2_end": AUDIO2 + AUDIO2_N, "track3": AUDIO3, "leadout": LEADOUT,
                          "toc2": bcd_time(AUDIO2) | 2, "toc3": bcd_time(AUDIO3) | 3, "playt": AUDIO2 + 10, "seekt": 80,
                          "abs_track2": bcd_time(AUDIO2) >> 8, "abs_seekt": bcd_time(80) >> 8, "abs_track3": bcd_time(AUDIO3) >> 8, "abs_leadout": bcd_time(LEADOUT) >> 8,
                          "fader": [0x400 - 0x40 * k for k in range(1, 13)] + [0x300, 0x200]}
    if case == "bram_selector":
        expect["fault"] = {"cpu": "sub", "class": 2, "entry": BURAM, "selector": 9, "detail": 0}
    if case == "bram_noinit":
        expect["fault"] = {"cpu": "sub", "class": 3, "entry": BURAM, "selector": 1, "detail": 0x0200}
    if case in ("bram", "bram_import"):
        expect["bram"] = {"res": BRAM_RES, "rec": BRAM_REC, "sentinels": BRAM_SENTINELS, "str": BRAM_STR, "rbuf": list(BRAM_RBUF), "dirbuf": list(BRAM_DIRBUF),
                          "data": {k: v.hex() for k, v in BRAM_DATA.items()}, "import": [[n, m, d.hex()] for n, m, d in BRAM_IMPORT],
                          "sequence": [fn for fn, *_ in (BRAM_SEQUENCE if case == "bram" else BRAM_IMPORT_SEQUENCE)], "ok": 0x600D, "flag_res": RES + 12}
    return expect


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("build",))
    ap.add_argument("--case", required=True, choices=CASES)
    ap.add_argument("--out", required=True, type=pathlib.Path)
    ap.add_argument("--variant", choices=("cooked", "raw"), default="cooked")
    args = ap.parse_args(argv)
    print(json.dumps(build(args.case, args.out, args.variant), sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
