#ifndef SEGARECOMP_SATURN_CD_H
#define SEGARECOMP_SATURN_CD_H
#include <stddef.h>
#include "machine.h"

enum {
  SAT_CD_DATA = 0x05818000, SAT_HIRQ = 0x05890008, SAT_CR1 = 0x05890018,
  SAT_CMOK = 1, SAT_DRDY = 2, SAT_CSCT = 4, SAT_EHST = 128
};

typedef struct {
  uint32_t image, block, address, length;
  uint8_t bytes[2048];
} sat_module;

typedef struct sat_cd {
  const sat_module *modules;
  unsigned count;
  const uint8_t *disc;
  size_t sectors;
  uint16_t cr[4], hirq;
  unsigned index;
  uint8_t sector[2048];
  const sat_module *buffered, *complete, *active[2];
} sat_cd;

sh2_stop sat_cd_bus(sat_cd *, uint32_t, unsigned, int, uint32_t *);
sh2_stop sat_cd_transfer(sat_machine *);
sh2_stop sat_activate(sat_chip *);
int sat_visible(const sat_chip *, const sat_module *);
#endif
