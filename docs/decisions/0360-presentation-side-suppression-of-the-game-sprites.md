# ADR 0360: presentation-side suppression of the game's own sprites

- Status: Accepted (SEG-148-T015). Extends native ABI 2 minor 7 (unreleased; append-only): `SegaGenesisRenderApi::suppress_sprites` on the Genesis and
  Sega CD tables, `SEGA_GEN_SUPPRESS_SPRITES_MAX`. Amends the presentation producer of ADR 0262/0306: the native area of a presented frame may differ from
  the guest's own frame artifact.

## 1. Question

A game draws its HUD with its own hardware sprites. A widescreen package that relocates that HUD can draw the replacement, but virtual sprites and overlays
only draw on top: the original stays. Removing it by patching guest code or writing the sprite table would change what the game does (and for code loaded from
disc it is a different, larger operation). The requirement is presentation only.

## 2. Decision

1. A `render` callback (needs `overlay.rgba`) names sprite-attribute-table entry numbers of the frame it describes. No heuristic: the host never decides what
   a HUD is. An empty list, more than 80 entries or a number of 80 or above is a range fault. A number beyond the current table (H32: 64) names nothing.
2. The one producer renders the picture with those entries not drawn: the native area, the columns beside it, a recomposed window band and the base of the
   virtual-sprite composition. Sprite evaluation is unchanged: a suppressed entry takes its place in the per-line sprite limit and its cells of the budget;
   only its pixels are not written. Priority, other sprites, planes and shadow/highlight are composed by the same code.
3. Nothing of the guest changes: no VRAM, register or status write, the guest's `GenesisFrameArtifact` (digests, captures, save states) is the native one.
   Collision and overflow flags are not produced by presentation at all. With no request the producer's output is byte-identical to before.
4. **Atomic with the replacement.** The suppression belongs to the HUD component of the same callback and frame. It is not applied without an accepted HUD
   (nothing drawn, declined, `view_bound` withdrawal, stale callback), when virtual sprites of the callback are not served, and it is withdrawn after
   production (the frame is produced again without it, `prepare` not being re-run) when a scenery cell failure withdraws the bound HUD, the virtual-sprite set
   is rejected, a layer image cannot be transported, or nothing was drawn.
5. **Visible in the window.** "Drawn" by the producer is not yet "shown": the window presenter may replace, narrow or reject parts of it. The window therefore
   keeps both pictures and, on every upload (also a style change on the paused frame), shows the one without the sprites only while the whole replacement is
   visible: every opaque pixel of the fixed overlay inside the visible columns (and at least something drawn), every positioned layer placed, the
   virtual-sprite set credited, and a set with pixels in a side column only while that side is shown exactly as produced (Raw or an authored surface, full
   produced width, no window-plane HUD band: the pixels are counted per side, not per place). Otherwise the game's own picture is shown, sprites included
   (virtual sprites composed over the suppressed picture are then not shown or counted in the picture), and recomposed top-band rows are replaced by the
   game's own rows. The judgement is per frame and conservative: the host does not know which part of a replacement stands for which entry. So a package whose
   set also draws margin actors keeps the game's sprites under Comfort and Borders on a non-authored surface.
   One residue: the side columns of a surface were produced without the named entries, so where they are still shown in that fallback, a part of a named sprite
   lying outside the native picture (never visible in the game's own picture) is absent there.
6. The request travels on a host-private channel (`genesis_vdp_sprite_suppress_set`): the ABI 1 provider interface is unchanged. The presented picture
   reaches the window as `SvExtendedSurface::native_picture`, shown under rule 5 (also in Original).
7. Luau packages have no binding for it (they cannot name it, so nothing is silently ignored); a binding is later work.

## 3. Evidence

`tests/mod_render_parity_test.cpp`, case `suppress` (a hand-built sprite table: overlap, priority over a plane, a sprite across the left edge in picture and
margin, the 21st sprite of a line staying dropped, every withdrawal, range faults, Original, the ordinary route, identical output through the Sega CD and the
Genesis scheduled-mod hosts, VRAM and native artifact unchanged) `tests/genesis_native_compat_viewer_sdl_test.c` (the real SDL viewer window, Genesis) and `libs/viewer/test/sv_vsprite_admission_test.c` (rule 5: side styles,
HUD and top bands, restyle, uncredited set, unplaceable layer, clipped or transparent overlay).
Synthetic data only.

## 4. Consequences

A frame with suppression costs one more native render (two on the rare withdrawal pass). The extension result reports `sprites_suppressed`
(`present.frames` / `present.jsonl` on the Sega CD headless route).
