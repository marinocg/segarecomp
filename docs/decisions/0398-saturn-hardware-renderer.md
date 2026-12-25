# ADR 0398 · A hardware renderer for Saturn, at any size and rate

- Status: accepted
- Date: 2026-12-24
- Extends: ADR 0377 (in-between pictures), 0391, 0392, 0397 (the software renderer and its thread)

## Context

The software renderer draws what the console shows, at the console's 320 or 352 by 224. A generated program knows more than
that: polygon corners, scroll positions with fractions, rotation matrices. A graphics processor can draw the same scene
with as many pixels as the window has, and at moments the game never drew.

## Decision

1. **A second renderer, off by default.** **Video & Display → Renderer** chooses, or F2 in the game, at once and without a restart. The
   software renderer stays the reference. It keeps running, so screenshots, save-state pictures and rewind do not change.
2. **SDL's GPU interface**, which SDL3 already brings: Vulkan on Windows and Linux, Metal on macOS. The window's own renderer runs on the same
   device, so no picture is copied back. No device, or one that is a program (llvmpipe): the menu does not offer the choice.
   `SEGARECOMP_VIEWER_GPU=off` asks for none.
3. **The scene is data** (`scene.h`). The picture thread describes each line where it draws it: registers and tables as they were for that
   line, layers, windows, rotation. The command list is copied when it is issued, with its texture memory. The shaders are the integer
   arithmetic of `video.c`. They are committed compiled (`tools/saturn_shaders.py`); a test compares the digest of their sources.
4. **Internal resolution**: the window's own pixels, or 1 to 8 for each pixel of the console. Textures stay sharp; edges, slopes, zoom
   and scroll fractions become finer. A sprite's dots are squares, so sprites cover what they cover on the console.
5. **Smooth Motion** (ADR 0377) with any rate up to 480. Sprites are found again in the previous list as ADR 0400 describes;
   polygons that share a corner keep sharing it. Layers and rotations move line by line. A game that draws
   every other field moves over two. More than 64 dots, or a layer where a quarter of the lines jump, is a cut.
6. **A drawing list is drawn whole**, also if the drawing is stopped before its end. (An error in our timing did that to one title until
   ADR 0402; it had been taken for a limit of the console.)
7. **What it cannot draw is shown by the software renderer**, field by field: frame buffers with 8 bits a dot or rotated, double
   interlace, a buffer that is not cleared first or that the program itself writes to, and the mode that only sets the top bit.

## Consequences

- At the console's size a synthetic scene of layers, half-transparent polygons and lines has no dot further than one of 32 colour steps from
  the software renderer (`saturn_hardware_test`, Radeon RX 9070 XT). Screens without distorted polygons are equal in two titles; a distorted texture may show the neighbouring
  texel, because the chip steps along edges and the graphics processor divides.
- In two titles 28,338 of 28,356 fields were drawn by it; the others were the first of a run.
- The demonstration of play in one title, without a clock, Ryzen 7 5800X and that card: about 135 fields a second with the software picture, 115 with the
  hardware one at the window's size, and 92, that is 370 pictures, with four to a field.
- With Smooth Motion the picture is up to one drawing of the game late: 33 ms where it draws 30 a second.
- A new or vanished sprite, a changed character and a palette fade step at the game's rate.
- Tested on Windows with one AMD card. Linux with a graphics card, macOS and other makers are untested.
- Not hardware-qualified, like the renderer it is compared with.
