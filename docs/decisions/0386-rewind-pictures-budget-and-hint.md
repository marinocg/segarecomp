# ADR 0386 · Rewind: full-size pictures, a full minute everywhere, and a hint

- Status: accepted
- Date: 2026-12-22
- Amends: ADR 0278, 0279 (picture size and memory budget of rewind), 0385 (Saturn's span).

## Decision

1. **A moment keeps the console's own picture**, up to 352x256 (it was at most 160x112). A larger frame is reduced to fit;
   none is enlarged. The same picture is shown for a save state. Pictures shown smaller than they are get smoothed,
   enlarged ones stay crisp.
2. **The rewind budget is 256 MB** (it was 96 MB), so that the 60-second target is met on every console. It is a limit, not
   an allocation: a minute takes at most about 60 MB on Genesis, 32 on Master System, 154 on Sega CD and 165 on Saturn. Before,
   Sega CD kept about 43 seconds and Saturn 35. `SEGARECOMP_REWIND_BUDGET_MB` still changes it where it did.
3. **Low resolution stays available** as "Low-res rewind pictures" in a game's System page and "Rewind pictures" in the
   launcher's settings (`rewind.low_resolution` in the viewer settings file, written only when chosen). It applies to
   the moments taken from then on. It saves memory for pictures only, about 5 to 13 MB a minute.
4. **A hint shows how to rewind** once a session, about a second after the first picture, at the lower centre for some six
   seconds: `F7`, and with a controller the two triggers by the names printed on it. A Saturn pad uses the triggers in the
   game: there holding Back for half a second opens rewind, a tap opens the menu when the button is let go, and the hint
   says so. For a controller without triggers the button that opens the menu is named. The hint is not a toast. It
   takes no input, ends when the menu or rewind opens, and is not shown when rewind is unavailable.

## Consequences

- State files grow by the picture, about 110 KB. Files made before stay valid. A program built before this change reports a state
  made after it as unusable, because it accepts only small pictures.
