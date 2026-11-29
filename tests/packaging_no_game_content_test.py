#!/usr/bin/env python3
"""SEG-078-T002 (ADR 0204): the release package contains no BIOS, disc or generated Sega CD program (only the project-authored runtime SOURCES ship, ADR 0205).

Two independent checks, both hermetic:
  1. the extracted-package verifier (packaging/dependency_check.py) refuses every such file name and accepts every file the package really holds;
  2. the install rules (packaging/install.cmake, apps/segarecomp-launcher/CMakeLists.txt) name platforms/sega-cd only to stage the runtime and viewer sources, never a program or a disc.

usage: packaging_no_game_content_test.py <source-root>
"""
import importlib.util
import pathlib
import re
import sys

ROOT = pathlib.Path(sys.argv[1]).resolve()
spec = importlib.util.spec_from_file_location("dependency_check", ROOT / "packaging" / "dependency_check.py")
dep = importlib.util.module_from_spec(spec)
spec.loader.exec_module(dep)
failures = []


def check(ok, label):
    print(("ok    " if ok else "FAIL  ") + label)
    if not ok:
        failures.append(label)


forbidden = ["games/Sonic CD (USA).cue", "disc.cue", "bios/Sega CD BIOS.bin", "Sega-CD Model 1 BIOS V1.10 (U).bin", "sega-cd/program-viewer", "programs/game-viewer.describe",
             "runtime/platforms/sega-cd/runtime/scd_main.bin", "runtime/platforms/sega-cd/runtime/bios.c.gz", "runtime/platforms/sega-cd/machine/x.cpp",
             "runtime/platforms/sega-cd/runtime/sub/x.c", "runtime/platforms/sega-cd/runtime/x.cpp", "runtime/platforms/sega-cd/sdk/x.c", "runtime/platforms/sega-cd/mod/disc.bin",
             "runtime/platforms/sega-cd/sdk/examples/gameplay/disc/step.bin", "sega-cd/last-report.json", "image.iso", "game.chd", "x/Mega-CD BIOS.md"]
allowed = ["runtime/platforms/sega-cd/mod/scd_mod_host.c", "runtime/platforms/sega-cd/mod/scd_mod_luau.cpp", "runtime/platforms/sega-cd/sdk/segarecomp_mod_scd.h", "runtime/platforms/sega-cd/runtime/scd_main.c", "runtime/platforms/sega-cd/runtime/scd_runtime.h", "runtime/platforms/sega-cd/viewer/scd_viewer.c",
           "Segarecomp", "segarecomp.exe", "bin/segarecomp", "licenses/MPL-2.0.txt", "assets/ui/icon-play.png", "runtime/platforms/genesis/runtime/runtime.c",
           "runtime/platforms/master-system/viewer/sms_viewer_sdl3.c", "runtime/libs/viewer/src/sv_host.c", "sdl3/lib/libSDL3.so.0", "toolchain/zig", "README.txt",
           "runtime/libs/device/sega/ym2612/ym2612.cpp", "toolchain/lib/libc/include/any-linux-any/linux/apm_bios.h", "toolchain/lib/libc/include/x86/bios_stub.c"]
for name in forbidden:
    check(dep.FORBIDDEN_COMMERCIAL.search(name) is not None, "refused: " + name)
for name in allowed:
    check(dep.FORBIDDEN_COMMERCIAL.search(name) is None, "accepted: " + name)

install = (ROOT / "packaging" / "install.cmake").read_text() + (ROOT / "apps" / "segarecomp-launcher" / "CMakeLists.txt").read_text()
installs = [line for line in install.splitlines() if re.match(r"\s*install\(", line)]
check(not any(re.search(r"sega_cd|segacd|\.cue|program-viewer", line, re.I) for line in installs), "no install rule names a disc or a program")
sega_rules = [line for line in installs if re.search(r"sega-cd", line, re.I)]
# ADR 0329: the mod layer (C and the one C++ Luau provider shim) and the public SDK header join them.
SOURCE_RULE = r"platforms/sega-cd/(%s)/\s+DESTINATION \$\{_rt\}/platforms/sega-cd/(%s)\s+FILES_MATCHING %s\)\s*$"
RULES = [("runtime", 'PATTERN \\"\\*\\.c\\" PATTERN \\"\\*\\.h\\"'), ("viewer", 'PATTERN \\"\\*\\.c\\" PATTERN \\"\\*\\.h\\"'),
         ("mod", 'PATTERN \\"\\*\\.c\\" PATTERN \\"\\*\\.cpp\\" PATTERN \\"\\*\\.h\\"'), ("sdk", 'PATTERN \\"\\*\\.h\\"')]
check(len(sega_rules) == len(RULES) and all(any(re.search(SOURCE_RULE % (folder, folder, patterns), line) for line in sega_rules) for folder, patterns in RULES),
      "the only install rules naming sega-cd stage the runtime, viewer, mod-layer and SDK sources")
print("%d failures" % len(failures))
sys.exit(1 if failures else 0)
