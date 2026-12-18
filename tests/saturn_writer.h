#ifndef SATURN_WRITER_H
#define SATURN_WRITER_H
#include "machine.h"
#include <assert.h>

typedef struct {
  uint32_t address, value;
} guest_write;

// Run the compiled RAM stream writer to SLEEP. No host device writes.
static void guest(sat_machine *m, unsigned image, const guest_write *writes, unsigned count) {
  sh2_state *s = &m->chip[0].cpu;
  s->image = image;
  s->pc = 0xa000;
  s->sleeping = 0;
  s->r[3] = SAT_LOW + 4096;
  s->r[4] = count;
  for (unsigned i = 0; i < count; ++i) {
    uint32_t address = writes[i].address, data = writes[i].value;
    assert(sat_bus(s->ctx, s->r[3] + i * 8, 4, 1, &address) == SH2_OK);
    assert(sat_bus(s->ctx, s->r[3] + i * 8 + 4, 4, 1, &data) == SH2_OK);
  }
  for (unsigned n = 0; !s->sleeping && n < 6 * count + 10; ++n)
    assert(sat_run(m, 1) == SH2_BUDGET);
  assert(s->sleeping && !s->r[4]);
}
#endif
