#pragma once

// `segarecomp saturn ...` (ADR 0389): a Saturn title from the user's own disc and firmware and a recompilation map.
inline constexpr const char *segarecomp_saturn_usage =
    "  segarecomp saturn identify --disc <disc.chd|disc.cue|disc.iso>\n"
    "      (one JSON line: the SHA-256 of the data track, which names the disc in a recompilation map, and what its header says)\n"
    "  segarecomp saturn map-info --map <map.json>\n"
    "      (one JSON line: the disc and firmware a map is for; refuses an invalid map)\n"
    "  segarecomp saturn build --disc <disc.chd|disc.cue|disc.iso> --firmware <image> --map <map.json> --output <dir> --runtime-dir <runtime root> --cc <compiler> [--cc-arg <arg>]...\n"
    "                          [--cxx <compiler> [--cxx-arg <arg>]...] [--viewer 1 --sdl3-include <dir> --sdl3-lib <dir>] [--cache-dir <dir>] [--jobs <n>] [--optimize 0|1|2|3] [--link-arg <arg>]...\n"
    "                          [--mod-package <package.segapatch> --mod-identity <approved package identity>]\n"
    "      (writes <output>/{program[-viewer],disc.track,status.json,build.log}; the program is run as `program <firmware> <instructions> <disc.track>`;\n"
    "       progress as @stage/@result lines; exit 0 = an executable was produced, not that the whole title works)\n";

int segarecomp_saturn_command(int argc, char **argv);
