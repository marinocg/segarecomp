# ADR 0420 · Hold the game and look at its pixels

- Status: accepted
- Date: 2026-12-31
- Relates to: ADR 0418 (the CRT television), 0273 (the performance overlay)

## Context

The CRT television judges what is a pattern and what is a small letter. When a player asks why something blends or does not, a screenshot does not answer: it shows the result, not the reason, and the moment is gone in a sixtieth of a second.
The viewer had figures about speed (F3) and nothing about pixels.

## Decision

1. **Freeze and Inspect** (F10, or System in the menu) holds the running game, for every console of the viewer. It runs like the menu, inside `sv_host_service`, so nothing in the game changes while it is held. **N** lets it go on until one
   more picture has been presented and holds it again; buttons held down reach the game, the keys of the inspector do not.
2. **A magnifier** follows the mouse: the console's pixels, and with the television on also what it makes of them before the tube, and what it decided. Under it stand the position in the console's picture, both colours and the decision in words. It
   stands in the half of the window where the mouse is not.
3. **Pattern View** (Shift+F10, V while held, or Television Options) shows the decision for the whole picture while the game runs: green for stripes and checkerboards, blue for dots at every fourth pixel or further, yellow for gaps
   closed in a pattern, red for what looks like a pattern but is too small to be sure of and stays as it is. The colours come from the shader that decides (`patch.frag`), not from a second search that could disagree with it.
4. Nothing of this is saved. It is off at every start.

## Consequences

- The position takes the bulge of the glass and of the CRT presets into account.
- The colours of the television in the magnifier are those before scanlines, phosphors and glow, which spread over many pixels of the window.
- The magnifier reads the console's own picture. It is not offered while a mod draws the game anew, nor for the columns Saturn's hardware renderer adds beside it; holding and stepping work there too.
- Pattern View marks every pixel with more than a third of the full strength, so a faint pattern is as green as a strong one.
