#ifndef SEGARECOMP_SATURN_MACHINE_H
#define SEGARECOMP_SATURN_MACHINE_H

#include "segarecomp/codegen/c11/runtime/sh2_runtime.h"

enum {
  SAT_LOW = 0x00200000, SAT_HIGH = 0x06000000, SAT_SIZE = 0x100000,
  SAT_HZ = 28636400, SAT_MASTER = 0, SAT_SLAVE = 1
};

typedef struct {
  uint32_t image, entry, stack_top, vbr;
} sat_vector;

typedef struct sat_machine sat_machine;
typedef struct {
  sat_machine *board;
  unsigned id;
  sat_vector boot;
  sh2_state cpu;
  int held;
} sat_chip;

typedef void (*sat_trace)(void *, uint64_t, unsigned, uint32_t, unsigned, int, uint32_t);

// Owns both bus contexts. Keep its address stable after initialization.
struct sat_machine {
  sat_chip chip[2];
  uint8_t low[SAT_SIZE], high[SAT_SIZE];
  int sound_held;
  uint64_t now;
  sat_trace trace;
  void *observer;
};

sh2_stop sat_init(sat_machine *, const sat_vector vectors[2], unsigned hz);
void sat_slave(sat_machine *, int start);
sh2_stop sat_bus(void *, uint32_t, unsigned, int, uint32_t *);
#endif
