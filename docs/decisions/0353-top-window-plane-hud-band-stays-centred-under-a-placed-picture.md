# ADR 0353: a top window-plane HUD band stays centred while the picture is placed

- Status: Accepted. Extends [ADR 0315](0315-asymmetric-widescreen-viewport.md) (the placed picture) and [ADR 0318](0318-window-plane-hud-band-centred-and-bordered.md), whose
  "a non-bottom band" was out of scope. Product-only, no game knowledge, ABI 2 unchanged. The bottom band of ADR 0318 is unchanged.

## Context

A provider may place the native picture asymmetrically in the planned total (ADR 0315), for example at a level's first column. Some games draw their status bar with the VDP
**window plane over the top rows of the picture**, and the window there is mostly transparent: the scenery of Plane B shows between the HUD's elements. Streets of Rage 2 is
one example: five cell rows, with the name, the life bar, the score and the timer over the level's background. Under a placement that HUD moved with the picture: at an
area's start it sat at the left edge of a 2:1 view and slid to the centre as the camera moved.

ADR 0318's rule for a bottom band does not fit here. That rule shows the band's native row centred, with the backdrop on both sides. A top band of this kind has scenery behind
it, so centring the native rows would shift that scenery by the placement against the rows below, and the backdrop would cut the level's background off beside the HUD.

## Decision

1. **The band is detected from the VDP state.** A top band is the run of rows, starting at row 0, on which the window plane covers every column of the picture. A window
   that covers the whole picture is not a band. A band is looked for only when the picture is placed (`shift != 0`). A centred picture's native rows already show the HUD at
   the centre, so nothing changes for it, byte for byte.
2. **The producer recomposes the band rows across the whole surface.** Surface column `X` composes:
   - the window plane's pixel at screen column `X - side`: the window is fixed to the screen, so it keeps the column a centred picture would give it;
   - Plane B and the sprites at screen column `X - left`: the world follows the placement, as on every other row;
   - the VDP's own six-layer priority and shadow/highlight rules, with Plane A absent (the window owns these rows).

   The left-column blank (register 0) applies to the placed picture's first 8 columns. Extension columns the centred window does not reach keep the pixels the producer made
   for them. Where the window does reach an extension column, Plane B there is the VDP's generic sample: a provider's authored Plane B word is not consulted on these rows.
   Sprites beside the picture are drawn only when the sprite level is produced.
3. **Reported as `GenesisExtensionResult::top_band_rows`**, passed to the presenter as `SvExtendedSurface::top_rows`. It is validated as
   `0 <= top_rows <= height - hud_rows`.
4. **The presenter shows the band rows from the surface** across the full width whenever the whole surface is shown. This replaces the native picture and the side treatment
   on those rows, so Raw, Comfort and Borders show the same band. When only the native picture is shown (4:3, Original, a narrower plan), it is shown as produced. The overlay
   background lookup follows the band.

## Consequences

- At every placement the top HUD sits at the centre of the view, while the scenery behind it and beside it stays continuous with the rows below.
- Without a placement, and for games without a full-width top window, the output is unchanged.
- Virtual-sprite contributions are composed into the surface's extension columns. On band rows, their pixels inside the picture columns are not re-composed.
- Tests:
  - `genesis_native_compat_tests` (`top_window_band`): placements from all-right to all-left are checked against an independent reference. That reference is the frame
    without its window, produced symmetrically and cropped, with the centred window's tile colours laid over it. The centred case is checked byte for byte, and a
    whole-picture window is checked not to be a band.
  - `sv_hud_band_test`: band rows are presented from the surface in Raw, Comfort and Borders, the rows below keep the placed picture, and the geometry checks hold.
