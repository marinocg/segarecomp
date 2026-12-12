#ifndef SEGARECOMP_MASTER_SYSTEM_SMS_RENDER_H
#define SEGARECOMP_MASTER_SYSTEM_SMS_RENDER_H

#include <stddef.h>
#include <stdint.h>

#include "sms_sha256.h"
#include "sms_vdp.h"

/* Deterministic Mode 4 renderer (SEG-009-T005; machine contract section 9.8-9.9, ADR 0068). No SDL, no host dependency.
 *
 * Raster model. The renderer is driven by the VDP's per-line hook (`sms_renderer_attach`): line L (0 .. active-1) is
 * rendered at the scanline event of line L from the register file, VRAM and CRAM as that event sees them (the U2 convention:
 * every event at offset 0 of its line, so a register write executed during line L first affects line L + 1). Latching:
 *   - R0, R1, R2, R5, R6, R7, R8 and the pattern data are read at every line;
 *   - R9 (vertical scroll) and the frame height (mode) are latched at line 0 (a change during the active display takes
 *     effect at the next frame; contract 9.8).
 * Sprite overflow / collision are reported to the VDP status flags (`sms_vdp_set_sprite_flags`) from the same line.
 *
 * Output. `pixels` is the active area only: 256 x height bytes, row-major, each byte the 6-bit CRAM value (--BBGGRR) of the
 * pixel. A frame completes after its last active line; the completed frame is copied to `last` and its SHA-256 and the VDP
 * trace count at completion are appended to the frame record list. */
#ifdef __cplusplus
extern "C" {
#endif

#define SMS_FB_WIDTH 256u
#define SMS_FB_MAX_HEIGHT 224u
#define SMS_FB_MAX_BYTES (SMS_FB_WIDTH * SMS_FB_MAX_HEIGHT)
#define SMS_SPRITES_PER_LINE 8u

typedef struct SmsFrameRecord {
  uint64_t frame;       /* frame number of the last active line */
  uint32_t height;      /* 192 or 224 */
  uint32_t trace_count; /* VDP trace entries recorded when the frame completed (per-frame VDP trace linkage) */
  uint8_t sha256[32];   /* SHA-256 of the 256 x height byte framebuffer */
} SmsFrameRecord;

/* ---- SEG-120: presentation-only Level 2 background extension (ADR 0263) -------------------------------------------------
 * An optional second output of the line hook. For every active line the hook, while that line's authentic VDP state is available, also writes
 * `side` background columns left of x = 0 and right of x = 255 (6-bit CRAM values like `pixels`) into renderer-owned preallocated arrays. Nothing is
 * ever reconstructed from the finished framebuffer, no VDP/line state is stored, and the extension never enters SmsFrameRecord, the SHA-256, the
 * VDP/machine digests or any serialization. With no extension attached (`SmsRenderer::ext == NULL`) or a zero request, the renderer is the unchanged
 * native renderer.
 *
 * The Mode 4 name table is 32 columns = 256 pixels and wraps horizontally, so the sample at screen x outside [0, 256) is, by construction of
 * `(x - hscroll) & 255`, the very tile pixel the native viewport shows at x & 255: the extension REPEATS scenery that is already on screen and reveals
 * no further part of the game world. Every extended line is therefore classified WRAPPED (reported Partial). DISTINCT is part of the typed vocabulary
 * but the Mode 4 model has no case that produces it (it would need a name table wider than the viewport); nothing upgrades WRAPPED to DISTINCT.
 * Lines whose extension would need hardware behaviour the model leaves undefined outside the physical screen (left-column mask, the right-hand
 * vertical-scroll lock of columns 24-31) are not extended: the frame is UNAVAILABLE with a typed reason and the host presents the Original picture.
 * The 240-line mode stays unsupported (the renderer renders nothing in it, extension included).
 *
 * SEG-121 (ADR 0264) Level 3: when `request_sprites` is set (latched at line 0 like the side) the same line pass also lets the sprites spill into the extra
 * columns. The SMS sprite X coordinate is an 8-bit field (the shift-left bit subtracts 8), so a sprite can leave the 256-pixel picture by at most 8 pixels
 * on the left (X = 0 with the shift bit, columns -8 .. -1) and by 15 on the right (X = 255 and a 16-pixel zoomed width, columns 256 .. 270): there is no
 * far-outside position and nothing is wrapped or biased. The spilled pixels come from the SAME per-line selected sprite hits the native line uses (the
 * 64-entry SAT walk, the Y terminator, the 8-per-line limit, first-opaque-wins order), are composed over the WRAPPED background of that line with the
 * native priority rule, and never touch the VDP's overflow/collision flags. A frame is a Level 3 frame only if every line was produced as WRAPPED; any
 * unsupported line makes the whole frame UNAVAILABLE (no background is invented for sprites). */
#define SMS_EXT_SPILL_LEFT 8u  /* the farthest a sprite can reach left of x = 0 (X = 0 with the shift bit) */
#define SMS_EXT_SPILL_RIGHT 15u /* the farthest right of x = 255 (X = 255, 16 pixels wide when zoomed) */
#define SMS_EXT_MAX_SIDE 80u /* source pixels per side; the widest 16:9 need is 71 (224 lines, square pixels) */

typedef enum SmsExtClass {
  SMS_EXT_NONE = 0,    /* no extension was requested/produced for the frame */
  SMS_EXT_WRAPPED = 1, /* real tilemap data, but the 256-pixel wrap repeating the native picture: Partial */
  SMS_EXT_DISTINCT = 2,/* reserved: provably additional scenery (no Mode 4 case exists) */
  SMS_EXT_UNAVAILABLE = 3
} SmsExtClass;

typedef enum SmsExtReason {
  SMS_EXT_REASON_NONE = 0,
  SMS_EXT_REASON_LEFT_MASK,    /* R0 bit 5: the blanked left column makes the left edge undefined */
  SMS_EXT_REASON_VSCROLL_LOCK, /* R0 bit 7: columns 24-31 are fixed by physical screen position, undefined off screen */
  SMS_EXT_REASON_GEOMETRY,     /* the requested side exceeds SMS_EXT_MAX_SIDE */
  SMS_EXT_REASON_INCOMPLETE    /* not every active line was produced */
} SmsExtReason;

typedef struct SmsExtResult {
  uint64_t sequence; /* SmsRenderer::frames_completed after this frame (the identity of the native frame it extends) */
  uint32_t height;   /* active lines */
  uint32_t side;     /* columns per side */
  SmsExtClass cls;
  SmsExtReason reason;
  uint8_t sprites;         /* SEG-121: 1 when this frame's content includes the sprite spill (Level 3), 0 for background only (Level 2) */
  uint32_t sprite_pixels;  /* visible spilled sprite pixels (0 = none crossed an edge: still a Level 3 frame, not a failure) */
} SmsExtResult;

typedef struct SmsExtension {
  /* host request, written between guest frames only; 0 = no extension for that frame height. Latched at line 0 of each frame. */
  uint32_t request_side_192, request_side_224;
  uint8_t request_sprites; /* SEG-121: also spill the edge-crossing sprites (Level 3); latched at line 0 with the side */
  /* producer state of the frame in progress */
  uint32_t side;
  uint8_t sprites;              /* the frame in progress produces the sprite spill */
  uint32_t work_sprite_pixels;  /* visible spilled sprite pixels so far */
  uint32_t ok_lines;
  uint8_t geometry_fail;
  SmsExtReason first_reason;
  uint8_t work_left[SMS_FB_MAX_HEIGHT][SMS_EXT_MAX_SIDE], work_right[SMS_FB_MAX_HEIGHT][SMS_EXT_MAX_SIDE];
  /* published at frame completion, alongside SmsRenderer::last */
  SmsExtResult result;
  uint8_t left[SMS_FB_MAX_HEIGHT][SMS_EXT_MAX_SIDE], right[SMS_FB_MAX_HEIGHT][SMS_EXT_MAX_SIDE];
  uint64_t unsupported_frames; /* frames that began in an unsupported display mode while an extension was requested */
} SmsExtension;

/* ---- SEG-147-T013 (ADR 0356): optional exact-frame raster journal for AUTHORED widescreen presentation -------------------
 * A second optional output of the same line hook, written only while `SmsRenderer::journal` is non-NULL (NULL = the unchanged native renderer; the
 * journal never enters SmsFrameRecord, a digest, the sprite flags or any serialization). For every active line it records what that line was rendered
 * WITH (effective horizontal scroll, latched vertical scroll, R0/R1, backdrop, the line's CRAM), the native background priority mask, the hardware
 * sprite colours the line selected just outside the picture (-8..-1, 256..271) and under the left-column blank (0..7); at the last active line it
 * snapshots VRAM and the registers and states whether VRAM was identical at line 0 (`vram_stable`). Nothing is reconstructed: an authored host composer
 * (platforms/master-system/mod/sms_mod_widescreen.c) reads the published frame to decode provider-named cells with exactly this frame's raster state. */
#define SMS_JOURNAL_SPILL_LEFT 8u
#define SMS_JOURNAL_SPILL_RIGHT 16u
#define SMS_RASTER_DISPLAY 0x01u      /* R1 display enable was set on the line */
#define SMS_RASTER_LEFT_BLANK 0x02u   /* R0 bit 5: columns 0..7 were blanked to the backdrop */
#define SMS_RASTER_VSCROLL_LOCK 0x04u /* R0 bit 7: columns 24..31 ignore the vertical scroll */
typedef struct SmsRasterLine {
  uint8_t r0, r1, hscroll, vscroll; /* hscroll: the value the line used (0 under the R0 bit 6 lock on lines 0..15); vscroll: the frame's latched R9 */
  uint8_t backdrop, flags, reserved[2]; /* backdrop: the 6-bit colour of the line */
  uint8_t cram[32];
  uint8_t bg_front[32];          /* bit (x & 7) of byte x >> 3: the native background pixel x has priority and a non-zero colour (it hides sprites) */
  uint8_t mask_sprite[8];        /* sprite colour index 1..15 the line selected at x = 0..7 before the left-column blank (0 = none) */
  uint8_t spill_left[SMS_JOURNAL_SPILL_LEFT], spill_right[SMS_JOURNAL_SPILL_RIGHT]; /* sprite colour index at x = -8..-1 and 256..271 (0 = none) */
} SmsRasterLine;
#define SMS_RASTER_UNIT_CHANGED 1u
#define SMS_RASTER_UNIT_UNSTABLE 2u
#define SMS_RASTER_CHANGES_MAX 256u
typedef struct SmsRasterChange {
  uint16_t unit;
  uint16_t line;
  uint8_t bytes[32];
} SmsRasterChange;
typedef struct SmsRasterFrame {
  uint64_t sequence; /* SmsRenderer::frames_completed after this frame: the identity of the native frame */
  uint64_t frame;    /* VDP frame number of its last active line */
  uint32_t height;   /* 192 or 224 */
  uint32_t side;     /* the host's per-side plan latched at line 0 (0 = none) */
  uint8_t vram_stable; /* no VRAM byte changed between line 0 and the last active line, as seen at every line */
  uint8_t regs_stable; /* R2 (name table), R5 (sprite table), R6 (sprite patterns) and R10 never differed from their line-0 values on any active line */
  uint8_t regs_first[SMS_VDP_REGISTERS]; /* the registers line 0 was drawn with */
  uint8_t registers[SMS_VDP_REGISTERS];
  uint8_t vram[SMS_VDP_VRAM_SIZE];       /* at the last active line */
  uint8_t vram_first[SMS_VDP_VRAM_SIZE]; /* at line 0 */
  /* Every change of a 32-byte VRAM unit (pattern u) seen between two active lines, in line order: from `line` on, the VDP drew `bytes`. A unit whose changes did not fit is SMS_RASTER_UNIT_UNSTABLE in
   * `unit_state` (no record describes every line); SMS_RASTER_UNIT_CHANGED marks a unit with records; 0 = the same bytes on every line. */
  SmsRasterChange changes[SMS_RASTER_CHANGES_MAX];
  uint32_t change_count;
  uint8_t unit_state[SMS_VDP_VRAM_SIZE / 32u];
  SmsRasterLine lines[SMS_FB_MAX_HEIGHT];
} SmsRasterFrame;
typedef struct SmsRasterJournal {
  uint32_t request_side_192, request_side_224; /* host plan, written between guest frames only (latched at line 0, like SmsExtension) */
  uint32_t writing;                            /* index of the frame in production */
  uint8_t published_valid;                     /* frames[published] is a complete frame (cleared by sms_raster_journal_invalidate) */
  uint32_t published;
  uint32_t lines_done;
  uint8_t vram_prev[SMS_VDP_VRAM_SIZE]; /* VRAM as the previous line drew it */
  SmsRasterFrame frames[2];
} SmsRasterJournal;
/* Forgets every published frame (machine reset, state restore, rewind): nothing recorded before is ever offered again. */
void sms_raster_journal_invalidate(SmsRasterJournal *journal);
/* The last complete frame, or NULL. */
const SmsRasterFrame *sms_raster_journal_frame(const SmsRasterJournal *journal);
/* Pure Mode 4 helpers shared by the native renderer and the authored composer (one decoder, ADR 0356). Colour index 0..15 of pixel (`row`, `col`) of
 * `pattern` in `vram` (planar, 32 bytes per pattern, index masked to the 16 KiB), and of the same pixel in a packed pool pattern (4 bytes per row, high
 * nibble = left pixel). */
unsigned sms_mode4_pattern_pixel(const uint8_t *vram, unsigned pattern, unsigned row, unsigned col);
unsigned sms_packed_pattern_pixel(const uint8_t rows[32], unsigned row, unsigned col);

/* Clears producer state and the published result; keeps the host request. */
void sms_extension_reset(SmsExtension *ext);
const char *sms_ext_class_name(SmsExtClass cls);
const char *sms_ext_reason_name(SmsExtReason reason);

typedef struct SmsRenderer {
  SmsVdp *vdp; /* receives the sprite flags */
  SmsExtension *ext; /* optional presentation-only extension target (NULL = none); never serialized */
  SmsRasterJournal *journal; /* SEG-147-T013: optional exact-frame raster journal (NULL = none); never serialized */
  uint8_t pixels[SMS_FB_MAX_BYTES];
  uint8_t last[SMS_FB_MAX_BYTES];
  uint32_t height;      /* height of the frame in progress (latched at line 0) */
  uint32_t last_height; /* 0 until a frame completed */
  uint64_t last_frame;
  uint8_t vscroll;      /* R9 latched at line 0 */
  uint8_t in_frame;     /* line 0 of the frame in progress was rendered */
  uint64_t frames_completed;
  SmsFrameRecord *records;
  uint32_t record_capacity, record_count, record_dropped;
} SmsRenderer;

void sms_renderer_init(SmsRenderer *r, SmsVdp *vdp, SmsFrameRecord *records, uint32_t capacity);
/* Installs the line hook on the VDP (replaces any previous hook). */
void sms_renderer_attach(SmsRenderer *r);
/* Renders one active line from the VDP state (the hook body, also the state-injection entry point). Line 0 starts a frame.
 * `frame` labels the frame record. An unsupported mode renders nothing. */
void sms_render_line(SmsRenderer *r, const SmsVdp *vdp, uint32_t line, uint64_t frame);
/* Hashes the last completed frame (canonical serialization: the raw bytes, row-major). */
void sms_renderer_last_sha256(const SmsRenderer *r, uint8_t out[32]);
/* RGB888 expansion of a framebuffer byte (presentation mapping, contract 9.9): 0xRRGGBB. */
static inline uint32_t sms_render_rgb888(uint8_t cram) { return sms_vdp_cram_to_rgb888(cram); }

#ifdef __cplusplus
}
#endif
#endif
