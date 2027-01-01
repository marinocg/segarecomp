// The adapter's video part (X, VDP): two frame buffers of 128 KiB, a palette of 256 colours and
// four ways to read a line from the buffer. Its picture is laid over or under the Genesis one.
#include "machine.h"

enum { MODE, SHIFT, FILL_LENGTH, FILL_ADDRESS, FILL_DATA, CONTROL };
enum { LINE = GENESIS_NTSC_MASTER_TICKS_PER_LINE, LINES = GENESIS_NTSC_LINES_PER_FRAME, ACTIVE = 2560 };

static int blanked(uint64_t master) { return master / LINE % LINES >= S32X_HEIGHT; }

uint16_t s32x_video_register(s32x_machine *m, uint32_t at, uint64_t master) {
  const unsigned n = (at & 15) >> 1;
  if (n == MODE)
    return m->vdp[MODE] | 0x8000; // the television's system, NTSC
  if (n != CONTROL)
    return n < CONTROL ? m->vdp[n] : 0;
  const int v = blanked(master), h = master % LINE >= ACTIVE;
  const unsigned mode = m->vdp[MODE] & 3;
  return (uint16_t)(v << 15 | h << 14 | (v || h || !mode || mode == 2) << 13 | (master < m->fill_until) << 1 |
                    m->select);
}

// A fill keeps the frame buffer for 7 cycles and 3 for each word. Programs give the other processor its work and count on this time.
static void fill(s32x_machine *m, uint64_t master) {
  uint8_t *p = m->frame[m->select ^ 1];
  uint16_t at = m->vdp[FILL_ADDRESS];
  for (unsigned n = (m->vdp[FILL_LENGTH] & 0xffu) + 1; n; --n) {
    s32x_put(p + 2u * at, 2, m->vdp[FILL_DATA]);
    at = (uint16_t)((at & 0xff00u) | ((at + 1) & 0xffu)); // stays in its page
  }
  m->vdp[FILL_ADDRESS] = at;
  m->fill_until = (master > m->fill_until ? master : m->fill_until) + (7u + 3u * ((m->vdp[FILL_LENGTH] & 0xffu) + 1)) * 7u / 3u;
}

void s32x_video_write(s32x_machine *m, uint32_t at, unsigned width, uint32_t value, uint64_t master) {
  const unsigned n = (at & 15) >> 1;
  const uint16_t old = m->vdp[n];
  const uint16_t v = (uint16_t)(width == 2 ? value : at & 1 ? (old & 0xff00u) | (value & 0xffu) : (old & 0xffu) | (value & 0xffu) << 8);
  switch (n) {
  case MODE:
    m->vdp[MODE] = v & 0xc3;
    // A change of mode is for the next line; a blank picture also shows the buffer asked for.
    if (!(v & 3))
      m->select = m->select_next;
    break;
  case SHIFT: m->vdp[SHIFT] = v & 1; break;
  case FILL_LENGTH: m->vdp[FILL_LENGTH] = v & 0xff; break;
  case FILL_ADDRESS: m->vdp[FILL_ADDRESS] = v; break;
  case FILL_DATA:
    m->vdp[FILL_DATA] = v;
    fill(m, master);
    break;
  case CONTROL:
    m->select_next = v & 1;
    if (blanked(master) || !(m->vdp[MODE] & 3))
      m->select = m->select_next;
  }
}

// Bytes of zero are not stored in the overwrite image, and a single one nowhere.
void s32x_frame_write(s32x_machine *m, uint32_t at, unsigned width, uint32_t v) {
  uint8_t *p = m->frame[m->select ^ 1] + (at & (S32X_FRAME - 1));
  if (width > 1 && !(at & S32X_FRAME)) {
    s32x_put(p, width, v);
    return;
  }
  for (unsigned i = width; i--; v >>= 8)
    if (v & 0xff)
      p[i] = (uint8_t)v;
}

void s32x_video_blank(s32x_machine *m) { m->select = m->select_next; }

void s32x_video_line(s32x_machine *m, unsigned line) {
  const unsigned mode = m->vdp[MODE] & 3;
  const uint8_t *p = m->frame[m->select];
  uint16_t *out = m->layer[line];
  uint32_t at = s32x_be(p + 2 * line, 2) * 2;
  m->layer_on[line] = mode != 0;
  m->layer_invert[line] = (m->vdp[MODE] & 0x80) != 0;
  if (mode == 1) {
    at += m->vdp[SHIFT] & 1u;
    for (unsigned x = 0; x < S32X_WIDTH; ++x)
      out[x] = m->palette[p[(at + x) & (S32X_FRAME - 1)]];
  } else if (mode == 2) {
    for (unsigned x = 0; x < S32X_WIDTH; ++x)
      out[x] = (uint16_t)s32x_be(p + ((at + 2 * x) & (S32X_FRAME - 1)), 2);
  } else if (mode == 3) {
    for (unsigned x = 0; x < S32X_WIDTH; at += 2) {
      const uint8_t *run = p + (at & (S32X_FRAME - 1));
      const uint16_t colour = m->palette[run[1]];
      for (unsigned n = run[0] + 1u; n && x < S32X_WIDTH; --n)
        out[x++] = colour;
    }
  }
}

static void rgb(uint8_t *out, uint16_t c) {
  for (unsigned i = 0; i < 3; ++i) {
    const unsigned v = (c >> (5 * i)) & 31;
    out[i] = (uint8_t)(v << 3 | v >> 2);
  }
}

// X, priority: a colour's top bit puts its pixel in front of the Genesis picture, or behind it
// when the mode register turns the meaning round. Behind, it still shows where the Genesis has
// only its background colour.
void s32x_compose(s32x_machine *m) {
  const GenesisFrameArtifact *f = &m->genesis_frame;
  const unsigned width = GENESIS_FRAME_ARTIFACT_WIDTH(f), height = GENESIS_FRAME_ARTIFACT_HEIGHT(f);
  for (unsigned y = 0; y < S32X_HEIGHT; ++y) {
    uint8_t row[GENESIS_FRAME_MAX_WIDTH * 3];
    const uint8_t *layer = 0;
    const unsigned from = height > S32X_HEIGHT ? y * height / S32X_HEIGHT : y;
    if (m->genesis_frame_ok && from < height) {
      genesis_vdp_frame_row_rgb888(f, from, row);
      layer = m->genesis_aux.layer + from * width;
    } else
      memset(row, 0, sizeof row);
    for (unsigned x = 0; x < S32X_WIDTH; ++x) {
      const unsigned gx = width == S32X_WIDTH ? x : x * width / S32X_WIDTH;
      const uint16_t c = m->layer[y][x];
      const int front = (c >> 15) ^ m->layer_invert[y];
      if (m->layer_on[y] && (front || !layer || layer[gx] == GENESIS_VDP_LAYER_BACKDROP))
        rgb(m->picture[y][x], c);
      else
        memcpy(m->picture[y][x], row + 3 * gx, 3);
    }
  }
}
