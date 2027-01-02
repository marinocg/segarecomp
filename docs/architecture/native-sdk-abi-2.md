# Native SDK ABI 2

Status: accepted contract (SEG-133-T003, ADR [0283](../decisions/0283-native-sdk-abi-2.md)). **Headers, typed feature tables, negotiation and the multi-file host compile are implemented** (F02, ADR [0288](../decisions/0288-modding-platform-host-implementation.md)); the Genesis phase scheduler and the memory/input/log runtime services are implemented (F08, ADR [0297](../decisions/0297-genesis-mod-phase-scheduler-and-work-ram-services.md): `reset`, `frame-begin`, `input`, `post-input`, `frame-end`, `render`; `width` is in bytes, 1/2/4; ports are 1 and 2); hook dispatch is implemented for the Genesis M68K (F09, ADR [0298](../decisions/0298-genesis-static-function-hooks.md): `hook-entry`/`hook-exit`, the register-view space `SEGA_GEN_SPACE_M68K_HOOK_REGS`, bindings of manifest hook ids to `hook_id`); a Luau mod is linked into a headless built program (F11, ADR 0300); a native ABI 2 provider is linked into headless and played programs through the same scheduler, with a typed render feature (F28, ADR 0305); function hooks of a native provider are linked into those programs (SEG-138-T012, ADR [0308](../decisions/0308-function-hooks-in-built-genesis-programs.md)). The header skeleton below is the contract; the committed headers are `platforms/sdk/segarecomp_mod.h` (core, negotiation), `platforms/genesis/sdk/segarecomp_mod_genesis.h`, `platforms/master-system/sdk/segarecomp_mod_sms.h` and `platforms/sega-cd/sdk/segarecomp_mod_scd.h`. ABI 1 (`platforms/genesis/sdk/segarecomp_genesis_patch.h`) is untouched.
Inputs: [schema 3](segapatch-schema-3.md), [phases](mod-execution-phases.md), [adapters](mod-platform-adapters.md), [gap inventory](modding-platform-gap-inventory.md).
Named consumers: SEG-135-T003 (multi-file C11 packages), SEG-146-T002/T003 (adapter plumbing, typed feature tables), SEG-137-T004 (Luau bindings), SEG-138-T001/T002/T004 (phases, memory, hooks), SEG-145-T001/T008 (audio).

## 1. Model

ABI 2 is a versioned, capability-negotiated provider table that **coexists** with ABI 1. One capability model serves C11 and Luau: a capability name grants the same operation to a native provider (through the host service table) and to a Luau script (through a binding, section 7).
The host never exposes a raw pointer into live guest memory or runtime structures. Memory is accessed through host services that take a named space, an offset and a width; render views are host-owned **copies** valid only for the duration of the call (the ABI 1 model).
**This is not a sandbox.** A native provider is trusted native code compiled into the program ([Luau policy](luau-trust-policy.md) section 1); ABI 2 limits what the *interface* offers.

## 2. Header skeleton (documentation only)

```c
/* segarecomp_mod.h  --  ABI 2 skeleton text; <stdint.h> and <stddef.h> only. */
#define SEGA_MOD_ABI_MAJOR 2U
#define SEGA_MOD_ABI_MINOR 2U             /* append-only; a host with a larger minor accepts a provider requiring a smaller or equal minor */

typedef enum SegaModPlatform { SEGA_MOD_PLATFORM_GENESIS = 1, SEGA_MOD_PLATFORM_MASTER_SYSTEM = 2, SEGA_MOD_PLATFORM_SEGA_CD = 3 } SegaModPlatform;

typedef enum SegaModPhase { SEGA_MOD_PHASE_RESET = 1, SEGA_MOD_PHASE_FRAME_BEGIN, SEGA_MOD_PHASE_INPUT, SEGA_MOD_PHASE_POST_INPUT,
                            SEGA_MOD_PHASE_HOOK_ENTRY, SEGA_MOD_PHASE_HOOK_EXIT, SEGA_MOD_PHASE_FRAME_END, SEGA_MOD_PHASE_RENDER } SegaModPhase;

typedef enum SegaModStatus { SEGA_MOD_OK = 0, SEGA_MOD_E_CAPABILITY = 1, SEGA_MOD_E_SPACE = 2, SEGA_MOD_E_RANGE = 3, SEGA_MOD_E_ALIGNMENT = 4,
                             SEGA_MOD_E_READONLY = 5, SEGA_MOD_E_NOT_OWNER = 6, SEGA_MOD_E_BUDGET = 7, SEGA_MOD_E_PHASE = 8 } SegaModStatus;

/* Host services (the host fills it; `size` is the host's sizeof; a provider reads only fields below `size`; every pointer may be NULL when its capability was not granted). */
typedef struct SegaModHost {
  uint32_t size, abi_major, abi_minor, platform;       /* SegaModPlatform */
  uint64_t granted[2];                                  /* bitset over append-only capability ids (section 4); required capabilities are always set, optional ones only if granted */
  const void *platform_features;                        /* typed per-platform table (section 3); NULL never for a supported platform */
  uint32_t platform_features_size;
  uint32_t phase;                                       /* SegaModPhase of the current callback */
  uint64_t frame;                                       /* guest frame counter, deterministic */
  void (*log)(const char *ascii, uint32_t len);         /* host.log: <= 256 bytes per line, <= 16 lines per callback */
  int (*read)(uint32_t space, uint32_t offset, uint32_t width, uint32_t *value);            /* memory.read.<space> */
  int (*write)(uint32_t space, uint32_t offset, uint32_t width, uint32_t value);            /* memory.write.<space>: staged (phases section 4) */
  int (*input_get)(uint32_t port, uint32_t *buttons);   /* input.read */
  int (*input_set)(uint32_t port, uint32_t buttons);    /* input.intercept (phase `input` only) */
  uint32_t reserved[16];                                /* zero; future append-only fields follow */
} SegaModHost;

typedef struct SegaModProvider {
  uint32_t size, abi_major, required_minor, platform;
  const char *name; uint32_t implementation_version;
  int  (*init)(void *state, const SegaModHost *host);                 /* once, before `reset`; returns 0 on success */
  void (*phase)(void *state, const SegaModHost *host);                /* one entry for every phase the provider declared (host->phase) */
  int  (*hook)(void *state, const SegaModHost *host, uint32_t hook_id); /* hook.function: `hook_id` is the id the host bound to a manifest `hooks` entry (ADR 0298); returns 0 = proceed (before/after, or a declined replacement) or 1 = replaced (replace sites only, with every declared result written); anything else is a fault */
  int  (*save_state)(void *state, uint8_t *out, uint32_t cap, uint32_t *len);   /* state.mod: <= 64 KiB (phases section 6.2) */
  int  (*load_state)(void *state, const uint8_t *in, uint32_t len);
  void *reserved[8];                                                  /* NULL */
} SegaModProvider;

const SegaModProvider *segarecomp_mod_provider(void **state_out);    /* the ABI 2 entry symbol (ABI 1 uses segarecomp_patch_provider) */
```

Platform-typed tables (section 3) and the render views are separate structures reached through `platform_features` and render-phase view structures; none is a union and none is universal.

## 3. Typed per-platform feature tables

The host passes exactly one table, selected by `platform`. A provider built for one platform is rejected on another (`E_ABI_PLATFORM`); there is no universal struct. Space identifiers are **named enumeration constants** of the platform's table (never a numeric literal shared across platforms),
append-only, mirroring [adapter](mod-platform-adapters.md) space names.

| Table | Contents (skeleton) |
|---|---|
| `SegaGenesisFeatures` (Genesis, and the main side of Sega CD reuses its VDP view only) | `SEGA_GEN_SPACE_M68K_WORK_RAM`, `SEGA_GEN_SPACE_M68K_ROM` (read at build; at run time only the manifest-declared ranges, `render` phase, see 3.2), `SEGA_GEN_SPACE_Z80_RAM` (limited read), `SEGA_GEN_SPACE_VDP_*`; sizes (work RAM 65536, VRAM 65536, 24 registers, CRAM 128, VSRAM 80, 224 lines) as ABI 1 |
| `SegaMasterSystemFeatures` | `SEGA_SMS_SPACE_Z80_WORK_RAM` (8 KiB, mirror is one space), `SEGA_SMS_SPACE_Z80_CART_RAM` (read), mapper family (declared), VDP view sizes |
| `SegaCdFeatures` | `SEGA_SCD_SPACE_MAIN_WORK_RAM`, `SEGA_SCD_SPACE_MAIN_WORD_RAM` (read, owner-gated), VDP view as Genesis, disc identity digest (read-only) |
| `SegaSaturnFeatures` (minor 8, section 13) | `SEGA_SATURN_SPACE_HIGH_RAM`, `SEGA_SATURN_SPACE_LOW_RAM` (1 MiB each, read and write), the drawing list, disc identity digest (read-only) |

### 3.1 The typed render feature (SEG-138-T011, SEG-140-T010; ADR 0305 and 0306)

`SegaGenesisFeatures::render` (appended; a provider reads it only when `features->size` covers it) is non-NULL when `overlay.rgba` or `scenery.words` was granted (a scenery-only provider needs `scenery_window`) and points to `SegaGenesisRenderApi`, valid in the `render` phase only. Every overlay/HUD output call (`overlay_layer`, `overlay_target`, `overlay_rect`, `overlay_text`, `virtual_sprites`, and the minor-1 `overlay_bitmap`, `overlay_layer_bitmap`, `overlay_layer_clip`, `overlay_fallback`) additionally requires the `overlay.rgba` grant: without it the call returns `SEGA_MOD_E_CAPABILITY` and faults the callback with cause `capability` (a wrong phase is still `phase`, checked first); `scene`, `scenery_window` (needs `scenery.words`), `view_margin`, `view_left` and `decline` need no overlay grant. Calls: `overlay_layer`, `overlay_target`, `overlay_rect`, `overlay_text` and `scene` (the C counterparts of the Luau `sega.overlay.*` and `sega.scene`, with the same rules: they are one host implementation), and `virtual_sprites(const GenesisVirtualSpriteSet *)`, which submits the frame's virtual sprites as ONE set in the shared transport (`segarecomp_genesis_vsprite.h`), at most once per callback. Every call returns a `SegaModStatus`; a non-zero result is also a fault of the callback (`range`, `budget` or `phase`): its staged output is discarded and only that provider is disabled. The table size and layout of the other fields are unchanged (`virtual_sprites` took the first reserved slot).

`scenery_window(plane, cell_x0, cell_y0, cols, rows, words)` (SEG-140-T011, ADR [0309](../decisions/0309-abi-2-authored-scenery-window.md); the second reserved slot) submits a bounded name-table window of the authored offscreen scenery per VDP plane in unwrapped plane-cell coordinates (at most 128 x 64 cells and 4096 words, up to two windows per plane per callback, ADR 0313). It needs the `scenery.words` capability and, like every render output, is committed only when the callback did not fault and describes exactly one produced frame; a frame is served when at least one plane has a window (a plane with no window uses the generic extension without an authored-answer fault, ADR 0314), and a cell of a plane that has windows but lies outside all of them withdraws that frame's authored-scenery claim (the host presents the generic cell and the coverage report credits no scenery, ADR 0313). `scenery.words` publishes the render feature even without `overlay.rgba`.

`scenery_generic_rows(plane, mask, rows, mask_bytes)` (SEG-152-T007, ABI minor 2, ADR [0320](../decisions/0320-abi-2-exact-frame-presentation-and-parity-contract.md) decision 8 addendum; appended after `decline`; needs `scenery.words`; render phase only) marks produced **screen** rows of one plane as answered by the VDP's own plane as a credited provider word (the ABI 1 `own_plane` lines): bit `r & 7` of byte `r >> 3`, `rows` 1..448, `mask_bytes == (rows + 7) / 8` (at most 56), zero padding bits, one submission per plane per callback, independent of windows; a bad argument is a `range` fault, an ungranted capability `E_CAPABILITY`. Declare `abi.minor = 2` (and `required_minor = 2`, `-DSEGA_MOD_TARGET_ABI_MINOR=2`); the member is absent for a source that declares less (`E_ABI_MINOR_UNDECLARED`), and a minor-1 host refuses the package (`E_ABI_MINOR_TOO_NEW`).

`scenery_row_origin(plane, delta_cells, rows, bytes)` (SEG-152-T017, ABI minor 3, ADR [0320](../decisions/0320-abi-2-exact-frame-presentation-and-parity-contract.md) decision 8 addendum 2; appended after `scenery_generic_rows`; needs `scenery.words`; render phase only) states, per produced **screen** row `r` and plane, by how many whole plane cells the world differs from the plane cell the host looks up: the window lookup uses `floor((x - hscroll) / 8) + delta_cells[r]` (`int16`, signed), so two lines that ask the same plane cell can be answered with different words (a line-dependent world origin, e.g. a 512 px wrapped plane = 64 cells). `rows` is 1..448 and `bytes` must equal `rows * 2` (at most 896); rows >= `rows` have delta 0; the values are copied; one submission per plane per callback; NULL, a bad plane, a wrong `bytes` or `rows` outside 1..448, or a second submission is a range fault. The per-row generic mask keeps precedence on its rows. Committed with the callback and bound to its frame like the windows; a provider that does not call it behaves exactly as before. Declare `abi.minor = 3`.

`SegaGenesisFeatures::audio` (SEG-145-T008, ABI minor 4, ADR [0323](../decisions/0323-genesis-sound-mod-gate-and-audio-api.md); appended after `vdp`) points to the platform-neutral `SegaModAudioApi` of `segarecomp_mod.h` (`play_sfx`, `play_music`, `stop_music`, `read_event`) and is non-NULL exactly when `audio.command.send` or `audio.event.read` was granted. Each call resolves a name through the mappings the package declared ([audio contract](modding-audio-architecture.md) section 10) and returns a `SegaModStatus`, which gains `SEGA_MOD_E_AUDIO_TARGET` (9) and `SEGA_MOD_E_AUDIO_NAME` (10); a non-zero result faults the callback. Declare `abi.minor = 4` (and `required_minor = 4`); the member is absent for a source that declares less (`E_ABI_MINOR_UNDECLARED`), and an older host refuses the package (`E_ABI_MINOR_TOO_NEW`).

`view_margin(&margin)` and `view_left(left_px, margin_px)` (ADR [0315](../decisions/0315-asymmetric-widescreen-viewport.md); the third and fourth reserved slots; render phase only; they need the render table, i.e. either grant) are the asymmetric-viewport seam. `view_margin` writes the per-side margin (source pixels) of the host's most recent extension that is presented: 0 in Original (a verified-HUD package makes the producer run there, but nothing of it is shown), at 4:3, after a failed production and before the first one; it is read from the runtime's own per-frame publication, never cached. `view_left` declares, for the frame the callback describes, that `left_px` of the planned `2 * margin_px` extra columns lie left of the picture and the rest right of it (0 = picture at the left edge of the view, `margin_px` = centred); `margin_px` is the margin the placement and the scenery windows built for it were computed for. The provider supplies a placement, never dimensions: the host validates it against the plan the frame is produced with, serves it only for the frame it was declared for (the same N + 2 epoch as a scenery window; restore, rewind, load and a skipped callback discard it) and only if `margin_px` is the margin that frame is produced with; when it is not, the placement AND the scenery windows of that callback are both withheld (the scenery is the generic extension; HUD and sprite contributions are independent of the view and stay), and the centred layout is presented. A `left_px` above 1344 or a `margin_px` above 672 is a range fault of the callback. A provider that wants its scenery to cover the placed view sizes its windows from `left_px` and the margin it learnt.

### 3.1a Data assets and rumble (minor 7, SEG-153-T085, [ADR 0355](../decisions/0355-native-mod-data-assets-and-gamepad-rumble.md))

`SegaGenesisFeatures::asset(path, &data, &size)` serves the package's own declared `asset` payloads of class `data` by payload path. The build installs them as files beside the
program (`mod-assets/m<i>/<payload path>`; the generated C holds only descriptors: path, file, size, SHA-256); the first request loads and verifies that one file and keeps it until
the program ends; statuses `SEGA_MOD_E_ASSET_UNDECLARED` / `_MISSING` / `_CORRUPT`, `SEGA_MOD_E_BUDGET` (64 MiB of loaded assets per program) and `SEGA_MOD_E_RANGE` (NULL
arguments), never a fault; any phase including `init`, no capability; NULL when the package declares no data asset. `SegaGenesisFeatures::rumble(port, low, high, duration_ms)` (`output.rumble`) requests gamepad
rumble: port 1 or 2, strengths 0..65535, 0..2000 ms (0 stops); staged per port (the latest request of a callback wins), committed with a callback that did
not fault, out-of-range arguments are a range fault. The played program drives the player's pad only while the viewer's Rumble setting is on; the request
never enters guest state, the write witness or a saved state. In a set the members share each port by last writer wins: a stop is forwarded only from the member whose request is the latest (ADR 0356). Both entries need `abi.minor = 7`.

### 3.1b Sega CD presentation, `view_bound` and `frame.word_ram` (minor 7, SEG-148-T015, [ADR 0358](../decisions/0358-sega-cd-authored-widescreen-through-the-genesis-presentation-producer.md))

`SegaCdFeatures` appends `render`, `frame` and `vdp`: the Genesis VDP render API, exact-frame view and helpers (`segarecomp_mod_genesis_vdp.h`, shared by both tables), served by the ONE
presentation adapter (`platforms/genesis/viewer/mod_render_adapter.hpp`) to native providers only. A frame presented to a mod's target is journaled on the Sega CD timeline (every active-display VRAM
byte write at the scan line of its effect: data-port FIFO slot, 68K->VDP DMA from any source including Word RAM, fill; VRAM copy is refused by the Sega CD VDP host), so its view carries
`SEGA_GEN_FRAME_VRAM_FRAME_START` and the producer may claim authored scenery; an overflowing journal, or the first frame after a restore (the restore lands at the barrier that ends that frame's
active display, and the journal is presentation state no snapshot holds), presents without one (`NO_VRAM_JOURNAL`, nothing authored).

`SegaGenesisRenderApi::view_bound(components)` (both tables; appended after `scenery_row_origin`) is OPT-IN atomic staging: the HUD and/or SPRITES output of the callback is declared as laid out for the
callback's view (its `view_left` placement and/or its scenery). Whenever the host withdraws that view for the frame (a placement for another margin or out of range, a stale callback, a declined or unserved
scenery including an unanswered cell, Original) it withdraws the bound components with it. Unbound output keeps the documented independent behaviour, so a provider that never calls it is unchanged.

`SegaGenesisRenderApi::suppress_sprites(entries, count)` (both tables, [ADR 0360](../decisions/0360-presentation-side-suppression-of-the-game-sprites.md); appended after `view_bound`; needs `overlay.rgba`)
names sprite-attribute-table entries of the described frame that are not drawn in the PRESENTED picture (native area and columns beside it), so a package can redraw the game's HUD elsewhere. Sprite line
limits, guest memory, status and the guest's frame artifact are unchanged. The entries and the callback's overlay, layers and virtual sprites are one group: the sprites leave the picture and all of it is delivered, or they stay and none of it
is (ADR 0360 rule 4); the window applies the same rule to what it cannot show whole (rule 5): never a hidden HUD without its replacement, never a HUD twice. Entry numbers 0-79, 1-80 per call, calls accumulate; anything else is a range fault. Luau has no binding.

`SegaGenesisRenderApi::scenery_approximate(plane, mask, rows, mask_bytes)` (both tables, [ADR 0362](../decisions/0362-approximate-scenery-rows-are-presented-and-not-credited.md); appended after
`suppress_sprites`; needs `scenery.words`) marks screen rows of one plane whose answers are approximate (mask layout and faults of `scenery_generic_rows`). The words are presented unchanged; that
plane earns no authored credit on those rows, a frame that shows a marked word is not authored, and the other plane keeps its own credit. It is not a fault or a decline and hides no unanswered cell.

`SegaGenesisRenderApi::scenery_column_scroll(plane, first, vscroll, count)` (both tables, [ADR 0380](../decisions/0380-column-scroll-follows-the-fine-horizontal-scroll.md); appended after `scenery_approximate`;
needs `scenery.words`) names the vertical scroll of the 2-cell column groups VSRAM has no entry for (groups -10 to 29; 0 to 19, H32 0 to 15, stay the VDP's). They are used beside the picture; group -1, the partly
visible column at the picture's left edge, also inside it when the callback left out sprites. One submission per plane per callback; anything out of range is a range fault.

`frame.word_ram` (id 18): in `render`, `host->read(SEGA_SCD_SPACE_MAIN_WORD_RAM, ...)` reads a copy of the declared ranges taken right after the onset's `frame-end` (the point of the work-RAM render copy);
bytes the main CPU did not own then (2M: Word RAM not returned to main; 1M: outside main's bank), or a frame without a copy (after a restore, before the next onset), return `SEGA_MOD_E_NOT_OWNER`
WITHOUT a fault so the provider can decline the frame (`SEGA_GEN_REASON_UNSUPPORTED_SCENE`): graphics-ASIC (stamp) output is never claimed. Without the grant a `render` Word RAM read keeps the space fault.
No device, ownership, flag, DMA, interrupt or schedule is touched; the copy is a fixed 64 KiB scheduler buffer (no per-frame allocation).

### 3.1c The hardware canvas (minor 9, [ADR 0419](../decisions/0419-a-hardware-canvas-for-mods.md))

`SegaGenesisFeatures::canvas` (`const SegaModCanvasApi *`, `segarecomp_mod_canvas.h`, the same for every platform) is non-NULL exactly when `render.canvas` was granted. The provider describes meshes,
textures, options, cameras, light and instances, in `render` only; the viewer draws them on the graphics processor. Everything is checked when it is called (`SEGA_MOD_E_PHASE`, `_BUDGET`, `_RANGE`:
a fault of the callback), a picture belongs to a callback that did not fault, and no call returns anything about the player's display or choices. A headless program records the same and draws nothing. Meshes
and textures are not part of a saved state: `revision_of` is 0 for what the host does not hold. Guide: [canvas mods](../product/canvas-mods.md).

### 3.1d A picture for each player (minor 10, [ADR 0427](../decisions/0427-online-play-with-rollback-and-a-picture-for-each-player.md))

`SegaGenesisFeatures::players` (`const SegaModPlayersApi *`, `segarecomp_mod_players.h`, the same for every platform) is non-NULL exactly when `render.players` was granted. `view(player, width, height, rgba, flags)`
belongs to `render` and is copied (`flags` `SEGA_MOD_PLAYERS_SMALL`: what the small picture in the corner shows instead; an even width above 320 is a widescreen picture); the pictures of a callback that faulted are dropped. `online()` may be asked in any phase and changes between two frames, at the same frame on both computers. While two computers play,
`save_state` runs after every frame and `load_state` whenever a guess was wrong, so both have to be quick.
`processor(percent)` ([ADR 0429](../decisions/0429-a-mod-may-ask-for-a-faster-processor.md)) asks, in the phases of a frame, for a faster main processor while two players' worlds run; it is part of the saved state. `<segarecomp_mod_view.h>` may be included beside the platform header; it holds inline functions only.
Guide: [multiplayer mods](../product/multiplayer-mods.md).

### 3.2 Declared ROM ranges (SEG-152-T018, ADR 0321)

`memory.read.m68k.rom` (capability id 7, the existing memory-read id; no header, struct, enum or minor change) lets a native provider read bytes of the machine's EFFECTIVE cartridge image through `host->read(SEGA_GEN_SPACE_M68K_ROM, offset, width, &value)`.
`offset` is a byte offset into the effective image of the declared revision (never a CPU address, never bank-dependent). Only `[[memory]]` ranges with `space = "m68k.rom"`, `access = "read"` and a named `revision` exist (`E_MEMORY_ACCESS`,
`E_MEMORY_REVISION`, empty `E_MEMORY_RANGE`); the ranges of one revision total at most 32768 bytes (`E_MEMORY_ROM_BUDGET`) and, with the work-RAM ranges, at most 16. The build materialises exactly those bytes from the effective image into the
locally generated program (a range past the image is `E_MEMORY_RANGE` at build); the runtime never holds the image. Reads are legal in `render` only, width 1/2/4 big-endian, even offsets for width 2/4, inside ONE declared range, at most 4096
reads and 8192 bytes per callback. Check order: capability, phase, width, alignment, range, budget (`E_CAPABILITY`, `E_PHASE`, `E_RANGE`, `E_ALIGNMENT`, `E_RANGE`, `E_BUDGET`); every violation faults the callback. `host->write` to the ROM space stays
`E_READONLY`. A host that does not list the capability refuses the package at the reader (`E_CAPABILITY_UNKNOWN`/`E_CAPABILITY_UNSUPPORTED`).

## 4. Capability catalogue

Legality by phase uses the phase names of [mod-execution-phases.md](mod-execution-phases.md). **Mutation**: R read-only, W mutates guest-visible state, O output only (presentation), S host service. **Trust**: every capability requires the package to be at least the class shown
(`native` for a `native-c11` provider; `luau` also available through the Luau binding where the last column names one). Ids are append-only; **id 0 and unlisted ids are reserved**.

| Id | Capability | Phases | Mutation | Trust implication | Platforms | Luau binding |
|---|---|---|---|---|---|---|
| 1 | `host.log` | all | S | none beyond class | G, S, C | `sega.log` |
| 2 | `frame.work_ram` | `render` | R (copy) | none | G, S, C (copy of the platform's work RAM) | `sega.frame.work_ram` |
| 3 | `frame.vdp` | `render` (exact-frame, see section 11) | R (copy) | none; **required-only**: it selects the exact-frame callback timing, so it may not be declared optional (`E_CAPABILITY_INCONSISTENT`) | G, C | `sega.frame.vdp` |
| 4 | `frame.sms_vdp` | `render` | R (copy) | none | S | `sega.frame.sms_vdp` |
| 5 | `scenery.words` | `render` | O | none | G, C, S (Master System: experimental, ADR 0356) | not bound (native only) |
| 6 | `overlay.rgba` | `render` | O | none | G, S, C | `sega.overlay` |
| 7 | `memory.read.<space>` (`memory.read.m68k.rom`: `render` only, section 3.2) | `reset`, `frame-begin`, `input`, `post-input`, `hook-entry`, `hook-exit`, `frame-end` | R | none | per [adapters](mod-platform-adapters.md) | `sega.mem.read` |
| 8 | `memory.write.<space>` (work RAM spaces only) | `frame-begin`, `post-input`, `hook-entry`, `hook-exit`, `frame-end` | W | **changes guest behavior**; affects save-state eligibility (below) | G (`m68k.work_ram`), S (`z80.work_ram`), C (`main.work_ram`) | `sega.mem.write` |
| 9 | `input.read` | `frame-begin`, `input`, `post-input` | R | none | G, S, C | `sega.input.get` |
| 10 | `input.intercept` | `input` | W (input state) | changes what the guest reads | G, S, C | `sega.input.set` |
| 11 | `hook.function` | `hook-entry`, `hook-exit` | W | changes guest control flow; spike-gated | G (after SEG-138-T003), S (after SEG-147-T003), C (after SEG-148-T004) | `sega.hook` (registered by manifest `hooks`, never by script at runtime) |
| 12 | `state.mod` | save-state barrier (`save_state`/`load_state`) | S | required for any guest-affecting native mod to keep states and rewind | G, S, C | `sega.state` (one serializable value) |
| 13 | `audio.event.read` | `frame-end`, `render` | R | none | per [audio contract](modding-audio-architecture.md) | `sega.audio.event` |
| 14 | `audio.command.send` | `frame-begin`, `post-input`, `hook-entry`, `hook-exit`, `frame-end` | W (declared command mailbox in work RAM, a declared mapping) | changes guest behavior | per audio contract | `sega.audio.play_sfx` / `.play_music` / `.stop_music` |
| 15 | `audio.host.play` | reserved | O | reserved | unsupported until SEG-145-T009 GO | none |
| 16 | `present.transform` | `render` | O (palette mapping and picture offset of the presented frame only) | none | S (minor 5, [ADR 0325](../decisions/0325-master-system-mod-lifecycle-state-presentation-and-psg-sound-mods.md)) | `sega.present.color` / `.scroll` |
| 17 | `output.rumble` | any callback phase | O (gamepad rumble requests, presentation only; minor 7, [ADR 0355](../decisions/0355-native-mod-data-assets-and-gamepad-rumble.md)) | none | G | none |
| 18 | `frame.word_ram` | `render` | R (copy of the declared `main.word_ram` read ranges taken at the vertical-blank onset, only bytes the main CPU owned then; minor 7, [ADR 0358](../decisions/0358-sega-cd-authored-widescreen-through-the-genesis-presentation-producer.md)) | none; needs `memory.read.main.word_ram` ranges of 1 to 65536 bytes in all (`E_WORD_RAM_SNAPSHOT_RANGE` at build and attach) | C (native providers only) | not bound |
| 19 | `drawing.read` | `render` | R (the sprites and polygons of the picture; Saturn, minor 8, [ADR 0403](../decisions/0403-saturn-mods-and-the-drawing-list.md)) | none | experimental | `sega.drawing.count`, `.get`, `.find` |
| 20 | `drawing.edit` | `render` | O (hide, move, pin to a window edge or show an image; presentation only, needs `drawing.read`; Saturn, minor 8, [ADR 0403](../decisions/0403-saturn-mods-and-the-drawing-list.md)) | none | experimental | `sega.drawing.hide`, `.move`, `.pin`, `.image` |
| 23 | `render.canvas` | `render` | O (a picture of the mod's own, drawn on the graphics processor in place of the game's; minor 9, [ADR 0419](../decisions/0419-a-hardware-canvas-for-mods.md)) | none; one member of a set draws | G (experimental) | none |
| 25 | `disc.change` | `frame-begin`, `post-input`, `frame-end` | I (which disc of the game is in the drive, and another one in its place: the console is switched off and on after the callback; Saturn, minor 10, [ADR 0433](../decisions/0433-a-saturn-game-on-several-discs.md)) | none | Saturn (experimental) | `sega.disc.*` |

A platform that does not support a capability fails closed ([schema 3](segapatch-schema-3.md) section 6); a capability may be supported at different [support levels](mod-platform-adapters.md) per platform.

**Guest-affecting** = any of ids 8, 10, 11, 14. A native mod with any of them MUST declare `state.mod`, else the build disables save states and rewind for that program with a visible reason (`E_STATE_UNAVAILABLE`); a Luau mod's state is the VM's one serialized value by construction.
ABI 1 providers are read-only (ids 2, 3, 5, 6 only) and unaffected.

## 5. Negotiation

1. The manifest declares `abi.native` = 2, `capabilities` (the required set; absent means empty) and `capabilities_optional` (absent means empty) ([schema 3](segapatch-schema-3.md) section 3).
2. At build, the host checks, in order: package platform equals the target platform; `abi.native` = 2; the provider source compiles against this header with `SEGA_MOD_ABI_MAJOR` 2; the provider's `required_minor` <= host minor; every required capability is supported on the platform; every optional name is known.
3. At load, the host fills `granted` with all required capabilities plus the supported optional ones; the provider must tolerate absent optional capabilities.
4. Struct evolution: the host reads provider fields only below the provider's `size`; a provider reads host fields only below the host's `size`; new fields are appended using the `reserved` slots first; a host never reorders or repurposes a field; a field never changes meaning.
5. A required capability is **never** silently dropped.

### Stable diagnostic classes (negotiation and load, exhaustive)

| Class | Condition | When |
|---|---|---|
| `E_ABI_UNSUPPORTED` | `abi.native` not provided by this release (for example 3, or 0) | build |
| `E_ABI_PLATFORM` | provider/manifest platform differs from the target, or the provider table's `platform` differs | build |
| `E_ABI_MIXED` | the build contains an ABI 1 provider and an ABI 2 provider, or one source exports both entry symbols | build |
| `E_ABI_HEADER_MISMATCH` | the compiled `SEGA_MOD_ABI_MAJOR` differs from the manifest `abi.native` | build |
| `E_ABI_MINOR_TOO_NEW` | `required_minor` is greater than the host minor | build |
| `E_ABI_TABLE_SIZE` | provider `size` smaller than the minimum for its `required_minor`, or non-multiple of pointer alignment | build/load |
| `E_ABI_ENTRY_MISSING` | the ABI 2 entry symbol is absent or returns NULL | build/load |
| `E_CAPABILITY_UNKNOWN` | a declared name is not in the catalogue | build |
| `E_CAPABILITY_UNSUPPORTED` | a required capability is not supported on the platform (or has not passed its gate: `hook.function`, `audio.host.play`) | build |
| `E_CAPABILITY_INCONSISTENT` | declared capabilities and payloads disagree ([schema 3](segapatch-schema-3.md) section 4) | build |
| `E_STATE_UNAVAILABLE` | a guest-affecting native mod without `state.mod` (states and rewind disabled, not a build failure) | build (warning class) |
| `E_MOD_FAULT` (cause `capability`) | a service is called without its capability, outside its phase, or on a space not declared | run (fault: [phases](mod-execution-phases.md) section 6) |

## 6. Coexistence with ABI 1 (compatibility matrix)

ABI 1 is deprecated, not removed ([ADR 0322](../decisions/0322-abi-1-deprecation-and-removal-gate.md), [migration guide](../product/native-abi-migration.md)); everything in this section stays in force.

A package declares exactly one ABI: schema 2 packages are ABI 1; schema 3 `native-c11` packages are ABI 2 (`abi.native` = 2; a schema 3 package declaring 1 is `E_FIELD_VALUE`).

| ABI 1 provider case on a host that supports ABI 1 and 2 | Result |
|---|---|
| Schema 2 native-only package, four read-only capabilities, Genesis | loads and runs through the ABI 1 path **unchanged** (entry `segarecomp_patch_provider`, header `segarecomp_genesis_patch.h`) |
| Schema 2 package with BPS `rom` and `native` | unchanged: image patched first, provider unchanged |
| Schema 2 package naming an unknown capability or another ABI | refused exactly as today |
| ABI 1 provider source exporting the ABI 2 symbol, or an ABI 2 source exporting the ABI 1 symbol | `E_ABI_MIXED` (one entry symbol per source) |
| ABI 1 package and an ABI 2 package in one build (mod set) | `E_ABI_MIXED`: rejected until a later contract explicitly allows it |
| ABI 1 provider on Master System or Sega CD | impossible: schema 2 requires `platform` `genesis` |
| Save state / rewind with an ABI 1 provider | unchanged: ABI 1 is read-only, states restore identically with or without it (Genesis contract section 3.5); the capability probe still reads `GENESIS_NATIVE_COMPAT_ABI` |
| Save state with an ABI 2 provider | allowed only if the program has `state.mod` support or the provider is not guest-affecting; otherwise disabled with `E_STATE_UNAVAILABLE` |

ABI 1 compatibility is a **testable statement**: every schema 2 fixture of `tests/segapatch_native_package_test.py` and the provider build of `tests/genesis_patch_provider_build_test.py` MUST still pass unchanged. They carry the CTest label `abi1-compat`; CI runs the `abi2-parity` suites ahead of them (ADR 0322), and both sets are mandatory.

## 7. Luau binding gate (one capability model)

A Luau VM contains a binding only if its capability is granted; an ungranted binding is **absent** (a call raises `E_MOD_FAULT` cause `capability`). The binding names above are the only host surface ([Luau policy](luau-trust-policy.md) section 5). Values cross the boundary by copy; no binding returns a pointer or userdata that aliases runtime memory.
M04 and M05 MUST NOT define capabilities of their own: a new binding needs a new catalogue id in this document through a new ABI minor.

## 8. Header evolution policy

Append-only: new fields only at the end or in `reserved`; new enum values only at the end; new capability ids only at the end; no removal, no reorder, no change of width or meaning within a major. A change that breaks any rule is ABI 3. Reserved fields are zero/NULL.
A new capability or field increments `SEGA_MOD_ABI_MINOR`. The header is C11 plus `<stdint.h>` and `<stddef.h>` only.
No function exposes a raw runtime pointer; pointers in render views are valid only during the call and are `const`.

## 9. Named later consumers

SEG-135-T003 (build integration, multi-file sources), SEG-146-T002 and T003 (adapter plumbing and typed tables), SEG-137-T004 (bindings), SEG-138-T001/T002 (phases and memory services), SEG-138-T004 (hooks), SEG-145-T008 (audio capabilities 13/14).

## 10. Implementation notes (F02, ADR 0288)

* The core header adds the preprocessor ids `SEGA_MOD_PLATFORM_ID_*`, the capability id constants `SEGA_MOD_CAP_*`, and the host-side `sega_mod_negotiate(provider, host, required)` with `sega_mod_negotiation_class` (the stable class names of the table in section 5 for the load-time classes). Platform feature tables are `SegaGenesisFeatures`, `SegaMasterSystemFeatures` and `SegaCdFeatures` (Master System is served since SEG-147-T004, ADR 0325; Sega CD since SEG-148-T005, ADR [0329](../decisions/0329-sega-cd-runtime-mods.md): `SegaCdSpace` gained `SEGA_SCD_SPACE_SUB_PRG_RAM` and `SEGA_SCD_SPACE_GATE_COMM` at its end, without a new minor because no earlier host dispatched a Sega CD callback; capability name `memory.read.gate.comm` uses the existing id 7).
* Build-time rejection: the host compiles each unit with `-DSEGA_MOD_TARGET_PLATFORM=<id> -DSEGA_MOD_TARGET_ABI_MAJOR=2U`; a platform header for another platform fails with `E_ABI_PLATFORM` in its `#error` text, a mismatched ABI major with `E_ABI_HEADER_MISMATCH`. The include scan reports another platform's header as `E_ABI_PLATFORM` and the ABI 1 header as `E_ABI_MIXED` before compiling.
* Test: `tests/mod_sources_test.py` with the synthetic providers and `negotiate_harness.c` under `tests/fixtures/mod_sdk/`.

## 11. Exact-frame presentation and ABI 1 parity (decided, [ADR 0320](../decisions/0320-abi-2-exact-frame-presentation-and-parity-contract.md); implemented by SEG-152-T003 and T004 (F32: exact-frame render, frame view, helpers, minor 1); T005 to T007 pending)

The ABI 2 host already serves ABI 2 output through the ABI 1 producer; what ABI 2 lacks is the **exact frame**: `render(N)` runs before the raster of the frame it describes exists. The parity matrix is [abi2-abi1-parity.md](abi2-abi1-parity.md). Items marked *Implemented* are in the header and host from SEG-152-T003/T004; the others are decided and not yet available:

* **Exact-frame `render`.** *Implemented (T003).* A provider that **requires** `frame.vdp` has its `render` callback run at the producer seam, once per frame produced for presentation, instead of after the snapshot. `host->frame` is the produced frame; work RAM is the previous-onset copy (the bytes the ABI 1 `prepare` sees); everything it submits is consumed by the same producer invocation (no `N + 2` binding). It cannot also use the predicted `render`. Optional `frame.vdp` is refused; providers that do not require it keep every callback bit-for-bit. *Implemented by SEG-152-T003.*
* **Frame view.** *Implemented (T003).* `SegaGenesisFeatures::frame` (appended): a `const SegaGenesisFrameView *` valid only inside that callback: picture size, planned `side`, requested components, `work_ram` (with `frame.work_ram`), frame-start `vram` (always a host-owned copy; a `flags` bit says whether it is the frame-start state, a frame without a VRAM journal gets the producer's end-of-frame copy marked as such and is not declined) and per-line registers (24 x u16), CRAM (128 B), VSRAM (80 B) for up to 224 lines. VDP spaces stay `SEGA_MOD_E_SPACE`. *T003.*
* **Line semantics (verified, F32).** `line_count` counts the captured raster/field lines (`GENESIS_RASTER_MAX_LINES` = 224), not output pixel rows. In interlace mode 2 the output is 448 rows (`GENESIS_FRAME_MAX_HEIGHT`) and the renderer maps output row `r` to captured line `r / 2`, so `height` = 448 with `line_count` = 224 loses no VDP state; the view therefore deliberately holds 224 line records (a static assertion ties `SEGA_GEN_FRAME_MAX_LINES` to the capture). Verified by `genesis_mod_exact_frame_tests` (`interlace_field_lines`). Recorded limitation (not a disproved behaviour): the project-authored synthetic interlace ROM is rejected by the raster producer, so a 448-high frame is not presented through the real producer in `mod_exact_frame_abi2_test`; there neither ABI 1 nor the exact-frame callback is invoked for the rejected frame.
* **Cost (measured, F32).** The view is three fixed host-owned buffers (work RAM 64 KiB when granted, VRAM 64 KiB, 224 line records of 232 B) and no per-frame allocation. `genesis_mod_exact_frame_cost` reports (`EXACT_FRAME_COST`): about 0.9 us RAM copy, 0.9 us VRAM copy, 0.8 us line copy and under 1 us of callback overhead, about 3 us per produced frame in total, about 0.02 % of a 60 Hz frame budget; it does not grow with the aspect (the 32:9 extension work belongs to the producer, not to the view). The measurement is scheduler-level (the existing `OVERHEAD_EVIDENCE` style), not a full-viewer performance report. The audio comparison in `mod_exact_frame_abi2_test` runs against a silent fixture and is a weak witness.
* **Helpers.** `SegaGenesisFeatures::vdp` (appended, with `frame.vdp`): `read_hscroll`, `read_vscroll`, `vscroll_is_per_column`, `cram_rgb`, the host's own functions (the ABI 1 `GenesisCompatHost` function pointers themselves, not wrappers; NULL without `frame.vdp`). *Implemented (T004).*
* **Bitmap.** *Implemented (T005).* `overlay_bitmap`, `overlay_layer_bitmap`, `overlay_layer_clip`, `overlay_fallback` (appended to `SegaGenesisRenderApi`, minor 1): RGBA8 pixels (byte order R,G,B,A, straight alpha, `stride_bytes >= 4 * w`, rows top to bottom) are **copied** during the call into the staged `luau::Output::overlay` list as a new `OverlayOp::Kind::bitmap` and rasterized by the existing `raster_ops` in submission order together with rect/text; `pack_hud` and `GenesisCompatOverlay` stay the only transport to the one compositor. **Write rule:** rect/text blend (source-over with rounding); a bitmap **replaces** the destination bytes of its clamped rectangle (alpha 0 and its RGB included, as ABI 1 carries raw bytes), later rect/text blend over it with the unchanged rule. Targets: the fixed overlay (128 x 256) and the existing layers keep their constants (`overlay_layer` still rejects 129); `overlay_layer_bitmap` declares layers 1-4 of up to 256 x 256 inside the shared 65536-pixel transport and accepts bitmaps only (rect/text on it is a range fault). `1 <= w,h <=` the target size, an origin that puts the bitmap partly outside is clamped (`overlay_clamped` note, never moved); NULL, a zero size, a short stride or an oversized bitmap is a range fault; at most 8 requests and 393216 submitted bytes per callback (budget fault) and a bitmap does not consume the 64 rect/text requests, so a provider that never calls it has exactly the previous accounting. `overlay_layer_clip` sets `GenesisCompatLayer::has_clip` (inside the layer, last call wins); `overlay_fallback` sets the fixed overlay's `fallback_x/y` (0..65535, last call wins); both are forwarded by `pack_hud` instead of being zeroed. Staged with the callback, committed only when it did not fault, bound to the frame of the callback (exact-frame: consumed in the same producer invocation). Luau `sega.overlay.*` is unchanged.
* **Refusal.** *Implemented (T006).* `decline(components, reason)` (appended, minor 1) is a non-fault call: it withdraws the named `SEGA_GEN_COMPONENT_*` (the very bits of `SegaGenesisFrameView::requested`: HUD 1, SCENERY 2, SPRITES 4) for this frame with a diagnostic reason. Provider-selectable reasons (`SEGA_GEN_REASON_*`, equal to ABI 1's `GenesisCompatReason`): `UNSUPPORTED_SCENE` 2, `BAD_STATE` 3, `BAD_SCROLL` 4, `MISMATCH` 6. Host-originated reasons (`STALE_STATE`, `FAULT`, `OK`), an unknown reason, an empty or unknown component mask are a range fault. Declined components' staged output is discarded (HUD = overlay and layers, SPRITES = the virtual-sprite set, SCENERY = the windows); the other components are served; a frame whose every component is declined carries the reason (the ABI 1 `GenesisCompatDecision.reason`, shown like an ABI 1 decline) and no scene or placement. A second call declares the union and the first reason wins. Nothing carries to another frame.

| Situation | Class | Effect |
|---|---|---|
| `decline(...)` with a valid mask and a provider-selectable reason | **refusal** | declined components generic; mod enabled; next frame served normally |
| no output at all | not served (non-fault) | "nothing to add" |
| a plane without a window | generic (ADR 0314) | not a failure |
| an unanswered cell inside a window plane | generic cell + failed authored claim (ADR 0313) | not a fault |
| invalid range, wrong phase, missing capability, over-budget/malformed bitmap, a host-originated or unknown reason, an empty/unknown mask | **fault** (`E_MOD_FAULT cause=range/phase/capability/budget`) | staged output discarded, mod disabled for the session |

* **Scenery (per-row mask implemented, T007; per-row origin delta, T017).** `scenery_row_origin` (minor 3) answers line-dependent world origins; see section 3.1.
* **Scenery (per-row mask implemented, T007).** `scenery_generic_rows` (minor 2) answers the per-line fallback class; see section 3.1. The window geometry is sufficient (two windows per plane, column-sliced where a plane needs more than one) but one plane coordinate cannot carry two answers: a per-row generic flag is required for the per-line fallback class ([widescreen-scenery-window-sufficiency.md](widescreen-scenery-window-sufficiency.md); SEG-152-T007, decided, not yet specified in the header).
* **Version.** `SEGA_MOD_ABI_MINOR` becomes 1; the manifest `abi` object gains an additive `minor` (default 0): an older product refuses it with `E_FIELD_UNKNOWN`, a newer one with `E_ABI_MINOR_TOO_NEW` when it exceeds its own, and the build compiles with `-DSEGA_MOD_TARGET_ABI_MINOR`, so a source using a member beyond its declared minor fails with a readable `#error`. Older providers are unaffected. *Implemented (T003).* As built: the header hides the minor-1 members (`frame`, `vdp` and the five appended render-API members `overlay_bitmap`, `overlay_layer_bitmap`, `overlay_layer_clip`, `overlay_fallback`, `decline`; they are renamed placeholders of identical size) when the source targets minor 0, so using one fails to compile with a missing-member error (a struct member cannot carry a custom message, so ADR 0320's sketched `#error` is amended, see the ADR). `segarecomp mod build/check` classifies exactly that compile failure as the stable class `E_ABI_MINOR_UNDECLARED` with a message naming `abi.minor`; a minor above the header's is the `#error E_ABI_MINOR_TOO_NEW`. `segarecomp build` refuses a package that requires `frame.vdp` without `abi.minor` 1 (`E_CAPABILITY_INCONSISTENT`). The host scheduler never grants an optional `frame.vdp` (timing cannot change), and the package layer refuses the declaration. The exact-frame callback exists where a producer does: the played (viewer) native program, which also supplies the helper table. A host without that seam (the headless capture) refuses a required `frame.vdp` at attach with `E_CAPABILITY_UNSUPPORTED` (`MOD_REFUSED`), as every host did before `frame.vdp` became grantable: a granted `frame.vdp` always comes with `SegaGenesisFeatures::vdp` non-NULL, never a silently missing service.

## 12. Master System table (minor 5, implemented, ADR 0325; audio minor 6, ADR 0331; authored widescreen minor 7, ADR 0356)

`SegaMasterSystemFeatures` appends `render` (`const SegaSmsRenderApi *`: `overlay_rect`, `overlay_text`, `sprite_pattern`, `sprite_colors`, `sprite_add` under `overlay.rgba`; `palette_color`, `scroll` under
`present.transform`; non-NULL when either was granted) and `vdp` (`const SegaSmsVdpView *`, non-NULL only inside `render` with `frame.sms_vdp`). All requests are presentation only; the header documents the
limits and the composition order. Guest memory: `host->read` / `write` with `SegaSmsSpace`, width 1 or 2, little-endian, no alignment rule (`z80.work_ram` read/write, `z80.cart_ram` read only, declared
ranges; `render` reads the `frame.work_ram` copy). ABI minor 7 (ADR 0357) adds `SEGA_SMS_SPACE_Z80_ROM` under `memory.read.z80.rom`: byte offsets into the revision's effective image, `render` only,
inside one declared `z80.rom` range (at most 32 KiB declared per revision, `SEGA_SMS_ROM_READS_MAX` reads and `SEGA_SMS_ROM_READ_BYTES_MAX` bytes per callback). Luau reaches the same table and services.

ABI minor **6** (SEG-145-T013, ADR [0331](../decisions/0331-audio-api-on-master-system-and-sega-cd.md)) appends `audio` (`const SegaModAudioApi *`, non-NULL exactly when `audio.command.send` or `audio.event.read` was granted) to `SegaMasterSystemFeatures` and to the Sega CD table `SegaCdFeatures`. Declare `abi.minor = 6` and `required_minor = 6`; the member is absent for a source that declares less (`E_ABI_MINOR_UNDECLARED`).

Minor 7 is shared with the Genesis data assets and rumble of section 3.1a (ADR 0355) and is unreleased: both are append-only to different platform tables, see ADR 0356 decision 2. ABI minor **7** (SEG-147-T013, ADR [0356](../decisions/0356-master-system-authored-widescreen.md)) appends `widescreen` (`const SegaSmsWidescreenApi *`, non-NULL when `overlay.rgba` or `scenery.words` was granted: `scenery_window`, `scenery_pattern` (`scenery.words`), `vsprite_add`, `overlay_layer`, `overlay_bitmap` (`overlay.rgba`), `view_margin`, `view_left`, `decline`, `scene` (either); render phase only, otherwise a `phase` fault) and `frame` (`const SegaSmsFrameView *`, the exact-frame raster view: per-line scroll, flags and CRAM, VRAM at the last active line, `SEGA_SMS_FRAME_VRAM_STABLE` / `SEGA_SMS_FRAME_REGISTERS_STABLE`, `vram_units` (the 32-byte units written during the display), `sequence`; non-NULL only inside `render` with `frame.sms_vdp` and a journaled frame) to `SegaMasterSystemFeatures`. `scenery.words` is `experimental` on the Master System. Declare `abi.minor = 7` and `required_minor = 7`; the members are absent for a source that declares less (`E_ABI_MINOR_UNDECLARED`). Luau has no binding for this table.

## 13. Saturn table (minor 8, implemented, [ADR 0403](../decisions/0403-saturn-mods-and-the-drawing-list.md))

`platforms/saturn/sdk/segarecomp_mod_saturn.h`, platform id 4. Callbacks run where a field starts, with both SH-2 stopped between instructions; there are no hooks. Guest memory: `host->read` / `write` with
`SegaSaturnSpace`, width 1, 2 or 4, big-endian, even-aligned, in declared ranges; a write also reaches the lines the processors hold in their caches. Pads: ports 1 and 2, 13 bits
(`SEGA_SATURN_BUTTON_*`). `drawing` (`const SegaSaturnDrawingApi *`) is non-NULL exactly when `drawing.read` was granted; its calls are legal only inside `render`, and its edits need `drawing.edit` and
change what the hardware renderer shows, never the guest. A native package that writes memory or intercepts the pads without `state.mod` is refused (`E_STATE_UNAVAILABLE`).
