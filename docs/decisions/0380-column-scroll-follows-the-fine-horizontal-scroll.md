# ADR 0380: Per-column vertical scroll follows the fine horizontal scroll, and a provider can name the columns beside the picture

Status: accepted (2026-12-22). Extends ADR 0262 (widescreen producer), ADR 0320 (exact-frame providers), ADR 0360 (left-out sprites) and ADR 0377 (in-between pictures).

## Context

With 2-cell vertical scroll the VDP reads one vertical scroll per 16-pixel column. The renderer chose the column from the screen position alone (`x / 16`). On the hardware the columns belong to the plane as it is fetched: they move with the horizontal scroll modulo 16. Games rely on it: they round the camera up to the next 16 pixels before they fill the first entry. The error was invisible while the scroll was a multiple of 16 and tore the picture up to 15 pixels beside every step otherwise.

VSRAM also holds the 20 (H32: 16) columns of the original picture only. A wide view shows more, and the producer repeated the nearest one. The partly visible column at the left edge has no entry of its own either, so games cover it, often with a strip of black sprites, which a wide view has in its middle.

## Decision

1. Group `g` covers the screen columns `[f + 16 g, f + 16 g + 16)`, `f` = the plane's horizontal scroll modulo 16 on that line, in every render and in `genesis_vdp_resolve_plane_pixel`.
2. The partly visible column `[0, f)` shows, in H40, the last entries of both planes combined with AND, and 0 in H32.
3. `SegaGenesisRenderApi::scenery_column_scroll(plane, first, vscroll, count)` (ABI 2 minor 7, unreleased; needs `scenery.words`) names the scroll of the groups VSRAM has no entry for, -10 to 29. They are used beside the picture. Inside it, group -1 is used only when the picture is composed anew because the callback left out sprites (ADR 0360). The VDP's own groups are never replaced and the guest's own frame never changes. The values live for one frame.
4. `GENESIS_EXT_FLAG_COLUMN_VSCROLL` is set only when a shown group has no value of its own.
5. An in-between picture (ADR 0377) follows each column of the plane, not each number: a column changes its number when the scroll passes a multiple of 16.

## Evidence

- Eight frames of two rooms of a commercial game that uses the mode, taken with their VDP state from Genesis Plus GX, compared pixel by pixel: identical at every scroll position. Before the change three of the four whose scroll was not a multiple of 16 differed in 4 to 6 % of the picture. With the game's covering sprites removed the partly visible column is identical too (H40).
- The H32 value of the partly visible column follows that emulator's rule; no H32 frame with this mode was compared.
- `genesis_viewer_effects_test` draws a scene with moving columns from its name tables, without the renderer, and compares the whole wide picture and the in-between ones. `genesis_vdp_render_plane_scroll_tests` covers the grouping in both widths, `mod_render_parity_test columns` the provider call.

## Consequences

- Games with this mode change their picture, in 4:3 too, towards the hardware's.
- A provider that does not make the call sees the same margins as before, apart from the alignment.
