# ADR 0418 · A television between the console and the window

- Status: accepted
- Date: 2026-12-30
- Relates to: ADR 0377 (dither blending), 0398 (compiled shaders, the SDL GPU renderer), 0399 (Saturn's dot meshes)

## Context

The artists drew for a television. It received one line at a time as a signal that changes only so fast, colour slower than brightness, so dots and stripes side by side arrived as the shade between them. The CRT presets
only lay scanlines, a mask and a glow over square pixels. Dither blending (ADR 0377) looks for known patterns and replaces them, so it misses the ones it does not know.

## Decision

1. **CRT Television** (`video.tv`, off by default) is a filter in two shaders, for every console of the viewer.
2. **The signal** (`libs/viewer/shaders/signal.frag`) runs along each line of the console's picture, on the encoded colours, with one kernel for brightness and a wider one for colour. Both are exactly zero for a pattern that
   repeats every second pixel, so a checkerboard or a striped shadow becomes one even colour without being looked for. Lines are never mixed here.
   **TV sharpness** (`video.tv_sharpness`, 50 by default) gives detail wider than such a pattern back, as a set's control did, by adding what the kernel removed once (up to 50) and once more (up to 100). Both keep the exact zero.
   The result stays within the brightness of the pixels it is made of, so edges have no halo.
3. **The tube** (`tube.frag`) draws each line with a beam that is wider the brighter it is, on red, green and blue stripes, in light instead of in encoded values. Beam and stripes keep the light of an even area. When the window has fewer than
   three pixels for a line, the scanlines fade out instead of making a false pattern.
4. **Television Scaling** (`video.tv_scaling`, on by default) is the second pass. Off, only the colours are blended, at the console's own resolution: the pixels stay square and the usual scaling and presets draw them.
5. **What it replaces rests.** While it is on, Dither Blending and Saturn's Dither Blend do nothing, and Saturn draws at the console's resolution. With Television Scaling the presets rest too. The player's choices are kept
   and return when it is switched off.
6. **It needs a graphics processor** (Vulkan, or Metal on macOS). The window opens on one only when the filter is on, or when it is switched on. Without one the switch goes back and says so, and a saved choice shows
   the ordinary picture.
7. The shaders are committed compiled (`tools/viewer_shaders.py`); a test compares the digest of their source.

## Alternatives

- **Imitate the composite signal itself**, with its colour carrier. That also brings rainbow fringes and crawling dots, which differ between consoles and cables. This filter is a clean signal of limited width.
- **More passes on SDL's ordinary renderer.** It has no shaders, and drawing the picture on itself with an offset cannot give the two kernels.
- **Draw every picture on the graphics processor.** Nobody who leaves the filter off should need one.

## Compared

The same frames and test patterns at 2880x2160, through the original shaders of RetroArch's collection with their default settings (curvature off where it can be). *Left of dither* is what remains of stripes of every second pixel;
*detail* is the contrast left of brightness stripes three pixels long, *colour* of colour stripes eight pixels long; *halo* is the overshoot at an edge; *added time* is per frame with a software Vulkan driver on four
processor cores, above a plain copy of the picture. A graphics processor is far faster, and its order may differ.

| Filter | Left of dither | Detail | Colour | Halo | Added time |
|---|---|---|---|---|---|
| **CRT Television** | 0% | 75% | 62% | 0% | 143 ms |
| TV sharpness 0 / 100 | 0% / 0% | 45% / 95% | 63% / 62% | 0% / 0% | - / 146 ms |
| Television Scaling off | 0% | 45% | 64% | 0% | 1 ms |
| The first version of this filter | 0% | 55% | 63% | 13% | 148 ms |
| crt-royale | 77% | 84% | 94% | 0% | 828 ms |
| crt-guest-advanced-ntsc | 2% | 66% | 0% | 5% | 552 ms |
| ntsc-320px-composite-scanline | 3% | 59% | 4% | 10% | 64 ms |
| crt-lottes | 40% | 65% | 94% | 0% | 672 ms |
| xBRZ | 100% | 100% | 100% | 0% | 23 ms |

## Consequences

- Text and other detail one pixel wide are softer, as they were.
- A sharper kernel leaves more of a pattern where the pattern ends. In four game frames 10 to 14% of the raw ripple remains at sharpness 50, 8 to 11% at 0 and 12 to 17% at 100.
- Patterns across lines (rows of alternating colour) are not blended by the signal; only the beam softens them.
- Checked with a software Vulkan driver on Linux. Windows, macOS and a real graphics processor were not tested.
