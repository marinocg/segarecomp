# Multiplayer mods

A mod for two players works on one screen and [online](multiplayer.md) alike. Online, both computers run the same game with the same mod, and the game goes back and runs frames again whenever a
button of the other player arrives late. A mod has to do nothing for it, as long as it keeps three rules.

## The rules

1. **Everything that is not in the machine's memory is in `save_state` / `load_state`** (`state.mod`). It is saved every frame. A mod that changes the game without this is refused online.
2. **The game depends on the machine, the controllers and the mod's state only**: no clock, no random numbers of the computer. Take chance from the game's own memory.
3. **`render` only describes.** It runs a different number of times on the two computers. Nothing it changes may be read by another phase.

A mistake shows after a second at most: both computers compare the machine and the mod's state every 60 frames and end the session when they differ. **Find it before, alone**: this runs every frame twice, and a rule that
does not come out the same is counted as `different` at the end:

```sh
SEGARECOMP_NET_REHEARSE=4 ./game
```

`NETPLAY_REHEARSAL {"depth":4,"frames":1647,"frames_again":6576,"different":0,"first_different":0}`

Then try it on one computer, with two copies of the program, or let [`tools/netplay_perf.py`](../testing/performance-profiling.md#online-play) do both and measure the time:

```sh
SEGARECOMP_NET_HOST=0 ./game
SEGARECOMP_NET_JOIN=127.0.0.1 ./game
```

At the end each prints `NETPLAY_SUMMARY {"sessions":1,"frames":...,"rollbacks":...,"end":"..."}`.

Player 2's buttons are `host->input_get(2, &buttons)` in both cases. A mod cannot ask at which computer it runs, only whether two are connected (`players->online()`), which changes at the same frame on both.

## A picture for each player

```toml
[abi]
native = 2
minor = 10

[capabilities]
required = ["frame.vdp", "frame.work_ram", "input.read", "render.players", "state.mod"]
```

```c
players->view(2, 320, 224, pixels, 0);   /* in render: what player 2 sees */
```

`SegaGenesisFeatures::players` points to `SegaModPlayersApi` ([header](../../platforms/sdk/segarecomp_mod_players.h)). A player without a picture sees the game's own, so for a co-op mod it is enough to
draw player 2's. The host arranges the two; the mod is not told how.

Pass `SEGA_MOD_PLAYERS_SECRET` for a picture that only its player may see. It is never shown on a shared screen or to the other player.

[`segarecomp_mod_view.h`](../../platforms/genesis/sdk/segarecomp_mod_view.h) draws with the console's own tiles, sprites and colours into such a picture, and an arrow towards something outside of it.
Example: [`players-native`](../../platforms/genesis/sdk/examples/players-native), a second player for a program made for one.

**Widescreen.** Draw `320 + 2 * side` columns, `side` being the frame view's (`SegaGenesisFrameView::side`). They fill the player's part of the window: all of it, its upper or lower half, or its left
or right one. `side` is what that part needs, so it changes with the player's choice (one above the other in a 16:9 window: as for 32:9) and is 0 where the part is 4:3. In the corner the middle 320 columns are shown. To keep the picture identical where nobody asked for a second one, draw nothing until the second player has pressed a button.

**When the game slows down.** Two players who are apart can be more than the console's processor manages in a frame. `players->processor(140)` in `frame-begin` makes it 140 % as fast until `players->processor(100)`, on both
computers alike; pictures and music keep their time. Ask only while two are in play, and take the decision from the game's memory. Ask for what you have measured to be enough: a game that counts cycles runs early meanwhile.

**The small picture.** `SEGA_MOD_PLAYERS_SMALL` sets what the corner shows for a player instead, at most 320 wide: without the status display that nobody could read at that size, for example.

Limits: 240 lines; 320 columns, or an even width up to 1664 for widescreen; native mods on Genesis; in a mod set the first member with the capability draws. A wrong size, player or flag is a `range` fault, a call outside `render` a `phase` fault.

## What it is good for

- **Co-op where the camera follows one player**: give the other their own camera, and the game a reason not to remove them when they leave the screen.
- **A second player for games made for one**: a partner, a helper that only points and collects, or an enemy that a friend controls.
- **Races**: both play the same level at once in their own picture, with the other as a ghost.
- **Hidden information**: fog of war, hands of cards, secret plays in a sports game, hide and seek. A single television never could.
- **Versus games with wider arenas**: each player's camera stays with them.
