# Dreamcast recompilation map (schema 1)

A Dreamcast disc names one boot program for the SH-4 and usually holds a driver for the sound processor, an ARM7. Most of the code is found by following it from the start, but a few places are reached only through addresses the program calculates, and some code
is moved before it runs. A **recompilation map** names those for one exact disc. Decision record: [ADR 0428](../decisions/0428-dreamcast-maps-and-sound.md). The envelope, the reader's strictness and the place where maps are published are those of the
[Genesis maps](cartridge-recompilation-map.md).

A map holds paths, offsets, lengths, addresses and SHA-256 digests and **no bytes of the game**. It is data without authority: the program is compared with the code it was compiled from while it runs. A wrong or incomplete map ends in a typed stop, never in other
behavior.

Dreamcast support is an experiment. The [launcher](launcher-library.md) finds the map of a game, builds it and plays it; the commands below do the same by hand ([ADR 0429](../decisions/0429-dreamcast-window-and-hardware-renderer.md)).

## Use

```text
segarecomp dreamcast map-new --disc game.chd > game.map.json
segarecomp dreamcast map-info --map game.map.json
segarecomp dreamcast build --disc game.chd --map game.map.json --output out --runtime-dir <runtime> --cc cc
out/program game.chd --instruction-budget 20000000000 --fields 3600 --pad 600:S --pad 606:- --picture 900:picture.ppm --sound out.wav
```

The program reads the player's own disc image and refuses any other. The budget, in processor cycles, is required. Exit 3: it met code the map does not name, and printed where. Exit 4: another typed stop, such as a device access the machine does not have.

## Document

```json
{"format": "segarecomp-recompilation-map", "schema": 1, "platform": "dreamcast",
 "identity": {"disc": "<sha256 of the boot header and the boot program>"},
 "provenance": {"tool": "segarecomp-dreamcast-map", "tool_version": "1", "human_reviewed": false, "evidence": "mixed"},
 "sources": [{"id": "program", "kind": "iso-file", "path": "/1ST_READ.BIN;1", "size": "0x100000", "sha256": "<sha256>"},
             {"id": "driver", "kind": "iso-file", "path": "/SOUND.DRV;1", "size": "0x8020", "sha256": "<sha256>"}],
 "main": [{"source": "program", "address": "0x8c010000", "roots": ["0x8c012340"], "copies": [{"address": "0x8c00e000", "offset": "0x4560", "length": "0x40"}]}],
 "sound": [{"source": "driver", "offset": "0x20", "length": "0x8000", "address": "0x0"}]}
```

- Every member is shown and must be there. An unknown or missing one refuses the document. Numbers are canonical lowercase hexadecimal strings.
- `identity`: the digest of the first 16 blocks of the high-density area followed by the boot program. It does not depend on how an image was compressed.
- `sources`: files of the disc, with the path as ISO 9660 records it. Each has to be used.
- `main`: the boot program, always loaded at `0x8c010000`. `roots` are addresses where control enters that nothing in the program names, in it or in a copy, ascending. The start itself needs no root.
- `copies`: parts of the program that it moves to another address and runs there, by that address. Offsets count from the start of the program. They may not overlap each other or the program, and are compared whenever they are entered.
- `sound`: the sound processor's program, or nothing. It is the part of a file that lands at `address` in sound memory. Every word of it is compiled, so nothing says where its code lies. Without an entry, a game that starts that processor stops.

## Making a map

`map-new` writes one without roots and recognises the usual sound driver by its header. `tools/dreamcast_map.py` completes it: it builds, plays the scripted runs it is given, takes the address or the copy that a stop names, and begins again until every run ends by
itself. A map is as complete as those runs: they decide which parts of a game were seen.

Published maps live in [segarecomp-patches](https://github.com/marinocg/segarecomp-patches/tree/main/maps/dreamcast).
