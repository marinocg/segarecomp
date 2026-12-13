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
   is rejected, a layer image cannot be transported, or nothing was drawn. The one case the host cannot take back is a positioned layer the presenter itself
   cannot place in the window (reported per layer, as for every layer).
5. The request travels on a host-private channel (`genesis_vdp_sprite_suppress_set`): the ABI 1 provider interface is unchanged. The presented picture
   reaches the window as `SvExtendedSurface::native_picture`, shown exactly when the surface's HUD is (also in Original).
6. Luau packages have no binding for it (they cannot name it, so nothing is silently ignored); a binding is later work.

## 3. Evidence

`tests/mod_render_parity_test.cpp`, case `suppress` (a hand-built sprite table: overlap, priority over a plane, a sprite across the left edge in picture and
margin, the 21st sprite of a line staying dropped, every withdrawal, range faults, Original, the ordinary route, identical output through the Sega CD and the
Genesis scheduled-mod hosts, VRAM and native artifact unchanged) and `tests/genesis_native_compat_viewer_sdl_test.c` (the real SDL viewer window, Genesis).
Synthetic data only.

## 4. Consequences

A frame with suppression costs one more native render (two on the rare withdrawal pass). The extension result reports `sprites_suppressed`
(`present.frames` / `present.jsonl` on the Sega CD headless route).
