#!/usr/bin/env python3
"""SEG-153-T044 (ADR 0339/0340): finite instruction-word variants of an immutable-copy alias, through the ACTUAL product decoder, lifter and
emitter on project-authored synthetic Genesis images (no commercial data).

A ROM routine is copied to work RAM and contains constant `MOVE.W #imm,(xxx).L` stores into one of its own instruction words, swapping the
word between two same-length encodings (`MOVE.L D2,(A6)+` and `AND.L D2,(A6)+`). The build admits exactly the copied encoding and the stored
alternates; each encoding gets its own complete body from the one existing lowering; every other live value is refused with the existing typed
stop. Fixtures:

V  admitted encodings: both run with their own semantics (result memory, A6 auto-increment, N/Z/V/C, X preserved) and their own product
   timing (equal to the same instruction as ROM-resident code); the architectural successor is unchanged (advance only).
U  refusal: a third value, an unrelated instruction word and a never-copied word stop with the existing typed stop, nothing committed.
G  the guard of every non-variant instruction of the alias is the unchanged exact-byte guard (a tampered bit of the setup
   instructions fails closed before any effect).
N  negatives: a store whose value comes from a register proves nothing; an alternate of a different length, a control-flow alternate
   (RTS, JSR (A0)) and a store outside the alias admit no variant; more than the bounded number of alternates admits
   none (exactly the bound admits all); a data table that merely contains the alternate word is not evidence.
I  independent aliases: two aliases of the same routine at different bases each derive their own variant word.
D  deterministic emission, no run-time decoding in the generated program, strict C11 compile with -Werror.
"""
import re
import hashlib
import pathlib
import struct
import subprocess
import sys
import tempfile

BASE_A, BASE_B = 0x00FF2000, 0x00FF4000
SRC_A, SRC_B = 0x1000, 0x1200
MOVE_L, AND_L, OR_L, EOR_L, ADD_L, SUB_L = 0x2CC2, 0xC59E, 0x859E, 0xB59E, 0xD59E, 0x959E     # <op>.L D2,(A6)+ (EOR: EOR.L D2,(A6)+)
ROM_MOVE, ROM_AND = 0x600, 0x700                                                          # the same instructions as ordinary ROM code


def words(rom, at, *values):
    for value in values:
        rom[at:at + 2] = struct.pack(">H", value)
        at += 2
    return at


def routine(base, stores, varying=MOVE_L, trailer=(0x4E71, 0x4E75), extra_words=()):
    """The copied routine: MOVE.L #$F0F0F0F0,D2 ; LEA $FF3000.L,A6 ; stores ; <varying word> ; NOP ; RTS. Returns (bytes, offset of the varying word)."""
    code = [0x243C, 0xF0F0, 0xF0F0, 0x4DF9, 0x00FF, 0x3000]
    word_offset = 2 * len(code) + 10 * len(stores)
    for store in stores:
        if store == "reg":                                              # MOVE.W D4,($xxxx).L ; NOP NOP: the stored value is not a constant
            code += [0x33C4, 0x00FF, (base + word_offset) & 0xFFFF, 0x4E71, 0x4E71]
        elif isinstance(store, tuple):                                  # (immediate, destination): a constant store elsewhere
            code += [0x33FC, store[0], 0x00FF, store[1] & 0xFFFF, 0x4E71]
        else:
            code += [0x33FC, store, 0x00FF, (base + word_offset) & 0xFFFF, 0x4E71]
    code += [varying] + list(extra_words) + list(trailer)
    data = b"".join(struct.pack(">H", w) for w in code)
    return data, word_offset


def image(routines, extra=None):
    rom = bytearray(0x4000)
    rom[0:4] = struct.pack(">I", 0x00FFFE00)
    rom[4:8] = struct.pack(">I", 0x200)
    rom[0x100:0x110] = b"SEGA GENESIS    "
    words(rom, 0x200, 0x207C, 0x0000, 0x0200, 0x4ED0)                    # MOVEA.L #$200,A0 ; JMP (A0): a generated C4 mainline (discovery root)
    words(rom, ROM_MOVE, MOVE_L, 0x4E71)                                # the reference instructions as ordinary ROM code
    words(rom, ROM_AND, AND_L, 0x4E71)
    for source, data in routines:
        rom[source:source + len(data)] = data
    for at, data in (extra or {}).items():
        rom[at:at + len(data)] = data
    return bytes(rom)


def emit(cli, work, name, rom, aliases):
    path = work / f"{name}.bin"
    path.write_bytes(rom)
    sha = hashlib.sha256(rom).hexdigest()
    command = [cli, "emit-general-startup-bridge-c", "--rom", str(path), "--reset-entry", "--rom-sha256", sha, "--immutable-rom-aot"]
    for execution, source, length in aliases:
        command += ["--immutable-copy-alias", f"{execution:08X}:{source:08X}:{length:08X}"]
    return subprocess.run(command, text=True, capture_output=True, timeout=240)


def has_entry(text, address):
    return f"genesis_aot_{address:08X}(GenesisRuntime *runtime)" in text


def entry_body(text, address):
    body = text.split(f"genesis_aot_{address:08X}(GenesisRuntime *runtime)")[1]
    return body.split("\nstatic GenesisControlTransfer genesis_aot_")[0].split("\nGenesisControlTransfer genesis_aot_")[0]


def exact_guard_only(text, address):
    """The unchanged ADR 0049 guard: a mismatch test of the instruction's own bytes, and no variant selection."""
    body = entry_body(text, address)
    return "runtime->work_ram[UINT32_C(" in body and "] != UINT8_C(" in body and "] == UINT8_C(" not in body


def alias_entry_count(text, address):
    """Number of complete bodies (retirements) inside one entry function: one per admitted encoding."""
    if not has_entry(text, address):
        return 0
    body = text.split(f"genesis_aot_{address:08X}(GenesisRuntime *runtime)")[1]
    body = body.split("\nstatic GenesisControlTransfer genesis_aot_")[0].split("\nGenesisControlTransfer genesis_aot_")[0]
    return len(re.findall(r"genesis_runtime_retire_(?:m68k_instruction|and_continue)\(", body))


HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "runtime.h"
#define main generated_bridge_main
#include "generated.c"
#undef main

#define BASE UINT32_C(@BASE@)
#define WORD UINT32_C(@WORD@)            /* execution address of the varying word */
#define SRCLEN @LEN@
static const uint8_t routine_bytes[SRCLEN] = { @BYTES@ };

static GenesisRuntime fresh(uint32_t pc, uint16_t live_word) {
  GenesisRuntime r = {0};
  r.pc = pc; r.a[7] = UINT32_C(0x00FFFE00); r.sr = UINT16_C(0x2710);              /* supervisor, X set */
  memcpy(&r.work_ram[BASE - UINT32_C(0x00FF0000)], routine_bytes, SRCLEN);
  r.work_ram[WORD - UINT32_C(0x00FF0000)] = (uint8_t)(live_word >> 8);
  r.work_ram[WORD - UINT32_C(0x00FF0000) + 1U] = (uint8_t)live_word;
  /* the state the varying instruction operates on */
  r.d[2] = UINT32_C(0xF0F0F0F0); r.a[6] = UINT32_C(0x00FF3000);
  r.work_ram[0x3000] = 0x0F; r.work_ram[0x3001] = 0xF0; r.work_ram[0x3002] = 0x0F; r.work_ram[0x3003] = 0xF0;     /* destination long $0FF00FF0 */
  return r;
}
static uint32_t dest_long(const GenesisRuntime *r) {
  return ((uint32_t)r->work_ram[0x3000] << 24) | ((uint32_t)r->work_ram[0x3001] << 16) | ((uint32_t)r->work_ram[0x3002] << 8) | r->work_ram[0x3003];
}
static void assert_untouched(const GenesisRuntime *r, const GenesisRuntime *before) {
  assert(r->pc == before->pc && r->sr == before->sr && memcmp(r->d, before->d, sizeof r->d) == 0 && memcmp(r->a, before->a, sizeof r->a) == 0);
  assert(r->scheduler.master_ticks == before->scheduler.master_ticks);
  assert(memcmp(r->work_ram, before->work_ram, sizeof r->work_ram) == 0);
}
static uint64_t rom_ticks(uint32_t pc) {
  GenesisRuntime r = fresh(pc, @MOVE@); GenesisRuntime b = r;
  GenesisControlTransfer t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == pc + 2U);
  return r.scheduler.master_ticks - b.scheduler.master_ticks;
}

int main(void) {
  GenesisRuntime r, before; GenesisControlTransfer t;
  const uint64_t move_ticks = rom_ticks(UINT32_C(@ROM_MOVE@)), and_ticks = rom_ticks(UINT32_C(@ROM_AND@));
  assert(move_ticks != and_ticks);                      /* the two forms have different product timing */
  /* V: the copied encoding. MOVE.L D2,(A6)+ : memory = D2, A6 += 4, N set, Z V C clear, X preserved; advance to the next instruction. */
  r = fresh(WORD, @MOVE@); before = r;
  t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == WORD + 2U && r.pc == WORD + 2U);
  assert(dest_long(&r) == UINT32_C(0xF0F0F0F0) && r.a[6] == UINT32_C(0x00FF3004));
  assert((r.sr & 0x1FU) == 0x18U);                       /* X=1 N=1 Z=0 V=0 C=0 */
  assert(r.scheduler.master_ticks - before.scheduler.master_ticks == move_ticks);
  /* V: the alternate. AND.L D2,(A6)+ : memory = memory & D2, A6 += 4, N clear Z clear V C clear, X preserved, its own (longer) timing. */
  r = fresh(WORD, @AND@); before = r;
  t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == WORD + 2U && r.pc == WORD + 2U);
  assert(dest_long(&r) == UINT32_C(0x00F000F0) && r.a[6] == UINT32_C(0x00FF3004));
  assert((r.sr & 0x1FU) == 0x10U);                       /* X=1 N=0 Z=0 V=0 C=0 */
  assert(r.scheduler.master_ticks - before.scheduler.master_ticks == and_ticks);
  /* the alternate also differs in the memory it reads: a zero destination makes Z set */
  r = fresh(WORD, @AND@); r.work_ram[0x3000] = r.work_ram[0x3001] = r.work_ram[0x3002] = r.work_ram[0x3003] = 0;
  t = genesis_bridge_dispatch(&r);
  assert(dest_long(&r) == 0U && (r.sr & 0x1FU) == 0x14U); /* X=1 Z=1 */
  /* U: every other live value is refused by the existing typed stop with nothing committed. */
  const uint16_t refused[] = {@REFUSED@};
  for (unsigned i = 0; i < sizeof refused / sizeof refused[0]; ++i) {
    r = fresh(WORD, refused[i]); before = r;
    t = genesis_bridge_dispatch(&r);
    assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET);
    assert_untouched(&r, &before);
  }
  /* G: the non-variant instructions of the alias keep the exact-byte guard. The LEA after the first setup instruction: any changed bit refuses. */
  for (unsigned bit = 0; bit < 48; ++bit) {
    r = fresh(BASE + 6U, @MOVE@); r.work_ram[BASE - UINT32_C(0x00FF0000) + 6U + (bit >> 3U)] ^= (uint8_t)(1U << (bit & 7U)); before = r;
    t = genesis_bridge_dispatch(&r);
    assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET);
    assert_untouched(&r, &before);
  }
  r = fresh(BASE, @MOVE@); r.work_ram[BASE - UINT32_C(0x00FF0000)] ^= 1U; before = r;      /* the first setup instruction */
  t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET);
  assert_untouched(&r, &before);
  return 0;
}
'''


EXEC_HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "runtime.h"
#define main generated_bridge_main
#include "generated.c"
#undef main

#define BASE UINT32_C(@BASE@)
#define WORD UINT32_C(@WORD@)
#define SRCLEN @LEN@
static const uint8_t routine_bytes[SRCLEN] = { @BYTES@ };
static GenesisRuntime fresh(uint32_t pc) {
  GenesisRuntime r = {0};
  r.pc = pc; r.a[7] = UINT32_C(0x00FFFE00); r.sr = UINT16_C(0x2710);
  memcpy(&r.work_ram[BASE - UINT32_C(0x00FF0000)], routine_bytes, SRCLEN);
  r.d[2] = UINT32_C(0xF0F0F0F0); r.a[6] = UINT32_C(0x00FF3000);
  r.work_ram[0x3000] = 0x0F; r.work_ram[0x3001] = 0xF0; r.work_ram[0x3002] = 0x0F; r.work_ram[0x3003] = 0xF0;
  return r;
}
static uint16_t live_word(const GenesisRuntime *r) { return (uint16_t)((r->work_ram[WORD - UINT32_C(0x00FF0000)] << 8) | r->work_ram[WORD - UINT32_C(0x00FF0000) + 1U]); }
static uint32_t dest_long(const GenesisRuntime *r) {
  return ((uint32_t)r->work_ram[0x3000] << 24) | ((uint32_t)r->work_ram[0x3001] << 16) | ((uint32_t)r->work_ram[0x3002] << 8) | r->work_ram[0x3003];
}
/* guest instructions only: dispatch entry after entry until the program counter reaches `target` */
static void run_to(GenesisRuntime *r, uint32_t target) {
  for (unsigned n = 0; r->pc != target; ++n) {
    GenesisControlTransfer t = genesis_bridge_dispatch(r);
    assert(n < 64U && t.kind == GENESIS_CONTINUE_AT_PC);
  }
}
static void execute_word(GenesisRuntime *r) {
  GenesisControlTransfer t = genesis_bridge_dispatch(r);
  assert(t.kind == GENESIS_CONTINUE_AT_PC && r->pc == WORD + 2U);
}
static void reset_operands(GenesisRuntime *r) {
  r->pc = WORD; r->d[2] = UINT32_C(0xF0F0F0F0); r->a[6] = UINT32_C(0x00FF3000);
  r->work_ram[0x3000] = 0x0F; r->work_ram[0x3001] = 0xF0; r->work_ram[0x3002] = 0x0F; r->work_ram[0x3003] = 0xF0;
}

int main(void) {
  GenesisRuntime r;
  /* Guest stores switch the word: setup, store of the alternate (+0xC), store of the copied encoding (+0x16), the word. */
  r = fresh(BASE);
  assert(live_word(&r) == @MOVE@);                       /* the copied encoding */
  run_to(&r, @STORE1@);                                   /* the setup instructions, by guest execution */
  run_to(&r, @STORE2@);                                   /* the guest store of the alternate executes (and the padding NOP after it) */
  assert(live_word(&r) == @AND@);                         /* the guest store changed the word */
  r.pc = WORD;                                            /* enter at the word, skipping the restoring store */
  execute_word(&r);                                       /* the alternate runs with its own semantics */
  assert(dest_long(&r) == UINT32_C(0x00F000F0) && r.a[6] == UINT32_C(0x00FF3004));
  /* persistence across repeated routine entries: re-enter at the word several times with no store in between */
  for (unsigned i = 0; i < 3; ++i) {
    reset_operands(&r); execute_word(&r);
    assert(live_word(&r) == @AND@ && dest_long(&r) == UINT32_C(0x00F000F0));
  }
  /* the guest store that restores the copied encoding, then the primary runs, and it persists too */
  r.pc = @STORE2@; run_to(&r, WORD);
  assert(live_word(&r) == @MOVE@);
  for (unsigned i = 0; i < 3; ++i) {
    reset_operands(&r); execute_word(&r);
    assert(live_word(&r) == @MOVE@ && dest_long(&r) == UINT32_C(0xF0F0F0F0));
  }
  /* an unknown encoding stored by the guest (a value the proof never admitted) takes the failure-atomic stop: nothing of the instruction commits */
  GenesisRuntime before;
  reset_operands(&r);
  r.work_ram[WORD - UINT32_C(0x00FF0000)] = 0x4E; r.work_ram[WORD - UINT32_C(0x00FF0000) + 1U] = 0x71;
  before = r;
  GenesisControlTransfer t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET);
  assert(r.pc == before.pc && r.sr == before.sr && memcmp(r.d, before.d, sizeof r.d) == 0 && memcmp(r.a, before.a, sizeof r.a) == 0);
  assert(memcmp(r.work_ram, before.work_ram, sizeof r.work_ram) == 0 && r.scheduler.master_ticks == before.scheduler.master_ticks);
  return 0;
}
'''

MULTIWORD_HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include "runtime.h"
#define main generated_bridge_main
#include "generated.c"
#undef main

#define BASE UINT32_C(@BASE@)
#define WORD UINT32_C(@WORD@)            /* the multiword instruction: MOVE.L #imm,D2 (primary) or MOVE.L #imm,D3 (alternate) */
#define SRCLEN @LEN@
static const uint8_t routine_bytes[SRCLEN] = { @BYTES@ };
static GenesisRuntime fresh(uint16_t first_word) {
  GenesisRuntime r = {0};
  r.pc = WORD; r.a[7] = UINT32_C(0x00FFFE00); r.sr = UINT16_C(0x2710);
  memcpy(&r.work_ram[BASE - UINT32_C(0x00FF0000)], routine_bytes, SRCLEN);
  r.work_ram[WORD - UINT32_C(0x00FF0000)] = (uint8_t)(first_word >> 8); r.work_ram[WORD - UINT32_C(0x00FF0000) + 1U] = (uint8_t)first_word;
  return r;
}
int main(void) {
  GenesisRuntime r, before; GenesisControlTransfer t;
  /* each admitted encoding: the same six-byte span, the same extension words, its own destination register */
  r = fresh(0x243CU); t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_CONTINUE_AT_PC && r.pc == WORD + 6U && r.d[2] == UINT32_C(0xF0F0F0F0) && r.d[3] == 0U);
  r = fresh(0x263CU); t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_CONTINUE_AT_PC && r.pc == WORD + 6U && r.d[3] == UINT32_C(0xF0F0F0F0) && r.d[2] == 0U);
  /* corrupting any bit of the extension words (the four immediate bytes) with either admitted primary word refuses before any effect */
  const uint16_t primaries[] = {0x243CU, 0x263CU};
  for (unsigned p = 0; p < 2; ++p)
    for (unsigned bit = 0; bit < 32; ++bit) {
      r = fresh(primaries[p]); r.work_ram[WORD - UINT32_C(0x00FF0000) + 2U + (bit >> 3U)] ^= (uint8_t)(1U << (bit & 7U)); before = r;
      t = genesis_bridge_dispatch(&r);
      assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_KNOWN_BUT_UNEMITTED_TARGET);
      assert(r.pc == before.pc && memcmp(r.d, before.d, sizeof r.d) == 0 && memcmp(r.work_ram, before.work_ram, sizeof r.work_ram) == 0);
    }
  /* an unrelated first word with intact extension words is refused as well */
  r = fresh(0x283CU); before = r; t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_STOP && r.pc == before.pc);
  return 0;
}
'''


def render_exec(base, word_offset, data, store1, store2):
    out = EXEC_HARNESS
    for key, value in {"@BASE@": f"0x{base:08X}", "@WORD@": f"0x{base + word_offset:08X}", "@LEN@": str(len(data)),
                       "@BYTES@": ", ".join(f"0x{b:02X}" for b in data), "@MOVE@": f"0x{MOVE_L:04X}", "@AND@": f"0x{AND_L:04X}",
                       "@STORE1@": f"UINT32_C(0x{base + store1:08X})", "@STORE2@": f"UINT32_C(0x{base + store2:08X})"}.items():
        out = out.replace(key, value)
    return out


def render_multiword(base, word_offset, data):
    out = MULTIWORD_HARNESS
    for key, value in {"@BASE@": f"0x{base:08X}", "@WORD@": f"0x{base + word_offset:08X}", "@LEN@": str(len(data)),
                       "@BYTES@": ", ".join(f"0x{b:02X}" for b in data)}.items():
        out = out.replace(key, value)
    return out


def render(harness, base, word_offset, data, refused, move=MOVE_L, and_=AND_L):
    replace = {"@BASE@": f"0x{base:08X}", "@WORD@": f"0x{base + word_offset:08X}", "@LEN@": str(len(data)),
               "@BYTES@": ", ".join(f"0x{b:02X}" for b in data), "@MOVE@": f"0x{move:04X}", "@AND@": f"0x{and_:04X}",
               "@ROM_MOVE@": f"0x{ROM_MOVE:X}", "@ROM_AND@": f"0x{ROM_AND:X}", "@REFUSED@": ", ".join(f"0x{v:04X}" for v in refused)}
    for key, value in replace.items():
        harness = harness.replace(key, value)
    return harness


def compile_and_run(root, compiler, work, name, generated, harness):
    directory = work / name
    directory.mkdir(exist_ok=True)
    (directory / "generated.c").write_text(generated, encoding="utf-8")
    (directory / "harness.c").write_text(harness, encoding="utf-8")
    runtime_dir = pathlib.Path(root) / "platforms/genesis/runtime"
    exe = directory / "run"
    built = subprocess.run([compiler, "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror", "-pedantic", "-O1",
                            "-I", str(runtime_dir), "-I", str(directory), str(directory / "harness.c"),
                            str(runtime_dir / "runtime.c"), "-o", str(exe)], text=True, capture_output=True)
    assert built.returncode == 0, built.stderr[:4000]
    return subprocess.run([str(exe)], text=True, capture_output=True, timeout=240)


def main():
    cli, compiler, root = sys.argv[1:4]
    with tempfile.TemporaryDirectory() as temporary:
        work = pathlib.Path(temporary)
        data_a, word_a = routine(BASE_A, [AND_L, MOVE_L])           # the copied word is MOVE.L; the stores set AND.L then restore MOVE.L
        rom = image([(SRC_A, data_a)])
        aliases = [(BASE_A, SRC_A, len(data_a))]

        # V/U/G/D: admitted encodings, refusal, unchanged guards, determinism, no run-time decoding, strict C11.
        first, second = emit(cli, work, "good", rom, aliases), emit(cli, work, "good2", rom, aliases)
        assert first.returncode == 0 and first.stdout == second.stdout, first.stderr
        assert not first.stdout.startswith("/* translation rejected"), first.stdout[:200]
        assert alias_entry_count(first.stdout, BASE_A + word_a) == 2, "the varying word has one complete body per admitted encoding (primary + 1 alternate)"
        assert exact_guard_only(first.stdout, BASE_A + 6) and exact_guard_only(first.stdout, BASE_A), "non-variant instructions keep the exact-byte guard"
        assert not exact_guard_only(first.stdout, BASE_A + word_a), "the varying word selects among the admitted encodings"
        assert "decode" not in first.stdout.lower(), "no run-time opcode decoding exists in the generated program"
        refused = [0x4E71, 0x2CC3, 0xC79E, 0x4E75, 0x0000, 0xFFFF, AND_L ^ 0x0100, MOVE_L ^ 0x0001]
        harness = render(HARNESS, BASE_A, word_a, data_a, refused)
        ran = compile_and_run(root, compiler, work, "run_good", first.stdout, harness)
        assert ran.returncode == 0, (ran.stdout, ran.stderr)

        # Regression: without any store evidence the same routine's output has the single exact-byte guard (no variant bodies anywhere).
        plain_data, plain_word = routine(BASE_A, [])
        plain = emit(cli, work, "plain", image([(SRC_A, plain_data)]), [(BASE_A, SRC_A, len(plain_data))])
        assert plain.returncode == 0 and alias_entry_count(plain.stdout, BASE_A + plain_word) == 1
        assert f"runtime->work_ram[UINT32_C({BASE_A + plain_word - 0x00FF0000})] != UINT8_C(0x2C)" in plain.stdout

        # N: negatives admit no variant (the address keeps its single exact-byte entry).
        def single(name, stores, **kwargs):
            data, word = routine(BASE_A, stores, **kwargs)
            out = emit(cli, work, f"neg_{name}", image([(SRC_A, data)]), [(BASE_A, SRC_A, len(data))])
            assert out.returncode == 0 and not out.stdout.startswith("/* translation rejected"), (name, out.stderr, out.stdout[:200])
            assert alias_entry_count(out.stdout, BASE_A + word) == 1, name
        single("register_store", ["reg", MOVE_L])                    # a register value proves nothing
        single("different_length", [0x203C, MOVE_L])                  # MOVE.L #imm,D0 is a six-byte instruction
        single("control_flow_alternate", [0x4E75, MOVE_L])           # RTS: successors would change
        single("call_alternate", [0x4E90, MOVE_L])                    # JSR (A0): a control transfer
        single("store_outside_alias", [(AND_L, 0x9000), MOVE_L])      # the store names an address outside the routine
        # Too many alternates: four alternates admit none, exactly three admit all.
        four = [AND_L, OR_L, EOR_L, ADD_L, MOVE_L]
        data4, word4 = routine(BASE_A, four)
        out = emit(cli, work, "four_alternates", image([(SRC_A, data4)]), [(BASE_A, SRC_A, len(data4))])
        assert out.returncode == 0 and alias_entry_count(out.stdout, BASE_A + word4) == 1
        three = [AND_L, OR_L, EOR_L, MOVE_L]
        data3, word3 = routine(BASE_A, three)
        out = emit(cli, work, "three_alternates", image([(SRC_A, data3)]), [(BASE_A, SRC_A, len(data3))])
        assert out.returncode == 0 and alias_entry_count(out.stdout, BASE_A + word3) == 4, "primary + exactly the bound of 3 alternates"
        # A data table that merely contains the alternate word is not a store: no evidence.
        data_only, word_only = routine(BASE_A, [])
        out = emit(cli, work, "data_table", image([(SRC_A, data_only)], extra={0x1800: struct.pack(">H", AND_L)}), [(BASE_A, SRC_A, len(data_only))])
        assert out.returncode == 0 and alias_entry_count(out.stdout, BASE_A + word_only) == 1

        # I: two aliases of the same routine at different bases each derive their own variant word.
        data_b, word_b = routine(BASE_B, [AND_L, MOVE_L])
        two = emit(cli, work, "two_aliases", image([(SRC_A, data_a), (SRC_B, data_b)]), [(BASE_A, SRC_A, len(data_a)), (BASE_B, SRC_B, len(data_b))])
        assert two.returncode == 0 and alias_entry_count(two.stdout, BASE_A + word_a) == 2 and alias_entry_count(two.stdout, BASE_B + word_b) == 2
        ran = compile_and_run(root, compiler, work, "run_second", two.stdout, render(HARNESS, BASE_B, word_b, data_b, refused))
        assert ran.returncode == 0, (ran.stdout, ran.stderr)

        # E: guest stores switch the word; each result executes; the selection persists across repeated entries; an unknown stored value stops atomically.
        data_e, word_e = routine(BASE_A, [AND_L, MOVE_L])      # stores at +0xC (alternate) and +0x16 (restore); the word follows both
        out = emit(cli, work, "exec", image([(SRC_A, data_e)]), [(BASE_A, SRC_A, len(data_e))])
        assert out.returncode == 0 and alias_entry_count(out.stdout, BASE_A + word_e) == 2
        ran = compile_and_run(root, compiler, work, "run_exec", out.stdout, render_exec(BASE_A, word_e, data_e, 0x0C, 0x16))
        assert ran.returncode == 0, (ran.stdout, ran.stderr)

        # M: a supported multiword variant (six-byte MOVE.L #imm,Dn): the extension words are unchanged; corrupting them refuses.
        data_m, word_m = routine(BASE_A, [0x263C, 0x243C], varying=0x243C, extra_words=(0xF0F0, 0xF0F0))
        out = emit(cli, work, "multiword", image([(SRC_A, data_m)]), [(BASE_A, SRC_A, len(data_m))])
        assert out.returncode == 0 and alias_entry_count(out.stdout, BASE_A + word_m) == 2, out.stderr
        ran = compile_and_run(root, compiler, work, "run_multiword", out.stdout, render_multiword(BASE_A, word_m, data_m))
        assert ran.returncode == 0, (ran.stdout, ran.stderr)

        # B: the per-alias bound on varying addresses: nine words each with a stored alternate admit exactly eight, in ascending address order.
        nine = 9
        code = [0x243C, 0xF0F0, 0xF0F0, 0x4DF9, 0x00FF, 0x3000]
        first_word = 12 + 10 * nine
        for k in range(nine):
            code += [0x33FC, AND_L, 0x00FF, (BASE_A + first_word + 2 * k) & 0xFFFF, 0x4E71]
        code += [MOVE_L] * nine + [0x4E71, 0x4E75]
        data_b9 = b"".join(struct.pack(">H", w) for w in code)
        out = emit(cli, work, "nine_words", image([(SRC_A, data_b9)]), [(BASE_A, SRC_A, len(data_b9))])
        assert out.returncode == 0 and not out.stdout.startswith("/* translation rejected"), out.stderr
        bodies = [alias_entry_count(out.stdout, BASE_A + first_word + 2 * k) for k in range(nine)]
        assert bodies == [2] * 8 + [1], bodies
    print("genesis_alias_instruction_variant_generated_test: OK")


if __name__ == "__main__":
    main()
