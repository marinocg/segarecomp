# ADR 0358: Sega CD authored widescreen through the Genesis presentation producer

- Status: Accepted (SEG-148-T015). Extends native ABI 2 minor 7 (unreleased; append-only): `SegaCdFeatures::render`, `::frame`, `::vdp`,
  `SegaGenesisRenderApi::view_bound` (both tables) and capability id 18 `frame.word_ram` (Sega CD, experimental, native only). Amends ADR 0329 (the
  Sega CD `render` phase read only main work RAM) and the Sega CD row of ADR 0315/0320 presentation (no VRAM journal on the Sega CD).

## 1. Question

The Sega CD picture is the Genesis VDP, and the Genesis already has one presentation producer, one compositor and one native render API for authored
widescreen (ADR 0309, 0315, 0320). Sega CD mods could not use any of it. The sanitized evidence that drove each addition (Sonic CD, local diagnosis only):

- ordinary stages run from 2M Word RAM owned by the main CPU for the whole stage; the level's 256 x 256 chunk table (at most 64 KiB) lives in that Word
  RAM and is modified during play, so the live copy is authoritative (a disc read would be stale) -> a frame-coherent Word RAM read;
- layout and blocks are in main work RAM (already `frame.work_ram`);
- object art is re-DMA'd to VRAM when the camera crosses sections, during the active display -> a VRAM write journal, otherwise a mid-frame tile change is
  invisible to the producer and nothing could be claimed authored;
- special stages and the title are graphics-ASIC (stamp) output rendered into Word RAM -> such scenes must present natively with a truthful result.

## 2. Decision

1. **One adapter, two bindings.** The Genesis scheduled-mod presentation adapter is extracted unchanged into `platforms/genesis/viewer/mod_render_adapter.hpp`;
   `platforms/sega-cd/mod/scd_mod_render.cpp` binds it to the Sega CD scheduler (phase, grants, fault, epoch, presentation seam). There is no second
   compositor, no universal VDP or CPU abstraction and no Sega CD-specific render API: `SegaCdFeatures` points at the same `SegaGenesisRenderApi`,
   `SegaGenesisFrameView` and helpers (`segarecomp_mod_genesis_vdp.h`).
2. **Exact frame at the Sega CD onset; epoch rule.** A provider that requires `frame.vdp` has its `render` run at the presentation seam of the vertical-blank
   onset that completes the frame (once per presented frame). An ordinary provider's `render` of guest frame N runs at the onset that ends frame N, and its output
   belongs only to the frame presented at that same onset; any other callback (skipped onset, restore, rewind) is never served.
3. **VRAM journal.** While presenting to a target that carries a mod's compatibility table (never for a Vanilla presentation), the Sega CD VDP host opens the
   Genesis `GenesisRasterCapture` journal at line 0 (frame-start VRAM) and lends it to the device host for each access, so the existing
   `genesis_raster_journal_vram` records every VRAM byte (data port, 68K->VDP DMA from any source including Word RAM, fill). The Sega CD unit re-attributes each
   access's bytes to the scan line of their EFFECT on the Sega CD timeline (the data-port FIFO slot; the DMA / fill slot model already used for their end
   ticks) and drops effects at or after the onset (vertical blank: they are in the next line-0 image). VRAM copy stays refused by the Sega CD VDP host.
   An effect is placed on the line on which the byte becomes visible, not when the host's memory changes. What a line-ordered journal cannot represent is never moved to another line and served as history: the
   frame has no journal (counted, `journal_declines`) when a DMA or fill of the vertical blank is still running as line 0 begins (the line-0 image already holds its later bytes), or when an effect falls before
   the end of a DMA or fill already journaled (a data-port write while a fill runs). A word queued behind the data port's FIFO, including a transfer behind it, is the hardware's own order and is kept. Effects
   after the onset are not part of the frame. VRAM copy stays a typed stop, so it has no effect to place.
   Overflow abandons the journal for the frame (`NO_VRAM_JOURNAL`, nothing authored). The native frame keeps rendering from the onset VRAM (byte-identical);
   the extension and the exact-frame view use the frame-start VRAM (`SEGA_GEN_FRAME_VRAM_FRAME_START`) and the line-exact journal. The journal is host-side
   presentation state: never saved or hashed. A restore lands at the barrier that ends a frame's active display, so the first frame presented after a state
   load or rewind has no journal and is reported truthfully as Partial `NO_VRAM_JOURNAL`; every later frame is journaled again. Setting the device host's
   `live_raster` has no other effect on the Sega CD access path (its only other uses are the Genesis scheduler's line capture and frame publication, which the
   Sega CD never calls); the raster line counter it reads is lent for the call and restored.
4. **`frame.word_ram` (id 18).** The provider declares `main.word_ram` read ranges (with `memory.read.main.word_ram`), 1 to 65536 bytes in all
   (`E_WORD_RAM_SNAPSHOT_RANGE` at build and at attach). At every onset, right after `frame-end` (the point of the work-RAM render copy), the scheduler copies
   ONLY those ranges and only the bytes the main CPU owns at that boundary (2M: Word RAM returned to main; 1M: main's bank through main's own view) into a fixed
   64 KiB buffer (no per-frame allocation). A `render` read is served from that copy of the callback's own frame. A byte main did not own then, or a frame without
   a copy (after a restore, before the next onset), returns `SEGA_MOD_E_NOT_OWNER` WITHOUT a fault: the provider declines what it cannot draw. Every other
   violation (range, alignment, width) faults as everywhere; without the grant a `render` Word RAM read keeps its space fault. Observation never advances a CPU,
   changes Word RAM ownership, comm flags, DMA, interrupts or scheduling. **No disc read**: the chunk table is modified during play, so the disc copy is not the
   frame's truth, and reading the disc at run time would add a device surface with its own timing for no gain.
5. **`view_bound(components)` is opt-in; the default is kept.** By the operator's decision a rejected placement or scenery still leaves the HUD and sprites
   (the documented independent behaviour every existing package relies on; the parity gates are unchanged). A provider that laid out its HUD and/or virtual
   sprites for its declared view calls `view_bound(SEGA_GEN_COMPONENT_HUD | SEGA_GEN_COMPONENT_SPRITES)`; whenever the host withdraws that view for the frame
   (another margin, out of range, stale epoch, a decline, unserved scenery including an unanswered cell, Original) the bound components are withdrawn with it.
   Implemented once in the shared adapter, so the Genesis gains it too.
6. **Stamp scenes are refused, not approximated.** Graphics-ASIC output in Word RAM is not VDP state the producer can extend; a provider reading Word RAM the main
   CPU does not own gets `E_NOT_OWNER` and declines (`SEGA_GEN_REASON_UNSUPPORTED_SCENE`): the frame is the native composition, no scenery, HUD, sprite or scene
   token is claimed. The coverage vocabulary (Available / Partial, reasons, `authored`) is the Genesis one, unchanged.
7. **Native only.** Luau Sega CD packages cannot declare `overlay.rgba`, `scenery.words`, `frame.vdp` or `frame.word_ram` (refused, never ignored); a Luau
   binding is later work. The launcher does not present Sega CD mods (later: ADR 0359); the headless `--mod-margin` route and the viewer seam are the proof surface.
8. **Headless observation of a whole run.** `MOD_SUMMARY.present.frames` stays bounded (the first 256 presented frames); `present.totals` aggregates EVERY presented frame: result status,
   authored, served components, declines by reason and by scene token (up to 64 distinct tokens, the rest counted in `scenes_untracked`), journal (frames with active-display writes, total and
   largest byte counts, overflows) and Word RAM copies (owned / with a byte main did not own). `active_vram_writes_total` covers the whole run too. `--mod-present-dir` also streams `present.jsonl`, one
   `frames` object per presented frame; if it cannot be created the run is refused, a later write failure is reported as `"present_record":"failed"`. Frames replayed by a rewind are presented, and
   counted, again. A state load accepts a requested `--capture-onset` (a pure observer) while no capture was taken yet; a capture whose frame began before the loaded barrier without line sampling
   reports `lines_incomplete`. Saving or rewinding with a requested capture stays refused.
9. **What each captured artifact is.** There is one producer and one window; the headless route records the producer's output and does not imitate the window (no second renderer).

   | artifact | what it is | what it is not |
   |---|---|---|
   | `--capture-onset` (`canon_<n>.bin`, `vdp_<n>.bin`, ...) | the guest's own frame and device state: the native picture, sprites included | any presentation |
   | `present_<n>.rgb` | the produced wide surface, `(width + 2 * side) x height`: scenery beside the picture; the picture, without the suppressed sprites when `sprites_suppressed` > 0; the virtual sprites composed over it when `vsprite.status` is composed | the raw scenery on its own when virtual sprites were composed; the overlay or the layers |
   | `hud_<n>.rgba` | the fixed overlay alone (`overlay` = its size, with transparency) | placed or blended on the surface |
   | positioned layers | no headless file (`layers` = how many were submitted) | |
   | `present.jsonl` `sprites_suppressed`, `replacement_withdrawn` | what the PRODUCER did | the window's verdict, which also depends on the view (ADR 0360 rule 5) |
   | viewer captures (`SEGARECOMP_VIEWER_CAPTURE_DIR` / `_FRAMES`, BMP) | the final picture of the real window: side style, overlay, layers, replacement or the game's own sprites, scaling, CRT | a per-component record |

   `tests/mod_scd_viewer_sdl_test.py` holds the two together in the real SDL viewer: in Raw the window equals `present_<n>.rgb` with `hud_<n>.rgba` at the left edge, in Original it equals the
   `--mod-margin 0` picture with the overlay inside it, in both without the replaced game sprite.

## 3. Evidence

Synthetic and project-authored only: `tests/mod_render_parity_test.cpp` (cases `sega_cd`, `journal`, `bound`, `word_ram`: write-then-restore journaled while the
endpoint comparison reports no change, DMA words attributed to the lines the slot model completes them on, a vertical-blank write not journaled, overflow fallback,
native digests equal to an unmodded machine, bound output withdrawn on Sega CD and Genesis, frame-coherent Word RAM values, 1M bank, a stamp-like frame declined
truthfully) and `tests/mod_scd_widescreen_test.py` (the `mod_widescreen` fixture disc: presented pixels, per-frame journal counts, state load and rewind recompute
the restored frames, the SDK example `platforms/sega-cd/sdk/examples/widescreen-native` built and run). No commercial disc, BIOS or derived byte is used.

## 4. Consequences

- Sega CD Graphics and HUD becomes experimental; widescreen presentation stays experimental, now with owning tests.
- The scheduler grows by a fixed 64 KiB copy buffer; a presented modded frame copies 64 KiB of VRAM at line 0 and journals at most 8192 bytes.
- An authored Sega CD package for a real game is separate work; nothing here claims one.
