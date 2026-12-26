# ADR 0377: Viewer presentation effects - in-between pictures, stereo views and dither blending

Accepted. Extends the presentation-only rule of [ADR 0262](0262-seg-118-genesis-level2-extended-backgrounds.md) to pictures that the console never drew. Genesis viewer first; the arithmetic and the
menu are shared.

## Context

A generated program knows more about a picture than its pixels: the scroll of both planes per line and column, the sprite table, the tiles and the colours of every line. A player with a 120 or 240 Hz
display still sees 60 pictures a second, a game that draws depth with two planes still looks flat, and the one-pixel checkerboards that a television blurred into translucency are plain dots on a
sharp display. A filter over finished pixels has to guess motion and depth. The renderer does not.

## Decision

1. **A view shift, not a filter.** `GenesisVdpViewShift` moves planes (per line, and per 16-pixel column vertically) and sprites by whole pixels inside the one existing renderer. It is `NULL` by
   default and changes nothing then. Priority, window plane, line effects and the widescreen columns follow because the same code draws them.
2. **In-between pictures.** The positions of the last two finished frames are recorded. A picture at phase *p* is the newest frame with everything moved *(1 - p)* of the way back. Scroll takes the
   short way around its plane. A sprite is recognised by tiles, size and palette; one that changed its tiles follows its nearest neighbour that did not, so an animated figure stays whole.
   A jump of more than 32 pixels in one frame, or a screen where half of the lines jump, is a cut and shows the new frame at once.
3. **An arbitrary rate.** `sv_fx_plan` places the pictures of each frame. Whole multiples of the console's rate end on the finished frame; every other rate keeps one uniform clock across frames. The
   limit is the display's rate with VSync on, and eight pictures per frame.
4. **Stereo.** The second eye is the same frame with Plane B farther by the chosen depth and the sprites nearer by a quarter of it. Plane A and the window plane stay on the screen, so text is not
   doubled. The two views are merged for red/cyan or green/magenta glasses.
5. **Dither blending** mixes the two colours of a one-pixel checkerboard, and optionally of alternating columns, half and half. Its rules match neither text nor outlines nor single dots. In a checkerboard both the dots
   and the background between them are blended, and a lone dot diagonal to a recognised one of its colour belongs to the pattern too, so a slanted side (a light beam) keeps no row of dots. What lies behind a dot is
   taken from the pair of opposite neighbours that are most alike, so a line behind the pattern stays sharp; the earlier five-pixel average smeared it. The columns are recognised by the drawn lines alone (three or
   more side by side, each at least three rows long), so a striped ghost is blended in front of detailed scenery too, and a line is followed to its end; what lies between the lines may be anything. Each of their
   pixels is the mean of itself and the one to its right, the narrowest filter that removes the columns (the picture behind them moves by half a pixel). Sparse patterns (one dot in four, the faint fringe of a fade)
   are not blended: the same rule would take stars and fine detail. It cannot tell a drawn grille from a striped shadow: that is why lines are a separate choice. The outermost columns of a picture follow the pattern
   beside them: the original picture and the wide one are blended separately, and an unblended column showed as a line where they meet.
6. **Mods.** A provider is asked once per frame. The extra views replay its decision and forward its scenery lookups. A solid panel it draws over a margin (a curtain) keeps the wider of the last two
   shapes in an in-between picture, so it never uncovers what the finished frames covered.
7. **Presentation only.** The guest, save states, rewind, sessions, screenshots of the source picture and headless programs never see an effect. Everything is off by default, and the settings file
   names an effect only when it is on. An extra picture of a frame is not counted by the coverage and diagnostic counters.

## Consequences

- An in-between picture is exact: `genesis_viewer_effects_test` compares it byte for byte with what the VDP draws when the registers and the sprite table really hold the positions in between.
- Smooth Motion delays the picture by up to one frame, because the end of a movement must be known.
- A bitmap that the game redraws (software scaling, rotation, a palette fade) has no motion to follow and steps at the game's rate.
- Interlace mode 2 is shown without effects. A frame that carries virtual sprites has no second view, so it gets no in-between picture, stereo view or volume; Dither Blending needs none and blends its finished
  pictures, the virtual sprites included.
- Each extra view costs one more render of the frame.
