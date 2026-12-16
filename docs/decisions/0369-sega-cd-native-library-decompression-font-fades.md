# ADR 0369: Sega CD native firmware - the rest of the main boot-ROM library that has a contract

- Status: Accepted (SEG-154). Extends ADR 0366 section 2.11 (firmware 0.9.0).
- Sources: the public megadev headers and notes, the community documentation of the Nemesis and Enigma formats, the technical bulletins' work RAM map and the hardware manual. No BIOS image,
  disassembly or trace; the font is drawn for this project.

> **Corrected by ADR 0370** (observed on an original firmware): where a count, register, status word, request rule or default below differs from ADR 0370, ADR 0370 holds.

## 1. Added entries

| entry | what it does |
| --- | --- |
| `$290` VBLANK_HANDLER | COMM exchange, sprite and palette copies (skipped while `$FFFE28` is set), the `_vint_ex` hook when flag bit 1 asks for it, pads, frame count, flags cleared |
| `$2C0` DMA_FILL, `$374` DMA_COPY, `$394` DMA_QUEUE | a VRAM fill with the VDP's byte pattern, a VRAM copy, a list of transfers (Word RAM sources compensated) |
| `$2EC`, `$2F0` GFX_DECOMP(_RAM) | Nemesis, to the data port or to RAM |
| `$330` MAP_DECOMP | Enigma, D0.W added to every word |
| `$324`, `$328` LOAD_FONT(_DEFAULTS) | 96 characters from `$20` through the 1-bit colour map |
| `$32C` INPUT_REPEAT_DELAY | directions at the press, then repeated while held |
| `$344` COMM_SYNC, `$34C` | IFL2 and the COMCMD / COMSTAT exchange with the sub; wait for the sub's flag bit 6 |
| `$388`, `$38C`, `$390` | fade the palette cache out, in, and set the target |

## 2. Choices

- **Decompressors are bounded steps**: at most 64 rows or 256 words each, with a 32-byte progress frame on the guest stack. The Nemesis code table lies in the documented `$200`-byte work area. A caller that
  decompresses to the data port has addressed the VDP itself, so its interrupt handlers must leave the VDP alone, as with the original. Malformed data (a code the table does not have, a code
  longer than eight bits, an Enigma tile width above 11 bits, output beyond 64 KiB) is class 3.
- **`$290` returns by what it finds**: an exception frame begins with a status register whose supervisor bit is set; a return address never has that bit. So it works as the V-INT target and as a subroutine.
- **The COMM exchange** waits until the sub's flag bit 1 follows main's. A sub that never answers keeps it waiting, as documented for the original.
- **Fades** move each colour component by one of its eight levels per call. FADEOUT sets Z when the range is black; the two public descriptions of Z contradict each other.
- Repeat delays (20 frames, then 4), the fill's first word and DMA_COPY's byte count are stated in the inventory.

## 3. What stays a typed stop

`$288` / `$28C` (only their names are documented), the sprite-object entries `$2F4` and `$300` (the destination, the link chaining and the call convention are unknown), and the entries without any public
description. They need an observation of an original firmware (SEG-154-T008); nothing is guessed.

## 4. Evidence

`sega_cd_native_mainlib_test` case `mainlib_more`: both decompressors against encoders written from the format descriptions, every output byte compared; every entry's registers; partition invariance.
