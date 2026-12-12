# ADR 0356: Master System authored widescreen (exact-frame raster journal, provider scenery, virtual sprites, positioned layers)

- Status: Accepted (SEG-147-T013). Extends ADR 0325 (Master System scheduled mods), the SEG-120/121 generic Master System extension (ADR 0213/0219 family; unchanged), the shared viewer geometry and
  overlay contracts (`sv_geom_plan`, `sv_overlay_plan2`) and ABI 2 (append-only: minor 7).
- Scope: Master System Mode 4 only. Game Gear and Sega CD are not affected.

## 1. Question

The generic Master System extension (SEG-120/121) can only repeat the 32-column name table: whatever lies beyond the picture is the wrapped table, so a widened picture shows the left of the level
again on the right. A game-authored widescreen presentation needs the world the game itself would stream next, the actors beyond the edges and a HUD that moves to the widened edges, without
changing what the guest executes or the native picture, and without a second rendering framework.

## 2. Decision

1. **Exact-frame raster journal (runtime).** `SmsRenderer` gains an optional `SmsRasterJournal *` (NULL by default: the renderer is byte-for-byte the native one). When attached it records, from the
   line pass it already performs, per active line: R0, R1, the horizontal scroll the line used (0 under the R0 bit 6 lock), the frame's latched vertical scroll, the backdrop, the line's CRAM, the
   background-priority mask, the sprite colours under the left-column blank and the hardware-sprite spill 8 columns left and 16 right (first opaque pixel in SAT order wins, as natively). At the last
   active line it publishes the frame (double buffered) with VRAM and the registers at that line. VRAM is tracked line-exactly: the frame keeps VRAM at line 0, and each active line compares VRAM with
   the previous line and records every changed 32-byte unit (one pattern, or 16 name-table words) with the line it first applies to and its bytes, in a bounded per-frame log (256 entries; a unit
   changed after the log is full is marked unstable). `vram_stable` = no unit changed during the active display (a unit written and restored to its first bytes still counts as changed); `regs_stable` = R2 (name table), R5 (sprite table), R6 (sprite pattern base) and R10 held their line-0 values on every active line. A frame is published only when every line was journaled. The planned per-side margin is latched at line 0 from the host's request (192 and 224 lines separately). Native output, digest and sprite flags are unchanged (tested).
2. **ABI minor 7 (append-only).** `SegaMasterSystemFeatures` appends `widescreen` (`SegaSmsWidescreenApi *`, non-NULL when `overlay.rgba` or `scenery.words` is granted) and `frame`
   (`SegaSmsFrameView *`, only inside `render`, only with `frame.sms_vdp`, only when the journal published exactly the frame being described). The view's `vram` is VRAM at the last active line;
   its `flags` carry `SEGA_SMS_FRAME_VRAM_STABLE` and `SEGA_SMS_FRAME_REGISTERS_STABLE`, and `vram_units` (512 bytes, one per 32-byte unit) says which units were written during the display.
   That is the one finer read-only helper: a provider that reads only its name table, its sprite table and the patterns it inspects checks those units instead of refusing every frame in which
   the game streamed unrelated patterns (measured on a real game: a quarter of its frames). The change log itself, per-line VRAM and per-pixel callbacks are not exposed. Sources declaring `abi.minor < 7` see placeholder members
   (`E_ABI_MINOR_UNDECLARED`). Capability ids are reused: `scenery.words` (5) becomes `experimental` on the Master System; `overlay.rgba` (6) gates sprites and layers; `frame.sms_vdp` (4) the frame view.
   **Shared unreleased minor.** ABI minor 7 is not in any release yet (the last release, v0.12.0, ships minor 6), and [ADR 0355](0355-native-mod-data-assets-and-gamepad-rumble.md)
   (SEG-153-T085) appends the Genesis `asset` and `rumble` members in the same minor. The two sets of changes stay in one minor 7 on purpose: each is append-only to a
   different platform table (`SegaGenesisFeatures`, `SegaMasterSystemFeatures`), neither changes a common declaration other than the `SEGA_MOD_ABI_MINOR` comment and the
   distinct new enum values (`SEGA_MOD_CAP_OUTPUT_RUMBLE` = 17, the status values 11..13; `SEGA_SMS_SPACE_Z80_ROM` in the Master System space enum), and a provider
   declaring `abi.minor = 7` on one platform sees no member of the other. `sdk-api-versions.json` records them as successive revisions of `native-abi-2` and
   `capability-catalogue`. Once a release ships minor 7, later additions need minor 8.
3. **Provider scenery in unwrapped plane coordinates.** `scenery_window(cell_x0, cell_y0, cols, rows, words)` (at most 2 windows, 4096 words) answers plane cells where the host looks an outside
   column x of line L up at plane x = x - hscroll(L), plane y = L + vscroll; words are Mode 4 name-table words plus `POOL` (pattern from the provider's per-frame 512-pattern pool) and `UNAVAILABLE`
   (a truthful "I do not know this cell"). Colours always come from the line's journaled CRAM, so raster palette effects keep working. The left-column blank (R0 bit 5) is filled from the same windows.
4. **All or nothing per frame (fail closed).** The composer serves a frame's scenery only if every planned outside pixel and every blanked pixel is answered, the presentation and the journal describe
   exactly the presented frame (`sequence` = `frames_completed`), every pattern a served pixel reads is known on its line (the bytes in effect on that line, from the change log; a unit marked
   unstable refuses), no displayed line has the vertical-scroll lock, the provider's placement was computed for the frame's own margin, no
   legacy picture offset is active and the provider did not decline scenery. Otherwise nothing authored is used and a stable reason is reported (`stale`, `no_frame`, `no_plan`, `no_window`,
   `missing_cell`, `unavailable_cell`, `pool_pattern`, `vscroll_lock`, `vram_unstable`, `placement`, `declined`); the frame is then presented as the native picture, never a partial world
   (see the fallback contract in decision 7).
5. **Virtual sprites** (`vsprite_add`, at most 128): `VERIFIED` actors are drawn only from the frame's own journaled VRAM and CRAM (a pool pattern claimed as verified is a range fault);
   `AUTHORED` ones from the mod's pool. `OUTSIDE_ONLY` prevents double drawing where the hardware already drew; `BEHIND` honours background priority (inside from the journal, outside from the served
   scenery). Outside the picture a sprite is drawn only when the scenery is served.
6. **Placement and layers.** `view_margin` returns the frame's planned margin; `view_left(left, margin)` places the picture asymmetrically. Up to 4 positioned RGBA layers (`overlay_layer`,
   `overlay_bitmap`) use the shared anchor model and `sv_overlay_plan2`, anchored to the picture or the presented surface. `decline(components, reason)` and `scene(id)` are accounting, not faults.
   A layer is independent unless its `z` carries `SEGA_SMS_LAYER_WITH_SCENERY`. A flagged layer belongs to the callback's authored geometry: it is composed only when the frame's scenery is served with
   that callback's windows and placement. Whenever the scenery is not served (provider decline or any host rejection: missing or unavailable cell, unstable pattern, vertical-scroll lock, stale frame,
   aspect change), every flagged layer is dropped together with the scenery. The host's fallback then shows the native picture with the independent layers only. A legacy picture offset
   (`present.transform` scroll) is the exception: the widened path then draws nothing and plans no layer, so the legacy composer keeps the whole picture (offset, palette, sprites and overlay) in
   the headless runner and the viewer alike. A HUD that a
   provider moves into the margin and the cover of its native place are one such operation: composing either against other geometry would erase or duplicate the game's own HUD. The summary reports
   `hud_frames` (frames with at least one composed layer) and `layers_dropped_with_scenery`. Provenance is reported separately for art and for gameplay state: `vram_art_sprite_pixels`
   (pixels of `VERIFIED` sprites, whose art the host checked against the frame's VRAM), `authored_sprite_pixels`, `actor_state: "provider_asserted"` (the host never verifies that an actor exists or
   where it is), `hardware_spill_pixels`, `scenery_pool_pixels` (scenery pixels drawn from provider-owned patterns), `sprite_frames` (frames with a composed virtual sprite), and `reasons` per
   host rejection next to the provider's own declines. A declined component drops that component's staged output: scenery windows and placement (with the flagged
   layers), virtual sprites, or every layer (`HUD`).
7. **One composer, one presenter.** `sms_mod_widescreen_compose` (platform mod library) builds the surface; the SDL3 viewer presents it as an `SvExtendedSurface` with source `AUTHORED` through the
   existing shared host (`sv_geom_resolve_production`); headless `--mod-aspect N:M[:square]` plans with `sv_geom_plan` and writes a `presented_wide.rgb` artifact and a `widescreen` summary.
   **Fallback contract.** With an authored composer attached (a mod with the raster journal), a frame without served scenery is the NATIVE picture, presented as Original with only the
   independent layers: the SDL3 viewer never substitutes its own generic wrapped extension (SEG-120/121) for an authored package, under any side style (Comfort, Borders or Raw), and its widescreen
   capability reports Level 2 Partial with an authored wording (scenes the package does not describe show the original picture) and no Level 3. A package may therefore state that unsupported
   scenes keep the original presentation. The generic extension is unchanged for games without an authored composer (unmodded games and mods without the journal). Side styles apply only to served
   authored frames (Comfort and Raw pass the authored columns through; Borders replaces them).
   The headless runner also writes `widescreen.trace` (one line per presented frame: sequence, the host's scenery reason, the picture's left column, the surface width and whether a layer was composed;
   then `dropped N`, bounded at 262,144 rows): per-frame admission evidence for external qualification tools, which cannot observe the host's verdict from inside the provider.
8. **Lifecycle.** Output is staged per callback and committed only by a callback that did not fault; a restore, reset, rewind or aspect change invalidates the journal and the bound sequence, so the next
   presented frame carries nothing from another timeline.

## 3. Consequences

- No Master System game behaviour, address or table enters the product: game knowledge lives in the provider (a separate package).
- Luau has no binding for the widescreen table in this delivery (native C11 only, like `scenery.words` on the Genesis).
- The synthetic acceptance test (`tests/sms_widescreen_test.cpp`) and the SDK example (`platforms/master-system/sdk/examples/widescreen-native`) are the evidence; no commercial game is claimed.
- Limits: one journal per program (the lead drawing mod); line-split vertical scroll, mid-frame VRAM streaming and the R0 bit 7 lock are refused rather than modelled; 8x16 and zoomed sprites spill
  through the journal only for hardware sprites (virtual sprites are 1..4 x 1..4 cells of 8x8).
