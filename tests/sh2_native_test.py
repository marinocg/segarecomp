"""Exhaustive SH7604 catalog and strict C11 replay. Print JSON only after native verification."""
import hashlib
import itertools
import json
from pathlib import Path
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
sys.path.insert(0, str(ROOT/"tools"))
from host_cc import STRICT_C11

NO_SLOT = set("bt bf bt/s bf/s bra bsr braf bsrf jmp jsr rts rte trapa".split())
# Ratchet by identity, not merely count.
BASELINE = set("""nop mov mov.imm mov.b.load mov.w.load mov.l.load mov.b.store mov.w.store
mov.l.store mov.w.pc mov.l.pc exts.b exts.w add add.imm sub and or xor cmp/eq
bt bf bt/s bf/s bra bsr jmp jsr rts mova
mov.b.pre mov.w.pre mov.l.pre mov.b.post mov.w.post mov.l.post
mov.b.index_load mov.w.index_load mov.l.index_load mov.b.index_store mov.w.index_store mov.l.index_store
mov.b.disp_load mov.w.disp_load mov.l.disp_load mov.b.disp_store mov.w.disp_store mov.l.disp_store
mov.b.gbr_load mov.w.gbr_load mov.l.gbr_load mov.b.gbr_store mov.w.gbr_store mov.l.gbr_store
addc addv subc subv neg negc cmp/eq.imm cmp/hs cmp/ge cmp/hi cmp/gt cmp/pl cmp/pz cmp/str dt movt sett clrt
swap.b swap.w xtrct extu.b extu.w not and.imm or.imm xor.imm tst tst.imm
rotl rotr rotcl rotcr shal shar shll shlr shll2 shll8 shll16 shlr2 shlr8 shlr16
and.b or.b xor.b tst.b tas.b
ldc.sr ldc.gbr ldc.vbr ldc.l.sr ldc.l.gbr ldc.l.vbr
lds.mach lds.macl lds.pr lds.l.mach lds.l.macl lds.l.pr
stc.sr stc.gbr stc.vbr stc.l.sr stc.l.gbr stc.l.vbr
sts.mach sts.macl sts.pr sts.l.mach sts.l.macl sts.l.pr
mul.l muls.w mulu.w dmuls.l dmulu.l clrmac mac.l mac.w div0s div0u div1 braf bsrf rte trapa sleep""".split())


def ratchet(tested, implemented):
    if not BASELINE <= tested <= implemented:
        raise ValueError("lost independent SH-2 coverage or missing lowering")


def catalog(exe, replay_output):
    expected = {}
    for line in (HERE/"sh2_forms.txt").read_text().splitlines():
        if line.startswith("#"):
            continue
        pattern, name = line.split()
        for digits in itertools.product(*("0123456789abcdef" if c == "?" else c for c in pattern)):
            word = int("".join(digits), 16)
            assert word not in expected
            expected[word] = name
    rows = subprocess.check_output([exe, "--catalog"], timeout=20).decode().splitlines()
    assert len(rows) == 65536
    implemented = set()
    legal = set()
    admitted = 0
    for word, row in enumerate(rows):
        name, slot, lifted = row.split()
        assert name == expected.get(word, "reserved"), (hex(word), name)
        valid = name not in {"reserved", "variant"}
        assert int(slot) == (valid and name not in NO_SLOT), hex(word)
        if valid:
            legal.add(word)
        if int(lifted):
            assert valid
            implemented.add(name)
            admitted += 1
        assert int(lifted) or name not in BASELINE
    assert len(legal) == 53752
    cases = (HERE/"sh2_oracle.txt").read_text().splitlines()
    # Protect the original program order, which determines the seed and guest PC.
    prefix = ("\n".join(cases[:217]) + "\n").encode()
    assert hashlib.sha256(prefix).hexdigest() == "3cdd6cd1e95b3b0d3aa8d055f31dbf14cf1a326e1c3d69ad1579397095520f68"
    blocks = (HERE/"sh2_oracle_expected.inc").read_text().split("// ")[1:]
    assert [block.splitlines()[0] for block in blocks] == cases
    assert all(len(block.splitlines()[1:]) == 8 for block in blocks)
    assert all(line.startswith("{") for block in blocks for line in block.splitlines()[1:])
    tested = {expected[int(line.split()[0], 16)] for line in cases}
    oracle_forms = len(tested)
    # SLEEP wake-up is checked against the hardware manual in the native fixture.
    if b"SH7604 sleep/wake and event replay passed" in replay_output:
        tested.add("sleep")
    ratchet(tested, implemented)
    for removed in ("jmp", "mov.l.pre", "mov.b.index_load", "mova", "addc", "swap.b", "shar",
                    "tas.b", "lds.l.pr", "ldc.sr", "dmuls.l", "mac.l", "div1", "bsrf", "rte", "trapa", "sleep"):
        try:
            ratchet(tested - {removed}, implemented)
        except ValueError:
            pass
        else:
            raise AssertionError(f"ratchet accepted lost {removed} evidence")
    entries = ["trap", "illegal", "illegal slot", "address", "NMI", "IRQ"]
    return dict(oracle_cases=sum(block.count("{") for block in blocks), words=len(rows), legal=len(legal), reserved_or_illegal=len(rows)-len(legal),
                variant_exclusions_in_illegal=sum(n == "variant" for n in expected.values()),
                unresolved_words=0, legal_unimplemented_words=len(legal)-admitted,
                legal_forms=len({expected[w] for w in legal}), classified_words=len(rows),
                semantic_forms=len(implemented), semantic_words=admitted,
                independently_replayed_forms=sorted(tested), generated_c11_fixture_forms=len(tested),
                aot_admitted_fixture_forms=len(tested), nominal_cycle_oracle_forms=oracle_forms,
                independently_timed_forms=0, exception_entries=len(entries), exception_kinds=entries,
                slot_legality_words=len(rows), yabause_forms=oracle_forms, manual_only_forms=["sleep"],
                slot_tests=["taken", "untaken", "capture", "literal", "illegal", "unsupported",
                            "missing", "bus fault", "resume", "image mismatch", "PC mismatch",
                            "guarded indirect handoff", "TAS retry", "PR ordering", "SR write", "MAC second read fault",
                            "relative target", "RTE status", "IRQ deferral", "illegal slot vector"],
                manual_contexts=["signed 48-bit MAC.L saturation", "sleep and wake", "reset", "interrupts", "illegal and address faults"],
                exclusions=["order-sensitive MAC reads", "noncanonical saturated MAC.L input",
                            "untaken slot exception priority", "cache", "standby", "sleep in slot", "partial frame writes", "undefined data bus effects"])


def run(exe, cc):
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        def generate():
            counts = subprocess.check_output([exe, d, HERE/"sh2_oracle.txt"], timeout=15)
            return counts, {p.name: p.read_bytes() for p in d.iterdir() if p.suffix in {".c", ".h", ".units"}}
        first = generate()
        binary = d/"probe.exe"
        def compile_fixture():
            subprocess.run([cc, *STRICT_C11, "-I", ROOT/"libs/codegen/c11/include", "-I", d,
                        *sorted(d.glob("*.c")), HERE/"sh2_native.c", "-o", binary], check=True, timeout=60)
        def replay():
            return subprocess.check_output([binary, "--instruction-budget", "6"], timeout=15)
        compile_fixture()
        result = replay()
        assert generate() == first
        compile_fixture()
        assert result and result == replay()
        report = catalog(exe, result)
        report["source_sha256"] = hashlib.sha256(b"".join(first[1][k] for k in sorted(first[1]))).hexdigest()
        report["state_sha256"] = hashlib.sha256(result).hexdigest()
        report["fixture_candidates"], report["fixture_entries"] = map(int, first[0].split())
        print(json.dumps(report, sort_keys=True))


if __name__ == "__main__":
    run(*sys.argv[1:])
