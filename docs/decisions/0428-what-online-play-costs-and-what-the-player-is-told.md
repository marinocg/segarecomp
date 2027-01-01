# ADR 0428 · What online play costs, and what the player is told about it

- Status: accepted
- Date: 2026-12-31
- Amends: ADR 0273 (performance reports), 0427 (online play)

## Context

ADR 0427 worked, but nobody could say what a correction costs, whether a slow computer keeps up, or why a session stutters: the program printed one line at the end. A mod's author learned that a rule was not
repeatable only from a session that ended. And the figures that were there were wrong: the ping held up to a frame of waiting on either side.

## Decision

1. **Online play is measured with the collector that is there.** `sv_perf` gets four spans inside the emulation: saving the machine, loading it, running a frame again, comparing. The runtime report gets an
   optional section `netplay` of counts and times from a fixed list of names. The reader refuses any other name, so no address or code can get into a report.
2. **A rehearsal needs no second player.** `SEGARECOMP_NET_REHEARSE=N` puts every frame back N frames and runs them again. It shows the cost of the worst corrections on this computer, and whether the machine
   comes out the same: a mod that keeps something outside its saved state is found in seconds.
3. **One tool measures both.** `tools/netplay_perf.py` rehearses a built program, plays it against itself over a line with a chosen delay, variation and loss, and compares with an earlier result. It asserts no speed;
   it fails when the machines come apart.
4. **The connection is shown in two forms.** *Simple* is one line in a corner for every player: bars, the ping, and a word when the connection is slow, unstable or silent. *Advanced* has every figure and a graph of the
   corrected frames. Simple is the default, because a player who does not know that the line is slow blames the game. It is there only while two play, and it is a setting like any other.
5. **What is spent without need is not spent.** Each of these was found by measuring:
   - One datagram for each frame, not two: the step sent one, and the timer that repeats inputs while the game waits sent another. The timer now only runs when the game does wait.
   - Inputs leave before the frame is run, not after it.
   - A state is kept only when a correction could need it. When the other player's buttons are already here, none is.
   - The comparison uses a fast 64-bit sum instead of SHA-256. It looks for mistakes, not for an attacker. The state that the other computer sends is still checked with SHA-256.
   - A snapshot asks for its memory once instead of growing step by step (a quarter of the page faults).
   - While the program waits for the next picture it listens to the line every 4 ms, so ping, variation and the estimate of who is ahead are those of the line.
6. **The protocol keeps the number 1.** Each input datagram has a running number and the share of datagrams its sender missed. No release has spoken the earlier form.

## Consequences

- The time of a correction is nearly all in running the frames again; saving, loading and comparing are a few hundredths of a millisecond each. Whoever wants faster corrections has to make the frame faster.
- Loading a state became slightly slower (about 0.02 ms) as saving became faster: the memory allocator hands out fresh pages at another moment. Together it is a gain.
- An unrolled SHA-256 was tried and left out: 8 % faster in large blocks, nothing in the small ones that the sound uses.

## Not done, with what it may be worth

Shares are of all instructions of a run that corrected 8 frames at every frame.

| Idea | Share | Why not now |
|---|---|---|
| Skip the FM output of frames that are run again and never heard | part of 19 % (FM) | the output feeds back into the voices, so it needs care in the sound core |
| Clear the 640-byte control record only when a stop is reported | 3 % | in the innermost loop of every game: a change of its own, with its own proof |
| Hash the sound only when somebody asks for the digest | 4 % | the digest is a part of recordings and saved states |
| Compress the state when a player joins | - | matters for joining on a slow line only |

## Evidence

`sv_rollback_test` (figures on lines with a known delay and loss, one datagram a frame, states spared, the comparison's sum, rehearsals of a machine that keeps to its state and of one that does not),
`sv_net_info_test` (the words, both forms in three window sizes, the setting), `sv_perf_test`, `perf_report_test`, `genesis_netplay_tests`, `netplay_viewer_test` (the tool on built programs, and a mod that is
found out). Figures: [performance-profiling.md](../testing/performance-profiling.md#online-play). All on one Linux computer over a line made by software.
