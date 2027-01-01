# Reference conformance of the native Sega CD firmware

How the native firmware (ADR 0366) is compared with an original firmware, what is compared, and what is not. The results and the contract that came out of them are ADR 0370.

## The two sides

| | reference | native |
| --- | --- | --- |
| machine | Genesis Plus GX, a third-party emulator that shares no code with our runtime | the generated program |
| firmware | an original BIOS image the operator owns | the native firmware, no BIOS |
| disc | the same project-written probe disc | the same |

The probe disc carries a short program of ours. An original BIOS starts a disc only with the security block it knows, so the block is taken from the operator's own image when the disc is built. **The BIOS, the
block, the discs with it, every dump and every picture stay in ignored local storage.** Nothing here runs in the product build or in CI.

## Tools

- `tools/sega_cd_reference_harness.c`: a small front end for the emulator. It runs a disc for a number of frames, or until a word in work RAM has a value, and writes the memories. The emulator's path is given
  on the compiler command line; its licence forbids commercial use and it is never linked into a product.
- `tools/sega_cd_reference_probe.py`: builds a probe disc for one library call or a short sequence. VRAM, CRAM, VSRAM and a work RAM window are filled with address-derived patterns first, so every write shows.
  A second disc, the baseline, replaces the call by a bare return.
- `tools/sega_cd_reference_check.py`: the catalogue of cases for the main boot-ROM library, the comparison and the report.

- `tools/sega_cd_reference_cart_check.py`: the backup RAM cartridge and `_mburam` (ADR 0372). The front end puts the cartridge image, or none, into the slot (`--cart`); the medium after the run is compared.
- `tools/sega_cd_reference_handoff_check.py`: what a program finds at its start beyond the library (ADR 0370 section 7): the PRG-RAM write protection and what a write into the protected area does for each
  processor, the communication words and flag bytes, and the same after a reset of the sub alone. It prints both sides and marks differences; it has no verdicts. With `--stimulus start` main also presses
  START repeatedly while it waits.

```
make -C <emulator copy> -f Makefile.libretro
cc -O2 <the emulator's -D and -I flags> -o <local>/reference tools/sega_cd_reference_harness.c <its object files> -lm
python3 tools/sega_cd_reference_check.py --local <local> --tool build/dev/apps/segarecomp/segarecomp --report <json>
```

`<local>` holds `reference`, `sys/bios_CD_U.bin`, `security-us.bin` and an empty `save/`. Other revisions are entries of `<local>/variants.json`, chosen with `--variant`: directory, security block, region, the
frames START is held, and `profile`, the native firmware profile to compare with (ADR 0371). Both sides get the same disc, with that region and block. A European profile is compared at 50 Hz on both sides.

## Rules, fixed before the comparison

- A case is `equal` when both sides agree on every changed byte of VRAM, CRAM, VSRAM, the probe window and the firmware's work RAM variables, on VDP registers 0-18, the main side's communication registers, and
  the registers the case names as outputs.
- Registers the original merely destroys are not compared; the native firmware keeps them. The report lists them per case. Condition codes are compared only where a case names them.
- A case that needs the disc's sub program is `not_comparable` when the original never started it (the Japanese originals, ADR 0371). It is counted and never `equal`.
- A difference that is intended is named in the case with its reason and reported as `accepted`. Everything else is `different`.
- The report has names, verdicts and counts. It has no byte of the BIOS and no trace.

## Results per profile

The table is the run of firmware 0.13.0 (167 library, 34 service and 33 cartridge cases per original). `abi/reference-results.json` is for that version and holds only the US 1.00 and 1.10 sections, the only
originals every case passes on: `library`, `cdbios` (which includes the backup RAM and service cases) and `mburam` (the cartridge). The inventory's `reference` marks rest on them alone. The other originals are
**qualification runs**: their differences are recorded here and are not accepted by rule. What each profile may be said to be validated for is `runtime/scd_native_capability.h`, repeated in the inventory and in the
capability report.

Changed since that run, still as 0.13.0, and **not** compared: the controller ports at the start, and the pad calls in the middle of a six-button pad's sequence ([ADR 0426](../decisions/0426-six-button-pad.md)). Raise the version with the next run.

| original | profile | library: equal + accepted / different / not comparable | services: equal / different / not comparable | cartridge: equal + accepted / different |
| --- | --- | --- | --- | --- |
| US 1.00, 1.10 | `us-model1` | 163 + 4 / 0 / 0 | 34 / 0 / 0 | 25 + 8 / 0 |
| US 2.00 | `us-model2` | 156 + 4 / 7 (COMM_SYNC) / 0 | 34 / 0 / 0 | 25 + 8 / 0 |
| US 2.11 | `us-model2` | 163 + 4 / 0 / 0 | 32 / 2 (stand-by record, MSCPAUSEOFF) / 0 | 25 + 8 / 0 |
| CDX 2.21 | `us-model2` | 163 + 4 / 0 / 0 | 34 / 0 / 0 | 25 + 8 / 0 |
| Europe 1.00 | `eu-model1` | 163 + 4 / 0 / 0 | 31 / 3 (stand-by record, MSCPAUSEOFF, music position) / 0 | 25 + 8 / 0 |
| Europe 2.00 | `eu-model2` | 163 + 4 / 0 / 0 | 31 / 3 (the same) / 0 | 25 + 8 / 0 |
| Japan 1.00, 1.11 | `jp-model1` | 153 + 4 / 0 / 10 | 0 / 0 / 34 | not comparable |
| Japan 2.00 | `jp-model2` | 153 + 4 / 0 / 10 | 0 / 0 / 34 | not comparable |

The differences, none of them imitated:

- **COMM_SYNC, US 2.00 only.** Seven cases: what the routine leaves in its work RAM variable and in the communication words, and in three of them whether it returns. US 2.11 and CDX behave like 1.x again.
- **Stand-by record** (US 2.11, Europe): bytes 8-15 after stand-by differ by one sector in one time byte, the position of the drive as it stops.
- **MSCPAUSEOFF after a once-only play** (US 2.11, Europe): the position at which it ends is ten sectors apart.
- **Music position** (Europe): one sample at a track boundary fails the case's position bounds, under Europe 2.00 on both sides.
- **Japan, cartridge.** The cartridge probe's sub program executes STOP, the Japanese security block asks for the sub's bus, and a STOPped sub never grants it (ADR 0371 section 3): the native run does not
  complete the sequence (also not with the full instruction budget). The originals never start that program, so there is nothing to compare. A Japanese disc whose sub program stops that early would hang the same way.

VBLANK_HANDLER, which differed under US 2.x and CDX up to 0.12.1, is equal since `us-model2` leaves `$0F` in the sub's flag byte. For the Japanese runs the library and service probes' sub programs loop
instead of stopping.

The waits of the sub firmware were compared with a probe of their own (main's bus request while the sub waits, ADR 0371 section 3): every US and European original grants it during a `_WAITVSYNC` loop and
not after the sub program has returned to the kernel.

The state at the program's start (memory mode register and main's Word RAM bank, ADR 0370 section 1) was observed with a separate probe disc on all ten originals; `sega_cd_native_firmware_test` (case `handoff`) holds the
native firmware to it. `sega_cd_reference_handoff_check.py` (0.13.0): on the US and European originals the only remaining difference is the COMSTAT0-3 residue of US 1.x and Europe 1.00; on the Japanese
originals only main's side is comparable.

## What it cannot show

- The emulator is a model of the machine, not a Sega CD. It is independent of ours, which is the point, but it is not a hardware capture.
- Speed is not compared. The native firmware costs guest time by its own model (ADR 0366 section 2.4).
- What a case does not call or look at is not validated. The inventory says per entry whether a reference case covers it.
