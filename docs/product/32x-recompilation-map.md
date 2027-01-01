# 32X recompilation map (schema 1)

A 32X cartridge holds code for four processors: the 68000, two SH-2 and the Z80. Nothing in it says where that code lies, and the SH-2 code usually runs from a copy in memory. A **recompilation map** names it for one exact cartridge.
A 32X game cannot be built without one. Decision record: [ADR 0421](../decisions/0421-sega-32x.md). The envelope, the reader's strictness and the place where maps are published are those of the
[Genesis maps](cartridge-recompilation-map.md).

A map holds offsets, lengths, addresses and SHA-256 digests and **no bytes of the game** (single fill values of the sound memory apart). It is data without authority: every SH-2 and Z80 byte, and every 68000 instruction that runs from RAM, is compared with the code
it was compiled from before it runs. A wrong or incomplete map ends in a typed stop, never in other behavior.

## Use

```text
segarecomp 32x map-info --map game.map.json
segarecomp 32x build --rom game.32x --map game.map.json --output out --runtime-dir <runtime> --cc cc
out/program game.32x --instruction-budget 400000000 --frames 3600 --pads pads.txt --picture last.ppm --sound out.wav
```

The program reads the player's own cartridge and refuses any other. Without `--frames` or `--instruction-budget` nothing runs forever: the budget is required. It prints one line of JSON and exits with 3 when it met code the map does not name, or a device access the
machine does not have.

## Document

```json
{"format": "segarecomp-recompilation-map", "schema": 1, "platform": "32x",
 "identity": {"cartridge": "<sha256 of the image>"},
 "provenance": {"tool": "32x-cook", "tool_version": "1", "human_reviewed": false, "evidence": "mixed"},
 "sources": [{"id": "rom", "kind": "cartridge", "size": "0x200000", "sha256": "<the same digest>"}],
 "main": [{"address": "0x880000", "offset": "0x0", "length": "0x80000", "roots": ["0x880500"]}],
 "jumps": ["0xffc030"],
 "sub": [{"offset": "0x53200", "length": "0xd000", "ranges": ["0x0", "0x1a40"], "patched": ["0x2c40"]}],
 "sound": [{"parts": [{"address": "0x0", "length": "0x800", "offset": "0x12000"}, {"address": "0x800", "length": "0x100", "value": "0x0"}]}]}
```

- Every member is shown; only `patched` may be missing. An unknown or missing one refuses the document. Numbers are canonical lowercase hexadecimal strings.
- `main`: the 68000. Each entry is a part of the cartridge as it is seen at an address: `0x0` (the cartridge before the adapter is on), `0x880000` (its first 512 KiB), `0x900000` (one of the 1 MiB banks) or work RAM (a copy the game makes, compared before every
  instruction). `roots` are addresses in that window which no fixed branch or call reaches: targets of tables and registers, exception handlers. What follows from them is found by the build.
- `jumps`: addresses in work RAM where the game writes a `jmp` or `jsr` with an absolute target and runs it.
- `sub`: the SH-2s. Each entry is a block of the cartridge that is copied as a whole or runs in place. `ranges` are pairs of offset and length inside it that may be code. Naming data as code does no harm. Where the block runs is found when it runs, by comparing.
- `patched`: instructions whose low byte, an immediate, the game rewrites. All 256 values are compiled for them.
- `sound`: the contents of the Z80's memory, one entry for each program the game loads. A part comes from the cartridge (`offset`) or repeats one `value`. Code is found from it as for Genesis sound programs.

## Making a map

Any tool may write one. Published maps live in [segarecomp-patches](https://github.com/marinocg/segarecomp-patches/tree/main/maps/32x).
