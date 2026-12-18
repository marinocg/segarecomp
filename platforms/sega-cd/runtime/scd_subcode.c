/* SEG-154 (ADR 0368): the subcode channel of the disc the drive is reading, and the Gate Array's subcode buffer.
 *
 * A sector carries 96 subcode symbols of eight bits (channels P-W). The disc images this machine reads hold no subcode, but P and Q are a function of the
 * disc's layout: P flags the pause before a track, Q (mode 1) gives the track, the index, the time in the track, the absolute time and a CRC. Channels R-W
 * carry nothing on such an image and are zero. The Gate Array receives each sector's symbols into a circular buffer of 64 words at $FF8100, leaves the address of the
 * first one in $FF8069 and requests level 6.
 *
 * The channel runs only while the program has enabled level 6 (IEN6): without it nothing here is observable and nothing changes. */
#include "scd_runtime.h"

#include <string.h>

#define SCD_SUBCODE_FRAMES 98U   /* 96 symbols and two sync patterns: what the buffer address advances by */

static uint32_t scd_subcode_bcd(uint32_t v) { return ((v / 10U) << 4) | (v % 10U); }

static void scd_subcode_msf(uint8_t *at, uint32_t sectors) {
  at[0] = (uint8_t)scd_subcode_bcd(sectors / 4500U);
  at[1] = (uint8_t)scd_subcode_bcd((sectors / 75U) % 60U);
  at[2] = (uint8_t)scd_subcode_bcd(sectors % 75U);
}

uint16_t scd_subcode_crc(const uint8_t *data, uint32_t length) {
  uint32_t crc = 0U, i, b;
  for (i = 0; i < length; ++i) {
    crc ^= (uint32_t)data[i] << 8;
    for (b = 0; b < 8U; ++b) crc = (crc & 0x8000U) != 0U ? ((crc << 1) ^ 0x1021U) & 0xFFFFU : (crc << 1) & 0xFFFFU;
  }
  return (uint16_t)~crc;
}

/* The Q channel of sector `lba` (12 bytes, mode 1); returns the P flag. Before a track's INDEX 01 the index is 0 and the track time counts down. */
int scd_subcode_q(const ScdDisc *disc, int32_t lba, uint32_t index, uint8_t q[12]) {
  const ScdDiscTrack *track = &disc->tracks[index];
  const int32_t from_start = lba - (int32_t)track->first_lba;
  const int pause = from_start < 0;
  uint16_t crc;
  q[0] = (uint8_t)(track->type != 2U ? 0x41U : 0x01U);
  q[1] = (uint8_t)scd_subcode_bcd(track->number);
  q[2] = (uint8_t)(pause ? 0U : 1U);
  scd_subcode_msf(q + 3, (uint32_t)(pause ? -from_start : from_start));
  q[6] = 0U;
  scd_subcode_msf(q + 7, (uint32_t)(lba + 150));
  crc = scd_subcode_crc(q, 10U);
  q[10] = (uint8_t)(crc >> 8);
  q[11] = (uint8_t)crc;
  return pause;
}

/* One sector passed under the head. */
void scd_subcode_sector(ScdMachine *m, int32_t lba, uint32_t index) {
  uint8_t q[12];
  uint32_t i, at;
  int p;
  if ((m->ga.interrupt_enable & 0x40U) == 0U || index >= m->disc->track_count || lba < -150) return;
  p = scd_subcode_q(m->disc, lba, index, q);
  at = (m->ga.scratch[1] + SCD_SUBCODE_FRAMES) & 0x7EU;
  m->ga.scratch[1] = (uint8_t)at; /* $FF8069 */
  for (i = 0; i < 96U; ++i)
    m->subcode_buffer[(at + i) & 0x7FU] = (uint8_t)((p ? 0x80U : 0x00U) | (((q[i / 8U] >> (7U - i % 8U)) & 1U) << 6));
  scd_log(m, 0xA4U, (uint32_t)lba, at);
  scd_raise_sub_level(m, 6U);
}

/* $FF8100-$FF81FF: the 64-word buffer, seen twice. */
void scd_subcode_access(ScdMachine *m, uint32_t offset, uint32_t width, int is_write, uint32_t *value) {
  const uint32_t at = offset & 0x7FU;
  if (width == 1U) {
    if (is_write) m->subcode_buffer[at] = (uint8_t)*value;
    else *value = m->subcode_buffer[at];
  } else if (is_write) {
    m->subcode_buffer[at & 0x7EU] = (uint8_t)(*value >> 8);
    m->subcode_buffer[(at & 0x7EU) + 1U] = (uint8_t)*value;
  } else {
    *value = ((uint32_t)m->subcode_buffer[at & 0x7EU] << 8) | m->subcode_buffer[(at & 0x7EU) + 1U];
  }
}
