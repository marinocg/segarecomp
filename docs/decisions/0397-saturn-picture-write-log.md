# ADR 0397 · The Saturn picture thread replays memory writes; cheaper lines

- Status: accepted
- Date: 2026-12-24
- Amends: ADR 0391, 0392 (the line renderer and its thread), 0395 (24-bit mixing). Corrects a figure in 0396.

## Context

Finished lines are only noted, and another thread draws them. When a title wrote to VRAM or colour RAM in the middle
of a field, the lines noted so far had to be drawn first, by the thread that runs the console. In one title's play that was about 140 of
224 lines a field: the console waited for its own picture although a thread was free to draw it.

## Decision

1. **Writes to VRAM and colour RAM are logged**, with the old and the new value, if they change something. A noted line
   remembers how far the log was.
2. **The picture keeps its own copy of these memories** and applies the writes between the lines. Nothing is drawn early,
   and the memories are no longer copied every field.
3. **If the log is full (65,536 writes a field), the result is still exact**: the memories are wound back to the start of
   the log and played forward again, line by line, as before on the console's thread.
4. **Lines cost about a quarter less**: the palette is kept converted, windows are decided once between their edges, the dots of a character
   or bitmap row are read together, empty ones are skipped, and the colour offset is added to three channels at once.
5. **The picture is not split over more threads.** The console now waits 0.1 ms a field or less for it.

## Consequences

- One title's demonstration of play, the same 3,000 fields, on a Ryzen 7 5800X with a software renderer: 126 fields a
  second in the window before, 160 after; 101 and 117 on one thread without a window. A public emulator runs that scene at 142.
- The comparison in ADR 0396 that called that emulator twice as fast measured a movie on its side, not play.
- The pixel-by-pixel renderer stays the reference. 6,000 random lines, and 60 rounds of fields drawn later while the console writes,
  overflowing logs included, are the same. So are 63 captured pictures, and 300 frames of two titles.
- What limits the window now is the console's own thread: the SH-2s, the sprite processor and the sound.
