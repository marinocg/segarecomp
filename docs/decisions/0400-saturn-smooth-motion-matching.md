# ADR 0400 · Finding a sprite again for Smooth Motion

- Status: accepted
- Date: 2026-12-24
- Amends: ADR 0398, decision 5

## Context

Smooth Motion paired each sprite with the nearest one of the same character and colour in the previous list. A 3D title draws hundreds of parts, many
alike. In play, characters wobbled, rows of equal objects jumped by one, and sparks flew across the screen: a part was paired with its like.
In a scene that stood almost still, 1.3 % of the parts were bent by more than 12 dots.

## Decision

1. **The order in which the program wrote its commands is the identity.** A title links commands by depth, so the drawn order changes in every picture, but
   it writes object after object, part after part. Each sprite keeps its command's address, and the lists are compared in that order.
2. **The two lists are aligned like two texts**, by what the parts are, how little they are bent and how far they are off their course. An object can be written at
   another place than before, so what one round leaves over is aligned again among itself.
3. **A movement is believed** if it is 5 dots or less, goes on as the part moved before, is that of a part written beside it, or if no other part is like it. Else the part
   appears where it is. Sparks are placed anew in every picture; there is nothing between two places.
4. **Corners**: a part keeps its own movement if another at that corner shares it, else takes what the parts written nearby agree on.
   A new face goes with the body it belongs to. A new upright sprite simply appears.

## Consequences

- Recorded lists of nine scenes of one title: parts bent by more than 12 dots fell from 1.3 to 0.1 % in a still scene and from
  3.8 to 0.4 % in fast play; in the worst scene from 5.5 to 3.5 %.
- A picture left out and guessed from its neighbours is over 3 dots wrong for 21 % of the parts in fast play, 33 before; much of what is left are sparks.
- About 1 ms for each picture the game draws, 0.1 before.
- Not perfect: a fast part that turns over, or one of two alike that cross, can still be mistaken for a moment.
