# ADR 0371: Sega CD native firmware - regional profiles and the 50 Hz machine

- Status: Accepted (SEG-154-T009). Extends ADR 0366 section 2.13; firmware 0.11.0.
- Sources: the public numbers of section 2 (Genesis Plus GX, cited by file, as everywhere in the machine contract); section 3 is observed on ten original BIOS revisions with the method of ADR 0370.
  No BIOS code was read, disassembled or traced.

## 1. Decision

- **A profile is data.** `scd_native_profiles` in `scd_native_abi.h` is the one table: name, region, hardware model, television standard, default VDP register 3, whether CLEAR_TABLES clears the window table,
  whether the default V-INT handler raises IFL2,
whether the sub kernel loop waits in STOP. `firmware_profiles()` is built from it and the inventory is checked against it. No code compares a profile's name.
- **Six profiles**, all supported: `us-model1`, `us-model2`, `jp-model1`, `jp-model2`, `eu-model1`, `eu-model2`.
- **The disc's region field chooses**: the first profile of the table whose region the disc names. A disc of several regions is therefore American, then Japanese, then European. Model 2 stands behind the Model 1 of
  its region, so it is only ever chosen by `--firmware-profile`. A disc without a recognizable region is still refused.
- **The profile is part of the firmware identity**, so of the program identity, `--describe`, the report, `status.json` and save states: a state of a program with another profile is refused as one of another
  BIOS. It is also in the ROM shape (`$1A0`, the name; `$1F0`, the region letter).
- **Europe is a 50 Hz machine**, not a version-register bit. The standard is machine state (`ScdMachine.pal`) set at power-on from the profile. Only a native program has a profile: every program with an original
  BIOS, and every NTSC program, runs the machine it always ran, number for number.

## 2. The two machines

A machine tick stays 1/500,000 of a Genesis master clock, and a scan line 3,420 master clocks. So everything inside a line (processor cycles, FIFO and DMA slots, the H counter) is the same under both standards.

| | 60 Hz | 50 Hz | source for 50 Hz |
| --- | --- | --- | --- |
| master clock | 53,693,175 Hz | 53,203,424 Hz | GPGX `core/system.h` MCLOCK_PAL |
| lines per frame | 262 | 313 | GPGX `core/vdp_ctrl.c` lines_per_frame |
| frame rate | 59.92 Hz | 49.70 Hz | derived |
| active lines | 224 | 224, or 240 with register 1 bit 3, taken over at the next vertical blank | GPGX `core/vdp_ctrl.c` reg_w, `core/system.c` system_frame_scd |
| vertical-blank lines (status bit 3, unrestricted access) | 37 | 88, or 72 with 240 lines | GPGX system_frame_scd: until the frame's last line |
| V counter | `$00`-`$EA`, `$E5`-`$FF` | `$00`-`$102`, `$1CA`-`$1FF`; with 240 lines `$00`-`$10A`, `$1D2`-`$1FF` (low 8 bits read) | GPGX vc_table |
| status bit 0 | 0 | 1 | GPGX `core/vdp_ctrl.c` |
| `$A10001` | `$80` US, `$00` Japan | `$C0` | territory bits, as on the Genesis |
| sub cycles per line (line-locked) | 796 | 803.5 | GPGX `core/cd_hw/scd.c` scd_init: 50 MHz crystal, 3,214 clocks per line |
| first vertical blank after power-on | 111,858 master clocks | 204,196 master clocks | GPGX `core/genesis.c` gen_reset (measured on hardware there) |

The sub processor, timer, stopwatch and PCM follow the sub clock; the drive stays at 75 Hz; CD-DA and the mixer at 44,100 Hz of real time. In master clocks all of them therefore take less time at 50 Hz. The Z80,
YM2612 and PSG are dividers of the master clock and run 0.9 % slower than at 60 Hz, as on a European console. The live viewer paces with the machine's own frame length and tick rate.

The picture of a 240-line frame has 240 rows. Interlace mode 2 with 240 lines is refused as a picture (480 rows do not fit the frame format). The mod interfaces describe 224 lines; a native program has no mods yet.

## 3. What differs between the originals

Observed on ten revisions (US 1.00, 1.10, 2.00, 2.11, CDX 2.21; Europe 1.00, 2.00; Japan 1.00, 1.11, 2.00):

| | US 1.x, Europe 1.00 | US 2.x, CDX, Europe 2.00 | Japan, all |
| --- | --- | --- | --- |
| VDP register 3 at the IP, in LOAD_DEFAULT_VDP_REGS and in the cache | `$34` (window table `$D000`) | `$28` (`$A000`) | `$28` |
| CLEAR_TABLES | the first sprite, planes A and B (`$C000`-`$FFFF`) | also `$A000`-`$ADFF` | also `$A000`-`$ADFF` |
| default V-INT handler | raises IFL2 | raises IFL2 | does not |

The blinking LED patterns are timed in real time. The second LED state begins after 20 of 30 frames at 60 Hz and after 16-17 of 25 frames on both European revisions, half a second either way. The native firmware counts
level-2 ticks: 20 of 30, and 17 of 25 on the 50 Hz machine.

**Waiting and main's bus request.** A STOPped sub never reads as granting its bus (contract section 6), so how the firmware waits is visible to main. Observed black box with a probe disc whose main program
requests the bus 32 times at varied moments, with its interrupts masked (no level 2) and again unmasked, on US 1.00, 1.10, 2.00, 2.11, CDX 2.21 and Europe 1.00, 2.00:

| the sub program | originals, US and Europe | native |
| --- | --- | --- |
| stays runnable (control) | granted | granted |
| executes STOP itself (control) | not granted | not granted |
| calls `_WAITVSYNC` in a loop | granted | granted: the wait spins, in every profile |
| has returned to the kernel (after zero or one `_WAITVSYNC`) | not granted | not granted on US and Europe: the kernel loop STOPs |

So US and European software cannot expect the bus from an idle sub, and can from one that waits in `_WAITVSYNC`. Unmasking main's V-INT changes nothing here: a request that was not granted stays so.

**The sub kernel loop of a Japanese profile does not sleep in STOP.** A Japanese disc's security block, run under this firmware, does not return while the sub is STOPped with no level 2 raised: the default
V-INT handler of this profile raises nothing. Observed black box with the operator's Japanese block on a probe disc: it passes when the sub program loops and hangs when it waits in STOP. The Japanese kernel
loop therefore spins (`sub_waits_in_stop` = 0). The Japanese originals grant the bus before the disc's sub program has started (limits below); how their idle and `_WAITVSYNC` wait afterwards is not known.

Cost: a sub in `_WAITVSYNC` now runs instead of sleeping, about 312,000 instruction-budget units per guest second (5,200 per 60 Hz frame). A budgeted run with such a program ends earlier, and a
program whose main CPU has stopped for good is no longer reported `idle`.

**The sub's communication flag byte** ($FF800F) reads `$0F` after the start under US 2.00, 2.11 and CDX 2.21 and 0 under the others; `us-model2` writes it (profile field `sub_flag_at_start`, ADR 0370
section 7). Europe 2.00 does not.

The revisions also differ in what these rows do not list; the native firmware imitates none of it, and the reference runs report it as `different` (reference document, "Results per profile"):
US 2.00 alone differs in COMM_SYNC; bytes 8-15 of the drive record after stand-by and the position where MSCPAUSEOFF ends after a once-only play differ under US 2.11 and Europe; one music position sample at
a track boundary differs under Europe.

Apart from these, what the probes look at is the same. The length of the security block a disc carries ($584 US, $56E Europe, $156 Japan) is the disc's, not the firmware's; the native firmware does not look at it.

## 4. Limits

- `jp-model1` and `jp-model2`: **on the Japanese originals the probe's sub program never starts**, so cases that need it (all of `_CDBIOS` and `_BURAM`) are reported `not_comparable` for Japan, and no
  Japanese sub-processor service is reference-validated. What is known, black box: a Japanese console boots a disc only after START on the title screen and a second START on the CD player panel; before the second
  press the sub runs the console's own player. After it the IP runs and the probe's sub program is in PRG RAM at `$6000`, but its jump table keeps the defaults, the sub idles and takes level 2 without calling it
  (COMSTAT0 `$0500`, COMSTAT1 1, COMSTAT3 `$0100`, 1M Word RAM with RET = 1). None of these start it: IFL2 every frame or not at all, main's V-INT on, VBLANK_HANDLER, VBLANK_WAIT, COMM_SYNC, every
  COMCMD and flag value tried (including walking and random ones), DMNA, a sub reset, an IP that returns, another volume layout, header and SP variants. What the Japanese sub waits for is unknown, so both
  profiles remain experimental. The native firmware starts the sub program before the IP in every profile; for Japan that is a choice, and it has a cost: a sub program that executes STOP before main's
  security block has taken its bus leaves that block waiting for ever (observed with the cartridge probe).
- The 60 Hz machine keeps the older phase of its vertical-blank flag and V counter (contract section 12). The 50 Hz machine counts them from the onset. Changing 60 Hz would change every existing program.
- The emulator is a model, not a European console: section 2 has one independent source, not a hardware capture.
- The Genesis product's own Europe setting is unchanged: 60 Hz with the European version register.

## 5. Original-BIOS execution stays at 60 Hz (evaluated, not changed)

A European disc runs at 50 Hz with the native firmware and at 60 Hz with an original European BIOS. The two differ in frame rate, lines per frame, sub cycles per line and the version register's standard bit, so
timing observed on one does not carry to the other. (The version register's territory bits are likewise set from the profile only.) Decoupling the television standard from the firmware would need:

- **A source for the standard that is not the profile.** An original program has none. The candidates are the BIOS image's own region (a header read at build time, to be established for every revision), the disc's
  region field through the same selection as the native build, or a user option. Guessing from the disc alone is wrong for an operator who pairs a BIOS and a disc of different regions.
- **A statement in the program identity and `--describe`,** like `firmware_profile`, so that the machine sets `pal` and the version register from it at power-on, for both kinds of firmware.
- **Snapshots.** A state of an existing European original-BIOS program was taken on the 60 Hz machine (V counter, line number, sub-cycle accumulator, frame-relative events). It cannot be restored into the 50 Hz
  machine: the standard must be part of the identity so that the old state is refused. Backup RAM is unaffected.
- **Compatibility and evidence.** Every existing European original-BIOS build changes behaviour and digests; cached builds must be invalidated. The 50 Hz machine has only synthetic and emulator evidence
  (section 4), and no European original-BIOS run has been qualified at 50 Hz.

Until that is done the asymmetry is a documented limit of original-BIOS execution.

## 6. Evidence

- `tests/sega_cd_native_region_test.py`: a project-authored disc per region that measures its console (lines per frame, the flag's edges, line interrupts, 75 Hz ticks and timer interrupts across 100 frames,
  the 240-line display and its picture, the profile's data), scheduler partitions, states at both display heights, refusal across profiles of one disc.
- `tests/sega_cd_firmware_profiles_test.cpp`, `tests/sega_cd_native_firmware_test.py`: the table, the choice, the refusals.
- Reference runs per profile: `docs/testing/sega-cd-native-firmware-reference.md`.
