#ifndef SEGARECOMP_GENESIS_FRAME_EXTENSION_H
#define SEGARECOMP_GENESIS_FRAME_EXTENSION_H

/*
 * SEG-118 (ADR 0262): the presentation-only extended-surface contract between the live-frame producer and a viewer.
 *
 * An adapter (the Genesis viewer; later Sega CD) that wants Level 2 widescreen owns ONE `GenesisFrameExtension` with a preallocated RGB24 surface
 * and attaches it to `GenesisRasterCapture::extension`. When it sets `request`, the runtime calls `producer` while the VRAM journal and the
 * per-line registers/CRAM/VSRAM of the frame that just ended are still valid, and the producer writes real Plane A/B scenery to the left and right
 * of the native picture into `pixels`. The finished GenesisFrameArtifact is read-only input to that call and never changes; nothing here is
 * serialized, hashed or read by guest semantics. NULL extension / request == 0 is exactly the unextended behaviour (no extension code runs).
 *
 * Lifetime: `pixels` is owned by the adapter for the whole viewer run. The runtime/producer only write it during the publication call; the
 * result is stamped with the frame sequence the same call publishes, and a consumer must ignore a result whose sequence differs from the frame it is
 * presenting. The surface of a frame whose result is not AVAILABLE/PARTIAL is meaningless (it may hold partial writes).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "checkpoint_evidence.h"
#include "native_compat.h"
#include "../sdk/segarecomp_genesis_vsprite.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GENESIS_EXT_MAX_SIDE 672U /* SEG-139: equals SV_EXT_MAX_SIDE in libs/viewer/sv_layout.h (the runtime does not depend on the viewer); 32:9 of the widest Genesis picture needs 668 */
#define GENESIS_EXT_MAX_WIDTH (GENESIS_FRAME_MAX_WIDTH + 2U * GENESIS_EXT_MAX_SIDE)
#define GENESIS_EXT_SURFACE_BYTES ((size_t)GENESIS_EXT_MAX_WIDTH * GENESIS_FRAME_MAX_HEIGHT * 3U)

/* SEG-121: what the adapter asks for (`request`) and what a frame actually contains (`result.mode`). A completed frame is Level 3 only when its own
 * result says so; the saved preference never decides that. Level 2 callers (request == 1) are unchanged. */
typedef enum GenesisExtensionMode {
  GENESIS_EXT_MODE_NONE = 0,
  GENESIS_EXT_MODE_BACKGROUNDS = 1, /* Level 2: Plane A/B scenery and backdrop only */
  GENESIS_EXT_MODE_SPRITES = 2      /* Level 3: Level 2 plus sprites the frame's own SAT state places over the extra columns */
} GenesisExtensionMode;

typedef enum GenesisExtensionStatus {
  GENESIS_EXT_NONE = 0,        /* not requested for this frame: no work was done */
  GENESIS_EXT_UNAVAILABLE = 1, /* requested but not produced (see reason); the surface is meaningless */
  GENESIS_EXT_PARTIAL = 2,     /* produced from real state, with the caveats in `flags` */
  GENESIS_EXT_AVAILABLE = 3    /* produced from real state with no caveat */
} GenesisExtensionStatus;

typedef enum GenesisExtensionReason {
  GENESIS_EXT_REASON_NONE = 0,
  GENESIS_EXT_REASON_INVALID_REQUEST = 1, /* no producer/surface, bad arguments */
  GENESIS_EXT_REASON_NO_PLAN = 2,         /* the adapter's plan callback is absent or asked for no extension */
  GENESIS_EXT_REASON_TARGET_TOO_SMALL = 3,
  GENESIS_EXT_REASON_NATIVE_GEOMETRY = 4, /* the native artifact and the raster state disagree, or an unsupported display mode */
  GENESIS_EXT_REASON_NO_RASTER = 5,       /* extension needs the scanline-aware raster capture */
  GENESIS_EXT_REASON_SPRITE_STATE = 6     /* only in `sprite_reason`: a Level 3 request was served as Level 2 because a line's sprite state was invalid/ambiguous */
} GenesisExtensionReason;

/* Caveats of a PARTIAL result (bit mask). Each means "the extension is real VDP data but a part of it cannot be derived exactly". */
/* SEG-152-T007 (ADR 0320 decision 8 addendum): a HOST-PRIVATE scenery_word answer, deliberately not in the public ABI 1 SDK header. It asks the producer for the VDP-derived name-table word of the cell read from the frame-start VRAM, counted as a
 * provider-answered word (the exact ABI 1 `own_plane` semantics: return 1 with that word). Valid only when GenesisFrameExtension::compat_private_words is non-zero; otherwise it is an unanswered cell like any unsupported value. */
#define GENESIS_COMPAT_WORD_VDP_START 3
/* SEG-148-T019 (ADR 0362): HOST-PRIVATE flag on an answered cell (1 or GENESIS_COMPAT_WORD_VDP_START): the word is presented like any answer, but it is an approximation: its plane earns no authored credit and the
 * frame is not authored. Honoured only when compat_private_words is non-zero; otherwise the flagged value is an unanswered cell like any unsupported one. */
#define GENESIS_COMPAT_WORD_APPROXIMATE 0x100

#define GENESIS_EXT_FLAG_WINDOW_EDGE 0x01U     /* the window plane covers a native edge on some rows: Plane A is omitted off-screen on those rows */
#define GENESIS_EXT_FLAG_COLUMN_VSCROLL 0x02U  /* per-column vertical scroll differs across columns: the nearest edge column's value is used */
#define GENESIS_EXT_FLAG_NO_VRAM_JOURNAL 0x04U /* no VRAM journal: mid-frame VRAM changes cannot be replayed (same limit as the native render) */
#define GENESIS_EXT_FLAG_SPRITES_BEST_EFFORT 0x08U /* Level 3: sprites appear only where the game's own SAT places them; a generic producer never reports Available */

/* What the adapter's compositor reports for the frame it just produced (a plain data record; the compositor itself lives in the adapter, never in the runtime library). */
typedef struct GenesisVirtualSpriteOutcome {
  uint8_t status;               /* GenesisVirtualStatus: 0 none, 1 composed (the adapter holds the composed picture of this frame), 2 rejected (nothing was drawn) */
  uint8_t reason;               /* GenesisVirtualReason when rejected */
  uint8_t provenance;           /* composed: bit 0 = the set holds game-state-verified commands, bit 1 = mod-authored commands */
  uint8_t state_verified;       /* the host established the exactly-current guest-state snapshot for this frame (the gate GAME_STATE_VERIFIED needs) */
  uint32_t index, commands;     /* rejected: the first offending command; composed: the accepted commands */
  uint32_t pixels_verified, pixels_authored; /* native pixels actually replaced, by origin (the compositor's own drawn-pixel diagnostics) */
  uint32_t pixels_left_verified, pixels_left_authored, pixels_right_verified, pixels_right_authored; /* SEG-140-T009: of those, the part drawn in the left / right extension columns */
  uint8_t space;                /* the set's coordinate space (GenesisVirtualSpace) */
  uint32_t rows_over_sprite_limit, rows_over_cell_budget, rows_dropped, rows_truncated;
} GenesisVirtualSpriteOutcome;

typedef struct GenesisExtensionResult {
  uint64_t sequence;   /* the frame sequence this result belongs to (stamped by the runtime at publication) */
  uint8_t status;      /* GenesisExtensionStatus */
  uint8_t reason;      /* GenesisExtensionReason (UNAVAILABLE) */
  uint8_t flags;       /* GENESIS_EXT_FLAG_* (PARTIAL) */
  uint8_t mode;        /* GenesisExtensionMode actually produced (AVAILABLE/PARTIAL only): the identity of the frame's content */
  uint16_t native_w, native_h; /* the native picture the surface was built around */
  uint16_t side;       /* planned extension width in source pixels on EACH side; surface width = native_w + 2 * side, always */
  int16_t shift;       /* ADR 0315: the native picture starts at surface column `side + shift`: left columns = side + shift, right columns = side - shift (0 = centred; -side = nothing on the left, +side = nothing on the right) */
  uint8_t sprite_reason; /* a Level 3 request served as Level 2: GENESIS_EXT_REASON_SPRITE_STATE; else 0 */
  uint8_t sprites_suppressed; /* SEG-148-T015 (ADR 0360): game sprite-table entries named by the provider and left out of this frame's presented picture (0 = none: the native area is the native picture) */
  uint32_t pitch;      /* bytes per surface row */
  uint32_t sprite_pixels; /* Level 3: visible sprite pixels in the extra columns of this frame (0 = none placed there; not a failure) */
  /* SEG-124 (ADR 0267): what a verified native compatibility provider contributed to THIS frame. All zero without a provider or when it declined the frame. */
  uint8_t compat_accepted; /* GENESIS_COMPAT_* components served for this frame */
  uint8_t compat_reason;   /* GenesisCompatReason when a provider was attached but declined (or partially failed) the frame */
  uint8_t authored;        /* (SEG-148-T019: and no word marked approximate was presented) 1 = the provider ANSWERED at least one off-picture cell with a word of its own, no cell was left unanswered (a plane it deliberately left to the generic extension, ADR 0314, answers none and is not a
                            * failure, but earns no credit), AND nothing else degraded the frame: the only case presented as authored. A frame whose every cell is generic, or unanswered, is never authored */
  uint8_t reserved2;
  /* Row-level provenance (W04): bit y is set when output row y's off-picture cells include at least one word the provider actually supplied, none of them was left unanswered, and no window plane owns either picture
   * edge in that row (a row whose cells are all generic by the provider's own declaration, ADR 0314, is not marked; a row that mixes an authored plane with a generic one is), and the frame as a whole
   * has no per-column vertical scroll and a VRAM journal. It never replaces `authored`, which stays the strict whole-frame verdict: a frame with some authored rows is still Partial. Zero without a provider. */
  uint16_t authored_row_count;
  /* W04 (ADR 0318): the number of rows at the bottom of the picture on which the window plane owns BOTH picture edges (a window-plane status bar / HUD band); 0 = none. On those rows the producer leaves the
   * columns beside the picture as the backdrop (no Plane A or Plane B), and the presenter keeps the band's native-width picture centred in the planned total whatever the picture's placement. */
  uint16_t hud_rows;
  /* ADR 0353: the number of rows at the TOP of the picture that the producer recomposed for a placed picture (a window plane that owns every column of those rows, kept at the centre of the planned total
   * while Plane B and the sprites follow the placement; ADR 0353 rule 2). 0 = none: always 0 for a centred picture, where the native rows are already that. The presenter
   * shows these rows from the surface, across its whole width, instead of the native picture. */
  uint16_t top_band_rows;
  uint8_t authored_rows[(GENESIS_FRAME_MAX_HEIGHT + 7U) / 8U];
  /* SEG-148-T019 (ADR 0362): the same row provenance per plane (0 = A, 1 = B). `authored_rows` is the union of the two `plane_authored_rows`. A plane's bit needs an exact (not approximate) provider word of
   * that plane on the row, under the row rules above; all zero when `authored_row_count` is withheld for the frame. `approximate_rows` marks the rows on which a word of that plane marked approximate was
   * presented (whatever the frame's other flags). */
  uint16_t plane_authored_row_count[2], approximate_row_count[2];
  uint8_t plane_authored_rows[2][(GENESIS_FRAME_MAX_HEIGHT + 7U) / 8U];
  uint8_t approximate_rows[2][(GENESIS_FRAME_MAX_HEIGHT + 7U) / 8U];
  uint16_t overlay_w, overlay_h; /* HUD overlay in the adapter's overlay buffer (0 = none) */
  uint16_t overlay_fx, overlay_fy; /* where the host draws it inside the native picture when the visible side cannot hold it */
  uint8_t layer_count;             /* SEG-140-T004: positioned/layered overlays the provider SUBMITTED for THIS frame (saturating at 255; only the first GENESIS_COMPAT_LAYERS_MAX descriptors are kept; images are in the adapter's `layer_rgba`; 0 = none) */
  uint8_t layer_bad;               /* bit i: descriptor i failed the transport check (empty, or its image leaves the host buffer): the presenter must not read its pixels and reports it rejected */
  GenesisCompatLayer layers[GENESIS_COMPAT_LAYERS_MAX];
  char scene[GENESIS_COMPAT_SCENE_MAX + 1]; /* SEG-139-T004: the scene name the provider reported for this frame ("" = none); only valid tokens are ever copied here */
  /* SEG-140-T008 (ADR 0306): the virtual-sprite contribution of THIS frame, from the adapter's compositor (the F14 compositor). All zero when the provider submitted no commands (the common case). */
  GenesisVirtualSpriteOutcome vsprite;
  uint8_t replacement_withdrawn; /* SEG-148-T015 (ADR 0360): entries were named but could not be left out: the provider's overlay, layers and virtual sprites were not delivered either */
} GenesisExtensionResult;

/* SEG-148-T015 (ADR 0360): presentation-side suppression of the game's own sprites. A HOST-PRIVATE channel (no ABI 1 provider has it): the trusted scheduled-mod adapter names sprite-table entries of the frame the
 * producer is producing from inside the compatibility table's `prepare`, and voids them from `prepare` or `hud` when part of the output that replaces them is not delivered. The producer clears the request before
 * `prepare`, so nothing survives a frame. Bit i of byte i / 8 names SAT entry i. One producer and one drawing mod per process, one thread. */
#define GENESIS_SPRITE_SUPPRESS_ENTRIES 80U
#define GENESIS_SPRITE_SUPPRESS_BYTES 10U
void genesis_vdp_sprite_suppress_set(const uint8_t mask[GENESIS_SPRITE_SUPPRESS_BYTES]);
/* The named entries cannot be replaced whole for this frame: they stay in the picture and NOTHING of their replacement (overlay, layers, virtual sprites) is delivered. No effect without a request. */
void genesis_vdp_sprite_suppress_void(void);
/* The picture the producer built its surface around when entries were suppressed (valid only for a result with sprites_suppressed != 0, until the next production): the frame rendered by the same code as the
 * native artifact with those entries not drawn. NULL when the last production suppressed nothing. */
const GenesisFrameArtifact *genesis_vdp_sprite_suppressed_native(void);
/* ADR 0377: a viewer that renders the finished frame again (below) keeps what the last production left out: `save` copies that state and returns the entries it left out (NULL = none; valid until the next `save`),
 * `restore` puts it back, so the presenter still finds the frame's own picture. */
const uint8_t *genesis_vdp_sprite_suppress_save(void);
void genesis_vdp_sprite_suppress_restore(void);

/* ADR 0380: the vertical scroll of 2-cell column groups the VDP has no value for. VSRAM holds the 20 (H32: 16) groups of the picture; a wide view shows more. Group g covers the screen columns
 * [f + 16 g, f + 16 g + 16) with f = the plane's horizontal scroll modulo 16, so group -1 is also the partly shown column inside the picture. HOST-PRIVATE like the suppression above: the adapter sets the
 * values from inside `prepare`, and the producer clears them before it. They are used beside the picture, and inside it only in a picture composed anew without the game's own sprites. */
#define GENESIS_VDP_COLUMN_FIRST (-10)
#define GENESIS_VDP_COLUMN_COUNT 40
typedef struct GenesisVdpColumnScroll {
  uint8_t have[2][GENESIS_VDP_COLUMN_COUNT];    /* [plane A, B][group - GENESIS_VDP_COLUMN_FIRST]; the picture's own groups are always the VDP's */
  int16_t value[2][GENESIS_VDP_COLUMN_COUNT];
} GenesisVdpColumnScroll;
void genesis_vdp_column_scroll_set(const GenesisVdpColumnScroll *columns);   /* NULL = none */
const GenesisVdpColumnScroll *genesis_vdp_column_scroll(void);               /* what the last production used, or NULL */

/* ADR 0377: a presentation-only view shift. While one is set, every render reads each plane's scroll and each sprite-table entry's position with these pixel offsets added; tiles, colours, priority, windows and
 * the guest are untouched. The runtime never sets one: a viewer sets it around its own extra renders of a frame that is already finished (stereo views, pictures between two frames) and clears it again. NULL = none.
 * Index 0 is Plane A, 1 is Plane B; rows are output rows (a picture taller than GENESIS_VIEW_SHIFT_ROWS is not shifted there). */
#define GENESIS_VIEW_SHIFT_ROWS 240U
#define GENESIS_VIEW_SHIFT_COLUMNS 20U
/* ADR 0436: the plane cells a finished picture shows beside itself: their name-table words and vertical scroll, by output row. A provider answers for the finished frame only (it compares the scroll it is asked about
 * with the frame's), so a picture between two frames takes the cells from the records of the two. `run` 0 is left of the picture, 1 right of it; the cells of a run start with the one under its first column. */
#define GENESIS_VDP_BESIDE_CELLS 176U   /* both runs together: 2 * GENESIS_EXT_MAX_SIDE columns and the cells cut at their ends */
typedef struct GenesisVdpBeside {
  uint16_t plane_w, plane_h;
  int16_t x0[2];                                  /* the first screen column of each run */
  uint8_t first[2];                               /* where each run starts in `word` and `vscroll` */
  uint8_t count[2][GENESIS_VIEW_SHIFT_ROWS][2];   /* [plane][row][run]: recorded cells (0 = no scenery there) */
  int16_t hscroll[2][GENESIS_VIEW_SHIFT_ROWS];
  uint16_t word[2][GENESIS_VIEW_SHIFT_ROWS][GENESIS_VDP_BESIDE_CELLS];
  int16_t vscroll[2][GENESIS_VIEW_SHIFT_ROWS][GENESIS_VDP_BESIDE_CELLS];
} GenesisVdpBeside;
typedef struct GenesisVdpViewShift {
  int16_t plane_dx[2][GENESIS_VIEW_SHIFT_ROWS];                                /* added to the horizontal scroll: > 0 moves the plane right */
  int16_t plane_dy[2][GENESIS_VIEW_SHIFT_ROWS][GENESIS_VIEW_SHIFT_COLUMNS];    /* added to the vertical scroll of each 2-cell column ([0] only for full-screen scroll): > 0 moves the plane up */
  int16_t sprite_dx[GENESIS_SPRITE_SUPPRESS_ENTRIES], sprite_dy[GENESIS_SPRITE_SUPPRESS_ENTRIES];
  const uint8_t *before;   /* ADR 0436: GENESIS_VDP_VRAM_BYTES, the VRAM of the frame the picture is on its way from, or NULL. A plane cell that is nowhere on the finished screen is read from it: the game may have
                            * overwritten that cell the moment it left the screen, while an in-between picture still shows it */
  const GenesisVdpBeside *beside, *beside_before;   /* the cells beside the finished picture, and beside the one `before` belongs to; NULL = not recorded */
  uint8_t ranks;   /* ADR 0379: 1 = every pixel is written as the depth rank of the layer that won it (GENESIS_VDP_RANK_*, in place of its CRAM index) */
} GenesisVdpViewShift;
#define GENESIS_VDP_RANK_BACKDROP 0U
#define GENESIS_VDP_RANK_B_LOW 1U
#define GENESIS_VDP_RANK_A_LOW 2U
#define GENESIS_VDP_RANK_SPRITE_LOW 3U
#define GENESIS_VDP_RANK_B_HIGH 4U
#define GENESIS_VDP_RANK_A_HIGH 5U
#define GENESIS_VDP_RANK_SPRITE_HIGH 6U
void genesis_vdp_view_shift_set(const GenesisVdpViewShift *shift);

struct GenesisFrameExtension;
/* Fills `out` (status, reason, flags, geometry, pitch) and writes the surface; returns 0 for AVAILABLE/PARTIAL, nonzero for UNAVAILABLE. */
typedef int (*GenesisExtensionProducerFunction)(const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster,
                                                const GenesisFrameArtifact *native, const struct GenesisFrameExtension *target,
                                                GenesisExtensionResult *out);

typedef struct GenesisFrameExtension {
  /* Adapter-owned inputs, changed only between guest slices (the runtime reads `request` once per publication). */
  uint8_t extension_shown;          /* ADR 0315, adapter-set once per slice with `request`: 1 = the produced extension will be PRESENTED (0 in Original, where a verified-HUD provider still makes the producer run); what a provider's `view_margin` reports is gated by it */
  uint8_t request;                  /* GenesisExtensionMode: 0 = no work; 1 = Level 2 scenery; 2 = Level 3 (scenery + sprites) for the next completed frame */
  GenesisExtensionProducerFunction producer; /* normally genesis_vdp_produce_extension */
  /* Extension width per side for a native size (the adapter calls its layout math); returns nonzero for "no extension". */
  int (*plan)(void *ctx, unsigned native_w, unsigned native_h, unsigned *side_out);
  void *plan_ctx;
  uint8_t *pixels;                  /* RGB24, `capacity` bytes, owned by the adapter */
  size_t capacity;
  /* ADR 0312: optional, adapter-owned, preallocated: one byte per surface pixel ((native width + 2 * side) x native height, row-major like `pixels`). For every produced extension column the producer stores which class of
   * content won that pixel under the VDP's own six-layer order (GENESIS_VDP_LAYER_BACKDROP / LOW / HIGH, taken from the same winner selection that picks the pixel's colour). The bytes of the picture columns are not written and not
   * read. NULL or too small (`classes_capacity` < the surface) = no priority information: the producer passes none to the compositor (so BETWEEN / BEHIND_PLANES cannot reach an extension column) and everything else is unchanged. */
  uint8_t *classes;
  size_t classes_capacity;
  /* SEG-124: the optional verified native compatibility provider (NULL = none = exactly the previous behaviour). Selected statically by the build from a verified
   * package; `compat_state` is the provider's own storage. `compat_ram` (GENESIS_COMPAT_RAM_BYTES, adapter-owned) receives a work-RAM snapshot at every publication
   * and `compat_ram_stamp` the virtual frame counter it was taken at; the runtime sets `compat_ram_valid` for the frame being produced only when the stamp is exactly
   * one frame old. `overlay_rgba` (GENESIS_COMPAT_OVERLAY_BYTES, adapter-owned) receives the HUD. */
  const GenesisNativeCompat *compat;
  void *compat_state;
  unsigned compat_components;       /* GENESIS_COMPAT_* components the host will use (derived from the granted capabilities) */
  unsigned compat_caps;             /* GENESIS_CAP_* the verified package declared and the host grants */
  /* SEG-152-T007: host-private, zero = disabled. Set to 1 only by the trusted attach of the scheduled-mod adapter (never from provider data); it makes the producer honour GENESIS_COMPAT_WORD_VDP_START (vdp_render.h)
   * from `scenery_word`. Everywhere else that answer keeps its meaning of an unanswered cell. */
  uint8_t compat_private_words;
  uint8_t *compat_ram;
  uint64_t compat_ram_stamp;
  uint8_t compat_ram_valid;
  uint8_t *overlay_rgba;
  uint8_t *layer_rgba;              /* SEG-140-T004: GENESIS_COMPAT_LAYER_BYTES, adapter-owned: receives the provider's layer images (NULL = layers are not delivered) */
  /* SEG-140-T008 (ADR 0306): virtual sprites. `vsprite_set` NULL = this adapter carries none (exactly the previous behaviour). The adapter owns the storage; the producer fills the set only for a
   * provider that declared GENESIS_COMPAT_SPRITES and zeroes it before every request (a set of frame N never survives into frame N+1). For a set with at least one command the producer calls
   * `vsprite_compose` WHILE the frame's raster state and VRAM are valid; the adapter runs the VDP's auxiliary render and the F14 compositor and keeps the composed picture (the compositor is
   * not part of the runtime library). Zero commands: neither runs. */
  GenesisVirtualSpriteSet *vsprite_set;
  int (*vsprite_compose)(void *ctx, const GenesisVirtualSpriteSet *set, unsigned host_flags, const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster,
                         const GenesisFrameArtifact *native, const uint8_t *surface, const uint8_t *classes, unsigned side, int shift, GenesisVirtualSpriteOutcome *out);   /* surface: the produced extension, (native width + 2 * side) x height RGB24; classes: the winner class of each of its pixels for THIS frame, or NULL (ADR 0312) */
  void *vsprite_ctx;
  GenesisVdpBeside *beside;         /* ADR 0436: optional, adapter-owned: receives the cells a provider answered for beside the picture (NULL = not recorded) */
  /* Runtime-written. */
  GenesisExtensionResult result;    /* the latest publication's result */
  uint64_t produced;                /* AVAILABLE/PARTIAL results */
  uint64_t failed;                  /* UNAVAILABLE results of requested frames (bounded counters; saturate at UINT64_MAX) */
} GenesisFrameExtension;

/* SEG-119: the one dispatch around the producer, shared by every frame path that publishes an extension (the Genesis live frame and the Sega CD
 * presentation frame). Header-only so a translation unit that links no producer (tests compile runtime.c alone) needs nothing new. `ext` NULL or not
 * requested -> NONE, no work at all; requested but not produced -> UNAVAILABLE with a typed reason; else the producer's PARTIAL/AVAILABLE result.
 * Writes nothing but `*out` and the adapter's own surface; the caller stamps the sequence. */
static inline void genesis_frame_extension_run(const GenesisFrameExtension *ext, const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster,
                                               const GenesisFrameArtifact *native, GenesisExtensionResult *out) {
  if (out == NULL) return;
  memset(out, 0, sizeof(*out));
  if (ext == NULL || ext->request == 0U) {
    out->status = GENESIS_EXT_NONE;
    return;
  }
  if (ext->producer == NULL || ext->pixels == NULL) {
    out->status = GENESIS_EXT_UNAVAILABLE;
    out->reason = GENESIS_EXT_REASON_INVALID_REQUEST;
  } else if (ext->producer(vram, raster, native, ext, out) != 0 ||
             (out->status != GENESIS_EXT_PARTIAL && out->status != GENESIS_EXT_AVAILABLE)) {
    const uint8_t reason = out->status == GENESIS_EXT_UNAVAILABLE && out->reason != 0U ? out->reason : (uint8_t)GENESIS_EXT_REASON_INVALID_REQUEST;
    memset(out, 0, sizeof(*out));
    out->status = GENESIS_EXT_UNAVAILABLE;
    out->reason = reason;
  } else if (out->mode == GENESIS_EXT_MODE_NONE) {
    out->mode = GENESIS_EXT_MODE_BACKGROUNDS; /* a Level 2-only producer predating the typed mode */
  }
  if (out->status == GENESIS_EXT_PARTIAL || out->status == GENESIS_EXT_AVAILABLE) {
    /* A frame can never contain more than was asked for, and Level 3 content is never Available (a generic producer cannot know the game submits objects). */
    if (out->mode > ext->request || out->mode > GENESIS_EXT_MODE_SPRITES || (out->mode == GENESIS_EXT_MODE_SPRITES && out->status != GENESIS_EXT_PARTIAL)) {
      memset(out, 0, sizeof(*out));
      out->status = GENESIS_EXT_UNAVAILABLE;
      out->reason = GENESIS_EXT_REASON_INVALID_REQUEST;
    }
  }
}

#ifdef __cplusplus
}
#endif
#endif
