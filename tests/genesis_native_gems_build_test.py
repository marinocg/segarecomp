#!/usr/bin/env python3
"""ADR 0291: the build-time sound-implementation contract of `segarecomp build`, on project-authored synthetic Genesis fixtures.

  * every Genesis build records WHICH audio implementation the executable has (`audio_implementation`, schema 2, in status.json): by default (`--sound-driver auto`) the
    original generated-native Z80 ("original_z80_aot", supported, or degraded by a structural code mutation with no verified replacement) - selection `automatic`;
  * `--sound-driver gems` and `--sound-driver krisalis` (developer overrides) are refused (exit 6, stage `sound-driver`, `sound_driver_unverified`, no executable) when no uploaded Z80 image is a verified
    GEMS image - an unknown driver identity is never accepted silently, and there is no fallback build; `--sound-driver original` is recorded as a developer override;
  * the AUTOMATIC selection of the replacement: a self-modifying driver whose image signature is in the catalog is built a second time with the replacement and recorded as
    `native_driver` / `automatic` / `original_aot_failure_verified_replacement` with the original AOT's failure evidence (the catalog of a temporary copy of the runtime tree is
    given the fixture's signature; the product catalog is untouched), while the same driver without a catalog entry keeps the original path;
  * the AUTOMATIC structural-alternatives pass (ADR 0291 Decision 6): a self-modifying driver the compiled structural alternatives close is rebuilt with them (supported, evidence
    recorded, `original_with_structural_alternatives`), one whose images have no admissible form stays degraded and is not rebuilt (the first pass's emitter statistics decide);
  * `--z80-alternatives 1` (compiled structural alternatives of the original path) is recorded as requested and with its statistics, and is not a replacement;
  * malformed selections are rejected, and the record is deterministic across repeated builds.
The positive case on a real driver image (replaced by the native implementation and compared with an independent reference) needs a commercial image and is
validated locally: docs/testing/genesis-native-gems-validation.md.

usage: genesis_native_gems_build_test.py <segarecomp> <cc> <cxx> <source-root> [part ...]

Every check needs whole program builds, so CTest runs four parts (default: all of them):
  record        the default record, the refused and malformed selections, requested alternatives
  alternatives  the automatic structural-alternatives pass, its injected failures, and `original`
  gems          the automatic GEMS replacement and its negatives
  krisalis      the automatic Krisalis replacement, its precedence and its negative
"""
import concurrent.futures
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

cli, cc, cxx, root = sys.argv[1], sys.argv[2], sys.argv[3], pathlib.Path(sys.argv[4]).resolve()
sys.path.insert(0, str(root / "tools"))
import genesis_z80_fixture_rom as fx  # noqa: E402

PARTS = ("record", "alternatives", "gems", "krisalis")
SELECTED = tuple(sys.argv[5:]) or PARTS
assert all(p in PARTS for p in SELECTED), SELECTED
failures = []


def check(ok, label):
    print("%-5s %s" % ("ok" if ok else "FAIL", label))
    if not ok:
        failures.append(label)


def build(rom_bytes, out, *extra, runtime=None, compiler=None):
    out.mkdir(parents=True, exist_ok=True)
    rom = out.parent / (out.name + ".md")
    rom.write_bytes(rom_bytes)
    command = [cli, "build", "--rom", str(rom), "--output", str(out), "--cc", compiler or cc, "--cxx", cxx, "--runtime-dir", str(runtime or root / "platforms" / "genesis"),
               "--optimize", "0", "--runtime-optimize", "1", "--jobs", "1", *extra]
    done = subprocess.run(command, text=True, capture_output=True, timeout=1800)
    status = json.loads((out / "status.json").read_text()) if (out / "status.json").exists() else {}
    return done, status


def alternatives_failing_compiler(directory, mode):
    """A POSIX wrapper around the real compiler that fails exactly ONE operation of the structural-alternatives second pass (ADR 0291 Decision 6) and nothing of the first pass: the
    alternatives' emitted C is the only generated Z80 source that contains `z80_live_is(`. `compile` fails the compile of such a unit; `link` fails the link of the pass program
    that contains such a unit (the materialization stage's own program)."""
    wrapper = directory / ("cc-alt-" + mode)
    body = ('#!/bin/sh\nmarked=0\nfor a in "$@"; do\n  case "$a" in\n    *.c) grep -q "z80_live_is(" "$a" 2>/dev/null && marked=1;;\n'
            '    */z80-*.o) [ -f "$a" ] && grep -q "z80_live_is" "$a" 2>/dev/null && marked=1;;\n  esac\ndone\n')
    if mode == "compile":
        body += 'if [ $marked = 1 ]; then case " $* " in *" -c "*) echo "synthetic-alt-compile-diagnostic: scripted failure" >&2; exit 1;; esac; fi\n'
    else:
        body += 'if [ $marked = 1 ]; then case " $* " in *" -c "*) ;; *) echo "synthetic-alt-link-diagnostic: scripted failure" >&2; exit 1;; esac; fi\n'
    wrapper.write_text(body + 'exec "%s" "$@"\n' % cc)
    wrapper.chmod(0o755)
    return str(wrapper)


def executable(out):
    return next((p for p in out.iterdir() if p.stem == "game" and p.is_file()), None)


def main():
    with tempfile.TemporaryDirectory(prefix="segarecomp-native-gems-") as directory:
        tmp = pathlib.Path(directory)
        multi, smc, dyn = fx.build("sound_multi_epoch"), fx.build("sound_smc"), fx.build("sound_smc_dynamic")
        jobs = {"multi": (multi, ()), "multi_again": (multi, ()), "smc": (smc, ()), "smc_gems": (smc, ("--sound-driver", "gems")),
                "multi_gems": (multi, ("--sound-driver", "gems")), "multi_alt": (multi, ("--z80-alternatives", "1")),
                "smc_original": (smc, ("--sound-driver", "original")), "smc_krisalis": (smc, ("--sound-driver", "krisalis")), "multi_krisalis": (multi, ("--sound-driver", "krisalis")),
                "dyn": (dyn, ()), "dyn_original": (dyn, ("--sound-driver", "original"))}
        needed = {"record": {"multi", "multi_again", "smc_gems", "multi_gems", "multi_alt", "smc_krisalis", "multi_krisalis"},
                  "alternatives": {"smc", "smc_original", "dyn", "dyn_original"}, "gems": {"smc"}, "krisalis": {"smc"}}   # the last two read smc's image signatures
        assert set().union(*needed.values()) == set(jobs)
        jobs = {name: job for name, job in jobs.items() if any(name in needed[p] for p in SELECTED)}
        # The pool owns parallelism here. Each build uses one worker so the
        # compiler processes do not multiply while CTest runs other suites.
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
            futures = {name: pool.submit(build, rom, tmp / name, *extra) for name, (rom, extra) in jobs.items()}
            results = {name: f.result() for name, f in futures.items()}

        if "record" in SELECTED:
            done, status = results["multi"]
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("schema") == 2 and audio.get("kind") == "original_z80_aot" and audio.get("requested") == "auto" and
                  audio.get("selection") == "automatic" and audio.get("reason") == "original_supported" and audio.get("audio_status") == "supported" and "driver" not in audio,
                  "a default build records the original generated-native Z80 as its audio implementation, selected automatically, not a replacement")
            check(audio.get("save_states") == "supported" and audio.get("native_implementation_version", 0) >= 1 and audio.get("catalog_revision", 0) >= 1,
                  "the record names the shipped replacement's implementation version, the catalog revision and the save-state capability")
            check(audio.get("structural_alternatives", {}).get("requested") is False and audio["structural_alternatives"].get("forms") == 0, "no structural alternatives were compiled")
            check(status.get("genesis_audio") == "supported", "the pre-existing genesis_audio status is unchanged for the original path")
            check(json.dumps(audio, sort_keys=True) == json.dumps(results["multi_again"][1].get("audio_implementation"), sort_keys=True), "the record is identical across repeated builds")

        if "alternatives" in SELECTED:
            # ADR 0291 Decision 6: a self-modifying driver the compiled structural alternatives close is built a second time with them, automatically, and stays the game's own driver.
            done, status = results["smc"]
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("kind") == "original_z80_aot" and audio.get("reason") == "original_with_structural_alternatives" and audio.get("selection") == "automatic" and
                  audio.get("audio_status") == "supported" and "driver" not in audio and status.get("genesis_audio") == "supported" and "z80_audio_outcome" not in status and
                  audio.get("original_aot", {}).get("outcome") == "structural_code_mismatch" and audio.get("structural_alternatives", {}).get("requested") is True and
                  audio["structural_alternatives"].get("forms", 0) > 0 and audio.get("save_states") == "supported",
                  "a self-modifying driver that the structural alternatives close is rebuilt with them automatically: supported, still the game's own driver, with the original's failure as evidence")
            check("genesis_audio=supported" in done.stdout or "genesis_audio" not in done.stdout, "the build result does not claim a degraded sound CPU")

            # a failure of the second pass is the build's failure: typed, propagated, no third build, no stale executable, no successful record
            for mode in (("compile", "link") if sys.platform != "win32" else ()):   # a POSIX shell-script compiler wrapper (as in genesis_z80_build_pipeline_test)
                out = tmp / ("alt_fail_" + mode)
                done, status = build(smc, out, compiler=alternatives_failing_compiler(tmp, mode))
                log = (out / "build.log").read_text() if (out / "build.log").exists() else ""
                check(done.returncode != 0 and status.get("status") == "failed" and "@result failed" in done.stdout and executable(out) is None and "synthetic-alt-%s-diagnostic" % mode in (log + done.stdout + done.stderr),
                      "a failed structural-alternatives second pass (%s) fails the build with its own diagnostic and leaves no executable" % mode)
                check(status.get("genesis_audio") is None and status.get("z80_audio_outcome") is None and "executable_images" not in status,
                      "and no successful or degraded sound record is written for it (%s)" % mode)
                check(log.count("second pass with the compiled structural alternatives") == 1 and "building the original driver without them" not in log,
                      "and it is not retried or replaced by another configuration (%s)" % mode)

            # ... and one whose images have no admissible form (the stored value is loaded from RAM) stays degraded WITHOUT a second build: the emitter's own statistics are the authority
            done, status = results["dyn"]
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("kind") == "original_z80_aot" and audio.get("audio_status") == "degraded" and audio.get("degraded_reason") == "structural_code_mismatch" and
                  audio.get("reason") == "no_verified_replacement" and audio.get("selection") == "automatic" and status.get("genesis_audio") == "degraded" and
                  status.get("z80_audio_outcome") == "structural_code_mismatch" and audio.get("structural_alternatives", {}).get("requested") is False and
                  audio["structural_alternatives"].get("second_pass") == "skipped_no_admissible_forms" and audio["structural_alternatives"].get("forms") == 0 and
                  audio.get("original_aot", {}).get("outcome") == "structural_code_mismatch",
                  "a structurally self-modifying driver without a verified replacement whose images have no admissible alternative forms stays the original Z80, degraded, and records that no second pass was made")
            dyn_log = (tmp / "dyn" / "build.log").read_text()
            check("no second pass" in dyn_log and "second pass with the compiled structural alternatives" not in dyn_log,
                  "the skipped second pass really did not run (the log says so and has no second-pass line)")
            done_original, status_original = results["dyn_original"]
            original = dict(status_original.get("audio_implementation", {}))
            check(done_original.returncode == 0 and original.get("selection") == "developer_override" and original.get("reason") == "developer_override" and original.get("requested") == "original" and
                  original.get("kind") == "original_z80_aot" and original.get("structural_alternatives", {}).get("requested") is False and "original_aot" not in original,
                  "--sound-driver original is recorded as a developer override and never compiles the alternatives")
            done_original, status_original = results["smc_original"]
            check(done_original.returncode == 0 and status_original.get("genesis_audio") == "degraded", "--sound-driver original on the closable driver stays the plain original path (degraded)")

        if "record" in SELECTED:
            for name in ("smc_gems", "multi_gems", "smc_krisalis", "multi_krisalis"):
                done, status = results[name]
                audio = status.get("audio_implementation", {})
                check(done.returncode == 6 and "stage=sound-driver" in done.stdout and "sound_driver_unverified" in done.stdout and status.get("status") == "failed" and
                      status.get("diagnostic") == "sound_driver_unverified" and executable(tmp / name) is None,
                      "%s: an unverified driver identity is refused with a typed failure and no executable" % name)
                check(audio.get("requested") == name.split("_")[1] and audio.get("kind") == "none" and audio.get("reason") == "sound_driver_unverified" and audio.get("selection") == "developer_override",
                      "%s: the failure record says gems was required by a developer override and nothing was built" % name)

            done, status = results["multi_alt"]
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("kind") == "original_z80_aot" and audio.get("structural_alternatives", {}).get("requested") is True and
                  "driver" not in audio, "--z80-alternatives is recorded as requested on the original path and is not a replacement driver")

        if "gems" in SELECTED or "krisalis" in SELECTED:
            # the automatic selection of the replacement, on a temporary copy of the runtime tree whose catalog lists the self-modifying fixture's image signature
            registry = (tmp / "smc" / "generated-z80" / "genesis_z80_registry.c").read_text()
            block = registry[registry.index("genesis_z80_image_signatures"):registry.index("const uint8_t genesis_z80_image_content_hashes")]
            signatures = ["".join("%02x" % int(b, 16) for b in row.split(",")) for row in re.findall(r"\{((?:0x[0-9A-F]{2},?){32})\}", block)]
            check(len(signatures) >= 1 and all(len(sig) == 64 for sig in signatures), "the fixture's image signatures were read from its generated registry")
            tree = tmp / "tree"
            shutil.copytree(root / "libs", tree / "libs")
            shutil.copytree(root / "platforms" / "genesis", tree / "platforms" / "genesis")
            catalog = tree / "platforms" / "genesis" / "runtime" / "gems_driver_catalog.inc"
            catalog.write_text(catalog.read_text() + "".join('GEMS_VERIFIED_IMAGE("gems", "2.5", "build_qualified", "%s")\n' % sig for sig in signatures))

        if "gems" in SELECTED:
            done, status = build(smc, tmp / "auto_native", runtime=tree / "platforms" / "genesis")
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("kind") == "native_driver" and audio.get("requested") == "auto" and audio.get("selection") == "automatic" and
                  audio.get("reason") == "original_aot_failure_verified_replacement" and audio.get("driver") == "gems" and audio.get("save_states") == "supported" and
                  audio.get("original_aot", {}).get("outcome") == "structural_code_mismatch" and status.get("genesis_audio") in ("native", "degraded"),
                  "a self-modifying driver with a verified image identity is built a second time with the replacement, automatically and with the original's failure as evidence")
            check("sound_driver=gems" in done.stdout and executable(tmp / "auto_native") is not None, "the build result names the replacement and produced an executable")
            # two images, the SECOND one faults: only a catalog line for the FAULTING image selects the replacement
            second = fx.build("sound_smc_dynamic_second_image")
            done, status = build(second, tmp / "two_default")
            audio = status.get("audio_implementation", {})
            registry = (tmp / "two_default" / "generated-z80" / "genesis_z80_registry.c").read_text()
            block = registry[registry.index("genesis_z80_image_signatures"):registry.index("const uint8_t genesis_z80_image_content_hashes")]
            pair = ["".join("%02x" % int(b, 16) for b in row.split(",")) for row in re.findall(r"\{((?:0x[0-9A-F]{2},?){32})\}", block)]
            check(done.returncode == 0 and len(pair) == 2 and audio.get("audio_status") == "degraded" and audio.get("kind") == "original_z80_aot",
                  "the two-image fixture faults the sound CPU on the original path and registers both images")
            def with_catalog(name, signature):
                copy = tmp / name
                shutil.copytree(tree, copy)
                file = copy / "platforms" / "genesis" / "runtime" / "gems_driver_catalog.inc"
                lines = [l for l in file.read_text().splitlines() if not l.startswith('GEMS_VERIFIED_IMAGE("gems", "2.5", "build_qualified"')]
                file.write_text("\n".join(lines) + '\nGEMS_VERIFIED_IMAGE("gems", "2.5", "build_qualified", "%s")\n' % signature)
                return copy / "platforms" / "genesis"
            done, status = build(second, tmp / "two_other", runtime=with_catalog("tree_other", pair[0]))
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("kind") == "original_z80_aot" and audio.get("reason") == "no_verified_replacement" and audio.get("audio_status") == "degraded",
                  "a verified image that did NOT fault is no evidence: a different image's fault keeps the original path (degraded, no verified replacement)")
            done, status = build(second, tmp / "two_faulting", runtime=with_catalog("tree_faulting", pair[1]))
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("kind") == "native_driver" and audio.get("reason") == "original_aot_failure_verified_replacement" and audio.get("identity") == pair[1][:16],
                  "the replacement is selected when the verified image is the one that faulted, and the record names that image")

            done, status = build(multi, tmp / "auto_original", runtime=tree / "platforms" / "genesis")
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("kind") == "original_z80_aot" and audio.get("reason") == "original_supported",
                  "a verified identity alone changes nothing: the original path that works stays (the replacement needs the original's recorded failure)")

        if "krisalis" in SELECTED:
            # ADR 0318: the Krisalis family. The same mechanism with its own catalog: a verified line for the FAULTING image selects it; GEMS keeps precedence for an image both catalogs name;
            # a verified identity alone (no recorded failure) changes nothing; an unlisted image is never served.
            ktree = tmp / "ktree"
            shutil.copytree(root / "libs", ktree / "libs")
            shutil.copytree(root / "platforms" / "genesis", ktree / "platforms" / "genesis")
            kfile = ktree / "platforms" / "genesis" / "runtime" / "krisalis_driver_catalog.inc"
            kfile.write_text(kfile.read_text() + "".join('KRISALIS_VERIFIED_IMAGE("krisalis", "3", "build_qualified", "%s")\n' % sig for sig in signatures))
            done, status = build(smc, tmp / "auto_krisalis", runtime=ktree / "platforms" / "genesis")
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("kind") == "native_driver" and audio.get("driver") == "krisalis" and audio.get("version") == "3" and audio.get("requested") == "auto" and
                  audio.get("selection") == "automatic" and audio.get("reason") == "original_aot_failure_verified_replacement" and audio.get("version_evidence") == "published_code_identity" and
                  audio.get("verification") == "build_qualified" and audio.get("save_states") == "supported" and audio.get("original_aot", {}).get("outcome") == "structural_code_mismatch" and
                  audio.get("identity") == signatures[0][:16] and status.get("genesis_audio") in ("native", "degraded"),
                  "a self-modifying driver whose faulting image is a verified Krisalis image is built a second time with the Krisalis replacement, automatically, naming the revision and the image")
            check("sound_driver=krisalis" in done.stdout and executable(tmp / "auto_krisalis") is not None, "the build result names the Krisalis replacement and produced an executable")
            both = tmp / "both"
            shutil.copytree(tree, both)
            bfile = both / "platforms" / "genesis" / "runtime" / "krisalis_driver_catalog.inc"
            bfile.write_text(bfile.read_text() + "".join('KRISALIS_VERIFIED_IMAGE("krisalis", "3", "build_qualified", "%s")\n' % sig for sig in signatures))
            done, status = build(smc, tmp / "auto_both", runtime=both / "platforms" / "genesis")
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("driver") == "gems" and "sound_driver=gems" in done.stdout,
                  "an image both catalogs name is served by GEMS: the existing precedence is unchanged and only one replacement is ever compiled in")
            done, status = build(multi, tmp / "auto_krisalis_original", runtime=ktree / "platforms" / "genesis")
            audio = status.get("audio_implementation", {})
            check(done.returncode == 0 and audio.get("kind") == "original_z80_aot" and audio.get("reason") == "original_supported",
                  "a verified Krisalis identity alone changes nothing: the working original path stays")

        if "record" in SELECTED:
            bad = tmp / "bad"
            for argument in (("--sound-driver", "other"), ("--sound-driver", ""), ("--platform", "master-system", "--sound-driver", "gems"), ("--platform", "master-system", "--sound-driver", "krisalis")):
                done, _ = build(multi, bad, *argument)
                check(done.returncode != 0 and executable(bad) is None, "rejected: %s" % " ".join(argument))

    print("failures: %d" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
