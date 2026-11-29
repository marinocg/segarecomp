# Audio modding architecture and verified capability matrix

Status: accepted contract (SEG-145-T001, ADR [0286](../decisions/0286-audio-modding-architecture.md)). **Audio asset and mapping declarations are implemented** (SEG-145-T002, ADR [0288](../decisions/0288-modding-platform-host-implementation.md)); **the Genesis runtime audio API (section 10) and the Genesis original-hardware sound-mod gate are implemented** (SEG-145-T008, SEG-145-T003, ADR [0323](../decisions/0323-genesis-sound-mod-gate-and-audio-api.md)); Sega CD CD-DA track replacement and PCM / sound-data disc edits are implemented, experimentally (section 11, ADR [0330](../decisions/0330-sega-cd-cdda-track-replacement-and-sound-data.md)); host audio and the Master System / Sega CD audio-command integrations are not. It records what already exists so no task re-implements hardware, and fixes the shared vocabulary.
Verified against this tree. Inputs: [gap inventory](modding-platform-gap-inventory.md) section 4, [schema 3](segapatch-schema-3.md), [ABI 2](native-sdk-abi-2.md), [phases](mod-execution-phases.md), [adapters](mod-platform-adapters.md).
Consumers: SEG-145-T002 (audio asset declarations), SEG-145-T008 (audio API), SEG-145-T009 (host-audio spike), SEG-145-T012/T013, SEG-145-T005 (CD-DA decision).

## 1. Two mechanisms

| | Guest-native modification | Enhanced host audio |
|---|---|---|
| What changes | the guest's own music/SFX data, instruments, samples, driver tables and command mappings | mod-authored digital audio played by the host |
| Hardware behavior | original hardware behavior (the console's sound chips run the modified guest data) | not hardware: an extra host output, optionally replacing or mixing |
| Guest effect | yes, through statically valid guest code and data (build-time edits, declared mappings) | **none**: guest determinism is independent of host audio timing |
| Presentation | the normal mixed audio output | explicit presentation (the user sees that enhanced audio is active) |
| Status | the supported path (SEG-145-T003/T004/T006/T007/T008) | optional, gated by the SEG-145-T009 spike; `audio.host.play` is unsupported until GO |

Rules common to both: no commercial audio in any package or repository; the guest never depends on host timing; a mod that fails is disabled ([phases](mod-execution-phases.md) section 6).

## 2. Verified capability matrix (this tree)

Classes: **A** already implemented (no task), **B** achievable via existing guest modification, **C** needs SDK support, **D** needs new platform integration, **U** unsupported or unverified.

| Capability | Genesis | Master System | Sega CD |
|---|---|---|---|
| Sound CPU (generated-native Z80) | **A**: static-first materialization; a self-modifying driver not statically provable is isolated, never interpreted (ADR [0073](../decisions/0073-genesis-build-time-z80-materialization-and-ram-backed-code.md), [0134](../decisions/0134-genesis-z80-structural-code-variants-no-go.md), [0135](../decisions/0135-static-first-z80-mutation-proof-feasibility.md); `tests/genesis_z80_static_first_build_test.py`) | **A**: generated-native Z80 ([ADR 0119](../decisions/0119-seg-057-t002-native-sms-z80-producer-and-experimental-optimized-mode.md), [ADR 0064](../decisions/0064-master-system-execution-architecture.md)) | **A**: main-side Z80 (SEG-114, [ADR 0258](../decisions/0258-seg-114-m18-sega-cd-main-side-z80.md); `tests/sega_cd_main_z80_test.py`); driver epochs and FM/PSG correctness SEG-115 (ADR [0259](../decisions/0259-seg-115-m19-sega-cd-z80-driver-epochs.md)) are **U** until reference-checked |
| FM synthesis | **A**: YM2612 through vendored ymfm ([ADR 0074](../decisions/0074-genesis-ym2612-selection-and-oracle.md); `tests/genesis_audio_ym_test.py`, `tests/genesis_ym2612_device_test.py`) | **U**: the YM2413 FM unit is not modelled (ports `$F0-$F2` absent: [machine contract](master-system-machine-contract.md) sections 5 and 6) | **A** through the Genesis devices; not reference-checked (**U** correctness) |
| PSG | **A**: `tests/genesis_audio_psg_test.py` | **A**: SN76489 at 44.1 kHz (machine contract section 10, [ADR 0070](../decisions/0070-master-system-viewer-audio-and-presentation-reuse.md); `platforms/master-system/headless/sms_audio.c`; `tests/sms_psg_native_test.py`, `tests/sms_psg_differential_test.py`) | **A** through the Genesis devices; not reference-checked |
| DAC / PCM | **A**: `tests/genesis_audio_pcm_test.py` | n/a | **A**: RF5C164 PCM ([ADR 0251](../decisions/0251-seg-107-m11-rf5c164-pcm-audio.md), SEG-107; `tests/sega_cd_pcm_native_test.py`, `tests/sega_cd_pcm_audio_native_test.py`) |
| CD-DA | n/a | n/a | **A**: SEG-104, ADR [0244](../decisions/0244-seg-104-t001-cdda-format-timing-and-authentic-baseline.md)-[0248](../decisions/0248-seg-104-m8-decision-cdda-playback.md); `tests/sega_cd_cdda_native_test.py` |
| Mixer, PCM artifact, delivery | **A**: [ADR 0075](../decisions/0075-genesis-audio-mixer-pcm-artifact-and-viewer-presentation.md); `tests/genesis_audio_mixer_test.py`, `tests/genesis_audio_artifact_test.py` | **A**: viewer audio (ADR 0070) | **A**: CD-DA, PCM and FM/PSG on one guest-time 44.1 kHz timeline |
| Save states / rewind | **A** (SEG-131, [ADR 0278](../decisions/0278-genesis-save-states-persistence-and-rewind.md)) | **A** (SEG-132, [ADR 0279](../decisions/0279-master-system-and-sega-cd-save-states-and-rewind.md)) | **A** (SEG-132; bound to disc and BIOS) |
| Music/SFX/instrument/sample data edits | **B**: ROM data edits (typed edits and BPS, M03 authoring); Z80 driver edits only if statically materializable | **B** once an SMS target exists (SEG-147-T001) | **B**: data-track file/extent edits (PCM banks, driver tables; section 11) and whole CD-DA tracks |
| Triggering sounds from scripts/native code | **A** (SEG-145-T008): declared mappings and the audio API (section 10; `tests/mod_audio_api_test.py`, `tests/genesis_mod_audio_test.cpp`) | **A** (SEG-145-T013, section 10; `tests/mod_audio_platforms_test.py`), experimental | **A** (SEG-145-T013; same test), experimental |
| Platform integration still missing | **D**: none for guest-native; optional host audio (SEG-145-T009/T010) | **D**: none for guest-native | **D**: none for declared work-RAM mappings; disc data edits and CD-DA replacement exist (section 11) |
| Unsupported / unverified | arbitrary driver mutation that is not statically provable | **U**: YM2413 (see section 7), universal drivers | **U**: schema 1/2 representation (16 MiB image cap, 32 MiB archive cap, Genesis-only SDK); FM/PSG correctness until SEG-115 |

Hardware that is marked **A** is never a task. No row marks existing hardware as work to do; the **C** and **D** rows add integration, not devices.

## 3. What is common and what stays console-specific

**Common (the only overlap):** the *declared mapping* (a mod-authored description of an observable memory location or command mailbox, never a game format reader), the *audio asset class* ([schema 3](segapatch-schema-3.md) section 4), the *audio capability names* (section 5) and the *event phases* (section 5).
**Console-specific, never abstracted:** FM/DAC (YM2612) versus PSG versus RF5C164 versus CD-DA; sound driver formats and command protocols; the sound CPU timing; mixer composition on each platform; how a track is stored on a disc. There is no universal tracker, chip abstraction, sound-driver emulator or asset decompiler.

## 4. Audio asset declaration (fixed here for SEG-133-T002 and SEG-135)

An audio asset is an `asset` payload with `asset_class` `audio` ([schema 3](segapatch-schema-3.md) section 4): `audio_format` `wav-pcm-s16le`, `sample_rate` 8000..48000, `channels` 1 or 2, `frames`, optional `loop_start`/`loop_end` within `frames`.
The product validates **declared** format, size and checksum; it never interprets a game's native audio format. Deterministic conversion (SEG-145-T002) maps a declared source asset to the platform's declared target format by a fixed algorithm and records the output digest.
No schema revision is needed for later audio tasks: the class, fields and the `mappings` key exist in schema 3.

## 5. Capability names, mappings and legal phases

| Capability (ABI 2 id) | Meaning | Legal phases | Mutation |
|---|---|---|---|
| `audio.event.read` (13) | read the declared sound events the guest raised (derived from declared `event` mappings over memory the mod may already read) | `frame-end`, `render` | read-only |
| `audio.command.send` (14) | write a declared sound command into the game's declared command mailbox (a declared mapping over a work-RAM space; the write follows [phases](mod-execution-phases.md) section 4) | `frame-begin`, `post-input`, `hook-entry`, `hook-exit`, `frame-end` | mutates guest work RAM (staged) |
| `audio.host.play` (15) | enhanced host audio playback | reserved; unsupported until SEG-145-T009 GO | output only, outside guest time |

**Declared mapping shape** (the content model of the schema 3 `mappings` array; SEG-145-T002 implements the parser). Each element is an object with a token `id` and a `kind`:

* `command`: `{ "id", "kind":"command", "space", "offset", "width" (1|2|4), "commands":[{"name","value"}] }` - the mailbox and the named values `audio.command.send` may write; `space` is a writable space from the [adapter tables](mod-platform-adapters.md); `value` fits `width`.
* `event`: `{ "id", "kind":"event", "space", "offset", "width", "events":[{"name","value"}] }` - the observed location and the values that raise a named event.
* `asset-binding`: `{ "id", "kind":"asset-binding", "asset" (a declared audio asset path), "target" (token naming a declared replacement target) }` - binds an asset to a target defined by the platform task (data edit for SMS/Genesis; CD-DA/PCM kinds for Sega CD).

Unknown kinds, unknown space names, a `command` space that is not mod-writable and values wider than `width` are rejected at `mod check` (`E_FIELD_VALUE`, `E_SPACE_READONLY`). Mappings describe observable locations only; they never decode a game's driver.

## 6. Trust and licensing

Audio assets and mappings are data (trust class BPS-only/data); `audio.command.send` is guest-affecting and requires a script or native payload and the matching approval ([Luau policy](luau-trust-policy.md) section 1). Packages MUST NOT embed commercial audio, discs or BIOS images, and product tests use synthetic generated audio only. Enhanced host audio (if it ever ships) is presented explicitly and never alters guest state.

## 7. Master System YM2413

Original-hardware PSG sound mods are implemented (SEG-145-T004, [ADR 0325](../decisions/0325-master-system-mod-lifecycle-state-presentation-and-psg-sound-mods.md) section 6; [example](../../platforms/master-system/sdk/examples/sound/README.md)), and so are declared audio-command mappings (section 10; [example](../../platforms/master-system/sdk/examples/audio-api/README.md)). The Master System YM2413 FM unit is **unsupported hardware, outside this SDK milestone**: it is not modelled by the runtime (ports `$F0-$F2` do not decode) and no task creates it. A separate capability may be defined if a verified use case appears. Audio mods on the Master System are limited to PSG and Z80 data/driver edits.

## 8. Review against schema 3 and ABI 2

Checked against [segapatch-schema-3.md](segapatch-schema-3.md) and [native-sdk-abi-2.md](native-sdk-abi-2.md) in this delivery: the `audio` asset class and platform-scoped payload table exist in schema 3 section 4; the reserved `mappings` key points here; ABI 2 capabilities 13-15 and their phases equal section 5 above;
the Sega CD CD-DA mechanism is chosen by SEG-145-T005 inside the disc envelope owned by SEG-148-T001 ([sega-cd-mod-sources.md](sega-cd-mod-sources.md)). No clarification beyond the text of those documents is required; no incompatible later schema is needed.

## 9. Implemented declarations (SEG-145-T002, ADR 0288)

The `asset-binding` mapping of section 5 carries these additional **additive** fields (all validated at `mod check`): `use` (required: `music-sequence`, `instrument`, `sfx`, `pcm-sample`, `enhanced-soundtrack`),
`revision` (optional label of a declared source revision; absent = every declared revision; an undeclared label is `E_SOURCE_DIGEST`), `offset` + `length` (optional patch site/range, together), `bank` and `track` (optional integers).
`pcm-sample` and `enhanced-soundtrack` bind an `audio` asset; the other uses bind a `data` asset (an opaque, token-labelled blob). `enhanced-soundtrack` additionally needs `audio.host.play` (required or optional) declared. `command` and `event` mailboxes are checked against the adapter space tables
(`E_SPACE_READONLY`, `E_SPACE_UNKNOWN`, `E_ACCESS_RANGE`, `E_ACCESS_ALIGNMENT`); every value must fit its width. Limits: 128 assets, 8 MiB each, at most 600 s and 8000..48000 Hz per audio asset, 64 mappings; a package with an audio asset states its `license`.
The `audio` asset file must be a canonical 44-byte-header RIFF/WAVE PCM s16le file whose rate, channels and frame count equal the declaration. The one product conversion is the deterministic reference **`u8-mono`** (`segarecomp mod convert-audio`):
frames are averaged across channels with floor division, then `(sample + 32768) >> 8`; the sample rate is unchanged. Genesis and Sega CD adapters provide it; Master System provides none (PSG only), so a `pcm-sample` binding there is `E_CAPABILITY_UNSUPPORTED`.
Platform authoring adapters that produce a game's own formats remain mod-supplied; the product never interprets those formats.

## 10. The audio API (Genesis: SEG-145-T008, ADR 0323; Master System and Sega CD: SEG-145-T013, ADR 0331)

On the Master System and Sega CD the same table applies with their own schedulers (no hook phases) and their own writable work RAM: `z80.work_ram` (widths 1, 2; little-endian) and `main.work_ram` (big-endian); ABI minor 6 appends `audio` to their feature tables. Every `m68k.work_ram` below reads as the platform's writable work RAM. No other space is served, for events either.

| Call (Luau `sega.audio.*` / C11 `SegaModAudioApi`) | Resolves through | Capability | Phases |
|---|---|---|---|
| `play_sfx(name)` | value `name` of the `command` mapping with id `sfx` | `audio.command.send` | `frame-begin`, `post-input`, `hook-entry`, `hook-exit` (C11), `frame-end` |
| `play_music(name)` | value `name` of the `command` mapping with id `music` | same | same |
| `stop_music()` | value `stop` of the mapping `music` | same | same |
| `event(mapping)` / `read_event(mapping, out)` | the first declared name of the `event` mapping whose value the location holds now | `audio.event.read` | `frame-end`, `render` (a copy of the declared locations; an exact-frame `render` observes the previous-onset copy and also needs `frame.work_ram`) |

There is no volume call. A command is a staged write of the declared value into the declared `m68k.work_ram` mailbox (committed with the callback; it enters the replay witness). The SDK knows no sound id, driver or chip.

Refusals before a program exists: `mod check` / `pack` / `build` reject literal names (`E_AUDIO_TARGET`, `E_AUDIO_NAME`), a call without its capability (`E_LUAU_CAPABILITY`) and unknown calls (`E_LUAU_API`); a scheduled program build rejects an audio capability without a servable interface (`E_AUDIO_TARGET`: no `sfx`/`music` command mapping for a required `audio.command.send`, no event mapping for a required `audio.event.read`, a command mapping with another id, a mapping outside `m68k.work_ram`, more than 128 declared values). An optional audio capability without a servable mapping is not granted (and is listed nowhere: build status, artifact, `MOD_LOADED`); its unservable mappings are ignored.
Run-time faults (`E_MOD_FAULT cause=`): `capability`, `phase`, `audio-target` (no mapping for the channel), `audio-name` (not a declared value), `range`, `budget`; the faulted callback commits nothing and only that mod is disabled. C11 and Luau use the same scheduler services.
Command and event mappings are part of the package content digest and the save-state compatibility digest. A guest-affecting mod (`audio.command.send`) needs `state.mod` for save states and rewind.

## 11. Sega CD sound modifications (SEG-145-T006/T007, ADR 0330, experimental)

* **CD-DA:** `disc-track-replace` replaces one whole audio track with exactly as many sectors of mod-owned 44.1 kHz stereo s16le samples; layout, LBAs and playback timing are unchanged and the CD-DA reader is the same. `segarecomp mod convert-audio <wav> --out <file> --format cdda` is the deterministic authoring conversion.
* **PCM:** an RF5C164 sample bank the program loads from the disc is a `disc-extent-edit` of chip-format bytes. No new PCM engine and no game format adapter.
* **Z80 sound data:** tables and command data loaded from the disc are `disc-extent-edit` data edits under the existing static-first and epoch rules. FM/PSG output is not reference-checked (SEG-115 open). Z80 driver **code** edits are not supported (SEG-148-T013); the product cannot recognize such bytes in a plain data edit.
* Authoring: [Sega CD mods](../product/mod-projects.md#sega-cd-sound).
