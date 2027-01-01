#pragma once

// `segarecomp dreamcast ...` (ADR 0428, 0429): a Dreamcast title from the user's own GD-ROM image and a recompilation map. Experimental.
inline constexpr const char *segarecomp_dreamcast_usage =
    "  segarecomp dreamcast map-new --disc <disc.chd>\n"
    "      (prints the map to start from: the boot program and the usual sound driver, without roots)\n"
    "  segarecomp dreamcast map-info --map <map.json>\n"
    "      (one JSON line: the disc a map is for; refuses an invalid map)\n"
    "  segarecomp dreamcast emit --disc <disc.chd> --map <map.json> --output <dir>\n"
    "      (only the C of the title, for development)\n"
    "  segarecomp dreamcast build --disc <disc.chd> --map <map.json> --output <dir> --runtime-dir <runtime root> --cc <compiler> [--cc-arg <arg>]...\n"
    "                             [--cxx <compiler> [--cxx-arg <arg>]...] [--viewer 1 --sdl3-include <dir> --sdl3-lib <dir>] [--cache-dir <dir>] [--jobs <n>] [--optimize 0|1|2|3] [--link-arg <arg>]...\n"
    "      (writes <output>/{program[-viewer],status.json,build.log}; the program is run as `program <disc.chd> --instruction-budget <n>`,\n"
    "       where 0 lets one with a window run until that is closed;\n"
    "       progress as @stage/@result lines; exit 0 = an executable was produced, not that the whole title works)\n";

int segarecomp_dreamcast_command(int argc, char **argv);
