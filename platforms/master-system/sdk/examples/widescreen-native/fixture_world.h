/* The synthetic widescreen fixture's LEVEL DATA (SEG-147-T013, ADR 0356): a project-authored world wider than the Mode 4 name table, used two ways and owned by neither:
 *   - by the fixture game (tests/sms_widescreen_test.cpp), which streams it into the 32-column name table exactly as an SMS game streams its level, and
 *   - by the example provider (main.c), as the read-only level data a real provider would decode from the cartridge.
 * Only data lives here: no scroll, flip, palette or priority rule; those are the VDP's (native picture), the host's (authored columns) and the test's own reference model.
 * Strict C11, the SDK include allowlist only. */
#ifndef SEGARECOMP_EXAMPLE_FIXTURE_WORLD_H
#define SEGARECOMP_EXAMPLE_FIXTURE_WORLD_H

#include <stdint.h>

/* Work RAM layout of the fixture game (offsets from $C000). */
#define FW_RAM_CAMX 0x00U     /* u16 LE: camera X in world pixels (the top band) */
#define FW_RAM_CAMY 0x02U     /* u16 LE: camera Y in world pixels */
#define FW_RAM_SCENE 0x04U    /* u8: FW_SCENE_* */
#define FW_RAM_STREAMED 0x05U /* u8: 1 = the stream patterns are resident in VRAM */
#define FW_RAM_FLOORX 0x06U   /* u16 LE: camera X of the floor band (lines >= FW_FLOOR_LINE in the horizontal scene) */
#define FW_RAM_FACING 0x08U   /* u8: 1 = the player faces right: the provider places the picture left of centre */
#define FW_RAM_ACTORS 0x10U   /* FW_ACTORS x {u16 world x, u16 world y, u8 active, u8 tile} */
#define FW_ACTORS 4U
#define FW_ACTOR_BYTES 6U
#define FW_RAM_BYTES 0x28U

#define FW_SCENE_LEVEL_H 0U /* 192 lines, a floor band with its own horizontal scroll, water palette, left-column blank */
#define FW_SCENE_LEVEL_V 1U /* 224 lines, vertical and horizontal scroll */
#define FW_SCENE_MENU 2U    /* no world: the provider declines it */

#define FW_WORLD_W 128 /* cells */
#define FW_WORLD_H 64
#define FW_FLOOR_LINE 160U /* horizontal scene: lines from here show the floor layer (name-table rows 20..23) */
#define FW_WATER_LINE 96U  /* horizontal scene: palette 0 turns to the water palette from this line */
#define FW_STREAM_FROM 64  /* world cells with x >= this use the STREAM patterns, resident only once the game streamed them */
#define FW_STREAM_BASE 100U
#define FW_STREAM_COUNT 32U
#define FW_SPRITE_BASE 256U /* the four actor/sprite patterns, VRAM 256..259 */

/* A pattern's colour index at (row, col), 0..15. Every pattern the fixture uses is defined by this function. */
static inline unsigned fw_art(unsigned pattern, unsigned row, unsigned col) { return (pattern * 7U + row * 3U + col * 5U + ((row * col) & 3U)) & 15U; }

/* The name-table word of world cell (wx, wy) of layer 0 (playfield) or 1 (floor); 0xFFFF outside the world. */
static inline uint32_t fw_cell(unsigned layer, int32_t wx, int32_t wy) {
  uint32_t pattern, word;
  if (wx < 0 || wy < 0 || wx >= FW_WORLD_W || wy >= FW_WORLD_H) return 0xFFFFU;
  if (layer == 0U) {
    pattern = wx >= FW_STREAM_FROM ? FW_STREAM_BASE + (uint32_t)(wx * 5 + wy * 11) % FW_STREAM_COUNT : 1U + (uint32_t)(wx * 7 + wy * 13) % 40U;
    word = pattern | (((wx + wy) % 5 == 0) ? 0x200U : 0U) | (((wx * wy) % 7 == 3) ? 0x400U : 0U) | ((wy % 9 == 4) ? 0x800U : 0U) | ((wx % 7 == 3) ? 0x1000U : 0U);
  } else {
    pattern = 41U + (uint32_t)(wx * 3 + wy) % 16U;
    word = pattern | ((wx % 4 == 1) ? 0x200U : 0U) | ((wx % 6 == 2) ? 0x1000U : 0U);
  }
  return word;
}

#endif
