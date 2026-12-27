# Saturn (experimental)

A Saturn title is built ahead of time from the player's own disc and BIOS and a byte-free
[recompilation map](../../docs/product/recompilation-map.md) of it, and then runs on this machine: two
generated-native SH-2, the sound CPU, the SCU DSP, VDP1 and VDP2, the sound chip with its effect
processor, the CD block with audio tracks, backup RAM and controllers. The launcher does the whole of it.

Four titles have a map today, in [segarecomp-patches](https://github.com/marinocg/segarecomp-patches/tree/main/maps/saturn):
Magical Night Dreams: Cotton 2 (Japan), whose first stage can be finished and leads into the second,
NiGHTS into Dreams... (USA, Brazil), whose first dream plays from the title screen and whose other stages and ending run
when started directly, Panzer Dragoon (Japan), whose episodes were all entered with its own episode selection, and Sonic 3D Blast (USA),
whose first act plays from the title screen and whose other acts, special stage and ending run when started directly. What is and is not shown is in the
[compatibility ledger](../../docs/product/compatibility-ledger.json). No other title is claimed, and nothing here is
hardware-qualified.

* [Machine design](../../docs/architecture/saturn.md), [SH-2](../../docs/architecture/sh2.md),
  [startup and devices](../../docs/architecture/saturn-startup-and-devices.md) (also the private firmware
  diagnostic, the compiled DSP, and the headless runtime for authored guest programs)
* Decisions: [static compilation](../../docs/decisions/0375-sh2-image-admission.md) and ADR 0384 to 0393, 0395 to 0403

* [Mods](../../docs/product/saturn-mods.md): scripts and native code that read and change memory, controls and the drawing list

## Building a title

```text
segarecomp saturn build --disc game.chd --firmware bios.bin --map game.map.json \
    --output out --runtime-dir <repository or installed runtime> --cc cc
out/program bios.bin 1000000000 out/disc.track --clock-set --backup=game.sav
```

The disc may be a CHD, a CUE sheet or an ISO. The byte-free
[recompilation map](../../docs/product/recompilation-map.md) names the title's code by
offset and digest ([ADR 0384](../../docs/decisions/0384-saturn-recompilation-map.md) to
[0389](../../docs/decisions/0389-saturn-build-command.md)); the build never runs the title
and needs no memory capture. The launcher does all of this for the player
([ADR 0390](../../docs/decisions/0390-saturn-in-the-launcher.md)).

`program FIRMWARE INSTRUCTIONS TRACK` also takes `--inputs=FILE` (one pad mask a field, hex or
`none`, `MASK*N` to repeat), `--shots=PREFIX` with `--shot-every=N` (PPM screenshots),
`--describe`, `--fields=N` (stop there), `--lockstep` (interleave the two SH-2 instruction by instruction) and
`--reference` (the slow scheduler and renderer that `--lockstep` must agree with,
[ADR 0391](../../docs/decisions/0391-saturn-inner-loop-and-line-renderer.md) and
[0395](../../docs/decisions/0395-saturn-second-title.md)). A stop says which part of the machine stopped.

`--wave=FILE` writes the sound of a headless run ([ADR 0392](../../docs/decisions/0392-saturn-sound.md)).

`--save-state=N:FILE` and `--load-state=FILE` keep a whole machine
([ADR 0393](../../docs/decisions/0393-saturn-states-and-cd-audio.md)). Audio tracks are read from `disc.audio`
beside the data track.

Known limit: the sound follows an emulator reference and is not hardware-qualified.
