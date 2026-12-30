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
#define SV_FX_HARDWARE 32U    /* ADR 0398: the adapter can also draw its pictures on the graphics processor (sv_host_gpu); Smooth Motion belongs to that renderer */
#define SV_RESOLUTION_WINDOW 0 /* ADR 0398: SvVideoSettings.resolution: as many pixels as the window shows; else that many a console pixel, up to: */
#define SV_RESOLUTION_MAX 8
/* ADR 0399: the options of that renderer. */
typedef enum SvAntialias { SV_AA_OFF = 0, SV_AA_4X, SV_AA_16X, SV_AA_COUNT } SvAntialias;   /* samples a pixel */
typedef enum SvSmoothing { SV_SMOOTH_OFF = 0, SV_SMOOTH_SHARP, SV_SMOOTH_FULL, SV_SMOOTH_COUNT } SvSmoothing;   /* texels as squares; the same with soft joints; blended into each other */
typedef enum SvHardwarePreset { SV_HW_ORIGINAL = 0, SV_HW_CLEAN, SV_HW_MODERN, SV_HW_CUSTOM } SvHardwarePreset;
#define SV_CPU_SPEED_MAX 4    /* ADR 0378: SvSettings.cpu_speed */

/* ADR 0418: the options of a mod's own picture. */
typedef enum SvCanvasQuality { SV_CANVAS_OFF = 0, SV_CANVAS_LOW, SV_CANVAS_MEDIUM, SV_CANVAS_HIGH, SV_CANVAS_QUALITIES } SvCanvasQuality;   /* shadows and reflections; detail has no "off" */
typedef enum SvCanvasStyle { SV_CANVAS_NATURAL = 0, SV_CANVAS_VIVID, SV_CANVAS_CONSOLE, SV_CANVAS_STYLES } SvCanvasStyle;
typedef enum SvCanvasPreset { SV_CANVAS_PRESET_RETRO = 0, SV_CANVAS_PRESET_LIGHT, SV_CANVAS_PRESET_BALANCED, SV_CANVAS_PRESET_ULTRA, SV_CANVAS_PRESET_CUSTOM } SvCanvasPreset;
#define SV_CANVAS_FIELD_MIN 70
#define SV_CANVAS_FIELD_MAX 130
#define SV_CANVAS_OPTIONS 8   /* of the mod itself */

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

#define SV_FX_LINES_MAX_W 1664   /* wider pictures are not blended */
#define SV_FX_LINES_REACH 24     /* rows a drawn column is followed from the pattern it belongs to */
#define SV_FX_LINES_ROWS (2 * SV_FX_LINES_REACH + 1)

static inline int sv_fx_far(const uint8_t *a, const uint8_t *b) {
  const int r = (int)a[0] - b[0], g = (int)a[1] - b[1], u = (int)a[2] - b[2];
  return (r < 0 ? -r : r) + (g < 0 ? -g : g) + (u < 0 ? -u : u);
}

/* Is `p` like `c` (its own shading weaker than half the column's contrast) and apart from both its neighbours? */
static inline int sv_fx_lines_like(const uint8_t *c, const uint8_t *p, int contrast) {
  return 2 * sv_fx_far(c, p) <= contrast && sv_fx_far(p, p - 3) >= 30 && sv_fx_far(p, p + 3) >= 30;
}

/* One row of drawn columns: n[x] = how many of them stand side by side (every second pixel, of like colour) with the one at x among them; 0 where x is none. A drawn column stands apart from both its neighbours on at
 * least three rows in a row (what lies between the dots of a dot pattern does so on every second row only). */
static inline void sv_fx_lines_row(const uint8_t *in, uint8_t *n, int w, int h, size_t pitch, int y) {
  const uint8_t *row = in + (size_t)y * pitch;
  int x;
  memset(n, 0, (size_t)w);
  for (x = 1; x + 1 < w; ++x) {
    const uint8_t *c = row + (size_t)x * 3u;
    const int left = sv_fx_far(c, c - 3), right = sv_fx_far(c, c + 3), contrast = left < right ? left : right;
    int up, down;
    if (contrast < 30) continue;
    up = y >= 1 && sv_fx_lines_like(c, c - pitch, contrast);
    down = y + 1 < h && sv_fx_lines_like(c, c + pitch, contrast);
    if ((up && down) || (up && y >= 2 && sv_fx_lines_like(c, c - 2 * pitch, contrast)) || (down && y + 2 < h && sv_fx_lines_like(c, c + 2 * pitch, contrast))) n[x] = 1;
  }
  for (x = 3; x + 1 < w; ++x)   /* counted from the left, then the total is carried back */
    if (n[x] != 0 && n[x - 2] != 0 && sv_fx_far(row + (size_t)x * 3u, row + (size_t)(x - 2) * 3u) <= 110) n[x] = (uint8_t)(n[x - 2] < 250 ? n[x - 2] + 1 : 250);
  for (x = w - 4; x >= 1; --x)
    if (n[x] != 0 && n[x + 2] > n[x]) n[x] = n[x + 2];
}

/* Does the drawn column at (x, y) belong to a stripe pattern: here, or where it goes on within reach? */
static inline int sv_fx_lines_at(const uint8_t *in, uint8_t rows[SV_FX_LINES_ROWS][SV_FX_LINES_MAX_W], int h, size_t pitch, int x, int y) {
  const uint8_t *c = in + (size_t)y * pitch + (size_t)x * 3u;
  int side, k;
  if (rows[y % SV_FX_LINES_ROWS][x] == 0) return 0;
  if (rows[y % SV_FX_LINES_ROWS][x] >= 3) return 1;
  for (side = -1; side <= 1; side += 2)
    for (k = 1; k <= SV_FX_LINES_REACH; ++k) {
      const int at = y + side * k;
      if (at < 0 || at >= h || rows[at % SV_FX_LINES_ROWS][x] == 0 || sv_fx_far(c, in + (size_t)at * pitch + (size_t)x * 3u) > 110) break;
      if (rows[at % SV_FX_LINES_ROWS][x] >= 3) return 1;
    }
  return 0;
}

/* A neighbour outside the picture is taken to be the one two pixels back inside it, as in any pattern that repeats every second pixel. */
static inline int sv_fx_mirror(int i, int n) { return i < 0 ? (n > 1 ? -i : 0) : i >= n ? (n > 1 ? 2 * n - 2 - i : 0) : i; }

static inline const uint8_t *sv_fx_at(const uint8_t *in, int w, int h, size_t pitch, int x, int y) {
  return in + (size_t)sv_fx_mirror(y, h) * pitch + (size_t)sv_fx_mirror(x, w) * 3u;
}

#define SV_FX_DOT_ROWS 8
#define SV_FX_DOT_ALONE 1u   /* apart from its four direct neighbours */
#define SV_FX_DOT_SEED 2u    /* and inside a dot pattern on its own evidence */

/* What one row's pixels are to the checkerboard rule (see sv_fx_blend). */
static inline void sv_fx_dots_seed_row(const uint8_t *in, uint8_t *m, int w, int h, size_t pitch, int y) {
  int x;
  for (x = 0; x < w; ++x) {
    const uint32_t c = sv_fx_px(sv_fx_at(in, w, h, pitch, x, y)), l = sv_fx_px(sv_fx_at(in, w, h, pitch, x - 1, y)), r = sv_fx_px(sv_fx_at(in, w, h, pitch, x + 1, y));
    uint32_t u, d, ul, ur, dl, dr;
    int same, far_same;
    m[x] = 0;
    if (l == c || r == c) continue;
    u = sv_fx_px(sv_fx_at(in, w, h, pitch, x, y - 1)); d = sv_fx_px(sv_fx_at(in, w, h, pitch, x, y + 1));
    if (u == c || d == c) continue;
    m[x] = SV_FX_DOT_ALONE;
    ul = sv_fx_px(sv_fx_at(in, w, h, pitch, x - 1, y - 1)); ur = sv_fx_px(sv_fx_at(in, w, h, pitch, x + 1, y - 1));
    dl = sv_fx_px(sv_fx_at(in, w, h, pitch, x - 1, y + 1)); dr = sv_fx_px(sv_fx_at(in, w, h, pitch, x + 1, y + 1));
    same = (ul == c) + (ur == c) + (dl == c) + (dr == c);
    far_same = (x >= 2 && sv_fx_px(sv_fx_at(in, w, h, pitch, x - 2, y)) == c) + (x + 2 < w && sv_fx_px(sv_fx_at(in, w, h, pitch, x + 2, y)) == c) +
               (y >= 2 && sv_fx_px(sv_fx_at(in, w, h, pitch, x, y - 2)) == c) + (y + 2 < h && sv_fx_px(sv_fx_at(in, w, h, pitch, x, y + 2)) == c);
    if ((same >= 3 && far_same >= 2) || (l == r && u == d && l == u && ul != l && ur != l && dl != l && dr != l)) m[x] |= SV_FX_DOT_SEED;
  }
}

/* The dots of one row: the seeds, and the pattern's rim, which lacks the neighbours to count on its own: a lone pixel diagonal to a seed of its own colour. */
static inline void sv_fx_dots_row(const uint8_t *in, uint8_t seeds[SV_FX_DOT_ROWS][SV_FX_LINES_MAX_W], uint8_t *dot, int w, int h, size_t pitch, int y) {
  int x, dx, dy;
  for (x = 0; x < w; ++x) {
    const uint8_t m = seeds[y % SV_FX_DOT_ROWS][x];
    dot[x] = (uint8_t)((m & SV_FX_DOT_SEED) != 0u);
    if (dot[x] != 0 || (m & SV_FX_DOT_ALONE) == 0u) continue;
    for (dy = -1; dy <= 1; dy += 2)
      for (dx = -1; dx <= 1; dx += 2)
        if ((seeds[sv_fx_mirror(y + dy, h) % SV_FX_DOT_ROWS][sv_fx_mirror(x + dx, w)] & SV_FX_DOT_SEED) != 0u &&
            sv_fx_px(sv_fx_at(in, w, h, pitch, x + dx, y + dy)) == sv_fx_px(sv_fx_at(in, w, h, pitch, x, y)))
          dot[x] = 1;
  }
}

/* Half the pixel, half what the other colour of the pattern is taken to be there: the mean of the two opposite neighbours that are most alike, so a line or edge behind the pattern stays sharp. */
static inline void sv_fx_mix(uint8_t *out, const uint8_t *p, const uint8_t *a, const uint8_t *b) {
  int k;
  for (k = 0; k < 3; ++k) out[k] = (uint8_t)((2u * p[k] + (unsigned)a[k] + b[k] + 2u) >> 2);
}

/* The checkerboard part of sv_fx_blend. A dot becomes half itself, half the background beside it; a background pixel among three or four dots becomes half itself, half those dots. */
static inline size_t sv_fx_blend_dots(const uint8_t *in, uint8_t *out, int w, int h, size_t pitch) {
  uint8_t seeds[SV_FX_DOT_ROWS][SV_FX_LINES_MAX_W], dots[SV_FX_DOT_ROWS][SV_FX_LINES_MAX_W];
  size_t blended = 0;
  int x, y, k, seeded = 0, dotted = 0;
  for (y = 0; y < h; ++y) {
    for (; seeded < h && seeded <= y + 2; ++seeded) sv_fx_dots_seed_row(in, seeds[seeded % SV_FX_DOT_ROWS], w, h, pitch, seeded);
    for (; dotted < h && dotted <= y + 1; ++dotted) sv_fx_dots_row(in, seeds, dots[dotted % SV_FX_DOT_ROWS], w, h, pitch, dotted);
    for (x = 0; x < w; ++x) {
      const uint8_t *p = sv_fx_at(in, w, h, pitch, x, y), *l = sv_fx_at(in, w, h, pitch, x - 1, y), *r = sv_fx_at(in, w, h, pitch, x + 1, y);
      const uint8_t *u = sv_fx_at(in, w, h, pitch, x, y - 1), *d = sv_fx_at(in, w, h, pitch, x, y + 1);
      uint8_t *o = out + (size_t)y * pitch + (size_t)x * 3u;
      if (dots[y % SV_FX_DOT_ROWS][x] != 0) {
        if (sv_fx_far(l, r) <= sv_fx_far(u, d)) sv_fx_mix(o, p, l, r);
        else sv_fx_mix(o, p, u, d);
        ++blended;
      } else {
        const uint8_t *side[4];
        unsigned sum[3] = {0u, 0u, 0u}, n = 0u;
        int i;
        side[0] = dots[y % SV_FX_DOT_ROWS][sv_fx_mirror(x - 1, w)] != 0 ? l : NULL;
        side[1] = dots[y % SV_FX_DOT_ROWS][sv_fx_mirror(x + 1, w)] != 0 ? r : NULL;
        side[2] = dots[sv_fx_mirror(y - 1, h) % SV_FX_DOT_ROWS][x] != 0 ? u : NULL;
        side[3] = dots[sv_fx_mirror(y + 1, h) % SV_FX_DOT_ROWS][x] != 0 ? d : NULL;
        for (i = 0; i < 4; ++i)
          if (side[i] != NULL) { for (k = 0; k < 3; ++k) sum[k] += side[i][k]; ++n; }
        if (n < 3u) continue;
        for (k = 0; k < 3; ++k) o[k] = (uint8_t)((n * p[k] + sum[k] + n) / (2u * n));
        ++blended;
      }
    }
  }
  return blended;
}

/* The outermost column of a picture (x = 0 or w - 1; `in` steps into it, 1 or -1) under the lines rule: the neighbour it lacks is taken to be the one it has. Without this a widescreen picture shows a line where the
 * original picture, which is blended on its own, begins and ends. Blends the pixel when the pattern beside it is one; returns 1 then. */
static inline int sv_fx_blend_edge(const uint8_t *in, uint8_t *out, uint8_t ink[SV_FX_LINES_ROWS][SV_FX_LINES_MAX_W], int w, int h, size_t pitch, int x, int y, int step) {
  const size_t at = (size_t)y * pitch + (size_t)x * 3u;
  const uint8_t *p = in + at, *next = p + 3 * step, *second = p + 6 * step;
  if (w < 8 || !(sv_fx_lines_at(in, ink, h, pitch, x + step, y) || (sv_fx_lines_at(in, ink, h, pitch, x + 2 * step, y) && sv_fx_far(p, second) <= 110))) return 0;
  sv_fx_mix(out + at, p, next, next);
  return 1;
}

/* Blends the picture's dither into the colour it stands for. Consoles without translucency draw it as a one-pixel checkerboard (or as alternating columns), which a television blurred together.
 *  - checkerboard: a pixel whose four direct neighbours all differ from it while at least three of its four diagonal neighbours equal it, inside a wider pattern (two of the pixels two steps away equal it too), or one
 *    whose four direct neighbours are one single other colour that its diagonals do not share; and such a lone pixel diagonal to one of those and of its colour (the pattern's rim). Both colours of the pattern are
 *    blended (sv_fx_blend_dots), each pixel only half with its neighbours, so what shows through a dithered cloud stays sharp.
 *  - lines (only SV_BLEND_CHECKER_LINES): one-pixel columns drawn at every second pixel. Only the drawn columns must match each other; what shows between them may be any scenery, so a striped ghost is recognised
 *    in front of a detailed background too. Three such columns side by side make a stripe pattern; a drawn column that belongs to one there is followed up and down to its end, so the pattern's narrow tips are blended with it.
 *    Each of its pixels is the mean of itself and the one to its right: two pixels wide is the least that removes the columns, so what shows through keeps its detail.
 * The outermost columns follow the pattern next to them. Text, outlines, single dots and flat areas match neither rule and are not touched. Pictures wider than SV_FX_LINES_MAX_W are copied. `out` and `in`
 * (w * h, `pitch` bytes per row) must not overlap. Returns the number of blended pixels. */
static inline size_t sv_fx_blend(const uint8_t *in, uint8_t *out, int w, int h, size_t pitch, SvBlendMode mode) {
  uint8_t ink[SV_FX_LINES_ROWS][SV_FX_LINES_MAX_W];
  size_t blended = 0;
  int x, y;
  for (y = 0; y < h; ++y) memcpy(out + (size_t)y * pitch, in + (size_t)y * pitch, (size_t)w * 3u);
  if (mode == SV_BLEND_OFF || (unsigned)mode >= (unsigned)SV_BLEND_COUNT || w > SV_FX_LINES_MAX_W) return 0;
  if (mode == SV_BLEND_CHECKER_LINES) {
    for (y = 0; y < SV_FX_LINES_REACH && y < h; ++y) sv_fx_lines_row(in, ink[y], w, h, pitch, y);
    for (y = 0; y < h; ++y) {
      const int next = y + SV_FX_LINES_REACH;
      int before = 0, here = 0, after;
      if (next < h) sv_fx_lines_row(in, ink[next % SV_FX_LINES_ROWS], w, h, pitch, next);
      for (x = 0; x + 1 < w; ++x, before = here, here = after) {
        const uint8_t *p = in + (size_t)y * pitch + (size_t)x * 3u;
        after = sv_fx_lines_at(in, ink, h, pitch, x + 1, y);
        if (x > 0 && (here || (before && after))) {   /* a drawn column, or what shows between two of them: half of it, half of the pixel to its right */
          sv_fx_mix(out + (size_t)y * pitch + (size_t)x * 3u, p, p + 3, p + 3);
          ++blended;
        }
      }
      blended += (size_t)sv_fx_blend_edge(in, out, ink, w, h, pitch, 0, y, 1) + (size_t)sv_fx_blend_edge(in, out, ink, w, h, pitch, w - 1, y, -1);
    }
  }
  return blended + sv_fx_blend_dots(in, out, w, h, pitch);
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
