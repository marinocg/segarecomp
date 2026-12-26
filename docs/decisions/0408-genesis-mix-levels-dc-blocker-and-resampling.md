# ADR 0408: Genesis mix levels, DC blocker and time-weighted resampling

- Status: Accepted
- Date: 2026-12-26
- Related: ADR 0075 (the mixer; this replaces its decision 4 and the decimation rule), ADR 0074 (YM2612),
  `docs/architecture/genesis-z80-audio-contract.md` sections 11 and 17.

## Context

ADR 0075 kept its first gains because no reference for another balance had been cited. Players report that games do not sound as they
should. The mix was compared with Genesis Plus GX (`core/sound/sound.c`, `psg.c`, `ym2612.c`, `blip_buf.c`, libretro defaults), whose PSG
level is documented in its source as matched to a Model 1 VA4 console. Three differences were found:

1. FM was about 3.7 dB quieter and the PSG about 6.3 dB quieter, so the PSG was also 2.6 dB too quiet against FM.
2. The unipolar PSG went out with its DC offset (the reference removes it).
3. Each 44,100 Hz window averaged the whole natives that started in it. A window holds one or two YM2612 samples, so their weights
   jumped from window to window. On a synthetic sine the error was 23 dB below the signal at 3 kHz and 12 dB at 10 kHz.

The PSG tone, noise (16 bit, taps 0x0009), period-0 behaviour and 2 dB volume table, and the YM2612's 9-bit output and DAC ladder effect,
agreed with the reference.

## Decision

1. **Reference levels.** YM2612 window values are scaled by 195/128 (one FM channel spans +-8,192); the PSG full scale is 16,800 (4,200 a
   channel).
2. **DC blocker.** One pole per channel, pole 1 - 2^-9, integers only. It is primed with the first frame, so the chip's idle offset gives
   neither a start click nor a "non-silent" silent run.
3. **Time-weighted box filter.** A native holds its value for its period; a window is the mean weighted by the ticks each native covers.
   The same synthetic sines measure 14 to 16 dB better.
4. **No low-pass filter.** The console's analogue low-pass (which differs between revisions) is not modelled; the reference leaves it off by
   default too.

## Consequences

- The canonical PCM stream and every digest of it change. Games are louder by about 3.7 dB (FM) and 6.3 dB (PSG); the Genesis part of the
  Sega CD mix, and its balance against PCM, CD audio and replacement sounds, move with it.
- The blocker state is appended to the save-state mixer section. States written before are still accepted.
- Not done: a band-limited resampler (the box filter still aliases somewhat at the top of the spectrum), and any listening or measurement
  against real hardware.
