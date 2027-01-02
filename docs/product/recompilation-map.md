# Recompilation map (schema 1)

A recompilation map tells segarecomp where a Saturn title's executable code comes from,
so the title can be built from the player's own disc and firmware. It contains **no bytes
of the game**: only paths, offsets, lengths, addresses and SHA-256 digests. Decision records:
[ADR 0384](../decisions/0384-saturn-recompilation-map.md) and
[ADR 0385](../decisions/0385-saturn-position-independent-code.md) (`code`),
[ADR 0386](../decisions/0386-saturn-isolated-derivations.md) (`derived`) and
[ADR 0387](../decisions/0387-saturn-sound-and-dsp-programs.md) (`sound`, `dsp`).

```
saturn-aot --map MAP.json FIRMWARE.bin TRACK.bin [DERIVED.bin] > program.c
```

`TRACK.bin` is the disc's data track as 2048-byte blocks. The output is the same program the
claim arguments of `saturn-aot --firmware` produce. `DERIVED.bin` holds the outputs of the
map's derivations (see *Building with derivations*); no memory dump is used for SH-2 code.

## Document

```json
{
  "format": "segarecomp-recompilation-map",
  "schema": 1,
  "platform": "saturn",
  "identity": {"disc": "<sha256 of the data track>", "firmware": "<sha256 of the firmware>"},
  "provenance": {"tool": "cook-map", "tool_version": "1", "human_reviewed": false,
                 "evidence": "runtime-observed"},
  "sources": [
    {"id": "ip", "kind": "system-area", "size": "0x8000", "sha256": "..."},
    {"id": "firmware", "kind": "firmware", "size": "0x80000", "sha256": "..."},
    {"id": "main", "kind": "iso-file", "path": "/MAIN.BIN;1", "size": "0x67040", "sha256": "..."}
  ],
  "stages": [
    {"images": [{"base": "0x6000220", "sha256": "...",
                 "segments": [{"source": "firmware", "offset": "0x820", "length": "0x8e0"}]}],
     "roots": ["0x6000680"]},
    {"entry": "0x6004000",
     "images": [{"base": "0x6004000", "sha256": "...",
                 "segments": [{"source": "main", "offset": "0x0", "length": "0x67040"},
                              {"zero": "0x40"}]}],
     "roots": ["0x6004000", "0x6004120"],
     "calls": [{"start": "0x6004000", "length": "0x67080"}],
     "tables": [{"start": "0x6050000", "length": "0x40"}]}
  ],
  "code": [{"source": "main", "roots": ["0x0", "0x120"]}],
  "derived": [{"id": "unpacked", "stage": 0, "entry": "0x2c5c",
               "registers": ["0x0", "...16 values..."], "sr": "0x0", "gbr": "0x0",
               "inputs": [{"address": "0x6001ff8", "words": ["0x6010000", "0x7000"]},
                          {"address": "0x6020000", "source": "main", "offset": "0x0", "length": "0x800"}],
               "output": {"address": "0x6010000", "length": "0x20000"},
               "budget": "0x4000000", "sha256": "..."}]
}
```

## Rules

- Every member is listed above; an unknown member refuses the map. Addresses, offsets,
  lengths and sizes are canonical lowercase hexadecimal strings (`"0x0"`, `"0x6004000"`,
  never `"0x06004000"`). Digests are lowercase SHA-256.
- `provenance.evidence` is `static-proven`, `runtime-observed`, `decompiler-proposed` or
  `mixed`. It informs review; it grants nothing.
- **Sources.** `iso-file` names an absolute ISO 9660 path as recorded (with its version)
  and the file's exact size; `system-area` is the start of the track (at most 16 blocks);
  `firmware` is the whole firmware image and its digest must equal `identity.firmware`.
  Ids are unique lowercase tokens.
- **Several discs.** `identity.discs` lists the further discs of the game in order, each `{"sha256": ...}`, at most seven.
  A source on one of them says which (`"disc": 2`). A file that is the same on several discs is one source
  ([ADR 0433](../decisions/0433-a-saturn-game-on-several-discs.md)).
- **Images.** The segments of an image are concatenated in order: a source range
  (`source`, `offset`, `length`, inside the source, which may be a derivation) or a zero fill
  (`zero`). The digest is of the composed bytes. An image using a derivation whose output
  was not supplied is *pending*: left out of the build together with the roots and ranges
  inside it, and `saturn-aot` says so on standard error. The Saturn producer requires
  word-aligned bases and sizes inside Work RAM, and images of one stage may not overlap.
- **Stages.** The first stage is the reset and has no `entry`; every later stage has the PC
  that starts it. Each stage declares the RAM it can execute. `roots` are sorted and unique.
  `calls` bound the destinations of a literal-loaded call (each inside one image); `tables`
  are absolute 32-bit pointer tables. Both are sorted and disjoint.
- **Code.** Optional. Each entry names a declared source once and the sorted, unique,
  even offsets of its roots inside it. The source is compiled without a guest address from
  those roots and bound at run time wherever Work RAM holds an exact copy of it (at least
  64 bytes around the PC, word-aligned base; of equal matches the first). Its data is never compiled. A
  delay slot is never a root; a literal-loaded target needs its own root. `variants` (optional)
  lists instructions the program rewrites in its own code and the other words they take:
  `{"offset": "0x1b434", "values": ["0xb"]}` ([ADR 0395](../decisions/0395-saturn-second-title.md)).
  There are at most 256 of them, with at most 16 values each. Each must be an instruction the roots reach and each value one the producer can compile.
  `wide` (optional) lists the comparisons, and the multiplications for them, by which the program leaves out what lies beyond the edge of the screen:
  `{"offset": "0xb746", "register": "r4", "scale": "+1"}`. For a wider picture the register reads there, and only there, as its
  value plus `scale` times the dots added on one side (`-1` for a left edge, `+65536` for a value in 16.16). With `"per": "32"` (2 to 256) it is
  `scale` for every started 32 dots, for a title that counts in blocks. Additions, `SUB`, `AND`, `EXTU.W` and loads of 16 or 32 bits into the register are admitted too, for a margin that is added before
  the comparison, or for the edge of a view that the program computes once and stores for all its comparisons. At the console's width the program is the same with and without them ([ADR 0401](../decisions/0401-saturn-widescreen.md),
  [ADR 0412](../decisions/0412-saturn-fourth-title-and-widescreen-maps-of-2d-games.md)).
- **Derived.** Optional. Bytes the guest computes before running them (an unpacked or
  relocated module) are not stored: a derivation names one call of compiled code of its
  `stage` (`entry`, the 16 general registers, `sr`, `gbr`), its `inputs` (literal big-endian
  words, or a range of a declared non-derived source, placed at word-aligned Work RAM
  addresses without overlap), its `output` range in Work RAM, an instruction `budget` and the
  output digest. Its id is a source id: images and `code` entries use it like a file. A `code`
  entry is right for a module the firmware unpacks to an address the title picks, such as the
  save library, because the same bytes then run wherever they land. The entry becomes a root
  of its stage. At most 64 derivations, 64 inputs each and 4,096 words an input.
- **Sound.** Optional, at most 8 programs. `segments` place bytes in the 512 KiB sound RAM, sorted
  and disjoint: `{"address", "source", "offset", "length"}`, or `{"address", "words"}` for up to 64
  literal words the guest writes itself (a reset vector, no-operation patches). The rest is zero.
  `roots` are the even addresses its computed jumps reach.
  `variants` (optional, at most 16) list an operand word the program rewrites in its own code and
  the other values it takes: `{"address": "0x1414", "values": ["0x0", "0x100"]}`.
- **DSP.** Optional, at most 8 programs: `{"source", "offset", "length"}` of 1 to 256 words, and
  `"reserved_x": true` when the program uses the reserved X-bus selector.
- **Machine.** Optional: `{"region": "0x1", "va2_low_mirror": true, "defer_slot_irq": true, "analog_pad": true, "ram_cartridge": true, "side": "0x40"}`.
  The area code the console reports (`0x1` to `0xf`), the runtime's two opt-in assumptions, neither of
  which is hardware-qualified, whether the title reads the 3D Control Pad, whether it has the 4 MiB Extended RAM Cartridge, and how many dots beside its picture it can fill at most (`0x1` to `0x200`; without it, any number).
  `"room": {"layer": "1", "position": "0x6010000", "left": "0x6010002", "right": "0x6010004"}` is for a 2D title with rooms: the scroll screen that shows
  the room, and the even work RAM addresses of three 16-bit numbers in dots, the left edge of the view and the ends of the room. In widescreen the sides are
  black beyond those ends ([ADR 0434](../decisions/0434-saturn-rooms-and-loaded-edges-in-widescreen.md)).
- **Bounds.** 16 MiB of text, 8 stages, 4,096 images a stage, 65,536 segments an image,
  131,072 roots a stage or code entry, 4,096 ranges of each kind a stage, 4,096 sources and
code entries, 1 MiB a source.

## Without a map

`segarecomp saturn build` without `--map` makes one from the disc itself
([ADR 0424](../decisions/0424-saturn-builds-without-a-map.md)) and keeps it as `automatic.map.json` beside the program.
It needs one of the two BIOS versions `platforms/saturn/firmware` has a profile of, and builds in one of two modes:

- `--mode compatibility` (the default): the code found on the disc, and every other place that could be code.
- `--mode optimized`: only the code found, and the sound programs whole.

A program packed on the disc has no translation until the game has unpacked it. The build therefore runs the game for a
moment, without a window, first as it is and then pressing its buttons, and compiles what it meets, up to twelve times (`--explore <runs>`, 0 for never). What only a
player reaches stops the game; a program run with `--found=DIR` leaves that code in the folder, and
`saturn build --found DIR` compiles it. The launcher does both. The folder holds the game's memory: keep it to yourself.
A game on several discs is built with `--disc` once for each, in order, with a map or without.
A `--mode` with a map widens what the map lists in the same way.

## Trust

A map only proposes. `saturn-aot` checks the disc and firmware, every source and image
digest, and admits every root itself. A refusal names the stage, the refused PC and the
declared root it came from. Generated bodies check the bytes at their PC when they run, so
a wrong map can only stop the program, never run other code.

## Producing a map

Maps are cooked by maintainers from private analysis: the run-time reachability loop, and
optionally a decompiler's function, table and load-address inventory. A producer matches
every RAM image it observed against the disc files, the system area and the firmware and
keeps the explained bytes as segments. For an unexplained run that holds code it finds the
call that writes it and records that call as a derivation, adding inputs until the isolated
call completes; otherwise it leaves the run out and drops the roots that need it, until
`saturn-aot --map` admits the map. Roots in verbatim file code are best written as `code`
entries (file offsets): they then serve every place and stage the file is loaded at.

## Building with derivations

`segarecomp saturn build` ([ADR 0389](../decisions/0389-saturn-build-command.md)) does all of this from a
CHD, CUE/BIN or ISO. The separate steps are:

1. `saturn-aot --map MAP FIRMWARE TRACK` builds the program with derived images pending and
   embeds the derivations.
2. `saturn-reset FIRMWARE BUDGET TRACK --derive=DERIVED.bin` runs each derivation as an
   isolated call: a blank SH-2 with only the firmware, the declared inputs and its own
   writes, until it returns. Any device access, exception, firmware write, read of memory not
   declared or written, missing code or exhausted budget fails it with the reason and
   address. Outputs are written in map order (exit status 2 if any failed).
3. `saturn-aot --map MAP FIRMWARE TRACK DERIVED.bin` uses each output whose digest matches.

In a build from a map the title is never run to produce its SH-2 code, and these steps use no memory dump.

4. When the map has them, `saturn-sound-aot --map` and `saturn-aot --map-dsp`, with the same
   arguments as step 3, generate the sound and DSP programs.
