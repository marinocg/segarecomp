# ADR 0384 · Saturn recompilation map

Accepted. Extends the private reset producer of the
[Saturn startup contract](../architecture/saturn-startup-and-devices.md) and ADR 0375.
Reuses the trust rules of ADR 0023/0024 (external analysis proposes, segarecomp admits)
and the data-only catalog trust class of ADR 0351.

## Question

The staged reset producer (`saturn-aot --firmware`) builds a title from claims: roots,
ranges, stage entries and `ram@` images. Those images were RAM snapshots taken while the
title ran, so the build depended on private files that cannot be shipped. The claims could
also exceed a Windows command line. A player needs a build that needs nothing but their
own disc and firmware, plus knowledge that can be published separately from the product
and cooked by external analysis tools (the reachability loop, a decompiler).

A measurement on one commercial title (aggregate only): every nonzero byte of the main
program image, and 84–91 % of the nonzero bytes of the later program images, equal
contiguous ranges of files on the disc. More than 99.6 % of the code roots discovered at
run time lie in those bytes. The images can therefore be described rather than stored.

## Decision

1. **A map, never code.** The published artifact is a *recompilation map*
   ([format](../product/recompilation-map.md)): canonical JSON naming every executable
   image by base address and segments, where each segment is a range of an ISO 9660 file,
   the system area or the firmware, a zero fill, or a materialized range (4). Each source and each composed image
   carries a SHA-256. Stages, roots, `calls` and `tables` ranges complete it. A map holds
   no bytes, disassembly, lifted IR or C. Lifting is deterministic, so the player's
   machine regenerates all of it from the player's disc. A decompiler's value (entries,
   tables, indirect targets, load addresses) fits the map.
2. **No authority.** `saturn-aot --map MAP FIRMWARE TRACK` checks the disc and firmware
   identities, every source digest and every image digest, then admits every root through
   the same producer as the claims (the claims syntax stays a developer path; both become
   one `FirmwareStage`). A refused declaration is a typed refusal that names the stage,
   the PC and the declared root it was reached from, so a producer can drop it. Generated
   bodies still check the live bytes at their PC, so a wrong map can only stop, never run
   other code. A map is therefore data-only.
3. **Identity.** `identity.disc` is the SHA-256 of the data track as 2048-byte user blocks
   (the reset runner's media, independent of the container: CUE/BIN, ISO or CHD).
   `identity.firmware` is the firmware image the stages were produced for. One map serves
   one disc with one firmware; a catalog may offer several maps for one disc. A mixed-mode
   volume that counts the audio tracks is accepted, but every file must lie in the data
   track.
4. *Superseded by [ADR 0386](0386-saturn-isolated-derivations.md): guest-made code is a
   `derived` source computed by an isolated call, with no run of the title and no memory
   dump; `materialized` segments and `--dump-ram` were removed.* Original text:
   **Bytes the guest makes are materialized, not stored.** Code the guest writes before it
   runs it (a firmware routine it unpacks, a decompressed or relocated module) is a
   `materialized` segment: the map holds only its length and the image digest. At build
   time the program built so far runs from the player's own disc and firmware until it stops
   at that code; `saturn-reset --dump-ram` writes Work RAM and `saturn-aot --map` takes the
   dumps, using an image only when a dump reproduces its digest. Until then the image is
   *pending*: it is not compiled, nor are the roots and ranges inside it, and the stop that
   reaches it is the typed missing-code stop. No codec has to be known. Bytes that are
   neither explained nor reached by a root are left out of every image. A run of a few
   bounded passes replaces the snapshot. It works for code produced before input; code that
   appears only after player input needs a dump from a recorded input (a later decision).
5. **Bounds.** At most 16 MiB of text, 8 stages, 4,096 images a stage, 65,536 segments an
   image, 131,072 roots a stage, 4,096 `calls` and `tables` ranges a stage, 4,096 sources,
   1 MiB a source. Every refusal is readable. The command line stays a few arguments.

## Decisions for the player-facing path (recorded here, delivered in later tasks)

The player's steps stay: add the disc, add the firmware, play.

- **Containers.** The launcher accepts CHD, CUE/BIN and ISO and derives the data track
  itself. No conversion step is exposed.
- **Finding a map.** The official catalog lists maps as data-only entries keyed by
  `identity.disc` and `identity.firmware`. The launcher downloads the one matching the
  player's disc and firmware automatically, like covers, and builds. When no map matches
  the firmware, it names the firmware revisions that have one. No approval sheet: a map
  executes nothing.
- **Backup RAM.** A new save starts formatted, so a title never shows its "backup memory
  not initialised" notice on first start. The layout used is not hardware-qualified.
- **Where maps live.** The patches repository holds maps beside patches, validated in its
  CI without any game, using this product's parser. They are cooked privately by
  maintainers (the reachability loop and optionally headless decompiler analysis) and
  reviewed like any other package.

## Consequences

- One staged commercial title now builds from its map with no RAM snapshot (aggregate
  results in the startup contract). The few dropped roots are an open coverage item of that
  map, not of the format.
- The claims path and its argument-count bound remain for development only.
- The 68000 sound images and the slave CPU are not yet described by a map; the schema's
  `stages` are the master SH-2's. Adding processors is a schema 2 change.
