# Dreamcast (experiment)

A game's own SH-4 program, translated ahead of time to C11, on a machine with a software renderer. No window, no sound, not in the launcher. Decision record: [ADR 0427](../../docs/decisions/0427-dreamcast-spike.md).

```sh
build/dev/platforms/dreamcast/dreamcast-aot DISC.chd OUT --roots ROOTS.txt
cmake -B build/dreamcast -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF -DDREAMCAST_PROGRAM=$PWD/OUT
cmake --build build/dreamcast --target dreamcast-headless
build/dreamcast/platforms/dreamcast/dreamcast-headless DISC.chd --fields 600 --instruction-budget 3000000000 --picture 500:PICTURE.ppm
```

Start without `--roots`. A run that stops with `missing code ADDRESS` names a line to add to that file; a stop that also prints a line `copy ...` wants that line instead. Then translate again. The disc, the generated C and the pictures hold the game's data: keep them out of the repository.

| File | What it is |
| --- | --- |
| `disc.hpp` | sectors, boot header and files of a GD-ROM in a CHD |
| `aot.cpp` | `dreamcast-aot`: the disc's boot program to C11 |
| `cpu.c` | status registers, rounding, traps, FSCA |
| `machine.c`, `machine.h` | bus, timers, interrupts, DMA, the running of fields |
| `firmware.c` | the firmware calls a game makes, and the controller |
| `video.c` | display lists, textures and the software renderer |
| `runner.cpp` | the generated program's `main`: budget, scripted buttons, pictures, a profile |

**Checked:** `sh4_differential_test` compares the translation with QEMU's answers (`tools/sh4_oracle.py`). `dreamcast_native_test` takes an authored disc through the whole path. Two retail titles reach play, one 2D and one 3D.

**Not there:** sound (its memory and registers only store, with a stand-in for the usual driver's signs of life), address translation beyond the store queues, memory cards, modifier volumes, fog, bump maps, mipmap filtering, object lists a program writes itself, Windows CE titles, accurate timing.
