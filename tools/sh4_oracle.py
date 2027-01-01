"""Makes the SH-4 differential test: one authored guest program, and what QEMU's user-mode SH-4 answers to it.

Needs sh4-linux-gnu-gcc and qemu-sh4; the test itself (tests/sh4_differential_test.cmake) does not. Writes
tests/sh4_oracle_program.inc (the program) and tests/sh4_oracle_expected.inc (its output). Left out because QEMU is no
authority on them: FSCA, FSRRA, FIPR, FTRV (approximations on the chip) and the order of a 64-bit FMOV in memory.
"""
import pathlib
import random
import struct
import subprocess
import sys
import tempfile

BASE = 0x0C010000
rng = random.Random(4)
WORDS = [0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0xFFFF8000, 0x12345678, 0x80000001]
SINGLES = [0.0, -0.0, 1.0, -1.5, 3.14159, 1e10, -2.5e-7, 123456.789, 7.0, -3.0, 0.1]


def word():
    return rng.choice(WORDS) if rng.random() < .5 else rng.getrandbits(32)


def single():
    return struct.unpack("<I", struct.pack("<f", rng.choice(SINGLES) if rng.random() < .5 else rng.uniform(-1e4, 1e4)))[0]


TWO = """mov add sub and or xor not neg negc addc addv subc subv cmp/eq cmp/hs cmp/ge cmp/hi cmp/gt cmp/str tst swap.b swap.w
xtrct extu.b extu.w exts.b exts.w div0s div1 mul.l muls.w mulu.w dmuls.l dmulu.l shad shld""".split()
ONE = "cmp/pl cmp/pz dt movt rotl rotr rotcl rotcr shal shar shll shlr shll2 shll8 shll16 shlr2 shlr8 shlr16".split()
IMM0 = "cmp/eq and or xor tst".split()
FTWO = "fadd fsub fmul fdiv fcmp/eq fcmp/gt fmac fmov".split()
FONE = "fneg fabs ftrc float flds fsts fldi0 fldi1 fsqrt".split()


def cases():
    """(text, double) of one instruction or a short run on r1 r2 (values), r8 (scratch memory), fr0 fr2 fr4 fr5."""
    for op in TWO:
        for _ in range(10):
            yield f"{op} r2,r1", 0
    for op in ONE:
        for _ in range(8):
            yield f"{op} r1", 0
    for op in IMM0:
        for _ in range(6):
            yield f"{op} #{rng.randrange(-128, 128) if op == 'cmp/eq' else rng.randrange(256)},r0", 0
    for _ in range(8):
        yield f"add #{rng.randrange(-128, 128)},r1", 0
        yield "div0s r2,r1\n" + "rotcl r0\ndiv1 r2,r1\n" * 32, 0
        yield "div0u\n" + "rotcl r0\ndiv1 r2,r1\n" * 32, 0
        yield "mov.l r1,@r8\nmov.l r2,@(4,r8)\nmov r8,r3\nmov r8,r4\nadd #4,r4\nmac.l @r3+,@r4+\nmov #0,r3\nmov #0,r4", 0
        yield "mov.l r1,@r8\nmov.l r2,@(4,r8)\nmov r8,r3\nmac.w @r3+,@r3+\nmov #0,r3", 0
        yield "sets\nmov.l r1,@r8\nmov.l r2,@(4,r8)\nmov r8,r3\nmac.l @r3+,@r3+\nmov #0,r3\nclrs", 0
        yield "sets\nmov.l r1,@r8\nmov.l r2,@(4,r8)\nmov r8,r3\nmac.w @r3+,@r3+\nmov #0,r3\nclrs", 0
        for w in "bwl":
            yield f"mov.l r1,@r8\nmov.{w} @r8,r1", 0
            yield f"mov.l r1,@r8\nmov r8,r3\nmov.{w} @r3+,r1\nsub r8,r3", 0
            yield f"mov.l r1,@r8\nmov r8,r3\nadd #8,r3\nmov.{w} r2,@-r3\nsub r8,r3\nmov.l @(4,r8),r1", 0
            yield f"mov.l r1,@(8,r8)\nmov #8,r0\nmov.{w} @(r0,r8),r1\nmov.{w} r2,@(r0,r8)\nmov.l @(8,r8),r2", 0
            yield f"mov.l r1,@(4,r8)\nmov.{w} @(4,r8),r0\nmov.{w} r0,@(8,r8)\nmov.l @(8,r8),r2", 0
        yield "mov.l r1,@r8\ntas.b @r8\nmov.l @r8,r1", 0
        yield f"ldc r8,gbr\nmov.l r1,@r8\nmov #1,r0\nxor.b #{rng.randrange(256)},@(r0,gbr)\nor.b #{rng.randrange(256)},@(r0,gbr)\nand.b #{rng.randrange(256)},@(r0,gbr)\ntst.b #{rng.randrange(256)},@(r0,gbr)\nmov.l @(0,gbr),r0", 0
        yield "mov r1,r3\nmov.l r3,@r8\nmov r8,r3\nmov.l @r3,r3", 0
        yield "cmp/pl r1\nbt/s 1f\nmovt r1\nadd #3,r1\n1: add #1,r1", 0
        yield "cmp/hi r2,r1\nbf 1f\nadd #3,r1\n1: add #1,r1", 0
        yield "bsr 1f\nmov #5,r1\nbra 2f\nadd #2,r1\n1: rts\nadd #7,r1\n2: nop", 0
    for op in FTWO:
        for _ in range(10):
            yield (f"{op} fr0,fr4,fr2" if op == "fmac" else f"{op} fr4,fr2"), 0
            if op not in ("fmac", "fmov"):
                yield f"{op} dr4,dr2", 1
    for op in FONE:
        for _ in range(12):
            pre = "lds r1,fpul\n" if op in ("float", "fsts") else "fabs fr2\n" if op == "fsqrt" else ""
            text = {"ftrc": "ftrc fr2,fpul", "flds": "flds fr2,fpul", "float": "float fpul,fr2", "fsts": "fsts fpul,fr2"}.get(op, f"{op} fr2")
            yield pre + text, 0
            if op in ("fneg", "fabs", "ftrc", "float", "fsqrt"):
                yield pre.replace("fr2", "dr2") + text.replace("fr2", "dr2"), 1
    for _ in range(12):
        yield "flds fr4,fpul\nfcnvsd fpul,dr2", 1
        yield "fcnvds dr4,fpul", 1
        yield "mov.l r1,@r8\nmov #0,r0\nfmov.s @(r0,r8),fr2\nmov r8,r3\nadd #8,r3\nfmov.s fr4,@-r3\nsub r8,r3\nmov.l @(4,r8),r2", 0
        yield "fschg\nfmov dr4,dr2\nfschg", 0
        yield "fschg\nmov r8,r3\nadd #8,r3\nfmov dr4,@-r3\nfmov @r3+,dr2\nsub r8,r3\nfschg", 0
        yield "frchg\nfadd fr4,fr2\nfrchg\nfschg\nfmov dr2,xd2\nfmov xd2,dr4\nfschg", 0


def signed(v, bits=32):
    v &= (1 << bits) - 1
    return v - (1 << bits) if v >> (bits - 1) else v


def manual(text, values):
    """Results the SH-4 manual gives for forms QEMU 8.2 gets wrong: {word of the result record: value}."""
    a, b, t = values[11], values[12], values[9] & 1
    mac = values[1] << 32 | values[2]
    lines = text.split("\n")
    if text in ("addv r2,r1", "subv r2,r1"):
        exact = signed(a) + signed(b) if text[0] == "a" else signed(a) - signed(b)
        return {1: exact & 0xFFFFFFFF, 2: b, 4: int(exact != signed(exact))}
    if text in ("rotl r1", "rotr r1"):
        return {4: a >> 31 if text == "rotl r1" else a & 1}
    accumulate = next((line for line in lines if line.startswith("mac.")), None)
    if not accumulate or "r4" in accumulate:
        return {}
    saturate = lines[0] == "sets"
    product = signed(a) * signed(b) if accumulate[4] == "l" else signed(a, 16) * signed(a >> 16, 16)
    if not saturate:
        total = mac + product
    elif accumulate[4] == "l":
        total = min(max(signed(mac, 48) + product, -(1 << 47)), (1 << 47) - 1)
    else:  # 32 bits, and an overflow sets the lowest bit of MACH
        exact = signed(mac) + product
        low = min(max(exact, -(1 << 31)), (1 << 31) - 1)
        return {5: values[1] | (exact != low), 6: low & 0xFFFFFFFF}
    return {5: total >> 32 & 0xFFFFFFFF, 6: total & 0xFFFFFFFF}


answers = []  # (word of the results, value)


def assembly():
    # load: r0 is the address of a case's values, r9 and r10 the addresses of load and save, r14 where results go. MAC and FPUL are
    # set; r3 and r4 are left 0. save stores all that a case may change, T first because nothing before it changes T.
    load = ["load: mov r0,r7"] + [f"lds.l @r7+,{x}" for x in ("fpscr", "mach", "macl")]
    load += [f"lds.l @r7+,fpul\nfsts fpul,fr{n}" for n in range(6)]
    load += ["mov #0,r3", "lds r3,fpul", "mov #0,r4", "mov.l @r7+,r3", "shlr r3", "mov #0,r3", "mov.l @r7+,r0", "mov.l @r7+,r1", "rts", "mov.l @r7+,r2"]
    save = ["save:"] + [f"mov.l {x},@r14\nadd #4,r14" for x in ("r0", "r1", "r2", "r3")]
    save += ["movt r0", "mov.l r0,@r14", "add #4,r14"]
    save += [f"sts {x},r0\nmov.l r0,@r14\nadd #4,r14" for x in ("mach", "macl", "fpul")]
    save += [f"flds fr{n},fpul\nsts fpul,r0\nmov.l r0,@r14\nadd #4,r14" for n in range(6)] + ["rts", "nop"]
    out = [".global _start", "_start:", "mov.l 7f,r15", "mov.l 8f,r14", "mov.l 9f,r8", "mov.l 5f,r9", "mov.l 6f,r10", "bra 1f", "nop", ".align 2",
           "5: .long load", "6: .long save", "7: .long stack", "8: .long results", "9: .long scratch", *load, *save, "1:"]
    for k, (text, double) in enumerate(cases()):
        if double:
            a, b = (struct.unpack("<II", struct.pack("<d", rng.choice(SINGLES) * rng.uniform(.5, 2e3))) for _ in "ab")
            floats = [single(), 0, a[1], a[0], b[1], b[0]]
        else:
            floats = [single() for _ in range(6)]
        values = [0x000C0001 if double else 0x00040001, word(), word(), *floats, rng.getrandbits(1), word(), word(), word()]  # toward zero, as Dreamcast programs run
        answers.extend((14 * k + word, value) for word, value in manual(text, values).items())
        out += ["mova 5f,r0", "jsr @r9", "nop", "bra 6f", "nop", ".align 2", "5:", ".long " + ",".join(f"{v:#x}" for v in values), "6:", text, "jsr @r10", "nop"]
    out += ["mov.l 2f,r0", "lds r0,fpscr", "mov.l 3f,r1", "jsr @r1", "mov r14,r4", "mov r0,r6", "mov.l 4f,r5", "sub r5,r6", "mov #1,r4", "mov #4,r3", "trapa #0x13",
            "mov #0,r4", "mov #1,r3", "trapa #0x11", ".align 2", "2: .long 0x000C0000", "3: .long compiled", "4: .long results"]
    return "\n".join(out) + "\n.section .note.GNU-stack,\"\",@progbits\n.bss\n.align 5\nscratch: .space 64\n.space 65536\nstack: .space 16\nresults: .space 262144\n"


COMPILED = r"""
typedef unsigned u; typedef unsigned long long ull; typedef long long ll;
static u seed = 12345;
static u next(void) { seed = seed * 1103515245u + 12345u; return seed >> 3; }
static u *o;
static void put(u v) { *o++ = v; }
static void putd(double d) { union { double d; u w[2]; } x; x.d = d; put(x.w[0]); put(x.w[1]); }
static __attribute__((noinline)) int pick(int k, int v) {
  switch (k) { case 0: return v + 1; case 1: return v * 3; case 2: return v ^ 0x55; case 3: return v >> 2; case 4: return -v;
    case 5: return v % 7; case 6: return v / 3; case 7: return v & 15; case 8: return v | 256; case 9: return ~v; default: return 0; }
}
static int up(int x) { return x + 1; }
static int twice(int x) { return x * 2; }
static int (*const table[])(int) = {up, twice, up};
static __attribute__((noinline)) void sort(int *a, int n) {
  if (n < 2) return;
  int p = a[n / 2], i = 0, j = n - 1;
  for (;; i++, j--) { while (a[i] < p) i++; while (a[j] > p) j--; if (i >= j) break; int t = a[i]; a[i] = a[j]; a[j] = t; }
  sort(a, i); sort(a + i, n - i);
}
u *compiled(u *out) {
  static int a[300]; static double m[6][6]; static float q[64];
  o = out;
  for (int i = 0; i < 300; i++) a[i] = (int)next() - 200000000;
  sort(a, 300);
  for (int i = 0; i < 300; i += 7) put((u)a[i]);
  for (int i = 0; i < 64; i++) put((u)pick(i % 12, (int)next() - 100000000));
  for (int i = 0; i < 12; i++) put((u)table[i % 3]((int)next()));
  for (int i = 0; i < 30; i++) { ull x = (ull)next() << 31 ^ next(); ull y = next() % 9999991u + 1; ull d = x / y; ll s = (ll)x * (ll)(i - 9) / 77; put((u)d); put((u)(d >> 32)); put((u)(x % y)); put((u)s); put((u)(x >> i)); }
  for (int i = 0; i < 36; i++) m[i / 6][i % 6] = (double)(int)(next() % 1000) / 7.0 - 50;
  for (int k = 0; k < 6; k++) for (int i = k + 1; i < 6; i++) { double f = m[i][k] / m[k][k]; for (int j = k; j < 6; j++) m[i][j] -= f * m[k][j]; }
  for (int i = 0; i < 36; i++) putd(m[i / 6][i % 6]);
  for (int i = 0; i < 64; i++) q[i] = (float)(next() % 5000) * .01f;
  float s = 0; for (int i = 0; i < 64; i++) { s += q[i] * q[63 - i]; union { float f; u w; } x; x.f = __builtin_sqrtf(s); put(x.w); put((u)(int)(s / 3)); }
  return o;
}
"""


def main():
    root = pathlib.Path(__file__).resolve().parent.parent
    with tempfile.TemporaryDirectory() as d:
        d = pathlib.Path(d)
        (d / "a.s").write_text(assembly())
        (d / "b.c").write_text(COMPILED)
        run = lambda *a: subprocess.run(a, check=True, cwd=d)
        flags = ["-m4", "-ml", "-O2", "-ffreestanding", "-fno-pic", "-fno-builtin", "-ffp-contract=off", "-fno-math-errno", "-fno-stack-protector"]
        run("sh4-linux-gnu-gcc", *flags, "-nostdlib", "-static", "-Wl,--build-id=none", f"-Wl,-Ttext={BASE:#x}", "a.s", "b.c", "-lgcc", "-o", "t")
        run("sh4-linux-gnu-objcopy", "-O", "binary", "-j", ".text", "-j", ".rodata", "-j", ".data", "-j", ".got", "t", "t.bin")
        want = subprocess.run(["qemu-sh4", "t"], check=True, capture_output=True, cwd=d).stdout
        program = (d / "t.bin").read_bytes()
        names = subprocess.run(["sh4-linux-gnu-nm", "t"], check=True, capture_output=True, text=True, cwd=d).stdout
    # libgcc reaches this helper through its GOT offset, which no scan of the image shows. A pointer at the end names it.
    helper = next(int(line.split()[0], 16) for line in names.splitlines() if line.endswith("__udiv_qrnnd_16"))
    program += bytes(-len(program) % 4) + struct.pack("<I", helper)
    want = bytearray(want)
    corrected = 0
    for at, value in answers:
        corrected += struct.unpack_from("<I", want, 4 * at)[0] != value
        struct.pack_into("<I", want, 4 * at, value)
    print(corrected, "answers of QEMU replaced by the manual's")
    want = bytes(want)
    for name, data in (("program", program), ("expected", want)):
        data += bytes(-len(data) % 4)
        words = struct.unpack(f"<{len(data) // 4}I", data)
        lines = [",".join(f"0x{w:x}" for w in words[i:i + 12]) for i in range(0, len(words), 12)]
        (root / "tests" / f"sh4_oracle_{name}.inc").write_text("// Made by tools/sh4_oracle.py. Do not edit.\n" + ",\n".join(lines) + "\n")
    print(len(program), "bytes of program,", len(want) // 4, "result words")


if __name__ == "__main__":
    sys.exit(main())
