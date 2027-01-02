#pragma once

// `segarecomp saturn ...` (ADR 0389): a Saturn title from the user's own disc and firmware, with a recompilation map or without (ADR 0424).
inline constexpr const char *segarecomp_saturn_usage =
    "  segarecomp saturn identify --disc <disc.chd|disc.cue|disc.iso>\n"
    "      (one JSON line: the SHA-256 of the data track, which names the disc in a recompilation map, and what its header says)\n"
    "  segarecomp saturn map-info --map <map.json>\n"
    "      (one JSON line: the disc and firmware a map is for; refuses an invalid map)\n"
    "  segarecomp saturn build --disc <disc.chd|disc.cue|disc.iso> [--disc <disc 2>]... --firmware <image> [--map <map.json>] [--mode optimized|compatibility] [--explore <runs>] [--found <dir>] --output <dir> --runtime-dir <runtime root> --cc <compiler> [--cc-arg <arg>]...\n"
    "                          [--cxx <compiler> [--cxx-arg <arg>]...] [--viewer 1 --sdl3-include <dir> --sdl3-lib <dir>] [--cache-dir <dir>] [--jobs <n>] [--optimize 0|1|2|3] [--link-arg <arg>]...\n"
    "                          [--mod-package <package.segapatch> --mod-identity <approved package identity>]...  (several: a mod set, in this order)\n"
    "      (without --map the code is found on the disc itself, for the BIOS versions in <runtime root>/platforms/saturn/firmware; the map made that way stays in <output>/automatic.map.json.\n"
    "       --mode: compatibility (the default without a map) also compiles every other place that could be code, optimized only what was found; with a map and no mode, what the map says)\n"
    "       --disc: once for each disc of a game on several, in order\n"
    "       --explore: without a map, how often the build may run the game for a moment to find programs it unpacks in memory (12; 0 never)\n"
    "       --found: a folder where the program's own --found left such programs in play; the build only reads it\n"
    "      (writes <output>/{program[-viewer],disc.track,status.json,build.log}; the program is run as `program <firmware> <instructions> <disc.track>`;\n"
    "       progress as @stage/@result lines; exit 0 = an executable was produced, not that the whole title works)\n";

int segarecomp_saturn_command(int argc, char **argv);
