# ADR 0373: Sega CD mods on the native firmware

- Status: Accepted (SEG-154). Extends ADR 0328, 0329, 0359 (Sega CD mods) and ADR 0366 (native firmware).

## Context

A Sega CD package declares the BIOS it needs, by digest or by profile, and every build and the launcher compared that with a BIOS file. A native-firmware game has no such file, so
`sega-cd build --mod-package`, `mod disc-build` and the launcher refused every mod. Nothing else in the mod layer depends on a BIOS: the scheduler needs a boot ROM shape and frame boundaries, which a
native machine has, and the disc-edit proofs come from the build itself.

## Decision

1. **A package says that it supports the native firmware.** `[bios]` takes an optional `native_firmware = "supported"` beside either requirement form. A class requirement that names the native boot
   profile (`segarecomp_native_us_model1`) also qualifies, for a mod that runs on nothing else. A requirement is never read as "any firmware": the author states what was tested, as for a BIOS.
2. The key is written only when present, so every existing package keeps its bytes and identity. There is one spelling; any other value is `E_FIELD_VALUE`.
3. **One rule**, `check_mod_native_firmware` (beside `check_mod_bios`), is used by `sega-cd build`, `mod apply`, `mod disc-build` and the launcher. It also asks the regional eligibility rule of
   ADR 0366 section 2.13. Every refusal is `E_DISC_BIOS`, with the reason.
4. `--firmware native` takes the place of `--bios` in `mod apply`, `mod disc-build`, `mod disc-diff-run` and `mod test`; both, or neither, is a usage error. `disc-build` also takes
   `--firmware-profile`.
5. The native firmware identity (ABI, implementation version, profile) takes the BIOS digest's place in the variant key. `disc-mod.json` then has `"firmware":"native","firmware_identity"` and no
   `bios_sha256`; `disc-diff-run` refuses a build of the other kind.
6. `mod test` allows 256 frames for a Sega CD scenario (the program's observation limit) instead of the cartridge programs' 64: the native firmware and the drive take about 150 frames to start a
   game.

## Evidence

`mod_scd_native_firmware_test`: a synthetic per-frame game started by the native firmware, with a disc edit and the two gameplay examples (Luau, C11); the frames are derived from the rules; the two
languages agree; determinism, a checkpoint resumed in a fresh process, refusal of another program's state, and every refused combination. `launcher_sega_cd_test` covers the launcher's checks and its build
request. No commercial game has been played with a mod on the native firmware.

## Not covered

Mod sets stay cartridge-only. A package for several regions needs one disc identity each, as before.
