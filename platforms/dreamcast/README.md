# Dreamcast (experimental)

A game's own SH-4 program and its sound driver for the ARM7, translated ahead of time to C11, played in the shared viewer and from the launcher. Decision records: [ADR 0430](../../docs/decisions/0430-dreamcast-spike.md),
[ADR 0431](../../docs/decisions/0431-dreamcast-maps-and-sound.md) and [ADR 0432](../../docs/decisions/0432-dreamcast-window-and-hardware-renderer.md).

```sh
segarecomp dreamcast map-new --disc DISC.chd > MAP.json
segarecomp dreamcast build --disc DISC.chd --map MAP.json --output OUT --runtime-dir . --cc gcc
OUT/program DISC.chd --fields 600 --instruction-budget 3000000000 --picture 500:PICTURE.ppm --sound SOUND.wav
```

With `--viewer 1 --sdl3-include DIR --sdl3-lib DIR` the build makes `OUT/program-viewer` instead, the same program in a window. It is played until the window is closed if the budget is 0. `SEGARECOMP_VIEWER_GPU=any` also lets a software
Vulkan run the hardware renderer, for tests.

What a map holds and how `tools/dreamcast_map.py` completes one: [Dreamcast recompilation map](../../docs/product/dreamcast-recompilation-map.md). The disc, the generated C, pictures and sound hold the game's data: keep them out of the repository.

| File | What it is |
| --- | --- |
| `disc.hpp` | sectors, boot header and files of a GD-ROM in a CHD |
| `cpu.c` | status registers, rounding, traps, FSCA |
| `machine.c`, `machine.h` | bus, timers, interrupts, DMA, the running of fields |
| `arm7.c` | the sound processor's modes, exceptions and block transfers |
| `sound.c` | the AICA's registers, timers and interrupts, and the ARM7's time |
| `synth.c` | voices, envelopes, filter, effects and the mixer |
| `firmware.c` | the firmware calls a game makes, and the controller |
| `video.c`, `scene.h` | display lists and textures, made into pictures that are only data; what of them is in video memory and on display |
| `raster.c`, `workers.hpp` | the software renderer, and its threads |
| `hardware.hpp`, `motion.hpp`, `shaders/`, `shaders.h` | the hardware renderer, the moments between two pictures, and its shaders (`tools/gpu_shaders.py` compiles them) |
| `display.hpp` | the window: the shared viewer with this console's pads, sound and pace |
| `runner.cpp` | the generated program's `main`: budget, scripted buttons, pictures, sound, a profile |

**Checked:** `sh4_differential_test` and `arm7_differential_test` compare the translations with QEMU's answers (`tools/sh4_oracle.py`, `tools/arm7_oracle.py`). `dreamcast_native_test` takes an authored disc with an authored sound driver through the whole path. Two retail titles reach play with sound, one 2D and one 3D.

`dreamcast_display_test` and `dreamcast_hardware_test` (in a build with the SDL3 viewer) check the window, its pads, and both renderers against each other.

**Not there:** save states, CD audio, the sound chip's own DMA, address translation beyond the store queues, memory cards, modifier volumes, fog, bump maps, mipmap filtering, object lists a program writes itself, Windows CE titles, accurate timing.
