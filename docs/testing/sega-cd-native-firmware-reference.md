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

The table is the run of firmware 0.11.0 (160 library cases and 21 service cases per original). `abi/reference-results.json` is for firmware 0.12.1 and holds only the US 1.00 and 1.10 sections, the only originals every
case passes on: `library`, `cdbios` (which includes the backup RAM and service cases) and `mburam` (the cartridge). The inventory's `reference` marks rest on them alone; the other originals were not run again with 0.12.0 or 0.12.1. The other profiles are **qualification runs**: their differences are recorded here and are not accepted by rule.

| original | profile | library: equal + accepted / different / not comparable | services: equal / different / not comparable |
| --- | --- | --- | --- |
| US 1.00, 1.10 | `us-model1` | 156 + 4 / 0 / 0 | 21 / 0 / 0 |
| US 2.00 | `us-model2` | 142 + 4 / 14 (COMM_SYNC 7, VBLANK_HANDLER 7) / 0 | 21 / 0 / 0 |
| US 2.11 | `us-model2` | 149 + 4 / 7 (VBLANK_HANDLER) / 0 | 20 / 1 (stand-by record) / 0 |
| CDX 2.21 | `us-model2` | 149 + 4 / 7 (VBLANK_HANDLER) / 0 | 21 / 0 / 0 |
| Europe 1.00 | `eu-model1` | 156 + 4 / 0 / 0 | 19 / 2 (stand-by record, a music position at a track boundary) / 0 |
| Europe 2.00 | `eu-model2` | 156 + 4 / 0 / 0 | 19 / 2 (the same) / 0 |
| Japan 1.00, 1.11 | `jp-model1` | 146 + 4 / 0 / 10 | 0 / 0 / 21 |
| Japan 2.00 | `jp-model2` | 146 + 4 / 0 / 10 | 0 / 0 / 21 |

VBLANK_HANDLER differs under US 2.x and CDX because the original leaves the sub's flag byte at `$0F` after the start, which asks for an exchange. For the Japanese runs the probe's sub program loops
instead of stopping, on both sides: the Japanese security block takes the sub's bus (ADR 0371 section 3).

The waits of the sub firmware were compared with a probe of their own (main's bus request while the sub waits, ADR 0371 section 3): every US and European original grants it during a `_WAITVSYNC` loop and
not after the sub program has returned to the kernel.

The state at the program's start (memory mode register and main's Word RAM bank, ADR 0370 section 1) was observed with a separate probe disc on all ten originals; `sega_cd_native_firmware_test` (case `handoff`) holds the
native firmware to it.

## What it cannot show

- The emulator is a model of the machine, not a Sega CD. It is independent of ours, which is the point, but it is not a hardware capture.
- Speed is not compared. The native firmware costs guest time by its own model (ADR 0366 section 2.4).
- What a case does not call or look at is not validated. The inventory says per entry whether a reference case covers it.
