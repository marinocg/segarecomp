#include "machine.h"
#include <assert.h>
#include <stdio.h>

static sat_machine m;
static sat_vector vectors[] = {{1, 0x8000, 0x06100000, SAT_LOW},
                               {2, 0x8000, 0x060ff000, SAT_LOW + 1024}};
static sh2_state *const master = &m.chip[0].cpu, *const slave = &m.chip[1].cpu;

static void boot(void) {
  assert(sat_init(&m, vectors, SAT_HZ) == SH2_OK);
  assert(m.sound_held && m.chip[1].held && !m.chip[0].held);
  for (unsigned i = 0; i < 2; ++i) {
    sh2_state *s = &m.chip[i].cpu;
    assert(s->pc == 0x8000 && s->image == i + 1 && s->r[15] == vectors[i].stack_top);
    assert(!s->cycles && !s->pending && !s->irq_level && !s->sleeping);
  }
}

static void store(sh2_state *s, uint32_t a, unsigned w, uint32_t x) {
  assert(sat_bus(s->ctx, a, w, 1, &x) == SH2_OK);
}

static uint32_t get(sh2_state *s, uint32_t a, unsigned w) {
  uint32_t x;
  assert(sat_bus(s->ctx, a, w, 0, &x) == SH2_OK);
  return x;
}

static void memory(void) {
  boot();
  assert(sat_init(&m, NULL, SAT_HZ) == SH2_BAD_INPUT);
  assert(sat_init(&m, vectors, 0) == SH2_BAD_INPUT);
  for (unsigned i = 0; i < 2; ++i) {
    uint32_t end = (i ? SAT_HIGH : SAT_LOW) + SAT_SIZE;
    store(master, end - 4, 4, 0x12345678);
    assert(get(slave, end - 4, 1) == 0x12 && get(slave, end - 2, 2) == 0x5678);
    store(slave, end - 1, 1, 0xab);
    store(slave, end - 4, 2, 0x4321);
    assert(get(master, end - 4, 4) == 0x432156ab);
    uint32_t invalid[] = {end, end - 3, 0, 0x26000000, 0x05d00000, UINT32_MAX};
    uint32_t x = 0;
    for (unsigned j = 0; j < sizeof invalid / sizeof *invalid; ++j)
      assert(sat_bus(master->ctx, invalid[j], 4, 1, &x) == SH2_BUS_ERROR);
    assert(get(master, end - 4, 4) == 0x432156ab);
  }
}

static void guarded(void) {
  boot();
  master->image = 3;
  master->pc = SAT_HIGH;
  store(master, SAT_HIGH, 4, 0xa0007101);
  assert(sh2_run(master, 1) == SH2_BUDGET && master->pending);
  master->image = 2;
  assert(sh2_run(master, 1) == SH2_SLOT_MISMATCH);
  master->image = 3;
  store(slave, SAT_HIGH + 3, 1, 2);
  assert(sh2_run(master, 1) == SH2_CHANGED);
  assert(master->pending && !master->r[1] && master->cycles == 2);
  store(slave, SAT_HIGH + 3, 1, 1);
  assert(sh2_run(master, 1) == SH2_BUDGET && master->r[1] == 1 && !master->pending);
}

static void mailboxes(void) {
  master->r[3] = slave->r[3] = SAT_LOW + 2048;
  master->r[4] = slave->r[4] = SAT_HIGH + 16;
}

static void exchange(void *ctx, uint64_t time, unsigned id, uint32_t addr, unsigned width,
                     int write, uint32_t value) {
  unsigned n = (*(unsigned *)ctx)++;
  (void)time;
  assert(n < 4 && id == (n == 1 || n == 2) && width == 4 && write == !(n & 1));
  assert(addr == (n < 2 ? SAT_LOW + 2048 : SAT_HIGH + 16));
  assert(value == (n < 2 ? 41u : 42u));
}

static void polling(void) {
  boot();
  assert(sh2_run(master, 1) == SH2_BUDGET && master->pending && !slave->cycles);
  sat_slave(&m, 1);
  assert(sh2_run(slave, 1) == SH2_BUDGET && slave->pending);
  slave->irq_level = 6;
  sat_slave(&m, 0);
  assert(!slave->pending && !slave->irq_level && !slave->cycles && master->pending);
  sat_slave(&m, 1);
  mailboxes();
  unsigned count = 0;
  m.trace = exchange;
  m.observer = &count;
  assert(sh2_run(master, 4) == SH2_BUDGET);
  assert(sh2_run(slave, 12) == SH2_SLEEPING);
  assert(sh2_run(master, 6) == SH2_SLEEPING && count == 4);
  assert(master->r[0] == 42 && slave->r[0] == 42 && master->r[8] == 1 && slave->r[8] == 1);
}

int main(void) {
  memory();
  guarded();
  polling();
  puts("Saturn replay passed");
  return 0;
}
