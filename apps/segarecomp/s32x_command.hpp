#pragma once

// `segarecomp 32x ...` (ADR 0421): a 32X title from the user's own cartridge image and a recompilation map.
inline constexpr const char *segarecomp_s32x_usage =
    "  segarecomp 32x map-info --map <map.json>\n"
    "      (one JSON line: the cartridge a map is for; refuses an invalid map)\n"
    "  segarecomp 32x build --rom <cartridge> --map <map.json> --output <dir> --runtime-dir <runtime root> --cc <compiler> [--cc-arg <arg>]...\n"
    "                       [--cxx <compiler> [--cxx-arg <arg>]...] [--viewer 1 --sdl3-include <dir> --sdl3-lib <dir>] [--cache-dir <dir>] [--jobs <n>] [--optimize 0|1|2|3] [--link-arg <arg>]...\n"
    "      (writes <output>/{program[-viewer],status.json,build.log}; the program is run as `program <cartridge> --instruction-budget <n>`;\n"
    "       progress as @stage/@result lines; exit 0 = an executable was produced, not that the whole title works)\n";

int segarecomp_s32x_command(int argc, char **argv);
