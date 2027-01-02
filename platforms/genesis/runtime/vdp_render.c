/* SEG-007-T049 checkpoint C1: tile-pattern and palette decoding.
 * See vdp_render.h for the cited public sources and the labeled project
 * channel-scaling policy this file implements. */

#include "vdp_render.h"
#include "virtual_sprite.h" /* SEG-140-T008: constants only (host flags, statuses, reasons); the compositor itself is the adapter's */

#include <stddef.h>
#include <string.h>

int genesis_vdp_decode_tile_pixel(const uint8_t tile[GENESIS_VDP_TILE_BYTES], unsigned row,
                                   unsigned col, uint8_t *index_out) {
  if (tile == NULL || index_out == NULL) {
    return -1;
  }
  if (row >= GENESIS_VDP_TILE_HEIGHT || col >= GENESIS_VDP_TILE_WIDTH) {
    return -1;
  }
  /* GTO1 pp. 53-54: 4 bytes per row, high nibble = left pixel (even column),
   * low nibble = right pixel (odd column). */
  unsigned byte_index = row * 4U + (col / 2U);
  uint8_t byte_value = tile[byte_index];
  uint8_t nibble = (col % 2U == 0U) ? (uint8_t)(byte_value >> 4) : (uint8_t)(byte_value & 0x0FU);
  *index_out = (uint8_t)(nibble & 0x0FU);
  return 0;
}

int genesis_vdp_decode_tile(const uint8_t tile[GENESIS_VDP_TILE_BYTES],
                             uint8_t indices_out[GENESIS_VDP_TILE_WIDTH * GENESIS_VDP_TILE_HEIGHT]) {
  if (tile == NULL || indices_out == NULL) {
    return -1;
  }
  for (unsigned row = 0; row < GENESIS_VDP_TILE_HEIGHT; ++row) {
    for (unsigned col = 0; col < GENESIS_VDP_TILE_WIDTH; ++col) {
      uint8_t index_value = 0;
      /* Bounds are fixed and already validated by the loop ranges above;
       * this call can only fail on NULL, already excluded. */
      (void)genesis_vdp_decode_tile_pixel(tile, row, col, &index_value);
      indices_out[row * GENESIS_VDP_TILE_WIDTH + col] = index_value;
    }
  }
  return 0;
}

/* value is a 3-bit channel (0-7); scaled to 0-255 by value * 255 / 7, the
 * labeled project compatibility policy documented in vdp_render.h. */
static uint8_t genesis_vdp_scale_3bit_channel(uint8_t value) {
  return (uint8_t)((unsigned)(value & 0x07U) * 255U / 7U);
}

GenesisRgb888 genesis_vdp_decode_cram_word(uint16_t raw_word) {
  /* ----BBB-GGG-RRR- : bits 11-9 = Blue, bits 7-5 = Green, bits 3-1 = Red.
   * See vdp_render.h for the cited, cross-corroborated bit layout. */
  uint8_t blue3 = (uint8_t)((raw_word >> 9) & 0x07U);
  uint8_t green3 = (uint8_t)((raw_word >> 5) & 0x07U);
  uint8_t red3 = (uint8_t)((raw_word >> 1) & 0x07U);
  GenesisRgb888 color;
  color.r = genesis_vdp_scale_3bit_channel(red3);
  color.g = genesis_vdp_scale_3bit_channel(green3);
  color.b = genesis_vdp_scale_3bit_channel(blue3);
  return color;
}

int genesis_vdp_decode_cram_entry(const uint8_t cram[GENESIS_VDP_CRAM_BYTES], unsigned entry_index,
                                   GenesisRgb888 *color_out) {
  if (cram == NULL || color_out == NULL) {
    return -1;
  }
  if (entry_index >= GENESIS_VDP_CRAM_ENTRY_COUNT) {
    return -1;
  }
  unsigned byte_offset = entry_index * 2U;
  /* GenesisVdpState.cram is documented as big-endian halfword order. */
  uint16_t raw_word = (uint16_t)(((uint16_t)cram[byte_offset] << 8) | (uint16_t)cram[byte_offset + 1U]);
  *color_out = genesis_vdp_decode_cram_word(raw_word);
  return 0;
}

/* SEG-153-T057: one 0-14 output level (shadow c, normal 2c, highlight c + 7 of a 3-bit channel c) on the same linear
 * scale as genesis_vdp_scale_3bit_channel (level * 255 / 14 == c * 255 / 7 for every normal level). */
static uint8_t genesis_vdp_scale_level(unsigned level) { return (uint8_t)(level * 255U / 14U); }

static uint8_t genesis_vdp_intensity_channel(uint8_t value3, unsigned intensity) {
  const unsigned c = (unsigned)(value3 & 0x07U);
  if (intensity == GENESIS_VDP_PIXEL_SHADOW) return genesis_vdp_scale_level(c);
  if (intensity == GENESIS_VDP_PIXEL_HIGHLIGHT) return genesis_vdp_scale_level(c + 7U);
  return genesis_vdp_scale_level(2U * c);
}

GenesisRgb888 genesis_vdp_decode_cram_word_intensity(uint16_t raw_word, unsigned intensity) {
  GenesisRgb888 color;
  color.r = genesis_vdp_intensity_channel((uint8_t)((raw_word >> 1) & 0x07U), intensity);
  color.g = genesis_vdp_intensity_channel((uint8_t)((raw_word >> 5) & 0x07U), intensity);
  color.b = genesis_vdp_intensity_channel((uint8_t)((raw_word >> 9) & 0x07U), intensity);
  return color;
}

int genesis_vdp_shadow_highlight_enabled(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  return registers != NULL && (registers[12] & GENESIS_VDP_REG12_STE_BIT) != 0U;
}

int genesis_vdp_decode_pixel(const uint8_t cram[GENESIS_VDP_CRAM_BYTES], unsigned pixel, GenesisRgb888 *color_out) {
  const unsigned intensity = pixel & GENESIS_VDP_PIXEL_INTENSITY_MASK;
  const unsigned index = pixel & GENESIS_VDP_PIXEL_INDEX_MASK;
  if (cram == NULL || color_out == NULL || pixel > 0xFFU || intensity == GENESIS_VDP_PIXEL_INTENSITY_MASK) return -1;
  if (intensity == 0U) return genesis_vdp_decode_cram_entry(cram, index, color_out);
  *color_out = genesis_vdp_decode_cram_word_intensity((uint16_t)(((uint16_t)cram[index * 2U] << 8) | (uint16_t)cram[index * 2U + 1U]), intensity);
  return 0;
}

/* --- SEG-007-T049 checkpoint C2 (generalized by SEG-055): plane/nametable addressing and bound
 * scrolling behavior. See vdp_render.h for the cited public sources. --- */

/* Decodes one register #16 width/height field value (0-3) into a cell
 * count. Returns 0 and writes `*cells_out` (32/64/128) on success; returns
 * a negative value for the reserved field value
 * GENESIS_VDP_PLANE_SIZE_RESERVED_FIELD. */
static int genesis_vdp_decode_plane_size_field(unsigned field, unsigned *cells_out) {
  switch (field) {
    case 0U:
      *cells_out = 32U;
      return 0;
    case 1U:
      *cells_out = 64U;
      return 0;
    case 3U:
      *cells_out = 128U;
      return 0;
    default:
      /* field == GENESIS_VDP_PLANE_SIZE_RESERVED_FIELD (2): reserved. */
      return -1;
  }
}

int genesis_vdp_decode_plane_size(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                   unsigned *width_cells_out, unsigned *height_cells_out) {
  if (registers == NULL || width_cells_out == NULL || height_cells_out == NULL) {
    return -1;
  }
  uint16_t reg16 = registers[16];
  unsigned width_field = (unsigned)(reg16 & 0x03U);
  unsigned height_field = (unsigned)((reg16 >> 4) & 0x03U);
  unsigned width_cells = 0U;
  unsigned height_cells = 0U;
  if (genesis_vdp_decode_plane_size_field(width_field, &width_cells) != 0) {
    return -1;
  }
  if (genesis_vdp_decode_plane_size_field(height_field, &height_cells) != 0) {
    return -1;
  }
  if (width_cells * height_cells > GENESIS_VDP_PLANE_MAX_CELLS) {
    return -1;
  }
  *width_cells_out = width_cells;
  *height_cells_out = height_cells;
  return 0;
}

int genesis_vdp_plane_base_address(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                    GenesisVdpPlaneSelector plane, uint32_t *base_addr_out) {
  if (registers == NULL || base_addr_out == NULL) {
    return -1;
  }
  if (plane == GENESIS_VDP_PLANE_A) {
    /* Register #2 bits 5-3 = SA15-13. */
    *base_addr_out = ((uint32_t)registers[2] << 10) & 0xE000U;
    return 0;
  }
  if (plane == GENESIS_VDP_PLANE_B) {
    /* Register #4 bits 2-0 = SB15-13 (see vdp_render.h's discrepancy note). */
    *base_addr_out = ((uint32_t)registers[4] << 13) & 0xE000U;
    return 0;
  }
  return -1;
}

GenesisVdpNametableEntry genesis_vdp_decode_nametable_word(uint16_t raw_word) {
  GenesisVdpNametableEntry entry;
  entry.tile_index = (uint16_t)(raw_word & GENESIS_VDP_TILE_INDEX_MASK);
  entry.h_flip = (uint8_t)((raw_word >> 11) & 0x01U);
  entry.v_flip = (uint8_t)((raw_word >> 12) & 0x01U);
  entry.palette = (uint8_t)((raw_word >> 13) & 0x03U);
  entry.priority = (uint8_t)((raw_word >> 15) & 0x01U);
  return entry;
}

int genesis_vdp_nametable_cell_address(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                        GenesisVdpPlaneSelector plane, unsigned cell_col,
                                        unsigned cell_row, uint32_t *addr_out) {
  if (registers == NULL || addr_out == NULL) {
    return -1;
  }
  unsigned width_cells = 0U;
  unsigned height_cells = 0U;
  if (genesis_vdp_decode_plane_size(registers, &width_cells, &height_cells) != 0) {
    return -1;
  }
  if (cell_col >= width_cells || cell_row >= height_cells) {
    return -1;
  }
  uint32_t base_addr = 0U;
  if (genesis_vdp_plane_base_address(registers, plane, &base_addr) != 0) {
    return -1;
  }
  uint32_t cell_index = (uint32_t)cell_row * (uint32_t)width_cells + (uint32_t)cell_col;
  uint32_t addr = base_addr + cell_index * 2U;
  if (addr + 1U >= GENESIS_VDP_VRAM_BYTES) {
    return -1;
  }
  *addr_out = addr;
  return 0;
}

int genesis_vdp_read_nametable_entry(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                                      const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                      GenesisVdpPlaneSelector plane, unsigned cell_col,
                                      unsigned cell_row, GenesisVdpNametableEntry *entry_out) {
  if (vram == NULL || entry_out == NULL) {
    return -1;
  }
  uint32_t addr = 0U;
  if (genesis_vdp_nametable_cell_address(registers, plane, cell_col, cell_row, &addr) != 0) {
    return -1;
  }
  uint16_t raw_word = (uint16_t)(((uint16_t)vram[addr] << 8) | (uint16_t)vram[addr + 1U]);
  *entry_out = genesis_vdp_decode_nametable_word(raw_word);
  return 0;
}

int genesis_vdp_mode_is_mode5(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  if (registers == NULL) {
    return 0;
  }
  return (int)((registers[1] & GENESIS_VDP_REG1_MODE5_BIT) != 0U);
}

int genesis_vdp_hres_is_h40(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  if (registers == NULL) {
    return 0;
  }
  int rs0 = (registers[12] & GENESIS_VDP_REG12_RS0_BIT) != 0U;
  int rs1 = (registers[12] & GENESIS_VDP_REG12_RS1_BIT) != 0U;
  return (int)(rs0 && rs1);
}

/* SEG-055: H32 is the documented `00` RS1/RS0 combination; the mixed `01`/`10` combinations are reserved. */
int genesis_vdp_hres_is_h32(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  if (registers == NULL) {
    return 0;
  }
  return (int)((registers[12] & (GENESIS_VDP_REG12_RS0_BIT | GENESIS_VDP_REG12_RS1_BIT)) == 0U);
}

int genesis_vdp_interlace_is_none(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  if (registers == NULL) {
    return 0;
  }
  int lsm1 = (registers[12] & GENESIS_VDP_REG12_LSM1_BIT) != 0U;
  int lsm0 = (registers[12] & GENESIS_VDP_REG12_LSM0_BIT) != 0U;
  return (int)(!lsm1 && !lsm0);
}

/* SEG-055: interlace mode 2 ("double resolution", 8x16 cells) is LSM1 = LSM0 = 1. */
int genesis_vdp_interlace_is_mode2(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  if (registers == NULL) {
    return 0;
  }
  int lsm1 = (registers[12] & GENESIS_VDP_REG12_LSM1_BIT) != 0U;
  int lsm0 = (registers[12] & GENESIS_VDP_REG12_LSM0_BIT) != 0U;
  return (int)(lsm1 && lsm0);
}

static int genesis_vdp_field_geometry(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT], unsigned field_lines,
                                      GenesisVdpDisplayGeometry *geometry_out);

int genesis_vdp_display_geometry(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                  GenesisVdpDisplayGeometry *geometry_out) {
  return genesis_vdp_field_geometry(registers, 0U, geometry_out);
}

/* `field_lines`: 0 = the 60 Hz display; 224 or 240 = a 50 Hz display with that many active lines (SEG-154-T009, ADR 0371). */
static int genesis_vdp_field_geometry(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT], unsigned field_lines,
                                      GenesisVdpDisplayGeometry *geometry_out) {
  if (registers == NULL || geometry_out == NULL) {
    return -1;
  }
  if (!genesis_vdp_mode_is_mode5(registers)) {
    return -1;
  }
  /* Register #1 bit 3 (M2) selects the 30-cell (240-line) display, which exists only on 50 Hz consoles; the NTSC
   * schedule here has 224 active lines, so the combination is not representable and stays rejected. A 50 Hz host passes
   * the number of lines its display latched instead. */
  if (field_lines != 0U && field_lines != 224U && field_lines != 240U) return -1;
  if (field_lines == 0U && (registers[1] & GENESIS_VDP_REG1_V30_BIT) != 0U) {
    return -1;
  }
  const int h40 = genesis_vdp_hres_is_h40(registers);
  if (!h40 && !genesis_vdp_hres_is_h32(registers)) {
    return -1; /* RS0/RS1 reserved combination. */
  }
  const int im2 = genesis_vdp_interlace_is_mode2(registers);
  if (!im2 && !genesis_vdp_interlace_is_none(registers)) {
    return -1; /* interlace mode 1 and the reserved LSM combination are not implemented. */
  }
  if (im2 && field_lines == 240U) return -1; /* 480 rows: larger than an artifact */
  geometry_out->h40 = (unsigned)h40;
  geometry_out->im2 = (unsigned)im2;
  geometry_out->width = h40 ? 320U : 256U;
  geometry_out->height = im2 ? 448U : field_lines == 240U ? 240U : 224U;
  geometry_out->cell_height = im2 ? 16U : 8U;
  return 0;
}

int genesis_vdp_hscroll_mode_is_fullscreen(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  if (registers == NULL) {
    return 0;
  }
  return (int)((registers[11] & GENESIS_VDP_HSCROLL_MODE_MASK) == GENESIS_VDP_HSCROLL_MODE_FULLSCREEN);
}

/* SEG-007-T050: see vdp_render.h's dedicated "line" horizontal-scroll-mode
 * citation for the public sources. */
int genesis_vdp_hscroll_mode_is_line(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  if (registers == NULL) {
    return 0;
  }
  return (int)((registers[11] & GENESIS_VDP_HSCROLL_MODE_MASK) == GENESIS_VDP_HSCROLL_MODE_LINE);
}

/* SEG-055: register #11 bits 1-0 == `10`: one horizontal-scroll entry per 8-line cell row. */
int genesis_vdp_hscroll_mode_is_cell(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  if (registers == NULL) {
    return 0;
  }
  return (int)((registers[11] & GENESIS_VDP_HSCROLL_MODE_MASK) == GENESIS_VDP_HSCROLL_MODE_CELL);
}

int genesis_vdp_vscroll_mode_is_2cell(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  if (registers == NULL) {
    return 0;
  }
  return (int)(((registers[11] >> 2) & 0x01U) == 1U);
}

/* Sign-extends the documented low-`bits` two's-complement h/v scroll field
 * of a raw 16-bit scroll word into a plain signed value. Horizontal and
 * ordinary vertical scroll are 10 bits (-512..511); interlace mode 2 vertical
 * scroll is 11 bits (-1024..1023). */
static int32_t genesis_vdp_sign_extend_scroll_bits(uint16_t raw_word, unsigned bits) {
  const uint32_t mask = (1U << bits) - 1U;
  const uint32_t sign = 1U << (bits - 1U);
  uint32_t masked = (uint32_t)raw_word & mask;
  if ((masked & sign) != 0U) {
    return (int32_t)masked - (int32_t)(1U << bits);
  }
  return (int32_t)masked;
}

/* Horizontal-scroll table entry index for one OUTPUT row (SEG-055). The table is indexed by FIELD line: output row
 * `row` in interlace mode 2 belongs to field line `row / 2`. Mode `00` always uses entry 0, `10` the first line of
 * each 8-line group, `11` the line itself; the prohibited mode `01` fails closed. */
static int genesis_vdp_hscroll_table_entry(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT], unsigned row,
                                           uint32_t *entry_out) {
  const int im2 = genesis_vdp_interlace_is_mode2(registers);
  const unsigned field_line = im2 ? row / 2U : row;
  if (genesis_vdp_hscroll_mode_is_fullscreen(registers)) {
    *entry_out = 0U;
    return 0;
  }
  if (!genesis_vdp_hscroll_mode_is_line(registers) && !genesis_vdp_hscroll_mode_is_cell(registers)) {
    return -1;
  }
  /* Reject untrusted off-display values before converting them into table-row arithmetic, which would otherwise
   * permit unsigned multiplication to wrap and alias a valid VRAM row. */
  if (field_line >= GENESIS_FRAME_HEIGHT) {
    return -1;
  }
  *entry_out = genesis_vdp_hscroll_mode_is_cell(registers) ? (uint32_t)(field_line & ~7U) : (uint32_t)field_line;
  return 0;
}

int genesis_vdp_read_hscroll(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                              const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                              GenesisVdpPlaneSelector plane, unsigned screen_y,
                              int32_t *value_out) {
  if (vram == NULL || registers == NULL || value_out == NULL) {
    return -1;
  }
  if (plane != GENESIS_VDP_PLANE_A && plane != GENESIS_VDP_PLANE_B) {
    return -1;
  }
  uint32_t row;
  if (genesis_vdp_hscroll_table_entry(registers, screen_y, &row) != 0) {
    return -1;
  }
  /* Register #13 bits 5-0 = HS15-10. */
  uint32_t table_base = ((uint32_t)(registers[13] & 0x3FU)) << 10;
  uint32_t offset = (plane == GENESIS_VDP_PLANE_A) ? 0U : 2U;
  uint32_t addr = table_base + row * GENESIS_VDP_HSCROLL_TABLE_ROW_BYTES + offset;
  if (addr + 1U >= GENESIS_VDP_VRAM_BYTES) {
    return -1;
  }
  uint16_t raw_word = (uint16_t)(((uint16_t)vram[addr] << 8) | (uint16_t)vram[addr + 1U]);
  *value_out = genesis_vdp_sign_extend_scroll_bits(raw_word, GENESIS_VDP_HSCROLL_VSCROLL_SIGN_BITS);
  return 0;
}

int genesis_vdp_read_vscroll(const uint8_t vsram[GENESIS_VDP_VSRAM_BYTES],
                              const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                              GenesisVdpPlaneSelector plane, unsigned screen_cell_col,
                              int32_t *value_out) {
  if (vsram == NULL || registers == NULL || value_out == NULL) {
    return -1;
  }
  if (plane != GENESIS_VDP_PLANE_A && plane != GENESIS_VDP_PLANE_B) {
    return -1;
  }
  unsigned offset = (plane == GENESIS_VDP_PLANE_A) ? 0U : 2U;
  if (genesis_vdp_vscroll_mode_is_2cell(registers)) {
    unsigned group = screen_cell_col / 2U;
    if (group >= GENESIS_VDP_VSRAM_GROUP_COUNT) {
      return -1;
    }
    offset += group * GENESIS_VDP_VSRAM_GROUP_BYTES;
  }
  if (offset + 1U >= GENESIS_VDP_VSRAM_BYTES) {
    return -1;
  }
  uint16_t raw_word = (uint16_t)(((uint16_t)vsram[offset] << 8) | (uint16_t)vsram[offset + 1U]);
  *value_out = genesis_vdp_sign_extend_scroll_bits(
      raw_word, genesis_vdp_interlace_is_mode2(registers) ? GENESIS_VDP_VSCROLL_IM2_SIGN_BITS
                                                           : GENESIS_VDP_HSCROLL_VSCROLL_SIGN_BITS);
  return 0;
}

/* True (always non-negative, wrap-around) modulo: -1 % 320 == 319, not -1. */
static unsigned genesis_vdp_wrap_coordinate(int64_t value, unsigned dimension_px) {
  int64_t dim = (int64_t)dimension_px;
  int64_t wrapped = value % dim;
  if (wrapped < 0) {
    wrapped += dim;
  }
  return (unsigned)wrapped;
}

unsigned genesis_vdp_plane_x(unsigned screen_x, int32_t hscroll, unsigned plane_width_px) {
  /* Documented subtraction direction -- see vdp_render.h citations. */
  int64_t value = (int64_t)screen_x - (int64_t)hscroll;
  return genesis_vdp_wrap_coordinate(value, plane_width_px);
}

unsigned genesis_vdp_plane_y(unsigned screen_y, int32_t vscroll, unsigned plane_height_px) {
  /* Documented addition direction -- see vdp_render.h citations. */
  int64_t value = (int64_t)screen_y + (int64_t)vscroll;
  return genesis_vdp_wrap_coordinate(value, plane_height_px);
}

int genesis_vdp_resolve_plane_pixel(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                                     const uint8_t vsram[GENESIS_VDP_VSRAM_BYTES],
                                     const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                     GenesisVdpPlaneSelector plane, unsigned screen_x,
                                     unsigned screen_y, GenesisVdpPlanePixelLocation *location_out) {
  if (vram == NULL || vsram == NULL || registers == NULL || location_out == NULL) {
    return -1;
  }
  if (plane != GENESIS_VDP_PLANE_A && plane != GENESIS_VDP_PLANE_B) {
    return -1;
  }
  GenesisVdpDisplayGeometry geometry;
  if (genesis_vdp_display_geometry(registers, &geometry) != 0) {
    return -1;
  }
  unsigned width_cells = 0U;
  unsigned height_cells = 0U;
  if (genesis_vdp_decode_plane_size(registers, &width_cells, &height_cells) != 0) {
    return -1;
  }
  unsigned width_px = width_cells * GENESIS_VDP_TILE_WIDTH;
  unsigned height_px = height_cells * geometry.cell_height;

  int32_t hscroll = 0;
  if (genesis_vdp_read_hscroll(vram, registers, plane, screen_y, &hscroll) != 0) {
    return -1;
  }
  int32_t vscroll = 0;
  const unsigned fine = genesis_vdp_vscroll_mode_is_2cell(registers) ? (unsigned)hscroll & 15U : 0U;   /* ADR 0380: the column groups move with the fine horizontal scroll */
  if (screen_x < fine) {   /* the partly shown column: H40 = the last entries of both planes ANDed, H32 = 0 */
    int32_t a = 0, b = 0;
    if (geometry.h40 && (genesis_vdp_read_vscroll(vsram, registers, GENESIS_VDP_PLANE_A, (GENESIS_VDP_VSRAM_GROUP_COUNT - 1U) * 2U, &a) != 0 ||
                         genesis_vdp_read_vscroll(vsram, registers, GENESIS_VDP_PLANE_B, (GENESIS_VDP_VSRAM_GROUP_COUNT - 1U) * 2U, &b) != 0)) return -1;
    vscroll = a & b;
  } else if (genesis_vdp_read_vscroll(vsram, registers, plane, (screen_x - fine) / GENESIS_VDP_TILE_WIDTH, &vscroll) != 0) {
    return -1;
  }

  unsigned plane_x = genesis_vdp_plane_x(screen_x, hscroll, width_px);
  unsigned plane_y = genesis_vdp_plane_y(screen_y, vscroll, height_px);
  unsigned cell_col = plane_x / GENESIS_VDP_TILE_WIDTH;
  unsigned cell_row = plane_y / geometry.cell_height;

  GenesisVdpNametableEntry entry;
  if (genesis_vdp_read_nametable_entry(vram, registers, plane, cell_col, cell_row, &entry) != 0) {
    return -1;
  }

  location_out->cell_col = cell_col;
  location_out->cell_row = cell_row;
  location_out->tile_x = plane_x % GENESIS_VDP_TILE_WIDTH;
  location_out->tile_y = plane_y % geometry.cell_height;
  location_out->entry = entry;
  return 0;
}

/* --- SEG-007-T049 checkpoint C3 (generalized by SEG-055): sprite-attribute-table decoding and
 * placement. See vdp_render.h for the cited public sources. --- */

static unsigned genesis_vdp_sat_max_sprites(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  return genesis_vdp_hres_is_h40(registers) ? GENESIS_VDP_SAT_H40_MAX_SPRITES : GENESIS_VDP_SAT_H32_MAX_SPRITES;
}

int genesis_vdp_sat_base_address(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                  uint32_t *base_addr_out) {
  if (registers == NULL || base_addr_out == NULL) {
    return -1;
  }
  if (genesis_vdp_hres_is_h40(registers)) {
    /* H40: register #5 bit 0 is ignored -- 1024-byte SAT-base granularity (the 80-entry table is 640 bytes). */
    *base_addr_out = ((uint32_t)registers[5] << 9) & GENESIS_VDP_REG5_SAT_BASE_H40_MASK;
    return 0;
  }
  if (genesis_vdp_hres_is_h32(registers)) {
    /* H32: all of register #5 bits 6-0 are significant -- 512-byte granularity (the 64-entry table is 512 bytes). */
    *base_addr_out = ((uint32_t)registers[5] << 9) & GENESIS_VDP_REG5_SAT_BASE_H32_MASK;
    return 0;
  }
  return -1; /* reserved RS0/RS1 combination */
}

GenesisVdpSpriteEntry genesis_vdp_decode_sprite_entry_ex(const uint8_t raw[GENESIS_VDP_SPRITE_ENTRY_BYTES],
                                                         int interlace_mode2) {
  GenesisVdpSpriteEntry entry;
  uint16_t word0 = (uint16_t)(((uint16_t)raw[0] << 8) | (uint16_t)raw[1]);
  uint8_t size_byte = raw[2];
  uint8_t link_byte = raw[3];
  uint16_t word4 = (uint16_t)(((uint16_t)raw[4] << 8) | (uint16_t)raw[5]);
  uint16_t word6 = (uint16_t)(((uint16_t)raw[6] << 8) | (uint16_t)raw[7]);

  /* Interlace mode 2 doubles the vertical coordinate system: the Y field is 10 bits and its bias is 2 * 128. */
  uint16_t raw_y = (uint16_t)(word0 & (interlace_mode2 ? GENESIS_VDP_SPRITE_Y_MASK_IM2 : GENESIS_VDP_SPRITE_Y_MASK));
  uint16_t raw_x = (uint16_t)(word6 & GENESIS_VDP_SPRITE_X_MASK);
  entry.y = (int32_t)raw_y - (interlace_mode2 ? 2 * GENESIS_VDP_SPRITE_COORD_BIAS : GENESIS_VDP_SPRITE_COORD_BIAS);
  entry.x = (int32_t)raw_x - GENESIS_VDP_SPRITE_COORD_BIAS;

  entry.width_cells = (unsigned)((size_byte >> 2) & 0x03U) + 1U;
  entry.height_cells = (unsigned)(size_byte & 0x03U) + 1U;
  entry.link = (unsigned)(link_byte & GENESIS_VDP_SPRITE_LINK_MASK);

  entry.tile_index = (uint16_t)(word4 & GENESIS_VDP_TILE_INDEX_MASK);
  entry.h_flip = (uint8_t)((word4 >> 11) & 0x01U);
  entry.v_flip = (uint8_t)((word4 >> 12) & 0x01U);
  entry.palette = (uint8_t)((word4 >> 13) & 0x03U);
  entry.priority = (uint8_t)((word4 >> 15) & 0x01U);
  entry.interlace_mode2 = (uint8_t)(interlace_mode2 ? 1U : 0U);
  return entry;
}

GenesisVdpSpriteEntry genesis_vdp_decode_sprite_entry(
    const uint8_t raw[GENESIS_VDP_SPRITE_ENTRY_BYTES]) {
  return genesis_vdp_decode_sprite_entry_ex(raw, 0);
}

int genesis_vdp_read_sprite_entry(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                                   const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                   unsigned sprite_index, GenesisVdpSpriteEntry *entry_out) {
  if (vram == NULL || registers == NULL || entry_out == NULL) {
    return -1;
  }
  uint32_t sat_base = 0U;
  if (genesis_vdp_sat_base_address(registers, &sat_base) != 0) {
    return -1;
  }
  if (sprite_index >= genesis_vdp_sat_max_sprites(registers)) {
    return -1;
  }
  uint32_t addr = sat_base + (uint32_t)sprite_index * GENESIS_VDP_SPRITE_ENTRY_BYTES;
  if (addr + GENESIS_VDP_SPRITE_ENTRY_BYTES > GENESIS_VDP_VRAM_BYTES) {
    return -1;
  }
  *entry_out = genesis_vdp_decode_sprite_entry_ex(&vram[addr], genesis_vdp_interlace_is_mode2(registers));
  return 0;
}

int genesis_vdp_sat_traverse(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                              const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                              unsigned visited_out[GENESIS_VDP_SAT_H40_MAX_SPRITES],
                              unsigned *visited_count_out) {
  if (vram == NULL || registers == NULL || visited_out == NULL || visited_count_out == NULL) {
    return -1;
  }
  const unsigned max_sprites = genesis_vdp_sat_max_sprites(registers);

  unsigned visited_flags[GENESIS_VDP_SAT_H40_MAX_SPRITES];
  for (unsigned i = 0; i < GENESIS_VDP_SAT_H40_MAX_SPRITES; ++i) {
    visited_flags[i] = 0U;
  }

  unsigned count = 0U;
  unsigned current = 0U; /* Sprite 0 is always first (see citation). */

  for (unsigned step = 0; step < max_sprites; ++step) {
    if (visited_flags[current] != 0U) {
      /* Cycle defense: this index was already visited earlier in this same
       * traversal. Stop rather than looping forever (project-added
       * defensive bound; see the traversal-order citation above). */
      break;
    }
    GenesisVdpSpriteEntry entry;
    if (genesis_vdp_read_sprite_entry(vram, registers, current, &entry) != 0) {
      if (count == 0U) {
        /* Reading sprite index 0 itself failed: a genuine error. */
        return -1;
      }
      break;
    }
    visited_flags[current] = 1U;
    visited_out[count] = current;
    ++count;

    if (entry.link == 0U) {
      break; /* Documented end-of-list. */
    }
    if (entry.link >= max_sprites) {
      /* Out-of-range link for this SAT: treated as implicit end-of-list
       * rather than followed (see citation above). */
      break;
    }
    current = entry.link;
  }

  *visited_count_out = count;
  return 0;
}

static unsigned genesis_vdp_sprite_cell_height_px(const GenesisVdpSpriteEntry *sprite) {
  return sprite->interlace_mode2 ? 2U * GENESIS_VDP_TILE_HEIGHT : GENESIS_VDP_TILE_HEIGHT;
}

int genesis_vdp_sprite_covers_pixel(const GenesisVdpSpriteEntry *sprite, unsigned screen_x,
                                     unsigned screen_y) {
  if (sprite == NULL) {
    return 0;
  }
  int64_t x = (int64_t)screen_x;
  int64_t y = (int64_t)screen_y;
  int64_t width_px = (int64_t)sprite->width_cells * (int64_t)GENESIS_VDP_TILE_WIDTH;
  int64_t height_px = (int64_t)sprite->height_cells * (int64_t)genesis_vdp_sprite_cell_height_px(sprite);
  if (x < sprite->x || x >= sprite->x + width_px) {
    return 0;
  }
  if (y < sprite->y || y >= sprite->y + height_px) {
    return 0;
  }
  return 1;
}

/* The VRAM address of the four bytes that hold row `mirrored_y` of cell column `cell_col` of `sprite`, in sprite-local pattern space
 * (after flipping). In interlace mode 2 a pattern is 8x16 (64 bytes, rows stored consecutively). Every address wraps in the 64 KiB VRAM. */
static inline uint32_t genesis_vdp_sprite_pattern_address(const GenesisVdpSpriteEntry *sprite, unsigned cell_col, unsigned mirrored_y) {
  const unsigned cell_h = genesis_vdp_sprite_cell_height_px(sprite);
  /* Column-major multi-cell tile order (see citation); the 11-bit tile number wraps. */
  const uint32_t tile_offset = (uint32_t)cell_col * (uint32_t)sprite->height_cells + (uint32_t)(mirrored_y / cell_h);
  const uint32_t effective_tile = ((uint32_t)sprite->tile_index + tile_offset) & GENESIS_VDP_TILE_INDEX_MASK;
  const uint32_t tile_bytes = sprite->interlace_mode2 ? 2U * GENESIS_VDP_TILE_BYTES : GENESIS_VDP_TILE_BYTES;
  return (effective_tile * tile_bytes + (mirrored_y % cell_h) * 4U) & (GENESIS_VDP_VRAM_BYTES - 1U);
}

/* One pattern pixel of `sprite` in that space. */
static uint8_t genesis_vdp_sprite_pattern_pixel(const GenesisVdpSpriteEntry *sprite,
                                                const uint8_t vram[GENESIS_VDP_VRAM_BYTES], unsigned mirrored_x,
                                                unsigned mirrored_y) {
  const unsigned tile_col = mirrored_x % GENESIS_VDP_TILE_WIDTH;
  const uint8_t byte_value = vram[genesis_vdp_sprite_pattern_address(sprite, mirrored_x / GENESIS_VDP_TILE_WIDTH, mirrored_y) + tile_col / 2U];
  return (tile_col % 2U == 0U) ? (uint8_t)(byte_value >> 4) : (uint8_t)(byte_value & 0x0FU);
}

int genesis_vdp_resolve_sprite_pixel(const GenesisVdpSpriteEntry *sprite,
                                      const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                                      unsigned screen_x, unsigned screen_y, uint8_t *index_out) {
  if (sprite == NULL || vram == NULL || index_out == NULL) {
    return -1;
  }
  if (!genesis_vdp_sprite_covers_pixel(sprite, screen_x, screen_y)) {
    return -1;
  }

  unsigned width_px = sprite->width_cells * GENESIS_VDP_TILE_WIDTH;
  unsigned height_px = sprite->height_cells * genesis_vdp_sprite_cell_height_px(sprite);

  /* Both are guaranteed in [0, width_px)/[0, height_px) by the covers-check
   * above, since sprite->x/y may be negative but screen_x/y - sprite->x/y
   * cannot be once covered. */
  unsigned local_x = (unsigned)((int64_t)screen_x - sprite->x);
  unsigned local_y = (unsigned)((int64_t)screen_y - sprite->y);

  /* Mirror the whole bounding box before splitting into cell/tile-local
   * coordinates -- see the column-major-order citation above for why this
   * is applied before, not after, the column-major split. */
  unsigned mirrored_x = sprite->h_flip ? (width_px - 1U - local_x) : local_x;
  unsigned mirrored_y = sprite->v_flip ? (height_px - 1U - local_y) : local_y;

  *index_out = genesis_vdp_sprite_pattern_pixel(sprite, vram, mirrored_x, mirrored_y);
  return 0;
}

/* --- SEG-007-T049 checkpoint C4 (generalized by SEG-055): priority/transparency/composition. See
 * vdp_render.h for the cited public sources. --- */

unsigned genesis_vdp_cram_index(unsigned palette, unsigned index) {
  return palette * GENESIS_VDP_PALETTE_LINE_COLORS + index;
}

int genesis_vdp_backdrop_cram_index(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                     unsigned *cram_index_out) {
  if (registers == NULL || cram_index_out == NULL) {
    return -1;
  }
  /* Register #7 bits 5-0: bits 5-4 = palette, bits 3-0 = index -- already
   * exactly palette*16+index once masked together (see citation above). */
  *cram_index_out = (unsigned)(registers[7] & GENESIS_VDP_REG7_BACKDROP_MASK);
  return 0;
}

/* Per-render context: the display geometry, the (frame-constant) plane dimensions and the immutable VRAM. The mutable
 * per-scanline state (registers/VSRAM/CRAM) is passed per row as a GenesisRasterLine. */
typedef struct GenesisVdpRenderContext {
  const uint8_t *vram;
  GenesisVdpDisplayGeometry geometry;
  const GenesisVdpColumnScroll *columns;   /* ADR 0380: presentation only: a provider's values for the column groups VSRAM does not hold, or NULL (every render of the guest's own picture) */
  const uint8_t *suppress;   /* SEG-148-T015: presentation only: GENESIS_SPRITE_SUPPRESS_BYTES, or NULL (every render of the guest's own picture) */
  struct GenesisVdpSpriteList *sprite_list;   /* ADR 0417: the decoded sprite chain of the whole render, or NULL (decoded per row) */
  unsigned vram_version;     /* ADR 0417: changes whenever the caller changes `vram`; it dates `sprite_list` */
  int beside_left, beside_right;   /* produced columns beside the picture (0 in every render of the guest's own picture) */
} GenesisVdpRenderContext;

/* ADR 0417: a pixel of one layer in one byte: bits 3-0 the pattern index (0 = transparent), bits 5-4 the palette line, bit 6 the priority. A transparent plane pixel keeps its
 * cell's palette and priority (shadow/highlight looks at the priority of transparent pixels); a transparent sprite pixel is 0. Eight of them, the pixels of one cell row,
 * are worked on as one 64-bit value whose lowest byte is the leftmost pixel. */
#define GENESIS_VDP_PACKED_INDEX 0x0FU
#define GENESIS_VDP_PACKED_CRAM 0x3FU
#define GENESIS_VDP_PACKED_PRIORITY 0x40U
#define GENESIS_VDP_PACKED_BACKDROP 0x80U /* only in a composed row: no layer drew here, bits 5-0 are the backdrop colour */
#define GENESIS_VDP_BYTES8(v) ((uint64_t)(v) * UINT64_C(0x0101010101010101))
/* The row builders write whole cells, so every row buffer has room for one more cell on each side. */
#define GENESIS_VDP_ROW_MARGIN GENESIS_VDP_TILE_WIDTH
#define GENESIS_VDP_ROW_BUFFER(columns) ((columns) + 2U * GENESIS_VDP_ROW_MARGIN)

/* The first byte is the lowest one. Where that is how the host stores a word, one move; GCC keeps the loops at -O2. */
#if defined(_MSC_VER) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
#define GENESIS_VDP_WORD_ORDER 1
static inline void genesis_vdp_store8(uint8_t *out, uint64_t v) { memcpy(out, &v, sizeof v); }
static inline uint64_t genesis_vdp_load8(const uint8_t *in) {
  uint64_t v;
  memcpy(&v, in, sizeof v);
  return v;
}
#else
static inline void genesis_vdp_store8(uint8_t *out, uint64_t v) {
  for (unsigned i = 0U; i < 8U; ++i) out[i] = (uint8_t)(v >> (8U * i));
}
static inline uint64_t genesis_vdp_load8(const uint8_t *in) {
  uint64_t v = 0U;
  for (unsigned i = 0U; i < 8U; ++i) v |= (uint64_t)in[i] << (8U * i);
  return v;
}
#endif
/* 0xFF in every byte of `v` that is not 0 (bytes below 0x80 only). */
static inline uint64_t genesis_vdp_nonzero8(uint64_t v) {
  return (((v + GENESIS_VDP_BYTES8(0x7FU)) & GENESIS_VDP_BYTES8(0x80U)) >> 7) * 0xFFU;
}
/* The eight pattern indices of the tile row at `addr` (a multiple of 4), left to right as shown. */
static inline uint64_t genesis_vdp_tile_row8(const uint8_t *vram, uint32_t addr, unsigned h_flip) {
  const uint8_t *p = &vram[addr & (GENESIS_VDP_VRAM_BYTES - 1U)];
  uint64_t v;
  if (h_flip != 0U) {
    v = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
  } else {
    const uint32_t w = ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | (uint32_t)p[0];
    v = ((w >> 4) & 0x0F0F0F0FU) | ((w & 0x0F0F0F0FU) << 4);
  }
  v = (v | (v << 16)) & UINT64_C(0x0000FFFF0000FFFF);
  v = (v | (v << 8)) & UINT64_C(0x00FF00FF00FF00FF);
  return (v | (v << 4)) & UINT64_C(0x0F0F0F0F0F0F0F0F);
}

/* Validates everything a row needs that could otherwise fail mid-frame (so rendering itself is infallible): display
 * mode, plane size and horizontal-scroll mode. */
static int genesis_vdp_validate_line(const GenesisRasterLine *line, unsigned field_lines, GenesisVdpDisplayGeometry *geometry_out) {
  unsigned width_cells = 0U;
  unsigned height_cells = 0U;
  uint32_t entry = 0U;
  if (genesis_vdp_field_geometry(line->registers, field_lines, geometry_out) != 0) return -1;
  if (genesis_vdp_decode_plane_size(line->registers, &width_cells, &height_cells) != 0) return -1;
  if (genesis_vdp_hscroll_table_entry(line->registers, 0U, &entry) != 0) return -1;
  return 0;
}

static unsigned genesis_vdp_be16(const uint8_t *vram, uint32_t addr) {
  return ((unsigned)vram[addr & 0xFFFFU] << 8) | (unsigned)vram[(addr + 1U) & 0xFFFFU];
}

/* The eight packed pixels of one plane/window cell row. `tile_y` is the pre-flip pattern row, in [0, cell_height). */
static inline uint64_t genesis_vdp_cell_row8(const GenesisVdpRenderContext *ctx, uint16_t word, unsigned tile_y) {
  const GenesisVdpNametableEntry entry = genesis_vdp_decode_nametable_word(word);
  const uint32_t tile_bytes = ctx->geometry.im2 ? 2U * GENESIS_VDP_TILE_BYTES : GENESIS_VDP_TILE_BYTES;
  const unsigned y = entry.v_flip ? ctx->geometry.cell_height - 1U - tile_y : tile_y;
  return genesis_vdp_tile_row8(ctx->vram, (uint32_t)entry.tile_index * tile_bytes + y * 4U, entry.h_flip) |
         GENESIS_VDP_BYTES8(((unsigned)entry.priority << 6) | ((unsigned)entry.palette << 4));
}

/* The window covers an on-screen pixel when it is inside the vertical window range OR inside the horizontal one
 * (register #17 / #18, see the Window citation in vdp_render.h). Boundaries are 2 cells (16 px) horizontally and 1
 * cell (8 output rows; 16 in interlace mode 2) vertically; bit 7 of each register mirrors the window to the
 * far side of the boundary. */
static int genesis_vdp_window_covers(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                     const GenesisVdpDisplayGeometry *geometry, unsigned x, unsigned row) {
  const unsigned vboundary = (unsigned)(registers[18] & 0x1FU) * geometry->cell_height;
  const int vbelow = (registers[18] & 0x80U) != 0U;
  const unsigned hboundary = (unsigned)(registers[17] & 0x1FU);
  const int hright = (registers[17] & 0x80U) != 0U;
  const int vertical = vbelow ? (row >= vboundary) : (row < vboundary);
  const int horizontal = hright ? ((x >> 4) >= hboundary) : ((x >> 4) < hboundary);
  return vertical || horizontal;
}

/* The Window nametable: register #3 bits 5-1 (bit 1 ignored in H40: a 64-cell-wide table is 4 KiB aligned). Its row
 * stride is the display width in cells (64 in H40, 32 in H32); it never scrolls. */
static uint16_t genesis_vdp_window_word(const GenesisVdpRenderContext *ctx,
                                                         const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                                         unsigned x, unsigned row) {
  const uint32_t mask = ctx->geometry.h40 ? 0xF000U : 0xF800U;
  const uint32_t base = ((uint32_t)registers[3] << 10) & mask;
  const unsigned stride_cells = ctx->geometry.h40 ? 64U : 32U;
  const unsigned cell_col = x / GENESIS_VDP_TILE_WIDTH;
  const unsigned cell_row = row / ctx->geometry.cell_height;
  const uint32_t addr = base + ((uint32_t)cell_row * stride_cells + cell_col) * 2U;
  return (uint16_t)genesis_vdp_be16(ctx->vram, addr);
}

/* Per-row constants of one scroll plane, resolved once per output row (the per-pixel path is then plain arithmetic). */
typedef struct GenesisVdpRowPlane {
  uint32_t base;
  unsigned width_cells;
  unsigned width_px;
  unsigned height_px;
  int32_t hscroll;
  int per_column;                                  /* 2-cell-column vertical scroll */
  int32_t vscroll[GENESIS_VDP_VSRAM_GROUP_COUNT];  /* [0] only unless per_column */
  /* ADR 0380: the 16-pixel groups move with the fine horizontal scroll: group g covers the screen columns [fine + 16 g, fine + 16 g + 16). */
  int fine;
  unsigned groups;                                 /* groups the display mode has (H40: 20, H32: 16) */
  int32_t partial;                                 /* the scroll of the partly shown column left of group 0 */
  const GenesisVdpColumnScroll *columns;           /* a provider's values for the groups the VDP has none for (presented picture only) */
  unsigned index;                                  /* 0 = Plane A, 1 = Plane B */
} GenesisVdpRowPlane;

/* The number of the vertical-scroll group under screen column `x` (negative left of group 0); 0 for full-screen scroll. */
static inline int genesis_vdp_plane_group(const GenesisVdpRowPlane *plane, int64_t x) {
  const int64_t v = x - plane->fine;
  return !plane->per_column ? 0 : (int)(v >= 0 ? v / 16 : -((15 - v) / 16));
}
static int genesis_vdp_plane_group_known(const GenesisVdpRowPlane *plane, int group) {
  const int at = group - GENESIS_VDP_COLUMN_FIRST;
  return plane->columns != NULL && at >= 0 && at < GENESIS_VDP_COLUMN_COUNT && plane->columns->have[plane->index][at] != 0U;
}
/* The vertical scroll of a group: the VDP's own, else the provider's, else (inside the picture) the hardware's value for the partly shown column, else the nearest group's. */
static int32_t genesis_vdp_plane_group_scroll(const GenesisVdpRowPlane *plane, int group, int inside) {
  if (!plane->per_column) return plane->vscroll[0];
  if (group >= 0 && (unsigned)group < plane->groups) return plane->vscroll[group];
  if (genesis_vdp_plane_group_known(plane, group)) return plane->columns->value[plane->index][group - GENESIS_VDP_COLUMN_FIRST];
  if (group < 0) return inside ? plane->partial : plane->vscroll[0];
  return plane->vscroll[plane->groups - 1U];
}

static const GenesisVdpViewShift *g_view_shift;   /* ADR 0377 (frame_extension.h): presentation only, NULL outside a viewer's own extra renders */
void genesis_vdp_view_shift_set(const GenesisVdpViewShift *shift) { g_view_shift = shift; }

static void genesis_vdp_prepare_row_plane(const GenesisVdpRenderContext *ctx, const GenesisRasterLine *line,
                                          GenesisVdpPlaneSelector plane, unsigned row, GenesisVdpRowPlane *out) {
  unsigned width_cells = 0U;
  unsigned height_cells = 0U;
  (void)genesis_vdp_decode_plane_size(line->registers, &width_cells, &height_cells);
  (void)genesis_vdp_plane_base_address(line->registers, plane, &out->base);
  out->hscroll = 0;
  (void)genesis_vdp_read_hscroll(ctx->vram, line->registers, plane, row, &out->hscroll);
  out->width_cells = width_cells;
  out->width_px = width_cells * GENESIS_VDP_TILE_WIDTH;
  out->height_px = height_cells * ctx->geometry.cell_height;
  out->per_column = genesis_vdp_vscroll_mode_is_2cell(line->registers);
  out->fine = (int)((uint32_t)out->hscroll & 15U);
  out->groups = ctx->geometry.width / 16U;
  out->columns = ctx->columns;
  out->index = plane == GENESIS_VDP_PLANE_A ? 0U : 1U;
  out->partial = 0;
  for (unsigned g = 0U; g < (out->per_column ? (unsigned)GENESIS_VDP_VSRAM_GROUP_COUNT : 1U); ++g) {
    out->vscroll[g] = 0;
    /* A group beyond the 20 hardware entries cannot occur on screen (H40 has exactly 20); entry 0 otherwise. */
    (void)genesis_vdp_read_vscroll(line->vsram, line->registers, plane, g * 2U, &out->vscroll[g]);
  }
  if (out->per_column && ctx->geometry.h40) {   /* ADR 0380: H40 shows the partly visible column with the last entries of the two planes ANDed; H32 with 0 */
    int32_t a = 0, b = 0;
    (void)genesis_vdp_read_vscroll(line->vsram, line->registers, GENESIS_VDP_PLANE_A, (GENESIS_VDP_VSRAM_GROUP_COUNT - 1U) * 2U, &a);
    (void)genesis_vdp_read_vscroll(line->vsram, line->registers, GENESIS_VDP_PLANE_B, (GENESIS_VDP_VSRAM_GROUP_COUNT - 1U) * 2U, &b);
    out->partial = a & b;
  }
  if (g_view_shift != NULL && row < GENESIS_VIEW_SHIFT_ROWS) {
    const unsigned p = plane == GENESIS_VDP_PLANE_A ? 0U : 1U;
    out->hscroll += g_view_shift->plane_dx[p][row];
    out->fine += g_view_shift->plane_dx[p][row];   /* not taken modulo 16 again: the groups keep their numbers in an in-between picture */
    for (unsigned g = 0U; g < (out->per_column ? (unsigned)GENESIS_VDP_VSRAM_GROUP_COUNT : 1U); ++g) out->vscroll[g] += g_view_shift->plane_dy[p][row][g];
  }
}

/* The VDP's own name-table word of the plane cell under screen column `x` / `row` (the addressing of genesis_vdp_plane_candidate_at, shared by SEG-152-T007's frame-start read), from `vram`. */
static uint16_t genesis_vdp_plane_nametable_word(const uint8_t *vram, const GenesisVdpRenderContext *ctx, const GenesisVdpRowPlane *plane, int64_t x, int32_t vscroll, unsigned row) {
  const unsigned plane_x = genesis_vdp_wrap_coordinate(x - (int64_t)plane->hscroll, plane->width_px);
  const unsigned plane_y = genesis_vdp_plane_y(row, vscroll, plane->height_px);
  const unsigned cell_col = plane_x / GENESIS_VDP_TILE_WIDTH;
  const unsigned cell_row = plane_y / ctx->geometry.cell_height;
  const uint32_t addr = plane->base + ((uint32_t)cell_row * plane->width_cells + cell_col) * 2U;
  return (uint16_t)genesis_vdp_be16(vram, addr);
}

/* ADR 0436: where the plane cell that the shifted view shows at column `x` / `row` is on the finished screen, `tile_x` / `tile_y` being the pixel of the cell that is there: 1 when a pixel of the cell is on the
 * rows of the picture and its columns [first, end). */
static int genesis_vdp_view_cell_on_screen(const GenesisVdpRenderContext *ctx, const GenesisVdpRowPlane *plane, int64_t x, unsigned row, int group, unsigned tile_x, unsigned tile_y, int first, int end) {
  const int64_t left = x - g_view_shift->plane_dx[plane->index][row] - (int64_t)tile_x;
  const int top = (int)row + g_view_shift->plane_dy[plane->index][row][plane->per_column && group > 0 && group < (int)GENESIS_VIEW_SHIFT_COLUMNS ? group : 0] - (int)tile_y;
  return left + (int64_t)GENESIS_VDP_TILE_WIDTH > first && left < end && top + (int)ctx->geometry.cell_height > 0 && top < (int)ctx->geometry.height;
}

/* Plane A or B over the screen columns [x0, x1), which may lie outside the picture (SEG-118 samples the same plane beyond it, wrapping through the plane exactly as the visible columns do):
 * `out[x - x0]` is column x. The name-table entry and the tile row change only where the plane column enters another cell, and the 2-cell vertical-scroll groups move with the fine
 * horizontal scroll, so a group too starts only where a cell does: everything is decoded once per cell. `out` has GENESIS_VDP_ROW_MARGIN spare bytes on both sides. */
static void genesis_vdp_plane_row(const GenesisVdpRenderContext *ctx, const GenesisVdpRowPlane *plane, unsigned row, int x0, int x1, int inside, uint8_t *out) {
  const unsigned cell_h = ctx->geometry.cell_height;
  const unsigned start = genesis_vdp_wrap_coordinate((int64_t)x0 - (int64_t)plane->hscroll, plane->width_px);
  unsigned cell_col = start / GENESIS_VDP_TILE_WIDTH;
  unsigned tile_y = 0U;
  uint32_t row_addr = 0U;
  int group = 0;
  int known = 0;
  const int first = -ctx->beside_left, end = (int)ctx->geometry.width + ctx->beside_right;
  const int moved = g_view_shift != NULL && g_view_shift->before != NULL && row < GENESIS_VIEW_SHIFT_ROWS;
  GenesisVdpRenderContext gone = *ctx;
  if (moved) gone.vram = g_view_shift->before;
  for (int x = x0 - (int)(start % GENESIS_VDP_TILE_WIDTH); x < x1; x += (int)GENESIS_VDP_TILE_WIDTH) {
    const int at = genesis_vdp_plane_group(plane, x < x0 ? x0 : x);
    if (!known || at != group) {
      const unsigned plane_y = genesis_vdp_plane_y(row, genesis_vdp_plane_group_scroll(plane, at, inside), plane->height_px);
      tile_y = plane_y % cell_h;
      row_addr = plane->base + (uint32_t)(plane_y / cell_h) * plane->width_cells * 2U;
      group = at;
      known = 1;
    }
    {
      const GenesisVdpRenderContext *from = moved && !genesis_vdp_view_cell_on_screen(ctx, plane, x, row, at, 0U, tile_y, first, end) ? &gone : ctx;
      genesis_vdp_store8(&out[x - x0], genesis_vdp_cell_row8(from, (uint16_t)genesis_vdp_be16(from->vram, row_addr + cell_col * 2U), tile_y));
    }
    if (++cell_col == plane->width_cells) cell_col = 0U;
  }
}

/* SEG-124 (ADR 0267): the host helper table of the native patch ABI: the runtime's own VDP functions behind a fixed, SDK-visible signature. */
_Static_assert(sizeof(GenesisCompatLine) == sizeof(GenesisRasterLine) && offsetof(GenesisCompatLine, cram) == offsetof(GenesisRasterLine, cram) &&
                   offsetof(GenesisCompatLine, vsram) == offsetof(GenesisRasterLine, vsram) && GENESIS_COMPAT_REGISTERS == GENESIS_VDP_REGISTER_COUNT &&
                   GENESIS_COMPAT_CRAM_BYTES == GENESIS_VDP_CRAM_BYTES && GENESIS_COMPAT_VSRAM_BYTES == GENESIS_VDP_VSRAM_BYTES && GENESIS_COMPAT_VRAM_BYTES == GENESIS_VDP_VRAM_BYTES &&
                   GENESIS_COMPAT_MAX_LINES == GENESIS_RASTER_MAX_LINES,
               "the SDK's line layout is the runtime's raster line layout");
static int genesis_compat_host_hscroll(const uint8_t vram[GENESIS_COMPAT_VRAM_BYTES], const uint16_t registers[GENESIS_COMPAT_REGISTERS], unsigned plane, unsigned line, int32_t *value) {
  if (plane > 1U) return -1;
  return genesis_vdp_read_hscroll(vram, registers, plane == 0U ? GENESIS_VDP_PLANE_A : GENESIS_VDP_PLANE_B, line, value);
}
static int genesis_compat_host_vscroll(const uint8_t vsram[GENESIS_COMPAT_VSRAM_BYTES], const uint16_t registers[GENESIS_COMPAT_REGISTERS], unsigned plane, unsigned cell_column, int32_t *value) {
  if (plane > 1U) return -1;
  return genesis_vdp_read_vscroll(vsram, registers, plane == 0U ? GENESIS_VDP_PLANE_A : GENESIS_VDP_PLANE_B, cell_column, value);
}
static int genesis_compat_host_vscroll_per_column(const uint16_t registers[GENESIS_COMPAT_REGISTERS]) { return genesis_vdp_vscroll_mode_is_2cell(registers); }
static int genesis_compat_host_cram_rgb(const uint8_t cram[GENESIS_COMPAT_CRAM_BYTES], unsigned index, uint8_t rgb[3]) {
  GenesisRgb888 color;
  if (genesis_vdp_decode_cram_entry(cram, index, &color) != 0) return -1;
  rgb[0] = color.r; rgb[1] = color.g; rgb[2] = color.b;
  return 0;
}
const GenesisCompatHost *genesis_native_compat_host(void) {
  static const GenesisCompatHost host = {sizeof(GenesisCompatHost), genesis_compat_host_hscroll, genesis_compat_host_vscroll, genesis_compat_host_vscroll_per_column, genesis_compat_host_cram_rgb};
  return &host;
}

/* SEG-124 (ADR 0267): `count` columns of one plane cell from screen column `x` on (all of them in the same cell), with the name-table word of the world cell beneath an off-screen column taken from a verified
 * native compatibility provider instead of the (wrapped) nametable. Pattern, flips, palette line and priority are decoded exactly as for any cell. */
static void genesis_vdp_plane_cell_from_word(const GenesisVdpRenderContext *ctx, const GenesisVdpRowPlane *plane, int64_t x, int32_t vscroll, unsigned row, uint16_t word,
                                             unsigned count, uint8_t *out) {
  const unsigned plane_x = genesis_vdp_wrap_coordinate(x - (int64_t)plane->hscroll, plane->width_px);
  const unsigned plane_y = genesis_vdp_plane_y(row, vscroll, plane->height_px);
  const uint64_t cell = genesis_vdp_cell_row8(ctx, word, plane_y % ctx->geometry.cell_height) >> (8U * (plane_x % GENESIS_VDP_TILE_WIDTH));
  if (count == GENESIS_VDP_TILE_WIDTH) {
    genesis_vdp_store8(out, cell);
    return;
  }
  for (unsigned i = 0U; i < count; ++i) out[i] = (uint8_t)(cell >> (8U * i));
}

/* The sprites that reach one output row, with the hardware per-line limits (H40: 20 sprites / 40 cells; H32: 16 / 32)
 * applied in list order, written as the first-opaque-wins sprite candidate of every x. See the Sprite-limit citation
 * in vdp_render.h.
 *
 * SEG-121: the evaluation (SAT walk, per-line sprite limit, cell budget, flips, priority) does not depend on x, so the SAME code serves the native row
 * (`x_origin` 0, `span` = picture width) and the Level 3 extension (`x_origin` = -side, `span` = picture width + 2 * side): `out[i]` is screen column
 * `x_origin + i`. Selection and budget are identical in both, so the extension can never show a sprite the native line's evaluation would drop. */
/* SEG-140-T003: the per-line SAT walk (link order, per-line limit, overflow stop) shared by the row composer and the budget accounting, so the number a
 * diagnostic reports is by construction the number the VDP evaluates. Writes up to 20 selected entries; returns -1 only when the SAT base cannot be decoded. */
/* ADR 0417: the link-order chain itself does not depend on the row, so a render of a whole frame walks and decodes it once per state of the table (`sat_base`, `vram_version`). */
typedef struct GenesisVdpSpriteList {
  int valid;
  uint32_t sat_base;
  unsigned vram_version;
  unsigned count;
  uint8_t entry_of[GENESIS_VDP_SAT_H40_MAX_SPRITES];
  GenesisVdpSpriteEntry entries[GENESIS_VDP_SAT_H40_MAX_SPRITES];
} GenesisVdpSpriteList;

static void genesis_vdp_walk_sprites(const GenesisVdpRenderContext *ctx, uint32_t sat_base, GenesisVdpSpriteList *list) {
  const unsigned max_sprites = ctx->geometry.h40 ? GENESIS_VDP_SAT_H40_MAX_SPRITES : GENESIS_VDP_SAT_H32_MAX_SPRITES;
  uint8_t visited[GENESIS_VDP_SAT_H40_MAX_SPRITES] = {0};
  unsigned current = 0U;
  list->count = 0U;
  for (unsigned step = 0U; step < max_sprites; ++step) {
    GenesisVdpSpriteEntry entry;
    const uint32_t addr = sat_base + (uint32_t)current * GENESIS_VDP_SPRITE_ENTRY_BYTES;
    if (visited[current] != 0U || addr + GENESIS_VDP_SPRITE_ENTRY_BYTES > GENESIS_VDP_VRAM_BYTES) break;
    visited[current] = 1U;
    entry = genesis_vdp_decode_sprite_entry_ex(&ctx->vram[addr], ctx->geometry.im2 ? 1 : 0);
    if (g_view_shift != NULL) {
      entry.x += g_view_shift->sprite_dx[current];
      entry.y += g_view_shift->sprite_dy[current];
    }
    list->entry_of[list->count] = (uint8_t)current;
    list->entries[list->count++] = entry;
    if (entry.link == 0U || entry.link >= max_sprites) break;
    current = entry.link;
  }
  list->sat_base = sat_base;
  list->vram_version = ctx->vram_version;
  list->valid = 1;
}

static int genesis_vdp_select_row_sprites(const GenesisVdpRenderContext *ctx, const GenesisRasterLine *line, unsigned row,
                                          GenesisVdpSpriteEntry selected[20], uint8_t selected_entry[20], unsigned *selected_count_out) {
  const unsigned per_line_limit = ctx->geometry.h40 ? 20U : 16U;
  GenesisVdpSpriteList local;
  GenesisVdpSpriteList *list = ctx->sprite_list;
  unsigned selected_count = 0U;
  uint32_t sat_base = 0U;
  *selected_count_out = 0U;
  if (genesis_vdp_sat_base_address(line->registers, &sat_base) != 0) return -1;
  if (list == NULL) {
    list = &local;
    list->valid = 0;
  }
  if (!list->valid || list->sat_base != sat_base || list->vram_version != ctx->vram_version) genesis_vdp_walk_sprites(ctx, sat_base, list);
  for (unsigned i = 0U; i < list->count; ++i) {
    const GenesisVdpSpriteEntry *entry = &list->entries[i];
    const int64_t local_y = (int64_t)row - (int64_t)entry->y;
    if (local_y < 0 || local_y >= (int64_t)(entry->height_cells * ctx->geometry.cell_height)) continue;
    if (selected_count == per_line_limit) break; /* sprite overflow: the rest of the list is not drawn */
    if (selected_entry != NULL) selected_entry[selected_count] = list->entry_of[i];
    selected[selected_count++] = *entry;
  }
  *selected_count_out = selected_count;
  return 0;
}

/* ADR 0416: the sprite mask. A sprite whose raw X is 0 hides every sprite after it on the lines it covers, itself included (it lies left of the
 * picture). It does so only when a sprite with another X came before it on the same line, or when the line above used up its whole cell budget
 * (Genesis Plus GX `render_obj_m5`, `spr_ovr`; the "sprite masking" tests of Nemesis' VDP sprite test program). Hidden sprites still use their place in the line's
 * limits. The raw X is read from the table, because a presentation shift moves `entry.x`. Returns the number of selected sprites that are shown. */
static unsigned genesis_vdp_unmasked_sprites(const GenesisVdpRenderContext *ctx, const GenesisRasterLine *line, unsigned row,
                                             const uint8_t entry_of[20], unsigned count) {
  uint32_t sat_base = 0U;
  int armed = -1; /* -1: not known yet; else whether a sprite at raw X 0 hides those after it */
  if (genesis_vdp_sat_base_address(line->registers, &sat_base) != 0) return count;
  for (unsigned s = 0U; s < count; ++s) {
    const uint32_t addr = sat_base + (uint32_t)entry_of[s] * GENESIS_VDP_SPRITE_ENTRY_BYTES;
    const unsigned step = ctx->geometry.im2 ? 2U : 1U; /* the line above in the same field */
    GenesisVdpSpriteEntry above[20];
    unsigned above_count = 0U;
    unsigned cells = 0U;
    if ((genesis_vdp_be16(ctx->vram, addr + 6U) & GENESIS_VDP_SPRITE_X_MASK) != 0U) {
      armed = 1;
      continue;
    }
    if (armed < 0) { /* the first sprite of the line: look at the line above */
      if (row >= step && genesis_vdp_select_row_sprites(ctx, line, row - step, above, NULL, &above_count) != 0) above_count = 0U;
      for (unsigned i = 0U; i < above_count; ++i) cells += above[i].width_cells;
      armed = cells >= (ctx->geometry.h40 ? 40U : 32U);
    }
    if (armed != 0) return s;
  }
  return count;
}

static int genesis_vdp_build_sprite_row(const GenesisVdpRenderContext *ctx, const GenesisRasterLine *line,
                                        unsigned row, int x_origin, unsigned span, uint8_t *out) {
  const unsigned cell_budget_start = ctx->geometry.h40 ? 40U : 32U;
  GenesisVdpSpriteEntry selected[20];
  unsigned selected_count = 0U;
  unsigned cell_budget = cell_budget_start;
  uint8_t entry_of[20];
  memset(out - GENESIS_VDP_ROW_MARGIN, 0, GENESIS_VDP_ROW_BUFFER(span));
  if (genesis_vdp_select_row_sprites(ctx, line, row, selected, entry_of, &selected_count) != 0) return -1;
  selected_count = genesis_vdp_unmasked_sprites(ctx, line, row, entry_of, selected_count);
  for (unsigned s = 0U; s < selected_count && cell_budget != 0U; ++s) {
    const GenesisVdpSpriteEntry *sprite = &selected[s];
    const unsigned height_px = sprite->height_cells * ctx->geometry.cell_height;
    unsigned drawn_cells = sprite->width_cells < cell_budget ? sprite->width_cells : cell_budget;
    unsigned local_y = (unsigned)((int64_t)row - sprite->y);
    unsigned mirrored_y = sprite->v_flip ? (height_px - 1U - local_y) : local_y;
    cell_budget -= drawn_cells;
    /* SEG-148-T015: a suppressed entry is evaluated exactly as before (it used its place in the line's sprite limit and its cells of the budget); only its pixels are not written */
    if (ctx->suppress != NULL && (ctx->suppress[entry_of[s] >> 3U] & (1U << (entry_of[s] & 7U))) != 0U) continue;
    {
      /* a whole cell row at a time; the first opaque pixel of the list stays */
      const uint64_t attributes = GENESIS_VDP_BYTES8(((unsigned)sprite->priority << 6) | ((unsigned)sprite->palette << 4));
      for (unsigned cell = 0U; cell < drawn_cells; ++cell) {
        const int64_t at = (int64_t)sprite->x + (int64_t)(cell * GENESIS_VDP_TILE_WIDTH) - (int64_t)x_origin;
        const unsigned cell_col = sprite->h_flip ? sprite->width_cells - 1U - cell : cell;
        uint64_t pattern;
        uint64_t below;
        if (at <= -(int64_t)GENESIS_VDP_TILE_WIDTH || at >= (int64_t)span) continue;
        pattern = genesis_vdp_tile_row8(ctx->vram, genesis_vdp_sprite_pattern_address(sprite, cell_col, mirrored_y), sprite->h_flip);
        if (pattern == 0U) continue;
        below = genesis_vdp_load8(&out[at]);
        genesis_vdp_store8(&out[at], below | ((pattern | attributes) & genesis_vdp_nonzero8(pattern) & ~genesis_vdp_nonzero8(below)));
      }
    }
  }
  return 0;
}

/* Six-layer priority order, highest to lowest: sprite-high, planeA/window-high, planeB-high, sprite-low,
 * planeA/window-low, planeB-low, then the backdrop -- see the priority citation in vdp_render.h. */
/* ADR 0417: one whole row per call, without branches, so that a compiler can work on many pixels at once. ADR 0436: the row goes in blocks of a constant size, because GCC vectorizes
 * nothing else at -O2, the level programs are built with. `mixed` (packed, or GENESIS_VDP_PACKED_BACKDROP | colour) is the winner. */
/* `call` for blocks of 16 pixels from `i` on, then for the rest. */
#define GENESIS_VDP_BLOCKS(count, call) \
  do { \
    unsigned i = 0U, n = 16U; \
    for (; i + 16U <= (count); i += 16U) call; \
    n = (count) - i; \
    if (n != 0U) call; \
  } while (0)
/* 0xFF or 0 in a byte: selecting with masks keeps the arithmetic in bytes, sixteen to a vector. */
static inline uint8_t genesis_vdp_mask(int condition) { return (uint8_t)(0U - (unsigned)(condition != 0)); }
static inline uint8_t genesis_vdp_pick(uint8_t mask, uint8_t yes, uint8_t no) { return (uint8_t)(no ^ ((no ^ yes) & mask)); }
/* Where `top` covers `below`: it is opaque, and has priority or `below` has none. */
static inline uint8_t genesis_vdp_over(uint8_t top, uint8_t below) {
  return (uint8_t)(genesis_vdp_mask((top & GENESIS_VDP_PACKED_INDEX) != 0) & genesis_vdp_mask(((uint8_t)(top | (uint8_t)~below) & GENESIS_VDP_PACKED_PRIORITY) != 0));
}
static inline void genesis_vdp_mix_planes_block(const uint8_t *restrict a, const uint8_t *restrict b, unsigned count, unsigned backdrop, uint8_t *restrict mixed) {
  const uint8_t none = (uint8_t)(GENESIS_VDP_PACKED_BACKDROP | backdrop);
  for (unsigned i = 0U; i < count; ++i) {
    const uint8_t low = genesis_vdp_pick(genesis_vdp_mask((b[i] & GENESIS_VDP_PACKED_INDEX) != 0), b[i], none);
    mixed[i] = genesis_vdp_pick(genesis_vdp_over(a[i], low), a[i], low);
  }
}
static void genesis_vdp_mix_planes(const uint8_t *restrict a, const uint8_t *restrict b, unsigned count, unsigned backdrop, uint8_t *restrict mixed) {
  GENESIS_VDP_BLOCKS(count, genesis_vdp_mix_planes_block(&a[i], &b[i], n, backdrop, &mixed[i]));
}
static inline void genesis_vdp_mix_sprites_block(const uint8_t *restrict sprites, unsigned count, uint8_t *restrict mixed) {
  for (unsigned i = 0U; i < count; ++i) mixed[i] = genesis_vdp_pick(genesis_vdp_over(sprites[i], mixed[i]), sprites[i], mixed[i]);
}
static void genesis_vdp_mix_sprites(const uint8_t *restrict sprites, unsigned count, uint8_t *restrict mixed) {
  GENESIS_VDP_BLOCKS(count, genesis_vdp_mix_sprites_block(&sprites[i], n, &mixed[i]));
}
/* SEG-140-T003: which class of native content produced a pixel: backdrop, low-priority or high-priority. */
static inline void genesis_vdp_mix_layers_block(const uint8_t *restrict mixed, unsigned count, uint8_t *restrict layers) {
  for (unsigned i = 0U; i < count; ++i)
    layers[i] = (uint8_t)((mixed[i] & GENESIS_VDP_PACKED_BACKDROP) != 0U ? GENESIS_VDP_LAYER_BACKDROP : (mixed[i] & GENESIS_VDP_PACKED_PRIORITY) != 0U ? GENESIS_VDP_LAYER_HIGH : GENESIS_VDP_LAYER_LOW);
}
static void genesis_vdp_mix_layers(const uint8_t *restrict mixed, unsigned count, uint8_t *restrict layers) {
  GENESIS_VDP_BLOCKS(count, genesis_vdp_mix_layers_block(&mixed[i], n, &layers[i]));
}

/* SEG-153-T057: the sprites over the mixed planes with shadow/highlight enabled (register #12 bit 3); `pixels` gets the pixel byte
 * (CRAM index | intensity, see GENESIS_VDP_PIXEL_SHADOW in vdp_render.h; the rules are cited there), `mixed` the layer that is drawn. */
static inline void genesis_vdp_mix_sprites_ste_block(const uint8_t *restrict a, const uint8_t *restrict b, const uint8_t *restrict sprites, unsigned count, uint8_t *restrict mixed, uint8_t *restrict pixels) {
  for (unsigned i = 0U; i < count; ++i) {
    const uint8_t s = sprites[i], plane = mixed[i];
    const uint8_t colour = (uint8_t)(s & GENESIS_VDP_PACKED_CRAM), plane_colour = (uint8_t)(plane & GENESIS_VDP_PACKED_CRAM);
    /* the planes' priority bits count even where their pixels are transparent */
    const uint8_t high = genesis_vdp_mask(((a[i] | b[i]) & GENESIS_VDP_PACKED_PRIORITY) != 0);
    const uint8_t intensity = (uint8_t)(GENESIS_VDP_PIXEL_SHADOW & (uint8_t)~high);
    const uint8_t over = genesis_vdp_over(s, plane);
    const uint8_t brighter = (uint8_t)(over & genesis_vdp_mask(colour == GENESIS_VDP_STE_HIGHLIGHT_OPERATOR)); /* not drawn: the pixel beneath goes one step brighter */
    const uint8_t darker = (uint8_t)(over & genesis_vdp_mask(colour == GENESIS_VDP_STE_SHADOW_OPERATOR));      /* not drawn: the pixel beneath is shadowed (never twice) */
    const uint8_t drawn = (uint8_t)(over & (uint8_t)~(brighter | darker));
    /* colour 14 of palette lines 0-2 is never shadowed; otherwise a sprite is shadowed only when it and both planes are low */
    const uint8_t full = (uint8_t)(genesis_vdp_mask((s & GENESIS_VDP_PACKED_PRIORITY) != 0) | genesis_vdp_mask((s & GENESIS_VDP_PACKED_INDEX) == 14));
    uint8_t pixel = (uint8_t)(plane_colour | intensity);
    pixel = genesis_vdp_pick(brighter, (uint8_t)(plane_colour | (GENESIS_VDP_PIXEL_HIGHLIGHT & high)), pixel);
    pixel = genesis_vdp_pick(darker, (uint8_t)(plane_colour | GENESIS_VDP_PIXEL_SHADOW), pixel);
    pixel = genesis_vdp_pick(drawn, (uint8_t)(colour | (intensity & (uint8_t)~full)), pixel);
    pixels[i] = pixel;
    mixed[i] = genesis_vdp_pick(drawn, s, plane);
  }
}
static void genesis_vdp_mix_sprites_ste(const uint8_t *restrict a, const uint8_t *restrict b, const uint8_t *restrict sprites, unsigned count, uint8_t *restrict mixed, uint8_t *restrict pixels) {
  GENESIS_VDP_BLOCKS(count, genesis_vdp_mix_sprites_ste_block(&a[i], &b[i], &sprites[i], n, &mixed[i], &pixels[i]));
}

/* ADR 0379: the same six-layer order, answered with the winner's place in it: the ranks are numbered in that order, so the winner is the highest one.
 * A shadow/highlight operator is not drawn, so the plane beneath it wins. */
static void genesis_vdp_rank_row(const uint8_t *restrict a, const uint8_t *restrict b, const uint8_t *restrict sprites, unsigned count, int ste, uint8_t *restrict ranks) {
  const uint8_t operators = ste ? (uint8_t)GENESIS_VDP_STE_HIGHLIGHT_OPERATOR : (uint8_t)0xFFU;
  for (unsigned i = 0U; i < count; ++i) {
    const uint8_t s = (uint8_t)((sprites[i] & GENESIS_VDP_PACKED_CRAM) >= operators ? 0U : sprites[i]);
    const uint8_t rank_a = (uint8_t)((a[i] & GENESIS_VDP_PACKED_INDEX) == 0U ? GENESIS_VDP_RANK_BACKDROP : (a[i] & GENESIS_VDP_PACKED_PRIORITY) != 0U ? GENESIS_VDP_RANK_A_HIGH : GENESIS_VDP_RANK_A_LOW);
    const uint8_t rank_b = (uint8_t)((b[i] & GENESIS_VDP_PACKED_INDEX) == 0U ? GENESIS_VDP_RANK_BACKDROP : (b[i] & GENESIS_VDP_PACKED_PRIORITY) != 0U ? GENESIS_VDP_RANK_B_HIGH : GENESIS_VDP_RANK_B_LOW);
    const uint8_t rank_s = (uint8_t)((s & GENESIS_VDP_PACKED_INDEX) == 0U ? GENESIS_VDP_RANK_BACKDROP : (s & GENESIS_VDP_PACKED_PRIORITY) != 0U ? GENESIS_VDP_RANK_SPRITE_HIGH : GENESIS_VDP_RANK_SPRITE_LOW);
    const uint8_t rank_ab = rank_a > rank_b ? rank_a : rank_b;
    ranks[i] = rank_ab > rank_s ? rank_ab : rank_s;
  }
}

/* The pixels of `count` (at most GENESIS_EXT_MAX_WIDTH) columns from their three layers. `layers` may be NULL, and is left alone when ranks are asked for. */
static void genesis_vdp_compose_row(const uint8_t *a, const uint8_t *b, const uint8_t *sprites, unsigned count, unsigned backdrop, int ste, uint8_t *pixels, uint8_t *layers) {
  uint8_t mixed[GENESIS_EXT_MAX_WIDTH];
  if (g_view_shift != NULL && g_view_shift->ranks != 0U) {
    genesis_vdp_rank_row(a, b, sprites, count, ste, pixels);
    return;
  }
  genesis_vdp_mix_planes(a, b, count, backdrop, mixed);
  if (ste) {
    genesis_vdp_mix_sprites_ste(a, b, sprites, count, mixed, pixels);
  } else {
    genesis_vdp_mix_sprites(sprites, count, mixed);
    for (unsigned i = 0U; i < count; ++i) pixels[i] = (uint8_t)(mixed[i] & GENESIS_VDP_PACKED_CRAM);
  }
  if (layers != NULL) genesis_vdp_mix_layers(mixed, count, layers);
}

/* The window plane over the screen columns [0, width) it covers; `all` columns, or the ones genesis_vdp_window_covers says. */
static void genesis_vdp_window_row(const GenesisVdpRenderContext *ctx, const uint16_t registers[GENESIS_VDP_REGISTER_COUNT], unsigned row, int all, uint8_t *out) {
  for (unsigned x = 0U; x < ctx->geometry.width; x += GENESIS_VDP_TILE_WIDTH) {
    if (!all && !genesis_vdp_window_covers(registers, &ctx->geometry, x, row)) continue;
    genesis_vdp_store8(&out[x], genesis_vdp_cell_row8(ctx, genesis_vdp_window_word(ctx, registers, x, row), row % ctx->geometry.cell_height));
  }
}

/* Register #1 bit 6 clear: the VDP shows no plane and no sprite on the line, only the backdrop colour. Programs clear it
 * while they load a scene (Sega's manual, "MODE SET REGISTER No. 2", DISP; Plutiedev "VDP registers"). */
static inline int genesis_vdp_display_blanked(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  return (registers[1] & GENESIS_VDP_REG1_DISPLAY_BIT) == 0U;
}

/* Renders one output row of CRAM indices from the scanline state `line`. The state must have passed
 * genesis_vdp_validate_line. */
static void genesis_vdp_render_row_impl(const GenesisVdpRenderContext *ctx, const GenesisRasterLine *line, unsigned row,
                                        uint8_t *pixels_out, uint8_t *layers_out) {
  uint8_t sprites[GENESIS_VDP_ROW_BUFFER(GENESIS_FRAME_MAX_WIDTH)];
  uint8_t a[GENESIS_VDP_ROW_BUFFER(GENESIS_FRAME_MAX_WIDTH)];
  uint8_t b[GENESIS_VDP_ROW_BUFFER(GENESIS_FRAME_MAX_WIDTH)];
  GenesisVdpRowPlane plane;
  const unsigned width = ctx->geometry.width;
  const int ste = genesis_vdp_shadow_highlight_enabled(line->registers);   /* per line: a raster change applies from the next line */
  const int window_first = genesis_vdp_window_covers(line->registers, &ctx->geometry, 0U, row);
  const int window_last = genesis_vdp_window_covers(line->registers, &ctx->geometry, width - 1U, row);
  unsigned backdrop = 0U;
  (void)genesis_vdp_backdrop_cram_index(line->registers, &backdrop);
  if (genesis_vdp_display_blanked(line->registers)) {   /* the whole line is the backdrop, at normal intensity */
    memset(pixels_out, (int)backdrop, width);
    if (layers_out != NULL) memset(layers_out, GENESIS_VDP_LAYER_BACKDROP, width);
    return;
  }
  (void)genesis_vdp_build_sprite_row(ctx, line, row, 0, width, sprites + GENESIS_VDP_ROW_MARGIN);
  /* The window is one run of columns that starts or ends at a picture edge: at both edges it is the whole row, at neither there is none. */
  if (!(window_first && window_last)) {
    genesis_vdp_prepare_row_plane(ctx, line, GENESIS_VDP_PLANE_A, row, &plane);
    genesis_vdp_plane_row(ctx, &plane, row, 0, (int)width, 1, a + GENESIS_VDP_ROW_MARGIN);
  }
  if (window_first || window_last) genesis_vdp_window_row(ctx, line->registers, row, window_first && window_last, a + GENESIS_VDP_ROW_MARGIN);
  genesis_vdp_prepare_row_plane(ctx, line, GENESIS_VDP_PLANE_B, row, &plane);
  genesis_vdp_plane_row(ctx, &plane, row, 0, (int)width, 1, b + GENESIS_VDP_ROW_MARGIN);
  genesis_vdp_compose_row(a + GENESIS_VDP_ROW_MARGIN, b + GENESIS_VDP_ROW_MARGIN, sprites + GENESIS_VDP_ROW_MARGIN, width, backdrop, ste, pixels_out, layers_out);
  if ((line->registers[0] & GENESIS_VDP_REG0_LEFT_BLANK_BIT) != 0U) { /* left 8 pixels masked to the backdrop color (normal intensity also with shadow/highlight) */
    memset(pixels_out, (int)backdrop, GENESIS_VDP_TILE_WIDTH);
    if (layers_out != NULL) memset(layers_out, GENESIS_VDP_LAYER_BACKDROP, GENESIS_VDP_TILE_WIDTH);
  }
}

static void genesis_vdp_render_row(const GenesisVdpRenderContext *ctx, const GenesisRasterLine *line, unsigned row, uint8_t *pixels_out) {
  genesis_vdp_render_row_impl(ctx, line, row, pixels_out, NULL);
}

int genesis_vdp_compose_pixel(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                               const uint8_t vsram[GENESIS_VDP_VSRAM_BYTES],
                               const uint8_t cram[GENESIS_VDP_CRAM_BYTES],
                               const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                               unsigned screen_x, unsigned screen_y, GenesisRgb888 *color_out) {
  if (vram == NULL || vsram == NULL || cram == NULL || registers == NULL || color_out == NULL) {
    return -1;
  }
  GenesisRasterLine line;
  GenesisVdpRenderContext ctx = {0};
  uint8_t row_pixels[GENESIS_FRAME_MAX_WIDTH];
  memcpy(line.registers, registers, sizeof(line.registers));
  memcpy(line.cram, cram, sizeof(line.cram));
  memcpy(line.vsram, vsram, sizeof(line.vsram));
  if (genesis_vdp_validate_line(&line, 0U, &ctx.geometry) != 0) {
    return -1;
  }
  if (screen_x >= ctx.geometry.width || screen_y >= ctx.geometry.height) {
    return -1;
  }
  ctx.vram = vram;
  genesis_vdp_render_row(&ctx, &line, screen_y, row_pixels);
  return genesis_vdp_decode_pixel(cram, row_pixels[screen_x], color_out);
}

/* --- SEG-007-T049 checkpoint C5 (generalized by SEG-055): deterministic frame output. See
 * vdp_render.h for the applied (not redefined) T042 schema and cited behavior. --- */

int genesis_vdp_frame_is_legacy_shape(const GenesisFrameArtifact *frame) {
  return GENESIS_FRAME_ARTIFACT_WIDTH(frame) == GENESIS_FRAME_WIDTH &&
         GENESIS_FRAME_ARTIFACT_HEIGHT(frame) == GENESIS_FRAME_HEIGHT && frame->palette_count <= 1U;
}

void genesis_vdp_frame_digest(const GenesisFrameArtifact *frame, uint8_t digest_out[32]) {
  const size_t pixel_count =
      (size_t)GENESIS_FRAME_ARTIFACT_WIDTH(frame) * (size_t)GENESIS_FRAME_ARTIFACT_HEIGHT(frame);
  GenesisSha256 digest;
  genesis_sha256_init(&digest);
  genesis_sha256_update(&digest, frame->pixels, (uint32_t)pixel_count);
  genesis_sha256_update(&digest, frame->palette_snapshot, sizeof(frame->palette_snapshot));
  if (!genesis_vdp_frame_is_legacy_shape(frame)) {
    /* Every non-legacy shape additionally covers its geometry and every per-row palette so two frames that differ
     * only in resolution or in a mid-frame palette switch can never share a digest. */
    uint8_t header[6];
    const unsigned width = GENESIS_FRAME_ARTIFACT_WIDTH(frame);
    const unsigned height = GENESIS_FRAME_ARTIFACT_HEIGHT(frame);
    header[0] = (uint8_t)(width >> 8);
    header[1] = (uint8_t)width;
    header[2] = (uint8_t)(height >> 8);
    header[3] = (uint8_t)height;
    header[4] = (uint8_t)(frame->palette_count >> 8);
    header[5] = (uint8_t)frame->palette_count;
    genesis_sha256_update(&digest, header, sizeof(header));
    genesis_sha256_update(&digest, frame->row_palette, (uint32_t)height);
    if (frame->palette_count > 1U) {
      genesis_sha256_update(&digest, frame->extra_palettes[0], (uint32_t)((frame->palette_count - 1U) * GENESIS_VDP_CRAM_BYTES));
    }
  }
  genesis_sha256_final(&digest, digest_out);
}

/* The shared frame producer: `raster` holds one GenesisRasterLine per active field line (224) plus the optional VRAM
 * journal, or is NULL with `uniform` describing a single static state for every line (the legacy snapshot producer).
 * Validation happens entirely up front, so a failure leaves `*frame_out` untouched and a success is never partial. */
static int genesis_vdp_render_field(const uint8_t *vram, const GenesisRasterFrameState *raster,
                                    const GenesisRasterLine *uniform, GenesisFrameArtifact *frame_out, int with_digest,
                                    GenesisVdpFrameAux *aux, const uint8_t *suppress, unsigned field_lines,
                                    const GenesisRasterLine *extra);

static int genesis_vdp_render_frame(const uint8_t *vram, const GenesisRasterFrameState *raster,
                                    const GenesisRasterLine *uniform, GenesisFrameArtifact *frame_out, int with_digest,
                                    GenesisVdpFrameAux *aux, const uint8_t *suppress) {
  return genesis_vdp_render_field(vram, raster, uniform, frame_out, with_digest, aux, suppress, 0U, NULL);
}

/* SEG-154-T009: the state of field line `i` (`extra` holds lines 224-239 of a 240-line field). */
static const GenesisRasterLine *genesis_vdp_field_line(const GenesisRasterLine *lines, const GenesisRasterLine *extra, unsigned i) {
  return i < GENESIS_RASTER_MAX_LINES ? &lines[i] : &extra[i - GENESIS_RASTER_MAX_LINES];
}

/* `field_lines` 0: the 60 Hz display; else a 50 Hz display with that many active lines (genesis_vdp_field_geometry). */
static int genesis_vdp_render_field(const uint8_t *vram, const GenesisRasterFrameState *raster,
                                    const GenesisRasterLine *uniform, GenesisFrameArtifact *frame_out, int with_digest,
                                    GenesisVdpFrameAux *aux, const uint8_t *suppress, unsigned field_lines,
                                    const GenesisRasterLine *extra) {
  GenesisVdpRenderContext ctx = {0};
  GenesisVdpDisplayGeometry first;
  GenesisVdpSpriteList sprite_list;
  unsigned slot_of_line[GENESIS_RASTER_MAX_LINES + GENESIS_RASTER_EXTRA_LINES];
  uint8_t work_vram[GENESIS_VDP_VRAM_BYTES];
  const GenesisRasterLine *lines = raster != NULL ? raster->lines : NULL;
  const int journaled = raster != NULL && raster->has_vram_journal != 0U &&
                        raster->vram_write_count <= GENESIS_RASTER_VRAM_WRITE_CAPACITY;
  unsigned applied = 0U;
  unsigned palette_count = 0U;
  const unsigned line_count = lines == NULL ? 1U : field_lines == 240U ? field_lines : GENESIS_RASTER_MAX_LINES;
  if (line_count > GENESIS_RASTER_MAX_LINES && extra == NULL) return -1;
  if (genesis_vdp_validate_line(lines != NULL ? &lines[0] : uniform, field_lines, &first) != 0) return -1;
  for (unsigned i = 1U; i < line_count; ++i) {
    GenesisVdpDisplayGeometry other;
    if (genesis_vdp_validate_line(genesis_vdp_field_line(lines, extra, i), field_lines, &other) != 0) return -1;
    /* A display-mode change in the middle of the active period cannot be represented by one rectangular frame. */
    if (other.width != first.width || other.height != first.height) return -1;
  }
  ctx.vram = vram;
  ctx.geometry = first;
  ctx.suppress = suppress;
  sprite_list.valid = 0;
  ctx.sprite_list = &sprite_list;
  ctx.columns = suppress != NULL ? genesis_vdp_column_scroll() : NULL;   /* a picture composed anew without some sprites (never the guest's own) also shows its partly visible column right */
  if (journaled) {
    /* VRAM as of line 0; the journal is replayed as the rows advance (a write made during field line k is visible from
       line k + 1 on). */
    memcpy(work_vram, raster->vram_start, sizeof(work_vram));
    ctx.vram = work_vram;
  }
  /* The artifact is a pure function of the inputs: everything beyond the active geometry/palettes is zeroed. */
  memset(frame_out->pixels + (size_t)first.width * first.height, 0,
         sizeof(frame_out->pixels) - (size_t)first.width * first.height);
  memset(frame_out->row_palette, 0, sizeof(frame_out->row_palette));
  memset(frame_out->palette_snapshot, 0, sizeof(frame_out->palette_snapshot));
  memset(frame_out->extra_palettes, 0, sizeof(frame_out->extra_palettes));
  for (unsigned i = 0U; i < line_count; ++i) {
    const GenesisRasterLine *line = lines != NULL ? genesis_vdp_field_line(lines, extra, i) : uniform;
    unsigned slot = palette_count;
    /* A palette identical to an earlier line's reuses its slot; the previous line is by far the likeliest match. */
    for (unsigned candidate = palette_count; candidate-- > 0U;) {
      const uint8_t *existing = candidate == 0U ? frame_out->palette_snapshot : frame_out->extra_palettes[candidate - 1U];
      if (memcmp(existing, line->cram, GENESIS_VDP_CRAM_BYTES) == 0) {
        slot = candidate;
        break;
      }
    }
    if (slot == palette_count) {
      /* GENESIS_FRAME_MAX_PALETTES (256) is more than a field's lines (224 or 240): a new slot always fits. */
      uint8_t *target = slot == 0U ? frame_out->palette_snapshot : frame_out->extra_palettes[slot - 1U];
      memcpy(target, line->cram, GENESIS_VDP_CRAM_BYTES);
      ++palette_count;
    }
    slot_of_line[i] = slot;
    if (lines == NULL) break; /* uniform state: one slot covers every line */
  }
  for (unsigned row = 0U; row < first.height; ++row) {
    const unsigned field_line = first.im2 ? row / 2U : row;
    const GenesisRasterLine *line = lines != NULL ? genesis_vdp_field_line(lines, extra, field_line) : uniform;
    if (journaled) {
      while (applied < raster->vram_write_count && (unsigned)raster->vram_writes[applied].line < field_line) {
        work_vram[raster->vram_writes[applied].address] = raster->vram_writes[applied].value;
        ++applied;
        ++ctx.vram_version;
      }
    }
    if (aux != NULL) {
      GenesisVdpSpriteEntry selected[20];
      unsigned count = 0U;
      unsigned cells = 0U;
      genesis_vdp_render_row_impl(&ctx, line, row, &frame_out->pixels[(size_t)row * first.width], &aux->layer[(size_t)row * first.width]);
      /* the budget the VDP itself evaluates for this line (the SAME selection the row composer used) */
      if (genesis_vdp_select_row_sprites(&ctx, line, row, selected, NULL, &count) != 0) count = 0U;
      for (unsigned i = 0U; i < count; ++i) cells += selected[i].width_cells;
      aux->row_hw_sprites[row] = (uint8_t)count;
      aux->row_hw_cells[row] = (uint8_t)cells;
    } else {
      genesis_vdp_render_row(&ctx, line, row, &frame_out->pixels[(size_t)row * first.width]);
    }
    frame_out->row_palette[row] = (uint8_t)(lines != NULL ? slot_of_line[field_line] : 0U);
  }
  frame_out->width = (uint16_t)first.width;
  frame_out->height = (uint16_t)first.height;
  frame_out->palette_count = (uint16_t)palette_count;
  if (aux != NULL) {
    aux->width = (uint16_t)first.width;
    aux->height = (uint16_t)first.height;
    aux->sprite_limit = (uint8_t)(first.h40 ? 20U : 16U);
    aux->cell_budget = (uint8_t)(first.h40 ? 40U : 32U);
    aux->cell_height = (uint8_t)first.cell_height;
    aux->im2 = (uint8_t)(first.im2 ? 1U : 0U);
  }
  if (with_digest) {
    frame_out->digest_omitted = 0U;
    genesis_vdp_frame_digest(frame_out, frame_out->frame_digest);
  } else {
    /* SEG-127-T003: the caller asked for a digest-free frame (live presentation). The digest field is explicitly zeroed (never stale,
     * never uninitialized) and the artifact says so, which keeps genesis_frame_artifact_is_populated() true. */
    frame_out->digest_omitted = 1U;
    memset(frame_out->frame_digest, 0, sizeof(frame_out->frame_digest));
  }
  return 0;
}

int genesis_vdp_produce_frame_raster(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                                      const GenesisRasterFrameState *raster, GenesisFrameArtifact *frame_out) {
  if (vram == NULL || raster == NULL || frame_out == NULL) {
    return -1;
  }
  return genesis_vdp_render_frame(vram, raster, NULL, frame_out, 1, NULL, NULL);
}

int genesis_vdp_produce_frame_raster_undigested(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                                                const GenesisRasterFrameState *raster, GenesisFrameArtifact *frame_out) {
  if (vram == NULL || raster == NULL || frame_out == NULL) {
    return -1;
  }
  return genesis_vdp_render_frame(vram, raster, NULL, frame_out, 0, NULL, NULL);
}

int genesis_vdp_produce_frame(const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                               const uint8_t vsram[GENESIS_VDP_VSRAM_BYTES],
                               const uint8_t cram[GENESIS_VDP_CRAM_BYTES],
                               const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                               GenesisFrameArtifact *frame_out) {
  GenesisRasterLine uniform;
  if (vram == NULL || vsram == NULL || cram == NULL || registers == NULL || frame_out == NULL) {
    return -1;
  }
  memcpy(uniform.registers, registers, sizeof(uniform.registers));
  memcpy(uniform.cram, cram, sizeof(uniform.cram));
  memcpy(uniform.vsram, vsram, sizeof(uniform.vsram));
  return genesis_vdp_render_frame(vram, NULL, &uniform, frame_out, 1, NULL, NULL);
}

int genesis_vdp_produce_frame_raster_50hz(const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster,
                                          const GenesisRasterLine *extra, unsigned field_lines, GenesisFrameArtifact *frame_out) {
  if (vram == NULL || raster == NULL || frame_out == NULL || field_lines == 0U) return -1;
  return genesis_vdp_render_field(vram, raster, NULL, frame_out, 1, NULL, NULL, field_lines, extra);
}

int genesis_vdp_produce_frame_50hz(const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const uint8_t vsram[GENESIS_VDP_VSRAM_BYTES],
                                   const uint8_t cram[GENESIS_VDP_CRAM_BYTES], const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                   unsigned field_lines, GenesisFrameArtifact *frame_out) {
  GenesisRasterLine uniform;
  if (vram == NULL || vsram == NULL || cram == NULL || registers == NULL || frame_out == NULL || field_lines == 0U) return -1;
  memcpy(uniform.registers, registers, sizeof(uniform.registers));
  memcpy(uniform.cram, cram, sizeof(uniform.cram));
  memcpy(uniform.vsram, vsram, sizeof(uniform.vsram));
  return genesis_vdp_render_field(vram, NULL, &uniform, frame_out, 1, NULL, NULL, field_lines, NULL);
}

static const uint8_t *genesis_vdp_frame_row_palette(const GenesisFrameArtifact *frame, unsigned row);

/* --- SEG-140 (ADR 0303): read-only decode helpers for authored virtual sprites and the frame's layer/budget side data. Nothing here changes a normal render. --- */

int genesis_vdp_produce_frame_aux(const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const uint8_t vsram[GENESIS_VDP_VSRAM_BYTES],
                                  const uint8_t cram[GENESIS_VDP_CRAM_BYTES], const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                  GenesisFrameArtifact *frame_out, GenesisVdpFrameAux *aux_out) {
  GenesisRasterLine uniform;
  if (vram == NULL || vsram == NULL || cram == NULL || registers == NULL || frame_out == NULL || aux_out == NULL) return -1;
  memcpy(uniform.registers, registers, sizeof(uniform.registers));
  memcpy(uniform.cram, cram, sizeof(uniform.cram));
  memcpy(uniform.vsram, vsram, sizeof(uniform.vsram));
  memset(aux_out, 0, sizeof(*aux_out));
  return genesis_vdp_render_frame(vram, NULL, &uniform, frame_out, 1, aux_out, NULL);
}

int genesis_vdp_produce_frame_raster_aux(const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster,
                                         GenesisFrameArtifact *frame_out, GenesisVdpFrameAux *aux_out) {
  if (vram == NULL || raster == NULL || frame_out == NULL || aux_out == NULL) return -1;
  memset(aux_out, 0, sizeof(*aux_out));
  return genesis_vdp_render_frame(vram, raster, NULL, frame_out, 0, aux_out, NULL);
}

int genesis_vdp_decode_sprite_rgba(const GenesisVdpSpriteEntry *sprite, const uint8_t vram[GENESIS_VDP_VRAM_BYTES],
                                   const uint8_t cram[GENESIS_VDP_CRAM_BYTES], uint8_t *rgba_out, size_t capacity) {
  unsigned width_px;
  unsigned height_px;
  if (sprite == NULL || vram == NULL || cram == NULL || rgba_out == NULL) return -1;
  if (sprite->width_cells < 1U || sprite->width_cells > 4U || sprite->height_cells < 1U || sprite->height_cells > 4U || sprite->palette > 3U) return -1;
  width_px = sprite->width_cells * GENESIS_VDP_TILE_WIDTH;
  height_px = sprite->height_cells * genesis_vdp_sprite_cell_height_px(sprite);
  if (capacity < (size_t)width_px * height_px * 4U) return -1;
  for (unsigned y = 0U; y < height_px; ++y) {
    for (unsigned x = 0U; x < width_px; ++x) {
      uint8_t index = 0U;
      uint8_t *out = &rgba_out[((size_t)y * width_px + x) * 4U];
      GenesisRgb888 color = {0, 0, 0};
      /* the VDP's own pattern/flip resolution: the sprite is positioned at the origin so (x, y) is sprite-local */
      GenesisVdpSpriteEntry local = *sprite;
      local.x = 0;
      local.y = 0;
      if (genesis_vdp_resolve_sprite_pixel(&local, vram, x, y, &index) != 0) return -1;
      if (index == GENESIS_VDP_TRANSPARENT_PALETTE_INDEX) {
        out[0] = out[1] = out[2] = out[3] = 0U;
        continue;
      }
      if (genesis_vdp_decode_cram_entry(cram, genesis_vdp_cram_index(sprite->palette, index), &color) != 0) return -1;
      out[0] = color.r;
      out[1] = color.g;
      out[2] = color.b;
      out[3] = 255U;
    }
  }
  return 0;
}

const uint8_t *genesis_vdp_frame_row_cram(const GenesisFrameArtifact *frame, unsigned row) {
  return frame == NULL ? NULL : genesis_vdp_frame_row_palette(frame, row);
}

/* --- SEG-148-T015 (ADR 0360): presentation-side sprite suppression (frame_extension.h). --- */
static uint8_t g_suppress_request[GENESIS_SPRITE_SUPPRESS_BYTES];   /* what the adapter asked for, for the frame being produced */
static uint8_t g_suppress_applied[GENESIS_SPRITE_SUPPRESS_BYTES];   /* what the last production left out */
static int g_suppress_requested, g_suppress_active, g_suppress_voided;
static GenesisFrameArtifact g_suppressed_native;
static GenesisVdpColumnScroll g_columns;   /* ADR 0380: the adapter's column values, for the frame being produced */
static int g_columns_set;
void genesis_vdp_column_scroll_set(const GenesisVdpColumnScroll *columns) {
  g_columns_set = columns != NULL;
  if (columns != NULL && columns != &g_columns) g_columns = *columns;
}
const GenesisVdpColumnScroll *genesis_vdp_column_scroll(void) { return g_columns_set ? &g_columns : NULL; }

void genesis_vdp_sprite_suppress_set(const uint8_t mask[GENESIS_SPRITE_SUPPRESS_BYTES]) {
  uint8_t any = 0U;
  if (mask != NULL)
    for (unsigned i = 0U; i < GENESIS_SPRITE_SUPPRESS_BYTES; ++i) any |= mask[i];
  g_suppress_requested = any != 0U;
  g_suppress_voided = 0;
  if (g_suppress_requested) memcpy(g_suppress_request, mask, sizeof g_suppress_request);
}

void genesis_vdp_sprite_suppress_void(void) {
  if (g_suppress_requested) g_suppress_voided = 1;
}

const GenesisFrameArtifact *genesis_vdp_sprite_suppressed_native(void) { return g_suppress_active ? &g_suppressed_native : NULL; }

/* ADR 0377: see frame_extension.h. */
static struct {
  uint8_t request[GENESIS_SPRITE_SUPPRESS_BYTES], applied[GENESIS_SPRITE_SUPPRESS_BYTES];
  int requested, active, voided;
  GenesisFrameArtifact native;
} g_suppress_saved;
const uint8_t *genesis_vdp_sprite_suppress_save(void) {
  memcpy(g_suppress_saved.request, g_suppress_request, sizeof g_suppress_request);
  memcpy(g_suppress_saved.applied, g_suppress_applied, sizeof g_suppress_applied);
  g_suppress_saved.requested = g_suppress_requested;
  g_suppress_saved.active = g_suppress_active;
  g_suppress_saved.voided = g_suppress_voided;
  if (g_suppress_active) g_suppress_saved.native = g_suppressed_native;
  return g_suppress_active ? g_suppress_saved.applied : NULL;
}
void genesis_vdp_sprite_suppress_restore(void) {
  memcpy(g_suppress_request, g_suppress_saved.request, sizeof g_suppress_request);
  memcpy(g_suppress_applied, g_suppress_saved.applied, sizeof g_suppress_applied);
  g_suppress_requested = g_suppress_saved.requested;
  g_suppress_active = g_suppress_saved.active;
  g_suppress_voided = g_suppress_saved.voided;
  if (g_suppress_active) g_suppressed_native = g_suppress_saved.native;
}

int genesis_vdp_produce_frame_raster_presented_aux(const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster,
                                                   GenesisFrameArtifact *frame_out, GenesisVdpFrameAux *aux_out) {
  if (vram == NULL || raster == NULL || frame_out == NULL || aux_out == NULL) return -1;
  memset(aux_out, 0, sizeof(*aux_out));
  return genesis_vdp_render_frame(vram, raster, NULL, frame_out, 0, aux_out, g_suppress_active ? g_suppress_applied : NULL);
}

/* ADR 0417: the colours of every pixel byte under one CRAM state. Consecutive rows almost always share it, so they share the decoded table; the shadowed and highlighted entries
 * (`intense`) are decoded only for a state under which a row uses them. Four bytes per entry, so that a pixel is one 32-bit copy. */
typedef struct GenesisVdpColours {
  int normal, intense;
  uint8_t cram[GENESIS_VDP_CRAM_BYTES];
  uint8_t rgb[256][4];
} GenesisVdpColours;

static void genesis_vdp_colours_decode(GenesisVdpColours *colours, unsigned from, unsigned to, unsigned step) {
  for (unsigned i = from; i < to; i += step) {
    GenesisRgb888 color = {0, 0, 0};
    (void)genesis_vdp_decode_pixel(colours->cram, i, &color);
    colours->rgb[i][0] = color.r;
    colours->rgb[i][1] = color.g;
    colours->rgb[i][2] = color.b;
    colours->rgb[i][3] = 0U;
  }
}

static void genesis_vdp_colours_set(GenesisVdpColours *colours, const uint8_t cram[GENESIS_VDP_CRAM_BYTES]) {
  if (colours->normal || colours->intense) {
    if (memcmp(colours->cram, cram, sizeof colours->cram) == 0) return;
    for (unsigned i = 0U; i < GENESIS_VDP_CRAM_ENTRY_COUNT; ++i) { /* a mid-frame palette write changes a few entries */
      if (colours->cram[i * 2U] == cram[i * 2U] && colours->cram[i * 2U + 1U] == cram[i * 2U + 1U]) continue;
      memcpy(&colours->cram[i * 2U], &cram[i * 2U], 2U);
      if (colours->normal) genesis_vdp_colours_decode(colours, i, i + 1U, 1U);
      if (colours->intense) genesis_vdp_colours_decode(colours, i + GENESIS_VDP_CRAM_ENTRY_COUNT, GENESIS_VDP_PIXEL_INTENSITY_MASK, GENESIS_VDP_CRAM_ENTRY_COUNT);
    }
    return;
  }
  memcpy(colours->cram, cram, sizeof colours->cram);
}

/* RGB24 of `count` pixel bytes; -1 if one of them has both intensity bits set (the pixels before it are written). */
static int genesis_vdp_write_rgb(GenesisVdpColours *colours, const uint8_t *restrict pixels, unsigned count, uint8_t *restrict out) {
  uint64_t bits = 0U;
  unsigned done = 0U;
  for (; done + 8U <= count; done += 8U) bits |= genesis_vdp_load8(&pixels[done]);
  for (; done < count; ++done) bits |= pixels[done];
  if (!colours->normal) {
    genesis_vdp_colours_decode(colours, 0U, GENESIS_VDP_CRAM_ENTRY_COUNT, 1U);
    colours->normal = 1;
  }
  if ((bits & GENESIS_VDP_BYTES8(GENESIS_VDP_PIXEL_INTENSITY_MASK)) != 0U) {
    if (!colours->intense) {
      genesis_vdp_colours_decode(colours, GENESIS_VDP_CRAM_ENTRY_COUNT, GENESIS_VDP_PIXEL_INTENSITY_MASK, 1U);
      colours->intense = 1;
    }
    for (unsigned i = 0U; i < count; ++i) {
      if (pixels[i] >= GENESIS_VDP_PIXEL_INTENSITY_MASK) return -1;
      memcpy(&out[i * 3U], colours->rgb[pixels[i]], 3U);
    }
    return 0;
  }
  if (count == 0U) return 0;
  done = 0U;
#if defined(GENESIS_VDP_WORD_ORDER)
  for (; done + 2U < count; done += 2U) { /* two pixels in one store; its last two bytes are overwritten by the next one */
    uint32_t first, second;
    memcpy(&first, colours->rgb[pixels[done]], 4U);
    memcpy(&second, colours->rgb[pixels[done + 1U]], 4U);
    genesis_vdp_store8(&out[done * 3U], (uint64_t)(first & 0xFFFFFFU) | ((uint64_t)second << 24));
  }
#endif
  for (; done + 1U < count; ++done) memcpy(&out[done * 3U], colours->rgb[pixels[done]], 4U); /* the fourth byte is overwritten by the next pixel */
  memcpy(&out[(count - 1U) * 3U], colours->rgb[pixels[count - 1U]], 3U);
  return 0;
}

static int genesis_vdp_frame_row_rgb(GenesisVdpColours *colours, const GenesisFrameArtifact *frame, unsigned row, uint8_t *rgb_out);

/* --- SEG-118 (ADR 0262): Level 2 extended backgrounds. Presentation only: reads the same raster state/VRAM journal the native render used and the
 * finished native artifact, writes only the caller's RGB24 surface. Only Plane A, Plane B and the backdrop exist off-screen; sprites join them
 * only for a Level 3 request (SEG-121, `request == 2`) and only as the frame's own SAT places them. Every off-screen pixel is sampled by the same plane code as the visible columns, so scenery is real VDP data, never invented. --- */

static void genesis_ext_unavailable(GenesisExtensionResult *out, GenesisExtensionReason reason) {
  memset(out, 0, sizeof(*out));
  out->status = GENESIS_EXT_UNAVAILABLE;
  out->reason = (uint8_t)reason;
}

/* Do the 2-cell vertical-scroll groups of this plane disagree while a group beside the picture has no value of its own? (If they agree, the edge columns' value is exactly the off-screen columns' value.) */
static int genesis_ext_vscroll_unknown(const GenesisVdpRowPlane *plane, unsigned left_cols, unsigned width, unsigned right_cols) {
  int differs = 0, group;
  const int last = genesis_vdp_plane_group(plane, (int64_t)width + (int64_t)right_cols - 1);
  if (!plane->per_column) return 0;
  for (unsigned g = 1U; g < plane->groups; ++g) differs |= plane->vscroll[g] != plane->vscroll[0];
  if (!differs) return 0;
  for (group = left_cols != 0U ? genesis_vdp_plane_group(plane, -(int64_t)left_cols) : 0; group <= last; ++group)
    if ((group < 0 || group >= (int)plane->groups) && !genesis_vdp_plane_group_known(plane, group)) return 1;
  return 0;
}

/* Level 3 pre-check, before anything is written: every captured line the frame uses must carry a decodable SAT base and the picture's own horizontal
 * resolution (the sprite limits and the SAT size depend on it). Returns 0 when the sprite state of the whole frame is unambiguous. The native render
 * silently draws no sprites on a line it cannot decode; the extension instead serves the whole frame as Level 2, never half a sprite layer. */
static int genesis_ext_sprite_state_ok(const GenesisRasterFrameState *raster, const GenesisVdpDisplayGeometry *geometry, unsigned height) {
  const unsigned lines = geometry->im2 ? (height + 1U) / 2U : height;
  for (unsigned l = 0U; l < lines; ++l) {
    uint32_t sat_base;
    const uint16_t *registers = raster->lines[l].registers;
    if (genesis_vdp_sat_base_address(registers, &sat_base) != 0) return -1;
    if ((genesis_vdp_hres_is_h40(registers) != 0) != (geometry->h40 != 0)) return -1;
  }
  return 0;
}

/* The sprite pixels of the row that win over the two planes (the same order genesis_vdp_compose_row applies). With shadow/highlight an operator pixel is never drawn, so it is not a visible sprite pixel (ADR 0347). */
static inline uint32_t genesis_ext_count_sprite_pixels_block(const uint8_t *a, const uint8_t *b, const uint8_t *sprites, unsigned count, int ste) {
  const uint8_t operators = ste ? (uint8_t)GENESIS_VDP_STE_HIGHLIGHT_OPERATOR : (uint8_t)0xFFU;
  uint8_t shown = 0U;   /* a block holds at most 16 */
  for (unsigned i = 0U; i < count; ++i) {
    const uint8_t s = sprites[i], pa = a[i], pb = b[i];
    const uint8_t covered = (uint8_t)((genesis_vdp_mask((pa & GENESIS_VDP_PACKED_INDEX) != 0) & pa) | (genesis_vdp_mask((pb & GENESIS_VDP_PACKED_INDEX) != 0) & pb));
    const uint8_t seen = (uint8_t)(genesis_vdp_mask(s != 0) & genesis_vdp_mask(((uint8_t)(s | (uint8_t)~covered) & GENESIS_VDP_PACKED_PRIORITY) != 0) & genesis_vdp_mask((uint8_t)(s & GENESIS_VDP_PACKED_CRAM) < operators));
    shown = (uint8_t)(shown + (seen & 1U));
  }
  return shown;
}
static uint32_t genesis_ext_count_sprite_pixels(const uint8_t *a, const uint8_t *b, const uint8_t *sprites, unsigned count, int ste) {
  uint32_t shown = 0U;
  GENESIS_VDP_BLOCKS(count, shown += genesis_ext_count_sprite_pixels_block(&a[i], &b[i], &sprites[i], n, ste));
  return shown;
}

/* What a scenery provider answered on one row of one plane. */
typedef struct GenesisExtAnswers {
  uint32_t exact, approximate, faults;
} GenesisExtAnswers;

static int64_t genesis_vdp_cell_of(int64_t v) { return v >= 0 ? v / (int64_t)GENESIS_VDP_TILE_WIDTH : -((-v + (int64_t)GENESIS_VDP_TILE_WIDTH - 1) / (int64_t)GENESIS_VDP_TILE_WIDTH); }
/* `v` brought into the half turn around 0 of a circle of `span`. */
static int64_t genesis_vdp_shortest(int64_t v, unsigned span) {
  const int64_t m = (int64_t)genesis_vdp_wrap_coordinate(v, span);
  return m > (int64_t)(span / 2U) ? m - (int64_t)span : m;
}

static void genesis_ext_record_begin(GenesisVdpBeside *b, unsigned width, unsigned left_cols) {
  memset(b->count, 0, sizeof b->count);
  b->plane_w = b->plane_h = 0U;
  b->x0[0] = (int16_t)-(int)left_cols;
  b->x0[1] = (int16_t)width;
  b->first[0] = 0U;
  b->first[1] = (uint8_t)(left_cols / GENESIS_VDP_TILE_WIDTH + 2U);
}
static void genesis_ext_record_cell(GenesisVdpBeside *b, const GenesisVdpRowPlane *plane, unsigned row, int x0, int64_t x, int32_t v, uint16_t word) {
  const unsigned run = x0 == (int)b->x0[0] && x0 < 0 ? 0U : 1U;
  const int64_t k = genesis_vdp_cell_of(x - plane->hscroll) - genesis_vdp_cell_of((int64_t)x0 - plane->hscroll);
  if (row >= GENESIS_VIEW_SHIFT_ROWS || k < 0 || (uint64_t)k + b->first[run] >= (run == 0U ? b->first[1] : GENESIS_VDP_BESIDE_CELLS)) return;
  b->plane_w = (uint16_t)plane->width_px;
  b->plane_h = (uint16_t)plane->height_px;
  b->hscroll[plane->index][row] = (int16_t)plane->hscroll;
  b->word[plane->index][row][b->first[run] + (unsigned)k] = word;
  b->vscroll[plane->index][row][b->first[run] + (unsigned)k] = (int16_t)v;
  b->count[plane->index][row][run] = (uint8_t)(k + 1);
}
/* The recorded word of the plane cell that a shifted view shows at column `x` / `row` under vertical scroll `v`; 0 when the recorded picture did not show that cell beside itself. */
static int genesis_ext_recorded_word(const GenesisVdpBeside *b, const GenesisVdpRowPlane *plane, unsigned row, int64_t x, int32_t v, uint16_t *word) {
  const unsigned p = plane->index;
  int64_t r = (int64_t)row;
  if (b == NULL || b->plane_w != plane->width_px || b->plane_h != plane->height_px) return 0;
  for (unsigned step = 0U; step < 4U && r >= 0 && r < (int64_t)GENESIS_VIEW_SHIFT_ROWS; ++step) {   /* the row the cell was on; its scroll is known once the row is */
    const int64_t h = b->hscroll[p][r], at = x + genesis_vdp_shortest(h - plane->hscroll, b->plane_w);
    const unsigned run = at < b->x0[1] ? 0U : 1U;
    const int64_t k = genesis_vdp_cell_of(at - h) - genesis_vdp_cell_of(b->x0[run] - h);
    int64_t next;
    if (k < 0 || k >= (int64_t)b->count[p][r][run]) return 0;
    next = (int64_t)row + genesis_vdp_shortest((int64_t)v - b->vscroll[p][r][b->first[run] + k], b->plane_h);
    if (next == r) { *word = b->word[p][r][b->first[run] + k]; return 1; }
    r = next;
  }
  return 0;
}
/* ADR 0436: the columns beside a picture between two frames. Every cell is shown as the frame had it that showed it: the finished frame (in the picture or beside it), else the one before. */
static void genesis_ext_view_columns(const GenesisVdpRenderContext *ctx, const GenesisVdpRowPlane *plane, unsigned row, int x0, unsigned count, uint8_t *out) {
  GenesisVdpRenderContext gone = *ctx;
  if (g_view_shift->before != NULL) gone.vram = g_view_shift->before;
  for (unsigned i = 0U; i < count;) {
    const int64_t x = (int64_t)x0 + (int64_t)i;
    const int group = genesis_vdp_plane_group(plane, x);
    const int32_t v = genesis_vdp_plane_group_scroll(plane, group, 0);
    const unsigned tile_x = genesis_vdp_wrap_coordinate(x - (int64_t)plane->hscroll, GENESIS_VDP_TILE_WIDTH);
    const unsigned tile_y = genesis_vdp_plane_y(row, v, plane->height_px) % ctx->geometry.cell_height;
    const GenesisVdpRenderContext *from = ctx;
    unsigned run = GENESIS_VDP_TILE_WIDTH - tile_x;
    uint16_t word = 0U;
    if (run > count - i) run = count - i;
    if (genesis_vdp_view_cell_on_screen(ctx, plane, x, row, group, tile_x, tile_y, 0, (int)ctx->geometry.width)) {
      word = genesis_vdp_plane_nametable_word(ctx->vram, ctx, plane, x, v, row);
    } else if (!genesis_ext_recorded_word(g_view_shift->beside, plane, row, x, v, &word)) {
      from = &gone;
      if (!genesis_ext_recorded_word(g_view_shift->beside_before, plane, row, x, v, &word)) word = genesis_vdp_plane_nametable_word(gone.vram, ctx, plane, x, v, row);
    }
    genesis_vdp_plane_cell_from_word(from, plane, x, v, row, word, run, &out[i]);
    i += run;
  }
}

/* One plane over `count` columns beside the picture from screen column `x0` on. Without a provider it is the plane itself. With one, every cell is asked for: the host's own adapter (`compat_private_words`)
 * answers from the cell alone, so one question serves the cell's columns and counts once for each; any other provider is asked per column, in column order. */
static void genesis_ext_plane_columns(const GenesisVdpRenderContext *ctx, const GenesisFrameExtension *target, int scenery, const uint8_t *frame_start_vram, const GenesisVdpRowPlane *plane,
                                      unsigned row, int x0, unsigned count, uint8_t *out, GenesisExtAnswers *answers) {
  if (count == 0U) return;
  if (!scenery) {
    genesis_vdp_plane_row(ctx, plane, row, x0, x0 + (int)count, 0, out);
    return;
  }
  if (g_view_shift != NULL && g_view_shift->beside != NULL && row < GENESIS_VIEW_SHIFT_ROWS) {
    genesis_ext_view_columns(ctx, plane, row, x0, count, out);
    answers->exact += count;
    return;
  }
  for (unsigned i = 0U; i < count;) {
    const int64_t x = (int64_t)x0 + (int64_t)i;
    const int32_t v = genesis_vdp_plane_group_scroll(plane, genesis_vdp_plane_group(plane, x), 0);
    uint32_t *counter = &answers->exact;
    uint16_t word = 0U;
    unsigned run = 1U;
    int answer = target->compat->scenery_word(target->compat_state, plane->index, row, (int)x, (int)plane->hscroll, (int)v, &word);
    if (target->compat_private_words != 0U) {
      run = GENESIS_VDP_TILE_WIDTH - genesis_vdp_wrap_coordinate(x - (int64_t)plane->hscroll, GENESIS_VDP_TILE_WIDTH);
      if (run > count - i) run = count - i;
      if (answer > 0 && (answer & GENESIS_COMPAT_WORD_APPROXIMATE) != 0) {   /* SEG-148-T019: presented, never credited */
        const int plain = answer & ~GENESIS_COMPAT_WORD_APPROXIMATE;
        if (plain == 1 || plain == GENESIS_COMPAT_WORD_VDP_START) { answer = plain; counter = &answers->approximate; }
      }
    }
    if (answer == GENESIS_COMPAT_WORD_VDP_START && target->compat_private_words != 0U) {   /* SEG-152-T007: the ABI 1 own_plane answer (a credited provider word) */
      *counter += run;
      word = genesis_vdp_plane_nametable_word(frame_start_vram, ctx, plane, x, v, row);
    } else if (answer == 1) {
      *counter += run;
    } else {
      if (answer != GENESIS_COMPAT_WORD_GENERIC) answers->faults += run;   /* ADR 0314: a plane left to the generic extension is not a failure */
      word = genesis_vdp_plane_nametable_word(ctx->vram, ctx, plane, x, v, row);
    }
    if (target->beside != NULL && g_view_shift == NULL) genesis_ext_record_cell(target->beside, plane, row, x0, x, v, word);
    genesis_vdp_plane_cell_from_word(ctx, plane, x, v, row, word, run, &out[i]);
    i += run;
  }
}

int genesis_vdp_produce_extension(const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster,
                                  const GenesisFrameArtifact *native, const GenesisFrameExtension *target,
                                  GenesisExtensionResult *out) {
  GenesisVdpRenderContext ctx = {0};
  GenesisVdpDisplayGeometry geometry;
  uint8_t work_vram[GENESIS_VDP_VRAM_BYTES];
  unsigned side = 0U, applied = 0U, width, height;
  unsigned left_cols, right_cols;   /* ADR 0315: the produced columns left and right of the picture; left + right = 2 * side always */
  int placement_shift = 0, placement_requested = 0;
  int32_t placement_left = 0;
  size_t pitch, needed;
  uint8_t flags = 0U;
  uint8_t sprite_reason = 0U;
  uint32_t sprite_pixels = 0U;
  int journaled, sprites;
  const uint8_t *frame_start_vram;
  unsigned compat_accepted = 0U;
  char compat_scene[GENESIS_COMPAT_SCENE_MAX + 1] = {0};
  uint8_t compat_reason = 0U;
  uint32_t compat_faults = 0U;
  uint32_t compat_words = 0U;   /* ADR 0314: cells the provider actually answered with a word (a plane left to the generic extension answers none) */
  uint32_t compat_approximate_words = 0U;   /* SEG-148-T019: cells answered with a word the provider marked approximate (presented, never counted in compat_words) */
  uint8_t authored_rows[(GENESIS_FRAME_MAX_HEIGHT + 7U) / 8U] = {0};
  uint16_t authored_row_count = 0U;
  uint8_t plane_authored_rows[2][(GENESIS_FRAME_MAX_HEIGHT + 7U) / 8U];   /* SEG-148-T019: the row provenance per plane, and the rows that presented approximate words */
  uint8_t approximate_rows[2][(GENESIS_FRAME_MAX_HEIGHT + 7U) / 8U];
  uint16_t plane_authored_row_count[2], approximate_row_count[2];
  unsigned hud_rows = 0U;
  unsigned top_rows = 0U;   /* ADR 0353 */
  uint16_t compat_overlay_w = 0U, compat_overlay_h = 0U, compat_overlay_fx = 0U, compat_overlay_fy = 0U;
  uint32_t compat_layer_count = 0U, compat_layer_bad = 0U;
  GenesisCompatLayer compat_layers[GENESIS_COMPAT_LAYERS_MAX] = {{0}};
  GenesisVirtualSpriteOutcome vsprite_outcome;   /* SEG-140-T008: filled only when a set was submitted */
  int vsprite_submitted = 0;
  memset(&vsprite_outcome, 0, sizeof vsprite_outcome);
  int replacement_void = 0;   /* SEG-148-T015: survives the one extra pass */
  GenesisVirtualSpriteOutcome rejected_outcome;
  memset(&rejected_outcome, 0, sizeof rejected_outcome);
  uint8_t sprite_buffer[GENESIS_VDP_ROW_BUFFER(GENESIS_EXT_MAX_WIDTH)]; /* Level 3: the row's sprite layer over columns -left_cols .. width + right_cols - 1 */
  uint8_t *const sprite_row = sprite_buffer + GENESIS_VDP_ROW_MARGIN;
  GenesisVdpSpriteList sprite_list;
  GenesisVdpColours colours, native_colours;
  colours.normal = colours.intense = native_colours.normal = native_colours.intense = 0;
  sprite_list.valid = 0;
  ctx.sprite_list = &sprite_list;
  memset(sprite_buffer, 0, sizeof sprite_buffer);
  g_suppress_active = 0;
  genesis_vdp_column_scroll_set(NULL);
  if (out == NULL) return -1;
  if (vram == NULL || raster == NULL || native == NULL || target == NULL || target->pixels == NULL) {
    if (out != NULL) genesis_ext_unavailable(out, GENESIS_EXT_REASON_INVALID_REQUEST);
    return -1;
  }
  width = GENESIS_FRAME_ARTIFACT_WIDTH(native);
  height = GENESIS_FRAME_ARTIFACT_HEIGHT(native);
  if (genesis_vdp_display_geometry(raster->lines[0].registers, &geometry) != 0 || geometry.width != width || geometry.height != height ||
      width == 0U || width > GENESIS_FRAME_MAX_WIDTH || height == 0U || height > GENESIS_FRAME_MAX_HEIGHT) {
    genesis_ext_unavailable(out, GENESIS_EXT_REASON_NATIVE_GEOMETRY);
    return -1;
  }
  if (target->plan == NULL || target->plan(target->plan_ctx, width, height, &side) != 0 || side == 0U) {
    genesis_ext_unavailable(out, GENESIS_EXT_REASON_NO_PLAN);
    return -1;
  }
  if (side > GENESIS_EXT_MAX_SIDE) {
    genesis_ext_unavailable(out, GENESIS_EXT_REASON_INVALID_REQUEST);
    return -1;
  }
  pitch = ((size_t)width + 2U * side) * 3U;
  needed = pitch * height;
  const int classes_ok = target->classes != NULL && target->classes_capacity >= ((size_t)width + 2U * side) * height;   /* ADR 0312: priority classes are recorded only into a buffer that holds the whole surface */
  if (needed > target->capacity) {
    genesis_ext_unavailable(out, GENESIS_EXT_REASON_TARGET_TOO_SMALL);
    return -1;
  }
  sprites = target->request >= GENESIS_EXT_MODE_SPRITES;
  if (sprites && genesis_ext_sprite_state_ok(raster, &geometry, height) != 0) {
    sprites = 0; /* ambiguous sprite state: serve the whole frame as Level 2 (nothing of the sprite layer is drawn) */
    sprite_reason = (uint8_t)GENESIS_EXT_REASON_SPRITE_STATE;
  }
  journaled = raster->has_vram_journal != 0U && raster->vram_write_count <= GENESIS_RASTER_VRAM_WRITE_CAPACITY;
  if (!journaled) flags |= GENESIS_EXT_FLAG_NO_VRAM_JOURNAL;
  ctx.vram = vram;
  ctx.geometry = geometry;
  frame_start_vram = journaled ? raster->vram_start : vram;   /* SEG-152-T007: the VRAM an ABI 1 provider is handed as frame->vram */
  if (journaled) {
    memcpy(work_vram, raster->vram_start, sizeof(work_vram));
    ctx.vram = work_vram;
  }
  /* SEG-124: ask the verified provider (if any) whether it serves this frame. It sees only the frame's own raster state and the snapshot taken at the previous onset. */
  if (target->compat != NULL && target->compat_components != 0U) {
    GenesisCompatFrame cf;
    GenesisCompatDecision decision;
    memset(&cf, 0, sizeof(cf));
    memset(&decision, 0, sizeof(decision));
    cf.requested = target->compat_components & target->compat->components;
    if (target->compat->abi_version != GENESIS_NATIVE_COMPAT_ABI || target->compat->prepare == NULL || cf.requested == 0U) {
      compat_reason = (uint8_t)GENESIS_COMPAT_FAULT;
    } else if ((target->compat_caps & GENESIS_CAP_FRAME_WORK_RAM) != 0U && (!target->compat_ram_valid || target->compat_ram == NULL)) {
      compat_reason = (uint8_t)GENESIS_COMPAT_STALE_STATE;
    } else {
      /* the host grants exactly the capabilities the verified package declared; everything is a read-only view */
      cf.host = genesis_native_compat_host();
      cf.work_ram = (target->compat_caps & GENESIS_CAP_FRAME_WORK_RAM) != 0U ? target->compat_ram : NULL;
      if ((target->compat_caps & GENESIS_CAP_FRAME_VDP) != 0U) {
        cf.lines = (const GenesisCompatLine *)(const void *)raster->lines;
        cf.line_count = height < GENESIS_RASTER_MAX_LINES ? height : GENESIS_RASTER_MAX_LINES;
        cf.vram = journaled ? raster->vram_start : vram;
      }
      cf.width = width;
      cf.height = height;
      cf.side = side;
      genesis_vdp_sprite_suppress_set(NULL);   /* SEG-148-T015: a request lives for one production */
      genesis_vdp_column_scroll_set(NULL);
      target->compat->prepare(target->compat_state, &cf, &decision);
      compat_accepted = decision.accepted & cf.requested;
      compat_reason = compat_accepted != 0U ? (uint8_t)GENESIS_COMPAT_OK : decision.reason;
      if (decision.has_left_px != 0U && compat_reason == (uint8_t)GENESIS_COMPAT_OK) { placement_requested = 1; placement_left = decision.left_px; }   /* a framing request needs an OK verdict, not an accepted component */
      if (compat_accepted != 0U) {   /* a scene name is accepted only as a bounded token; anything else is dropped, never repaired */
        size_t n = 0U;
        while (n <= GENESIS_COMPAT_SCENE_MAX && decision.scene[n] != '\0') ++n;
        if (n >= 1U && n <= GENESIS_COMPAT_SCENE_MAX) {
          size_t i;
          for (i = 0U; i < n; ++i) {
            const char c = decision.scene[i];
            if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) break;
          }
          if (i == n) memcpy(compat_scene, decision.scene, n);
        }
      }
    }
  }
  /* ADR 0315: a provider may place the picture asymmetrically: `left_px` source columns left of it, the rest of the planned total (2 * side) on the right. The host validates it against the plan it is
   * using right now; a missing, out-of-range or stale (the provider's request is bound to the plan it saw, checked by the adapter) request is exactly the centred layout, never a reinterpretation. */
  left_cols = right_cols = side;
  if (placement_requested && placement_left >= 0 && (unsigned)placement_left <= 2U * side) {
    left_cols = (unsigned)placement_left;
    right_cols = 2U * side - left_cols;
    placement_shift = (int)left_cols - (int)side;
  }
  ctx.beside_left = (int)left_cols;
  ctx.beside_right = (int)right_cols;
  if (target->beside != NULL && g_view_shift == NULL) genesis_ext_record_begin(target->beside, width, left_cols);
  /* ADR 0318: a window-plane HUD band is the run of rows at the bottom of the picture on which the window plane owns BOTH picture edges. The window plane does not exist off-screen, so beside the band there is nothing
   * to show: the band's extension columns are the backdrop (no Plane A, no Plane B), never tiles of the level. Rows above the run, and a window that owns only one edge, keep the behaviour of ADR 0262. */
  while (hud_rows < height) {
    const unsigned r = height - 1U - hud_rows;
    const GenesisRasterLine *hl = &raster->lines[geometry.im2 ? r / 2U : r];
    if (!genesis_vdp_window_covers(hl->registers, &geometry, 0U, r) || !genesis_vdp_window_covers(hl->registers, &geometry, width - 1U, r)) break;
    ++hud_rows;
  }
  /* ADR 0353: a TOP band is the run of rows from the first one on which the window plane owns every column. This is a geometric policy (the window's content is never inspected): the window is fixed
   * to the screen, so when the picture is placed asymmetrically the band is recomposed below with its window pixels at the centre of the planned total (the column a centred picture would have) and
   * Plane B and the sprites at the placement. A centred picture needs nothing (its native rows already are that). A window that covers the whole picture is not a band. Bounded fallback (rule 5): a
   * provider that can submit virtual sprites keeps the window at the placement, because the compositor draws them over the native picture and its classes, window included. It is decided on
   * the adapter and its capabilities, never on what one frame accepted, so the HUD does not move between frames. */
  if (placement_shift != 0 && !(target->vsprite_set != NULL && (target->compat_components & GENESIS_COMPAT_SPRITES) != 0U && (target->compat_caps & GENESIS_CAP_OVERLAY_RGBA) != 0U &&
                                target->overlay_rgba != NULL)) {
    while (top_rows < height) {
      const GenesisRasterLine *tl = &raster->lines[geometry.im2 ? top_rows / 2U : top_rows];
      unsigned x;
      for (x = 0U; x < width; x += 8U)
        if (!genesis_vdp_window_covers(tl->registers, &geometry, x, top_rows)) break;
      if (x < width || !genesis_vdp_window_covers(tl->registers, &geometry, width - 1U, top_rows)) break;
      ++top_rows;
    }
    if (top_rows + hud_rows > height) top_rows = 0U;
  }
  /* SEG-148-T015 (ADR 0360): entries the adapter named are left out of the whole presented picture (native area, columns beside it, band rows, the composition of virtual sprites), never of the guest's own
   * artifact. They go together with the HUD the provider draws: without an accepted HUD component nothing is suppressed, and if that output turns out not to be delivered the frame is produced again without it. */
  if (g_suppress_requested && !g_suppress_voided && (compat_accepted & GENESIS_COMPAT_HUD) != 0U && target->overlay_rgba != NULL) {
    memcpy(g_suppress_applied, g_suppress_request, sizeof g_suppress_applied);
    g_suppress_active = genesis_vdp_render_frame(vram, raster, NULL, &g_suppressed_native, 0, NULL, g_suppress_applied) == 0 &&
                        GENESIS_FRAME_ARTIFACT_WIDTH(&g_suppressed_native) == width && GENESIS_FRAME_ARTIFACT_HEIGHT(&g_suppressed_native) == height;
  }
produce_rows:
  ctx.suppress = g_suppress_active ? g_suppress_applied : NULL;
  ctx.columns = genesis_vdp_column_scroll();
  flags = journaled ? 0U : (uint8_t)GENESIS_EXT_FLAG_NO_VRAM_JOURNAL;
  applied = 0U;
  if (journaled) memcpy(work_vram, raster->vram_start, sizeof(work_vram));
  ++ctx.vram_version;
  sprite_pixels = 0U;
  compat_faults = compat_words = compat_approximate_words = 0U;
  memset(authored_rows, 0, sizeof authored_rows);
  authored_row_count = 0U;
  memset(plane_authored_rows, 0, sizeof plane_authored_rows);
  memset(approximate_rows, 0, sizeof approximate_rows);
  memset(plane_authored_row_count, 0, sizeof plane_authored_row_count);
  memset(approximate_row_count, 0, sizeof approximate_row_count);
  compat_overlay_w = compat_overlay_h = compat_overlay_fx = compat_overlay_fy = 0U;
  compat_layer_count = compat_layer_bad = 0U;
  memset(compat_layers, 0, sizeof compat_layers);
  memset(&vsprite_outcome, 0, sizeof vsprite_outcome);
  vsprite_submitted = 0;
  for (unsigned row = 0U; row < height; ++row) {
    uint8_t a_buffer[GENESIS_VDP_ROW_BUFFER(GENESIS_EXT_MAX_WIDTH)], b_buffer[GENESIS_VDP_ROW_BUFFER(GENESIS_EXT_MAX_WIDTH)];   /* the row's planes, by surface column */
    uint8_t *const a_row = a_buffer + GENESIS_VDP_ROW_MARGIN, *const b_row = b_buffer + GENESIS_VDP_ROW_MARGIN;
    const int hud_row = row >= height - hud_rows;
    const unsigned field_line = geometry.im2 ? row / 2U : row;
    const GenesisRasterLine *line = &raster->lines[field_line];
    uint8_t *dst = target->pixels + (size_t)row * pitch;
    uint8_t *classes_row = classes_ok ? target->classes + (size_t)row * ((size_t)width + 2U * side) : NULL;   /* ADR 0312: this row's winner classes (extension columns only) */
    GenesisVdpRowPlane plane_a, plane_b;
    unsigned backdrop = 0U;
    const uint32_t faults_before = compat_faults;
    uint32_t exact_words[2] = {0U, 0U}, approximate_words[2] = {0U, 0U};   /* SEG-148-T019: provider words of this row, per plane */
    int row_window_edge = 0;
    const int ste = genesis_vdp_shadow_highlight_enabled(line->registers);
    const int scenery = (compat_accepted & GENESIS_COMPAT_SCENERY) != 0U;
    const unsigned total = width + 2U * side;
    const int blanked = genesis_vdp_display_blanked(line->registers);   /* beside the picture as in it: the backdrop alone */
    if (journaled) {
      while (applied < raster->vram_write_count && (unsigned)raster->vram_writes[applied].line < field_line) {
        work_vram[raster->vram_writes[applied].address] = raster->vram_writes[applied].value;
        ++applied;
        ++ctx.vram_version;
      }
    }
    (void)genesis_vdp_backdrop_cram_index(line->registers, &backdrop);
    genesis_vdp_prepare_row_plane(&ctx, line, GENESIS_VDP_PLANE_A, row, &plane_a);
    genesis_vdp_prepare_row_plane(&ctx, line, GENESIS_VDP_PLANE_B, row, &plane_b);
    if (sprites) (void)genesis_vdp_build_sprite_row(&ctx, line, row, -(int)left_cols, width + 2U * side, sprite_row); /* pre-checked: cannot fail */
    if (genesis_ext_vscroll_unknown(&plane_a, left_cols, width, right_cols) || genesis_ext_vscroll_unknown(&plane_b, left_cols, width, right_cols)) flags |= GENESIS_EXT_FLAG_COLUMN_VSCROLL;
    /* The native centre is copied verbatim from the finished artifact (the host also re-uploads it from the native picture). */
    if (genesis_vdp_frame_row_rgb(&native_colours, g_suppress_active ? &g_suppressed_native : native, row, dst + (size_t)left_cols * 3U) != 0) {
      genesis_ext_unavailable(out, GENESIS_EXT_REASON_NATIVE_GEOMETRY);
      return -1;
    }
    for (int s = 0; s < 2; ++s) {
      /* s == 0: the `side` columns left of the picture (x = -side .. -1); s == 1: the `side` columns right of it (x = width .. width + side - 1). */
      const int left = s == 0;
      const unsigned edge_x = left ? 0U : width - 1U;
      const int window_edge = genesis_vdp_window_covers(line->registers, &geometry, edge_x, row);
      if (window_edge) { flags |= GENESIS_EXT_FLAG_WINDOW_EDGE; row_window_edge = 1; }
      {
        const unsigned count = left ? left_cols : right_cols;
        const size_t at = left ? 0U : (size_t)left_cols + width;   /* the side's first surface column */
        const int x0 = left ? -(int)left_cols : (int)width;
        uint8_t pixels[GENESIS_EXT_MAX_WIDTH];
        GenesisExtAnswers answers[2] = {{0U, 0U, 0U}, {0U, 0U, 0U}};
        if (count == 0U) continue;
        /* The window plane does not exist off-screen: on rows where it owns the edge, Plane A is left out there (never repeated or guessed). */
        if (window_edge) memset(a_row + at, 0, count);
        else genesis_ext_plane_columns(&ctx, target, scenery, frame_start_vram, &plane_a, row, x0, count, a_row + at, &answers[0]);
        if (hud_row) memset(b_row + at, 0, count);   /* ADR 0318: the backdrop beside a window-plane HUD band */
        else genesis_ext_plane_columns(&ctx, target, scenery, frame_start_vram, &plane_b, row, x0, count, b_row + at, &answers[1]);
        for (unsigned p = 0U; p < 2U; ++p) {
          exact_words[p] += answers[p].exact;
          approximate_words[p] += answers[p].approximate;
          compat_faults += answers[p].faults;
        }
        if (row < top_rows) continue;   /* a band row is composed as a whole, and its sprite pixels counted, below */
        if (blanked) {
          memset(pixels, (int)backdrop, count);
          if (classes_row != NULL) memset(classes_row + at, GENESIS_VDP_LAYER_BACKDROP, count);
        } else {
          if (sprites) sprite_pixels += genesis_ext_count_sprite_pixels(a_row + at, b_row + at, sprite_row + at, count, ste);
          if (classes_row != NULL) memset(classes_row + at, GENESIS_VDP_LAYER_BACKDROP, count);
          genesis_vdp_compose_row(a_row + at, b_row + at, sprite_row + at, count, backdrop, ste, pixels, classes_row != NULL ? classes_row + at : NULL);   /* ADR 0312: the class of the very layer that gave a pixel its colour */
        }
        genesis_vdp_colours_set(&colours, line->cram);
        (void)genesis_vdp_write_rgb(&colours, pixels, count, dst + at * 3U);   /* a composed row holds no invalid byte */
      }
    }
    compat_words += exact_words[0] + exact_words[1];
    for (unsigned p = 0U; p < 2U; ++p) {
      const uint8_t bit = (uint8_t)(1U << (row & 7U));
      compat_approximate_words += approximate_words[p];
      if (row >= GENESIS_FRAME_MAX_HEIGHT) continue;
      if (approximate_words[p] != 0U) { approximate_rows[p][row >> 3U] |= bit; ++approximate_row_count[p]; }
      if ((compat_accepted & GENESIS_COMPAT_SCENERY) != 0U && compat_faults == faults_before && exact_words[p] != 0U && !row_window_edge) { plane_authored_rows[p][row >> 3U] |= bit; ++plane_authored_row_count[p]; }
    }
    if ((compat_accepted & GENESIS_COMPAT_SCENERY) != 0U && compat_faults == faults_before && exact_words[0] + exact_words[1] != 0U && !row_window_edge && row < GENESIS_FRAME_MAX_HEIGHT) { authored_rows[row >> 3U] |= (uint8_t)(1U << (row & 7U)); ++authored_row_count; }
    if (row < top_rows) {
      /* ADR 0353: recompose the whole surface row. Surface column X shows the placed picture's screen column X - left_cols (Plane B, sprites) and the centred window's screen column X - side.
       * Every input is the one the rest of the frame uses: inside the picture Plane B is the native VRAM plane (as the native picture has it); beside it, the candidate resolved above for that very
       * cell (a provider's word, a frame-start VRAM answer or the generic sample: never resolved twice); the sprites are the row's sprite layer (built once when the sprite level is produced). A column
       * the window does not reach has no Plane A, as above (the window owns both edges). The sprite accounting of a band row is done here, on the pixels actually shown. */
      const int left_blank = (line->registers[0] & GENESIS_VDP_REG0_LEFT_BLANK_BIT) != 0U;
      const size_t right_at = (size_t)left_cols + width;
      uint8_t pixels[GENESIS_EXT_MAX_WIDTH], classes[GENESIS_EXT_MAX_WIDTH];
      memset(classes, GENESIS_VDP_LAYER_BACKDROP, total);
      if (blanked) {
        memset(pixels, (int)backdrop, total);
      } else {
        uint8_t inside_b[GENESIS_VDP_ROW_BUFFER(GENESIS_FRAME_MAX_WIDTH)];
        genesis_vdp_plane_row(&ctx, &plane_b, row, 0, (int)width, 1, inside_b + GENESIS_VDP_ROW_MARGIN);
        memcpy(b_row + left_cols, inside_b + GENESIS_VDP_ROW_MARGIN, width);
        memset(a_row, 0, total);
        genesis_vdp_window_row(&ctx, line->registers, row, 1, a_row + side);
        if (!sprites) {   /* the sprite level is not produced: the band's picture columns still need the native sprites, the columns beside it have none */
          if (genesis_vdp_build_sprite_row(&ctx, line, row, -(int)left_cols, total, sprite_row) != 0) memset(sprite_buffer, 0, sizeof sprite_buffer);
          memset(sprite_row, 0, left_cols);
          memset(sprite_row + right_at, 0, right_cols);
        }
        sprite_pixels += genesis_ext_count_sprite_pixels(a_row, b_row, sprite_row, left_cols, ste);
        sprite_pixels += genesis_ext_count_sprite_pixels(a_row + right_at, b_row + right_at, sprite_row + right_at, right_cols, ste);
        genesis_vdp_compose_row(a_row, b_row, sprite_row, total, backdrop, ste, pixels, classes);
        if (left_blank) memset(pixels + left_cols, (int)backdrop, GENESIS_VDP_TILE_WIDTH);
        if (!sprites) memset(sprite_buffer, 0, sizeof sprite_buffer);
      }
      genesis_vdp_colours_set(&colours, line->cram);
      (void)genesis_vdp_write_rgb(&colours, pixels, total, dst);
      if (classes_row != NULL) {
        memcpy(classes_row, classes, left_cols);
        memcpy(classes_row + right_at, classes + right_at, right_cols);
      }
    }
  }
  if (sprites) flags |= GENESIS_EXT_FLAG_SPRITES_BEST_EFFORT;
  /* SEG-124: the provider's HUD overlay (a separate layer the host draws after side treatment; it never enters the extension surface). SEG-140-T004: plus its positioned layers. */
  {
    GenesisCompatOverlay overlay;
    memset(&overlay, 0, sizeof(overlay));
    if ((compat_accepted & GENESIS_COMPAT_HUD) != 0U && target->overlay_rgba != NULL) {
      int drew;
      overlay.rgba = target->overlay_rgba;
      overlay.capacity = GENESIS_COMPAT_OVERLAY_BYTES;
      memset(overlay.rgba, 0, GENESIS_COMPAT_OVERLAY_BYTES);
      if (target->layer_rgba != NULL) {
        overlay.layer_rgba = target->layer_rgba;
        overlay.layer_capacity = GENESIS_COMPAT_LAYER_BYTES;
        memset(overlay.layer_rgba, 0, GENESIS_COMPAT_LAYER_BYTES);
      }
      if (target->vsprite_set != NULL && (target->compat_components & GENESIS_COMPAT_SPRITES) != 0U && (target->compat_caps & GENESIS_CAP_OVERLAY_RGBA) != 0U) {
        memset(target->vsprite_set, 0, sizeof *target->vsprite_set);   /* a set is one frame: nothing of frame N-1 is visible to frame N */
        overlay.vsprites = target->vsprite_set;
      }
      drew = target->compat->hud != NULL && target->compat->hud(target->compat_state, &overlay) != 0;
      if (replacement_void) drew = 0;   /* SEG-148-T015: the game's sprites are showing: none of what replaces them */
      vsprite_submitted = drew && overlay.vsprites != NULL && overlay.vsprites->count > 0U;
      if (!drew || overlay.width == 0U || overlay.height == 0U || overlay.width > GENESIS_COMPAT_OVERLAY_MAX_W || overlay.height > GENESIS_COMPAT_OVERLAY_MAX_H) {
        overlay.width = 0U;
        overlay.height = 0U;
      }
      /* The layer transport is checked PER LAYER (SEG-140-T004, ADR 0303): a descriptor whose image would leave the host's buffer is flagged (bit i of `compat_layer_bad`) and keeps its
       * slot, so the presenter rejects exactly that layer with a diagnostic and never forms a pointer to it; its valid siblings keep their order and z. Descriptors beyond the four
       * the host holds are only counted (the presenter reports them as rejected by count). */
      if (drew && target->layer_rgba != NULL) {
        const uint32_t n = overlay.layer_count < GENESIS_COMPAT_LAYERS_MAX ? overlay.layer_count : GENESIS_COMPAT_LAYERS_MAX;
        compat_layer_count = overlay.layer_count < 255U ? overlay.layer_count : 255U;
        for (uint32_t i = 0U; i < n; ++i) {
          const GenesisCompatLayer *l = &overlay.layers[i];
          if (l->width == 0U || l->height == 0U || (uint64_t)l->offset + (uint64_t)l->width * (uint64_t)l->height * 4U > GENESIS_COMPAT_LAYER_BYTES) compat_layer_bad |= 1U << i;
        }
        memcpy(compat_layers, overlay.layers, sizeof compat_layers);
      }
    }
    compat_overlay_w = overlay.width;
    compat_overlay_h = overlay.height;
    compat_overlay_fx = overlay.fallback_x;
    compat_overlay_fy = overlay.fallback_y;
  }
  /* SEG-140-T008: the virtual-sprite set the provider submitted for this frame goes through the adapter's compositor (the F14 compositor: validation as a whole, the VDP's own decoder and priority
   * rules, the original budget accounting), now, while the frame's raster state and VRAM are valid. Zero commands: none of this runs. */
  if (vsprite_submitted) {
    const unsigned host_flags = ((target->compat_caps & GENESIS_CAP_FRAME_WORK_RAM) != 0U && target->compat_ram_valid ? GENESIS_VSPRITE_HOST_STATE_VERIFIED : 0U) | (sprites ? GENESIS_VSPRITE_HOST_EXT_SPRITES : 0U);
    if (target->vsprite_compose == NULL || target->vsprite_compose(target->vsprite_ctx, target->vsprite_set, host_flags, vram, raster, g_suppress_active ? &g_suppressed_native : native, target->pixels, classes_ok ? target->classes : NULL, side, placement_shift, &vsprite_outcome) != 0) {
      memset(&vsprite_outcome, 0, sizeof vsprite_outcome);
      vsprite_outcome.status = (uint8_t)GENESIS_VSPRITE_STATUS_REJECTED;
      vsprite_outcome.reason = (uint8_t)GENESIS_VSPRITE_REJ_ARGUMENTS;
    }
    vsprite_outcome.state_verified = (host_flags & GENESIS_VSPRITE_HOST_STATE_VERIFIED) != 0U ? 1U : 0U;
  }
  /* SEG-148-T015: the game's sprites and what replaces them are one group. Entries were named but stay (withdrawn by the adapter, a set the compositor did not compose, a layer image the host cannot read):
   * nothing of the replacement is delivered, or the HUD would be shown twice. Nothing drawn at all: the sprites stay. Either way one more pass without suppression; prepare() is not run again. */
  if (!replacement_void && (g_suppress_requested || g_suppress_voided)) {
    const uint32_t composed = vsprite_outcome.status == (uint8_t)GENESIS_VSPRITE_STATUS_COMPOSED ? vsprite_outcome.pixels_authored + vsprite_outcome.pixels_verified : 0U;
    const int rejected = vsprite_submitted && vsprite_outcome.status != (uint8_t)GENESIS_VSPRITE_STATUS_COMPOSED;
    if (!g_suppress_active || g_suppress_voided || !g_suppress_requested || compat_layer_bad != 0U || rejected) {
      replacement_void = 1;
      if (rejected) rejected_outcome = vsprite_outcome;   /* the diagnostic is kept */
      g_suppress_active = 0;
      goto produce_rows;
    }
    if (compat_overlay_w == 0U && compat_layer_count == 0U && composed == 0U && g_suppress_active) {
      g_suppress_active = 0;
      g_suppress_requested = 0;
      goto produce_rows;
    }
  }
  if (replacement_void && rejected_outcome.status != 0U) vsprite_outcome = rejected_outcome;
  memset(out, 0, sizeof(*out));
  if (g_suppress_active)
    for (unsigned i = 0U; i < GENESIS_SPRITE_SUPPRESS_ENTRIES; ++i) out->sprites_suppressed = (uint8_t)(out->sprites_suppressed + ((g_suppress_applied[i >> 3U] >> (i & 7U)) & 1U));
  out->hud_rows = (uint16_t)hud_rows;
  out->top_band_rows = (uint16_t)top_rows;
  out->status = flags == 0U ? GENESIS_EXT_AVAILABLE : GENESIS_EXT_PARTIAL;
  out->flags = flags;
  out->mode = (uint8_t)(sprites ? GENESIS_EXT_MODE_SPRITES : GENESIS_EXT_MODE_BACKGROUNDS);
  out->sprite_reason = sprite_reason;
  out->sprite_pixels = sprite_pixels;
  out->compat_accepted = (uint8_t)compat_accepted;
  out->replacement_withdrawn = (uint8_t)replacement_void;
  memcpy(out->scene, compat_scene, sizeof out->scene);
  out->compat_reason = compat_faults != 0U ? (uint8_t)GENESIS_COMPAT_FAULT : compat_reason;
  /* Authored provenance: scenery came from the provider on every off-screen cell AND nothing degraded the frame. The sprite layer is whatever the game submitted (Level 3 stays Partial). */
  out->authored = (uint8_t)((compat_accepted & GENESIS_COMPAT_SCENERY) != 0U && compat_faults == 0U && compat_words != 0U && compat_approximate_words == 0U && (flags & (GENESIS_EXT_FLAG_WINDOW_EDGE | GENESIS_EXT_FLAG_COLUMN_VSCROLL | GENESIS_EXT_FLAG_NO_VRAM_JOURNAL)) == 0U);
  if ((flags & (GENESIS_EXT_FLAG_COLUMN_VSCROLL | GENESIS_EXT_FLAG_NO_VRAM_JOURNAL)) == 0U) { memcpy(out->authored_rows, authored_rows, sizeof out->authored_rows); out->authored_row_count = authored_row_count;
    memcpy(out->plane_authored_rows, plane_authored_rows, sizeof out->plane_authored_rows);
    memcpy(out->plane_authored_row_count, plane_authored_row_count, sizeof out->plane_authored_row_count); }
  memcpy(out->approximate_rows, approximate_rows, sizeof out->approximate_rows);
  memcpy(out->approximate_row_count, approximate_row_count, sizeof out->approximate_row_count);
  out->overlay_w = compat_overlay_w;
  out->overlay_h = compat_overlay_h;
  out->overlay_fx = compat_overlay_fx;
  out->overlay_fy = compat_overlay_fy;
  out->layer_count = (uint8_t)compat_layer_count;
  out->layer_bad = (uint8_t)compat_layer_bad;
  memcpy(out->layers, compat_layers, sizeof out->layers);
  if (vsprite_submitted || vsprite_outcome.status != 0U) out->vsprite = vsprite_outcome;
  out->native_w = (uint16_t)width;
  out->native_h = (uint16_t)height;
  out->side = (uint16_t)side;
  out->shift = (int16_t)placement_shift;   /* ADR 0315: picture column = side + shift; 0 = centred */
  out->pitch = (uint32_t)pitch;
  return 0;
}

/* SEG-055: the single artifact -> RGB conversion shared by every consumer (PPM export, SDL presentation, tests), so
 * headless capture and the window agree by construction. */
/* The CRAM bytes (128) governing one output row (palette slot 0 is `palette_snapshot`, slot k >= 1 is
 * `extra_palettes[k - 1]`), or NULL when the row/slot is outside the artifact. */
static const uint8_t *genesis_vdp_frame_row_palette(const GenesisFrameArtifact *frame, unsigned row) {
  unsigned slot;
  if (row >= GENESIS_FRAME_ARTIFACT_HEIGHT(frame)) return NULL;
  slot = frame->row_palette[row];
  if (slot == 0U) return frame->palette_snapshot;
  if (slot >= GENESIS_FRAME_MAX_PALETTES || slot >= (unsigned)frame->palette_count) return NULL;
  return frame->extra_palettes[slot - 1U];
}

static int genesis_vdp_frame_row_rgb(GenesisVdpColours *colours, const GenesisFrameArtifact *frame, unsigned row, uint8_t *rgb_out) {
  const uint8_t *palette = genesis_vdp_frame_row_palette(frame, row);
  const unsigned width = GENESIS_FRAME_ARTIFACT_WIDTH(frame);
  if (palette == NULL || width > GENESIS_FRAME_MAX_WIDTH || GENESIS_FRAME_ARTIFACT_HEIGHT(frame) > GENESIS_FRAME_MAX_HEIGHT) return -1;
  genesis_vdp_colours_set(colours, palette);
  return genesis_vdp_write_rgb(colours, &frame->pixels[(size_t)row * width], width, rgb_out);
}

int genesis_vdp_frame_row_rgb888(const GenesisFrameArtifact *frame, unsigned row, uint8_t *rgb_out) {
  GenesisVdpColours colours;
  if (frame == NULL || rgb_out == NULL) return -1;
  colours.normal = colours.intense = 0;
  return genesis_vdp_frame_row_rgb(&colours, frame, row, rgb_out);
}

int genesis_vdp_frame_rgb888(const GenesisFrameArtifact *frame, uint8_t *rgb_out, size_t stride) {
  GenesisVdpColours colours;
  if (frame == NULL || rgb_out == NULL) return -1;
  colours.normal = colours.intense = 0;
  for (unsigned row = 0U; row < GENESIS_FRAME_ARTIFACT_HEIGHT(frame); ++row)
    if (genesis_vdp_frame_row_rgb(&colours, frame, row, rgb_out + (size_t)row * stride) != 0) return -1;
  return 0;
}
