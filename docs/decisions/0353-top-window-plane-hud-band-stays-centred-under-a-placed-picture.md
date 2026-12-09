# ADR 0353: a top window-plane HUD band stays centred while the picture is placed

- Status: Accepted. Extends [ADR 0315](0315-asymmetric-widescreen-viewport.md) (the placed picture) and [ADR 0318](0318-window-plane-hud-band-centred-and-bordered.md), whose
  "a non-bottom band" was out of scope. Product-only, no game knowledge, ABI 2 unchanged. The bottom band of ADR 0318 is unchanged.

## Context

A provider may place the native picture asymmetrically in the planned total (ADR 0315), for example at a level's first column. Some games draw their status bar with the VDP
**window plane over the top rows of the picture**, and the window there is mostly transparent: the scenery of Plane B shows between the HUD's elements. Under a placement that
HUD moved with the picture: at an area's start it sat at the left edge of the view and slid to the centre as the camera moved.

ADR 0318's rule for a bottom band does not fit here. That rule shows the band's native row centred, with the backdrop on both sides. A top band of this kind has scenery behind
it, so centring the native rows would shift that scenery by the placement against the rows below, and the backdrop would cut the level's background off beside the HUD.

## Decision

1. **Detection is a geometric policy, not HUD recognition.** A top band is the run of rows, starting at row 0, on which the window plane covers every column of the picture
   (the union of the vertical and horizontal window regions, read per line from the raster state). Nothing checks what the window shows: any full-width top window is
   treated this way, whether a game uses it for a status bar or for anything else. The policy is safe for any content because of rule 2: the window keeps the pixels the
   VDP gives it, only its column moves with the view instead of the world. One exception, from rule 2: the left-column blank stays on the placed picture's first 8 columns,
   so it hides 8 window columns at the placement and the band shows window columns 0..7, which the VDP blanks. Not a band, and so left as before:
   - a centred picture (`shift == 0`): its native rows already show the window at the centre, byte for byte;
   - a window that covers the whole picture;
   - a partial-width window (it does not own every column of a row);
   - a frame whose provider can submit virtual sprites (rule 5).
2. **Composition contract.** On a band row the producer recomposes every column of the surface. Surface column `X` is the VDP composition of:
   - **the window** at screen column `X - side`, the column a centred picture gives it (the window is fixed to the screen). Where `X - side` is outside the picture there is
     no window and no Plane A: the window owns the row, so Plane A is absent everywhere on it, as on any window row;
   - **Plane B** at the placed picture's screen column `X - left`. Inside the picture that is the native plane from VRAM, exactly as the native picture draws it. Beside the
     picture it is the candidate the producer already resolved for that cell on that row, by the ordinary rules: the provider's word (ADR 0314), a frame-start VRAM answer
     (SEG-152-T007), or the generic sample when the provider leaves the plane generic. It is resolved once and reused; the band never asks the provider again or replaces an
     answer with a generic sample;
   - **the sprites** of the row's sprite layer at `X - left`, the same layer the rest of the row uses: beside the picture only when the sprite level is produced, inside the
     picture always (as in the native picture);
   - the VDP's own six-layer priority and shadow/highlight rules (operators included), and the left-column blank (register 0) on the placed picture's first 8 columns (the blank belongs to the
     picture, as on the rows below; it is not moved with the window).

   Equivalently: the band row is the frame the VDP would draw if the window were Plane A scrolled to the centre, cropped at the placement. That equivalence is the test oracle.
   Winner classes (ADR 0312) are recorded for the extension columns of band rows from the same selection, and the extension sprite-pixel count is taken from the recomposed
   pixels, so a band row is counted once, against what is shown.
3. **Reported as `GenesisExtensionResult::top_band_rows`**, passed to the presenter as `SvExtendedSurface::top_rows`. It is validated as
   `0 <= top_rows <= height - hud_rows`, so a top band and an ADR 0318 bottom band may coexist when they do not overlap.
4. **The presenter shows the band rows from the surface** across the full width whenever the whole surface is shown. This replaces the native picture and the side treatment
   on those rows, so Raw, Comfort and Borders show the same band. Beside the picture the band shows the resolved Plane B (rule 2), which for a generic provider is the
   generic sample, not the Comfort fill or the Borders frame; unlike an ADR 0318 bottom band, whose sides are the backdrop. This keeps the scenery continuous with the
   rows below; a side treatment on band rows is a separate presenter decision if wanted. When only the native picture is shown (4:3, Original, a narrower plan), it is shown as produced; the
   count is taken from each presented surface, so switching modes never shows a band from an earlier frame. The overlay background lookup follows the band.
5. **Bounded fallback: no band for a virtual-sprite provider.** When the frame's provider can submit virtual sprites (the sprite component, the overlay capability, an
   overlay buffer and an adapter that carries a set), the band is not recomposed and is not reported. The
   compositor (ADR 0303, ADR 0312) draws those sprites over the native picture and its per-pixel classes, with the window at its native position; a centred window on the
   same rows would contradict both. The fallback is decided per provider, not per frame (on the adapter and its capabilities, never on what a frame accepted),
   so the HUD does not jump when a frame accepts no HUD or submits no sprite. The producer therefore never reports a band together with virtual sprites; the presenter
   relies on that and does not check it itself. It discards
   nothing a provider gave: its scenery words, virtual sprites and overlay are composed exactly as without this decision, and the window stays at the placement, as before it.
   Moving the window for such providers would need the compositor to work on recomposed rows; that is a separate decision if a game needs it.

## Consequences

- At every placement the top window sits at the centre of the view, while the scenery and sprites behind it and beside it stay continuous with the rows below.
- Without a placement, and for frames without a full-width top window, the output is unchanged, byte for byte.
- No provider contribution is dropped or resolved twice on band rows. The band costs one extra pass over its rows; the sprite layer and the Plane B answers are reused.
- Review findings corrected: the first version re-sampled the generic plane beside the picture on band rows (dropping a provider's words), built the row's sprite layer a
  second time, and counted the extension sprite pixels of band rows against the pixels before recomposition. The second version decided the virtual-sprite
  fallback on the frame's accepted HUD, so a provider whose HUD component changed between frames moved the window between the placement and the centre.
- Tests (project-authored synthetic scenes, no ROM):
  - `genesis_native_compat_tests` (`top_window_band_oracle`): every placement 0..78 of a 16:9 total, centred included, against the window-as-Plane-A oracle (rule 2), every
    pixel and every extension class; mixed-priority window, Plane A, Plane B and sprites; sprites crossing both picture edges and the band's last row, and wholly in either
    margin. Variants: shadow/highlight with operator sprites, the left-column blank, authored Plane B words that differ from VRAM (checked to differ) under transparent and
    opaque window pixels, a simultaneous bottom band, and all of them together. The sprite-pixel count and surface also equal the oracle scene produced at the same placement.
    Partial-width windows (left and right) and a whole-picture window are not bands. The virtual-sprite fallback is checked against the oracle with the window unscrolled, for frames that accept the HUD and frames that do not.
  - `genesis_native_compat_tests` (`top_window_band`): the earlier independent checks (window tile colours over a windowless crop, provider words against the same frame
    without its window, centred byte for byte).
  - `sv_hud_band_test`: band rows are presented from the surface in Raw, Comfort and Borders, the rows below keep the placed picture, the geometry checks hold, and switching
    widescreen, Original and back shows no stale band.
