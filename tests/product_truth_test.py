#!/usr/bin/env python3
"""Tests for tools/check_product_truth.py: the real tree is clean and each rule rejects its own malformed fixture.

Public files only: no network, no external repository, no commercial image.
"""
import copy
import importlib.util
import json
import pathlib
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("check_product_truth", ROOT / "tools" / "check_product_truth.py")
gate = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gate)

LEDGER = json.loads((ROOT / gate.LEDGER_PATH).read_text(encoding="utf-8"))


def mutated(edit):
    ledger = copy.deepcopy(LEDGER)
    edit(ledger)
    return gate.validate_ledger(ledger, ROOT)


def game(ledger, game_id):
    return next(g for g in ledger["games"] if g["id"] == game_id)


class RealTreeTest(unittest.TestCase):
    def test_repository_is_clean(self):
        self.assertEqual(gate.run(ROOT), [])

    def test_human_completion_is_not_an_independent_run(self):
        for entry in LEDGER["games"]:
            if entry["execution_level"] == "completed":
                categories = {e["category"] for e in entry["evidence"]}
                self.assertIn("maintainer_reported_playthrough", categories, entry["id"])
                self.assertNotIn("independently_reproduced_completion", categories, entry["id"])


class LedgerRulesTest(unittest.TestCase):
    def assertRejected(self, edit, fragment):
        problems = mutated(edit)
        self.assertTrue(any(fragment in p for p in problems), f"{fragment!r} not in {problems}")

    def test_unknown_top_level_key(self):
        self.assertRejected(lambda l: l.update(extra=1), "unknown key 'extra'")

    def test_unsupported_platform_status(self):
        self.assertRejected(lambda l: l["platforms"][0].update(status="shipping"), "unsupported status")

    def test_planned_platform_cannot_claim_capabilities(self):
        def edit(l):
            next(p for p in l["platforms"] if p["status"] == "planned")["capabilities"] = ["plays games"]
        self.assertRejected(edit, "planned platform must not list capabilities")

    def test_unsupported_execution_level(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2").update(execution_level="perfect"), "unsupported execution_level")

    def test_unsupported_evidence_category(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2")["evidence"][0].update(category="vibes"), "unsupported evidence category")

    def test_automated_evidence_cannot_prove_playable(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2")["evidence"][0].update(category="automated_gameplay_route"), "is not supported by its evidence")

    def test_completed_needs_human_or_independent_evidence(self):
        def edit(l):
            g = game(l, "sega_cd-sonic-cd")
            g["evidence"] = [e for e in g["evidence"] if e["category"] == "reference_comparison"]
        self.assertRejected(edit, "execution_level 'completed' is not supported")

    def test_unknown_level_contradicts_evidence(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2").update(execution_level="unknown"), "contradicts non-empty evidence")

    def test_untested_evidence_cannot_support_a_level(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2")["evidence"][0].update(category="untested"), "execution_level")

    def test_human_completion_must_list_unknown_conditions(self):
        self.assertRejected(lambda l: game(l, "sega_cd-sonic-cd").pop("unknown_conditions"), "must list unknown_conditions")

    def test_game_on_planned_platform(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2").update(platform="game_gear"), "planned platform")

    def test_patched_input_is_not_a_game_entry(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2").update(input="modified"), "must use original input")

    def test_broken_documentation_reference(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2")["evidence"][0].update(refs=["docs/does-not-exist.md"]), "broken evidence reference")

    def test_missing_adr_reference(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2")["evidence"][0].update(refs=["ADR 9999"]), "broken evidence reference")

    def test_traversal_reference_is_refused(self):
        self.assertRejected(lambda l: game(l, "genesis-sonic-2")["evidence"][0].update(refs=["../outside.md"]), "broken evidence reference")

    def test_duplicate_ids(self):
        self.assertRejected(lambda l: l["games"].append(copy.deepcopy(l["games"][0])), "games: duplicate id")

    def test_patch_package_cannot_claim_release_without_asset(self):
        self.assertRejected(lambda l: l["patch_packages"][0].update(distribution="release"), "requires an actual release asset")

    def test_patch_package_must_state_what_was_not_tested(self):
        self.assertRejected(lambda l: l["patch_packages"][0].update(untested=[]), "untested must not be empty")

    def test_feature_release_must_be_latest_release(self):
        self.assertRejected(lambda l: l["features"][0].update(released_in="v9.9.9"), "released_in must be null or")

    def test_feature_unknown_platform(self):
        self.assertRejected(lambda l: l["features"][0].update(platforms=["dreamcast"]), "known platform ids")

    def test_feature_status_values(self):
        self.assertRejected(lambda l: l["features"][0].update(status="done"), "unsupported status")


class ShowcaseRulesTest(unittest.TestCase):
    def run_case(self, files):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            d = root / gate.SHOWCASE_DIR
            d.mkdir(parents=True)
            for name, data in files.items():
                (d / name).write_bytes(data)
            return gate.check_showcase(root)

    def test_listed_small_png_is_accepted(self):
        import struct
        png = b"\x89PNG\r\n\x1a\n" + b"\0\0\0\rIHDR" + struct.pack(">II", *gate.SHOWCASE_SIZES[1])
        self.assertEqual(self.run_case({"a.png": png, "README.md": b"| `a.png` |"}), [])
        self.assertTrue(any("must be" in p for p in self.run_case({"a.png": png[:16] + struct.pack(">II", 10, 10), "README.md": b"| `a.png` |"})))

    def test_unlisted_oversize_and_wrong_type_are_rejected(self):
        problems = self.run_case({"a.png": b"x" * (gate.SHOWCASE_MAX_BYTES + 1), "b.bmp": b"x", "README.md": b"| `a.png` |"})
        self.assertTrue(any("larger than" in p for p in problems) and any("only PNG" in p for p in problems) and any("not listed" in p for p in problems), problems)

    def test_images_need_provenance_readme_and_count_limit(self):
        self.assertTrue(any("provenance" in p for p in self.run_case({"a.png": b"x"})))
        many = {f"{i}.png": b"x" for i in range(gate.SHOWCASE_MAX_FILES + 1)}
        many["README.md"] = " ".join(f"`{i}.png`" for i in range(gate.SHOWCASE_MAX_FILES + 1)).encode()
        self.assertTrue(any("more than" in p for p in self.run_case(many)))


class DocumentRulesTest(unittest.TestCase):
    def test_legacy_assertions_are_rejected(self):
        samples = {
            "a.md": "There is no key remapping yet.",
            "b.md": "Generated-native Z80 execution is **not** implemented yet.",
            "c.md": "there are no FM or PSG sounds (the Z80 does not execute)",
            "d.md": "No sound is available for Sega CD.",
            "e.md": "a second title has only **experimental observations**",
            "f.md": "| [Master System](master-system/README.md) | no | none |",
            "g.md": "See /home/user/private/patches",
            "h.md": "A human run that was independently validated completion.",
        }
        problems = gate.check_forbidden(samples)
        for name in samples:
            self.assertTrue(any(p.startswith(name) for p in problems), f"{name} accepted: {problems}")

    def test_current_wording_is_accepted(self):
        self.assertEqual(gate.check_forbidden({"a.md": "Remap keys and gamepad buttons on the Controls page. Sega CD saves persist."}), [])

    def test_broken_local_link_is_found(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "good.md").write_text("ok", encoding="utf-8")
            (root / "README.md").write_text("[a](good.md) [b](missing.md) [c](https://example.invalid/x) ![e](img/none.png)\n```\n[f](ignored-in-fence.md)\n```\n", encoding="utf-8")
            problems = gate.check_links(root, ("README.md",))
        self.assertEqual(len(problems), 2, problems)
        self.assertTrue(any("missing.md" in p for p in problems) and any("none.png" in p for p in problems))

    def test_broken_anchor_and_traversal_link_are_found(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "README.md").write_text("# Real heading **(x)**\n[a](#real-heading-x) [b](#nope) [c](../../docs/x.md) [d](../../releases)\n", encoding="utf-8")
            problems = gate.check_links(root, ("README.md",))
        self.assertEqual(len(problems), 2, problems)
        self.assertTrue(any("#nope" in p for p in problems) and any("x.md" in p for p in problems))

    def test_ledger_and_status_pages_must_agree(self):
        texts = {
            "README.md": "Sonic CD ... (no ledger link, no release)",
            "platforms/README.md": "| [Genesis / Mega Drive](g) | yes | x |\n| [Master System](m) | no | x |\n| [Game Gear](s) | yes | x |\n",
        }
        problems = gate.check_consistency(LEDGER, texts)
        for fragment in ("must link the compatibility ledger", "latest published release", "maintainer-reported", "master system is implemented", "game gear is planned"):
            self.assertTrue(any(fragment in p for p in problems), f"{fragment!r} not in {problems}")


MATRIX = json.loads((ROOT / gate.MATRIX_PATH).read_text(encoding="utf-8"))


def matrix_problems(edit):
    matrix = copy.deepcopy(MATRIX)
    edit(matrix)
    return gate.validate_mod_matrix(matrix, ROOT)


def matrix_row(matrix, platform, capability):
    return next(r for r in matrix["rows"] if r["platform"] == platform and r["capability"] == capability)


class ModMatrixRulesTest(unittest.TestCase):
    def assertRejected(self, edit, fragment):
        problems = matrix_problems(edit)
        self.assertTrue(any(fragment in p for p in problems), f"{fragment!r} not in {problems}")

    def test_real_matrix_is_valid_and_complete(self):
        self.assertEqual(gate.validate_mod_matrix(MATRIX, ROOT), [])
        self.assertEqual(len(MATRIX["rows"]), len(MATRIX["platforms"]) * len(MATRIX["capabilities"]))
        self.assertEqual(gate.check_mod_matrix_doc(ROOT, MATRIX), [])

    def test_supported_without_test_evidence_fails(self):
        def edit(m):
            row = matrix_row(m, "sega_cd", "function-hooks")   # a row without test evidence (Sega CD graphics-hud has cited tests since SEG-148-T015)
            row["level"] = "supported-with-limitations"
        self.assertRejected(edit, "requires cited test evidence")

    def test_supported_and_tested_without_test_evidence_fails(self):
        def edit(m):
            matrix_row(m, "sega_cd", "mod-composition")["level"] = "supported-and-tested"
        self.assertRejected(edit, "requires cited test evidence")

    def test_unsupported_row_cannot_cite_a_passing_test(self):
        def edit(m):
            matrix_row(m, "sega_cd", "mod-composition")["existing_tests"] = ["tests/segapatch_package_test.py"]
        self.assertRejected(edit, "unsupported row must not cite")

    def test_external_evidence_is_narrow(self):
        run = "https://github.com/marinocg/segarecomp-patches/actions/runs/46665338110"

        def row(m):
            return matrix_row(m, "master_system", "public-docs-distribution")

        self.assertEqual(matrix_problems(lambda m: None), [])
        self.assertRejected(lambda m: row(m).pop("external_evidence"), "requires cited test evidence")
        for bad in ([], ["https://github.com/someone/else/actions/runs/1"], [run + "/../2"], [run + "?x=1"], ["docs/product/mod-support-matrix.md"], run):
            self.assertRejected(lambda m, bad=bad: row(m).update(external_evidence=bad), "patches-repository workflow run URLs")
        self.assertRejected(lambda m: matrix_row(m, "genesis", "package-identity-build").update(external_evidence=[run]), "only for public-docs-distribution")
        self.assertRejected(lambda m: row(m).update(level="unsupported"), "unsupported row must not cite")

    def test_cited_test_must_exist(self):
        def edit(m):
            matrix_row(m, "genesis", "package-identity-build")["existing_tests"] = ["tests/no_such_test.py"]
        self.assertRejected(edit, "not an existing test file")

    def test_cited_file_must_be_a_named_test(self):
        for bad in ("tests/CMakeLists.txt", "tests/../README.md"):
            def edit(m, bad=bad):
                matrix_row(m, "genesis", "package-identity-build")["existing_tests"] = [bad]
            self.assertRejected(edit, "not an existing test file")

    def test_evidence_must_resolve(self):
        def edit(m):
            matrix_row(m, "genesis", "package-identity-build")["evidence"] = ["docs/no/such.md"]
        self.assertRejected(edit, "broken evidence reference")

    def test_missing_row_and_duplicate_row(self):
        self.assertRejected(lambda m: m["rows"].pop(), "missing row")
        self.assertRejected(lambda m: m["rows"].append(copy.deepcopy(m["rows"][0])), "duplicate row")

    def test_unknown_level_and_target(self):
        self.assertRejected(lambda m: m["rows"][0].update(level="shipping"), "unsupported level")
        self.assertRejected(lambda m: m["rows"][0].update(beta_target="great"), "unsupported beta_target")

    def test_every_row_needs_an_owner(self):
        self.assertRejected(lambda m: m["rows"][0].update(planned_owner="someone"), "planned_owner")

    def test_spike_gated_names_its_gate(self):
        def edit(m):
            del matrix_row(m, "genesis", "function-hooks")["gate"]
        self.assertRejected(edit, "must name its gate task")

    def test_unknown_key_is_refused(self):
        self.assertRejected(lambda m: m.update(extra=1), "unknown key 'extra'")

    def test_rendered_page_must_match(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "docs" / "product").mkdir(parents=True)
            page = (ROOT / gate.MATRIX_DOC).read_text(encoding="utf-8").replace("unsupported | experimental", "supported-and-tested | experimental", 1)
            (root / gate.MATRIX_DOC).write_text(page, encoding="utf-8")
            problems = gate.check_mod_matrix_doc(root, MATRIX)
            self.assertTrue(any("differs from the matrix" in p for p in problems), problems)
            (root / gate.MATRIX_DOC).write_text("no markers", encoding="utf-8")
            self.assertTrue(any("markers" in p for p in gate.check_mod_matrix_doc(root, MATRIX)))

    def test_render_is_deterministic(self):
        self.assertEqual(gate.render_mod_matrix(MATRIX), gate.render_mod_matrix(copy.deepcopy(MATRIX)))


if __name__ == "__main__":
    unittest.main()
