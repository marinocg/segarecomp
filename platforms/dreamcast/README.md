# Dreamcast (experiment)

A game's own SH-4 program and its sound driver for the ARM7, translated ahead of time to C11, on a machine with a software renderer. No window, not in the launcher. Decision records: [ADR 0427](../../docs/decisions/0427-dreamcast-spike.md) and
[ADR 0428](../../docs/decisions/0428-dreamcast-maps-and-sound.md).

```sh
segarecomp dreamcast map-new --disc DISC.chd > MAP.json
segarecomp dreamcast build --disc DISC.chd --map MAP.json --output OUT --runtime-dir . --cc gcc
OUT/program DISC.chd --fields 600 --instruction-budget 3000000000 --picture 500:PICTURE.ppm --sound SOUND.wav
```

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
| `video.c` | display lists, textures and the software renderer |
| `runner.cpp` | the generated program's `main`: budget, scripted buttons, pictures, sound, a profile |

**Checked:** `sh4_differential_test` and `arm7_differential_test` compare the translations with QEMU's answers (`tools/sh4_oracle.py`, `tools/arm7_oracle.py`). `dreamcast_native_test` takes an authored disc with an authored sound driver through the whole path. Two retail titles reach play with sound, one 2D and one 3D.

**Not there:** a window, CD audio, the sound chip's own DMA, address translation beyond the store queues, memory cards, modifier volumes, fog, bump maps, mipmap filtering, object lists a program writes itself, Windows CE titles, accurate timing.
