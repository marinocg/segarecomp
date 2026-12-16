#pragma once

// `segarecomp mod apply --cue | verify-disc | disc-build | disc-diff-run`: the Sega CD disc commands of the modding platform (ADR 0328). See mod_disc_command.cpp.

namespace segarecomp_cli {

inline constexpr const char *kModDiscUsage =
    "       segarecomp mod apply <dir|package.segapatch> --cue <original.cue> --out <patched-disc-dir> [--bios <image> | --firmware native]   (sega-cd, data edits only)\n"
    "       segarecomp mod verify-disc <dir|package.segapatch> --cue <original.cue> --patched <patched.cue>\n"
    "       segarecomp mod disc-build <dir|package.segapatch> --cue <original.cue> (--bios <image> | --firmware native [--firmware-profile <id>]) --out <new-dir> --runtime-dir <source-root> --cc <compiler> --budget <instructions> [--file-first auto|structural|all|off] [sega-cd build options]\n"
    "                                  (ADR 0363: File-first by default where the disc's files can be listed; the build keeps disc-overlay.bin, not a patched disc)\n"
    "       segarecomp mod disc-diff-run <disc-build-dir> --cue <original.cue> (--bios <image> | --firmware native) --budget <instructions> --timeout <seconds>\n";

// argv[2] is the subcommand.
int run_mod_disc_command(int argc, char **argv);

}  // namespace segarecomp_cli
