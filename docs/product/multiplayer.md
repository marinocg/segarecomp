# Playing together online

Two players at two computers play one Genesis game. The game does not wait for the other player's buttons: it guesses them, and corrects itself within the same picture when it guessed wrong ("rollback").

Status: **experimental**, Genesis only, two players ([ADR 0427](../decisions/0427-online-play-with-rollback-and-a-picture-for-each-player.md)). Tried between two programs on one Linux computer so far, not over the internet and not on Windows or macOS.

## How to

Both need the same version of Segarecomp, the same game image and the same mods.

1. **The host** opens the game's page, **Settings → Play Online → Host a game**, and starts to play as player 1.
2. **The other player** enters the host's address there and chooses **Join**. They arrive in the middle of the host's game, as player 2, with the controls they use as player 1.

They can join, leave and come back at any time.

From a command line:

```sh
Segarecomp --build game.md --run --host
Segarecomp --build game.md --run --join 192.168.1.20
```

| Option | |
|---|---|
| `--host [port]` | waits for player 2 on this UDP port (41976) |
| `--join <address[:port]>` | joins the game there |
| `--net-code <word>` | only someone who gives the same word can join (up to 32 characters) |
| `--net-delay <frames>` | the host's choice, 0 to 8, default 2: frames between a button and its effect. More delay means fewer corrections on a slow connection |

A built program reads the same from `SEGARECOMP_NET_HOST`, `SEGARECOMP_NET_JOIN`, `SEGARECOMP_NET_CODE` and `SEGARECOMP_NET_DELAY`.

## The connection

The two computers talk to each other directly, without a server. In one home network that simply works. Over the internet the host forwards **UDP port 41976** in the router, or both use a private network (a VPN).
Nothing is encrypted, so play with people you know. The code keeps strangers out; it does not hide the game from someone who can read the traffic.

### How good is it?

While two play, a small line in the top right corner says it. **Video & Display → Connection Info** (`video.net_info`), or **Shift+F3** in the game:

| | |
|---|---|
| **Simple** (default) | three bars and the ping, the time to the other computer and back. *Slow*, *Very slow*, *Unstable* (much gets lost, often a weak Wi-Fi) or *No answer* when something is wrong |
| **Advanced** | every figure, below |
| **Off** | nothing |

| Advanced | |
|---|---|
| Ping, varies by | the time there and back, and how much it changes from one moment to the next |
| Lost in, out | the share of datagrams that did not arrive here, and there. A few are made up for without a trace |
| Guessed ahead | how many frames run before the other player's buttons are known. 8 is the most, then the game waits |
| Corrected | wrong guesses a second, the frames that were run again for them, and the most at once |
| Waited | how much of the time the game stood still for the other player |
| Delay, no guessing from | the delay in use, and the one with which every button would arrive in time on this line. The host sets it with `--net-delay` |
| Out, in | datagrams and bytes a second |
| Player, ahead or behind, compared | who you are, how far apart the two games run, and how often they were found equal |

The graph shows the frames that were corrected in each of the last 120 frames.

Measuring what it costs your computer: [performance profiling](../testing/performance-profiling.md#online-play).

A correction reaches back up to 8 frames. With the usual delay of 2, a connection of about 250 ms there and back stays within that; beyond it the game waits now and then.

## What is different online

- **Six-button controllers** work online. Both computers use the host's **Controller type** for player 1 and player 2; the joined player's own choice rests meanwhile.
- **Rewind, loading a state and the processor speed option are off** while two play (a mod for two players may ask for a faster processor itself, on both computers alike). The host can save as always; the joined computer saves nothing, because the game is the host's.
- The pause menu stops the game for both.
- If the two games are ever not the same, the session ends and says so. The host plays on alone.

## Two pictures

With a mod that draws one for each player, everyone online sees their own, and the other's small in the corner. On one screen the two share the window:

- **One above the other** with widescreen on, so that both are widescreen pictures. In a window of 16:9 each half is as wide as 32:9.
- **Side by side** in the 4:3 picture, and in a window so wide (8:3 and more) that each half is still a widescreen picture.

**Video & Display → Other Player** (`video.other_player`): `0` automatic, `1` small picture, `2` side by side, `3` hidden, `4` one above the other. A picture is never wider than the mod allows.

For authors: [multiplayer mods](multiplayer-mods.md).
