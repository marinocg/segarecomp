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

/* One pattern pixel of cell (`cell_col`, `cell_row`) of `sprite` in sprite-local pattern space (after flipping). In
 * interlace mode 2 a pattern is 8x16 (64 bytes, rows stored consecutively). Every address wraps in the 64 KiB VRAM. */
static uint8_t genesis_vdp_sprite_pattern_pixel(const GenesisVdpSpriteEntry *sprite,
                                                const uint8_t vram[GENESIS_VDP_VRAM_BYTES], unsigned mirrored_x,
                                                unsigned mirrored_y) {
  const unsigned cell_h = genesis_vdp_sprite_cell_height_px(sprite);
  const unsigned cell_col = mirrored_x / GENESIS_VDP_TILE_WIDTH;
  const unsigned cell_row = mirrored_y / cell_h;
  const unsigned tile_col = mirrored_x % GENESIS_VDP_TILE_WIDTH;
  const unsigned tile_row = mirrored_y % cell_h;
  /* Column-major multi-cell tile order (see citation); the 11-bit tile number wraps. */
  const uint32_t tile_offset = (uint32_t)cell_col * (uint32_t)sprite->height_cells + (uint32_t)cell_row;
  const uint32_t effective_tile = ((uint32_t)sprite->tile_index + tile_offset) & GENESIS_VDP_TILE_INDEX_MASK;
  const uint32_t tile_bytes = sprite->interlace_mode2 ? 2U * GENESIS_VDP_TILE_BYTES : GENESIS_VDP_TILE_BYTES;
  const uint32_t addr = (effective_tile * tile_bytes + tile_row * 4U + tile_col / 2U) & (GENESIS_VDP_VRAM_BYTES - 1U);
  const uint8_t byte_value = vram[addr];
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
} GenesisVdpRenderContext;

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

/* One plane/window nametable entry + tile row -> a candidate pixel. `tile_x`/`tile_y` are pre-flip pattern
 * coordinates (tile_y in [0, cell_height)). */
static GenesisVdpCandidatePixel genesis_vdp_fetch_cell_pixel(const GenesisVdpRenderContext *ctx,
                                                             GenesisVdpNametableEntry entry, unsigned tile_x,
                                                             unsigned tile_y) {
  const unsigned cell_h = ctx->geometry.cell_height;
  GenesisVdpCandidatePixel candidate;
  if (entry.h_flip) tile_x = GENESIS_VDP_TILE_WIDTH - 1U - tile_x;
  if (entry.v_flip) tile_y = cell_h - 1U - tile_y;
  {
    const uint32_t tile_bytes = ctx->geometry.im2 ? 2U * GENESIS_VDP_TILE_BYTES : GENESIS_VDP_TILE_BYTES;
    const uint32_t addr = ((uint32_t)entry.tile_index * tile_bytes + tile_y * 4U + tile_x / 2U) &
                          (GENESIS_VDP_VRAM_BYTES - 1U);
    const uint8_t byte_value = ctx->vram[addr];
    const uint8_t pattern = (tile_x % 2U == 0U) ? (uint8_t)(byte_value >> 4) : (uint8_t)(byte_value & 0x0FU);
    candidate.opaque = (uint8_t)(pattern != GENESIS_VDP_TRANSPARENT_PALETTE_INDEX);
    candidate.priority = entry.priority;
    candidate.palette = entry.palette;
    candidate.index = pattern;
  }
  return candidate;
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
static GenesisVdpNametableEntry genesis_vdp_window_entry(const GenesisVdpRenderContext *ctx,
                                                         const uint16_t registers[GENESIS_VDP_REGISTER_COUNT],
                                                         unsigned x, unsigned row) {
  const uint32_t mask = ctx->geometry.h40 ? 0xF000U : 0xF800U;
  const uint32_t base = ((uint32_t)registers[3] << 10) & mask;
  const unsigned stride_cells = ctx->geometry.h40 ? 64U : 32U;
  const unsigned cell_col = x / GENESIS_VDP_TILE_WIDTH;
  const unsigned cell_row = row / ctx->geometry.cell_height;
  const uint32_t addr = base + ((uint32_t)cell_row * stride_cells + cell_col) * 2U;
  return genesis_vdp_decode_nametable_word((uint16_t)genesis_vdp_be16(ctx->vram, addr));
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

/* Plane A or B candidate at screen column `x` (which may lie outside [0, width): SEG-118 samples the same plane beyond the picture, wrapping
 * through the plane exactly as the visible columns do) and row, with the vertical scroll `vscroll` of its column. */
/* The VDP's own name-table word of the plane cell under screen column `x` / `row` (the addressing of genesis_vdp_plane_candidate_at, shared by SEG-152-T007's frame-start read), from `vram`. */
static uint16_t genesis_vdp_plane_nametable_word(const uint8_t *vram, const GenesisVdpRenderContext *ctx, const GenesisVdpRowPlane *plane, int64_t x, int32_t vscroll, unsigned row) {
  const unsigned plane_x = genesis_vdp_wrap_coordinate(x - (int64_t)plane->hscroll, plane->width_px);
  const unsigned plane_y = genesis_vdp_plane_y(row, vscroll, plane->height_px);
  const unsigned cell_col = plane_x / GENESIS_VDP_TILE_WIDTH;
  const unsigned cell_row = plane_y / ctx->geometry.cell_height;
  const uint32_t addr = plane->base + ((uint32_t)cell_row * plane->width_cells + cell_col) * 2U;
  return (uint16_t)genesis_vdp_be16(vram, addr);
}

static GenesisVdpCandidatePixel genesis_vdp_plane_candidate_at(const GenesisVdpRenderContext *ctx,
                                                               const GenesisVdpRowPlane *plane, int64_t x, int32_t vscroll,
                                                               unsigned row) {
  const unsigned plane_x = genesis_vdp_wrap_coordinate(x - (int64_t)plane->hscroll, plane->width_px);
  const unsigned plane_y = genesis_vdp_plane_y(row, vscroll, plane->height_px);
  const GenesisVdpNametableEntry entry =
      genesis_vdp_decode_nametable_word(genesis_vdp_plane_nametable_word(ctx->vram, ctx, plane, x, vscroll, row));
  return genesis_vdp_fetch_cell_pixel(ctx, entry, plane_x % GENESIS_VDP_TILE_WIDTH,
                                      plane_y % ctx->geometry.cell_height);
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

/* SEG-124 (ADR 0267): the same candidate as genesis_vdp_plane_candidate_at, but the name-table word of the world cell beneath an off-screen column comes from a verified
 * native compatibility provider instead of the (wrapped) nametable. Pattern, flips, palette line and priority are decoded exactly as for any cell. */
static GenesisVdpCandidatePixel genesis_vdp_plane_candidate_from_word(const GenesisVdpRenderContext *ctx, const GenesisVdpRowPlane *plane, int64_t x,
                                                                      int32_t vscroll, unsigned row, uint16_t word) {
  const unsigned plane_x = genesis_vdp_wrap_coordinate(x - (int64_t)plane->hscroll, plane->width_px);
  const unsigned plane_y = genesis_vdp_plane_y(row, vscroll, plane->height_px);
  return genesis_vdp_fetch_cell_pixel(ctx, genesis_vdp_decode_nametable_word(word), plane_x % GENESIS_VDP_TILE_WIDTH, plane_y % ctx->geometry.cell_height);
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
static int genesis_vdp_select_row_sprites(const GenesisVdpRenderContext *ctx, const GenesisRasterLine *line, unsigned row,
                                          GenesisVdpSpriteEntry selected[20], uint8_t selected_entry[20], unsigned *selected_count_out) {
  const unsigned max_sprites = ctx->geometry.h40 ? GENESIS_VDP_SAT_H40_MAX_SPRITES : GENESIS_VDP_SAT_H32_MAX_SPRITES;
  const unsigned per_line_limit = ctx->geometry.h40 ? 20U : 16U;
  unsigned selected_count = 0U;
  unsigned visited[GENESIS_VDP_SAT_H40_MAX_SPRITES] = {0};
  uint32_t sat_base = 0U;
  unsigned current = 0U;
  *selected_count_out = 0U;
  if (genesis_vdp_sat_base_address(line->registers, &sat_base) != 0) return -1;
  for (unsigned step = 0U; step < max_sprites; ++step) {
    GenesisVdpSpriteEntry entry;
    const uint32_t addr = sat_base + (uint32_t)current * GENESIS_VDP_SPRITE_ENTRY_BYTES;
    int64_t top;
    int64_t bottom;
    if (visited[current] != 0U || addr + GENESIS_VDP_SPRITE_ENTRY_BYTES > GENESIS_VDP_VRAM_BYTES) break;
    visited[current] = 1U;
    entry = genesis_vdp_decode_sprite_entry_ex(&ctx->vram[addr], ctx->geometry.im2 ? 1 : 0);
    if (g_view_shift != NULL) {
      entry.x += g_view_shift->sprite_dx[current];
      entry.y += g_view_shift->sprite_dy[current];
    }
    top = entry.y;
    bottom = top + (int64_t)entry.height_cells * (int64_t)ctx->geometry.cell_height;
    if ((int64_t)row >= top && (int64_t)row < bottom) {
      if (selected_count == per_line_limit) break; /* sprite overflow: the rest of the list is not drawn */
      if (selected_entry != NULL) selected_entry[selected_count] = (uint8_t)current;
      selected[selected_count++] = entry;
    }
    if (entry.link == 0U || entry.link >= max_sprites) break;
    current = entry.link;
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
                                        unsigned row, int x_origin, unsigned span, GenesisVdpCandidatePixel *out) {
  const unsigned cell_budget_start = ctx->geometry.h40 ? 40U : 32U;
  GenesisVdpSpriteEntry selected[20];
  unsigned selected_count = 0U;
  unsigned cell_budget = cell_budget_start;
  uint8_t entry_of[20];
  memset(out, 0, (size_t)span * sizeof(out[0]));
  if (genesis_vdp_select_row_sprites(ctx, line, row, selected, entry_of, &selected_count) != 0) return -1;
  selected_count = genesis_vdp_unmasked_sprites(ctx, line, row, entry_of, selected_count);
  for (unsigned s = 0U; s < selected_count && cell_budget != 0U; ++s) {
    const GenesisVdpSpriteEntry *sprite = &selected[s];
    const unsigned width_px = sprite->width_cells * GENESIS_VDP_TILE_WIDTH;
    const unsigned height_px = sprite->height_cells * ctx->geometry.cell_height;
    unsigned drawn_cells = sprite->width_cells < cell_budget ? sprite->width_cells : cell_budget;
    unsigned local_y = (unsigned)((int64_t)row - sprite->y);
    unsigned mirrored_y = sprite->v_flip ? (height_px - 1U - local_y) : local_y;
    cell_budget -= drawn_cells;
    /* SEG-148-T015: a suppressed entry is evaluated exactly as before (it used its place in the line's sprite limit and its cells of the budget); only its pixels are not written */
    if (ctx->suppress != NULL && (ctx->suppress[entry_of[s] >> 3U] & (1U << (entry_of[s] & 7U))) != 0U) continue;
    for (unsigned local_x = 0U; local_x < drawn_cells * GENESIS_VDP_TILE_WIDTH; ++local_x) {
      const int64_t screen_x = (int64_t)sprite->x + (int64_t)local_x - (int64_t)x_origin;
      unsigned mirrored_x;
      uint8_t pattern;
      if (screen_x < 0 || screen_x >= (int64_t)span || out[screen_x].opaque) continue;
      mirrored_x = sprite->h_flip ? (width_px - 1U - local_x) : local_x;
      pattern = genesis_vdp_sprite_pattern_pixel(sprite, ctx->vram, mirrored_x, mirrored_y);
      if (pattern == GENESIS_VDP_TRANSPARENT_PALETTE_INDEX) continue;
      out[screen_x].opaque = 1U;
      out[screen_x].priority = sprite->priority;
      out[screen_x].palette = sprite->palette;
      out[screen_x].index = pattern;
    }
  }
  return 0;
}

/* Six-layer priority order, highest to lowest: sprite-high, planeA/window-high, planeB-high, sprite-low,
 * planeA/window-low, planeB-low, then the backdrop -- see the priority citation in vdp_render.h. */
/* SEG-140-T003: `layer_out` (may be NULL, then folded away) reports which class of native content produced the pixel: backdrop, low-priority or high-priority. */
static inline unsigned genesis_vdp_select_cram_index(const GenesisVdpCandidatePixel *plane_a,
                                              const GenesisVdpCandidatePixel *plane_b,
                                              const GenesisVdpCandidatePixel *sprite, unsigned backdrop, uint8_t *layer_out) {
  const GenesisVdpCandidatePixel *winner = NULL;
  if (sprite->opaque && sprite->priority) {
    winner = sprite;
  } else if (plane_a->opaque && plane_a->priority) {
    winner = plane_a;
  } else if (plane_b->opaque && plane_b->priority) {
    winner = plane_b;
  } else if (sprite->opaque && !sprite->priority) {
    winner = sprite;
  } else if (plane_a->opaque && !plane_a->priority) {
    winner = plane_a;
  } else if (plane_b->opaque && !plane_b->priority) {
    winner = plane_b;
  }
  if (layer_out != NULL) *layer_out = winner == NULL ? (uint8_t)GENESIS_VDP_LAYER_BACKDROP : (winner->priority ? (uint8_t)GENESIS_VDP_LAYER_HIGH : (uint8_t)GENESIS_VDP_LAYER_LOW);
  if (winner != NULL) return genesis_vdp_cram_index(winner->palette, winner->index);
  return backdrop;
}

/* SEG-153-T057: the same six-layer selection with shadow/highlight enabled (register #12 bit 3); returns the pixel byte
 * (CRAM index | intensity, see GENESIS_VDP_PIXEL_SHADOW in vdp_render.h). The rules are cited there. */
static inline unsigned genesis_vdp_select_pixel_ste(const GenesisVdpCandidatePixel *plane_a, const GenesisVdpCandidatePixel *plane_b,
                                                    const GenesisVdpCandidatePixel *sprite, unsigned backdrop, uint8_t *layer_out) {
  const GenesisVdpCandidatePixel *plane = NULL;
  /* the planes' priority bits count even where their pixels are transparent */
  const unsigned plane_intensity = (plane_a->priority || plane_b->priority) ? 0U : GENESIS_VDP_PIXEL_SHADOW;
  unsigned plane_index = backdrop;
  uint8_t plane_layer = (uint8_t)GENESIS_VDP_LAYER_BACKDROP;
  if (plane_a->opaque && plane_a->priority) plane = plane_a;
  else if (plane_b->opaque && plane_b->priority) plane = plane_b;
  else if (plane_a->opaque) plane = plane_a;
  else if (plane_b->opaque) plane = plane_b;
  if (plane != NULL) {
    plane_index = genesis_vdp_cram_index(plane->palette, plane->index);
    plane_layer = plane->priority ? (uint8_t)GENESIS_VDP_LAYER_HIGH : (uint8_t)GENESIS_VDP_LAYER_LOW;
  }
  if (sprite->opaque && (sprite->priority || plane == NULL || !plane->priority)) {
    const unsigned sprite_index = genesis_vdp_cram_index(sprite->palette, sprite->index);
    if (sprite_index == GENESIS_VDP_STE_HIGHLIGHT_OPERATOR) {   /* not drawn: the pixel beneath goes one step brighter */
      if (layer_out != NULL) *layer_out = plane_layer;
      return plane_index | (plane_intensity == GENESIS_VDP_PIXEL_SHADOW ? 0U : GENESIS_VDP_PIXEL_HIGHLIGHT);
    }
    if (sprite_index == GENESIS_VDP_STE_SHADOW_OPERATOR) {      /* not drawn: the pixel beneath is shadowed (never twice) */
      if (layer_out != NULL) *layer_out = plane_layer;
      return plane_index | GENESIS_VDP_PIXEL_SHADOW;
    }
    if (layer_out != NULL) *layer_out = sprite->priority ? (uint8_t)GENESIS_VDP_LAYER_HIGH : (uint8_t)GENESIS_VDP_LAYER_LOW;
    /* colour 14 of palette lines 0-2 is never shadowed; otherwise a sprite is shadowed only when it and both planes are low */
    if (sprite->priority || sprite->index == 14U) return sprite_index;
    return sprite_index | plane_intensity;
  }
  if (layer_out != NULL) *layer_out = plane_layer;
  return plane_index | plane_intensity;
}

/* ADR 0379: the same six-layer order, answered with the winner's place in it. A shadow/highlight operator is not drawn, so the plane beneath it wins. */
static unsigned genesis_vdp_select_rank(const GenesisVdpCandidatePixel *a, const GenesisVdpCandidatePixel *b, const GenesisVdpCandidatePixel *s, int ste) {
  const int sprite = s->opaque && !(ste && s->palette == 3U && s->index >= 14U);
  if (sprite && s->priority) return GENESIS_VDP_RANK_SPRITE_HIGH;
  if (a->opaque && a->priority) return GENESIS_VDP_RANK_A_HIGH;
  if (b->opaque && b->priority) return GENESIS_VDP_RANK_B_HIGH;
  if (sprite) return GENESIS_VDP_RANK_SPRITE_LOW;
  if (a->opaque) return GENESIS_VDP_RANK_A_LOW;
  return b->opaque ? GENESIS_VDP_RANK_B_LOW : GENESIS_VDP_RANK_BACKDROP;
}

static inline unsigned genesis_vdp_select_pixel(const GenesisVdpCandidatePixel *plane_a, const GenesisVdpCandidatePixel *plane_b,
                                                       const GenesisVdpCandidatePixel *sprite, unsigned backdrop, int ste, uint8_t *layer_out) {
  if (g_view_shift != NULL && g_view_shift->ranks != 0U) return genesis_vdp_select_rank(plane_a, plane_b, sprite, ste);
  if (ste) return genesis_vdp_select_pixel_ste(plane_a, plane_b, sprite, backdrop, layer_out);
  return genesis_vdp_select_cram_index(plane_a, plane_b, sprite, backdrop, layer_out);
}

/* SEG-126 (ADR 0274): the plane A/B pixel of the native row composer, evaluated per nametable CELL instead of per pixel. The nametable entry, its decode and the
 * start address of the tile row change only when the plane column crosses a cell boundary (or the 2-cell vertical-scroll group changes), so they are fetched once
 * per run; every pixel then costs one pattern-byte read. The result for each pixel is the one `genesis_vdp_plane_candidate` computes (same wrap, flip, mask and
 * nibble rules), which the extension producer and the unit tests still use per pixel. */
typedef struct GenesisVdpPlaneRun {
  const GenesisVdpRowPlane *plane;
  unsigned start;       /* plane_x of screen column 0: wrap(-hscroll) */
  unsigned cell_col;    /* cached plane cell column, valid when `valid` */
  int group;            /* cached vertical-scroll group */
  unsigned cell_row;
  unsigned tile_y;
  uint32_t row_base;    /* pre-mask byte address of the cached tile row (before the h_flip nibble offset) */
  uint8_t priority;
  uint8_t palette;
  uint8_t h_flip;
  int valid;
} GenesisVdpPlaneRun;

static void genesis_vdp_plane_run_init(GenesisVdpPlaneRun *run, const GenesisVdpRowPlane *plane) {
  run->plane = plane;
  run->start = genesis_vdp_wrap_coordinate(-(int64_t)plane->hscroll, plane->width_px);
  run->valid = 0;
}

/* SEG-127-T007: the per-pixel row-composer helpers are tiny and called twice per pixel; the compiler left plane_run_pixel out of line (struct-returning call per pixel). */
#if defined(__GNUC__) || defined(__clang__)
#define GENESIS_VDP_HOT static inline __attribute__((always_inline))
#else
#define GENESIS_VDP_HOT static inline
#endif
GENESIS_VDP_HOT GenesisVdpCandidatePixel genesis_vdp_plane_run_pixel(const GenesisVdpRenderContext *ctx, GenesisVdpPlaneRun *run, unsigned x, unsigned row) {
  const GenesisVdpRowPlane *plane = run->plane;
  const unsigned width_px = plane->width_px;
  const unsigned cell_h = ctx->geometry.cell_height;
  unsigned plane_x = run->start + x;
  const int group = genesis_vdp_plane_group(plane, (int64_t)x);
  GenesisVdpCandidatePixel candidate;
  unsigned tile_x;
  uint8_t byte_value;
  uint8_t pattern;
  while (plane_x >= width_px) plane_x -= width_px;
  if (!run->valid || run->group != group || run->cell_col != plane_x / GENESIS_VDP_TILE_WIDTH) {
    unsigned cell_col = plane_x / GENESIS_VDP_TILE_WIDTH;
    if (!run->valid || run->group != group) {
      const int32_t vscroll = genesis_vdp_plane_group_scroll(plane, group, 1);
      const unsigned plane_y = genesis_vdp_plane_y(row, vscroll, plane->height_px);
      run->cell_row = plane_y / cell_h;
      run->tile_y = plane_y % cell_h;
      run->group = group;
    }
    {
      const uint32_t addr = plane->base + ((uint32_t)run->cell_row * plane->width_cells + cell_col) * 2U;
      const GenesisVdpNametableEntry entry = genesis_vdp_decode_nametable_word((uint16_t)genesis_vdp_be16(ctx->vram, addr));
      const unsigned tile_y = entry.v_flip ? cell_h - 1U - run->tile_y : run->tile_y;
      const uint32_t tile_bytes = ctx->geometry.im2 ? 2U * GENESIS_VDP_TILE_BYTES : GENESIS_VDP_TILE_BYTES;
      run->row_base = (uint32_t)entry.tile_index * tile_bytes + tile_y * 4U;
      run->priority = entry.priority;
      run->palette = entry.palette;
      run->h_flip = entry.h_flip;
    }
    run->cell_col = cell_col;
    run->valid = 1;
  }
  tile_x = plane_x % GENESIS_VDP_TILE_WIDTH;
  if (run->h_flip) tile_x = GENESIS_VDP_TILE_WIDTH - 1U - tile_x;
  byte_value = ctx->vram[(run->row_base + tile_x / 2U) & (GENESIS_VDP_VRAM_BYTES - 1U)];
  pattern = (tile_x % 2U == 0U) ? (uint8_t)(byte_value >> 4) : (uint8_t)(byte_value & 0x0FU);
  candidate.opaque = (uint8_t)(pattern != GENESIS_VDP_TRANSPARENT_PALETTE_INDEX);
  candidate.priority = run->priority;
  candidate.palette = run->palette;
  candidate.index = pattern;
  return candidate;
}

/* Register #1 bit 6 clear: the VDP shows no plane and no sprite on the line, only the backdrop colour. Programs clear it
 * while they load a scene (Sega's manual, "MODE SET REGISTER No. 2", DISP; Plutiedev "VDP registers"). */
static inline int genesis_vdp_display_blanked(const uint16_t registers[GENESIS_VDP_REGISTER_COUNT]) {
  return (registers[1] & GENESIS_VDP_REG1_DISPLAY_BIT) == 0U;
}

/* Renders one output row of CRAM indices from the scanline state `line`. The state must have passed
 * genesis_vdp_validate_line. */
GENESIS_VDP_HOT void genesis_vdp_render_row_impl(const GenesisVdpRenderContext *ctx, const GenesisRasterLine *line, unsigned row,
                                   uint8_t *pixels_out, uint8_t *layers_out) {
  GenesisVdpCandidatePixel sprites[GENESIS_FRAME_MAX_WIDTH];
  GenesisVdpRowPlane plane_a_state;
  GenesisVdpRowPlane plane_b_state;
  const unsigned width = ctx->geometry.width;
  const int ste = genesis_vdp_shadow_highlight_enabled(line->registers);   /* per line: a raster change applies from the next line */
  unsigned backdrop = 0U;
  (void)genesis_vdp_backdrop_cram_index(line->registers, &backdrop);
  if (genesis_vdp_display_blanked(line->registers)) {   /* the whole line is the backdrop, at normal intensity */
    memset(pixels_out, (int)backdrop, width);
    if (layers_out != NULL) memset(layers_out, GENESIS_VDP_LAYER_BACKDROP, width);
    return;
  }
  genesis_vdp_prepare_row_plane(ctx, line, GENESIS_VDP_PLANE_A, row, &plane_a_state);
  genesis_vdp_prepare_row_plane(ctx, line, GENESIS_VDP_PLANE_B, row, &plane_b_state);
  GenesisVdpPlaneRun run_a;
  GenesisVdpPlaneRun run_b;
  (void)genesis_vdp_build_sprite_row(ctx, line, row, 0, width, sprites);
  genesis_vdp_plane_run_init(&run_a, &plane_a_state);
  genesis_vdp_plane_run_init(&run_b, &plane_b_state);
  for (unsigned x = 0U; x < width; ++x) {
    GenesisVdpCandidatePixel plane_a;
    GenesisVdpCandidatePixel plane_b;
    if ((line->registers[0] & GENESIS_VDP_REG0_LEFT_BLANK_BIT) != 0U && x < GENESIS_VDP_TILE_WIDTH) {
      pixels_out[x] = (uint8_t)backdrop; /* left 8 pixels masked to the backdrop color (normal intensity also with shadow/highlight) */
      if (layers_out != NULL) layers_out[x] = (uint8_t)GENESIS_VDP_LAYER_BACKDROP;
      continue;
    }
    if (genesis_vdp_window_covers(line->registers, &ctx->geometry, x, row)) {
      plane_a = genesis_vdp_fetch_cell_pixel(ctx, genesis_vdp_window_entry(ctx, line->registers, x, row),
                                             x % GENESIS_VDP_TILE_WIDTH, row % ctx->geometry.cell_height);
    } else {
      plane_a = genesis_vdp_plane_run_pixel(ctx, &run_a, x, row);
    }
    plane_b = genesis_vdp_plane_run_pixel(ctx, &run_b, x, row);
    pixels_out[x] = (uint8_t)genesis_vdp_select_pixel(&plane_a, &plane_b, &sprites[x], backdrop, ste, layers_out != NULL ? &layers_out[x] : NULL);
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

/* Does the sprite candidate `s` win the pixel over the two plane candidates (the same order genesis_vdp_select_cram_index applies)? */
static int genesis_ext_sprite_wins(const GenesisVdpCandidatePixel *a, const GenesisVdpCandidatePixel *b, const GenesisVdpCandidatePixel *s) {
  if (!s->opaque) return 0;
  if (s->priority) return 1;
  return !((a->opaque && a->priority) || (b->opaque && b->priority));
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
  GenesisVdpCandidatePixel sprite_row[GENESIS_EXT_MAX_WIDTH]; /* Level 3: the row's sprite layer over columns -side .. width + side - 1 */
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
    GenesisVdpCandidatePixel band_b[GENESIS_EXT_MAX_WIDTH];   /* ADR 0353: this band row's Plane B candidates beside the picture, as answered below (a provider's word or the generic sample) */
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
    const int blanked = genesis_vdp_display_blanked(line->registers);   /* beside the picture as in it: the backdrop alone */
    if (journaled) {
      while (applied < raster->vram_write_count && (unsigned)raster->vram_writes[applied].line < field_line) {
        work_vram[raster->vram_writes[applied].address] = raster->vram_writes[applied].value;
        ++applied;
      }
    }
    (void)genesis_vdp_backdrop_cram_index(line->registers, &backdrop);
    genesis_vdp_prepare_row_plane(&ctx, line, GENESIS_VDP_PLANE_A, row, &plane_a);
    genesis_vdp_prepare_row_plane(&ctx, line, GENESIS_VDP_PLANE_B, row, &plane_b);
    if (sprites) (void)genesis_vdp_build_sprite_row(&ctx, line, row, -(int)left_cols, width + 2U * side, sprite_row); /* pre-checked: cannot fail */
    if (genesis_ext_vscroll_unknown(&plane_a, left_cols, width, right_cols) || genesis_ext_vscroll_unknown(&plane_b, left_cols, width, right_cols)) flags |= GENESIS_EXT_FLAG_COLUMN_VSCROLL;
    /* The native centre is copied verbatim from the finished artifact (the host also re-uploads it from the native picture). */
    if (genesis_vdp_frame_row_rgb888(g_suppress_active ? &g_suppressed_native : native, row, dst + (size_t)left_cols * 3U) != 0) {
      genesis_ext_unavailable(out, GENESIS_EXT_REASON_NATIVE_GEOMETRY);
      return -1;
    }
    for (int s = 0; s < 2; ++s) {
      /* s == 0: the `side` columns left of the picture (x = -side .. -1); s == 1: the `side` columns right of it (x = width .. width + side - 1). */
      const int left = s == 0;
      const unsigned edge_x = left ? 0U : width - 1U;
      const int window_edge = genesis_vdp_window_covers(line->registers, &geometry, edge_x, row);
      if (window_edge) { flags |= GENESIS_EXT_FLAG_WINDOW_EDGE; row_window_edge = 1; }
      for (unsigned i = 0U; i < (left ? left_cols : right_cols); ++i) {
        const int64_t x = left ? (int64_t)i - (int64_t)left_cols : (int64_t)width + (int64_t)i;
        GenesisVdpCandidatePixel a, b, none;
        GenesisRgb888 color;
        unsigned index;
        memset(&none, 0, sizeof(none));
        /* The window plane does not exist off-screen: on rows where it owns the edge, Plane A is left out there (never repeated or guessed). */
        if (window_edge) {
          a = none;
        } else {
          const int32_t va = genesis_vdp_plane_group_scroll(&plane_a, genesis_vdp_plane_group(&plane_a, x), 0);
          uint16_t word = 0U;
          int answer = (compat_accepted & GENESIS_COMPAT_SCENERY) != 0U ? target->compat->scenery_word(target->compat_state, 0U, row, (int)x, (int)plane_a.hscroll, (int)va, &word) : 0;
          uint32_t *count = &exact_words[0];
          if (target->compat_private_words != 0U && answer > 0 && (answer & GENESIS_COMPAT_WORD_APPROXIMATE) != 0) {   /* SEG-148-T019: presented, never credited */
            const int plain = answer & ~GENESIS_COMPAT_WORD_APPROXIMATE;
            if (plain == 1 || plain == GENESIS_COMPAT_WORD_VDP_START) { answer = plain; count = &approximate_words[0]; }
          }
          if (answer == GENESIS_COMPAT_WORD_VDP_START && target->compat_private_words != 0U && (compat_accepted & GENESIS_COMPAT_SCENERY) != 0U) {   /* SEG-152-T007: the ABI 1 own_plane answer (a credited provider word) */
            ++*count;
            a = genesis_vdp_plane_candidate_from_word(&ctx, &plane_a, x, va, row, genesis_vdp_plane_nametable_word(frame_start_vram, &ctx, &plane_a, x, va, row));
          } else if (answer == 1) {
            ++*count;
            a = genesis_vdp_plane_candidate_from_word(&ctx, &plane_a, x, va, row, word);
          } else {
            if ((compat_accepted & GENESIS_COMPAT_SCENERY) != 0U && answer != GENESIS_COMPAT_WORD_GENERIC) ++compat_faults;   /* ADR 0314: a plane left to the generic extension is not a failure */
            a = genesis_vdp_plane_candidate_at(&ctx, &plane_a, x, va, row);
          }
        }
        if (hud_row) {
          b = none;   /* ADR 0318: the backdrop beside a window-plane HUD band */
        } else {
          const int32_t vb = genesis_vdp_plane_group_scroll(&plane_b, genesis_vdp_plane_group(&plane_b, x), 0);
          uint16_t word = 0U;
          int answer = (compat_accepted & GENESIS_COMPAT_SCENERY) != 0U ? target->compat->scenery_word(target->compat_state, 1U, row, (int)x, (int)plane_b.hscroll, (int)vb, &word) : 0;
          uint32_t *count = &exact_words[1];
          if (target->compat_private_words != 0U && answer > 0 && (answer & GENESIS_COMPAT_WORD_APPROXIMATE) != 0) {   /* SEG-148-T019: presented, never credited */
            const int plain = answer & ~GENESIS_COMPAT_WORD_APPROXIMATE;
            if (plain == 1 || plain == GENESIS_COMPAT_WORD_VDP_START) { answer = plain; count = &approximate_words[1]; }
          }
          if (answer == GENESIS_COMPAT_WORD_VDP_START && target->compat_private_words != 0U && (compat_accepted & GENESIS_COMPAT_SCENERY) != 0U) {   /* SEG-152-T007: the ABI 1 own_plane answer (a credited provider word) */
            ++*count;
            b = genesis_vdp_plane_candidate_from_word(&ctx, &plane_b, x, vb, row, genesis_vdp_plane_nametable_word(frame_start_vram, &ctx, &plane_b, x, vb, row));
          } else if (answer == 1) {
            ++*count;
            b = genesis_vdp_plane_candidate_from_word(&ctx, &plane_b, x, vb, row, word);
          } else {
            if ((compat_accepted & GENESIS_COMPAT_SCENERY) != 0U && answer != GENESIS_COMPAT_WORD_GENERIC) ++compat_faults;   /* ADR 0314: a plane left to the generic extension is not a failure */
            b = genesis_vdp_plane_candidate_at(&ctx, &plane_b, x, vb, row);
          }
        }
        if (row < top_rows) band_b[left ? i : (size_t)left_cols + width + i] = b;
        {
          const GenesisVdpCandidatePixel *spr = sprites ? &sprite_row[left ? i : (size_t)left_cols + width + i] : &none;
          uint8_t winner_class = (uint8_t)GENESIS_VDP_LAYER_BACKDROP;
          /* a shadow/highlight operator pixel is never drawn, so it is not a visible sprite pixel (ADR 0347) */
          if (row >= top_rows && !blanked && genesis_ext_sprite_wins(&a, &b, spr) &&   /* a band row is counted where it is recomposed (below) */
              !(genesis_vdp_shadow_highlight_enabled(line->registers) && spr->palette == 3U && spr->index >= 14U)) ++sprite_pixels;
          index = blanked ? backdrop : genesis_vdp_select_pixel(&a, &b, spr, backdrop, genesis_vdp_shadow_highlight_enabled(line->registers), &winner_class);
          if (classes_row != NULL) classes_row[left ? (size_t)i : (size_t)left_cols + width + i] = winner_class;   /* ADR 0312: the class of the very candidate that gave this pixel its colour */
        }
        if (genesis_vdp_decode_pixel(line->cram, index, &color) != 0) {
          genesis_ext_unavailable(out, GENESIS_EXT_REASON_NATIVE_GEOMETRY);
          return -1;
        }
        {
          uint8_t *px = dst + (left ? (size_t)i : (size_t)left_cols + width + i) * 3U;
          px[0] = color.r; px[1] = color.g; px[2] = color.b;
        }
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
      const unsigned total = width + 2U * side;
      const int ste = genesis_vdp_shadow_highlight_enabled(line->registers);
      const int left_blank = (line->registers[0] & GENESIS_VDP_REG0_LEFT_BLANK_BIT) != 0U;
      GenesisVdpCandidatePixel band_sprites[GENESIS_EXT_MAX_WIDTH];
      const GenesisVdpCandidatePixel *row_sprites = sprite_row;
      if (!sprites) {   /* the sprite level is not produced: the band's picture columns still need the native sprites */
        if (genesis_vdp_build_sprite_row(&ctx, line, row, -(int)left_cols, total, band_sprites) != 0) memset(band_sprites, 0, sizeof band_sprites);
        row_sprites = band_sprites;
      }
      for (unsigned X = 0U; X < total; ++X) {
        const int64_t x = (int64_t)X - (int64_t)left_cols;
        const int64_t wx = (int64_t)X - (int64_t)side;
        const int inside = x >= 0 && x < (int64_t)width;
        const int windowed = wx >= 0 && wx < (int64_t)width;
        GenesisVdpCandidatePixel a, b, none;
        const GenesisVdpCandidatePixel *spr;
        GenesisRgb888 color;
        unsigned index;
        uint8_t winner_class = (uint8_t)GENESIS_VDP_LAYER_BACKDROP;
        memset(&none, 0, sizeof(none));
        if (blanked || (inside && left_blank && x < (int64_t)GENESIS_VDP_TILE_WIDTH)) {
          index = backdrop;
        } else {
          const int32_t vb = genesis_vdp_plane_group_scroll(&plane_b, genesis_vdp_plane_group(&plane_b, x), 1);
          a = windowed ? genesis_vdp_fetch_cell_pixel(&ctx, genesis_vdp_window_entry(&ctx, line->registers, (unsigned)wx, row), (unsigned)wx % GENESIS_VDP_TILE_WIDTH, row % geometry.cell_height) : none;
          b = inside ? genesis_vdp_plane_candidate_at(&ctx, &plane_b, x, vb, row) : band_b[X];
          spr = (inside || sprites) ? &row_sprites[X] : &none;   /* beside the picture only when the sprite level is produced */
          if (!inside && genesis_ext_sprite_wins(&a, &b, spr) && !(ste && spr->palette == 3U && spr->index >= 14U)) ++sprite_pixels;
          index = genesis_vdp_select_pixel(&a, &b, spr, backdrop, ste, &winner_class);
        }
        if (genesis_vdp_decode_pixel(line->cram, index, &color) != 0) {
          genesis_ext_unavailable(out, GENESIS_EXT_REASON_NATIVE_GEOMETRY);
          return -1;
        }
        {
          uint8_t *px = dst + (size_t)X * 3U;
          px[0] = color.r; px[1] = color.g; px[2] = color.b;
        }
        if (classes_row != NULL && !inside) classes_row[X] = winner_class;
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

int genesis_vdp_frame_row_rgb888(const GenesisFrameArtifact *frame, unsigned row, uint8_t *rgb_out) {
  if (frame == NULL || rgb_out == NULL) {
    return -1;
  }
  const uint8_t *palette = genesis_vdp_frame_row_palette(frame, row);
  const unsigned width = GENESIS_FRAME_ARTIFACT_WIDTH(frame);
  if (palette == NULL || width > GENESIS_FRAME_MAX_WIDTH ||
      GENESIS_FRAME_ARTIFACT_HEIGHT(frame) > GENESIS_FRAME_MAX_HEIGHT) {
    return -1;
  }
  const uint8_t *pixels = &frame->pixels[(size_t)row * width];
  /* SEG-127-T002: the palette has only 64 entries but a row has up to 320 pixels, so decode each entry once per row (the same
   * genesis_vdp_decode_cram_word the per-pixel path used) and convert pixel indices through the resulting table. The table is a
   * stack local (no persistent cache); an out-of-range index still fails after writing the preceding pixels, exactly as before. */
  uint8_t lut[GENESIS_VDP_CRAM_ENTRY_COUNT * 3U];
  for (unsigned i = 0U; i < GENESIS_VDP_CRAM_ENTRY_COUNT; ++i) {
    const GenesisRgb888 color = genesis_vdp_decode_cram_word((uint16_t)(((uint16_t)palette[i * 2U] << 8) | (uint16_t)palette[i * 2U + 1U]));
    lut[i * 3U] = color.r;
    lut[i * 3U + 1U] = color.g;
    lut[i * 3U + 2U] = color.b;
  }
  for (unsigned x = 0U; x < width; ++x) {
    const unsigned index = pixels[x];
    if (index >= GENESIS_VDP_CRAM_ENTRY_COUNT) {
      /* SEG-153-T057: a shadowed or highlighted pixel (intensity in bits 7-6; both set is invalid) */
      const unsigned intensity = index & GENESIS_VDP_PIXEL_INTENSITY_MASK;
      const unsigned entry = index & GENESIS_VDP_PIXEL_INDEX_MASK;
      GenesisRgb888 color;
      if (intensity == GENESIS_VDP_PIXEL_INTENSITY_MASK) {
        return -1;
      }
      color = genesis_vdp_decode_cram_word_intensity((uint16_t)(((uint16_t)palette[entry * 2U] << 8) | (uint16_t)palette[entry * 2U + 1U]), intensity);
      rgb_out[x * 3U] = color.r;
      rgb_out[x * 3U + 1U] = color.g;
      rgb_out[x * 3U + 2U] = color.b;
      continue;
    }
    rgb_out[x * 3U] = lut[index * 3U];
    rgb_out[x * 3U + 1U] = lut[index * 3U + 1U];
    rgb_out[x * 3U + 2U] = lut[index * 3U + 2U];
  }
  return 0;
}
