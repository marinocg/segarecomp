#!/usr/bin/env python3
"""Project-authored BIOS-like image + disc for the SEG-078-T003 extent-discovery matrix (ADR 0205). Stdlib only.

No BIOS or commercial byte is read or reproduced. The "BIOS" releases a small sub program; the sub program reads modules from the fixture
disc through the CDD/CDC (decoder, DMA into the 2M Word RAM, exactly the path the cdframe fixture exercises), then runs, corrupts, decodes or
generates code according to the case. The disc is project-authored: a data track whose blocks 40.. carry the modules and filler.

Cases (each builds its own image and disc):
  direct       one module (2 blocks) is DMA'd to sub Word RAM $080000 and run
  siblings     modules P and Q (adjacent on the disc, Q shares P's first 1,500 bytes) are loaded to $080000 / $081000; Q is run
  duplicates   two identical copies of one module at disjoint disc spans are both loaded ($080000 and $0A0000); the first is run
  overlay      module M1 is loaded to $080000 and run, then module M2 is loaded over it and run (two images at one address)
  late_flip    a module is loaded, one byte far inside its code is flipped, then it is run (the prefix is a copy, the flipped instruction is not)
  generated    the sub writes instructions into PRG RAM with immediate moves and runs them (no disc span)
  transformed  an XOR-encoded module is loaded and decoded in place before it runs (the live bytes are not a disc span)
  undelivered  the sub image carries bytes identical to a disc module that is never read; they are copied to PRG RAM and run
  relocated    SEG-110 (ADR 0254): a loaded module copies a 24-byte fragment of its own (verified) image to PRG RAM and runs it there; the window after the fragment
               is not the source's, so the exact-copy resolver (32-byte anchor, 64-byte run) refuses it
  relocated_short       only the first 16 bytes of the fragment are copied (incomplete output)
  relocated_patched     one instruction byte of the copy is rewritten after the copy (the copy is no longer the source)
  relocated_duplicate   the fragment occurs twice in the delivered blocks (the causal read, not the byte pattern, identifies the source)
  decoded      SEG-111 (ADR 0255): the sub's own (verified) code XOR-decodes 64 loaded bytes from Word RAM into PRG RAM and runs them there (a produced image: the bytes are on no disc span)
  decoded_add  the same with a different transformation (add a constant), to show the mechanism does not depend on the operation
  decoded_partial   only the first 32 of the 64 bytes are decoded before the jump (incomplete output)
  decoded_patched   one decoded byte is rewritten after decoding (the stream no longer owns the final bytes)
  decoded_volatile  the decoder takes its key from a Gate Array register read inside the loop (input the build cannot account for)
  decoded_large     8,192 decoded bytes (over the 4 KiB bound)
  decoded_input     the decoder's key is read once from the machine's backup RAM before the loop (input the build declares; a run with other backup RAM produces other bytes)
  relocated_main    SEG-111: the module is loaded into Word RAM and run by the MAIN processor, which copies a fragment of it into main Work RAM and runs it there
  static_copy   SEG-112 (ADR 0256): the disc's IP (boot code the fixture BIOS copies to main Work RAM and calls) copies a fragment of itself to Work RAM with a counted byte loop and calls it;
                the fragment is provable from the IP and the loop's semantics alone
  static_xor    the same producer with an XOR byte-transform loop (the key is an immediate of the code), static_add: an add-constant transform, static_sub: subtract
  relocated_staged  the fragment is copied through a data register (read and write are different instructions): equal bytes, no causal read
  decoded_corrupt   one byte of the encoded payload is flipped on the disc (the producer is intact, its input is not)
  mod_audio    SEG-145-T013 (ADR 0331): a per-frame game with its own PSG driver on the main processor and work-RAM sound mailboxes, the target of the audio-API example mod
  jump_unwritten    the sub jumps into PRG RAM nothing ever wrote (no producer at all)
  mod_game     SEG-148-T012 (ADR 0329): a per-frame game on the main processor (disc-resident module, VB polling, port-1 pad, a step word from a disc data block), the target of the example mod
  main_patch   SEG-148-T003 (ADR 0328): the disc-patching target. The sub loads a MAIN module (blocks 40-41, Word RAM offset 0), a data block (60, offset $4000) and a SUB module (50, offset
               $2000), which it runs; the main processor then runs the main module from Word RAM: it writes a marker, copies the data block's first word to the result block and passes a NOP
               sled (a patch site) before it returns. The module has a zero-filled area (an injection target).
  sound_banks  SEG-145-T007 (ADR 0330): sound DATA on the disc. The sub loads an RF5C164 sample bank (block 60), a Z80 sound table (block 61) and a SUB module (block 50, which it runs); it
               writes the bank into PCM wave RAM through the chip's bank window and plays it on channel 0. The main processor then copies the table from Word RAM into Z80 RAM, loads a
               project-authored Z80 driver (from the BIOS image) that sends every table byte to the PSG and stores the table's sum, and reports that sum
  mod_widescreen_hud  SEG-148-T015: `mod_widescreen` with one game sprite in the picture (the HUD a presentation replaces)
  mod_widescreen  SEG-148-T015: a per-frame scene with KNOWN plane content, the target of the widescreen presentation tests: the main module (run from Word RAM like `mod_game`) sets the VDP to
               H40 (plane A $C000, plane B $E000, sprites $F000, horizontal scroll $FC00, 64 x 32 planes), writes CRAM colours 2 ($0246) and 3 ($0A42) and patterns 2 and 3 (every pixel colour 2,
               resp. 3), leaves every name-table word 0 (the picture is the backdrop, CRAM 0) and counts GAME_LENGTH frames in GAME_FRAMES
  mod_launcher_hud    SEG-148-T016: `mod_widescreen` with one 8 x 8 game sprite of pattern 3 at picture (160, 96), what a presentation suppresses and a fallback shows again
  main_file    SEG-148-T015: `main_patch` with an ISO9660 volume naming the main module "STAGE.BIN;1" (the file-first disc-patching target)
  main_bigfile SEG-148-T015: `main_patch` on a longer data track whose ISO9660 volume names "STAGE.BIN;1" from the main module over 576 KiB: larger than any file-first image
  main_twin    SEG-148-T015: `main_file` with a second, earlier file "COPY.BIN;1" holding the same bytes as "STAGE.BIN;1" (file-first compiles one image for both)
  main_decoded SEG-148-T003: the main processor's module XOR-decodes 64 of its own loaded bytes into main Work RAM and runs them there (a main-side produced image: no disc bytes)

usage: sega_cd_bios_loader_fixture.py build --case NAME --out DIR   ->   DIR/bios.bin, DIR/disc/{disc.cue,track01.bin}, DIR/expected.json
"""
import argparse
import hashlib
import json
import pathlib
import random
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import sega_cd_fixture_disc as F  # noqa: E402

ROM_SIZE = 0x4000
MAIN = 0x0200
FAULT = 0x0C00
SUB_SRC = 0x1000
RESULT = 0xFFC000
GA = 0xA12000
GA_SUB = 0xFF8000
WINDOW = 0x020000
SUB_SSP = 0x2000
SUB_ENTRY = 0x0100
WORD_RAM_SUB = 0x080000
TRACK1_SECTORS = 160
BIG_FILE_BYTES = 0x90000       # case `main_bigfile`: one file larger than the 512 KiB an image may have
BIG_FILE_SECTORS = 336
TWIN_LBA = 30                  # case `main_twin`: where the identical copy lies
FIRST_MODULE_LBA = 40
BLOB_AT = 0x1000
CASES = ("direct", "siblings", "duplicates", "overlay", "late_flip", "generated", "transformed", "undelivered",
         "relocated", "relocated_short", "relocated_patched", "relocated_duplicate",
         "decoded", "decoded_add", "decoded_partial", "decoded_patched", "decoded_volatile", "decoded_large", "decoded_corrupt", "decoded_input", "relocated_staged", "relocated_main", "jump_unwritten", "static_copy", "static_xor", "static_add", "static_sub", "main_patch", "main_decoded", "mod_game", "mod_audio", "sound_banks", "mod_widescreen", "mod_widescreen_hud", "mod_launcher_hud", "main_file",
         "main_bigfile", "main_twin")
IP_ROM = 0x3800              # SEG-112: the IP's copy in the fixture BIOS ROM (the real BIOS reads it from the disc's system area)
IP_FRAG_AT = 0x100           # the fragment's offset inside the IP image
PRODUCED_LEN = 64
MAIN_DEST = 0xFFA000        # SEG-111: where the main-side relocated fragment runs (main Work RAM)
MAIN_MARK = 0xFFC020        # its marker (RESULT + 0x20: part of the report's result block)
WORD_RAM_MAIN = 0x200000
RELOC_DEST = 0x030000       # SEG-110: where the relocated fragment runs (sub PRG RAM)
RELOC_AT = 0x200            # the fragment's offset inside its module
RELOC_LEN = 24
MARK = GA_SUB + 0x24        # COMSTAT2: written by the modules
MARK2 = GA_SUB + 0x26       # COMSTAT3


def module_bytes(base, mark_addr, mark, nops, size, seed, flip_after=None):
    """Code at `base`: write a marker word, `nops` NOPs, RTS; then seeded filler words up to `size` bytes (data the program never runs)."""
    m = F.Asm(base)
    m.move("w", F.imm(mark), F.absl(mark_addr))
    for _ in range(nops):
        m.nop()
    m.rts()
    code = m.assemble()
    rng = random.Random(seed)
    return code + bytes(rng.randrange(256) for _ in range(size - len(code)))


def relocating_module(base, seed, copy_len=RELOC_LEN, patch=False, duplicate=False, staged=False, dest=RELOC_DEST, mark=MARK):
    """SEG-110: a module whose driver copies a position-independent-by-construction fragment (absolute operands only) from its own image to RELOC_DEST and runs it."""
    frag = F.Asm(dest)
    frag.move("w", F.imm(0xA001), F.absl(mark))
    for _ in range(7):
        frag.nop()
    frag.rts()
    fragment = frag.assemble()
    assert len(fragment) == RELOC_LEN, len(fragment)
    d = F.Asm(base)
    d.move("l", F.imm(base + RELOC_AT), F.a(0))
    d.move("l", F.imm(dest), F.a(1))
    d.move("w", F.imm(copy_len // 2 - 1), F.d(1))
    d.label("cp")
    if staged:      # SEG-111: through a data register: the read and the write are different instructions, so the pair cannot be established
        d.move("w", ("inc", 0), F.d(2))
        d.move("w", F.d(2), ("inc", 1))
    else:
        d.move("w", ("inc", 0), ("inc", 1))
    d.dbra(1, "cp")
    if patch:
        d.move("b", F.imm(0x02), F.absl(dest + 3))      # the immediate's low byte: 0xA001 -> 0xA002
    d.jsr(F.absl(dest))
    d.rts()
    driver = d.assemble()
    assert len(driver) < RELOC_AT
    rng = random.Random(seed)
    body = bytearray(driver + bytes(rng.randrange(1, 256) for _ in range(4096 - len(driver))))   # nonzero filler: the source never continues like zeroed RAM
    body[RELOC_AT:RELOC_AT + RELOC_LEN] = fragment
    if duplicate:
        body[RELOC_AT + 0x200:RELOC_AT + 0x200 + RELOC_LEN] = fragment
    return bytes(body), fragment


# SEG-148-T003: layout of the `main_patch` module (offsets inside it) and the disc blocks of the case.
PATCH_SLED_AT = 18           # the first NOP: after move.w #imm,abs.l (8) and move.w abs.l,abs.l (10)
PATCH_FREE_AT, PATCH_FREE_LEN = 0x800, 0x100
PATCH_SUB_LBA, PATCH_DATA_LBA = FIRST_MODULE_LBA + 10, FIRST_MODULE_LBA + 20
PATCH_DATA_WORD = 0x1234
DECODE_AT = 0x400


def main_patch_module():
    m = F.Asm(WORD_RAM_MAIN)
    m.move("w", F.imm(0xA001), F.absl(MAIN_MARK))
    m.move("w", F.absl(WORD_RAM_MAIN + 0x4000), F.absl(MAIN_MARK + 4))
    for _ in range(8):
        m.nop()
    m.rts()
    code = m.assemble()
    rng = random.Random(51)
    body = bytearray(code + bytes(rng.randrange(1, 256) for _ in range(4096 - len(code))))
    body[PATCH_FREE_AT:PATCH_FREE_AT + PATCH_FREE_LEN] = bytes(PATCH_FREE_LEN)
    assert body[PATCH_SLED_AT:PATCH_SLED_AT + 2] == b"\x4e\x71"
    return bytes(body)


# SEG-148-T012: the per-frame game of the Sega CD example mod (`mod_game`). Work-RAM cells (offsets inside main work RAM are the low 16 bits), all big-endian:
#   GAME_FRAMES u16   frames the game has run
#   GAME_POSITION u16 moved by speed * step on every frame Right is held
#   GAME_SPEED u8     1 at start; the game only reads it (a mod may write it)
#   GAME_SEEN u8      the pad as the game read it (TH high: 1 = pressed here; bit 0 Up, 1 Down, 2 Left, 3 Right, 4 B, 5 C)
#   GAME_STEP u16     the step the game loaded from the disc data block (the disc extent a mod edits)
#   GAME_SCORE u16    +1 on every frame B is held
GAME_FRAMES, GAME_POSITION, GAME_SPEED, GAME_SEEN, GAME_STEP, GAME_SCORE = 0xFFC100, 0xFFC102, 0xFFC104, 0xFFC105, 0xFFC106, 0xFFC108
GAME_LENGTH = 240                    # frames the game runs before it returns (the run then ends idle)
GAME_STEP_VALUE = 1
VDP_CTRL_PORT, PAD1_DATA, PAD1_CTRL = 0xC00004, 0xA10003, 0xA10009


def game_setup(m):
    m.move("w", F.imm(0x8144), F.absl(VDP_CTRL_PORT))                 # mode 5, display on: the status register's VB bit follows the video frame
    m.move("b", F.imm(0x40), F.absl(PAD1_CTRL))                       # TH is an output ...
    m.move("b", F.imm(0x40), F.absl(PAD1_DATA))                       # ... held high: Up, Down, Left, Right, B, C (0 = pressed)
    for cell in (GAME_FRAMES, GAME_POSITION, GAME_SCORE):
        m.clr("w", F.absl(cell))
    m.move("b", F.imm(1), F.absl(GAME_SPEED))
    m.clr("b", F.absl(GAME_SEEN))


def game_frames(m):
    m.move("w", F.imm(GAME_LENGTH - 1), F.d(6))
    m.label("frame")
    m.label("blank_over")
    m.move("w", F.absl(VDP_CTRL_PORT), F.d(0))
    m.btst(3, F.d(0))
    m.bcc("ne", "blank_over")
    m.label("blank")
    m.move("w", F.absl(VDP_CTRL_PORT), F.d(0))
    m.btst(3, F.d(0))
    m.bcc("eq", "blank")
    m.moveq(0, 0)
    m.move("b", F.absl(PAD1_DATA), F.d(0))
    m.immop("eor", "b", 0xFF, F.d(0))                                 # 1 = pressed
    m.immop("and", "b", 0x3F, F.d(0))
    m.move("b", F.d(0), F.absl(GAME_SEEN))
    m.btst(3, F.d(0))
    m.bcc("eq", "no_right")
    m.moveq(0, 1)
    m.move("b", F.absl(GAME_SPEED), F.d(1))
    m.mulu(F.absl(GAME_STEP), 1)
    m.move("w", F.absl(GAME_POSITION), F.d(2))
    m.alu("add", "w", F.d(1), 2)
    m.move("w", F.d(2), F.absl(GAME_POSITION))
    m.label("no_right")
    m.btst(4, F.d(0))
    m.bcc("eq", "no_score")
    m.quick("add", "w", 1, F.absl(GAME_SCORE))
    m.label("no_score")
    m.quick("add", "w", 1, F.absl(GAME_FRAMES))
    m.dbra(6, "frame")


def game_loop(m):
    """The game after its step word is in GAME_STEP, for another fixture's program (tools/sega_cd_native_firmware_fixture.py)."""
    game_setup(m)
    game_frames(m)


def game_module():
    m = F.Asm(WORD_RAM_MAIN)
    game_setup(m)
    m.move("w", F.absl(WORD_RAM_MAIN + 0x4000), F.absl(GAME_STEP))    # the disc data block
    game_frames(m)
    m.rts()
    code = m.assemble()
    rng = random.Random(57)
    return bytes(code + bytes(rng.randrange(1, 256) for _ in range(4096 - len(code))))


# SEG-148-T015: the scene of the widescreen presentation tests (`mod_widescreen`). Only the VDP state below is known to the tests; every value is invented.
VDP_DATA_PORT = 0xC00000
WIDESCREEN_REGISTERS = (0x8004, 0x8144, 0x8230, 0x8407, 0x8578, 0x8700, 0x8B00, 0x8C81, 0x8D3F, 0x8F02, 0x9001)
WIDESCREEN_CRAM = {2: 0x0246, 3: 0x0A42}
WIDESCREEN_HUD = (160, 96)   # `mod_launcher_hud`: the picture position of its one sprite


WIDESCREEN_HUD_SPRITE = (100, 100)     # case `mod_widescreen_hud`: picture position of the game's one 8 x 8 "HUD" sprite (pattern 2), sprite-table entry 0


def widescreen_module(hud=False):
    m = F.Asm(WORD_RAM_MAIN)
    for word in WIDESCREEN_REGISTERS:
        m.move("w", F.imm(word), F.absl(VDP_CTRL_PORT))
    m.move("w", F.imm(0xC004), F.absl(VDP_CTRL_PORT))               # CRAM write, address 4 (colour 2)
    m.move("w", F.imm(0x0000), F.absl(VDP_CTRL_PORT))
    m.move("w", F.imm(WIDESCREEN_CRAM[2]), F.absl(VDP_DATA_PORT))
    m.move("w", F.imm(WIDESCREEN_CRAM[3]), F.absl(VDP_DATA_PORT))
    m.move("w", F.imm(0x4040), F.absl(VDP_CTRL_PORT))               # VRAM write, address $0040 (pattern 2, then pattern 3)
    m.move("w", F.imm(0x0000), F.absl(VDP_CTRL_PORT))
    for word in (0x2222,) * 16 + (0x3333,) * 16:
        m.move("w", F.imm(word), F.absl(VDP_DATA_PORT))
    if hud == "launcher":                                                         # one 8 x 8 game sprite (pattern 3) inside the picture: the "game HUD" a presentation suppresses
        m.move("w", F.imm(0x7000), F.absl(VDP_CTRL_PORT))           # VRAM write, address $F000 (the sprite table, entry 0)
        m.move("w", F.imm(0x0003), F.absl(VDP_CTRL_PORT))
        for word in (128 + WIDESCREEN_HUD[1], 0x0000, 0x0003, 128 + WIDESCREEN_HUD[0]):
            m.move("w", F.imm(word), F.absl(VDP_DATA_PORT))
    if hud == "viewer":   # the sprite table of register #5 ($F000): y, size/link, attribute (priority, pattern 2), x
        m.move("w", F.imm(0x7000), F.absl(VDP_CTRL_PORT))           # VRAM write, address $F000
        m.move("w", F.imm(0x0003), F.absl(VDP_CTRL_PORT))
        for word in (128 + WIDESCREEN_HUD_SPRITE[1], 0x0000, 0x8002, 128 + WIDESCREEN_HUD_SPRITE[0]):
            m.move("w", F.imm(word), F.absl(VDP_DATA_PORT))
    m.clr("w", F.absl(GAME_FRAMES))
    m.move("w", F.imm(GAME_LENGTH - 1), F.d(6))
    m.label("frame")
    m.label("blank_over")
    m.move("w", F.absl(VDP_CTRL_PORT), F.d(0))
    m.btst(3, F.d(0))
    m.bcc("ne", "blank_over")
    m.label("blank")
    m.move("w", F.absl(VDP_CTRL_PORT), F.d(0))
    m.btst(3, F.d(0))
    m.bcc("eq", "blank")
    m.quick("add", "w", 1, F.absl(GAME_FRAMES))
    m.dbra(6, "frame")
    m.rts()
    code = m.assemble()
    rng = random.Random(59)
    return bytes(code + bytes(rng.randrange(1, 256) for _ in range(4096 - len(code))))


# SEG-145-T013: the game of the Sega CD audio-API example (`mod_audio`): the same frame loop shape, with the game's OWN tiny sound driver on the main processor. Its interface is three work-RAM bytes:
#   SOUND_SFX, SOUND_MUSIC   command mailboxes, 0 = none; the driver forwards one command per mailbox and frame and clears it
#   SOUND_ACCEPTED           the last command the driver forwarded (an observable level)
# Values: 1 theme, 2 alternative theme, 127 stop the music (music mailbox); 3, 4, 5 effects (effect mailbox). Music is PSG square channel 0, effects square channel 1 for 8 frames. Invented values only.
SOUND_SFX, SOUND_MUSIC, SOUND_ACCEPTED = 0xFFC110, 0xFFC111, 0xFFC112
PSG_PORT = 0xC00011
SOUND_STOP, SFX_FRAMES = 127, 8


def audio_game_module():
    m = F.Asm(WORD_RAM_MAIN)

    def psg(value):
        m.move("b", F.imm(value), F.absl(PSG_PORT))

    def tone(latch):                                                  # D0 = command value: period low nibble = value, high bits = 8 + value
        m.move("b", F.d(0), F.d(1))
        m.immop("or", "b", latch, F.d(1))
        m.move("b", F.d(1), F.absl(PSG_PORT))
        m.move("b", F.d(0), F.d(1))
        m.immop("add", "b", 8, F.d(1))
        m.move("b", F.d(1), F.absl(PSG_PORT))

    m.move("w", F.imm(0x8144), F.absl(VDP_CTRL_PORT))
    m.move("b", F.imm(0x40), F.absl(PAD1_CTRL))
    m.move("b", F.imm(0x40), F.absl(PAD1_DATA))
    for value in (0x9F, 0xBF, 0xDF, 0xFF):                            # all four channels silent
        psg(value)
    for cell in (SOUND_SFX, SOUND_ACCEPTED):
        m.clr("b", F.absl(cell))
    m.move("b", F.imm(1), F.absl(SOUND_MUSIC))                        # the game starts its own theme through the same mailbox
    m.moveq(0, 5)                                                     # D5 = frames left of the running effect
    m.move("w", F.imm(GAME_LENGTH - 1), F.d(6))
    m.label("frame")
    m.label("blank_over")
    m.move("w", F.absl(VDP_CTRL_PORT), F.d(0))
    m.btst(3, F.d(0))
    m.bcc("ne", "blank_over")
    m.label("blank")
    m.move("w", F.absl(VDP_CTRL_PORT), F.d(0))
    m.btst(3, F.d(0))
    m.bcc("eq", "blank")
    m.move("b", F.absl(SOUND_MUSIC), F.d(0))
    m.tst("b", F.d(0))
    m.bcc("eq", "no_music")
    m.clr("b", F.absl(SOUND_MUSIC))
    m.move("b", F.d(0), F.absl(SOUND_ACCEPTED))
    m.immop("cmp", "b", SOUND_STOP, F.d(0))
    m.bcc("ne", "play_music")
    psg(0x9F)
    m.bra("no_music")
    m.label("play_music")
    tone(0x80)
    psg(0x92)
    m.label("no_music")
    m.tst("w", F.d(5))
    m.bcc("eq", "sfx_idle")
    m.quick("sub", "w", 1, F.d(5))
    m.bcc("ne", "sfx_idle")
    psg(0xBF)
    m.label("sfx_idle")
    m.move("b", F.absl(SOUND_SFX), F.d(0))
    m.tst("b", F.d(0))
    m.bcc("eq", "no_sfx")
    m.clr("b", F.absl(SOUND_SFX))
    m.move("b", F.d(0), F.absl(SOUND_ACCEPTED))
    tone(0xA0)
    psg(0xB1)
    m.moveq(SFX_FRAMES, 5)
    m.label("no_sfx")
    m.dbra(6, "frame")
    m.rts()
    code = m.assemble()
    rng = random.Random(63)
    return bytes(code + bytes(rng.randrange(1, 256) for _ in range(4096 - len(code))))


# SEG-145-T007: the sound data of the `sound_banks` case.
PCM_BANK_LBA, Z80_TABLE_LBA = PATCH_DATA_LBA, PATCH_DATA_LBA + 1
PCM_BANK_BYTES = 2048                 # one disc block: 2,047 samples and the $FF loop marker
Z80_TABLE_LEN, Z80_TABLE_AT, Z80_SUM_AT = 16, 0x1000, 0x1100
Z80_DRIVER_ROM = 0x3800               # the driver's copy in the fixture BIOS image (the same slot the IP of the static cases uses)
SOUND_SUM = RESULT + 0x30             # the byte the main processor reads back from Z80 RAM
PCM_REG = 0xFF0000                    # sub side: chip registers and the 4 KiB wave RAM window sit on odd bytes
# ld hl,$1000 / ld b,16 / ld c,0 / loop: ld a,(hl) / ld ($7F11),a / add a,c / ld c,a / inc hl / djnz loop / ld ($1100),a / jr $
Z80_DRIVER = bytes([0x21, 0x00, 0x10, 0x06, Z80_TABLE_LEN, 0x0E, 0x00, 0x7E, 0x32, 0x11, 0x7F, 0x81, 0x4F, 0x23, 0x10, 0xF7, 0x32, 0x00, 0x11, 0x18, 0xFE])


def pcm_bank():
    """Sign-magnitude samples (bit 7 = positive), a positive-only triangle; $FF is the loop marker."""
    return bytes(0x80 | (((i % 64) if i % 64 < 32 else 63 - i % 64) * 3) for i in range(PCM_BANK_BYTES - 1)) + b"\xff"


def z80_table():
    """PSG latch/data bytes: a tone on each of the three square channels at full volume."""
    return bytes([0x8E, 0x0F, 0x90, 0xAB, 0x07, 0xB2, 0xCD, 0x0A, 0xD4, 0xE4, 0xF8, 0x8E, 0x0F, 0xAB, 0x07, 0x9F])


def pcm_from_word_ram(sub, source):
    s = sub.s

    def reg(index, value):
        s.move("b", F.imm(value), F.absl(PCM_REG + 2 * index + 1))

    reg(7, 0x80)                                              # chip on, wave bank 0 in the window
    s.move("l", F.imm(source), F.a(0))
    s.move("l", F.imm(PCM_REG + 0x2001), F.a(1))
    s.move("w", F.imm(PCM_BANK_BYTES - 1), F.d(1))
    s.label("pcm_copy")
    s.move("b", ("inc", 0), ("ind", 1))
    s.quick("add", "l", 2, F.a(1))
    s.dbra(1, "pcm_copy")
    reg(7, 0xC0)                                              # channel 0 selected
    for index, value in ((0, 0xFF), (1, 0xFF), (2, 0x00), (3, 0x08), (4, 0x00), (5, 0x00), (6, 0x00)):
        reg(index, value)
    reg(8, 0xFE)                                              # channel 0 on
    s.move("w", F.imm(7), F.d(6))
    s.label("pcm_wait_o")
    s.move("w", F.imm(15999), F.d(7))
    s.label("pcm_wait_i")
    s.dbra(7, "pcm_wait_i")
    s.dbra(6, "pcm_wait_o")
    reg(8, 0xFF)


def z80_sound(m):
    """Main side: table (Word RAM, from the disc) and driver (BIOS image) into Z80 RAM under a bus hold, a Z80 reset release, a wait, then the driver's sum back."""
    def bytes_to_z80(source, destination, length, name):
        m.move("l", F.imm(source), F.a(0))
        m.move("l", F.imm(destination), F.a(1))
        m.move("w", F.imm(length - 1), F.d(0))
        m.label(name)
        m.move("b", ("inc", 0), ("inc", 1))
        m.dbra(0, name)

    def delay(name, rounds):
        m.move("w", F.imm(rounds - 1), F.d(1))
        m.label(name)
        m.dbra(1, name)

    m.move("w", F.imm(0x0100), F.absl(0xA11100))              # bus request
    m.move("w", F.imm(0x0100), F.absl(0xA11200))              # reset released, so the request can be granted
    m.label("z_hold")
    m.btst(0, F.absl(0xA11100))
    m.bcc("ne", "z_hold")
    bytes_to_z80(Z80_DRIVER_ROM, 0xA00000, len(Z80_DRIVER), "z_driver")
    bytes_to_z80(WORD_RAM_MAIN + 0x4000, 0xA00000 + Z80_TABLE_AT, Z80_TABLE_LEN, "z_table")
    m.move("b", F.imm(0x00), F.absl(0xA00000 + Z80_SUM_AT))
    m.move("w", F.imm(0x0000), F.absl(0xA11200))              # reset the Z80 ...
    delay("z_in_reset", 64)
    m.move("w", F.imm(0x0000), F.absl(0xA11100))              # ... release the bus ...
    m.move("w", F.imm(0x0100), F.absl(0xA11200))              # ... and let it run
    delay("z_run", 4000)
    m.move("w", F.imm(0x0100), F.absl(0xA11100))
    m.label("z_hold2")
    m.btst(0, F.absl(0xA11100))
    m.bcc("ne", "z_hold2")
    m.move("b", F.absl(0xA00000 + Z80_SUM_AT), F.absl(SOUND_SUM))
    m.move("w", F.imm(0x0000), F.absl(0xA11100))


def main_decoding_module(key=0x5A):
    plain = module_bytes(MAIN_DEST, MAIN_MARK, 0xA001, 24, PRODUCED_LEN, 52)
    m = F.Asm(WORD_RAM_MAIN)
    m.move("l", F.imm(WORD_RAM_MAIN + DECODE_AT), F.a(0))
    m.move("l", F.imm(MAIN_DEST), F.a(1))
    m.move("w", F.imm(PRODUCED_LEN - 1), F.d(1))
    m.label("x")
    m.move("b", ("inc", 0), F.d(2))
    m.immop("eor", "b", key, F.d(2))
    m.move("b", F.d(2), ("inc", 1))
    m.dbra(1, "x")
    m.jsr(F.absl(MAIN_DEST))
    m.rts()
    code = m.assemble()
    rng = random.Random(53)
    body = bytearray(code + bytes(rng.randrange(1, 256) for _ in range(4096 - len(code))))
    body[DECODE_AT:DECODE_AT + PRODUCED_LEN] = bytes(b ^ key for b in plain)
    return bytes(body)


class Sub:
    """The sub program: vectors at 0, the entry at $100, then the case's steps."""

    def __init__(self):
        self.s = F.Asm(0)
        self.s.lw(SUB_SSP)
        self.s.lw(SUB_ENTRY)
        while self.s.pc < SUB_ENTRY:
            self.s.w(0)
        s = self.s
        s.move("w", F.imm(0xC0DE), F.absl(GA_SUB + 0x20))
        s.move("b", F.imm(0x01), F.absl(GA_SUB + 0x0F))
        F.wait_flag(s, GA_SUB + 0x0E, 1, "w_go")
        s.label("w_own")
        s.btst(0, F.absl(GA_SUB + 0x03))
        s.bcc("ne", "w_own")
        self.n = 0
        self.cdc_ready = False

    def cdc_write(self, reg, value):
        self.s.move("b", F.imm(reg), F.absl(GA_SUB + 0x05))
        self.s.move("b", F.imm(value), F.absl(GA_SUB + 0x07))

    def load(self, first_lba, count, dest):
        """Read `count` consecutive blocks from `first_lba` through the CDD/CDC, DMA'd to sub Word RAM offset `dest` (bytes, a multiple of 8)."""
        s = self.s
        p = "L%d_" % self.n
        self.n += 1
        if not self.cdc_ready:
            self.cdc_write(0x0F, 0x00)
            self.cdc_write(0x01, 0x02)
            self.cdc_write(0x0A, 0x84)
            s.move("b", F.imm(0x00), F.absl(GA_SUB + 0x07))
            self.cdc_ready = True
        play, _ = F.cdd_words(3, first_lba)
        for i, word in enumerate(play):
            s.move("w", F.imm(word), F.absl(GA_SUB + 0x42 + 2 * i))
        s.lea(F.absl(GA_SUB + 0x20), 2)
        for k in range(count):
            msf = first_lba + k + 150
            want = [(F.bcd(msf // 75 // 60) << 8) | F.bcd(msf // 75 % 60), (F.bcd(msf % 75) << 8) | 0x01]
            s.label(p + "valid%d" % k)
            s.move("b", F.imm(0x0F), F.absl(GA_SUB + 0x05))
            s.move("b", F.absl(GA_SUB + 0x07), F.d(0))
            s.btst(7, F.d(0))
            s.bcc("ne", p + "valid%d" % k)
            s.move("b", F.imm(0x04), F.absl(GA_SUB + 0x05))
            for reg in (0, 5):
                s.move("b", F.absl(GA_SUB + 0x07), F.d(reg))
                s.lsl_w(8, reg)
                s.move("b", F.absl(GA_SUB + 0x07), F.d(reg))
            s.immop("cmp", "w", want[0], F.d(0))
            s.bcc("ne", p + "valid%d" % k)
            s.immop("cmp", "w", want[1], F.d(5))
            s.bcc("ne", p + "valid%d" % k)
            s.moveq(0, 1)
            s.move("b", F.absl(GA_SUB + 0x07), F.d(1))
            s.moveq(0, 2)
            s.move("b", F.absl(GA_SUB + 0x07), F.d(2))
            s.lsl_w(8, 2)
            s.alu("or", "w", F.d(1), 2)
            s.quick("add", "w", 4, F.d(2))
            s.move("b", F.imm(7), F.absl(GA_SUB + 0x04))
            s.move("w", F.imm((dest + k * 2048) >> 3), F.absl(GA_SUB + 0x0A))
            s.move("b", F.imm(0x02), F.absl(GA_SUB + 0x05))
            s.move("b", F.imm(0xFF), F.absl(GA_SUB + 0x07))
            s.move("b", F.imm(0x07), F.absl(GA_SUB + 0x07))
            s.move("b", F.d(2), F.absl(GA_SUB + 0x07))
            s.move("w", F.d(2), F.d(3))
            s.lsr_w(8, 3)
            s.move("b", F.d(3), F.absl(GA_SUB + 0x07))
            s.move("b", F.imm(0x00), F.absl(GA_SUB + 0x07))
            s.label(p + "edt%d" % k)
            s.btst(7, F.absl(GA_SUB + 0x04))
            s.bcc("eq", p + "edt%d" % k)

    def run(self, address):
        self.s.jsr(F.absl(address))

    def flip(self, address, value):
        self.s.move("b", F.imm(value), F.absl(address))

    def decode(self, address, length, key):
        s = self.s
        p = "D%d_" % self.n
        self.n += 1
        s.move("l", F.imm(address), F.a(0))
        s.move("w", F.imm(length - 1), F.d(1))
        s.label(p + "x")
        s.move("b", ("ind", 0), F.d(2))
        s.immop("eor", "b", key, F.d(2))
        s.move("b", F.d(2), ("inc", 0))
        s.dbra(1, p + "x")

    def decode_to(self, source, destination, length, key, op="eor", volatile=False, key_from_backup=False):
        """SEG-111: decode `length` bytes from `source` into `destination` with a byte loop (move.b (A0)+,D2 / op / move.b D2,(A1)+): the store is a computed value, not a copy."""
        s = self.s
        p = "T%d_" % self.n
        self.n += 1
        s.move("l", F.imm(source), F.a(0))
        s.move("l", F.imm(destination), F.a(1))
        s.move("w", F.imm(length - 1), F.d(1))
        if key_from_backup:
            s.move("b", F.absl(0xE0001), F.d(3))            # SEG-111: the key is machine input (internal backup RAM cell 0), read once before the loop
        s.label(p + "x")
        s.move("b", ("inc", 0), F.d(2))
        if key_from_backup:
            s.eor("b", 3, F.d(2))
        elif volatile:
            s.move("b", F.absl(GA_SUB + 0x0F), F.d(3))      # a device register read inside the production window
            s.eor("b", 3, F.d(2))
        else:
            s.immop(op, "b", key, F.d(2))
        s.move("b", F.d(2), ("inc", 1))
        s.dbra(1, p + "x")

    def generate(self, address, words):
        for i, word in enumerate(words):
            self.s.move("w", F.imm(word), F.absl(address + 2 * i))

    def copy_blob(self, source, destination, length):
        s = self.s
        p = "C%d_" % self.n
        self.n += 1
        s.move("l", F.imm(source), F.a(0))
        s.move("l", F.imm(destination), F.a(1))
        s.move("w", F.imm(length // 2 - 1), F.d(1))
        s.label(p + "c")
        s.move("w", ("inc", 0), ("inc", 1))
        s.dbra(1, p + "c")

    def finish(self):
        s = self.s
        s.move("b", F.imm(0x01), F.absl(GA_SUB + 0x03))   # RET = 1: Word RAM back to main
        s.move("b", F.imm(0x02), F.absl(GA_SUB + 0x0F))
        s.stop(0x2700)
        return s.assemble()


def static_ip(kind, key=0x5A):
    """SEG-112: the disc's IP (assembled at main Work RAM $FF0000): a counted loop copies or transforms a fragment of the IP itself into main Work RAM and calls it."""
    frag = F.Asm(MAIN_DEST)
    frag.move("w", F.imm(0xA001), F.absl(MAIN_MARK))
    for _ in range(7):
        frag.nop()
    frag.rts()
    fragment = frag.assemble()
    stored = bytes(fragment)
    if kind == "static_xor":
        stored = bytes(b ^ key for b in fragment)
    elif kind == "static_add":
        stored = bytes((b - key) & 0xFF for b in fragment)
    elif kind == "static_sub":
        stored = bytes((b + key) & 0xFF for b in fragment)
    a = F.Asm(0xFF0000)
    a.move("l", F.imm(0xFF0000 + IP_FRAG_AT), F.a(0))
    a.move("l", F.imm(MAIN_DEST), F.a(1))
    a.move("w", F.imm(len(fragment) - 1), F.d(0))
    a.label("cp")
    if kind == "static_copy":
        a.move("b", ("inc", 0), ("inc", 1))
    else:
        a.move("b", ("inc", 0), F.d(2))
        a.immop({"static_xor": "eor", "static_add": "add", "static_sub": "sub"}[kind], "b", key, F.d(2))
        a.move("b", F.d(2), ("inc", 1))
    a.dbra(0, "cp")
    a.jsr(F.absl(MAIN_DEST))
    a.rts()
    code = a.assemble()
    assert len(code) < IP_FRAG_AT, len(code)
    ip = code + bytes(IP_FRAG_AT - len(code)) + stored
    return ip, fragment


def main_program(sub_len, run_word_ram=False, ip_len=0, sound=False):
    m = F.Asm(MAIN)
    m.move("l", F.imm(SUB_SRC), F.a(0))
    m.move("l", F.imm(WINDOW), F.a(1))
    m.move("w", F.imm(sub_len // 2 - 1), F.d(0))
    m.label("copy_sub")
    m.move("w", ("inc", 0), ("inc", 1))
    m.dbra(0, "copy_sub")
    m.move("b", F.imm(0x01), F.absl(GA + 0x01))          # SRES = 1, SBRQ = 0: the sub's runnable epoch
    F.wait_flag(m, GA + 0x0F, 0x01, "w_ready")
    m.move("b", F.imm(0x02), F.absl(GA + 0x03))          # DMNA: Word RAM to the sub
    m.move("b", F.imm(0x01), F.absl(GA + 0x0E))          # go
    F.wait_flag(m, GA + 0x0F, 0x02, "w_done")
    if ip_len:                                         # SEG-112: the fixture BIOS plays the boot ROM: the IP is copied to Work RAM $FF0000 and called
        m.move("l", F.imm(IP_ROM), F.a(0))
        m.move("l", F.imm(0xFF0000), F.a(1))
        m.move("w", F.imm(ip_len // 2 - 1), F.d(0))
        m.label("copy_ip")
        m.move("w", ("inc", 0), ("inc", 1))
        m.dbra(0, "copy_ip")
        m.jsr(F.absl(0xFF0000))
    if run_word_ram:
        m.jsr(F.absl(WORD_RAM_MAIN))                 # SEG-111: the module the sub loaded runs on the main processor
    if sound:
        z80_sound(m)
    for i in range(3):
        m.move("w", F.absl(GA + 0x24 + 2 * i), F.absl(RESULT + 0x10 + 2 * i))
    m.move("b", F.imm(0xA5), F.absl(RESULT + 0xFF))
    m.stop(0x2700)
    code = m.assemble()
    assert MAIN + len(code) <= FAULT, hex(MAIN + len(code))
    return code


def plan(case):
    """(sub steps builder, disc blocks {lba: bytes}, expected ground truth for the tests) of one case. Ground truth is never an input of a build."""
    blocks = {}
    truth = {"extents": [], "markers": []}

    def put(lba, data):
        assert len(data) % 2048 == 0
        for k in range(len(data) // 2048):
            blocks[lba + k] = data[2048 * k:2048 * (k + 1)]

    sub = Sub()
    base = WORD_RAM_SUB
    L = FIRST_MODULE_LBA
    if case == "direct":
        data = module_bytes(base, MARK, 0xA001, 24, 4096, 1)
        put(L, data)
        sub.load(L, 2, 0)
        sub.run(base)
        truth["extents"].append({"processor": "sub", "offset": L * 2048, "base": base, "length": 4096})
        truth["markers"] = [0xA001, 0, 0]
    elif case == "siblings":
        p = module_bytes(base, MARK, 0xA001, 24, 4096, 2)
        q = bytearray(module_bytes(base + 0x1000, MARK2, 0xB002, 24, 4096, 2))
        q[1500:] = bytes(random.Random(99).randrange(256) for _ in range(len(q) - 1500))   # Q shares P's first 1,500 bytes (filler) and then differs
        # same filler stream: Q's code differs from P's (other base and marker), so make the shared prefix real: copy P's bytes 0..1499 into Q after Q's own code
        q[:1500] = bytes(q[:96]) + p[96:1500]
        put(L, p + bytes(q))
        sub.load(L, 4, 0)
        sub.run(base + 0x1000)
        truth["extents"].append({"processor": "sub", "offset": L * 2048, "base": base, "length": 8192})
        truth["markers"] = [0, 0xB002, 0]
    elif case == "duplicates":
        data = module_bytes(base, MARK, 0xA001, 24, 4096, 3)
        put(L, data)
        put(L + 6, data)
        sub.load(L, 2, 0)
        sub.load(L + 6, 2, 0x20000)
        sub.run(base)
        truth["markers"] = [0xA001, 0, 0]
    elif case == "overlay":
        m1 = module_bytes(base, MARK, 0xA001, 24, 4096, 4)
        m2 = module_bytes(base, MARK2, 0xB002, 40, 4096, 5)
        put(L, m1)
        put(L + 8, m2)
        sub.load(L, 2, 0)
        sub.run(base)
        sub.load(L + 8, 2, 0)
        sub.run(base)
        truth["extents"] = [{"processor": "sub", "offset": L * 2048, "base": base, "length": 4096},
                            {"processor": "sub", "offset": (L + 8) * 2048, "base": base, "length": 4096}]
        truth["markers"] = [0xA001, 0xB002, 0]
    elif case == "late_flip":
        data = module_bytes(base, MARK, 0xA001, 120, 4096, 6)
        put(L, data)
        sub.load(L, 2, 0)
        sub.flip(base + 8 + 2 * 100, 0x5A)       # inside the 101st NOP (an instruction the pass reaches later), far from the first 32 bytes
        sub.run(base)
        truth["markers"] = [0xA001, 0, 0]
        truth["flip_offset"] = 8 + 2 * 100
    elif case == "generated":
        put(L, bytes(random.Random(7).randrange(256) for _ in range(4096)))
        sub.load(L, 2, 0)          # the ledger is not empty: something was read, none of it is the generated code
        words = []
        for i in range(24):
            words += [0x303C, 0x1000 + 0x111 * i]      # move.w #imm,d0
        words += [0x33FC, 0xA001, (MARK >> 16) & 0xFFFF, MARK & 0xFFFF, 0x4E75]
        sub.generate(0x030000, words)
        sub.run(0x030000)
        truth["markers"] = [0xA001, 0, 0]
    elif case == "transformed":
        data = module_bytes(base, MARK, 0xA001, 24, 4096, 8)
        put(L, bytes(b ^ 0x5A for b in data))
        sub.load(L, 2, 0)
        sub.decode(base, 4096, 0x5A)
        sub.run(base)
        truth["markers"] = [0xA001, 0, 0]
    elif case == "undelivered":
        data = module_bytes(0x030000, MARK, 0xA001, 24, 2048, 9)
        put(L + 10, data)                         # on the disc, never read
        put(L, bytes(random.Random(11).randrange(256) for _ in range(2048)))
        sub.load(L, 1, 0)                         # something else is read
        truth["blob"] = data
        sub.copy_blob(BLOB_AT, 0x030000, 2048)    # the blob rides in the sub image at a fixed place
        sub.run(0x030000)
        truth["markers"] = [0xA001, 0, 0]
    elif case.startswith("decoded") or case == "jump_unwritten":
        size = 8192 if case == "decoded_large" else 2048
        data = module_bytes(RELOC_DEST, MARK, 0xA001, 24, size, 31)
        op = "add" if case == "decoded_add" else "eor"
        key = 0x01 if case == "decoded_volatile" else 0x5A if op == "eor" else 0x11
        count = size if case == "decoded_large" else PRODUCED_LEN
        enc = bytearray(data)
        for i in range(count):
            enc[i] = (data[i] ^ key) & 0xFF if op == "eor" else (data[i] - key) & 0xFF
        if case == "decoded_corrupt":
            enc[PRODUCED_LEN // 2] ^= 0x04                    # flipped on the disc
        put(L, bytes(enc))
        sub.load(L, size // 2048, 0)
        if case == "jump_unwritten":
            sub.run(0x040000)
        else:
            sub.decode_to(WORD_RAM_SUB, RELOC_DEST, 32 if case == "decoded_partial" else count, key, op, volatile=case == "decoded_volatile", key_from_backup=case == "decoded_input")
            if case == "decoded_patched":
                sub.flip(RELOC_DEST + 3, 0x02)               # the marker's immediate low byte: 0xA001 -> 0xA002, after the decode
            sub.run(RELOC_DEST)
        truth["extents"] = []
        truth["produced"] = {"processor": "sub", "base": RELOC_DEST, "length": 32 if case == "decoded_partial" else count, "plain": data[:count].hex()}
        truth["backup_ram_key"] = 0x5A if case == "decoded_input" else None
        truth["markers"] = [0 if case in ("decoded_patched", "jump_unwritten", "decoded_volatile", "decoded_large") else 0xA001, 0, 0]
    elif case.startswith("static_"):
        ip, fragment = static_ip(case)
        sub.load(0, 1, 0x20000)                      # delivers sector 0 (the IP) so that the observed fallback has delivery evidence
        truth["ip"] = ip
        truth["extents"] = []
        truth["relocation"] = {"processor": "main", "offset": 0x200 + IP_FRAG_AT, "base": MAIN_DEST, "length": len(fragment)}
        truth["static_fragment"] = fragment.hex()
        truth["markers"] = [0, 0, 0]
        truth["main_marker"] = 0xA001
    elif case in ("main_patch", "main_file", "main_bigfile", "main_twin"):
        module = main_patch_module()
        sub_module = module_bytes(base + 0x2000, MARK, 0xA001, 24, 2048, 54)
        data = bytes([PATCH_DATA_WORD >> 8, PATCH_DATA_WORD & 0xFF]) + bytes(random.Random(55).randrange(256) for _ in range(2046))
        put(L, module)
        put(PATCH_SUB_LBA, sub_module)
        put(PATCH_DATA_LBA, data)
        sub.load(L, 2, 0)
        sub.load(PATCH_DATA_LBA, 1, 0x4000)
        sub.load(PATCH_SUB_LBA, 1, 0x2000)
        sub.run(base + 0x2000)
        truth["extents"] = [{"processor": "main", "offset": L * 2048, "base": WORD_RAM_MAIN, "length": 4096},
                            {"processor": "sub", "offset": PATCH_SUB_LBA * 2048, "base": base + 0x2000, "length": 2048}]
        truth["patch"] = {"module_offset": L * 2048, "sled_at": PATCH_SLED_AT, "free_at": PATCH_FREE_AT, "free_len": PATCH_FREE_LEN, "main_base": WORD_RAM_MAIN,
                          "sub_offset": PATCH_SUB_LBA * 2048, "sub_base": base + 0x2000, "data_offset": PATCH_DATA_LBA * 2048, "data_word": PATCH_DATA_WORD, "main_mark": MAIN_MARK}
        truth["markers"] = [0xA001, 0, 0]
        truth["main_marker"] = 0xA001
        if case == "main_file":   # SEG-148-T015: the same program on a disc with an ISO9660 volume naming the main module
            blocks.update(iso_sectors({"STAGE.BIN;1": (L, len(module))}))
        elif case == "main_twin":
            put(TWIN_LBA, module)
            blocks.update(iso_sectors({"COPY.BIN;1": (TWIN_LBA, len(module)), "STAGE.BIN;1": (L, len(module))}))
        elif case == "main_bigfile":
            truth["track1_sectors"] = BIG_FILE_SECTORS
            blocks.update(iso_sectors({"STAGE.BIN;1": (L, BIG_FILE_BYTES)}, BIG_FILE_SECTORS))
    elif case == "mod_game":
        data = bytes([GAME_STEP_VALUE >> 8, GAME_STEP_VALUE & 0xFF]) + bytes(random.Random(58).randrange(256) for _ in range(2046))
        put(L, game_module())
        put(PATCH_DATA_LBA, data)
        sub.load(L, 2, 0)
        sub.load(PATCH_DATA_LBA, 1, 0x4000)
        truth["extents"] = [{"processor": "main", "offset": L * 2048, "base": WORD_RAM_MAIN, "length": 4096}]
        truth["game"] = {"step_offset": PATCH_DATA_LBA * 2048, "step": GAME_STEP_VALUE, "length": GAME_LENGTH, "frames_cell": GAME_FRAMES & 0xFFFF, "position_cell": GAME_POSITION & 0xFFFF,
                         "speed_cell": GAME_SPEED & 0xFFFF, "seen_cell": GAME_SEEN & 0xFFFF, "step_cell": GAME_STEP & 0xFFFF, "score_cell": GAME_SCORE & 0xFFFF}
        truth["markers"] = [0, 0, 0]
        truth["main_marker"] = 0xA001
    elif case in ("mod_widescreen", "mod_widescreen_hud", "mod_launcher_hud"):
        put(L, widescreen_module(hud={"mod_widescreen_hud": "viewer", "mod_launcher_hud": "launcher"}.get(case)))
        sub.load(L, 2, 0)
        truth["extents"] = [{"processor": "main", "offset": L * 2048, "base": WORD_RAM_MAIN, "length": 4096}]
        truth["widescreen"] = {"cram": {str(k): v for k, v in WIDESCREEN_CRAM.items()}, "width": 320, "height": 224, "frames_cell": GAME_FRAMES & 0xFFFF, "length": GAME_LENGTH,
                               "hud_sprite": {"mod_widescreen_hud": list(WIDESCREEN_HUD_SPRITE), "mod_launcher_hud": list(WIDESCREEN_HUD)}.get(case)}
        truth["markers"] = [0, 0, 0]
        truth["main_marker"] = 0xA001
    elif case == "mod_audio":
        put(L, audio_game_module())
        sub.load(L, 2, 0)
        truth["extents"] = [{"processor": "main", "offset": L * 2048, "base": WORD_RAM_MAIN, "length": 4096}]
        truth["sound_driver"] = {"sfx_cell": SOUND_SFX & 0xFFFF, "music_cell": SOUND_MUSIC & 0xFFFF, "accepted_cell": SOUND_ACCEPTED & 0xFFFF, "length": GAME_LENGTH}
        truth["markers"] = [0, 0, 0]
        truth["main_marker"] = 0xA001
    elif case == "sound_banks":
        bank, table = pcm_bank(), z80_table()
        sub_module = module_bytes(base + 0x2000, MARK, 0xA001, 24, 2048, 54)
        put(PATCH_SUB_LBA, sub_module)
        put(PCM_BANK_LBA, bank)
        put(Z80_TABLE_LBA, table + bytes(random.Random(61).randrange(256) for _ in range(2048 - len(table))))
        sub.load(PCM_BANK_LBA, 1, 0x0000)
        sub.load(Z80_TABLE_LBA, 1, 0x4000)
        sub.load(PATCH_SUB_LBA, 1, 0x2000)
        sub.run(base + 0x2000)
        pcm_from_word_ram(sub, base)
        truth["extents"] = [{"processor": "sub", "offset": PATCH_SUB_LBA * 2048, "base": base + 0x2000, "length": 2048}]
        truth["sound"] = {"bank_offset": PCM_BANK_LBA * 2048, "bank_length": PCM_BANK_BYTES, "table_offset": Z80_TABLE_LBA * 2048, "table_length": Z80_TABLE_LEN, "sum_address": SOUND_SUM,
                          "sub_offset": PATCH_SUB_LBA * 2048, "sub_base": base + 0x2000}
        truth["markers"] = [0xA001, 0, 0]
    elif case == "main_decoded":
        put(L, main_decoding_module())
        sub.load(L, 2, 0)
        truth["extents"] = [{"processor": "main", "offset": L * 2048, "base": WORD_RAM_MAIN, "length": 4096}]
        truth["patch"] = {"module_offset": L * 2048, "decode_at": DECODE_AT, "main_base": WORD_RAM_MAIN, "produced_base": MAIN_DEST, "produced_len": PRODUCED_LEN}
        truth["markers"] = [0, 0, 0]
        truth["main_marker"] = 0xA001
    elif case == "relocated_main":
        data, fragment = relocating_module(WORD_RAM_MAIN, 21, dest=MAIN_DEST, mark=MAIN_MARK)
        put(L, data)
        sub.load(L, 2, 0)                            # loaded into Word RAM by the sub; the main processor runs it
        truth["extents"].append({"processor": "main", "offset": L * 2048, "base": WORD_RAM_MAIN, "length": 4096})
        truth["relocation"] = {"processor": "main", "offset": L * 2048 + RELOC_AT, "base": MAIN_DEST, "length": RELOC_LEN}
        truth["markers"] = [0, 0, 0]
        truth["main_marker"] = 0xA001
    elif case.startswith("relocated"):
        data, fragment = relocating_module(base, 21, copy_len=16 if case == "relocated_short" else RELOC_LEN, patch=case == "relocated_patched", duplicate=case == "relocated_duplicate", staged=case == "relocated_staged")
        put(L, data)
        sub.load(L, 2, 0)
        sub.run(base)
        truth["extents"].append({"processor": "sub", "offset": L * 2048, "base": base, "length": 4096})
        truth["relocation"] = {"processor": "sub", "offset": L * 2048 + RELOC_AT, "base": RELOC_DEST, "length": 16 if case == "relocated_short" else RELOC_LEN}
        truth["markers"] = [0 if case == "relocated_patched" else 0xA001, 0, 0]   # the short copy still runs its first move before it leaves the admitted bytes
    else:
        raise SystemExit("unknown case " + case)
    return sub, blocks, truth


def iso_sectors(files, sectors=TRACK1_SECTORS):
    """A minimal ISO9660 volume (PVD 16, terminator 17, a flat root 18) naming `files` ({identifier: (lba, size)}). The program never reads it; the file-first build does (case `main_file`)."""
    pvd = bytearray(2048)
    pvd[0], pvd[1:6], pvd[6] = 1, b"CD001", 1
    pvd[8:40] = b"SEGARECOMP".ljust(32)
    pvd[40:72] = b"SEGARECOMP_LOADERFIX".ljust(32)
    pvd[80:88] = F.iso_both32(sectors)
    pvd[120:124] = F.iso_both16(1)
    pvd[124:128] = F.iso_both16(1)
    pvd[128:132] = F.iso_both16(2048)
    pvd[156:190] = F.iso_record(b"\x00", 18, 2048, directory=True)
    pvd[190:318] = b" " * 128
    pvd[881] = 1
    term = bytearray(2048)
    term[0], term[1:6], term[6] = 255, b"CD001", 1
    root = bytearray()
    root += F.iso_record(b"\x00", 18, 2048, directory=True)
    root += F.iso_record(b"\x01", 18, 2048, directory=True)
    for name, (lba, size) in files.items():
        root += F.iso_record(name.encode(), lba, size)
    assert len(root) <= 2048
    return {16: bytes(pvd), 17: bytes(term), 18: bytes(root.ljust(2048, b"\x00"))}


def build_disc(out, blocks, ip=bytes(64), sectors=TRACK1_SECTORS):
    area, _ = F.system_area(ip, bytes(64), "LOADERFIX")
    users = []
    rng = random.Random(0x7003)
    for lba in range(sectors):
        if lba < 16:
            users.append(area[lba * 2048:(lba + 1) * 2048])
        elif lba in blocks:
            users.append(blocks[lba])
        else:
            users.append(bytes(rng.randrange(256) for _ in range(2048)))
    out.mkdir(parents=True, exist_ok=True)
    (out / "track01.bin").write_bytes(b"".join(users))
    (out / "disc.cue").write_text('FILE "track01.bin" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n', newline="\n")


def build(case, out):
    sub, blocks, truth = plan(case)
    blob = truth.pop("blob", None)
    ip = truth.pop("ip", None)
    code = sub.finish()
    if blob is not None:                            # the undelivered case: the blob rides in the sub image at BLOB_AT
        assert len(code) <= BLOB_AT, hex(len(code))
        code = code.ljust(BLOB_AT, b"\0") + blob
    sub_len = (len(code) + 1) & ~1
    rom = bytearray(ROM_SIZE)
    struct.pack_into(">II", rom, 0, 0x00FFFE00, MAIN)
    for v in range(2, 64):
        struct.pack_into(">I", rom, 4 * v, FAULT)
    rom[0x100:0x120] = b"SEGA BIOS-IMAGE LOADER FIXTURE  "
    main = main_program(sub_len, run_word_ram=case in ("relocated_main", "main_file", "main_bigfile", "main_twin", "main_patch", "main_decoded", "mod_game", "mod_audio", "mod_widescreen", "mod_widescreen_hud", "mod_launcher_hud"), ip_len=len(ip) if ip else 0, sound=case == "sound_banks")
    rom[MAIN:MAIN + len(main)] = main
    fault = F.Asm(FAULT)
    fault.move("w", F.imm(0xDEAD), F.absl(RESULT + 0xF0))
    fault.stop(0x2700)
    rom[FAULT:FAULT + len(fault.assemble())] = fault.assemble()
    assert SUB_SRC + sub_len <= ROM_SIZE, hex(SUB_SRC + sub_len)
    rom[SUB_SRC:SUB_SRC + len(code)] = code
    if case == "sound_banks":
        assert SUB_SRC + sub_len <= Z80_DRIVER_ROM
        rom[Z80_DRIVER_ROM:Z80_DRIVER_ROM + len(Z80_DRIVER)] = Z80_DRIVER
    out.mkdir(parents=True, exist_ok=True)
    if ip:
        assert IP_ROM + len(ip) <= ROM_SIZE and SUB_SRC + sub_len <= IP_ROM
        rom[IP_ROM:IP_ROM + len(ip)] = ip
    (out / "bios.bin").write_bytes(bytes(rom))
    sectors = truth.get("track1_sectors", TRACK1_SECTORS)
    build_disc(out / "disc", blocks, ip or bytes(64), sectors)
    truth.update({"case": case, "rom_sha256": hashlib.sha256(bytes(rom)).hexdigest(), "sub_length": sub_len, "track1_sectors": sectors})
    (out / "expected.json").write_text(json.dumps(truth, indent=1, sort_keys=True) + "\n")
    return truth


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("command", choices=["build"])
    parser.add_argument("--case", choices=CASES, required=True)
    parser.add_argument("--out", type=pathlib.Path, required=True)
    args = parser.parse_args(argv)
    print(json.dumps(build(args.case, args.out), sort_keys=True))
    return 0


if __name__ == "__main__":
    sys.exit(main())
