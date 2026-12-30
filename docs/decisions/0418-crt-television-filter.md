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
   repeats every second pixel, so a checkerboard or a striped shadow becomes one even colour without being looked for. A little peaking gives the edges back, as a set's sharpness control did. Lines are never mixed here.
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

## Consequences

- Text and other detail one pixel wide are softer, as they were.
- Patterns across lines (rows of alternating colour) are not blended by the signal; only the beam softens them.
- Checked with a software Vulkan driver on Linux. Windows, macOS and a real graphics processor were not tested.
