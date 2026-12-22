#ifndef SEGARECOMP_VIEWER_SV_EFFECTS_H
#define SEGARECOMP_VIEWER_SV_EFFECTS_H
/* ADR 0377: optional presentation effects over finished RGB24 pictures, shared by every console adapter: the anaglyph merge of two eye views, dither blending, and the plan of the pictures shown during one guest
 * frame when the presentation runs faster than the console. Header-only, pure, no allocation; nothing here reads or changes a guest. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef enum SvStereoMode { SV_STEREO_OFF = 0, SV_STEREO_RED_CYAN, SV_STEREO_GREEN_MAGENTA, SV_STEREO_COUNT } SvStereoMode;
typedef enum SvVolumeMode { SV_VOLUME_OFF = 0, SV_VOLUME_SUBTLE, SV_VOLUME_STRONG, SV_VOLUME_EXTREME, SV_VOLUME_COUNT } SvVolumeMode;   /* ADR 0379 */
typedef enum SvBlendMode { SV_BLEND_OFF = 0, SV_BLEND_CHECKER, SV_BLEND_CHECKER_LINES, SV_BLEND_COUNT } SvBlendMode;
#define SV_STEREO_DEPTH_MIN 1
#define SV_STEREO_DEPTH_MAX 8
#define SV_STEREO_DEPTH_DEFAULT 3
#define SV_FPS_CONSOLE 0      /* one picture per guest frame (the default) */
#define SV_FPS_DISPLAY 1      /* the refresh rate of the display the window is on */
#define SV_FPS_MIN 61
#define SV_FPS_MAX 480
#define SV_FX_VIEWS_MAX 9     /* pictures planned for one guest frame, at most */

/* What an adapter can do; everything it does not name stays hidden in the menu. */
#define SV_FX_STEREO 1U
#define SV_FX_FPS 2U
#define SV_FX_BLEND 4U
#define SV_FX_CPU 8U          /* ADR 0378: not a picture effect: the adapter can run the processor faster */
#define SV_FX_VOLUME 16U      /* ADR 0379: the adapter names the depth rank of every pixel (sv_host_set_ranks) */
#define SV_CPU_SPEED_MAX 4    /* ADR 0378: SvSettings.cpu_speed */

/* Merges the right eye into the left one, in place. The eye behind the first filter sees luminance rather than one raw channel (the "half colour" anaglyph), so a pure red or blue object is not visible to one eye only. */
static inline void sv_fx_anaglyph(uint8_t *left, const uint8_t *right, size_t pixels, SvStereoMode mode) {
  size_t i;
  if (mode != SV_STEREO_RED_CYAN && mode != SV_STEREO_GREEN_MAGENTA) return;
  for (i = 0; i < pixels; ++i, left += 3, right += 3) {
    const uint8_t luma = (uint8_t)((77u * left[0] + 150u * left[1] + 29u * left[2] + 128u) >> 8);
    if (mode == SV_STEREO_RED_CYAN) { left[0] = luma; left[1] = right[1]; left[2] = right[2]; }
    else { left[1] = luma; left[0] = right[0]; left[2] = right[2]; }
  }
}

static inline uint32_t sv_fx_px(const uint8_t *p) { return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]; }

/* Blends the picture's dither into the colour it stands for. Consoles without translucency draw it as a one-pixel checkerboard (or as alternating columns), which a television blurred together.
 *  - checkerboard: a pixel whose four direct neighbours all differ from it while at least three of its four diagonal neighbours equal it, inside a wider pattern (two of the pixels two steps away equal it too), or one
 *    whose four direct neighbours are one single other colour that its diagonals do not share. It becomes the average of itself and its direct neighbours, so what shows through a dithered cloud stays visible.
 *  - lines (only SV_BLEND_CHECKER_LINES): columns that alternate over at least seven pixels, on three rows.
 * Text, outlines, single dots and flat areas match neither rule and are not touched. `out` and `in` (w * h, `pitch` bytes per row) must not overlap. Returns the number of blended pixels. */
static inline size_t sv_fx_blend(const uint8_t *in, uint8_t *out, int w, int h, size_t pitch, SvBlendMode mode) {
  size_t blended = 0;
  int x, y;
  for (y = 0; y < h; ++y) memcpy(out + (size_t)y * pitch, in + (size_t)y * pitch, (size_t)w * 3u);
  if (mode == SV_BLEND_OFF || (unsigned)mode >= (unsigned)SV_BLEND_COUNT) return 0;
  for (y = 1; y + 1 < h; ++y) {
    const uint8_t *row = in + (size_t)y * pitch, *up = row - pitch, *down = row + pitch;
    for (x = 1; x + 1 < w; ++x) {
      const size_t o = (size_t)x * 3u;
      const uint32_t c = sv_fx_px(row + o), l = sv_fx_px(row + o - 3), r = sv_fx_px(row + o + 3);
      uint32_t u, d;
      int hit = 0;
      if (l == c || r == c) continue;
      u = sv_fx_px(up + o); d = sv_fx_px(down + o);
      if (u != c && d != c) {
        const uint32_t ul = sv_fx_px(up + o - 3), ur = sv_fx_px(up + o + 3), dl = sv_fx_px(down + o - 3), dr = sv_fx_px(down + o + 3);
        const int same = (ul == c) + (ur == c) + (dl == c) + (dr == c);
        const int far_same = (x >= 2 && sv_fx_px(row + o - 6) == c) + (x + 2 < w && sv_fx_px(row + o + 6) == c) + (y >= 2 && sv_fx_px(up - pitch + o) == c) + (y + 2 < h && sv_fx_px(down + pitch + o) == c);
        if (same >= 3 && far_same >= 2) hit = 1;
        else if (l == r && u == d && l == u && ul != l && ur != l && dl != l && dr != l) hit = 1;
        if (hit) {
          int k;
          for (k = 0; k < 3; ++k) {
            const size_t q = o + (size_t)k;
            out[(size_t)y * pitch + q] = (uint8_t)((4u * row[q] + (unsigned)row[q - 3] + row[q + 3] + up[q] + down[q] + 4u) >> 3);
          }
          ++blended;
        }
      } else if (mode == SV_BLEND_CHECKER_LINES && u == c && d == c && l == r && x >= 3 && x + 3 < w) {
        const uint32_t l2 = sv_fx_px(row + o - 6), r2 = sv_fx_px(row + o + 6), l3 = sv_fx_px(row + o - 9), r3 = sv_fx_px(row + o + 9);
        if (l2 != l && r2 != r && l3 == l && r3 == r && sv_fx_px(up + o - 3) == l && sv_fx_px(up + o + 3) == r && sv_fx_px(down + o - 3) == l && sv_fx_px(down + o + 3) == r) {
          int k;
          for (k = 0; k < 3; ++k) {
            const size_t q = o + (size_t)k;
            out[(size_t)y * pitch + q] = (uint8_t)((2u * row[q] + (unsigned)row[q - 3] + row[q + 3] + 2u) >> 2);
          }
          ++blended;
        }
      }
    }
  }
  return blended;
}

/* The pictures of one guest frame. `offset[i]` is when picture i is due, `phase[i]` the guest time it shows, both in 1/65536 of a guest frame: phase 65536 is the frame that just finished, 0 the one before it. */
typedef struct SvFxPlan {
  int count;
  uint32_t offset[SV_FX_VIEWS_MAX], phase[SV_FX_VIEWS_MAX];
} SvFxPlan;

/* The rate to present at, in millihertz; 0 = one picture per guest frame. A synchronised presentation cannot exceed the display, so it is not planned to. */
static inline uint32_t sv_fx_target_mhz(int setting, uint32_t display_mhz, int vsync) {
  uint32_t t;
  if (setting == SV_FPS_CONSOLE) return 0u;
  t = setting == SV_FPS_DISPLAY ? display_mhz : (uint32_t)setting * 1000u;
  if (vsync && display_mhz != 0u && t > display_mhz) t = display_mhz;
  return t;
}

/* Plans the next guest frame; `*next` (1/65536 frame, starts at 0) carries the position of the next picture across frames. A rate within 1 % of a whole multiple of the console's shows equal steps that end on the
 * finished frame; any other rate keeps its own uniform clock, so motion stays even at 90 or 144 Hz too (and is shown up to one guest frame later). */
static inline void sv_fx_plan(uint32_t target_mhz, uint32_t guest_mhz, uint32_t *next, SvFxPlan *plan) {
  uint64_t ratio;   /* pictures per guest frame, 16.16 */
  uint32_t whole;
  int i;
  memset(plan, 0, sizeof *plan);
  plan->count = 1;
  plan->phase[0] = 65536u;
  if (guest_mhz == 0u) return;
  ratio = ((uint64_t)target_mhz << 16) / guest_mhz;
  if (ratio <= 65536u + 1966u) { *next = 0u; return; }   /* not faster than the console (3 %) */
  if (ratio > (uint64_t)(SV_FX_VIEWS_MAX - 1) << 16) ratio = (uint64_t)(SV_FX_VIEWS_MAX - 1) << 16;
  whole = (uint32_t)((ratio + 32768u) >> 16);
  {
    const uint64_t at = (uint64_t)whole << 16, diff = at > ratio ? at - ratio : ratio - at;
    if (whole >= 2u && diff * 100u <= at) {
      *next = 0u;
      plan->count = (int)whole;
      for (i = 0; i < plan->count; ++i) { plan->offset[i] = 65536u * (uint32_t)i / whole; plan->phase[i] = 65536u * (uint32_t)(i + 1) / whole; }
      return;
    }
  }
  {
    const uint32_t step = (uint32_t)(((uint64_t)1 << 32) / ratio);
    plan->count = 0;
    while (*next < 65536u && plan->count < SV_FX_VIEWS_MAX) { plan->offset[plan->count] = *next; plan->phase[plan->count++] = *next; *next += step; }
    *next = *next >= 65536u ? *next - 65536u : 0u;
  }
}
#endif
