# ADR 0395 · What a second Saturn title needed: self-modified code, drawing and mixing as the chips do them, processors that run ahead

- Status: accepted
- Date: 2026-12-23
- Amends: ADR 0385 (`code` entries), 0391 (the scheduler's fast path and the picture format), 0393 (tracks).

## Context

The first title used a small part of the machine, and several devices only did what it asked of them. The second one, a 3D
game with seventeen overlays, movies on a second data track and rotating floors, met the rest. Nothing below is specific to it.

## Decision

1. **A map may list the words a program rewrites in its own code.** `variants` in a `code` entry names an instruction's
   offset and the other words it takes. Both forms are compiled and share the offset; the live word selects one, and any
   other word still stops the program. A producer finds them by looking for stores through a pointer into admitted code.
   An undefined instruction word that flow reaches is compiled as the illegal-instruction exception it causes, instead of
   refusing its root.
2. **VDP1 draws by integer steps.** Edges, texture coordinates and shades advance by the chip's error terms, with the
   pixels that join two lines, the end codes, the high-speed shrink and the double-interlace fields. Each command takes
   the cycles it would, and a frame change cuts an unfinished list short. The buffer on display is cleared over its own
   field with the registers of the last change. A list that leads back to itself is drawn once and never reports its end.
3. **VDP2 mixes with eight bits a channel**, so a frame holds 24-bit colours. Extended colour calculation, the ratio of
   the second dot and the line colour's part in both are modelled. Rotating layers use the parameter table's full address,
   ten fraction bits, the coefficient bank or colour RAM, all three coefficient uses and all four overrun modes, and only
   the banks RAMCTL gives them; the other layers do not get those banks. Not modelled: gradation, colour calculation by
   character or dot, the per-line reload of rotation parameters.
4. **A disc may have data tracks after the first.** They are kept whole, 2,352 bytes a sector, and the CD block filters
   them by subheader. Interleaved files are listed but cannot be map sources. A CUE sheet may name `MODE2/2352` tracks,
   not as the first.
5. **An SH-2 may run up to 256 cycles ahead of the other processors while it touches only memory** (`SAT_LEAD`). When it
   needs a device or the end of the stretch, it waits until everybody has reached its moment, so device order is
   unchanged; the order of two processors' RAM accesses within that window is not (narrower after a signal between them: ADR 0402).
   `--lockstep` interleaves every instruction. It, not the default, must equal `--reference`.
6. **Memory only the processor itself can see needs no scheduling**: its cache used as RAM, and its divider. Bus wait
   states are added inside a burst instead of ending it.
7. **Accesses to nothing are ignored and counted**, as the bus does, where they stopped the program before.
8. **The viewer sends the 3D Control Pad** for a title whose map says it reads one (`machine.analog_pad`), once the
   player's stick is moved. A direction button makes it the plain pad again.

## Consequences

- Evidence, second title (aggregate): 63 pictures, three from each of 14 stages and 21 from menus, movies, results and
  credits, compared with a public emulator from the same video memory and registers, have no differing pixel; neither have
  54 drawings of the sprite processor. How the picture changes within a frame was not compared. 24 lists of random
  commands are kept in the tests as digests that the same emulator confirmed. Emulator agreement is not hardware qualification.
- In play, a field of the second title went from about 20 to 12 ms on one computer (Ryzen 7 5800X), and one of the first
  title from 6.5 to 4.1 ms, both without a window. A computer much slower may not reach full speed in the second.
- Reaching a stage, or its ending, by changing the title's own selection byte is a way to test the machine. It is not
  evidence that the title can be finished by playing.
- Save states made before are refused, as after any change of the machine (ADR 0393).
