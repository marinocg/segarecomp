# ADR 0347: Genesis VDP shadow/highlight in the shared compositor, carried in the frame pixel byte

- Status: Accepted.
- Task: SEG-153-T057 (G06-B). Named consumer: Beyond Oasis (USA), save-slot selection screen.
- Predecessors: SEG-007-T049 (six-layer composition), SEG-055 (per-scanline state), SEG-118/SEG-121 (Level 2/3 extension), SEG-140 (layer side data).

## 1. Question

Register #12 bit 3 (STE) enables shadow/highlight: plane priority and two sprite "operator" colours change the intensity of the visible pixel. The renderer
ignored the bit, so a game that uses it shows every pixel at normal intensity and draws the operator sprites as ordinary colours. The frame artifact stores one
CRAM index (0-63) per pixel and has no intensity.

## 2. Decision

1. **One owner.** The rule is applied in the one pixel selector the native row composer, `genesis_vdp_compose_pixel` and the widescreen extension producer
   already share (`genesis_vdp_select_pixel`, vdp_render.c). The bit is read from each scanline's own register file, so a raster change applies from the next line
   like every other register. Sega CD reuses the same producer. No title-specific logic, no whole-frame brightness adjustment.
2. **Rules** (vdp_render.h, cited to Plutiedev "Shadow & highlight" and Genesis Plus GX `make_lut_bg_ste` / `make_lut_bgobj_ste` / `palette_init`):
   plane/backdrop pixels are normal when either plane has priority at the pixel (transparent pixels count), else shadowed; palette 3 colour 14 / 15 sprite pixels
   are not drawn and highlight / shadow the pixel beneath (shadow + highlight = normal; never shadowed twice), and like any low sprite they do nothing under an opaque
   high-priority plane pixel; a drawn sprite is normal when it or a plane has priority, else shadowed, and colour 14 of palettes 0-2 is never shadowed. The left-column
   mask shows the backdrop at normal intensity.
3. **Representation.** Bits 7-6 of the frame pixel byte carry the intensity (00 normal, 01 shadow, 10 highlight, 11 invalid). A normal pixel is the plain index, so
   every artifact, digest and consumer of a frame without shadow/highlight is byte-identical; no struct or digest rule changes.
4. **Colour.** Output levels per 3-bit channel c are shadow c, normal 2c, highlight c + 7 on a 0-14 scale, mapped linearly as level * 255 / 14, which equals the
   existing c * 255 / 7 for every normal level. `genesis_vdp_frame_row_rgb888` (PPM export, SDL viewer, Sega CD viewer, virtual-sprite composition) and
   `genesis_vdp_decode_pixel` (compose_pixel, extension) are the only conversions.
5. **Layer side data.** An operator pixel reports the class of the plane/backdrop pixel it shows, so presentation layers order against what is visible.

## 3. Consequences

- `tests/genesis_vdp_shadow_highlight_test.cpp` (29 hand-derived composition cases with S/H on and off, raster switches, a per-line palette change, the left-column
  mask, invalid bytes, PPM export, layer classes, Level 2 extension) fails when the selector ignores the bit and passes with it.
- Not covered: the Sega CD canonical capture of ADR 0146 still refuses shadow/highlight frames (its pre-registered comparison needs none); authored virtual
  sprites are composed in RGB and are not shadowed; the non-linear DAC levels of real hardware are not modelled (the linear policy is unchanged).
