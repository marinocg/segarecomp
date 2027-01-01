# ADR 0429 · Dreamcast: pictures as data, a window, a hardware renderer and the launcher

- Status: accepted
- Date: 2027-01-01
- Extends: ADR 0120 (the shared viewer), 0398 (Saturn's hardware renderer), 0421 (a launcher game with a map), 0427, 0428

## Context

The Dreamcast machine drew each picture into video memory when the program asked for it, on the machine's own thread, and nobody saw it
but a file. To be played it needs the window, pause menu and launcher the other consoles have. Its pictures are polygons, so a graphics
processor can draw them with the window's own pixels, as on Saturn.

## Decision

1. **A render is data** (`scene.h`): vertices, polygons with the chip's own words, decoded textures, the background and where the picture
   goes. It is made when the program starts the render and never changes. Textures are decoded once and kept until their memory or
   their colours are written.
2. **A picture is drawn when somebody looks at it**: the display, the program reading video memory, or a texture made from it. The
   result in video memory is the same as before. Several threads share one picture in bands of lines; their number does not change a dot.
3. **The window is the shared viewer** (`display.hpp`, `-DDREAMCAST_DISPLAY`): settings, gamepads, remapping, television filter, screenshots
   and pause menu belong to it. The pad has A B X Y, Start, the D-pad, the analog stick and two triggers. The stick is never the D-pad,
   because titles read both. A trigger is on or off.
4. **The hardware renderer** (`hardware.hpp`) has Saturn's options page: internal resolution, antialiasing, smooth textures,
   Smooth Motion with its rate, and fades. What is Saturn's alone, backgrounds and dither, is not shown. The software renderer stays the default and the
   reference; screenshots are its pictures. The choice is offered only where there is a graphics processor.
5. **The order of translucent triangles.** The console sorts every dot. The graphics processor draws triangles one after another, so they
   are sorted far to near by the depth in the middle of where two overlap. Triangles that pass through each other are
   not cut: the one exception where a dot can differ much.
6. **Smooth Motion** (ADR 0377) finds each strip of triangles again in the previous picture by its texture, shape and movement, and compares only
   what the picture can show of it: a floor may reach a million dots beyond. What is not flat moves in space, not on the screen. A strip
   that is not found takes the movement of its neighbours at shared corners, or stays.
7. **The launcher** treats a GD-ROM in a CHD as an ordinary one-file game, like a 32X cartridge: recognised by the disc, named by the
   digest its map names, and built from both. There is no BIOS to ask for. Library schema 8 keeps an older release from dropping the game.
8. **One compiler script for the shaders of both consoles** (`tools/gpu_shaders.py`); the compiled result is committed and its sources' digest tested.

## Consequences

- In two retail titles, one 2D and one 3D, 16 sampled pictures and the sound of the 3D title are what they were before the change.
- At the console's size the hardware picture of those titles differs from the software one by 1.8 of 255 steps or less on average.
  Near the edge of a polygon a dot can be another one.
- All of this was drawn by Mesa's software implementation of Vulkan. **No graphics processor has run it yet.**
- There are no save states, rewind, memory card, widescreen or mods, and only CHD images are read.
