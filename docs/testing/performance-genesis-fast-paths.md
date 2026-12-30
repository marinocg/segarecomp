# Genesis performance after ADR 0417

Before and after the runtime fast paths (ADR 0417), with and without mods, next to a reference emulator, and what that leaves for Smooth Motion.

## Method

- Before: `main` at `196bd4c`. After: the same commit with ADR 0417. Each translates the same cartridges itself and builds with the consumer's compiler and flags (`zig cc`, `-O2`).
- Four games (labels carry the cartridge size, no title), each alone and with a native mod. Scripted input takes them from power-on through the menus into play; both builds and the emulator get the same script and the same number of frames.
- Metric: `frame_work` of the viewer's performance report (`performance-profiling.md`): guest, picture, sound, rewind, colour conversion and texture upload of one frame, without waiting. Milliseconds, mean of two runs.
- Host: 4 virtual CPUs, Xeon at 2.1 GHz, nothing else running. SDL's dummy video driver: **the graphics driver's own work is not measured**.
- A frame lasts 16.7 ms at 60 Hz.

## Original picture, 60 Hz

| game | mean before | mean after | | p99 before | p99 after | |
|---|---:|---:|---:|---:|---:|---:|
| `genesis_512k` | 2.90 | 1.01 | 2.9x | 6.03 | 1.60 | 3.8x |
| `genesis_512k` + mod | 4.45 | 1.30 | 3.4x | 7.85 | 1.95 | 4.0x |
| `genesis_4m_a` | 3.10 | 1.18 | 2.6x | 6.22 | 1.77 | 3.5x |
| `genesis_4m_a` + mod | 4.41 | 1.31 | 3.4x | 7.53 | 1.88 | 4.0x |
| `genesis_1m` | 2.44 | 0.96 | 2.5x | 5.85 | 1.73 | 3.4x |
| `genesis_1m` + mod | 3.70 | 1.19 | 3.1x | 7.05 | 1.80 | 3.9x |
| `genesis_4m_b` | 2.60 | 0.77 | 3.4x | 5.75 | 1.35 | 4.3x |
| `genesis_4m_b` + mod | 4.02 | 1.00 | 4.0x | 7.25 | 1.82 | 4.0x |

The slowest percent matters most on a weak machine, because that is where a frame is dropped. After the change a CPU about eight times slower than this one still finishes 99 of 100 frames in time; before, about twice.

## Next to Genesis Plus GX

The libretro core, `retro_run` for the same frames without mods. The core's time holds its guest, picture and sound. Ours also holds the rewind history, the conversion to 24-bit colour and the upload.

| game | Genesis Plus GX mean | ours before | ours after | Genesis Plus GX p99 | ours after p99 |
|---|---:|---:|---:|---:|---:|
| `genesis_512k` | 0.41 | 2.90 (7.1x) | 1.01 (2.5x) | 0.54 | 1.60 |
| `genesis_4m_a` | 0.50 | 3.10 (6.2x) | 1.18 (2.4x) | 0.64 | 1.77 |
| `genesis_1m` | 0.37 | 2.44 (6.6x) | 0.96 (2.6x) | 0.58 | 1.73 |
| `genesis_4m_b` | 0.41 | 2.60 (6.3x) | 0.77 (1.9x) | 0.60 | 1.35 |

The emulator is still faster. What is left on our side is spread out: the FM synthesis (ymfm instead of the emulator's own core), the Z80 with its self-modifying-code guards, instruction dispatch and the interrupt schedule.

## Smooth Motion

Work for one game frame, with all the pictures drawn for it. At 480 a game frame has eight pictures. One run of each.

| game, picture | target | mean before | mean after | p99 before | p99 after |
|---|---:|---:|---:|---:|---:|
| `genesis_512k`, original | 120 | 2.73 | 1.10 | 6.10 | 1.80 |
| `genesis_512k`, original | 480 | 3.74 | 1.73 | 7.25 | 2.40 |
| `genesis_512k`, 16:9 | 120 | 3.69 | 1.90 | 7.00 | 3.20 |
| `genesis_512k`, 16:9 | 240 | 4.09 | 1.86 | 7.50 | 2.55 |
| `genesis_512k`, 16:9 | 480 | 5.11 | 2.66 | 8.30 | 3.45 |
| `genesis_512k` + mod, original | 120 | 4.57 | 1.25 | 7.95 | 1.95 |
| `genesis_512k` + mod, original | 480 | 5.02 | 2.05 | 8.40 | 3.75 |
| `genesis_512k` + mod, 16:9 | 120 | 4.65 | 1.50 | 8.05 | 2.20 |
| `genesis_512k` + mod, 16:9 | 240 | 5.13 | 1.83 | 8.70 | 2.55 |
| `genesis_512k` + mod, 16:9 | 480 | 6.04 | 2.51 | 9.55 | 3.20 |
| `genesis_4m_a` + mod, original | 120 | 5.54 | 1.64 | 9.65 | 2.40 |
| `genesis_4m_a` + mod, original | 480 | 11.66 | 3.30 | 21.75 | 5.05 |
| `genesis_4m_a` + mod, 16:9 | 120 | 6.70 | 2.04 | 11.30 | 2.95 |
| `genesis_4m_a` + mod, 16:9 | 240 | 9.48 | 2.85 | 16.65 | 4.15 |
| `genesis_4m_a` + mod, 16:9 | 480 | 14.91 | 4.38 | 26.95 | 7.15 |

- Before, the heaviest case (`genesis_4m_a` + mod, 16:9, 480) needed more than a frame's 16.7 ms and could not hold the rate. It now has more than twice the time it needs.
- An added picture in that case costs about 0.4 ms of CPU, mostly the upload.
- 480 is the setting's limit (`SV_FPS_MAX`), not the program's: the display and the graphics driver decide first.
