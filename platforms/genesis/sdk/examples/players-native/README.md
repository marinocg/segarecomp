# Players example, native (Genesis, synthetic)

A second player for a program made for one, through [`render.players`](../../../../../docs/product/multiplayer-mods.md) (ABI 2 minor 10, [ADR 0427](../../../../../docs/decisions/0427-online-play-with-rollback-and-a-picture-for-each-player.md)).
The fixture program of [`../gameplay`](../gameplay) reads one controller; the mod reads the second one, moves a partner and lets both collect into the same score.

* Player 2's picture is the world around player 2, drawn with the game's own patterns (`segarecomp_mod_view.h`), with an arrow towards player 1 when that one is out of sight.
* On one computer the two pictures stand side by side. Online each player has their own in the whole window and the other's small in the corner. **Video & Display → Other Player** changes it.
* The partner is the mod's whole state, and `provider_save` / `provider_load` carry all of it: that is what makes the mod work online.

```sh
python3 ../gameplay/fixture_rom.py fixture.rom
segarecomp mod pack . --out players-example-native.segapatch
```

`tests/netplay_viewer_test.py` plays it in two programs that are connected to each other.
