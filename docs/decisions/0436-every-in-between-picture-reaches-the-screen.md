# ADR 0436 · Every in-between picture reaches the screen, and shows only what was there

- Status: accepted
- Date: 2027-01-02
- Extends: [0377](0377-viewer-presentation-effects.md), [0417](0417-genesis-runtime-fast-paths.md), [0419](0419-a-hardware-canvas-for-mods.md)

## Context

Smooth Motion (ADR 0377) was verified picture by picture, and its cost was measured as processor time. Neither says what a display shows. Measuring that, with the time of every refresh and the moment of the game
each picture belongs to, and comparing the pictures with the frames around them, found five faults (`docs/testing/performance-smooth-motion-display.md`):

- **The picture went back.** The program finishes a frame and makes its pictures, then runs the game's next frame while those pictures are shown one by one. The next frame's pictures were made in the same
  buffers, with the same plan. So every picture still waiting turned into one of the next frame, and was followed by an earlier one. At 120 pictures a second every second step went back.
  The tests could not see it: they show all pictures of a frame at once.
- **A late picture made the next ones late.** Pictures that were due together were presented one after another. With VSync each waits for a refresh, and the game waited with them.
- **Strips at the edges.** An in-between picture stands a little before the finished one, so it shows map cells that have just left the screen. Games reuse the memory of such a cell at once: a strip of wrong tiles flashed at an edge.
- **A line beside the original picture.** A widescreen provider answers for the scroll of the finished frame only. Every cell of an in-between margin was refused and came from the VDP's own plane, which holds no map beside the screen.
- **Figures that jumped.** A sprite was recognised by tile number and size. When a figure changes its pose, an arm or a leg is found again at another place, and the whole figure was drawn up to 30 pixels off, for one frame.

## Decision

1. **Two sets of pictures.** `GenesisFxPictures` holds the pictures of one frame with everything they need: plan, views, depth ranks, the provider's layers and fixed overlay. One set is made while the other is shown;
   `fx_take` swaps them. Nothing of a shown set is written until it is replaced.
2. **Pictures are shown while others are made.** Between two renders `fx_produce` calls the adapter, which presents what is due. The longest time without a look at the clock is one picture, not eight.
3. **Of several due pictures the newest is shown.** The others are skipped and counted.
4. **An even clock.** A frame's pictures start one console frame after those of the frame before, not when the loop happens to arrive. The clock follows the loop by an eighth of the difference. When they are more than a
   quarter of a frame apart (a menu, a stall), it starts again.
5. **A mod's canvas waits instead of going back.** The store of ADR 0419 keeps two scenes. When the mod has made a newer one before the last pictures of a frame are shown, those stay at the scene they were moving to.
6. **Cheaper pictures.** The row mixer of ADR 0417 works on blocks of 16 pixels and selects with byte masks. Plain loops over the whole row were vectorized by GCC only above `-O2`, and by clang only in part.
   Eight-byte moves are moves and not byte loops, colours are written two pixels at a time, and the presenter copies what lies under a HUD in stretches instead of asking for every pixel. All results are the same bytes.
7. **The performance report counts** `smooth_pictures_planned`, `smooth_pictures_shown` and `smooth_pictures_skipped`.

8. **A cell is shown as the frame had it that showed it.** What is on the finished screen comes from the finished frame, what is not comes from the frame before. For this the viewer keeps the VRAM of the frame before
   (`GenesisVdpViewShift::before`), and the producer records the words a provider gave for the cells beside the finished picture (`GenesisVdpBeside`). In-between pictures read the two records and never ask the provider.
9. **Figures stay whole.** A sprite is the same as before only with the same tiles, *the same content in them*, size, palette and flips, near to where it was going. A change of more than 6 pixels in its speed is not believed until a later
   frame repeats it, unless a plane moved just so: then the camera did. A part without such a witness moves with the part it touches. Else, if the figure was drawn
   anew in the same tiles and the same arrangement, its parts say how far it came. Else it moves as the figure did before, for 6 frames at most, or with the scenery it stood in; else with the nearest part that has a witness. What stands still is settled first.

## Consequences

- Motion on the screen never goes back. An uneven step now means a picture that was not ready, and the report says how many there were.
- The second set costs memory: about 2 MB at 120 pictures a second, 6 MB at 480 in widescreen. The pictures are only allocated with an effect on. The kept VRAM and the recorded cells of two frames take 0.8 MB.
- Presents made between two renders are counted in the report's `emulation` span too, because the guest's frame is being published at that moment.
- In-between margins are right without any change to a mod, and cost less: no provider calls.
- The first step of a sudden fast movement of a known sprite is shown without in-between pictures. Before, it was guessed.
- Changes of pose, colour cycles and animated tiles still change 60 times a second, with the frame they belong to. Only movement is shown in between.
- A sprite that leaves the screen is gone in all pictures of the next frame, not only in the last.
- A mod's canvas reaches the next scene early at high rates and waits there. Even motion needs a third scene in the store. This path needs a graphics processor and was not measured.
- Everything still runs in one thread. That is enough for the rates offered on the machines measured; if it is not on another, pictures are skipped and the game keeps its speed.

## Alternatives

- *Asking the provider again with the in-between scroll.* Providers check the scroll against the frame they prepared, and rightly refuse. Loosening that would be a change to every mod.
- *Estimating the motion from the pixels, as a television does.* Invents pixels where things cover each other. The scroll registers and the sprite table say exactly what moved.
- *Making the pictures in a second thread.* The renderer and a mod's scenery callbacks use state of the guest thread. It would have to be copied for every frame, and the measurements do not call for it.
- *Showing all pictures before the game's next frame.* Leaves the guest no time at 480, and adds its time to the delay of a button press.
- *Making each picture just before it is shown.* Needs a copy of the whole video state and the mod's answers, for the same work in total.
