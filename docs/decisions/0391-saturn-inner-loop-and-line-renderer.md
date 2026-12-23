# ADR 0391 · A fast path beside the reference Saturn scheduler and renderer

- Status: accepted
- Date: 2026-12-22
- Context: ADR 0385–0390. Amended by [ADR 0395](0395-saturn-second-title.md): the SH-2s may now run a little ahead of
  each other, and `--lockstep` is the fast path that equals the reference.

## Context

The scheduler chose the next event and rebuilt every interrupt input for each guest instruction, and
counted every tick of two free-running counters as an event. The renderer decided each pixel of each
layer from the registers. A title ran at about 12 fields a second. Measured during play, almost all
executed instructions were the two SH-2s waiting: one for the next field, the other for the first.

## Decision

1. **Both slow paths stay, unchanged, as the reference.** `--reference` selects them. The fast paths
   must give the same machine state at every field and the same pixels; they add no approximation.
2. **`stretch` runs what issues strictly before the next event**: SH-2 instructions that only touch
   ROM and Work RAM, and the sound CPU. A device access, an exception, an interrupt to take or an
   image to select is refused before it has any effect and runs on the reference path.
3. **Counter ticks nobody can notice are applied at once.** Overflow, compare matches and captures
   remain events at their exact tick.
4. **A waiting loop is skipped, not guessed.** A CPU waits when it returns to the same PC with the same
   complete state after only reading, without replacing a cache line. Whole turns are then taken at
   once, up to the next event. A write by the other CPU to a word the loop read first brings the
   waiting CPU to that moment. Any event that could have changed something restarts the observation.
5. **`draw_line` decides each layer once a line** and keeps the last character of a layer.
6. **A run yields at the edge that starts a field**, so inputs apply at the same tick in either mode.
   `--fields=N` stops there. An instruction budget only counts reference steps.

## Consequences

- About seven times faster in play. With sound, the window needs about 12 of the 16.7 ms a field lasts on a
  16-thread desktop (Ryzen 7 5800X), so a computer a third slower would not keep up. One title was
  measured; others may differ. The threaded drawing and `sh2_burst` of ADR 0392 are included.
- Tests: two SH-2s that only wait for each other, through RAM and through the timer, with and without
  the cache, end every compared field alike; 6,000 lines of random registers and memory are drawn
  alike. Two runs of one title, 3,600 and 5,000 fields
  including play, ended with identical state, sound RAM and video memory, and 375 identical frames.
- An earlier version of this record gave a higher speed and a 4,200-field comparison. Those runs had stopped
  at a static screen; the figures here are from play.
- A trace or a boundary observer turns the inner loop off.
