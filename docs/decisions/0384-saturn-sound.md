# ADR 0384 · Saturn sound, made by a listener

- Status: accepted
- Date: 2026-12-22
- Context: ADR 0377, 0381–0383.

## Context

Sound programs ran and wrote the sound chip's registers, but nothing turned those into samples.

## Decision

1. **`sat_synth` only listens.** It reads the registers and sound RAM the machine already keeps. The
   console cannot read anything it makes, so a machine without one, or with one, ends in the same state.
2. **It follows the machine's clock.** The samples due are made before a slot or volume register
   changes and before a key request, and otherwise every 16 lines. A sample is 1/44100 s of console time.
3. **The 32 voices:** 8 and 16-bit samples, four loop modes, the envelope with key rate scaling, pitch and
   amplitude LFOs, noise, modulation by other voices, pan, send levels and master volume.
4. **The effect processor runs its 128 program steps** over its own delay memory. Its writes do not reach
   sound RAM, which is a known difference: a program that reads that memory back would not see them.
5. **The viewer keeps about 60 ms of sound queued** and corrects drift by at most half a percent of pitch.
   Volume and mute are the shared viewer's.
6. **The viewer draws a field on a second thread** while the next one runs, one field later. A line
   is noted when it is due, and drawn at once if the memory it uses is about to change. The pixels are the
   same. Headless runs draw in place.
7. **Generated code gains `sh2_burst`**, which runs straight-line code without returning for each instruction,
   and DMA beats run inside `stretch` (ADR 0383). Both remain equal to `--reference`.

`--wave=FILE` writes the sound of a headless run.

## Evidence and limits

- `saturn_synth` checks loop orders, pitch, levels, pan, envelope times and an effect program against
  values worked out by hand from the register definitions.
- The output was compared sample by sample with a locally built Mednafen SCSP, a private oracle that is
  neither shipped nor linked: 2,000 random programs over every voice feature, FM and the effect processor,
  and 7.2 million samples (165 s) of one title. After corrections to backward loops, FM interpolation, envelope
  bypass, short waves and held effect outputs, **none differ**. Hardware was not compared: the sound is as
  right as that reference, and **not hardware-qualified**.
- The slot monitor keeps its earlier model and does not read the envelope made here.
- CD audio enters through the external inputs (ADR 0385).
