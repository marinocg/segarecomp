# Audio mods (developer preview)

How to change a game's sound, per platform. Every method uses the game's **own** sound hardware and driver. The product knows no game's sound format, ids or driver protocol: you find and verify your own sites and declare your own interface. Everything here is proven on **synthetic, project-authored fixtures only**.

## What each platform supports

| Change | Genesis / Mega Drive | Master System | Sega CD (experimental) |
| --- | --- | --- | --- |
| Change music or effect data, command tables | typed ROM edits or BPS | typed ROM edits or BPS | disc extent edits of sound data the game loads |
| PSG / FM parameters | PSG and FM data edits | PSG data edits (no YM2413 FM) | edits of loaded sound tables (FM/PSG output not reference-checked) |
| Change the sound driver | edits or `guest-asm`, if the Z80 driver still compiles statically | admitted `guest-asm` (no port I/O or indirect jumps) | Z80 driver code edits are **not** supported |
| Samples | DAC sample data edits | no sample channel | RF5C164 sample banks as disc extent edits |
| Replace a CD-DA track | - | - | `disc-track-replace` |
| Trigger the game's sounds from Luau or C11 | audio API | audio API | audio API |
| Enhanced host audio (your own digital audio played by the host) | **not delivered** | **not delivered** | **not delivered** |

Support levels are the [support matrix](mod-support-matrix.md) and `segarecomp mod inspect --json`.

## Change music or replace an effect

Replace the game's data with typed, expected-value-asserted edits; a mismatched original builds nothing (`E_EDIT_EXPECTED_MISMATCH`, or the disc edit's own digest check).

* Genesis: [original-hardware sound mods](genesis-sound-mods.md#1-original-hardware-sound-mods), including `mod diff-run --audio`, which is Genesis only. Example `platforms/genesis/sdk/examples/sound/data`.
* Master System: [Master System sound](master-system-mods.md#sound); compare `audio.sha256` or use `expect_pcm` in `tests.toml`. Example `platforms/master-system/sdk/examples/sound`.
* Sega CD: [Sega CD sound](mod-projects.md#sega-cd-sound) for CD-DA tracks (`mod convert-audio --format cdda`), PCM sample banks and sound tables.

A change you did not hear in a run is not verified. Choose runs and input that play every sound you changed.

## Trigger sounds from a script or native code

Declare **where** the game takes commands and **what** the values mean, in the platform's writable work RAM:

| Platform | `space` | Widths and byte order | C11 header, features member | `abi.minor` |
| --- | --- | --- | --- | --- |
| Genesis | `m68k.work_ram` | 1, 2, 4; big-endian | `segarecomp_mod_genesis.h`, `SegaGenesisFeatures::audio` | 4 |
| Master System | `z80.work_ram` (offset 0 = `$C000`) | 1, 2; little-endian | `segarecomp_mod_sms.h`, `SegaMasterSystemFeatures::audio` | 6 |
| Sega CD | `main.work_ram` | 1, 2, 4; big-endian | `segarecomp_mod_scd.h`, `SegaCdFeatures::audio` | 6 |

The block below is a **manifest fragment** (Master System spaces), not a complete mod: it shows the audio capabilities, one command mapping and one event mapping. Each audio capability you require needs a mapping of its kind. A complete mod also needs `[mod]`, `[target]` and a `[[source]]`; one that declares `state.mod` (needed for save states and rewind) also needs `[state] schema = 1` and a script or provider that saves its state. Start from a runnable example below.

```toml
[capabilities]
required = ["audio.command.send", "audio.event.read", "state.mod"]

[[audio.mapping]]
id = "sfx"                 # the effect channel; "music" is the music channel
kind = "command"
space = "z80.work_ram"
offset = 32
width = 1

[[audio.mapping.value]]
name = "drum"
value = 4

[[audio.mapping]]
id = "accepted"            # a location your game updates, to observe
kind = "event"
space = "z80.work_ram"
offset = 34
width = 1

[[audio.mapping.value]]
name = "drum"
value = 4
```

The calls are the same everywhere: `sega.audio.play_sfx(name)`, `play_music(name)`, `stop_music()` (the value named `stop` of `music`) and `sega.audio.event(mapping)`; C11 `SegaModAudioApi`. Phases, staging, the one-value mailbox, faults and `state.mod` are described in [the audio API](genesis-sound-mods.md#2-the-audio-api) and apply to all three platforms (Master System and Sega CD have no hook phases). There is no volume call.

**No verified interface, no sound command.** If you cannot show where the game takes commands, declare nothing. A required audio capability without a servable mapping is refused before a program exists (`E_AUDIO_TARGET`), on every platform; an optional one is simply not granted. Never point a mapping at memory you have not verified: the SDK writes what you declare. A game that takes commands only through its sound CPU, chip registers or (Sega CD) the sub processor has no interface this API can serve.

Runnable twins (Luau and C11) on synthetic programs with invented drivers:

| Platform | Example |
| --- | --- |
| Genesis | [`platforms/genesis/sdk/examples/sound`](../../platforms/genesis/sdk/examples/sound/README.md) |
| Master System | [`platforms/master-system/sdk/examples/audio-api`](../../platforms/master-system/sdk/examples/audio-api/README.md) |
| Sega CD | [`platforms/sega-cd/sdk/examples/audio-api`](../../platforms/sega-cd/sdk/examples/audio-api/README.md) |

Limits: one mod per Master System or Sega CD audio program; a mod set cannot use the audio API (`E_SET_AUDIO_UNSUPPORTED`); the launcher installs no Master System or Sega CD mod.

## Trust, licensing and distribution

* Luau scripts run in a restricted environment with only the declared capabilities; it is not a security boundary ([trust policy](../architecture/luau-trust-policy.md)). **Native C11 is trusted code, not a sandbox.**
* A package that carries audio must state its license. Distribute only audio you have the right to distribute.
* Never package or publish commercial ROMs, BIOS or disc images, extracted sound banks, original music, or anything from which they can be reconstructed. Builds made from your own images are derived from them: keep them private.
