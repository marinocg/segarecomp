# Canvas example, native (Genesis, synthetic)

A mod that draws the game anew on the graphics processor, through [`render.canvas`](../../../../../docs/product/canvas-mods.md) (ABI 2 minor 9, [ADR 0418](../../../../../docs/decisions/0418-a-hardware-canvas-for-mods.md)).
The fixture program of [`../gameplay`](../gameplay) keeps a score; the mod shows it as four towers on a wet floor, with the game's own picture on a small screen in the corner.

* `mod.toml` asks for `render.canvas` and the one memory range the mod reads.
* `src/provider.c` is the whole of a canvas mod in one file: a mesh and a texture made once, two options of the player's menu (camera, time of day), and a picture described for every choice of them.

In a program with a window, **F2** switches between the mod's picture and the original, **F4** goes to the next camera, **F6** opens the photo mode, and **Video & Display → Mod Picture Options** has
the resolution, the anti-aliasing and the rest. A program without a window records the same pictures and draws nothing; `tests/mod_canvas_viewer_test.py` compares the two.

```sh
python3 ../gameplay/fixture_rom.py fixture.rom
segarecomp mod pack . --out canvas-example-native.segapatch
```
