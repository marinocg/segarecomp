# Saturn

The [SH-2 foundation](../../docs/architecture/sh2.md) supports a bounded synthetic
native fixture. The [machine design](../../docs/architecture/saturn.md) starts
with a synthetic post-BIOS profile. The headless runtime runs authored guest programs.
BIOS boot and general game compatibility remain unqualified. The [compilation decision](../../docs/decisions/0375-sh2-image-admission.md)
records the measured scope of static compilation.

See [startup and devices](../../docs/architecture/saturn-startup-and-devices.md)
for the private firmware diagnostic, compiled DSP, controller guest and SDL3 replay.
## Building a title

```text
segarecomp saturn build --disc game.chd --firmware bios.bin --map game.map.json \
    --output out --runtime-dir <repository or installed runtime> --cc cc
out/program bios.bin 1000000000 out/disc.track --clock-set --backup=game.sav
```

The disc may be a CHD, a CUE sheet or an ISO. The byte-free
[recompilation map](../../docs/product/recompilation-map.md) names the title's code by
offset and digest ([ADR 0376](../../docs/decisions/0376-saturn-recompilation-map.md) to
[0381](../../docs/decisions/0381-saturn-build-command.md)); the build never runs the title
and needs no memory capture. The launcher does all of this for the player
([ADR 0382](../../docs/decisions/0382-saturn-in-the-launcher.md)).

`program FIRMWARE INSTRUCTIONS TRACK` also takes `--inputs=FILE` (one pad mask a field, hex or
`none`, `MASK*N` to repeat), `--shots=PREFIX` with `--shot-every=N` (PPM screenshots) and
`--describe`, `--fields=N` (stop there) and `--reference` (the slow scheduler and renderer the
fast ones must agree with, [ADR 0383](../../docs/decisions/0383-saturn-inner-loop-and-line-renderer.md)). A stop says which part of the machine stopped.

`--wave=FILE` writes the sound of a headless run ([ADR 0384](../../docs/decisions/0384-saturn-sound.md)).

`--save-state=N:FILE` and `--load-state=FILE` keep a whole machine
([ADR 0385](../../docs/decisions/0385-saturn-states-and-cd-audio.md)). Audio tracks are read from `disc.audio`
beside the data track.

Known limit: the sound follows an emulator reference and is not hardware-qualified.
