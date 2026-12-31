# ADR 0418 · A television between the console and the window

- Status: accepted
- Date: 2026-12-30
- Relates to: ADR 0377 (dither blending), 0398 (compiled shaders, the SDL GPU renderer), 0399 (Saturn's dot meshes)

## Context

The artists drew for a television. It received one line at a time as a signal that changes only so fast, colour slower than brightness, so dots and stripes side by side arrived as the shade between them. The CRT presets
only lay scanlines, a mask and a glow over square pixels. Dither blending (ADR 0377) looks for known patterns and replaces them, so it misses the ones it does not know.

## Decision

1. **CRT Television** (`video.tv`, off by default) is a filter in five small shaders (`libs/viewer/shaders/`), for every console of the viewer.
2. **Patterns** (`pattern.frag`, at the console's resolution) finds what the artists drew to be blended: four or more pixels in a line that alternate, a checkerboard of two by three, dots on every second pixel of every
   second line, single dots at every fourth pixel that the lines above and below do not repeat, and faint single dots four or eight pixels apart. Edges, thin and slanted lines, fences and wide stripes are none of these.
   **Patches** (`patch.frag`) then decides. The strokes of a small M alternate too, but letters must stand out from their ground, so a strongly contrasted pattern counts only where it is five strokes wide on three of its
   lines, six strokes long along a slant (a thin tail) or ten lines high, and repeats; a faint one counts at any size. It closes single gaps in a pattern, and mixes dots of every second line with the lines next to them.
3. **The signal** (`signal.frag`) runs along each line, on the encoded colours, with one kernel for brightness and a wider one for colour. Both are exactly zero for a pattern that repeats every second pixel, so its
   dots become one even colour. The marked patterns get all of it (**Dots and Stripes**); the rest of the picture as much as **Softness** and **Colour Bleed** say, from its own sharp pixels at 0 to what a television made of it at 100.
   No kernel has a negative part, so no edge has a halo. Lines are not mixed here.
   **The tube** (`tube.frag`) draws each line with a beam that is wider the brighter it is, on red, green and blue stripes, slots or dots, in light instead of in encoded values. Beam and phosphors keep the light of an even area. When the
   window has fewer than three pixels for a line, the scanlines fade out instead of making a false pattern. **Glow** (`glow.frag`) is computed at the console's resolution.
4. **Television Scaling** (`video.tv_scaling`, on by default) is the tube. Off, only the colours are blended, at the console's own resolution: the pixels stay square and the usual scaling and presets draw them.
5. **What it replaces rests.** While it is on, Dither Blending and Saturn's Dither Blend do nothing, and Saturn draws at the console's resolution. With Television Scaling the presets rest too. The player's choices are kept
   and return when it is switched off.
6. **It needs a graphics processor** (Vulkan, or Metal on macOS). The window opens on one only when the filter is on, or when it is switched on. Without one the switch goes back and says so, and a saved choice shows
   the ordinary picture.
7. **Looks.** All strengths together are a look: Sharp Television (the first, which blends only patterns), Clean, Living Room (the whole picture softened, as a set did), Arcade Monitor and Old Set. Any other mix is Custom. The
   options stand on a page beside the running picture; a split view shows the untouched picture next to it. **F9** changes the look in the game, **Shift+F9** splits the view.
8. The shaders are committed compiled (`tools/viewer_shaders.py`); a test compares the digest of their source.

## Alternatives

- **Imitate the composite signal itself**, with its colour carrier. That also brings rainbow fringes and crawling dots, which differ between consoles and cables. This filter is a clean signal of limited width.
- **Soften the whole picture always**, as a television does and the first version did. Text and thin lines lost half of their contrast, for the sake of patterns that fill a small part of most pictures. It remains as the Living Room look.
- **Sharpen the softened picture again** without halos. It brought detail back but not edges and colours, and is no longer needed.
- **More passes on SDL's ordinary renderer.** It has no shaders, and drawing the picture on itself with an offset cannot give the two kernels.
- **Draw every picture on the graphics processor.** Nobody who leaves the filter off should need one.

## Compared

The same frames and test patterns at 2880x2160, through the original shaders of RetroArch's collection with their default settings (curvature off where it can be). *Left of dither* is what remains of stripes of every second pixel;
*detail* is the contrast left of brightness stripes three pixels long, *colour* of colour stripes eight pixels long; *halo* is the overshoot at an edge; *added time* is per frame with a software Vulkan driver on four
processor cores, above a plain copy of the picture; those of this filter were measured later, against its first version, and brought to the same scale. A graphics processor is far faster, and its order may differ.

| Filter | Left of dither | Detail | Colour | Halo | Added time |
|---|---|---|---|---|---|
| **CRT Television**, Sharp Television | 0% | 97% | 100% | 0% | 172 ms |
| Living Room | 0% | 60% | 60% | 0% | 206 ms |
| Television Scaling off | 0% | - | - | 0% | 27 ms |
| The first version of this filter | 0% | 55% | 63% | 13% | 143 ms |
| crt-royale | 77% | 84% | 94% | 0% | 828 ms |
| crt-guest-advanced-ntsc | 2% | 66% | 0% | 5% | 552 ms |
| ntsc-320px-composite-scanline | 3% | 59% | 4% | 10% | 64 ms |
| crt-lottes | 40% | 65% | 94% | 0% | 672 ms |
| xBRZ | 100% | 100% | 100% | 0% | 23 ms |

## Related work

RetroArch's shader collection has filters of both kinds: television and tube simulations (crt-royale, crt-lottes, crt-guest-advanced, the NTSC filters) and ones that search for dither patterns (mdapt, gdapt, sgenpt-mix,
checkerboard-dedither). Scanlines that widen with brightness, phosphor masks, glow and colour coarser than brightness are how television sets worked and are common to many of them. The shaders here are written for this project; none of
their code is used. A comparison of the shaders with 2085 files of that collection, names of variables aside, found nothing in common beyond declarations and a one-line linear ramp.

## Consequences

- What counts as a pattern is a judgement. A real grille of every second pixel blends too, as it did on a television, and so do two or more small letters like M that touch with a gap of one pixel. A strongly contrasted pattern
  smaller than that, such as three strokes on the forehead of a striped ghost, stays striped.
- Judging the size of a pattern saved letters and icons in frames of four games that an earlier form of this filter had blended. In 59 further frames 39% fewer strongly contrasted pixels lost their contrast, patterns included.
- Whether a pixel is marked depends only on the pixels around it, so a still picture cannot flicker and a scrolling one keeps its marks. In 29 frames of a scrolling game fewer pixels jumped than with the first version (0.04% against 0.28%).
- Patterns across lines (rows of alternating colour) are not blended by the signal; only the beam softens them.
- Checked with a software Vulkan driver on Linux. Windows, macOS and a real graphics processor were not tested.
