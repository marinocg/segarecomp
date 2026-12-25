"""Exhaustive SH7604 catalog and strict C11 replay. Print JSON only after native verification."""
from collections import Counter
import re
import hashlib
import itertools
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import sh2_probes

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


# Hitachi SH-1/SH-2 Programming Manual, 1996-09-03, table 7.2.
# Isolated issue states. The second value is the taken path, excluding its slot.
COST_GROUPS = {
    (2, 2): "bra braf bsr bsrf jmp jsr rts mul.l dmuls.l dmulu.l stc.l.sr stc.l.gbr stc.l.vbr",
    (3, 3): "mac.w mac.l and.b or.b xor.b tst.b ldc.l.sr ldc.l.gbr ldc.l.vbr sleep",
    (4, 4): "tas.b rte",
    (8, 8): "trapa",
    (1, 3): "bt bf",
    (1, 2): "bt/s bf/s",
}
NOMINAL = dict.fromkeys(BASELINE, (1, 1))
for costs, names in COST_GROUPS.items():
    NOMINAL.update(dict.fromkeys(names.split(), costs))

# These contexts require separate evidence before machine timing qualification.
OPEN_TIMING = [
    "fetch/data contention and cache visibility",
    "load successors outside the basic GPR interlock profile",
    "multiplier interlocks and dependent MAC transfers",
    "physical wait states and arbitration",
    "reset and physical wake latency",
    "hardware exception and interrupt latency",
]
CONTEXTS = {
    "branches": "table 7.2, both outcomes and separate delayed slot",
    "load-use": "section 7.5 figure 7.9, one-state IF and MA",
    "events": "figures 7.93-97, nominal issue distance and sleeping poll",
    "load-matrix": "section 7.5, 150 memory/literal rows plus slot handoff",
    "multiplier": "SH-2 figures 7.23-44, 7.53-73 and 7.88, 252 fixed-access rows",
    "event-edges": "figures 7.93-97, accepted boundary to handler entry plus waits",
    "pairs": "table 7.2, isolated MAC.L plus synthetic waits",
}


def check_word(name, expected, slot, lifted, costs):
    legal = expected in BASELINE
    if (name != expected or lifted != legal or slot != (legal and name not in NO_SLOT)
            or costs != NOMINAL.get(expected, (0, 0))):
        raise ValueError(f"{expected}: got {name}, slot={slot}, lifted={lifted}, states={costs}")


def check_trials(cases, blocks, expected):
    counts = Counter()
    if len(cases) != len(blocks):
        raise ValueError("missing oracle case")
    for pair, block in zip(cases, blocks):
        header, *trials = block.splitlines()
        if header != pair or len(trials) != 8:
            raise ValueError(f"missing independent evidence for {pair}")
        first, second = [expected[int(w, 16)] for w in pair.split()]
        for trial, line in enumerate(trials):
            # The input seed alternates T. The corpus uses NOP as padding.
            taken = (first in {"bt", "bt/s"} and trial % 2 == 1 or
                     first in {"bf", "bf/s"} and trial % 2 == 0)
            states = NOMINAL[first][int(taken)]
            steps = 1 if second == "nop" else 2
            if steps == 2:
                states += NOMINAL[second][0]
            if not line.startswith(f"{{{steps},{states},"):
                raise ValueError(f"oracle timing disagreement for {pair} trial {trial}")
            counts[first] += 1
    return counts


def emitted_forms(generated):
    # Inspect the actual generated cases, including diagnostic-only holes.
    pattern = rb"case (\d+)u: \{ /\* \+\d+ (\S*) \*/"
    return [(int(pc), form.decode("ascii")) for path, data in generated.items()
            if path.endswith(".c") for pc, form in re.findall(pattern, data)]


def reject_mutations(tested, implemented, cases, blocks, expected):
    probes = [
        lambda: ratchet(tested - {"add"}, implemented),
        lambda: ratchet((tested - {"mov"}) | {"substitute"}, implemented),
        lambda: ratchet(tested, implemented - {"rte"}),
        lambda: check_trials(cases, blocks[:-1], expected),
        lambda: check_word("nop", "variant", True, True, (1, 1)),
        lambda: check_word("bt/s", "bt/s", False, True, (1, 3)),
    ]
    for probe in probes:
        try:
            probe()
        except ValueError:
            continue
        raise AssertionError("SH-2 qualification accepted a broken matrix")


def ratchet(tested, implemented):
    if tested != BASELINE or implemented != BASELINE or len(BASELINE) != 142:
        raise ValueError("lost independent SH-2 coverage or missing lowering")


def catalog(exe, replay_output, generated, counts):
    expected = {}
    for line in (HERE/"sh2_forms.txt").read_text().splitlines():
        if line.startswith("#"):
            continue
        pattern, name = line.split()
        for digits in itertools.product(*("0123456789abcdef" if c == "?" else c for c in pattern)):
            word = int("".join(digits), 16)
            if word in expected:
                raise ValueError(f"duplicate encoding {word:04x}")
            expected[word] = name
    shared = subprocess.check_output([exe, "--shared"], timeout=60).decode().split()
    if shared != ["65536", "65536"]:
        raise ValueError(f"a word has no position-independent body: {shared}")
    rows = subprocess.check_output([exe, "--catalog"], timeout=20).decode().splitlines()
    if len(rows) != 65536:
        raise ValueError("incomplete SH7604 word space")
    legal = Counter(name for name in expected.values() if name != "variant")
    implemented = set()
    words = Counter()
    for word, row in enumerate(rows):
        name, slot, lifted, normal, taken = row.split()
        try:
            check_word(name, expected.get(word, "reserved"), int(slot), int(lifted),
                       (int(normal), int(taken)))
        except ValueError as exc:
            raise ValueError(f"word {word:04x}: {exc}") from exc
        if int(lifted):
            implemented.add(name)
            words[name] += 1
    if sum(legal.values()) != 53752 or words != legal or set(NOMINAL) != BASELINE:
        raise ValueError("unexpected legal word count or timing identity")
    candidates, admitted = map(int, counts.split())
    emitted = emitted_forms(generated)
    entries = Counter(form for _, form in emitted if form)
    if len(emitted) != candidates or sum(entries.values()) != admitted or set(entries) != BASELINE:
        raise ValueError("generated native entries disagree with admission")
    cases = (HERE/"sh2_oracle.txt").read_text().splitlines()
    # Protect the original program order, which determines the seed and guest PC.
    prefix = ("\n".join(cases[:217]) + "\n").encode()
    if hashlib.sha256(prefix).hexdigest() != "3cdd6cd1e95b3b0d3aa8d055f31dbf14cf1a326e1c3d69ad1579397095520f68":
        raise ValueError("lost or reordered pinned oracle input")
    blocks = (HERE/"sh2_oracle_expected.inc").read_text().split("// ")[1:]
    trials = check_trials(cases, blocks, expected)
    if f"oracle trials {sum(trials.values())}".encode() not in replay_output.splitlines():
        raise ValueError("native replay count differs from independent cases")
    oracle_entries = {pc: form for pc, form in emitted if 0x06010000 <= pc < 0x06020000}
    for index, pair in enumerate(cases):
        for offset, word in enumerate(pair.split()):
            if oracle_entries.get(0x06010000 + index * 4 + offset * 2) != expected[int(word, 16)]:
                raise ValueError(f"unmatched native replay entry {index}/{offset}")
    tested = set(trials)
    oracle_forms = len(tested)
    # SLEEP wake-up is checked against the hardware manual in the native fixture.
    if tested != BASELINE - {"sleep"} or b"SH7604 sleep/wake and event replay passed" not in replay_output:
        raise ValueError("incomplete Yabause or manual replay")
    tested.add("sleep")
    ratchet(tested, implemented)
    reject_mutations(tested, implemented, cases, blocks, expected)
    contexts = {line[7:] for line in replay_output.decode().splitlines() if line.startswith("timing ")}
    if contexts != set(CONTEXTS):
        raise ValueError("missing native timing context")
    if replay_output.splitlines().count(b"dual 41 42 41 42") != 2:
        raise ValueError("missing dual-instance or split replay")
    matrix = {name: dict(words=words[name], emitted_entries=entries[name],
                         oracle_trials=trials[name], nominal_states=NOMINAL[name],
                         evidence="Yabause" if trials[name] else "SH7604 section 14.3")
              for name in sorted(BASELINE)}
    exceptions = ["trap", "illegal", "illegal slot", "address", "NMI", "IRQ"]
    return dict(dual_instance_replays=2, matrix=matrix, timing_contexts=CONTEXTS, open_timing=OPEN_TIMING,
                oracle_cases=sum(trials.values()), words=len(rows), legal=sum(legal.values()),
                reserved_or_illegal=len(rows)-sum(legal.values()),
                variant_exclusions_in_illegal=sum(n == "variant" for n in expected.values()),
                unresolved_words=0, legal_unimplemented_words=sum((legal - words).values()),
                legal_forms=len(words), classified_words=len(rows),
                semantic_forms=len(implemented), semantic_words=sum(words.values()),
                independently_replayed_forms=sorted(tested), generated_c11_fixture_forms=len(entries),
                aot_admitted_fixture_forms=len(entries), nominal_cycle_oracle_forms=oracle_forms,
                independently_timed_forms=0, exception_entries=len(exceptions), exception_kinds=exceptions,
                slot_legality_words=len(rows), yabause_forms=oracle_forms, manual_only_forms=["sleep"],
                slot_tests=["taken", "untaken", "capture", "literal", "illegal", "unsupported",
                            "missing", "bus fault", "resume", "image mismatch", "PC mismatch",
                            "guarded indirect handoff", "TAS retry", "PR ordering", "SR write", "MAC second read fault",
                            "relative target", "RTE status", "IRQ deferral", "illegal slot vector"],
                manual_contexts=["signed 48-bit MAC.L saturation", "sleep and wake", "reset", "interrupts", "illegal and address faults"],
                exclusions=["order-sensitive MAC reads", "noncanonical saturated MAC.L input",
                            "untaken slot exception priority", "cache", "standby", "sleep in slot", "partial frame writes", "undefined data bus effects"])


def blocks(exe, cc):
    """Random code runs as blocks exactly as it does one instruction at a time (ADR 0396)."""
    with tempfile.TemporaryDirectory() as tmp:
        code, binary = Path(tmp) / "blocks.c", Path(tmp) / "blocks.exe"
        code.write_bytes(subprocess.check_output([exe, "--blocks"], timeout=30))
        subprocess.run([cc, *STRICT_C11, "-I", ROOT / "libs/codegen/c11/include", code, HERE / "sh2_blocks.c", "-o", binary],
                       check=True, timeout=300)
        subprocess.run([binary], check=True, timeout=120)


def run(exe, cc, mode=None):
    if mode not in (None, "--require-complete"):
        raise ValueError("unknown qualification mode")
    blocks(exe, cc)
    with tempfile.TemporaryDirectory() as tmp:
        d = Path(tmp)
        def generate():
            counts = subprocess.check_output([exe, d, HERE/"sh2_oracle.txt"], timeout=15)
            timing = (d / "sh2-timing.bin").read_bytes()
            if hashlib.sha256(timing).hexdigest() != "fb1af7f8926e1b0077fdeab382b3b5437060619cc601211959df0e7b929886b4":
                raise ValueError("timing probe matrix changed")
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
        if generate() != first:
            raise ValueError("nondeterministic emission")
        compile_fixture()
        if not result or result != replay():
            raise ValueError("nondeterministic replay")
        report = catalog(exe, result, first[1], first[0])
        digest = hashlib.sha256(sh2_probes.build(None).encode("ascii")).hexdigest()
        if digest != "473b78c8a49191c99fd23c7b25638a57a56f03616bad58a13c3135cc73ad9724":
            raise ValueError("SH7604 debugger probe inputs changed")
        report["probe_manifest_sha256"] = digest
        report["source_sha256"] = hashlib.sha256(b"".join(first[1][k] for k in sorted(first[1]))).hexdigest()
        report["state_sha256"] = hashlib.sha256(result).hexdigest()
        report["fixture_candidates"], report["fixture_entries"] = map(int, first[0].split())
        blocked = (report["open_timing"] or report["exclusions"] or
                   report["independently_timed_forms"] != report["legal_forms"])
        report["qualification"] = "blocked" if blocked else "complete"
        print(json.dumps(report, sort_keys=True))
        if mode and blocked:
            raise SystemExit("SH7604 completion blocked by unresolved timing or execution contexts")


if __name__ == "__main__":
    run(*sys.argv[1:])
