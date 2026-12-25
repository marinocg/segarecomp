# ADR 0401 · Widescreen for Saturn

- Status: accepted
- Date: 2026-12-24
- Extends: ADR 0398 (the hardware renderer), 0383 and 0384 (recompilation maps), 0266 (widescreen levels)

## Context

A 3D title leaves out what lies beyond the edge of the screen before it sends anything to the video chip. A renderer that shows more finds
scroll layers there, and holes where the scenery should be. On Genesis a patch package with code of its own adds what is missing. Here the title
can draw it itself: it only has to be told that the edge is further out.

## Decision

1. **The hardware renderer shows dots beside the picture.** Layers, rotations and sprites are evaluated at negative places and beyond the
   last. A clip or window that reaches the edge of the picture goes on beside it, as it is one dot inside: titles hide rubbish in the
   very first column. The software renderer, screenshots and state pictures keep the console's size.
2. **A map may name the comparisons with the screen's edge** (`wide` in a code entry): offset, register, scale. The generated comparison
   reads that register as its value plus scale times `sh2_side`, and restores it. Only comparisons and multiplications are admitted: they write no general register.
   (A second title multiplies half the screen by the distance to test whole objects, ADR 0402.)
   Nothing of the program is changed, in memory or on disc.
3. **`sh2_side` is 0 but in Enhanced (Level 3)**, with the hardware renderer. At 0 the program does exactly what it did. *Extended (Level 2)* shows the sides and
   leaves the title alone; it works with every title.
4. **The existing menu**: Widescreen Mode, Aspect up to 32:9, per game. Without the hardware renderer it says what it needs.
5. **No mod runtime.** Code injection was not needed. It stays the way for what a title does not do at all, such as moving its status display.

## Consequences

- One title needs 14 comparisons, in three routines. All of its 14 stages were looked at in 16:9 and six in 32:9: scenery and objects reach the edges.
- With the comparisons named and `sh2_side` 0, two runs of 23,000 fields together end in the same memory, video memory and cycle count as without them.
- With them in use, the title's own clock stood at the same time after 900 fields in the 14 scenes compared; it draws more, and could slow down elsewhere.
- Enhanced changes what the program does: a state saved in it holds the additional drawing commands. It loads in any mode.
- The status display stays where the console puts it. Texts that slide in from the side are seen waiting there. A background picture that ends beside the screen shows its end.
- Finding the comparisons is work for each title. Other titles get Level 2 until their map names them.
