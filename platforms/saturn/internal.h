#ifndef SEGARECOMP_SATURN_INTERNAL_H
#define SEGARECOMP_SATURN_INTERNAL_H
#include "machine.h"

uint8_t *sat_ram(sat_machine *, uint32_t, unsigned);
const uint8_t *sat_source(sat_machine *, uint32_t, unsigned);
uint32_t sat_read_be(const uint8_t *, unsigned);
void sat_write_be(uint8_t *, unsigned, uint32_t);

const uint8_t *sat_peek(const sat_chip *, uint32_t);
uint8_t *sat_hit(sat_chip *, uint32_t, int);
const uint8_t *sat_cached(sat_chip *, uint32_t, const uint8_t *, int);
sh2_stop sat_array(sat_chip *, uint32_t, unsigned, int, uint32_t *);
void sat_chip_reset(sat_chip *);
sh2_stop sat_register(sat_chip *, unsigned, unsigned, int, uint32_t *);
uint64_t sat_chip_due(const sat_chip *);
sh2_stop sat_chip_edge(sat_chip *, uint64_t);
unsigned sat_priority(const sat_chip *, unsigned *);
void sat_data_cycle(sat_chip *, uint32_t, unsigned, int, uint32_t);
#endif
