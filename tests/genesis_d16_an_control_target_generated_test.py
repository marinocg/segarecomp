#!/usr/bin/env python3
"""SEG-153-T036 (ADR 0341): `JSR/JMP (d16,An)` static control targets through the existing finite-An proof and the existing runtime membership
guard, on project-authored synthetic Genesis images (no commercial data).

Mechanism compared (ADR 0341): A, existing local constant propagation (the finite-An lattice with callee register-write footprints) gives the
candidate set `An + sign_extend(d16)`; B, the generated code recomputes the CPU-owned effective address at run time and checks it against that
statically established candidate set BEFORE any side effect; C (a global invariant) is not used. A site the proof cannot establish keeps the
Tier-2 fact and the existing frontier (no candidate), exactly like the pure `(An)` form.

Fixtures:
P  positive: a constant base and a positive or a negative displacement yield exactly the proven candidate; JSR and JMP.
R  run time: the call reaches the callee through the generated program, pushes the continuation once and returns; the equivalent absolute call
   has identical timing; JMP does not push.
M  runtime base mismatch: the register holds another value at run time; typed stop, nothing committed (pc, A7, registers, memory, ticks).
N  negatives (no candidate; the proof is refused): a base register write between the load and the call, a non-constant load, an unresolved
   indirect call between the load and the call (it may clobber the register), and an alternate entry that bypasses the initialization.
Also: deterministic emission; no run-time opcode decoding.
"""
import hashlib
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import genesis_static_ram_jmp_thunk_generated_test as base  # noqa: E402

CALLEE = 0x410
FRONTIER = [0x2478, 0xFF04, 0x4ED2]                  # MOVEA.L ($FF04).W,A2 ; JMP (A2): an unresolved frontier (a real program ends at one)
CALLEE_CODE = {CALLEE: [0x52B8, 0xFF00, 0x4E75]}      # ADDQ.L #1,($FF00).W ; RTS
JMP_CALLEE_CODE = {CALLEE: [0x52B8, 0xFF00] + FRONTIER}   # the JMP target counts and ends at the same frontier
REF_CALL = 0x600                                      # the equivalent absolute call as ordinary ROM code: JSR $0410.W ; NOP
REF_JMP = 0x610                                       # JMP $0410.W


def rom(code, callee=CALLEE_CODE):
    extra = dict(callee)
    extra[REF_CALL] = [0x4EB8, CALLEE, 0x4E71]
    extra[REF_JMP] = [0x4EF8, CALLEE]
    return base.image(code, vectors=False, extra=extra)


def emit(cli, work, name, image):
    path = work / f"{name}.bin"
    path.write_bytes(image)
    sha = hashlib.sha256(image).hexdigest()
    return subprocess.run([cli, "emit-general-startup-bridge-c", "--rom", str(path), "--reset-entry", "--rom-sha256", sha, "--immutable-rom-aot"],
                          text=True, capture_output=True, timeout=300)


def candidates(text, site):
    found = re.findall(r"m68k_indirect_targets_%08X\[\] = \{([^}]*)\}" % site, text)
    return sorted(int(v, 16) for chunk in found for v in re.findall(r"0x([0-9A-Fa-f]+)", chunk))


HARNESS = r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "runtime.h"
#define main generated_bridge_main
#include "generated.c"
#undef main

#define SITE UINT32_C(0x00000204)
static GenesisRuntime fresh(uint32_t pc, uint32_t a5) {
  GenesisRuntime r = {0};
  r.pc = pc; r.a[5] = a5; r.a[7] = UINT32_C(0x00FFFE00); r.sr = UINT16_C(0x2700);
  return r;
}
static void assert_untouched(const GenesisRuntime *r, const GenesisRuntime *before) {
  assert(r->pc == before->pc && r->sr == before->sr && memcmp(r->d, before->d, sizeof r->d) == 0 && memcmp(r->a, before->a, sizeof r->a) == 0);
  assert(r->scheduler.master_ticks == before->scheduler.master_ticks);
  assert(memcmp(r->work_ram, before->work_ram, sizeof r->work_ram) == 0);
}

int main(void) {
  GenesisRuntime r, before; GenesisControlTransfer t;
  /* R: the call site with the proven base: JSR (d16,A5) reaches the callee and pushes the continuation exactly once. */
  r = fresh(SITE, @BASE@U); before = r;
  t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == UINT32_C(0x00000410) && r.pc == UINT32_C(0x00000410));
  assert(@IS_CALL@ ? r.a[7] == before.a[7] - 4U : r.a[7] == before.a[7]);
  if (@IS_CALL@) {
    const uint32_t sp = r.a[7] - UINT32_C(0x00FF0000);
    assert(r.work_ram[sp] == 0x00 && r.work_ram[sp + 1U] == 0x00 && r.work_ram[sp + 2U] == 0x02 && r.work_ram[sp + 3U] == 0x08);   /* the continuation $208 */
  }
  const uint64_t ticks = r.scheduler.master_ticks - before.scheduler.master_ticks;
  /* The equivalent absolute call/jump as ordinary ROM code has identical timing (the product's own table; not an independent oracle). */
  r = fresh(UINT32_C(@REF@), 0U); before = r;
  t = genesis_bridge_dispatch(&r);
  assert(t.kind == GENESIS_CONTINUE_AT_PC && t.next_pc == UINT32_C(0x00000410));
  assert(r.scheduler.master_ticks - before.scheduler.master_ticks == ticks);
  /* M: a runtime base that is not the proven one: the target is not an admitted candidate, so the typed stop with nothing committed. */
  const uint32_t other[] = {@OTHERS@};
  for (unsigned i = 0; i < sizeof other / sizeof other[0]; ++i) {
    r = fresh(SITE, other[i]); before = r;
    t = genesis_bridge_dispatch(&r);
    assert(t.kind == GENESIS_STOP && t.stop.stop_class == GENESIS_STOP_UNRESOLVED_INDIRECT_TARGET);
    assert_untouched(&r, &before);
  }
  /* an unwritable stack must also fail before any effect (JSR only) */
  if (@IS_CALL@) {
    r = fresh(SITE, @BASE@U); r.a[7] = 1U; before = r;     /* odd stack */
    t = genesis_bridge_dispatch(&r);
    assert(t.kind == GENESIS_STOP);
    assert(r.pc == before.pc && r.a[7] == before.a[7]);
  }
  return 0;
}
'''


# Run-time bases that are not admitted. The Tier-1 candidate list is exact; the Tier-2 guard asks the compiled-entry authority (an immutable-ROM AOT
# image owns more than the statically called entries), so its refusals are RAM or unmapped effective addresses (judged on the low 24 bits:
# 0x7FFF0400 + 0x10 is the work-RAM address 0xFF0410). A 32-bit sum whose low 24 bits name the
# callee is NOT a refusal: the 68000 drives only A1-A23, so it reaches the callee (SEG-153-T050 / ADR 0349, the tagged-base runs below).
TIER1_OTHERS = "@BASE@U + 2U, @BASE@U + 0x100U, 0U, UINT32_C(0x00FF0000), UINT32_C(0xFFFFFFFF)"
TIER2_OTHERS = "UINT32_C(0x00FF0000) - 0x10U, UINT32_C(0xFFFFFFFF), UINT32_C(0x00FFFC10), UINT32_C(0x7FFF0400), UINT32_C(0x00200000)"


def render(base_value, is_call, ref, others=TIER1_OTHERS):
    out = HARNESS.replace("@OTHERS@", others)
    for key, value in {"@BASE@": f"0x{base_value:08X}", "@IS_CALL@": "1" if is_call else "0", "@REF@": f"0x{ref:X}"}.items():
        out = out.replace(key, value)
    return out


def run_generated(root, compiler, work, name, generated, harness):
    directory = work / name
    directory.mkdir(exist_ok=True)
    (directory / "generated.c").write_text(generated, encoding="utf-8")
    (directory / "harness.c").write_text(harness, encoding="utf-8")
    runtime_dir = pathlib.Path(root) / "platforms/genesis/runtime"
    exe = directory / "run"
    built = subprocess.run([compiler, "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror", "-pedantic", "-O1",
                            "-I", str(runtime_dir), "-I", str(directory), str(directory / "harness.c"), str(runtime_dir / "runtime.c"), "-o", str(exe)],
                           text=True, capture_output=True)
    assert built.returncode == 0, built.stderr[:4000]
    return subprocess.run([str(exe)], text=True, capture_output=True, timeout=240)


def main():
    cli, compiler, root = sys.argv[1:4]
    with tempfile.TemporaryDirectory() as temporary:
        work = pathlib.Path(temporary)
        site = 0x204

        # P: positive recognition (positive and negative displacement, JSR and JMP) yields exactly the proven candidate.
        positive = {
            "jsr_positive": ([0x4BF8, 0x0400, 0x4EAD, 0x0010] + FRONTIER, CALLEE_CODE, 0x0400, True, REF_CALL),
            "jsr_negative": ([0x4BF8, 0x0500, 0x4EAD, 0xFF10] + FRONTIER, CALLEE_CODE, 0x0500, True, REF_CALL),
            "jmp_positive": ([0x4BF8, 0x0400, 0x4EED, 0x0010], JMP_CALLEE_CODE, 0x0400, False, REF_JMP),
        }
        for name, (code, callee, base_value, is_call, ref) in positive.items():
            image = rom(code, callee)
            first, second = emit(cli, work, name, image), emit(cli, work, name + "2", image)
            assert first.returncode == 0 and first.stdout == second.stdout, (name, first.stderr)
            assert not first.stdout.startswith("/* translation rejected"), (name, first.stdout[:120])
            assert candidates(first.stdout, site) == [CALLEE], (name, candidates(first.stdout, site))
            assert "decode" not in first.stdout.lower(), "no run-time opcode decoding"
            # R/M: run-time semantics, timing and the base-mismatch refusal through the generated program.
            ran = run_generated(root, compiler, work, "run_" + name, first.stdout, render(base_value, is_call, ref))
            assert ran.returncode == 0, (name, ran.stdout, ran.stderr)

        # T2: no static proof (the base is loaded from RAM): the Tier-2 fact and the compiled-entry membership guard decide at run time. The admitted base
        # reaches the callee exactly as the proven form does (continuation, identical timing, JMP pushes nothing); any other effective address stops typed before
        # any effect; a 32-bit sum whose low 24 bits name the callee reaches it (ADR 0349).
        tier2 = {
            "jsr_runtime_base": ([0x2A78, 0xFF00, 0x4EAD, 0x0010] + FRONTIER, CALLEE_CODE, 0x0400, True, REF_CALL),
            "jsr_runtime_negative": ([0x2A78, 0xFF00, 0x4EAD, 0xFF10] + FRONTIER, CALLEE_CODE, 0x0500, True, REF_CALL),
            "jmp_runtime_base": ([0x2A78, 0xFF00, 0x4EED, 0x0010], JMP_CALLEE_CODE, 0x0400, False, REF_JMP),
        }
        for name, (code, callee, base_value, is_call, ref) in tier2.items():
            out = emit(cli, work, name, rom(code, callee))
            assert out.returncode == 0 and not out.stdout.startswith("/* translation rejected"), (name, out.stderr[:200])
            assert candidates(out.stdout, site) == [], name
            assert "runtime->a[5] + (int32_t)(int16_t)" in out.stdout and "GENESIS_DIAG_TIER2_COMPUTED_TARGET_NOT_EMITTED" in out.stdout, name
            ran = run_generated(root, compiler, work, "run_t2_" + name, out.stdout, render(base_value, is_call, ref, TIER2_OTHERS))
            assert ran.returncode == 0, (name, ran.stdout, ran.stderr)
            # SEG-153-T050 / ADR 0349: a base with a data-tagged high byte reaches the same callee (identical continuation and timing).
            for tag in (0x01000000, 0xFA000000):
                ran = run_generated(root, compiler, work, f"run_t2_tag_{tag:08X}_" + name, out.stdout,
                                    render(base_value + tag, is_call, ref, TIER2_OTHERS))
                assert ran.returncode == 0, (name, hex(tag), ran.stdout, ran.stderr)

        # B: a proven base whose sum leaves the 24-bit space (wrap or underflow) is never a candidate; the site stays fail-closed.
        bounds = {
            "wrap_above": [0x2A7C, 0x00FF, 0xFC10, 0x4EAD, 0x0800] + FRONTIER,     # MOVEA.L #$00FFFC10,A5 ; JSR ($0800,A5): sum $01000410
            "underflow": [0x2A7C, 0x0000, 0x0010, 0x4EAD, 0xFF00] + FRONTIER,     # MOVEA.L #$10,A5 ; JSR (-$100,A5): sum -$F0
        }
        for name, code in bounds.items():
            out = emit(cli, work, "bound_" + name, rom(code))
            assert out.returncode == 0 and not out.stdout.startswith("/* translation rejected"), (name, out.stderr[:200])
            assert all(candidates(out.stdout, a) == [] for a in range(0x200, 0x220, 2)), name

        # A7: the stack pointer is excluded from the finite-An proof and from the Tier-2 shape; generation is refused (fail-closed), nothing lowered.
        out = emit(cli, work, "a7", rom([0x4EAF, 0x0010] + FRONTIER))
        assert out.returncode != 0 and "rejected" in out.stderr + out.stdout and "runtime->a[7] + (int32_t)(int16_t)" not in out.stdout

        # N: no candidate (the finite-base proof is refused); the Tier-2 frontier remains.
        negatives = {
            "base_write_between": [0x4BF8, 0x0400, 0x2A40, 0x4EAD, 0x0010] + FRONTIER,             # MOVEA.L D0,A5 after the load
            "non_constant_load": [0x2A78, 0xFF00, 0x4EAD, 0x0010] + FRONTIER,                      # MOVEA.L ($FF00).W,A5
            "unresolved_call_between": [0x4BF8, 0x0400, 0x2278, 0xFF02, 0x4E91, 0x4EAD, 0x0010] + FRONTIER,   # JSR (A1) with an unproven A1 may clobber A5
            "alternate_entry_bypass": [0x4A78, 0xFF06, 0x6704, 0x4BF8, 0x0400, 0x4EAD, 0x0010] + FRONTIER,    # TST ; BEQ over the load: a path with no initialization
        }
        for name, code in negatives.items():
            out = emit(cli, work, "neg_" + name, rom(code))
            assert out.returncode == 0, (name, out.stderr)
            assert not out.stdout.startswith("/* translation rejected"), (name, out.stdout[:120])
            assert all(candidates(out.stdout, a) == [] for a in range(0x200, 0x220, 2)), name
    print("genesis_d16_an_control_target_generated_test: OK")


if __name__ == "__main__":
    main()
