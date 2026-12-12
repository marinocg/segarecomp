# Master System authored widescreen example, native C11

A complete, presentation-only widescreen provider for a synthetic fixture game (SEG-147-T013, [ADR 0356](../../../../../docs/decisions/0356-master-system-authored-widescreen.md)). It is the
template for widening a real Master System game: everything game-specific lives in the provider and its level-data decoder (here `fixture_world.h`), never in the product.

`tests/sms_widescreen_test.cpp` compiles this provider unchanged, runs the fixture game on the real machine, VDP, renderer and mod scheduler, and compares every presented outside column with an
independent reference model.

## How a widescreen provider works

1. **Declare** `abi.minor = 7` and `frame.sms_vdp` (the exact frame), `frame.work_ram` (the game's camera and actors), `scenery.words` (world columns) and `overlay.rgba` (actors and HUD).
2. In `render`, read `features->frame`: per line the horizontal scroll the VDP used, the frame's vertical scroll, the flags (display, left-column blank, vertical-scroll lock) and CRAM; VRAM at the last
   active line; `side`, the per-side margin the host planned. NULL means "no exact frame": present nothing authored.
3. Ask `view_margin` (the same `side`), optionally `view_left(left, margin)` to place the picture (here: more room ahead when the player faces right).
4. **Explain the scroll, then answer the world.** The host looks an outside column x of line L up at plane x = x - hscroll(L), plane y = L + vscroll (unwrapped). From the game's camera and the line's
   scroll derive the plane-to-world offset; if the scroll is not explained by the camera, `decline(SCENERY | SPRITES, MISMATCH)` instead of guessing. Submit at most two `scenery_window`s (one per scroll
   band here: playfield and floor) covering every planned column and the 8 blanked columns, with name-table words from the level data. Patterns the frame's VRAM does not hold yet go into the pool
   (`scenery_pattern`, word bit `POOL`); cells the world does not have are `UNAVAILABLE`.
5. **Actors** the hardware cannot draw (beyond the edges) become `VERIFIED` virtual sprites with the game's own VRAM pattern and `OUTSIDE_ONLY`.
6. **HUD** layers anchor to the presented surface (reference 1) to move with the widened edges, or to the picture (reference 0).
7. Decline scenes you do not understand (`decline` + `scene("menu")`): the viewer shows the picture centred.

The host serves a frame's world only if every planned pixel was answered; any gap, a stale frame, a VRAM write during the active display or the vertical-scroll lock refuses the whole frame and is
reported (`MOD_SUMMARY ... "widescreen": {"reasons": ...}`).

## Build and run

```sh
segarecomp mod build . --out /tmp/widescreen-native.segapatch --cc "$CC" --sdk-dir "$SDK"
segarecomp build --rom <cartridge> --output /tmp/out --cc "$CC" --runtime-dir "$SDK/master-system" --platform master-system \
  --native-package /tmp/widescreen-native.segapatch --native-identity <package_identity>
/tmp/out/<program> --instruction-budget 50000000 --mod-aspect 16:9     # headless: presented_wide.rgb and the widescreen summary
```

The declared revision is the synthetic fixture cartridge (32 KiB of zero bytes); the fixture game itself is driven by the test. A native provider is trusted code compiled into the program: it is
**not** sandboxed.
