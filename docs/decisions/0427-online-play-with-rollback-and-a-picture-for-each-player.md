# ADR 0427 · Online play with rollback, and a picture for each player

- Status: accepted
- Date: 2026-12-31
- Amends: ADR 0299 (saved mod state), 0320 (exact-frame presentation), 0358 (the shared mod header)

## Context

Two people could play a Genesis game on one screen only. A machine that is translated ahead of time runs a frame in a small part of its time and can be saved whole, mod included, which is what rollback
needs. Mods should gain by it too: two players at two computers can see two different pictures, which one television never could show.

## Decision

1. **Two computers run the same machine.** Only controllers travel. Each side runs the next frame with what the other player held last, and when that was wrong, loads the state from before that frame and
   runs again to where it was. At most 8 frames are run on a guess; then the game waits.
2. **The session knows no console.** `sv_rollback.c` holds the protocol, the prediction and the timing, and reaches the machine (save, load, run a frame) and the line (send, receive, clock) through two
   tables of functions. `sv_net.c` is one line: a UDP socket. `genesis_netplay.h` is one machine. A second console needs its own adapter and nothing else.
3. **The host's game is the game.** It plays from the start; whoever joins, at any time, receives the whole machine and goes on from there. There is no lobby and no common start. The other player
   may leave and come back.
4. **A frame that is run again leaves no trace.** It is not shown, not heard, not logged, and gives no rumble. A state kept in memory is not hashed when it is loaded back; one from the other computer is
   checked like a file.
5. **The same game, or none.** The two sides compare a digest of the image, the installed mods, the program and the machine's settings before a state is sent. Every 60 frames both compare the machine
   itself. When it differs, the session ends with a message, because playing on would be two games.
6. **What would make the two differ is off while two play**: rewinding, loading a state, the processor speed option, recording. The host can still save. The joined computer writes nothing of the game.
7. **The held buttons are part of what is rolled back**, though a save state leaves them out: the guest reads them until the next frame begins.
   The kind of pad in each port (ADR 0426) is a player's setting too, so it travels the same way: while two play, both computers have the host's pads, with X, Y, Z and Mode.
8. **The host sets the delay** (2 frames unless told otherwise, 0 to 8): with it, most buttons arrive before they act. The side that is further ahead lets its pictures last a little longer, so both stay together.
9. **A mod works online if its state can be saved** (`state.mod`), or if it does not change the game. Any other is refused before the game starts. It cannot find out at which computer it runs: `online()` changes
   at the same frame on both.
10. **`render.players`** (id 24, ABI 2 minor 10, native, Genesis, experimental) takes a picture for player 1 and for player 2 from the `render` callback: up to 320 x 240 pixels, or wider for
    widescreen, where the middle 320 columns are the picture and the rest lies beside it; optionally one more for the small place in the corner. The host arranges them: online
    the player's own in the window and the other's small in the corner. On one screen they share it: one above the other with widescreen on, unless the window is so wide (8:3) that two of its
    halves side by side are widescreen pictures themselves; side by side otherwise; or as the player chooses. The game is asked for the margins that the part of the window needs, for both players. A picture marked *secret* is shown to its player only, never on a shared screen.
11. **How often a picture is made is not state.** The two computers present a different number of frames. The scheduler's count of callbacks, which is saved, no longer counts exact-frame renders; the report still does.
12. **Every datagram is hostile until checked.** Lengths, ranges and the session's random token are checked, a wrong one is dropped without an answer, the state is bounded to 4 MiB, and an optional code keeps strangers out.

## Consequences

- There is no server, so nobody has to run one; the host must be reachable: the same network, a VPN, or a forwarded UDP port. Nothing is encrypted. The code is compared, not a protection against someone who can read the traffic.
- A `render` callback must not keep anything that a rule of the game uses. It was good advice before; online it is a rule, and the comparison finds a mod that breaks it.
- Two players only, and Genesis only. More players need a protocol with more than one line.
- Smooth Motion makes no pictures between two frames of a player's picture that a mod drew.

## Evidence

`sv_rollback_test` (a small machine on a line with delay, jitter, loss and copies; clocks that differ; leaving and coming back; refusals; a machine that differs; random datagrams; real sockets),
`genesis_netplay_tests` (two whole Genesis machines, with and without a mod that has state: equal byte for byte), `netplay_viewer_test` (two built programs over loopback, with and without the SDK's
players example; the pictures of both players in every arrangement), `launcher_session_test` (the options and the card of the launcher). All of it ran on one Linux computer: neither a real connection
between two places nor Windows or macOS has been tried.
