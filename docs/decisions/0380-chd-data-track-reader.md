# ADR 0380 · A bounded reader for the data track of a CHD

Accepted.

## Question

Disc images are commonly kept as CHD. A Saturn build needs only the disc's data track as
2048-byte blocks, checked against the map's digest. Which reader should provide it?

## Decision

1. **A reader of our own, for the data track only** (`segarecomp/chd.hpp`), rather than a new
   dependency: the build needs one track, and the product already treats media as untrusted
   input with bounded readers.
2. **Version 5, every hunk form that occurs in data tracks:** stored, zlib, LZMA and FLAC,
   and self-references. A compressor chooses per hunk, so FLAC does appear in data tracks.
   Zstandard hunks, parent (delta) images and other versions are refused by name.
3. **Checked twice.** Each hunk is checked against the CRC-16 in the file's own map, except
   when the compressor removed its error-correction bytes, which the reader does not
   rebuild. The digest of the whole track then decides identity for every container.
4. **Audio tracks are not read.** They are listed, not decoded.

## Consequences

- Synthetic images cover every form, both track types, refusals, truncation and 150 random
  single-bit changes. A changed file never yields a different track.
- One commercial CHD gives exactly the digest its CUE/BIN-derived track has.
- A title that plays CD audio needs audio tracks later; that is a separate decision.
