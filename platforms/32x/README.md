# 32X (experimental)

The Genesis machine with the 32X adapter: two generated-native SH-2, the frame buffer in its three modes, priority against the Genesis picture, PWM sound, the DREQ FIFO and the communication registers. Decision record:
[ADR 0421](../../docs/decisions/0421-sega-32x.md).

A game is built from your own cartridge image and a byte-free [recompilation map](../../docs/product/32x-recompilation-map.md) of it, in the launcher or with `segarecomp 32x build`. No 32X boot ROM is needed.

| File | What it is |
| --- | --- |
| `machine.h`, `machine.c` | the whole state, the 68000's bus, frames |
| `adapter.c`, `video.c`, `pwm.c` | adapter registers and FIFO; frame buffer and composition; PWM |
| `cpu.c`, `chip.c` | an SH-2's bus, cache, DMA and code binding; its timers, interrupt controller and divider |
| `sound.c` | the Genesis sound side: Z80 programs, FM, PSG, and the mix with PWM |
| `state.h`, `state.c`, `states.hpp` | a whole machine in a file ([ADR 0425](../../docs/decisions/0425-32x-save-states.md)), and its slots and rewind in the window |
| `program.hpp` | the generator: 68000 by address, SH-2 by content |
| `runner.cpp`, `display.hpp` | the generated program's `main`, and its window |

**Checked:** `tests/s32x_build_test.py` builds and runs an authored cartridge in which the 68000, both SH-2 and the Z80 must all answer, and goes on from a saved state. `tests/s32x_viewer_states_test.py` saves, loads and rewinds in the window program. What the games with a published map reach is in the [compatibility ledger](../../docs/product/compatibility-ledger.json).

**Not there:** PAL, widescreen, mods, Sega CD 32X. Bus contention between the processors is not modelled. Picture and sound were not compared with a console or an emulator.
