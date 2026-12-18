# ADR 0370: Sega CD native firmware - the contract observed on an original firmware

- Status: Accepted (SEG-154-T008). Corrects ADR 0366 sections 2.4-2.11, ADR 0368 and ADR 0369 where they differ from what is written here (firmware 0.10.0).
- Method: `docs/testing/sega-cd-native-firmware-reference.md`. Project-written probe programs run under the operator's US 1.10 BIOS on an independent emulator and under the native firmware; memories and
  results are compared. No BIOS code was read, disassembled or traced: every statement below is an input and an output.
- Results: `platforms/sega-cd/firmware/abi/reference-results.json` (names and verdicts). The inventory marks an item `reference` only when it names cases that are in that file.

## 1. Starting the disc

- The first `$600` bytes of the IP always come from disc offset `$200` to `$FF0000`. Unless the IP descriptor is exactly {`$200`, `$600`}, `$7A00` more bytes follow from the sector of its address to
  `$FF0600`, whatever its size says. An address beyond the boot area is refused (BAD_HEADER, our choice).
- At the IP: A7 = `$FFFFFCFC` with one return address, V-INT unmasked, main's communication flag byte `$80`, VDP registers 04 64 30 34 07 5C 00 00 00 00 00 00 81 2F 00 02 11 00 00, the row width cache 128.
  What an original leaves in VRAM, CRAM and free work RAM (its own pictures) is not imitated.
- **Word RAM at the start** (firmware 0.12.1; corrects a 0.12.0 handover in 2M mode owned by main). The memory mode register reads mode byte `$05` for both processors - 1M mode, `RET` = 1, `DMNA` = 0 - at the
  program's first instruction and at the SP's init, and stays so until the program changes it. Main's bank holds the IP image as copied to `$FF0000` (compared over the first `$4000` bytes with a program's own bytes). Observed with probe
  discs under US 1.00, 1.10, 2.00, 2.11, CDX 2.21, Europe 1.00 and 2.00 (with and without a START press, a small and a large IP, a slow SP init): all the same. The Japanese originals read `$05` for main at the IP;
  their sub never starts the probe's program. A title that relies on it: a Word RAM handshake started from 2M never completes.
  Native order: main copies the IP out of 2M Word RAM and signals the sub; the sub switches the mode before `_USERCALL0`; main then copies the IP image to its bank and enters it.
- Not imitated: the originals also leave the PRG RAM write protection at `$2A`; the native firmware leaves it at 0.
- The main V-INT slot does nothing but raise IFL2 until a program installs its handler. The hook slot of VBLANK_HANDLER is `$FFFDA8`.
- Main exception slots from `$FFFD78`: CHK, address error and illegal instruction, zero divide, TRAPV, line A, line F, privilege, trace. The sub's slots are where the manual has them.

## 2. Main boot-ROM library

- Counts: rectangles, VDP_FILL, CLEAR_RAM and the palette entries take counts less one, as words. LOAD_1BPP_TILES takes a count.
- DMA_FILL, DMA_FILL_CLEAR: D1.W is the VDP's fill length after the first word; the value is D2.B. DMA_COPY is the VDP's copy. Both, CLEAR_VRAM and CLEAR_TABLES leave auto-increment 2. The Word RAM transfers
  work at 2 and restore the cached value; everything else uses the caller's. DMA_QUEUE treats every source as Word RAM.
- CLEAR_TABLES clears `$B800`-`$B803` and `$C000`-`$FFFF`. CLEAR_VRAM also clears VSRAM and colour 0. BLANK_DISPLAY leaves the palette cache alone.
- MAP_DECOMP knows two flag bits: mask bit 1 vertical flip, bit 0 horizontal flip. They are set in D0.W, the tile number is added.
- PRNG: s x `$3619` + `$5D35` over `$FFFE2A`, returned in D0.L. PRNG_MOD scales: (v + `$8000`) x n / `$10000`, signed n.
- Fades: FADEOUT takes one level from every component; FADEIN shows the target less a distance that shrinks from 14 by 2 per call.
- INPUT_REPEAT_DELAY: a new direction at once, then at the 21st call and every 6th.
- COMM_SYNC: main's flag bit 0, IFL2; if the sub's bit 0 is set, wait until its bit 1 equals the phase (bit 0 of main's flag cache, which every exchange turns over), send and clear the command cache, fetch
  the status words; main's flag bit 1. SET_COMCMD entries: `$350`, `$35C`, `$354`, `$358`.
- VBLANK_HANDLER returns with RTE. It does the exchange, then - unless `$FFFE28` is set - the palette copy and, for flag bit 1, the hook and the frame count; then the pads. It never copies the sprite list.
- `$2F4` and `$300` (sprite entities) and `$370` (a tile map with its own row stride) are complete; the inventory has their layouts.

## 3. _CDBIOS

- One request waits at a time; a newer one takes its place. CDBCHK only says whether it was taken.
- _CDSTAT: bit 15 while the last request has not taken effect; the drive is asked in turn for absolute time, time in the track and track number, for the status alone while it seeks or stands still; the LED word
  shows the LEDs and the mode; the volume word is the volume scaled by the master volume; the header is the running read's last one and 0 otherwise. _BOOTSTAT is 4. _INT2FLAG reads 0.
- The LEDs follow the drive until the first LEDSET; from then on they are the program's. Mode modulo 8: both/green, green, both, green/off, both/off, both/red, red/off, red (the second for 10 of 30 ticks).
- CDBTOCREAD never sets the carry for a track the disc does not have: it answers with the disc's start and track number 0. DRVINIT does not forget what an earlier read of the disc found.
- Music requests take any track number: a track the disc does not have, and track 0, play from the disc's start; a data track plays silently. Past the end the drive rests at status `$05`.
- The first MSCPAUSEOFF of a program, with no pause, resume or scan request before it, plays from the place the last play, seek or read asked for; a one-track request that was stopped only rests there.
- A one-track play that reaches the end of its track pauses there and stays a one-track play: MSCPAUSEOFF resumes and pauses again at once.
- ROMREADE's second long is the last block's absolute frame number (sector + 150), not its sector; at least one block comes. ROMREADN with a count of 0 is one block.
- FDRCHG's steps begin with the next drive tick; FDRSET, for either volume, ends it.
- BRMSERCH answers with an even address; byte 11 of a BRMDIR record is the protection flag.

## 4. Deliberate differences

| what | original | native |
| --- | --- | --- |
| registers a call destroys | various | kept, except outputs and the counters and pointers its loops leave |
| a read whose program stalls | reads on, loses blocks | the drive is held, no block is lost, _CDSTAT shows a running read |
| CDBTOCREAD after the tray was open | the old disc's table | nothing until the disc was read again |
| a read past the disc's end | a few tries, then at rest | at rest at once |
| the font | Sega's | drawn for this project, in the same place |
| malformed data | undefined | a typed invalid request |
| how long things take | | the native firmware's own cost model |

## 5. What it does not show

`$288`, `$28C` and the seven library entries without any public description stay typed stops: single observations do not make a contract. Subcode is not compared (the reference machine has none), nor are
CDCSTART / CDCSTOP orders beyond the plain reads, MSCPLAYR's loop point, or the sub-CPU reset. The results cover the US 1.00 and 1.10 firmware.

## 6. A fault found on the way

The VDP FIFO model read past its slot table when one instruction, or one native step, wrote to the data port for more than two scan lines with the display on, and then took the garbage as a stall. The slots repeat
per line, so the model now goes on from the line it has reached; for anything shorter the result is unchanged.
