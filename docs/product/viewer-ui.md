# Shared in-game viewer: implemented behavior and review

Genesis, Master System, Sega CD, Saturn, 32X and Dreamcast use the same strict-C11 SDL3 host UI, not the same
console execution loop. Gameplay has no permanent menu chrome. Esc, Back/Select
(Nintendo minus) or Guide/Home opens host pause; execution is blocked until the
overlay closes. **Start/Plus is a guest input**, not a menu shortcut. SMS Pause
keeps its short-tap latch and NMI semantics. Focus loss and unplug release inputs
at the adapter's next sampling point. Esc always remains reachable.

## Pages and limitations

* **Pause / Quick Settings:** responsive stepped blue frames, bitmap body text and
  Silkscreen headings, repository wordmark/icons, keyboard/gamepad focus cues.
  Fullscreen is borderless, not a disruptive display-mode switch. Scaling,
  corrected 4:3 versus square pixels, CRT preset, VSync and HUD apply immediately.
* **Video:** current-frame centre-crop preview uses the same effect pipeline as
  gameplay. Four distinct presets plus Custom; scanlines, RGB mask, brightness,
  mesh curvature and four additive bloom taps are real controls. **SDL_Renderer
  only**, including the software fallback: no SDL_GPU shaders or GPU compatibility
  claim. Curvature is a mesh approximation; bloom is not HDR/thresholded
  multipass bloom. Pause uses dimming, not blur. Pixel Perfect stays nearest and
  byte-exact at integer scale. Screenshots save the source game pixels, not the
  effect/menu image, to Pictures/Segarecomp or the configured screenshot directory.
* **Controls:** keyboard/gamepad binding columns, fresh-press listener, timeout,
  clear/cancel, duplicate-owner warning, restore confirmation, stick dead zone,
  the Rumble switch (`input.rumble`, on by default: whether a mod's rumble requests,
  ADR 0355, may vibrate the gamepad; off stops every pad at once) and connected-device selection. Tests exercise real SDL virtual setter events,
  not hand-invented gamepad events. The current Genesis adapter supports two
  ports (the original kit's older port-2 limitation is superseded by the existing
  runtime seam), each with a three-button or six-button pad: **Controller type**,
  kept with the game; Automatic follows the game's header (ADR 0426).
* **Audio:** playback volume/mute and restore defaults. Output follows the OS
  default; no output-device selector or latency/buffer control is offered. A
  missing audio stream is shown as silent; guest PCM generation is unchanged.
* **System:** actual renderer/output/session/frame-rate/audio diagnostics,
  source-pixel screenshot, controller status and HUD toggle. Reset is available
  only for SMS's existing reset seam, with confirmation; Genesis Reset is disabled
  with explanation. Return to Launcher/Quit confirms and starts on **No**.
* **Controller status:** distinguishes no joystick, raw/unmapped joystick,
  gamepad open failure with SDL error, opened-but-silent and actual received input.
  The OS HID scan is an explicit background job, not a render-loop scan.
  libusb availability is a startup snapshot; the scan is also a snapshot, not
  physical-gameplay validation. Shutdown waits for outstanding scans.

No synchronous asset reads, mapping-file existence checks, HID enumeration or
libusb load probes run continuously during viewer/diagnostic drawing. Explicit
user actions such as saving a screenshot or reloading a mapping file still do
their requested I/O. Normal UI has no SDL debug-font calls. Bitmap atlas fonts
are embedded C data; packages ship ProggyClean's full MIT and Silkscreen's OFL
notices. Only viewer `src/` and `include/` ship, not gallery/test sources.

**Visual fidelity pass (SEG-058, PR #105).** One measured design system replaces per-page sizes (`libs/viewer/src/sv_draw.c`):

* **Page classes.** *Hero* (pause menu, confirmations): few large rows whose labels use a separate, larger whole-number *label scale*
  (2x the body face at 1x UI, 3x at 2x, then in whole steps), 32 px icons, a bold primary row; *Standard* (Quick Settings, Audio): 34-unit rows;
  *Dense* (Video, Controls, System, Controller status): 28-unit rows in wider panels. The header (icon, wordmark, page title), the footer (the focused item's
  explanation and the Enter/Esc keycaps or gamepad face-button cues) and the chrome (stepped frames, outlines, focus) are identical on every page, so moving
  between pages never changes the UI scale. Hero labels fall back to the body scale when the window is too short (they keep the large labels at 720x520).
* **Widths.** Pause ~500 units, Quick Settings 460 (anchored left so the picture stays visible), Audio 600, Controls 700, System 780, Video 840, each with a
  minimum below which the UI scale steps down; a page never relies on a fractional scale.
* **Pause.** *Resume Game* is bold and keeps a blue frame even without focus; *Return to Launcher / Quit* sits after a divider with a red-tinted icon.
* **Confirmations.** An amber band, warning icon and bold question at the label scale, the consequence in body text, then the answers as full-width rows:
  the destructive answer is drawn in danger red, the safe answer stays the default focus; the game behind is dimmed more than for settings pages.
* **Video & Display.** Two equal columns: window/picture settings, then a *CRT effect* section (the preset choice and the five strengths, still all
  keyboard/gamepad reachable), and on the right the live preview (the real last frame with the current settings, sized from the column), four separate preset
  buttons (the selected one filled, with a check mark) and the preset's description. The SDL_Renderer CRT passes are not described as GPU shaders.
* **Controls.** Player 1 / Player 2 as two large tabs, the device line and the controller status button, then a table with *Keyboard* and *Gamepad*
  column headers and a glyph per console input (arrows, button letters, a pill for Start/Pause). Only the console's real inputs appear (Genesis with X, Y, Z and Mode, which only a six-button pad reads;
  Master System Button 1/2 and the console Pause); capture and conflict states are amber.
* **Audio.** The volume row is the large row (thicker track, larger knob, bold value); toggles read On/Off next to the switch; the device line stays factual.
* **Text.** The body face stays ProggyClean (MIT) and headings Silkscreen (OFL): candidates were rendered and rejected (GNU Unifont as packaged here is GPL-2+
  only; Pixelify Sans draws 5 like S, unreadable in values). Fewer all-caps strings ("Live preview", "On/Off").

**Save states and rewind (SEG-131, ADR 0278; SEG-132, ADR 0279; user guide: [save-states.md](save-states.md)).** The pause menu lists *Save State*, *Load State* and *Rewind* right after *Resume Game* on every system (Genesis, Master System and Sega CD register the capability; a session that cannot offer it, for example one that records input, shows the rows disabled) and the focused row says why. The slot pages (*Save State*, *Load State*) are two columns: the six slots with their play time on the left and the focused slot's own picture on the
right; an occupied slot asks before it is overwritten or loaded, always with *No* focused. The rewind surface is a full-window dark surface: a header, the live picture shrunk into a letterboxed, nearest-neighbour
preview (upper ~58 % of the usable height), a strip of the real pictures of the last moments (oldest left, **NOW** right, the selected card larger and centered where the strip is long enough, labels like `-3.5s`), and a
footer with the controller-layout-aware cues and Cancel / Restore buttons; the layout is computed by `libs/viewer/src/sv_rewind.c` and checked at 720x520, 1080x740, 1440x1040 and 2560x1440. F5, F7 and F8 are
reserved host keys like F3, F11 and F12. The gallery screens come from `libs/viewer/test/sv_state_gallery.c` (a fictional picture and a fake provider; no game).

**Start-up hint.** The first picture of a session shows a toast for six seconds saying how to open the pause menu ("Esc or the gamepad's Back
button", plus the custom menu key when one is set). It uses the normal toast (top right, small) and never replaces a toast that is already showing.

**Review picture.** The gallery's picture (`libs/viewer/test/sv_gallery_scene.c`, generated by `tools/gen_gallery_scene.py`) is an original, fictional
pixel-art landscape at 320x224, 256x192 and 256x224 (no game, ROM, screenshot or third-party sprite). It is compiled into `sv_gallery` only, never into the
viewer library, a game or a package, and never drawn over a real picture; it is a review fixture, not emulator progress.

Earlier, launcher visuals were unchanged by the viewer phase. Its only source changes
here are asynchronous HID diagnostics and cached/no-passive-I/O diagnostic facts.
Build cancellation remains **unsupported**. Covers are local images, an explicit
Libretro download (only on request, see `launcher-library.md`) or the browser lookup.

## New-binary synthetic captures

`screenshots/viewer-capture.json` records the gallery binary SHA-256, individual
published image hashes and a reproduction command. The full ignored manifest
also records every exact command, environment and 30-second per-process timeout.
No generated guest or ROM is executed by the gallery; its UI script is finite.

The full review is **24 bounded gallery runs / 448 screenshots**:

* Genesis, SMS 192-line and SMS 224-line modes;
* 720x520 and 1080x740 output pixels (1x text), 1440x1040 and 2160x1480
  (doubled logical-size simulations), and 2560x1440 (3x text where the page fits);
* no controller, raw virtual joystick, injected open failure and active virtual
  gamepad at 1080x740 for each console mode;
* gameplay, pause, quick settings, video/preview, controls, capture/conflict/
  restore, controller status, audio, system, SMS reset confirmation, quit,
  toast/HUD and four CRT outputs.

**124 synthetic images** are published: all pages at the two review sizes and
the four diagnostic cases for each mode. Larger captures and **120 individual
concept/final comparison sheets** remain under ignored `build/visual-review/`.
Concept artwork is never committed, installed or drawn by production code.
The virtual controller fixture does not prove that any physical device works.

```sh
cmake --build build/dev --target sv_gallery sv_host_test sv_input_diag_test
python3 tools/viewer_visual_capture.py \
  --gallery build/dev/libs/viewer/sv_gallery \
  --assets apps/segarecomp-launcher/assets --out build/visual-review/viewer \
  --publish docs/product/screenshots \
  --references <local-kit>/references/viewer_screens \
  --comparisons build/visual-review/viewer-comparisons
```

Pillow is required by the capture tool, not the product. Use the `.exe` gallery
path on Windows. This review used Linux's SDL dummy driver and software renderer.
Doubling output dimensions exercises layout/text scaling, **not actual OS HiDPI,
display timing, physical-controller or three-OS release validation**.

## Focused validation of the earlier reconciliation

Nine distinct CTest cases passed: `sv_host_test`, `sv_input_diag_test`,
`sv_viewer_core_test`, `viewer_foundation_layout_test`, `ci_shard_guard_test`,
`launcher_input_diagnostics_test`, `genesis_viewer_tests`, `sms_viewer_tests` and
`genesis_viewer_generated_integration_test`. The shard guard's existing
cross-directory fix was preserved. A first launcher invocation could not find
the local SDL shared library; rerunning with the SDL runtime environment passed.
The generated integration test was rerun with `SDL3_PREFIX` so it compiled and
executed instead of skipping. Generated execution uses instruction budget 8;
the enclosing test command has a finite wall timeout.

The installed 11 viewer C sources also compile and link with pinned Zig 0.15.2
using `-std=c11 -Wall -Wextra -Werror -pedantic -shared -fPIC`, including the
font and threaded diagnostic code. This is a staged-source strict-C11 check,
not a complete extracted-release smoke test on three OSes. A preliminary Zig
`-fsyntax-only` invocation rejected Zig's own injected `-c` as an unused argument;
the real compile/link check passed without suppressing warnings.

Full/fast final gates, SMS generated replay equivalence, packaged consumer smoke,
real-display pacing and hardware input were not rerun in this phase. Console
execution, adapters, state/PCM production and pacing code are untouched. The
validator owns the final local fast gate and targeted falsification.

## Widescreen side presentation (SEG-123)

Video & Display has **Side Presentation** beside Widescreen Mode, a presentation-only choice for the extra side area of a Level 2 / Level 3 picture (the saved key is
`video.widescreen_side_style`):

- **Comfort** (default) replaces the generic extension with a soft ambient fill taken from the picture's own edges that fades to a dark neutral. It hides distracting extra game
  data; it is decorative and does **not** create new gameplay visibility.
- **Borders** shows plain neutral side panels around the unchanged picture.
- **Raw Extension** shows the extension exactly as produced (useful for debugging and for judging the extension itself).

The native picture is never changed, and the choice applies immediately without a reset. A frame accepted by a verified native game patch provider (see widescreen-and-patches.md) is shown in full under Comfort and Raw
(only Borders, which you explicitly choose, replaces it). Rows of a frame the provider served completely but that cannot be declared authored as a whole (for example a game whose status bar is the window plane) keep the provider's pixels under Comfort and only the remaining rows receive the fill (ADR 0310); Borders and Raw are unaffected.

**Widescreen Width** (SEG-123) sits under Widescreen Mode: a slider for the target aspect from 4:3 to 16:9 (shown as, for example, `1.50:1 (37%)`). It is applied at once to the picture

**Widescreen Aspect** (SEG-139, ADR 0302) follows the width: Slider (use the width above), 4:3, 16:9, 21:9 or 32:9 (Custom shows a **Custom Aspect** slider from 1.34:1 to 3.55:1; a hand-edited ratio shows as Custom too). A fixed aspect replaces the width and is a global setting. When the running patch declares a supported aspect range, one line under it says the range, what was delivered so far (scenery, HUD, actors) or that only the native picture is shown at the requested aspect. The page also says when a saved aspect was ignored (not a ratio between 4:3 and 32:9) or when the planner cannot fit the requested aspect to the picture (more than 672 extra pixels per side). Widescreen Original asks for no extension, so a saved ratio never counts against a declared range.
behind the pause menu, works with all three side styles, never stretches or crops the game picture, and keeps its value when Original is selected. **Widescreen Mode, Side
Presentation and Width are saved per game** (platform + the game's SHA-256, in `viewer-widescreen/` next to the settings file); everything else stays global, and a game with no
profile uses the launcher's defaults.

## Freeze and Inspect

**F10** in the game, or **Freeze and Inspect** on the System page, holds the game and magnifies the pixels under the mouse ([ADR 0420](../decisions/0420-freeze-and-inspect.md)). With CRT Television on, the magnifier shows the console's pixels, what
the television makes of them, and what it decided, with both colours and the decision in words.

| Key | While the game is held |
|---|---|
| **N** | one more picture; hold it to go on slowly. Buttons of the game that are held down count |
| **V** | Pattern View on or off |
| Mouse wheel | closer or further |
| **F9**, **Shift+F9** | the look, the split view |
| **F12** | screenshot |
| **F10**, **Esc** or the gamepad's Back | play |

**Pattern View** (**Shift+F10** in the game) colours the whole picture by what CRT Television found: green stripes and checkerboards, blue sparse dots and yellow gaps blend; red looks like a pattern but is too small to be sure of, and stays.
The magnifier is not shown while a mod draws its own picture.

## CRT Television

A filter for every console, off by default, that blends the dots and stripes artists drew for a television into the shades they stand for, and shows the picture on a tube ([ADR 0418](../decisions/0418-crt-television-filter.md)). The
switch and the **Look** are in the *CRT effect* section of Video & Display and in Quick Settings; **Television Options** opens a page with everything else, beside the picture, which changes at once. It needs a graphics processor with Vulkan
(Windows, Linux) or Metal (macOS). While it is on, Dither Blending and Saturn's Dither Blend rest, because the television already blends dots and stripes.

In the game **F9** goes from off through the looks and back to off (after a mix of your own it only switches it off and on), and **Shift+F9** splits the view: the console's own pixels at the left, the television at the right. Keys you have bound
to the game keep their use.

| Look | What it does |
|---|---|
| **Sharp Television** (default) | Only dots and stripes blend; everything else stays sharp, on a tube with fine lines |
| **Clean** | The same without lines and phosphors |
| **Living Room** | The whole picture is softened, as a good set at home did |
| **Arcade Monitor** | Sharp, with strong lines, round phosphors and some glow |
| **Old Set** | Worn and warm, very soft, with bulging glass and a wide glow |
| **Custom** | Any other mix of the options below |

| Entry | Saved key | Values |
|---|---|---|
| **CRT Television** | `video.tv` | `0` off (default), `1` on |
| **Split View** | not saved | the untouched picture beside the television |
| **Pattern View** | not saved | what the filter found, in colours (see below) |
| **Television Scaling** | `video.tv_scaling` | `1` (default) the tube at the size of the window, in place of the CRT presets; `0` only the colours are blended, and Scaling and the presets work as usual |
| **Dots and Stripes** | `video.tv_dots` | `0` to `100` (default 100): how far patterns blend |
| **Softness** | `video.tv_softness` | `0` to `100` (default 0): how soft everything else is; 100 is a television |
| **Colour Bleed** | `video.tv_bleed` | `0` to `100` (default 0): how far colours run into each other everywhere |
| **Scanlines** | `video.tv_scanlines` | `0` to `100` (default 60): how dark it is between the lines |
| **Phosphor Pattern** | `video.tv_phosphors` | `0` stripes (default), `1` slots, `2` dots |
| **Phosphors** | `video.tv_mask` | `0` to `100` (default 30): how visible red, green and blue are |
| **Glow** | `video.tv_glow` | `0` to `100` (default 0): light around bright things |
| **Curvature** | `video.tv_curvature` | `0` to `100` (default 10): how far the glass bulges |
| **Brightness** | `video.tv_brightness` | `50` to `150` percent (default 100) |
| **Colour** | `video.tv_colour` | `0` to `200` percent (default 100); 0 is black and white |
| **Warmth** | `video.tv_warmth` | `-100` bluish to `100` yellowish (default 0) |

## Enhancements (Genesis)

Video & Display has an **Enhancements** section on consoles whose viewer implements it (Genesis today). Everything is off by default. They only change what is shown
([ADR 0377](../decisions/0377-viewer-presentation-effects.md), [ADR 0379](../decisions/0379-3d-volume-from-layer-ranks.md)), except that Processor Speed changes the game's timing ([ADR 0378](../decisions/0378-optional-faster-m68k-clock.md)).

| Entry | Saved key | Values |
|---|---|---|
| **Renderer** (Saturn and Dreamcast, with a graphics processor) | `video.hardware` | `0` software, the console's own picture (default), `1` hardware: the same scene drawn by the graphics processor (ADR 0398, 0432). F2 switches in the game. Smooth Motion belongs to it on both |
| **Internal Resolution** (on **Hardware Renderer Options**, with the rows below) | `video.resolution` | `0` the window's own pixels (default), or 1 to 8 pixels for each pixel of the console, across and down |
| **Preset** | - | Original, Clean (default) or Modern; any other combination is Custom. These options are saved for the game, not for all (ADR 0399) |
| **Anti-aliasing** | `video.antialias` | `0` off, `1` 4 samples (default), `2` 16 samples |
| **Textures: Polygons, Sprites, Backgrounds** | `video.smooth_polygons`, `video.smooth_sprites`, `video.smooth_layers` | `0` off (default), `1` sharp: square texels with soft joints, `2` smooth |
| **Dither Blend** | `video.mesh_blend` | `1` (default) what the console draws as a mesh of dots is really transparent, `0` the dots |
| **Smooth Fades** (with Smooth Motion) | `video.smooth_fades` | `1` colour fades move with Smooth Motion, `0` (default) they step with the game |
| **Other Player** (Genesis, with a mod that draws a picture for each player) | `video.other_player` | `0` automatic: small online; on one screen one above the other in widescreen, else side by side (default), `1` small picture, `2` side by side, `3` hidden, `4` one above the other ([ADR 0427](../decisions/0427-online-play-with-rollback-and-a-picture-for-each-player.md)) |
| **Connection Info** (Genesis, while the game is hosted or joined) | `video.net_info` | `0` off, `1` simple: the ping and what is wrong (default), `2` advanced: every figure and a graph. Shift+F3 in the game ([online play](multiplayer.md#how-good-is-it)) |
| **Picture** (Genesis, with a mod that draws its own) | `video.canvas` | `1` the mod's picture (default), `0` the original game's. F2 switches in the game. **Mod Picture Options** beside it has the mod's own options, the resolution, the anti-aliasing and more: [canvas mods](canvas-mods.md) (ADR 0419) |
| **Smooth Motion (FPS)** | `video.fps_target` | `0` the console's rate (default), `1` the display's rate, or any number from 61 to 480. Draws the scrolling and the sprites between two game frames. The picture is shown up to one frame later. At most the display's rate with VSync, and eight pictures for each game frame ([measured](../testing/performance-smooth-motion-display.md)) |
| **Dither Blending** | `video.blend` | `0` off, `1` checkerboard, `2` checkerboard and lines (striped ghosts, curtains and shadows, for example in Aladdin). Turns dotted fake transparency and shading into real blended colours |
| **3D Volume** | `video.volume3d` | `0` off, `1` subtle, `2` strong, `3` extreme. Scenery and characters become solid: sides in perspective, a shadow on what lies behind, rounded light. Drawn by the GPU, no glasses. Nothing moves from where the game drew it |
| **Stereo 3D** | `video.stereo` | `0` off, `1` red/cyan glasses, `2` green/magenta glasses |
| **3D Depth** | `video.stereo_depth` | `1` to `8` pixels between the eyes for the far background (default 3) |
| **Processor Speed** | `system.cpu_speed` | `0` original, `1` to `4` for 117 %, 140 %, 175 % and 233 %. Removes slowdown; a few games may misbehave. Recorded and replayed sessions always use the original speed |

`SEGARECOMP_VIEWER_EFFECTS_IMMEDIATE=1` presents every picture of a frame at once instead of at its time, for deterministic captures.
