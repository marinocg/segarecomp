# ADR 0416: Genesis sprite mask, latched HV counter, work-RAM mirrors and the PSG through the Z80 bank window

- Status: Accepted. Amends ADR 0121 (HV counter) and ADR 0072 (Z80 bank window).

## 1. Context

Four pieces of Genesis hardware that games use were missing. Three ended a program with a typed stop, one gave a wrong picture:

1. A Z80 sound driver may write to the PSG through its window into the 68000's memory (`$C00011`) instead of its own port (`$7F11`).
2. The 64 KiB of work RAM repeat from `$E00000` to `$FFFFFF`. Only the last image was accepted.
3. Register #0 bit 1 stops the HV counter, so that a program can read later where the beam was. A read while it was stopped was refused.
4. A sprite at horizontal position 0 hides the sprites after it on its lines. The renderer drew them.

## 2. Decision

- **PSG:** a banked write to one of the four PSG addresses goes to the same port function as `$7F11`, with the same time stamp. Every other address of the VDP area stays the typed stop `z80_bank_target_unsupported`.
- **Work RAM:** the runtime router maps an address from `$E00000` to `$FEFFFF` onto the image at `$FF0000` before it chooses a lane. This serves the program's computed accesses and the source of a memory-to-VDP DMA. An access across the end of an image stays a typed stop, as it was at `$FFFFFF`.
- **HV counter:** the write that sets the bit stores the counter of that moment (`hv_latch`). Reads answer it until the bit is cleared; setting the bit again keeps it. If the display mode has no modelled counter, nothing is stored and a read is refused as before.
- **Sprite mask:** in the one row composer, a sprite whose raw X is 0 ends the drawn part of the line's list when a sprite with another X came before it on that line, or when the line above used up its cell budget. The hidden sprites still count for the line's limits. The columns beside the picture follow the same rule.

## 3. Consequences

- **Saved states:** the held value is two more bytes at the end of the VDP section, written only while the counter is stopped. States of earlier versions load as before. An earlier version refuses a state with a held value as invalid. Checkpoint digests change only while a value is held.
- **Mods:** a package that moves sprites must not leave one at raw X 0 by accident: it now masks, as on the console.
- **Not covered:** an absolute operand in a work-RAM mirror at translation time, a stack in a mirror, and the external latch (the TH line of a light gun).

## 4. Evidence

- `genesis_audio_psg_test`, `genesis_startup_runtime_vdp_test`, `genesis_snapshot_test` and `genesis_vdp_render_frame_tests` cover the four rules and what stays refused.
- Sprite mask against Genesis Plus GX: 600 project-authored random sprite tables (H32 and H40, with masks and lines over the cell budget) gave the same pictures. The local comparison is not part of the test suite.
- Four commercial games, locally and as aggregates only: two needed a workaround in their package, one for the PSG window and one for the latched counter. Without it both stop on the previous runtime and run now. The mirrors rest on the tests alone. In two others the mask changes only lines on which the game itself keeps a mask sprite.
