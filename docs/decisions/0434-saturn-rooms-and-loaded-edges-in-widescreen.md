# ADR 0434 · Rooms and loaded edges in Saturn widescreen

Accepted. Extends ADR 0401 and 0412 (`wide` and `machine.side` of a map) and 0403 (sprites pinned to the window).

## Question

A 2D title with rooms scrolls until the picture touches the end of the room. Beside a wider picture there is then nothing
to show, but there is something in video memory: what is left of the last room, or the other side of the map, which
repeats. Moving the title's limits for its view inwards by the sides was tried. It is wrong: the title places the player
by where the view was before the limit was applied, so on entering a room the player lands beside the floor. It also
cannot help a room that is one screen wide.

Two of the titles this was made for never clear a frame buffer: their lists begin with a rectangle over the last picture.
The hardware renderer, which draws the sides, took no such list, and the picture stayed as it was.

Some titles read an edge from memory and use it in an instruction that no hint may name, a store.

## Decision

1. **`machine.room` of a map** names the scroll screen that shows the room (`layer`, 0 to 3) and where in work RAM the
   title keeps its view's `position` and the `left` and `right` ends of the room, as 16-bit numbers in dots. Beside the
   picture, layers and the backdrop are shown as far as the room goes on, and are black beyond. Sprites end there too,
   unless a mod pinned them to the edge of the window.
2. **The picture's own scroll is the place.** What the title has in memory may be a few fields ahead of what is shown.
   The position in memory only tells which repeat of the map the layer's scroll stands in. If the two are more than 64
   dots apart, the layer does not show the room (a menu, a movie, a change of rooms) and both sides are black.
3. **The title is not touched.** The addresses are read for the display only, never written.
4. **`wide` also admits loads** of 16 and 32 bits, from memory or from a constant beside the code: what was loaded moves,
   the address does not.
5. **A list that begins with a solid rectangle over the whole width counts as a clear**, if what the rectangle leaves out is
   known: lines of one colour (the bars of a lower picture, two stray dots a line allowed), or lines that solid polygons of
   the same list cover for three quarters or more. A hole then shows the scenery behind it, where the console shows what was there before. A
   panel that a title painted once and keeps is not covered, so such a list is still left to the software renderer.
   The rectangle goes on beside the picture.

## Consequences

- A program from a map without a `room` is unchanged, and so is the picture at the console's width.
- The extended widescreen level, which leaves the title alone, ends at the room too.
- The ends are vertical. A room that ends above or below needs nothing, as the picture does not grow there.
- A frame buffer cleared to another colour than 0 is right with the hardware renderer now: for whole numbers Vulkan takes
  the clear value's bits as they are, Metal converts it.
- In long sessions of Sega Rally and Daytona USA more than 98 of 100 drawing lists are taken now; before, next to none of
  Daytona's were.
- Tested by made-up rooms on a graphics processor (the ends, a room of one screen, a layer elsewhere, a pinned sprite) and
  by the differential run of compiled blocks against single steps, now with moved loads.
