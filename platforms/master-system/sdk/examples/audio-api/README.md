# Master System audio-API example (synthetic cartridge)

A redistributable example (SEG-145-T013). `fixture_rom.py` writes a **project-authored** cartridge with its own invented PSG driver behind three work-RAM bytes (effect mailbox, music mailbox, last accepted command). `luau/` and `native/` (C11, `abi.minor = 6`) behave identically: button 2 plays the effect "drum", Right plays "chime", frame 24 starts the music "alt", frame 44 stops it, and every change of the accepted command is logged.

```sh
python3 fixture_rom.py /tmp/audio.sms
segarecomp mod check luau
segarecomp mod pack  luau --out /tmp/audio.segapatch          # prints package_identity
segarecomp build --rom /tmp/audio.sms --output /tmp/audio-build --cc "$CC" --runtime-dir <platforms-dir>/master-system --platform master-system \
  --luau-package /tmp/audio.segapatch --luau-identity <package_identity>      # native: --native-package / --native-identity
printf '10 -----2 ------ -\n12 ------ ------ -\n' > /tmp/input.txt
mkdir -p /tmp/audio-run
/tmp/audio-build/game --frames 64 --cycle-budget 20000000 --input /tmp/input.txt --artifacts /tmp/audio-run --mod-ram 32:3   # audio.pcm, audio.sha256
```

Guide: [audio mods](../../../../../docs/product/audio-mods.md). Test: `tests/mod_audio_platforms_test.py`.
