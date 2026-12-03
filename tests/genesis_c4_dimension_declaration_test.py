#!/usr/bin/env python3
"""SEG-153-T004: every C4 lowering dimension the C11 emitter can name is declared, handled and reportable.

Reproduced defect (SEG-153-T002 baseline): the emitter named an enumerator (MULU missing-fact) that the runtime header never declared, so the
generated C failed to compile. The structural audit below covers the whole class: emitter literals vs header declarations vs the runtime
family switch vs the bridge report whitelist, pins every pre-existing enumerator identity, and compiles a translation unit that references every
emitter-named dimension (the exact shape of the original failure).
"""
from __future__ import annotations

import hashlib
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 and pathlib.Path(sys.argv[1]).is_dir() else pathlib.Path(__file__).resolve().parents[1]
CC = sys.argv[2] if len(sys.argv) > 2 else "cc"
HEADER = ROOT / "platforms/genesis/runtime/runtime.h"
RUNTIME_C = ROOT / "platforms/genesis/runtime/runtime.c"
FRONTEND = ROOT / "libs/codegen/c11/src/frontend.cpp"
BRIDGE = ROOT / "tools/genesis_startup_bridge.py"
PREFIX = "GENESIS_C4_LOWERING_DIMENSIONS_"
# Identity pin: sha256 of the sorted "name=value" lines of every enumerator with value <= 73 (the set that existed before SEG-153-T004).
BASELINE_IDENTITY = "39f5614dca2bceb8cfe3f15171d8bf4e73c854a6fa9b9e9dfbbf8b7ec3085485"


def declared(header: str) -> list[tuple[str, int]]:
    end = header.index("} GenesisC4LoweringDimensions;")
    body = re.sub(r"/\*.*?\*/", "", header[header.rfind("typedef enum", 0, end):end], flags=re.S)
    return [(n, int(v)) for n, v in re.findall(r"(" + PREFIX + r"[A-Z0-9_]+)\s*=\s*(\d+)", body)]


def audit(header: str, frontend: str, runtime_c: str, bridge: str) -> list[str]:
    problems = []
    decl = declared(header)
    names = [n for n, _ in decl]
    values = [v for _, v in decl]
    if len(set(names)) != len(names):
        problems.append("duplicate enumerator name")
    if len(set(values)) != len(values):
        problems.append("duplicate enumerator value")
    emitted = set(re.findall(r'"(' + PREFIX + r'[A-Z0-9_]+)"', frontend))
    for n in sorted(emitted - set(names)):
        problems.append("emitter names an undeclared dimension: " + n)
    handled = dict(re.findall(r"case (" + PREFIX + r'[A-Z0-9_]+):\s*\*family = "([a-z0-9_]+)"', runtime_c))
    handled.update(dict(re.findall(r"case (" + PREFIX + r'[A-Z0-9_]+):\s*\n\s*\*family = "([a-z0-9_]+)"', runtime_c)))
    for n in names:
        if n.endswith("_NONE"):
            continue
        if n not in handled:
            problems.append("declared dimension has no runtime family: " + n)
    whitelist = set(re.findall(r'\{"family": "([a-z0-9_]+)"\}', bridge))
    for n, fam in handled.items():
        if fam not in whitelist:
            problems.append("runtime family missing from the bridge report whitelist: " + fam)
    return problems


class DimensionDeclarationTest(unittest.TestCase):
    def setUp(self):
        self.header = HEADER.read_text()
        self.frontend = FRONTEND.read_text()
        self.runtime_c = RUNTIME_C.read_text()
        self.bridge = BRIDGE.read_text()

    def test_real_tree_has_no_problems(self):
        self.assertEqual(audit(self.header, self.frontend, self.runtime_c, self.bridge), [])

    def test_audit_detects_each_defect_class(self):
        # negative: the emitter names a dimension the header does not declare (the original MULU defect)
        mutated = self.header.replace("GENESIS_C4_LOWERING_DIMENSIONS_MULU_MISSING_FACT = 75,", "")
        self.assertTrue(any("MULU_MISSING_FACT" in p for p in audit(mutated, self.frontend, self.runtime_c, self.bridge)))
        # negative: a declared dimension without a runtime family
        bad_runtime = self.runtime_c.replace('*family = "divu_missing_fact"; return 1;', "return 0;")
        self.assertTrue(any("DIVU_MISSING_FACT" in p for p in audit(self.header, self.frontend, bad_runtime, self.bridge)))
        # negative: a family the bridge would reject
        bad_bridge = self.bridge.replace('{"family": "mulu_missing_fact"},', "")
        self.assertTrue(any("mulu_missing_fact" in p for p in audit(self.header, self.frontend, self.runtime_c, bad_bridge)))
        # negative: duplicate value
        dup = self.header.replace("MULU_AUTO_UPDATE = 74", "MULU_AUTO_UPDATE = 73")
        self.assertTrue(any("duplicate enumerator value" in p for p in audit(dup, self.frontend, self.runtime_c, self.bridge)))

    def test_pre_existing_identities_are_unchanged(self):
        base = sorted([x for x in declared(self.header) if x[1] <= 73], key=lambda x: x[1])
        self.assertEqual(len(base), 73)
        self.assertEqual(hashlib.sha256("".join(f"{n}={v}\n" for n, v in base).encode()).hexdigest(), BASELINE_IDENTITY)

    def test_both_mulu_and_every_audited_dimension_are_declared(self):
        names = {n for n, _ in declared(self.header)}
        for n in ("MULU_AUTO_UPDATE", "MULU_MISSING_FACT", "DIVS_AUTO_UPDATE", "DIVS_MISSING_FACT", "DIVU_AUTO_UPDATE", "DIVU_MISSING_FACT",
                  "ADD_IMMEDIATE_MISSING_FACT", "SHIFT_ROTATE_MEMORY_MISSING_FACT"):
            self.assertIn(PREFIX + n, names)

    def compile_unit(self, header_dir: pathlib.Path):
        emitted = sorted(set(re.findall(r'"(' + PREFIX + r'[A-Z0-9_]+)"', self.frontend)))
        src = '#include "runtime.h"\nconst GenesisC4LoweringDimensions genesis_t004_emitted[] = {  /* external linkage: clang -fsyntax-only warns on an unused static */\n' + "".join(f"  {n},\n" for n in emitted) + \
              "};\nint genesis_t004_count(void) { return (int)(sizeof genesis_t004_emitted / sizeof genesis_t004_emitted[0]); }\n"
        with tempfile.TemporaryDirectory() as d:
            unit = pathlib.Path(d) / "unit.c"
            unit.write_text(src)
            return subprocess.run([CC, "-std=c11", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", "-I", str(header_dir), str(unit)], capture_output=True, text=True)

    def test_every_emitter_named_dimension_compiles_as_c11(self):
        done = self.compile_unit(HEADER.parent)
        self.assertEqual(done.returncode, 0, done.stderr[-600:])

    def test_the_original_failure_reproduces_without_the_declarations(self):
        with tempfile.TemporaryDirectory() as d:
            shadow = pathlib.Path(d)
            # a header copy with the pre-fix declaration set: the compile failure the baseline recorded
            original = re.sub(r"  GENESIS_C4_LOWERING_DIMENSIONS_MULU_AUTO_UPDATE = 74,.*?SHIFT_ROTATE_MEMORY_MISSING_FACT = 81,\n", "", self.header, flags=re.S)
            self.assertNotIn("MULU_MISSING_FACT", original)
            # keep every quoted include resolvable from the shadow copy by rewriting it to an absolute path in the source tree
            src_dir = HEADER.parent
            text = re.sub(r'#include "([^"]+)"', lambda m: '#include "' + str((src_dir / m.group(1)).resolve()) + '"', original)
            (shadow / "runtime.h").write_text(text)
            done = self.compile_unit(shadow)
            self.assertNotEqual(done.returncode, 0)
            self.assertIn("MULU_MISSING_FACT", done.stderr)


if __name__ == "__main__":
    sys.argv = [sys.argv[0]]
    unittest.main()
