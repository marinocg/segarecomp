/* segarecomp_mod_sms.h -- ABI 2 Master System feature table (docs/architecture/native-sdk-abi-2.md sections 3 and 12; ADR 0325). The table holds Master System fields only.
 *
 * Phases reset, frame-begin, input, post-input, frame-end and render run at the machine's frame start (T = N x 59,736 Z80 T-states). Guest memory: `host->read` / `host->write` with a SegaSmsSpace, width 1 or 2
 * BYTES, LITTLE-ENDIAN (the Z80), no alignment rule, inside a manifest-declared range. Input: `host->input_get` / `host->input_set`, ports 1 and 2, the six pad bits SEGA_SMS_BUTTON_*; the console Pause button
 * is not part of the pad and cannot be read or changed. Everything under `render` is PRESENTATION ONLY: nothing in this header can write VRAM, CRAM, a VDP register or any other guest state. */
#ifndef SEGARECOMP_MOD_SMS_H
#define SEGARECOMP_MOD_SMS_H

#include <segarecomp_mod.h>

#define SEGA_MOD_PLATFORM SEGA_MOD_PLATFORM_MASTER_SYSTEM
#if defined(SEGA_MOD_TARGET_PLATFORM) && (SEGA_MOD_TARGET_PLATFORM != SEGA_MOD_PLATFORM_ID_MASTER_SYSTEM)
#error "E_ABI_PLATFORM: this provider includes the Master System header but the target platform is different"
#endif

typedef enum SegaSmsSpace {
  SEGA_SMS_SPACE_Z80_WORK_RAM = 1, /* 8 KiB; the $E000 mirror is the same space; the only mod-writable space */
  SEGA_SMS_SPACE_Z80_CART_RAM,     /* 32 KiB, read only */
  SEGA_SMS_SPACE_Z80_ROM           /* ABI minor 7 (ADR 0357): byte offsets into the revision's effective cartridge image (not Z80 addresses: banking plays no part), read only, `render` phase only,
                                    * inside ONE manifest-declared `z80.rom` range (capability memory.read.z80.rom); at most SEGA_SMS_ROM_READS_MAX reads and SEGA_SMS_ROM_READ_BYTES_MAX bytes per callback */
} SegaSmsSpace;
#define SEGA_SMS_ROM_READS_MAX 4096U
#define SEGA_SMS_ROM_READ_BYTES_MAX 8192U

typedef enum SegaSmsMapper { SEGA_SMS_MAPPER_SEGA = 1, SEGA_SMS_MAPPER_ROM_ONLY = 2 } SegaSmsMapper; /* declared in the manifest, never inferred */

#define SEGA_SMS_BUTTON_UP 0x01U
#define SEGA_SMS_BUTTON_DOWN 0x02U
#define SEGA_SMS_BUTTON_LEFT 0x04U
#define SEGA_SMS_BUTTON_RIGHT 0x08U
#define SEGA_SMS_BUTTON_1 0x10U
#define SEGA_SMS_BUTTON_2 0x20U

#define SEGA_SMS_SCREEN_WIDTH 256U
#define SEGA_SMS_SCREEN_MAX_HEIGHT 224U
#define SEGA_SMS_OVERLAY_DRAWS_MAX 64U    /* rect + text requests per render callback */
#define SEGA_SMS_OVERLAY_TEXT_BYTES 64U
#define SEGA_SMS_SCROLL_MAX 255           /* |dx|, |dy| */
#define SEGA_SMS_SPRITES_MAX 64U          /* authored sprites per frame */
#define SEGA_SMS_SPRITE_PATTERNS 256U     /* the mod's own pattern pool, one frame long */
#define SEGA_SMS_SPRITE_HFLIP 1U
#define SEGA_SMS_SPRITE_VFLIP 2U

/* The presentation of ONE frame (ABI minor 5), composed by the host over the finished picture, in this order: the picture shifted by `scroll` (vacated pixels are black) with each CRAM colour value mapped
 * through `palette_color`; the authored sprites in submission order (later over earlier); the overlay. Coordinates are presented picture pixels, top left origin. Valid only inside `render`; submissions are
 * staged and dropped if the callback faults; nothing carries to the next frame. Every call returns a SegaModStatus; a non-zero result is also a fault of the callback. */
typedef struct SegaSmsRenderApi {
  uint32_t size; /* the host's sizeof */
  /* overlay.rgba. `rgba` is 0xRRGGBBAA, straight alpha. A rectangle is clamped to 256 x 224; a text origin is clamped and the text cut to 64 bytes, non-printable bytes drawn as '?'. */
  int (*overlay_rect)(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgba);
  int (*overlay_text)(int32_t x, int32_t y, const char *ascii, uint32_t len, uint32_t rgba);
  /* present.transform. Presents every pixel whose guest colour is `cram_value` (0..63, --BBGGRR) as `rgb` (0xRRGGBB). The guest CRAM is not touched. */
  int (*palette_color)(uint32_t cram_value, uint32_t rgb);
  /* present.transform. Moves the produced picture by (dx, dy) presented pixels; the picture size does not change. The guest scroll registers are not touched. */
  int (*scroll)(int32_t dx, int32_t dy);
  /* overlay.rgba. AUTHORED sprites only (the provenance rule of SEG-140-T001): the pixels come from the mod's own pool below; there is no way to draw from guest VRAM, so nothing can be presented as
   * verified game art. Pattern: 8 x 8, 4 bits per pixel, 4 bytes per row, high nibble = left pixel; colour index 0 is transparent. Colours: 16 SMS --BBGGRR values (0..63). A sprite is 1..4 x 1..4
   * cells, patterns row-major from `tile`; flags are SEGA_SMS_SPRITE_*. */
  int (*sprite_pattern)(uint32_t index, const uint8_t rows[32]);
  int (*sprite_colors)(const uint8_t cram[16]);
  int (*sprite_add)(int32_t x, int32_t y, uint32_t width_cells, uint32_t height_cells, uint32_t tile, uint32_t flags);
  void *reserved[4]; /* NULL */
} SegaSmsRenderApi;

/* A read-only copy of the VDP taken after frame-end of the rendered frame (capability frame.sms_vdp, ABI minor 5). The sprite fields are derived from the registers: the sprite attribute table starts at
 * `sprite_table` in `vram` (64 Y bytes, then at +128 the 64 X / pattern pairs). */
typedef struct SegaSmsVdpView {
  uint32_t size, active_lines; /* 192 or 224; 0 for an unsupported mode */
  const uint8_t *vram;         /* 16384 bytes */
  const uint8_t *cram;         /* 32 bytes, --BBGGRR */
  const uint8_t *registers;    /* 16 bytes */
  uint32_t sprite_table, sprite_pattern_base, sprite_height; /* height 8 or 16 (before zoom) */
} SegaSmsVdpView;

/* ---- SEG-147-T013 (ABI minor 7, ADR 0356): AUTHORED widescreen -------------------------------------------------------------------------------------------------------------------------------------------
 * The host plans, from the user's display aspect and the active height (the shared rational planner), a TOTAL of 2 * `side` extra presented columns for a frame; the provider may place the native picture inside
 * that total (`view_left`) and supply the world those columns show. Everything here is PRESENTATION ONLY: nothing can write VRAM, CRAM, a register, the sprite table or any other guest state, and the native
 * 256-pixel frame, its digest and the sprite flags are those of Vanilla. All output of one render callback is staged and committed with the callback, bound to exactly the frame `SegaSmsFrameView` describes
 * (its `sequence`), and never carried to another frame (a restore, reset, rewind, skipped callback or aspect change makes the host present that frame without it).
 *
 * The exact-frame view. Non-NULL only inside `render` of a provider granted frame.sms_vdp, and only when the host journaled that frame from its first active line (otherwise NULL: present nothing authored).
 * Per line: the horizontal scroll the line was rendered with (0 on lines 0..15 under the R0 bit 6 lock), the frame's latched vertical scroll, R0, R1 and the line's CRAM. `vram` is VRAM at the frame's LAST
 * ACTIVE LINE (before the guest's vertical-blank updates for the next frame); SEGA_SMS_FRAME_VRAM_STABLE says it equals VRAM at line 0 (no pattern or name-table write during the active display; without it, cells the game rewrote mid-frame may differ from what earlier lines showed, and the host composes each line from the patterns in effect on that line). `work_ram`
 * is the work RAM copy taken after frame-end (frame.work_ram; NULL without it). A host-owned copy, valid only during the callback. */
#define SEGA_SMS_FRAME_VRAM_STABLE 1U
#define SEGA_SMS_FRAME_REGISTERS_STABLE 2U /* R2 (name table base), R5 (sprite table base), R6 (sprite pattern base) and R10 had the same value on every active line: `registers` describes every line
                                            * for them (R0 and R1 are per line in `lines`); without it a provider reading the name table or the sprite table through `registers` must not trust them */
#define SEGA_SMS_LINE_DISPLAY 1U      /* R1 display enable */
#define SEGA_SMS_LINE_LEFT_BLANK 2U   /* R0 bit 5: columns 0..7 blanked (the host fills them from scenery when the frame is served) */
#define SEGA_SMS_LINE_VSCROLL_LOCK 4U /* R0 bit 7: columns 24..31 unscrolled vertically: a served frame never has it on a line */
typedef struct SegaSmsFrameLine {
  uint8_t r0, r1, hscroll, vscroll;
  uint8_t backdrop, flags, reserved[2]; /* backdrop: 6-bit colour; flags: SEGA_SMS_LINE_* */
  uint8_t cram[32];
} SegaSmsFrameLine;
typedef struct SegaSmsFrameView {
  uint32_t size;           /* the host's sizeof */
  uint32_t width, height;  /* 256; 192 or 224 */
  uint32_t side;           /* the per-side margin planned for this frame (0 = none: Original, 4:3): the provider's windows must cover the planned columns */
  uint32_t flags;          /* SEGA_SMS_FRAME_* */
  uint32_t requested;      /* SEGA_SMS_COMPONENT_* the host will present this frame */
  uint64_t sequence;       /* the identity of the native frame */
  const uint8_t *vram;     /* 16384 bytes */
  const uint8_t *registers;/* 16 bytes, at the last active line */
  const SegaSmsFrameLine *lines; /* `height` lines */
  const uint8_t *work_ram; /* 8192 bytes or NULL */
  const uint8_t *vram_units; /* 512 bytes, one per 32-byte VRAM unit u (bytes 32u..32u+31; pattern u): 0 = every active line was drawn with the bytes `vram` holds there; non-zero = the unit was
                              * written during the active display (even back to its first bytes): `vram` does not describe every line there. A provider that reads only some units (its name table, the
                              * sprite table, the patterns it inspects) checks those units instead of refusing every frame without SEGA_SMS_FRAME_VRAM_STABLE. */
  uint32_t reserved[8];
} SegaSmsFrameView;

#define SEGA_SMS_COMPONENT_HUD 1U     /* overlay layers */
#define SEGA_SMS_COMPONENT_SCENERY 2U /* scenery windows */
#define SEGA_SMS_COMPONENT_SPRITES 4U /* virtual sprites */
#define SEGA_SMS_REASON_UNSUPPORTED_SCENE 2U /* provider-selectable decline reasons (the values shared by every platform SDK) */
#define SEGA_SMS_REASON_BAD_STATE 3U
#define SEGA_SMS_REASON_BAD_SCROLL 4U
#define SEGA_SMS_REASON_MISMATCH 6U

/* A scenery cell is a Mode 4 name-table word: pattern (bits 0-8), h-flip (9), v-flip (10), palette (11: 0 = CRAM 0..15, 1 = CRAM 16..31), priority over sprites (12), plus:
 *   SEGA_SMS_CELL_POOL  (13) the pattern index is in the provider's scenery pattern pool (0..511, packed 4bpp like the sprite pool), not in the frame's VRAM;
 *   SEGA_SMS_CELL_UNAVAILABLE (14) the provider states it cannot answer this cell: the frame's authored scenery is NOT served (a truthful refusal, never a guess).
 * Bit 15 must be 0. Colours always come from the LINE's CRAM (palette effects keep working); colour index 0 is drawn like the VDP does (the palette's colour 0, transparent only to sprites). */
#define SEGA_SMS_CELL_HFLIP 0x0200U
#define SEGA_SMS_CELL_VFLIP 0x0400U
#define SEGA_SMS_CELL_PALETTE 0x0800U
#define SEGA_SMS_CELL_PRIORITY 0x1000U
#define SEGA_SMS_CELL_POOL 0x2000U
#define SEGA_SMS_CELL_UNAVAILABLE 0x4000U
#define SEGA_SMS_SCENERY_WINDOWS_MAX 2U
#define SEGA_SMS_SCENERY_WORDS_MAX 4096U
#define SEGA_SMS_SCENERY_PATTERNS 512U
#define SEGA_SMS_MARGIN_MAX 672U /* the shared planner's per-side bound */

/* A virtual sprite over the WHOLE planned surface. (x, y) are presented pixels relative to the native picture's top-left (negative x = left of the picture). 1..4 x 1..4 cells, patterns row-major from `tile`.
 * source: SEGA_SMS_VSPRITE_VRAM (patterns of this frame's VRAM, 0..511, colours from the line's sprite palette CRAM 16..31) or SEGA_SMS_VSPRITE_POOL (the sprite pattern pool and sprite_colors).
 * provenance: SEGA_SMS_ACTOR_VERIFIED (the provider states it draws a game actor; the host checks only that the ART is this frame's VRAM: it requires source VRAM and the exact-frame view, and the actor's
 * existence, position and role in gameplay remain the provider's claim, reported as provider-asserted, never game-state verified) or SEGA_SMS_ACTOR_AUTHORED (anything the mod made: decoration).
 * flags: SEGA_SMS_SPRITE_HFLIP / VFLIP, SEGA_SMS_VSPRITE_OUTSIDE_ONLY (draw only outside columns 0..255: the actor's hardware sprite already shows the inside, so nothing is drawn twice), SEGA_SMS_VSPRITE_BEHIND
 * (hidden by background pixels with priority and a non-zero colour, as the VDP hides its sprites). Colour index 0 is transparent. Virtual sprites never touch the sprite table, the overflow/collision flags or timing. */
#define SEGA_SMS_VSPRITE_VRAM 1U
#define SEGA_SMS_VSPRITE_POOL 2U
#define SEGA_SMS_ACTOR_VERIFIED 1U
#define SEGA_SMS_ACTOR_AUTHORED 2U
#define SEGA_SMS_VSPRITE_OUTSIDE_ONLY 4U
#define SEGA_SMS_VSPRITE_BEHIND 8U
#define SEGA_SMS_VSPRITES_MAX 128U
#define SEGA_SMS_LAYER_WITH_SCENERY 0x100U /* overlay_layer `z` flag: the layer is composed only with this frame's served scenery */
typedef struct SegaSmsVirtualSprite {
  int32_t x, y;
  uint32_t width_cells, height_cells, tile;
  uint32_t source, provenance, flags;
} SegaSmsVirtualSprite;

typedef struct SegaSmsWidescreenApi {
  uint32_t size; /* the host's sizeof */
  /* scenery.words. A window of cells in UNWRAPPED plane coordinates: cell (c, r) of `words` (row-major, cols x rows, 1..64 x 1..64, at most 4096 words) is the one at plane x = (cell_x0 + c) * 8 and plane
   * y = (cell_y0 + r) * 8, where the host looks an outside column x of line L up at plane x = x - hscroll(L) and plane y = L + vscroll (no wrap: plane x runs -263 .. 255 + 263 for a 16:9 frame and plane y
   * 0 .. 223 + 223; the native picture itself is the VDP's, and keeps the name table's wrap). At most two windows per callback; a cell is answered by the first window containing it. The frame's authored scenery
   * is served only when EVERY planned outside cell (and, on lines with the left-column blank, columns 0..7) is answered by a window with a usable word; otherwise it is not served at all (the host reports
   * the failure and presents generically), never partly. `words` is copied. */
  int (*scenery_window)(int32_t cell_x0, int32_t cell_y0, uint32_t cols, uint32_t rows, const uint16_t *words);
  /* scenery.words. Pattern `index` (0..511) of the scenery pool for SEGA_SMS_CELL_POOL cells: 32 bytes, 4 per row, high nibble = left pixel. Provider-authored art for this frame only. */
  int (*scenery_pattern)(uint32_t index, const uint8_t rows[32]);
  /* The per-side margin the host plans for the frame being described (0: keep the picture centred and submit no scenery). */
  int (*view_margin)(uint32_t *margin_px);
  /* Places the native picture: `left_px` of the 2 * margin_px planned columns lie left of it. Served only when `margin_px` is the frame's own margin (an aspect change drops the placement AND the windows
   * built for it); left_px <= 2 * margin_px <= 2 * SEGA_SMS_MARGIN_MAX, else a range fault. Omitted = centred. */
  int (*view_left)(uint32_t left_px, uint32_t margin_px);
  /* overlay.rgba. One virtual sprite (at most SEGA_SMS_VSPRITES_MAX per callback, budget fault beyond). */
  int (*vsprite_add)(const SegaSmsVirtualSprite *sprite);
  /* overlay.rgba. Positioned layer 1..4 of w x h (1..128 each, at most 32768 pixels for all layers), anchored to the picture (reference 0) or the presented surface (1) with the shared anchor order
   * top_left=0 .. bottom_right=8, offset (dx, dy), draw order z 0..3. The host positions it for the frame's visible geometry (centred or placed).
   * A layer is INDEPENDENT (valid over the native picture under whatever geometry the host presents, including the native-picture fallback) unless `z` also carries SEGA_SMS_LAYER_WITH_SCENERY: then it belongs
   * to this callback's authored geometry (for example a HUD moved into the margin together with the cover of its native place) and is composed only when the frame's scenery is served with this callback's
   * windows and placement. When the scenery is not served (declined by the provider or rejected by the host for any reason) every such layer of the frame is dropped with it, never composed against
   * other geometry; independent layers are kept. */
  int (*overlay_layer)(uint32_t index, uint32_t anchor, uint32_t reference, int32_t dx, int32_t dy, uint32_t w, uint32_t h, uint32_t z);
  /* overlay.rgba. Copies w x h RGBA8 (R,G,B,A straight alpha; stride >= 4 * w) into layer `index` at (x, y), replacing the bytes; clipped to the layer. At most 8 bitmaps per callback. */
  int (*overlay_bitmap)(uint32_t index, int32_t x, int32_t y, uint32_t w, uint32_t h, const uint8_t *rgba, uint32_t stride_bytes);
  /* Declines this frame's `components` (SEGA_SMS_COMPONENT_*) with a provider-selectable `reason` (SEGA_SMS_REASON_*): their staged output is dropped and the host reports the decline; NOT a fault. */
  int (*decline)(uint32_t components, uint32_t reason);
  /* The frame's scene token [a-z0-9_-], 1..32 characters: a claim used for coverage accounting; it grants nothing. */
  int (*scene)(const char *id, uint32_t len);
  void *reserved[7]; /* NULL */
} SegaSmsWidescreenApi;

typedef struct SegaMasterSystemFeatures {
  uint32_t size; /* the host's sizeof */
  uint32_t work_ram_bytes, cart_ram_bytes, vram_bytes, cram_bytes; /* 8192, 32768, 16384, 32 */
  uint32_t mapper;                                                 /* SegaSmsMapper */
  uint32_t reserved[8];
  const SegaSmsRenderApi *render; /* minor 5: non-NULL exactly when overlay.rgba or present.transform was granted */
  const SegaSmsVdpView *vdp;      /* minor 5: non-NULL only inside render and only with frame.sms_vdp */
  /* Appended by SEG-145-T013 (ABI minor 6; declare abi.minor = 6 and required_minor = 6, and read it only when `size` covers it). Non-NULL exactly when audio.command.send or audio.event.read was granted. */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 6)
  const void *e_abi_minor_6_required_audio;
#else
  const SegaModAudioApi *audio;
#endif
  /* Appended by SEG-147-T013 (ABI minor 7, ADR 0356; declare abi.minor = 7 and required_minor = 7, and read them only when `size` covers them). `widescreen` is non-NULL exactly when overlay.rgba or
   * scenery.words was granted; `frame` only inside `render` (see SegaSmsFrameView). */
#if defined(SEGA_MOD_TARGET_ABI_MINOR) && (SEGA_MOD_TARGET_ABI_MINOR < 7)
  const void *e_abi_minor_7_required_widescreen;
  const void *e_abi_minor_7_required_frame;
#else
  const SegaSmsWidescreenApi *widescreen;
  const SegaSmsFrameView *frame;
#endif
} SegaMasterSystemFeatures;

#endif /* SEGARECOMP_MOD_SMS_H */
