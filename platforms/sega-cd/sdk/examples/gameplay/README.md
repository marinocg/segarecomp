# Sega CD gameplay example (experimental)

A redistributable mod for a project-authored synthetic disc: one verified disc extent edit (the game's movement step, 1 becomes 2) and a Luau script (while C is held the game sees Right and moves at speed 3). `../gameplay-native` is the same behaviour in C11. See [docs/product/sega-cd-mods.md](../../../../../docs/product/sega-cd-mods.md).

```sh
python3 tools/sega_cd_bios_loader_fixture.py build --case mod_game --out /tmp/scd-fixture   # synthetic disc and test BIOS (not a console BIOS)
segarecomp mod test platforms/sega-cd/sdk/examples/gameplay --cue /tmp/scd-fixture/disc/disc.cue --bios /tmp/scd-fixture/bios.bin --cc cc --sdk-dir platforms
```

`disc/step.bin` is the two replacement bytes written for this example. The package contains no disc or BIOS content. `tests/mod_scd_gameplay_test.py` runs the whole workflow.
