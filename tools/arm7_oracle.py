"""Makes the ARM7 differential test: one authored guest program, and what QEMU's user-mode ARM answers to it.

Needs arm-linux-gnueabi-gcc and qemu-arm; the test itself (tests/arm7_differential_test.c) does not. Writes
tests/arm7_oracle_program.inc (the program) and tests/arm7_oracle_expected.inc (its output). Left out because QEMU's user
mode has none of it: misaligned words, other modes and exceptions. tests/arm7_differential_test.c checks those itself.
"""
import pathlib
import random
import struct
import subprocess
import sys
import tempfile

BASE = 0x10000
rng = random.Random(7)
WORDS = [0, 1, 2, 0x7F, 0x80, 0xFF, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF, 0x12345678, 0x80000001, 31, 32, 33]
TWO, TEST, ONE = "and eor sub rsb add adc sbc rsc orr bic".split(), "tst teq cmp cmn".split(), "mov mvn".split()
CONDITIONS = "eq ne cs cc mi pl vc vs hi ls ge lt gt le".split()


def word():
    return rng.choice(WORDS) if rng.random() < .5 else rng.getrandbits(32)


def operands():
    """Every form of the second operand."""
    yield f"#{rng.getrandbits(8) << 2 * rng.randrange(12)}"
    yield "#0x80000000"
    yield "r1"
    for kind in ("lsl", "lsr", "asr", "ror"):
        yield f"r1, {kind} #{rng.randrange(1, 32)}"
        yield f"r1, {kind} r2"
        if kind in ("lsr", "asr"):
            yield f"r1, {kind} #32"
    yield "r1, rrx"


def cases():
    """(text, changes memory). r0 to r5 hold values, r8 the address of eight words of memory."""
    for s in ("", "s"):
        for op in TWO:
            for b in operands():
                yield f"{op}{s} r3, r0, {b}", 0
        for op in ONE:
            for _ in range(2):
                for b in operands():
                    yield f"{op}{s} r3, {b}", 0
        for _ in range(8):
            yield f"mul{s} r3, r0, r1", 0
            yield f"mla{s} r3, r0, r1, r4", 0
    for op in TEST:
        for b in operands():
            yield f"{op} r0, {b}", 0
    for c in CONDITIONS:
        for _ in range(4):
            yield f"cmp r0, r1\nmov{c} r3, r2\nadd{c}s r4, r4, r5", 0
            yield f"mov{c} r3, r2\nb{c} 1f\nadd r4, r4, #1\n1:", 0
    yield "add r3, pc, #8\nsub r3, r3, pc", 0
    yield "bl 1f\nadd r0, r0, #1\nb 2f\n1: add r1, r1, #2\nmov pc, lr\n2:", 0
    yield "bl 1f\nadd r0, r0, #1\nb 2f\n1: stmfd sp!, {r4, r5, lr}\nmov r4, #2\nldmfd sp!, {r4, r5, pc}\n2:", 0
    yield "and r3, r0, #3\nadd pc, pc, r3, lsl #2\nnop\nb 1f\nb 2f\nb 3f\nb 4f\n1: add r1, r1, #1\n2: add r1, r1, #2\n3: add r1, r1, #4\n4:", 0
    yield "mrs r3, cpsr\nand r3, r3, #0xf0000000\nmsr cpsr_f, r0\nmrs r4, cpsr\nand r4, r4, #0xf0000000", 0
    yield "msr cpsr_f, #0x60000000\nmovmi r3, #1\nmoveq r4, #1", 0
    for w in ("", "b"):
        for _ in range(3):
            k = rng.randrange(1, 4) * 4
            for sign in ("", "-"):
                yield f"add r6, r8, #16\nldr{w} r3, [r6, #{sign}{k}]\nstr{w} r0, [r6, #{sign}{k - 4}]\nsub r6, r6, r8", 1
                yield f"add r6, r8, #16\nldr{w} r3, [r6, #{sign}{k}]!\nstr{w} r0, [r6]\nsub r6, r6, r8", 1
                yield f"add r6, r8, #16\nldr{w} r3, [r6], #{sign}{k}\nstr{w} r0, [r6], #{sign}4\nsub r6, r6, r8", 1
                yield f"add r6, r8, #16\nmov r7, #{k // 4}\nldr{w} r3, [r6, {sign}r7, lsl #2]!\nstr{w} r0, [r6], {sign}r7, lsl #2\nsub r6, r6, r8", 1
        yield f"swp{w} r3, r0, [r8]", 1
        yield f"mov r3, r0\nswp{w} r3, r3, [r8]", 1
    yield "str r0, [r8]\nldrb r3, [r8, #1]\nldrb r4, [r8, #3]\nstrb r1, [r8, #2]", 1
    for mode in ("ia", "ib", "da", "db"):
        for _ in range(3):
            regs = sorted(rng.sample(range(6), rng.randrange(1, 4)))
            names = ", ".join(f"r{r}" for r in regs)
            for w in ("", "!"):
                yield f"add r6, r8, #16\nstm{mode} r6{w}, {{{names}}}\nsub r6, r6, r8", 1
                yield f"add r6, r8, #16\nldm{mode} r6{w}, {{{names}}}\nsub r6, r6, r8", 1


def assembly():
    # r9 points to the results. A record: r0 to r6 and the flags, then the memory if it may have changed.
    out = [".arm", ".global _start", "_start:", "ldr sp, =stack", "ldr r9, =results", "ldr r8, =scratch", "b cases",
           "load: ldr r7, [r10], #4\nmsr cpsr_f, r7\nldmia r10!, {r0-r5}\nstmdb sp!, {r0-r5, lr}\nadd r11, r8, #0\nldmia r10!, {r0-r5, r6, r7}\nstmia r11, {r0-r5, r6, r7}",
           "mov r6, #0\nmov r7, #0\nldmia sp!, {r0-r5, pc}",
           "save: stmia r9!, {r0-r6}\nmrs r7, cpsr\nand r7, r7, #0xf0000000\nstr r7, [r9], #4\nmov pc, lr",
           "dump: ldmia r8, {r0-r7}\nstmia r9!, {r0-r7}\nmov pc, lr", ".ltorg", "cases:"]
    for k, (text, memory) in enumerate(cases()):
        values = [rng.getrandbits(4) << 28] + [word() for _ in range(14)]
        text = text.replace("1f", "71f").replace("1:", "71:").replace("2f", "72f").replace("2:", "72:").replace("3f", "73f").replace("3:", "73:").replace("4f", "74f").replace("4:", "74:")
        out += ["adr r10, 5f", "bl load", "b 6f", "5: .word " + ",".join(f"{v:#x}" for v in values), "6:", text, "bl save"] + ["bl dump"] * memory
        if k % 20 == 19:
            out += ["b 7f", ".ltorg", "7:"]
    out += ["mov r0, r9", "bl compiled", "ldr r1, =results", "sub r2, r0, r1", "mov r0, #1", "mov r7, #4", "svc 0", "mov r0, #0", "mov r7, #1", "svc 0", ".ltorg"]
    return "\n".join(out) + "\n.section .note.GNU-stack,\"\",%progbits\n.bss\n.align 5\nscratch: .space 64\n.space 65536\nstack: .space 16\nresults: .space 262144\n"


COMPILED = r"""
typedef unsigned u;
static u seed = 12345;
static u next(void) { seed = seed * 1103515245u + 12345u; return seed >> 3; }
static u *o;
static void put(u v) { *o++ = v; }
static __attribute__((noinline)) int pick(int k, int v) {
  switch (k) { case 0: return v + 1; case 1: return v * 3; case 2: return v ^ 0x55; case 3: return v >> 2; case 4: return -v;
    case 5: return v & 15; case 6: return v | 256; case 7: return ~v; case 8: return v << 7; default: return 0; }
}
static __attribute__((noinline)) u divide(u a, u b) { u q = 0, r = 0; for (int i = 31; i >= 0; i--) { r = r << 1 | (a >> i & 1); if (r >= b) r -= b, q |= 1u << i; } return q; }
static __attribute__((noinline)) void sort(int *a, int n) {
  if (n < 2) return;
  int p = a[n >> 1], i = 0, j = n - 1;
  for (;; i++, j--) { while (a[i] < p) i++; while (a[j] > p) j--; if (i >= j) break; int t = a[i]; a[i] = a[j]; a[j] = t; }
  sort(a, i); sort(a + i, n - i);
}
u *compiled(u *out) {
  static int a[300]; static unsigned char text[256];
  o = out;
  for (int i = 0; i < 300; i++) a[i] = (int)next() - 200000000;
  sort(a, 300);
  for (int i = 0; i < 300; i += 7) put((u)a[i]);
  for (int i = 0; i < 60; i++) put((u)pick(i & 15, (int)next() - 100000000));
  for (int i = 0; i < 40; i++) put(divide(next(), (next() & 0xffff) + 1));
  for (int i = 0; i < 256; i++) text[i] = (unsigned char)next();
  u crc = 0xffffffffu;
  for (int i = 0; i < 256; i++) { crc ^= text[i]; for (int k = 0; k < 8; k++) crc = crc & 1 ? crc >> 1 ^ 0xedb88320u : crc >> 1; if (i % 16 == 15) put(crc); }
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
        flags = ["-march=armv4", "-marm", "-mfloat-abi=soft", "-O2", "-ffreestanding", "-fno-pic", "-fno-builtin", "-fno-stack-protector", "-fno-unwind-tables"]
        run("arm-linux-gnueabi-gcc", *flags, "-nostdlib", "-static", "-Wl,--build-id=none", f"-Wl,-Ttext={BASE:#x}", "a.s", "b.c", "-o", "t")
        run("arm-linux-gnueabi-objcopy", "-O", "binary", "-j", ".text", "-j", ".rodata", "-j", ".data", "t", "t.bin")
        want = subprocess.run(["qemu-arm", "-cpu", "arm926", "t"], check=True, capture_output=True, cwd=d).stdout
        program = (d / "t.bin").read_bytes()
    for name, data in (("program", program), ("expected", want)):
        data += bytes(-len(data) % 4)
        words = struct.unpack(f"<{len(data) // 4}I", data)
        lines = [",".join(f"0x{w:x}" for w in words[i:i + 12]) for i in range(0, len(words), 12)]
        (root / "tests" / f"arm7_oracle_{name}.inc").write_text("// Made by tools/arm7_oracle.py. Do not edit.\n" + ",\n".join(lines) + "\n")
    print(len(program), "bytes of program,", len(want) // 4, "result words")


if __name__ == "__main__":
    sys.exit(main())
