# ADR 0419 · A hardware canvas for mods

- Status: accepted
- Date: 2026-12-28
- Amends: ADR 0305 (native providers), 0320 (exact-frame presentation), 0381 (presentation options), 0398 (the graphics device of the viewer)

## Context

A mod can put a small RGBA overlay on the picture, or give the console's own layers more to show. Neither lets it draw a game anew: another perspective, models instead of sprites, light. A first
trial drew such a picture in software into an overlay. It worked at a low resolution, cost a whole processor core, and could not follow the player's window, frame rate or taste.

## Decision

1. **A mod describes, the host draws.** `render.canvas` (id 23, ABI 2 minor 9, native, Genesis, experimental) gives a provider `SegaModCanvasApi` (`segarecomp_mod_canvas.h`, for every platform):
   meshes, textures, a camera, an environment, lamps, instances and flat elements. There are no shaders, no draw surfaces and no handles of the graphics library in it. So a mod works with Vulkan and
   Metal alike, cannot hang the processor with a shader of its own, and gets better when the renderer does.
2. **Nothing comes back.** No call tells the mod what the player chose, how large the window is or whether there is a graphics processor. Otherwise a save state or a recording could depend on it.
3. **Choices are described, not asked for.** A mod declares up to eight options of up to eight choices; the host shows, saves and switches them. The mod describes the picture for all of them, each part
   under `when(option, choices)`, and the host draws the parts of the current one. A choice takes effect while the game is paused, and in the photo mode. The price is that what differs is described
   several times, which is cheap: a camera is one call.
4. **Things that stay are kept by the host.** Meshes and textures have the mod's own id and revision, within fixed bounds (256 MiB together). `revision_of` says what is held, so a mod builds things once,
   spread over frames, and again after a state was loaded in a new session.
5. **The picture is recorded and then drawn.** The recorder (`sv_canvas_record.hpp`) checks every number and id, and turns a bad one into the fault every service of the SDK gives. It is part of the
   mod host; the renderer (`sv_canvas.c`) is part of the viewer and sees checked data only. A program without a window records the same and reports a digest, so tests need no graphics processor.
6. **A picture is shown only if the mod says so.** Without `show` the game's own is shown. A mod can take over the race and leave the menus. The host fades between the two.
7. **Switching is the player's, at any time**: F2, a stick click or the menu, with a split view for comparing. The game runs the same; the original picture stays exactly what it is without the mod.
8. **The graphical options belong to the viewer**, not to each mod: a preset, internal resolution, anti-aliasing (4x multisampling, or that and supersampling), shadows, reflections, detail, glow, field
   of view, colours. A mod only learns the word *detail* as a condition for leaving things out.
9. **Smooth Motion is built in.** An instance with an id is the same thing as the one with that id before, and moves between two pictures of the game. A mesh with `MORPH` moves with its vertices. A
   camera with a new id is a cut.
10. **A bundled renderer with one style**: one sun with a shadow map in cascades, 16 lamps, ambient light from sky and ground, fog, a flat mirror, bloom, a tone curve. The shaders are compiled ahead
    to SPIR-V and Metal text by `tools/canvas_shaders.py` and checked in; a build needs no shader compiler.
11. **No graphics processor, no fault.** The program shows the game's own picture and the menu says why. A software Vulkan is not used by itself, because it would be too slow to play.
12. **A mod can bring its own sky.** What it draws with `SKY` goes with the camera, stands behind everything and is shown in the very colours it was given: no sun, fog, bloom or tone curve. Painted skies
    and backdrops need that; the built-in sky is a gradient with clouds.
13. **In a mod set one member draws.** The first member with the capability has the canvas; it is the one that leads the presentation.

## Consequences

- The API is additive. Skinned meshes, custom materials, more mirrors and other platforms can follow through the reserved entries and `size`.
- A mod cannot do what the renderer does not offer. That is meant: a mod written today should look right on the graphics library of a later year.
- Memory held by the host is not part of a save state. After a load in a new session the mod makes its things again, over some frames, and the game's own picture is shown meanwhile.
- Luau has no canvas yet. The calls take arrays that a script would have to build every frame; that needs its own design.
- The Sega CD, Master System and Saturn viewers do not offer the capability yet. The header, the recorder and the renderer know nothing of the Genesis.

## Evidence

`sv_canvas_test` (recorder bounds and faults, conditions, digests; and, with a graphics device, pixels: colours, depth, shadow, mirror, options, orbit, smooth motion, resizing),
`mod_canvas_viewer_test` (the SDK's example in built programs, headless and played: the guest's frames and memory are Vanilla's, the original picture is the same pixel for pixel, faults stay in the
mod), `canvas_shaders_test` (the checked-in shaders belong to their sources), `genesis_mod_exact_frame_test` (the capability and the entry of the features table).

The renderer has run on a software Vulkan only. No graphics card and no Metal device has been tried yet.
