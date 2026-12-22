# ADR 0385 · Saturn save states, rewind, reset and CD audio

- Status: accepted
- Date: 2026-12-22
- Context: ADR 0278, 0279 (shared states and rewind), 0381–0384.

## Save states

1. **A state is the machine's own structures between two fields**, packed. It is taken where a run yields at a new
   field, when no access, slot or scheduler decision is open. Continuing from it ends in the same machine as never
   having stopped, in the fast or the reference scheduler.
2. **Links are not saved.** Pointers, callbacks, media, code and host choices are cleared before packing and taken
   from the running machine when a state is loaded. Two consoles at different addresses in one state give the same bytes.
3. **A state belongs to one program and one runtime layout.** It carries a digest of the disc, the firmware and the
   program's image table, and the size of every structure. Anything else is refused as made by another build. States are
   therefore not kept across a change of the map or of the runtime; the game's own saves are.
4. **Loading decides before it changes anything.** The state is unpacked aside, its checksum and every value used
   as an index or length are checked, and only then does it replace the machine.
5. **The packing is a plain byte-oriented LZ**, quick enough to run during play: about 6 ms for a 2.5 MB state
   of one title. Rewind keeps one moment a second within the shared 96 MB, some 35 to 40 seconds.
6. **Reset is power-on**: the state taken before the first field, with the backup RAM and settings of now.
7. A replayed run (`--inputs`) has neither slots nor rewind. Headless runs have `--save-state=N:FILE` and `--load-state=FILE`.

Slots are in `states/` beside the game's backup RAM.

## CD audio

1. The build stores the audio tracks beside the data track as `disc.audio`: one header frame with the track table, then
   little-endian frames. They come from a CHD (which keeps them big-endian) or a CUE sheet. A disc whose later tracks
   are not all audio is built without them, and the log says so. The disc's identity stays the data track's digest.
2. The table of contents now lists the real tracks. Play accepts a frame address, a track or "where it is", an end by
   count or track, and the repeat count of the play mode. An index other than a track's start is taken as its start.
3. Samples enter at the sound chip's two external inputs, so the program's levels for voices 16 and 17 and its
   effect program apply. The first frame waits half a frame so that the next is always in time.

These follow the Mednafen reference and public documentation and are **not hardware-qualified**. Fast forward
and reverse, subcode beyond Q and multi-session discs are not modelled.
