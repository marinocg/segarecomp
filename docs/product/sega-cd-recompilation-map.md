# Sega CD recompilation maps

A map tells `sega-cd build` where the code is in a disc's files, so the data is not compiled (ADR [0404](../decisions/0404-sega-cd-recompilation-map.md)). It makes a build
smaller and faster. It never adds code, and a file it does not name compiles as without it.

```sh
segarecomp sega-cd build --cue <disc> --bios <bios> --output <dir> --runtime-dir <repo> --cc cc --file-first auto --recompilation-map <map.json>
```

The map names the disc (SHA-256 of the data track's user data) and each file by size and SHA-256. It holds no disc content. A map for another disc is refused
(`MAP_OTHER_DISC`), and a map needs file-first compilation (`MAP_REQUIRES_FILE_FIRST`).

If a map leaves out code that the game runs, the program stops at that address with the usual report; build without the map and keep the report.

To find what runs, run a built program with `--image-coverage <file>`.
