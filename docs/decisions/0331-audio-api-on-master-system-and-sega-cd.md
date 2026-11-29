# ADR 0331: the audio API on the Master System and the Sega CD

- Status: accepted (combined delivery F24: SEG-145-T013, SEG-145-T012). Support level: Master System and Sega CD `experimental`.
- Builds on: ADR 0323 (the audio API, Genesis first), 0325 (Master System mods), 0329 (Sega CD mods), 0286 (audio).
- Synthetic evidence only: project-authored cartridges, test BIOS and disc with invented sound drivers. No console BIOS or commercial input; no claim about any commercial game's sound interface.

## Decision 1: the same contract, a resolver per adapter

The calls, capabilities, phases, name rules and fault causes of ADR 0323 are unchanged: `play_sfx`, `play_music`, `stop_music` and the `event` level read, as `sega.audio.*` in Luau and `SegaModAudioApi` in C11.
Each platform's own scheduler resolves the names (no shared scheduler core: mod-platform-adapters.md section 4). A command is that scheduler's ordinary staged write: committed with the callback, counted in the write budget and the replay witness, discarded on a fault. A guest-affecting mod without `state.mod` produces no state.

## Decision 2: space-explicit, writable work RAM only

A mapping is servable only in the platform's one mod-writable space: `m68k.work_ram` (Genesis), `z80.work_ram` (Master System, widths 1 and 2, little-endian), `main.work_ram` (Sega CD, widths 1, 2 and 4, big-endian, 2 and 4 byte offsets even-aligned as the adapter requires for the width). Every runtime row names its space and the scheduler refuses any other (`E_AUDIO_MAPPING`).
This holds for event mappings too. Sega CD Word RAM, sub PRG RAM and `gate.comm` change owner while the game runs, and cartridge RAM is not a command interface: an event or command there is not served. The mailbox is the game's own; a game whose only interface is Z80 RAM, the sub CPU or a chip register needs guest code with a work-RAM mailbox first, where the platform supports such a patch.

No raw audio-bus, PSG, FM, PCM or CD-DA write exists, no volume call and no generic send. Nothing guesses an id or protocol.

## Decision 3: fail closed

A required audio capability without a servable mapping of its kind is refused with `E_AUDIO_TARGET` before a program exists, on every platform. An optional one is not granted and appears nowhere (build status, artifact, `MOD_LOADED`). The attach repeats the checks.

## Decision 4: ABI minor 6

`SegaMasterSystemFeatures` and `SegaCdFeatures` each append `const SegaModAudioApi *audio` (non-NULL exactly when an audio capability was granted). `SEGA_MOD_ABI_MINOR` becomes 6. A source declaring a smaller `abi.minor` does not see the member. This also lifts ADR 0329's note that the minor was not raised for Sega CD: this member is new, so it needs one. Genesis is unchanged (minor 4).

## Consequences

* The capability table lists `audio.command.send` and `audio.event.read` as `experimental` on all three platforms; the conformance row `audio_command_mapping` passes on all three.
* State compatibility digests include the declared rows only when a mod has them; other mods' digests are unchanged.
* Mod sets still refuse the audio API (`E_SET_AUDIO_UNSUPPORTED`). The launcher installs and plays no Master System or Sega CD mod.

## Evidence

`tests/mod_audio_platforms_test.py` (real generated-native programs on both platforms: Luau and C11 identical PCM, write witness, event log and work RAM; replay; save/restore, Sega CD rewind; faults leave Vanilla; fail-closed refusals; packaging determinism for all three platforms' examples), `tests/sms_mod_scheduler_test.cpp` and `tests/sega_cd_mod_scheduler_test.cpp` (resolver rules), `tests/mod_platform_conformance_test.cpp`. Genesis: `tests/mod_audio_api_test.py`.
The Sega CD example drives the PSG from the main processor, so its PCM evidence is the deterministic mixed stream; PSG/FM output on Sega CD is not reference-checked (SEG-115) and only change and determinism are claimed.
