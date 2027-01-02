# Smooth Motion on a display: what is shown, and how good it is

Whether the offered rates (ADR 0377) are reached on a fast display, whether motion is even, and whether the pictures in between are right. Before and after ADR 0436.

## Result

- Every offered rate is reached on the modelled display: 96 of 96 combinations of game, mod and rate show at least 98% of the promised pictures. Motion never goes back; before, it did 60 times a second at 120 and 240.
- On a virtual X11 screen, which shares the processor, 16 of 18 runs reach 97%. The heaviest program shows 95% at 360 and 92% at 480.
- The pictures in between have no more strips, lines or jumping figures. The worst one of all games had 1,010 stray pixels and has 100.
- **No physical high-refresh display and no graphics processor were used.**

## Method

- Eight cartridges (labels carry the size, no title), each alone and with its 16:9 mod. Built with the consumer's compiler and flags (`zig cc`, `-O2`). Scripted play from a saved state, 5 seconds a run, the first second left out.
- Host: 4 virtual CPUs, Xeon at 2.1 GHz, nothing else running. Pictures are drawn by SDL's software renderer.
- **Modelled display**: a fixed refresh, two pictures queued, a present that waits when the queue is full. It records at which refresh each picture appears and which moment of the game it shows.
- **Virtual screen**: an X server with modes from 120 to 480 Hz, and the real window.
- *Shown*: refreshes a second with a new picture. *Steps back*: how often a second the game's time on the screen decreases.
- **Picture quality**, 158 frames and 477 in-between pictures a program:
  - *Wrong pixels*: a real frame is left out, the picture half way between its neighbours is made and compared with it. Counted is a pixel whose colour is not found within one pixel of its place. This doubles the distance, so it is stricter than real use.
  - *Stray pixels*: pixels of an in-between picture that belong to no run of four that is also in the frame before or after it. This is where a flicker shows.

## Rates

Display rate = option, VSync on. Processor time is for one game frame with all its pictures at 480, in ms of 16.7.

| game | 120 | 144 | 165 | 240 | 360 | 480 | 480 before | steps back before, at 120 / 240 / 480 | time before | time after |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `genesis_512k_a` | 120 | 142 | 163 | 240 | 360 | 480 | 477 | 60 / 60 / 58 | 4.0 | 4.1 |
| `genesis_512k_a` + 16:9 mod | 120 | 143 | 163 | 240 | 360 | 480 | 418 | 60 / 60 / 29 | 7.1 | 6.9 |
| `genesis_1m_a` | 120 | 143 | 164 | 240 | 360 | 480 | 475 | 60 / 60 / 56 | 4.4 | 4.2 |
| `genesis_1m_a` + 16:9 mod | 120 | 142 | 163 | 240 | 360 | 480 | 367 | 60 / 60 / 22 | 8.6 | 8.4 |
| `genesis_2m_a` | 120 | 143 | 163 | 240 | 360 | 480 | 476 | 60 / 60 / 57 | 4.4 | 4.3 |
| `genesis_2m_a` + 16:9 mod | 120 | 143 | 163 | 240 | 360 | 479 | 398 | 60 / 60 / 25 | 7.5 | 7.1 |
| `genesis_1m_b` | 120 | 143 | 164 | 240 | 360 | 480 | 472 | 60 / 60 / 54 | 4.7 | 4.3 |
| `genesis_1m_b` + 16:9 mod | 120 | 143 | 163 | 240 | 360 | 480 | 404 | 60 / 60 / 28 | 7.3 | 7.9 |
| `genesis_1m_c` | 120 | 143 | 163 | 240 | 360 | 480 | 479 | 60 / 60 / 59 | 4.0 | 4.1 |
| `genesis_1m_c` + 16:9 mod | 120 | 143 | 164 | 240 | 360 | 479 | 418 | 60 / 60 / 31 | 6.9 | 7.0 |
| `genesis_2m_b` | 120 | 143 | 164 | 240 | 360 | 480 | 478 | 60 / 60 / 58 | 4.5 | 4.1 |
| `genesis_2m_b` + 16:9 mod | 120 | 142 | 163 | 240 | 360 | 480 | 343 | 60 / 60 / 20 | 9.0 | 9.4 |
| `genesis_1m_d` | 120 | 143 | 164 | 240 | 360 | 480 | 479 | 60 / 60 / 59 | 4.0 | 3.8 |
| `genesis_1m_d` + 16:9 mod | 120 | 143 | 163 | 240 | 360 | 480 | 422 | 60 / 60 / 29 | 6.7 | 6.8 |
| `genesis_2m_c` | 120 | 142 | 163 | 240 | 360 | 480 | 478 | 60 / 60 / 59 | 3.8 | 3.7 |
| `genesis_2m_c` + 16:9 mod | 120 | 142 | 163 | 240 | 360 | 480 | 414 | 60 / 60 / 29 | 8.6 | 7.2 |

After the change there are no steps back in any run. The time is about the same, but before, up to 29% of the pictures at 480 were never shown.

Other settings, four programs: 120 on a 240 Hz display, 240 on 480 Hz and "the display's rate" are reached. 90 on 144 Hz shows 89; it cannot be even, because 144 is not a multiple of 90. With VSync off, 480 shows 457 to 476.

Virtual screen:

| game | 120 | 144 | 165 | 240 | 360 | 480 | 480 before |
|---|---:|---:|---:|---:|---:|---:|---:|
| `genesis_512k_a` | 120 | 143 | 164 | 238 | 350 | 472 | 445 |
| `genesis_512k_a` + 16:9 mod | 120 | 143 | 164 | 236 | 350 | 478 | 384 |
| `genesis_2m_b` + 16:9 mod | 120 | 142 | 163 | 234 | 341 | 443 | 311 |

## Picture quality

"Before" already has the even clock, so both columns differ only in the pictures. "Repeat" shows the frame before again, as without Smooth Motion.

| game | wrong %, repeat | wrong %, before | wrong %, after | stray mean, before | stray mean, after | stray worst, before | stray worst, after |
|---|---:|---:|---:|---:|---:|---:|---:|
| `genesis_512k_a` | 20.0 | 1.19 | 1.18 | 4.1 | 2.6 | 457 | 18 |
| `genesis_512k_a` + 16:9 mod | 14.0 | 1.27 | 1.11 | 34.3 | 2.0 | 629 | 19 |
| `genesis_1m_a` | 16.2 | 1.28 | 1.25 | 17.3 | 10.2 | 1010 | 89 |
| `genesis_1m_a` + 16:9 mod | 16.2 | 1.34 | 1.18 | 42.3 | 11.0 | 581 | 100 |
| `genesis_2m_a` | 5.3 | 0.79 | 0.75 | 2.0 | 1.3 | 60 | 17 |
| `genesis_2m_a` + 16:9 mod | 5.2 | 0.71 | 0.68 | 1.8 | 1.4 | 24 | 17 |
| `genesis_1m_b` | 3.7 | 0.43 | 0.37 | 2.7 | 2.7 | 20 | 18 |
| `genesis_1m_b` + 16:9 mod | 3.7 | 0.56 | 0.51 | 4.0 | 4.0 | 25 | 24 |
| `genesis_1m_c` | 21.5 | 0.56 | 0.50 | 16.4 | 16.1 | 117 | 51 |
| `genesis_1m_c` + 16:9 mod | 21.6 | 0.51 | 0.48 | 18.4 | 18.4 | 96 | 57 |
| `genesis_2m_b` | 16.6 | 1.58 | 1.57 | 10.7 | 10.3 | 180 | 81 |
| `genesis_2m_b` + 16:9 mod | 16.4 | 1.32 | 1.31 | 10.6 | 10.2 | 180 | 80 |
| `genesis_1m_d` | 4.0 | 0.21 | 0.21 | 0.3 | 0.4 | 11 | 11 |
| `genesis_1m_d` + 16:9 mod | 3.5 | 0.26 | 0.27 | 0.4 | 0.6 | 14 | 14 |
| `genesis_2m_c` | 7.9 | 0.77 | 0.61 | 3.5 | 0.9 | 444 | 26 |
| `genesis_2m_c` + 16:9 mod | 8.5 | 0.81 | 0.67 | 2.6 | 0.7 | 261 | 16 |

What is left, looked at one by one: a figure that changes its pose while it moves is a few pixels off for one picture, and dither patterns under moving planes count as stray.

## Limits

- At most 8 pictures a frame: a 50 Hz game reaches 400, not 480.
- Poses, colour cycles and animated tiles change 60 times a second.
- A mod's own canvas (ADR 0419) needs a graphics processor and was not measured.
- One scene a game. A weaker processor may not reach 480 in widescreen: pictures are then skipped and the game keeps its speed. `smooth_pictures_skipped` in the performance report tells.
