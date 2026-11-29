# ADR 0330: Sega CD CD-DA track replacement, and PCM / sound-driver data modifications

- Status: accepted (combined delivery F23: SEG-145-T005 decision, SEG-145-T006 implementation, SEG-145-T007 sound data). Support level: **experimental**.
- Builds on: ADR 0286 (audio modding), 0287 (disc sources, envelope, layout rules), 0328 (disc edits), 0244-0246 (CD-DA reader and timing), 0251 (RF5C164), 0258/0259 (main-side Z80).
- Synthetic evidence only: project-authored discs, test BIOS images and drivers. No console BIOS, commercial disc or commercial audio was used.

## 1. CD-DA mechanism (SEG-145-T005)

Three candidates, inside the ADR 0287 envelope and layout rules.

* **A. Verified delta** over the existing track range (`bps` replacement whose source is the original track).
* **B. Mod-owned replacement audio:** the package carries the new samples of one whole track, which are written over that track's extent.
* **C. Track-override manifest:** the package names an external audio source per track and the runtime reads it instead of the disc extent.

| Criterion | A: delta | B: replacement samples | C: override manifest |
|---|---|---|---|
| Layout preservation | yes | yes (sector count is part of the contract) | the disc is untouched, but the override's length and framing need new rules of their own |
| Determinism | yes | yes: the effective disc is original bytes with one range substituted | depends on a second input outside the disc identity |
| Identity and save states | the existing effective disc identity | the existing effective disc identity | a new composite identity in the build key, the program's disc check and states |
| Package size | for unrelated new audio a delta is as large as the audio | the audio: 2,352 bytes per sector, about 10.1 MB per minute | the audio, wherever it is stored |
| Fit to the size limits | the product's in-memory BPS path covers at most 16 MiB (about 100 s) of a range | the disc caps: 128 MiB per track, 512 MiB per package | no existing cap |
| Copyright-safe distribution | a delta against the user's audio invites "copy" actions against it and is only meaningful as a derivative of that audio | carries only what the author puts in it; needs nothing from the original but its digest | as B |
| CD-DA reader and timing | unchanged | unchanged | **changed**: a second sample source in the runtime reader |

**Decision: B.** It is the only candidate that needs no change to disc identity, the layout rules, the generated program or the CD-DA reader, and it has the simplest size model. A is rejected because it saves nothing for new audio, is limited by the delta path and ties the package to the original recording. C is rejected because it adds a second identity input and a second reader path to obtain what a materialized patched disc already gives.

**No finding for refinement:** B fills the reserved kind without altering identity, layout or envelope rules. The kind uses every minimum envelope field and, as a kind-owned restriction, accepts only `replacement = "inline"`.

## 2. The payload kind `disc-track-replace`, version 1 (SEG-145-T006)

Fields: `target` (0-based CUE FILE index), `track` (required, the track number, which must be in that FILE), `start`, `length`, `original_sha256`, `replacement` (`inline` only). No `iso_file`, `code_cpu` or `load_address`.

* `start` is the byte offset of the track's `INDEX 01` in its FILE and `length` is `sector_count x 2352`: **the whole program area and nothing else**. `INDEX 00` pregap bytes, other tracks and the CUE are never written. A virtual `PREGAP` has no stored bytes.
* **Sample format:** 44,100 Hz, stereo, signed 16-bit little-endian, interleaved left then right: 588 frames in each 2,352-byte sector, exactly the bytes of a BIN audio sector and what the CD-DA reader consumes.
* **Conversion:** `segarecomp mod convert-audio <wav> --out <file> --format cdda` takes a canonical 44.1 kHz stereo 16-bit WAV whose frame count is a multiple of 588 and writes its data chunk unchanged. Nothing is resampled, remixed, padded, trimmed or dithered; the author makes the recording exactly as long as the track (each sector is 1/75 s). The converter accepts at most 600 s (the product's WAV limit); a longer replacement is supplied as raw samples.
* **Timing:** the sector count is unchanged, so every LBA, track boundary, drive state and tick is unchanged. A shorter or longer recording is not representable.
* **Verification order:** disc identity; the track exists in the named FILE and is audio; pregap; length; start; payload size; the original track's SHA-256; all before an output byte exists. The materialized disc then passes the same layout and "nothing else changed" checks as any disc edit (`mod verify-disc`).
* **Classes:** `E_DISC_RANGE` (no such FILE or track in it, wrong start), `E_DISC_DATA_TARGET` (a data track), `E_DISC_PREGAP`, `E_DISC_TRACK_LENGTH`, `E_DISC_PAYLOAD_SIZE`, `E_DISC_ORIGINAL_MISMATCH`, `E_DISC_ORIGINAL_CONTENT` (package level), `E_DISC_OVERLAP` (a track replaced twice), `E_FIELD_VALUE` (a delta, a bad number), `E_FIELD_MISSING` (no license).
* A `disc-extent-edit` still cannot touch audio (`E_DISC_AUDIO_TARGET`). A track replacement writes no track-1 byte, so code eligibility does not apply to it. It can be combined with one runtime part (tested) and with `disc-extent-edit` payloads; no test combines it with a main-M68K patch.
* It is applied by `mod apply --cue` and `mod disc-build`; the Patched program verifies the effective disc and the Vanilla program refuses it.

### Content and distribution

* A package states a `license` (as for any packaged audio). Its trust class is data.
* A payload whose digest equals the declared `original_sha256` is refused by the package reader, in `mod check` and `pack` too (`E_DISC_ORIGINAL_CONTENT`). Those commands have no disc, so this relies on a truthful digest: a package that declares a false one **can be packed with the original track in it**, and is only refused once the disc is read (`E_DISC_ORIGINAL_MISMATCH`), so it can never be applied or built. **This is not a copyright check.** The product cannot know where other samples came from: an original track with one altered sample, or another track of the disc, is not detected. Distributing only audio the author may distribute is the author's responsibility.

### Package representation and size model

The payload is a `stored` ZIP entry of exactly `length` bytes. Package size is about the sum of the replaced tracks (about 10.1 MB per minute). The ADR 0287 caps apply unchanged: 128 MiB per payload (about 12.7 minutes), 512 MiB of disc payloads per package. **Nothing requires the 16 MiB cartridge cap or the 32 MiB cartridge archive cap:** an archive over 32 MiB is legal when every payload is a disc kind (both disc kinds count), and a replacement of 33.9 MB is packed, re-read and applied by the tests. Existing consequences are unchanged: a package above 32 MiB cannot also carry a runtime part or `guest-asm`, and a deflate-compressed package under 32 MiB that expands past 48 MiB is refused (the packer writes the stored form). Building holds the payloads in memory, so a very large package needs memory of the order of a few times its size.

## 3. PCM sample banks and sound-driver data (SEG-145-T007)

No new payload kind, engine or product mechanism: sound data on the disc is edited with `disc-extent-edit` (ADR 0328), by CUE FILE range or ISO9660 file.

* **RF5C164:** a sample bank the program copies from the disc into wave RAM is replaced by editing its disc extent. The author supplies chip-format bytes (sign-magnitude, bit 7 positive, `0xFF` the loop marker); the product does not decode or encode any game's bank format, and `u8-mono` is not this format.
* **Z80 sound data:** a table or command data the program copies from the disc into Z80 RAM is edited the same way; the unchanged generated-native Z80 driver reads it. The ordinary static-first and image-epoch rules apply to the Patched build, which discovers its own Z80 images; an unprovable program is isolated as before, never interpreted.
* **Support level:** PCM data **experimental** (verified against an independent RF5C164 model on a synthetic disc). FM/PSG driver data **experimental and not reference-checked** (SEG-115 open): only that the new data reaches the driver and changes the stream deterministically is claimed.
* **Refusals:** declared Z80 code and Z80 `guest-asm` (`unsupported_code_class:z80`), writes over proven sub-CPU extents, data edits over proven main code and unproven "code" declarations, with the ADR 0328 classes. **Limit, unchanged:** the build holds no Z80 extents, so a plain data edit of bytes that are Z80 driver *code* is not recognized; it is applied as data and is not supported (SEG-148-T013).
* Disc, Word RAM and CD runtime code is not changed by this delivery.

## 4. Evidence

* `tests/mod_disc_cdda_test.py`: package, content-digest and independent identity/layout vectors on a three-FILE disc (virtual `PREGAP`, stored `INDEX 00`) and a single raw BIN; every refusal; the layout vectors through `mod verify-disc`; a 33.9 MB replacement; the conversion; and, on generated-native programs, a changed deterministic CD-DA digest with every other sector identical, an identical run log (frame, tick, LBA), identical ticks, counters, sample counts and report apart from what the samples decide, and mutual disc refusal.
* `tests/mod_disc_sound_test.py`: a bank and a table loaded from the disc; the RF5C164-only artifact equals the independent chip model over the run's register trace and changes with the bank; the Z80 driver reads the edited table; determinism across scheduler partitions; the refusals.
* `tests/mod_package_test.py` (independent package builder): envelope vectors.

## Limits (not claimed)

No CUE or layout change, no `INDEX 00` replacement, no partial-track edit, no resampling or looping tools, no audio-command mapping or Luau audio on Sega CD (SEG-145-T013), no enhanced host audio, no launcher installation, no real BIOS or commercial game.
