# ADR 0374: Sega CD Word RAM dot-image and cell-image views

- Status: Accepted (SEG-155-T001). Extends the Sega CD machine contract section 6 (Word RAM ownership).

## Context

In 1M mode the sub processor has a second view of its bank at `$080000-$0BFFFF` (a dot image: one pixel per nibble) and the main processor a second view at `$220000-$23FFFF` (a cell image).
Both ended the machine with a typed stop (`wordram_dot_image_unsupported`, `wordram_cell_image_unsupported`). Batman Returns stopped at the dot image.

## Decision

1. Both views are implemented in the one Word RAM owner (`scd_word_ram.c`), on the 2M-layout storage and without a copy, with the rules of contract section 6 "Image views".
2. The rules come from one source, Genesis Plus GX (`gfx.c`). They are tagged **G**; nothing here claims hardware behaviour. A second source (MAME, public documentation) and a project-written probe
   disc on the reference emulator are still owed: the table of every range, mode, owner and width, and the probe verdicts of the task, are not complete.
3. A byte value above 15 written to the dot image keeps its low four bits (GPGX would index a table with the unmasked value).
4. Not changed: a sub read of `$0C0000-$0DFFFF` in 2M mode stays the typed stop `open_bus_read`; VDP DMA from the cell image and the graphics ASIC in 1M mode stay typed stops.
   No unanswered read became a success.

5. A word write to `$FF8002` is a memory-mode write of its low byte (the contract said "no effect"; GPGX `scd_write_word` case 0x02 applies it). Pitfall switches modes this way, so
   its `open_bus_read` stop was the consequence of this earlier divergence, not a real access to the absent 2M window.
6. CDC destination 5 (PRG RAM) is implemented (GPGX `prg_ram_dma_w`); destination 4 (PCM RAM) stays a typed stop.

## Consequences

Batman Returns on the native firmware passes its dot-image stop and ends at a later frontier (a boot-area image without a return target, recorded in SEG-155-T001). Pitfall passes `open_bus_read` and `cdc_destination_unsupported` and then runs without a stop, but sits waiting for the Z80 sound driver
(main polls a Z80 RAM mailbox): the Z80 faults with a code mismatch because the driver is uploaded after reset release (see the task record).

## Evidence

`tests/tools/sega_cd_word_ram_table.c` (rows for both views, the four priority modes, byte/word widths and both banks), run by `sega_cd_word_ram_test`.
