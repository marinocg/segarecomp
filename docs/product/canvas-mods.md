# Canvas mods: drawing a game anew

A native C11 mod with the capability **`render.canvas`** draws its own picture on the graphics processor in place of the game's: other cameras, models, light, weather, at the window's full
resolution. The game itself runs unchanged underneath, and the player switches between the two pictures with one key.

Status: **experimental**, Genesis, ABI 2 minor 9 ([ADR 0415](../decisions/0415-a-hardware-canvas-for-mods.md)). Tried on a software Vulkan only so far.
Example: [`platforms/genesis/sdk/examples/canvas-native`](../../platforms/genesis/sdk/examples/canvas-native). Header: [`segarecomp_mod_canvas.h`](../../platforms/sdk/segarecomp_mod_canvas.h).

## For players

| Key | Gamepad | |
|---|---|---|
| **F2** | right stick click | the mod's picture or the original |
| **Shift+F2** | | both, side by side |
| **F4** | left stick click | the mod's next camera (its first option) |
| **F6** | | photo mode: the game stands still, the camera turns, moves and zooms; Space takes the picture |

A stick click does this only while it is not bound to a game button. **Video & Display → Mod Picture Options** holds the mod's own options and, saved for each game:

| Entry | Saved key | Values |
|---|---|---|
| **Preset** | - | Retro, Light, Balanced (default), Ultra; any other combination is Custom |
| **Resolution** | `video.resolution` | `0` the window's own (default), or 1 to 8 times 224 lines |
| **Anti-aliasing** | `video.antialias` | `0` off, `1` 4x multisampling (default), `2` that and supersampling |
| **Shadows** | `video.canvas_shadows` | `0` off to `3` high (default `2`) |
| **Reflections** | `video.canvas_reflections` | `0` off, `1` half size (default), `2` full |
| **Detail** | `video.canvas_detail` | `1` low to `3` high (default). What it leaves out is up to the mod |
| **Glow** | `video.canvas_glow` | percent, 0 to 200 |
| **Field of View** | `video.canvas_field` | percent of the mod's own |
| **Colours** | `video.canvas_style` | natural (default), and others up to the console's palette |

**Smooth Motion (FPS)** works on the mod's picture too: things move between two frames of the game.

Without a graphics processor with Vulkan or Metal, the program shows the game's own picture. `SEGARECOMP_VIEWER_GPU=any` also accepts a software Vulkan (slow, for tests); `off` uses none.

## For authors

```toml
[abi]
native = 2
minor = 9

[capabilities]
required = ["frame.vdp", "frame.work_ram", "render.canvas"]
```

`SegaGenesisFeatures::canvas` then points to `SegaModCanvasApi`. All calls belong to the `render` phase. The header explains every field; this is the shape of a mod:

1. **Declare the options** (`option`) in every callback. Make the camera option 1: it has the key.
2. **Make meshes and textures once.** Ask `revision_of(kind, id)`; 0 means the host does not hold it. Spread expensive ones over several frames, starting before they are needed, or the game stutters.
3. **Call `show`** if this frame is one the mod draws. Leave it out in menus, and the game's own picture appears.
4. **Describe the picture**: `camera` and `environment` (both needed), `lamp`, `draw`, `quad`, `text`.
5. Put what depends on a choice under **`when`**:

```c
canvas->when(OPT_TIME, NIGHT);          /* only if the player chose night */
canvas->environment(&night);
canvas->when(OPT_TIME, DAY | SUNSET);   /* replaces the condition on the same option */
canvas->environment(&day);
canvas->when(0, 0);                     /* no condition from here on */
```

**You cannot ask what the player chose**, how large the window is, or whether it is drawn at all. This keeps recordings and saved states the same for everyone.

### Advice

- **Take the game's state, not its screen.** Positions in work RAM are exact; sprites on screen are rounded and flicker.
- **One draw with many instances** is much cheaper than many draws. Sort what you place by mesh, texture and flags.
- **Give moving things an id** that stays theirs, or 0 when they jump. Smooth Motion depends on it.
- **Time comes from `host->frame`**, never from a clock.
- **Bake ambient occlusion** into vertex colours. It makes the largest difference for blocky models.
- Leave small things out under `when(SEGA_MOD_CANVAS_DETAIL, 6)` (medium and high only) instead of adding an option for it.
- Static variables may hold what follows from the game's state. Reset them in `load_state` and in the `reset` phase, because the game may have jumped.
- `SEGA_MOD_CANVAS_GAME` is the game's own picture as a texture: for a screen in the world, or to cut out its status display.

### Limits

1024 meshes, 256 textures of up to 2048 x 2048, 256 MiB of both together; 4096 draws, 32768 instances and 4096 flat elements in one picture; the 16 lamps nearest the camera are lit. More is a
`budget` fault, a number that is not finite or beyond a million is a `range` fault, and a call outside `render` is a `phase` fault. A fault switches the mod off and the game goes on in its own picture.

There are no custom shaders, no skinned meshes and one flat mirror. In a mod set the first member with the capability draws.

### Testing

A headless program (a build without a window) records the same pictures and draws nothing. Its `MOD_SUMMARY` line has a `canvas` entry with the number of pictures and a digest of everything described: two runs
with the same input must have the same digest, whatever the player's options. The played program ends with `VIEWER_CANVAS {"state":"ready",...}`.
