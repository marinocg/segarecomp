# ADR 0417: Genesis runtime fast paths

- Status: Accepted. Extends ADR 0275 and ADR 0276; amends ADR 0072 (when the sound devices are advanced) and ADR 0278 (what the rewind history holds).
- Measurements: `docs/testing/performance-genesis-fast-paths.md`.

## 1. Context

A profile of recompiled Genesis games, with and without mods, showed most of the time outside the translated instructions:

1. Every instruction boundary called the full retirement, which copied results of several hundred bytes, although almost every boundary only advances the clock.
2. Every memory access made the routed call and prepared a stop record, although almost all of them go to work RAM or the cartridge.
3. The picture was put together a pixel at a time, with the priority decision taken for each one.
4. Native code of mods was compiled without optimization and with the undefined-behaviour checks a C compiler adds to a debug build. One use of the C++ filesystem library also linked a slow memory-copy routine into every program with mods.
5. The rewind hashed every snapshot when it was taken. Few are ever read.
6. The sound chips were run about every two PSG ticks.

## 2. Decision

Each short cut answers only where it can prove that the full path would do nothing else. The full path stays in place, is what every other case takes, and is what the tests compare with.

- **Quiet time.** After a full retirement the runtime computes the earliest guest time at which a boundary can do something: the next scanline or the next Z80 synchronization. Until then a retirement advances the clock inline.
  There is no quiet time while an interrupt is requested, the CPU is stopped, or an observer is attached. A device access, a function hook, the host and a restored state end it (`genesis_runtime_unquiet`).
- **Plain memory.** `genesis_direct_read` / `genesis_direct_write` answer aligned accesses to the main work-RAM image and to the cartridge. Everything else, and every access of a program that records its effects or its history, makes the routed call.
- **Entry lookup.** The 68000 table has an index with one bit for each even address. The Z80 tables list runs of consecutive addresses. The exact address table still decides.
- **Picture.** Rows are composed eight pixels at a time in portable C; planes and sprites are mixed by a loop without branches. Colours are kept from row to row and decoded again only where CRAM changed. Frame textures are 32-bit.
- **Mod code.** The build of a game compiles native providers with the program's optimization level, with `-fwrapv -fno-strict-aliasing`, so that code which relied on the unoptimized build keeps its meaning. `mod check` and `mod build` keep their strict, unoptimized compile.
- **Rewind.** A snapshot in the history has no digest. It is sealed when the player goes back to it or when it is written to a slot, and is then the same container byte for byte. Saved states on disk are sealed when written, as before.
- **Sound.** The Z80's synchronization points are noted, and the chips are run once 20,000 master ticks (about 0.4 ms of guest time) are due. `genesis_audio_catch_up` runs them first wherever something reads or changes them. Steady PSG output is delivered as one run.

## 3. Consequences

- Dispatch counts, instruction budgets, guest time, saved-state formats and recordings are unchanged.
- An installed game gets the speed when it is rebuilt (**Update** in the launcher). Until then it runs as before.
- Generated text changes: a retirement is `genesis_runtime_retire_and_continue`, and a plain access is tried before the routed call. Machine code of large programs grows by up to 7 %.
- **Rewind:** damage to a snapshot in memory is no longer found by its digest. The structural checks at restore remain.
- Code that writes `scheduler`, the interrupt record, `sr` or the hooks between two retirements must call `genesis_runtime_unquiet`. Code that reads `GenesisAudio` directly must call `genesis_audio_catch_up`; the accessors of `genesis_sound.h` do.
- `GenesisRuntime` and `GenesisAudio` carry derived fields (`quiet_*`, `due_ticks`, `caught_up_ticks`). They are not state: they are not saved, and a comparison of raw structures must leave them out.

## 4. Evidence

- `genesis_fast_path_test`: 400,000 random accesses, 600,000 instruction boundaries with interrupts and Z80 synchronization, mixer runs and 60,000 sound synchronizations with register traffic, each against the full path.
- `sn76489_tests`, `genesis_vdp_render_frame_tests`, `compiled_entry_table_tests`, `genesis_mod_state_tests`: bulk PSG ticks, whole-picture colours, both lookup shapes, unsealed snapshots.
- Previous and new composer on many thousands of random VDP states (all display modes, raster changes, sprite masks, side columns): no difference. The comparison is not part of the test suite.
- Five commercial games, each with and without a mod, in the original picture, in widescreen, and with Smooth Motion: 39 runs with scripted input. Every texture and every sound sample were the same as before the change. Sessions recorded by the previous build
  replay in the new one with every checkpoint equal. Local, reported as aggregates only.
