# Recompilation map (schema 1)

A recompilation map tells segarecomp where a Saturn title's executable code comes from,
so the title can be built from the player's own disc and firmware. It contains **no bytes
of the game**: only paths, offsets, lengths, addresses and SHA-256 digests. Decision records:
[ADR 0376](../decisions/0376-saturn-recompilation-map.md) and
[ADR 0377](../decisions/0377-saturn-position-independent-code.md) (`code`).

```
saturn-aot --map MAP.json FIRMWARE.bin TRACK.bin [DUMP.ram ...] > program.c
```

`TRACK.bin` is the disc's data track as 2048-byte blocks. The output is the same program the
claim arguments of `saturn-aot --firmware` produce. `DUMP.ram` files are memory dumps of
earlier runs (`saturn-reset ... --dump-ram=DUMP.ram`) that supply materialized images.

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
  "code": [{"source": "main", "roots": ["0x0", "0x120"]}]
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
- **Images.** The segments of an image are concatenated in order: a source range
  (`source`, `offset`, `length`, inside the source), a zero fill (`zero`) or bytes the guest
  writes itself before running them (`materialized`, a length). The digest is of the
  composed bytes. An image with materialized segments is used only when a memory dump
  reproduces its digest; until then it is *pending*: left out of the build together with the
  roots and ranges inside it, and `saturn-aot` says so on standard error. The Saturn producer requires word-aligned bases and sizes inside
  Work RAM, and images of one stage may not overlap.
- **Stages.** The first stage is the reset and has no `entry`; every later stage has the PC
  that starts it. Each stage declares the RAM it can execute. `roots` are sorted and unique.
  `calls` bound the destinations of a literal-loaded call (each inside one image); `tables`
  are absolute 32-bit pointer tables. Both are sorted and disjoint.
- **Code.** Optional. Each entry names a declared source once and the sorted, unique,
  even offsets of its roots inside it. The source is compiled without a guest address from
  those roots and bound at run time wherever Work RAM holds an exact copy of it (at least
  64 bytes around the PC, word-aligned base, unambiguous). Its data is never compiled. A
  delay slot is never a root; a literal-loaded target needs its own root.
- **Bounds.** 16 MiB of text, 8 stages, 4,096 images a stage, 65,536 segments an image,
  131,072 roots a stage or code entry, 4,096 ranges of each kind a stage, 4,096 sources and
code entries, 1 MiB a source.

## Trust

A map only proposes. `saturn-aot` checks the disc and firmware, every source and image
digest, and admits every root itself. A refusal names the stage, the refused PC and the
declared root it came from. Generated bodies check the bytes at their PC when they run, so
a wrong map can only stop the program, never run other code.

## Producing a map

Maps are cooked by maintainers from private analysis: the run-time reachability loop, and
optionally a decompiler's function, table and load-address inventory. A producer matches
every RAM image it observed against the disc files, the system area and the firmware,
keeps the explained bytes as segments, marks unexplained runs that hold code as
materialized, leaves the rest out and drops the roots that still need it, until
`saturn-aot --map` admits the map. Roots in verbatim file code are best written as `code`
entries (file offsets): they then serve every place and stage the file is loaded at.

## Building with materialized images

1. `saturn-aot --map` with the dumps collected so far (none at first).
2. Run the program with an instruction budget and `--dump-ram=passN.ram`.
3. If `saturn-aot` reported pending images and the run stopped at missing code, add the
   dump and repeat. Each pass compiles at least one more image or stops.
