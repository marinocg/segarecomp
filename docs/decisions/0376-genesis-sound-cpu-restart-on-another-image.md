# ADR 0376: Genesis - an isolated sound CPU starts again when another driver is uploaded

Accepted. Amends section 18 of the [Z80 audio contract](../architecture/genesis-z80-audio-contract.md) and applies the idea of
[ADR 0259](0259-seg-115-m19-sega-cd-z80-driver-epochs.md) (Sega CD) to the Genesis machine with a narrower rule.

## Context

A structural code mismatch isolates the Z80. Contract section 18.4 made that permanent for a run and left re-arming open. The permanent rule silences a
whole game when the mismatch belongs to a program that is about to be replaced. An authorized workload shows the common form: the start-up code
releases the Z80 for a moment over sound RAM that it then clears, the guard isolates the CPU at frame 5, and the real driver, uploaded with a proper
/RESET pulse a moment later, was never looked at. That driver does not modify its own code. On the console the reset simply starts it.

## Decision

1. `GenesisZ80Machine.rearm_on_other_image`, set by `genesis_sound_attach`. At a genuine image epoch an isolated CPU starts again from the architectural
   reset state when the epoch uploads code, its activation signature selects a registered image, and that image has not been isolated in this run.
2. Everything else is as before. The same image again (a self-modifying driver would only fault again), a plain restart and an unregistered image leave
   the CPU isolated, and none of them stops the program. The RAM-backed guard is unchanged. A fault of a native driver replacement stays permanent.
3. A build pass reports an unregistered image uploaded during the isolation, so it is registered and compiled. If the image bound is already spent, the
   pass is repeated without that report and the build stays degraded; it does not fail.
4. The result is `supported` when the confirmed run ends without isolation. `status.json` then records the first recovered fault
   (`z80.sound_recovered_epochs`, `z80.sound_recovered_frame`). When the image isolated first is a verified image of a native replacement
   (ADR 0291, ADR 0318), the replacement is still selected, exactly as for a permanent fault.
5. The images isolated so far travel in the unused upper half of the snapshot's recovery counter. States of a run without a fault keep the same bytes.

## Consequences

Sound that was silent after a start-up mismatch plays. The isolated period itself stays silent. Self-modifying drivers keep their previous outcome.
No byte is interpreted or guessed: only images that the build compiled can run.

## Evidence

`genesis_z80_machine_test` (restart, repeated image, unregistered image, sync cadence), `genesis_z80_materialization_test` (registration, determinism, spent
bound) and the `smc` group of `genesis_z80_build_pipeline_test` (a built program that isolates one driver and plays the next).
