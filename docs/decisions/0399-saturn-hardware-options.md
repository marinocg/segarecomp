# ADR 0399 · Options of the hardware renderer, and their page

- Status: accepted
- Date: 2026-12-24
- Extends: ADR 0398 (the hardware renderer), 0381 (options saved for a program)

## Context

The hardware renderer knows what every dot is: a texel of a polygon, a mesh, a layer. That allows what a filter over a finished
picture can only guess at. The choices need a place of their own, and what suits a 3D game does not suit one with drawn sprites.

## Decision

1. **A page, Hardware Renderer**, below Video & Display: three presets and every option, with the paused picture drawn
   again at each change. *Original* is the console's pixels; *Clean*, the default, the window's size with anti-aliasing and dither blend; *Modern* adds
   smoothing, Smooth Motion at the display's rate and smooth fades. Any other combination is *Custom*.
2. **They belong to the game.** They are saved in its profile, which only widescreen used so far; the global file holds the defaults.
3. **Dither Blend** (default on). The console's mesh flag says which sprites are drawn as every other dot. They go whole into a second pair of images; what
   is drawn over them removes them there. The picture is then composed with and without them and averaged, so a mesh is also transparent over the scroll layers.
   Two meshes at the same place hide each other, as on the console. A dither that is part of a drawing is left alone.
4. **Anti-aliasing** draws 4 or 16 whole samples a pixel and averages them. Multisampling would smooth only outlines, and codes cannot be averaged.
5. **Texture smoothing**, separate for polygons, upright sprites and layers: *Sharp* softens only the joint between two texels, *Smooth* blends
   four. Palette colours are looked up first and blended then. A shape ends where less than half of the four is visible, so transparent
   texels give no fringe. Rows and columns of a layer that lie side by side only on the screen, such as a film packed into a bitmap, are
   blended with what is beside them there.
6. **Smooth Fades** moves colour offsets, mixing ratios and palettes with Smooth Motion. A colour that changes by more than 48 of 255 in one
   picture is another colour and changes at once.
7. **Layers are composed from the front** and those behind something solid are not computed. The result is the same.

## Consequences

- Composing from the front left 63 captured pictures equal byte for byte. At the console's size *Sharp* equals no smoothing (`saturn_hardware_test`).
- One title's demonstration of play, Radeon RX 9070 XT, no clock: 118 fields a second with *Clean* at 2816x1792, 125 with the software picture. With smoothing, anti-aliasing,
  fades and four pictures a field at 1056x672, 64 fields, that is 256 pictures, a second; at 2816x1792, 43.
- *Smooth* softens small text. 16 samples falls back to 4 where a side would pass 8,192 pixels.
- A half-transparent sprite that is also a mesh is blended half and half, not a quarter.
- Not tested beyond ADR 0398's one card and system.
