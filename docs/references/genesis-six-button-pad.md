# Genesis six-button pad: what it answers on a controller port

Affects: the controller ports of the Genesis / Mega Drive and, through the same chip, of the Sega CD. Used by `platforms/genesis/runtime/runtime.c` and
[ADR 0421](../decisions/0421-six-button-pad.md). Accessed 2027-01-01.

## Sources

- Eke-Eke, Genesis Plus GX, `core/input_hw/gamepad.c`, as shipped in the source archive of stable-retro 0.9.7 on PyPI (`https://pypi.org/project/stable-retro/0.9.7/`). An emulator, so corroborating evidence, **not** a measurement
  of hardware. Read for the sequence and the time-out below; no code was copied.
- Sega Enterprises, *Genesis Technical Overview* v1.00 (1991), the I/O port section: the three-button protocol, the direction registers and the data latch. It predates the six-button pad and does not describe it.
- The device support letters of the cartridge header (`[0x190, 0x1A0)`, see the [header contract](header-classification-contract.md)) are common developer knowledge: `J` a three-button pad, `6` a six-button pad. No primary document was
  available to check that, and a header may be wrong, which is why the player can override it.

## The sequence

The console selects a group of buttons with the line TH (bit 6). The pad counts how often TH **falls** from 1 to 0. Bits are 0 while a button is held.

| State | Bits 6-0 | Meaning |
| --- | --- | --- |
| TH high, fewer than three falls | `1 C B R L D U` | as a three-button pad |
| TH low, first and second fall | `0 S A 0 0 D U` | as a three-button pad |
| TH low, **third** fall | `0 S A 0 0 0 0` | the mark of a six-button pad: up and down both read as held, which a three-button pad cannot do |
| TH high after it | `1 C B M X Y Z` | Mode, X, Y, Z |
| TH low, **fourth** fall | `0 S A 1 1 1 1` | the end mark |
| afterwards, either level | bits 3-0 stay 1 | until the count lapses |

- TH falls when a low latch is written while TH is an output, and when TH becomes an output while its latch is low: as an input the line is pulled high.
- Every fall restarts a timer. When more than 25 scanlines pass without one the count returns to zero. This project uses 26 lines of 3,420 master clocks, 88,920 clocks or 1.66 ms. A game that reads its pads once a frame therefore never sees
  the later states by accident.

## Not modelled

- The pad's start-up with Mode held, which makes it answer as a three-button pad for ever. Choose the three-button pad instead.
- The short delay before TH reads high after it became an input.
- The exact time-out of a real pad, which is an analogue value and differs between pads.
