#ifndef SEGARECOMP_SATURN_INTERNAL_H
#define SEGARECOMP_SATURN_INTERNAL_H
#include "machine.h"

// Only the instruction guard can change cache state before a refusal.
// A hit touches one LRU byte. A miss can also replace one line and tag.
typedef struct sat_attempt {
  int planned, accessed, collision;
  uint64_t video_retry;
  uint8_t *lru, old_lru, *line, old_line[16];
  uint32_t *tag, old_tag;
} sat_attempt;

void sat_arbitrate(sat_machine *, unsigned);
// An access to an address with nothing behind it: stores do nothing, loads give
// zero, and the machine counts it and keeps the first one for a diagnosis (not
// hardware-qualified). Titles touch such places by accident, clearing a register
// block one long too far, say.
sh2_stop sat_ignore(sat_machine *, uint32_t address, int write, uint32_t *value);
// The sound chip and its memory from the main side, at 0x05a00000 and 0x05b00000.
sh2_stop sat_sound(sat_machine *, uint32_t address, unsigned width, int write, uint32_t *value);
void sat_undo_fetch(const sat_attempt *);
uint8_t *sat_ram(sat_machine *, uint32_t, unsigned);
uint32_t sat_physical(uint32_t); // the 27 address lines of the bus
const uint8_t *sat_source(sat_machine *, uint32_t, unsigned);
uint32_t sat_read_be(const uint8_t *, unsigned);
void sat_write_be(uint8_t *, unsigned, uint32_t);

const uint8_t *sat_peek(const sat_chip *, uint32_t);
uint8_t *sat_hit(sat_chip *, uint32_t, int);
const uint8_t *sat_cached(sat_chip *, uint32_t, const uint8_t *, int);
sh2_stop sat_array(sat_chip *, uint32_t, unsigned, int, uint32_t *);
void sat_chip_reset(sat_chip *);
void sat_chip_standby(sat_chip *);
sh2_stop sat_register(sat_chip *, unsigned, unsigned, int, uint32_t *);
uint64_t sat_chip_due(const sat_chip *);
// The free-running timer and the refresh counter tick far more often than
// anything can notice. `quiet` is the next tick that matters, or any other
// event of the chip but its DMA; `skip` applies the ticks up to `now` at once.
uint64_t sat_chip_quiet(const sat_chip *);
void sat_chip_skip(sat_chip *, uint64_t now);
void sat_changed(sat_machine *, const uint8_t *, unsigned width);
sh2_stop sat_chip_edge(sat_chip *, uint64_t);
unsigned sat_priority(const sat_chip *, unsigned *);
void sat_data_cycle(sat_chip *, uint32_t, unsigned, int, uint32_t);
#endif
