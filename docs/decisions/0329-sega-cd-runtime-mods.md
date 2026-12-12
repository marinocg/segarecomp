# ADR 0329: Sega CD runtime mods: phases, memory spaces, Luau, mod state and the synthetic example

- Status: accepted (combined delivery F22: SEG-148-T005, SEG-148-T006, SEG-148-T007, SEG-148-T012). Support level: **experimental**.
- Builds on: ADR 0280 (adapters), 0282 (phases), 0283 (ABI 2), 0295 (Luau API), 0299 (mod state), 0279 (Sega CD save states), 0328 (Sega CD disc edits).
- Synthetic evidence only: a project-authored BIOS image and disc. No console BIOS or commercial input was used.

## 1. One Sega CD scheduler at the vertical-blank onset

`platforms/sega-cd/mod/scd_mod_scheduler.c` realizes the phase contract for this machine. It is not a core shared with another platform's scheduler (the four-part gate of mod-platform-adapters.md section 4).

* **Seam.** `ScdMachine` gained three pointers, all NULL without a mod: `frame_hooks` (`start`, `onset`), `pad_intercept` and `mod_state`. `onset` is called when the vertical-blank onset is the next device event, after the deadline test, with both processors stopped strictly before it and none of its events (the input sample included) run. `start` acts once, before the first dispatch after reset.
* **Order at an onset:** frame-end(N), render(N), frame-begin(N+1), [the onset's input sample is applied by the machine's own rule], input(N+1), post-input(N+1). `reset` and the three input-side phases of frame 0 run in `start`. Frame N is the number of onsets processed when it ends. Callbacks take no guest time.
* **Input.** Eight pad bits, ports 1 and 2. The scheduler intercepts only a frame whose input the mod **changed**; the interception holds for exactly that frame, mid-frame scripted transitions included. A mod that leaves the sample alone leaves the machine's own pad timing untouched. The physical pad (recorded, saved) is not modified.
* The phases exist in the BIOS-image profile only (`E_PROFILE_UNSUPPORTED` otherwise). No function hooks (SEG-148-T004 has not run). One mod per program (sets are SEG-141-T008).

## 2. Memory spaces

The space is mandatory on every access; each space needs its own `memory.read.<space>` capability and a declared `[[memory]]` range. Accesses are 1, 2 or 4 bytes, big-endian, 2 and 4 byte accesses even-aligned.

| Space | Access | Ownership rule at the boundary |
|---|---|---|
| `main.work_ram` (64 KiB) | read, **write** | always main's. The only writable space; a committed write is reported to the overlay and dynamic-image registries exactly like a guest write |
| `main.word_ram` (256 KiB) | read | 2M mode: only while RET gives it to main. 1M mode: offsets `0..0x1FFFF` of the bank main sees |
| `sub.prg_ram` (512 KiB) | read | only while main's window is open and the offset lies in the 128 KiB bank it shows |
| `gate.comm` (34 bytes) | read | always. Offset 0 main flag, 1 sub flag, 2..17 command words, 18..33 status words |

A space not owned is `SEGA_MOD_E_NOT_OWNER` (fault cause `owner`). A read is pure: it never synchronises or advances a device. (No device writes main-owned Word RAM in flight: CDC DMA into 2M Word RAM and the graphics ASIC need the sub to own what they write.)

**Amendment to the adapter table.** mod-platform-adapters.md section 3.3 said the Gate Array is not a mod surface. SEG-148-T005's scope asks for read-only communication registers, so exactly the flags and the command/status words are exposed as `gate.comm`; every other Gate Array and CD subsystem register stays closed. `z80.ram` (listed as a limited read in the older table) stays **unsupported**, as on Genesis: no rule for "no conflicting Z80 access" is established. `sub.word_ram`, backup RAM, PCM RAM and VDP memories are not accessible.

## 3. Luau and C11 are one path

A Luau program defines the same `segarecomp_mod_provider` entry a native package exports (`scd_mod_luau.cpp`). The Sega CD API list: `sega.log`, `sega.mem.read` / `write`, `sega.input.get` / `set`, `sega.frame.work_ram` (the render-phase copy), `save` / `load` and the lifecycle callbacks. A space written as a literal is judged at load (`E_LUAU_CAPABILITY` unless its own capability is declared); a computed space name is judged only by the scheduler, which faults the callback. Overlay, sprite, scene and audio names do not exist on `sega-cd` (`E_LUAU_API`). `segarecomp.d.luau` exports `SegaCdSpace` and lists the platform's capabilities. Capabilities raised to `experimental`: `host.log`, `frame.work_ram`, the four reads, `memory.write.main.work_ram`, `input.read`, `input.intercept`, `state.mod`. Everything else stays `unsupported`.

The ABI 2 minor is **not** raised: `SegaCdSpace` gained values at its end, and no earlier host dispatched any Sega CD callback, so no provider can meet an older host that would misread them.

## 4. Mod state in the Sega CD save state

A program with a mod writes one more section, `MODSTATE` (package identity, state schema, compatibility digest of ABI major, granted capabilities, memory spaces, phases, provider version and ranges, then the codec body of at most 64 KiB of mod data), with container flag `0x20`. Without a mod the container is what it was. Viewer slots and rewind use the same codec.

* Order of checks on restore: container integrity; disc and BIOS identity (`E_STATE_WRONG_DISC`: a changed patched disc is another disc); a mod on one side only, or another identity, schema or compatibility digest (`E_STATE_MOD_MISMATCH`); build compatibility; then everything is staged. The mod's own `load` is the only fallible step and runs **before** any guest state is replaced (`E_STATE_MOD_REJECTED`; a mod that cannot take its previous data back either is disabled with cause `state`). Validation never calls `load`.
* A guest-affecting mod (`memory.write.*` or `input.intercept`) without `state.mod` makes the session save-state-unsupported (`E_STATE_UNAVAILABLE`; the viewer shows the reason).
* As on the other platforms (ADR 0299, 0325), a Luau VM fault is sticky: after a Luau mod has faulted, or after its `load` refused its data, loading or rewinding to an earlier state in that session is refused (`E_STATE_MOD_REJECTED`) and the mod stays disabled; a C11 mod disabled by a scheduler-detected fault accepts such a state and runs again.
* **A refused restore changes no guest state**, also while an interception is active. When the mod refuses both the incoming data and its own previous data it is disabled with cause `state`, and the interception in force **stays what the guest reads until the next input boundary**, where every interception ends; a disabled mod starts none. A state captured in between records a disabled mod with that release pending (the only accepted combination of disabled and intercepting) and restores the same way. A fault raised by a callback still releases the interception at once, as before.
* The barrier is strictly before an onset, so no callback of that onset has run in a captured state. `reset` never runs again after a restore.
* Not saved (as before this decision, ADR 0279): process-lifetime counters such as CDC sectors delivered, latched H-interrupt requests and live-input tallies. A resumed run report therefore differs in those counters only.

## 5. Build route and tooling

* `mod disc-build` gives the runtime part to the **Patched** build only (`sega-cd build --mod-package FILE --mod-identity ID`, which requires `--variant-identity`). The fixed-point build passes run without the mod: executable-image discovery and the disc-source evidence that authorizes code patches describe the guest alone. Only the final headless and viewer programs are relinked with the mod layer. A mod write that leads the guest to code the build never admitted ends in the usual typed stop.
* **Inputs are never outputs.** Before it creates, truncates or removes anything, `sega-cd build` (with or without a mod) refuses `E_OUTPUT_IS_INPUT` when the package, BIOS, CUE, a file the CUE names, the input script or the backup RAM is one of the files it writes, or lies inside or is reached through a folder it replaces or writes into, by any spelling, hard link or symbolic link. It writes nothing then, not even `status.json`.
* `sega-cd build --mod-package` is the internal step `disc-build` uses. Called directly it checks only that a package without disc writes meets its declared disc, that one with disc writes is not given the unpatched original, and a `digest` BIOS requirement; it does not prove the edit plan (nor a `class` BIOS requirement).
* A package may carry only native C11 **or** only Luau, beside disc edits and main-M68K `guest-asm`; either may be absent. `mod apply` refuses a package with runtime code (`E_DISC_RUNTIME_PAYLOAD`): it would silently drop it. `mod disc-diff-run` works unchanged.
* `mod install <pkg> --cue <disc.cue> --library <dir>` verifies the disc identity and the whole edit plan against the original disc; code eligibility is proven only by `disc-build`.
* `mod test <dir> --cue --bios --cc --sdk-dir` runs `tests.toml` scenarios on the Patched program: frames, explicit instruction budget, wall-clock timeout, port-1 pad entries, `expect_ram_frames` / `expect_state`; a `checkpoint` must save a verified state and a fresh process that loads it must end in the identical canonical state.
* A mod program's driver options (`--mod-frames`, `--mod-pad`, `--mod-ram`, `--mod-checkpoint`, `--mod-state-save`, `--mod-state-load`, `--mod-rewind`) are in `platforms/sega-cd/mod/scd_mod_host.h`. The pad is sampled at the frame barrier exactly as the live driver samples the host pad.

## Limits

Experimental; synthetic evidence only. The launcher does not install or play Sega CD mods (later: ADR 0359). No overlay, HUD or presentation (SEG-148-T009), no widescreen claim (SEG-148-T010), no hooks (SEG-148-T004/T008), no sub or Z80 patching (SEG-148-T013), no mod sets, no audio. Writes outside main work RAM are not a proven slice. A native provider is trusted code, not a sandbox. The Luau build is exercised in CI on Linux and macOS: the end-to-end suite skips Windows, as the Master System one does (assigned to SEG-144, F26). The SDL3 viewer with a mod is exercised on Linux only, and the on-screen text that explains why states are unavailable is not asserted.

## Evidence

`tests/sega_cd_mod_scheduler_test.cpp` (ownership, rule and refusal vectors, interception, MODSTATE, rewind exactness, on the real machine loop with a synthetic main CPU), `tests/mod_platform_conformance_test.cpp` (the Sega CD rows pass), `tests/sega_cd_build_inputs_test.py` (inputs are never outputs), `tests/mod_scd_viewer_sdl_test.py` (the modded program in the real SDL3 viewer with dummy drivers: save, load in a fresh process, rewind ring, a mod without `state.mod`; CI runs it on Linux), `tests/mod_scd_gameplay_test.py` (workflow, hand-derived gameplay, Luau/C11 parity, a Vanilla report byte-identical to the one recorded at `main@79b88d4`, log-only differential identity, replay, fresh-process restore, rewind, state and fault vectors, refusals, the live driver through a project test host).
