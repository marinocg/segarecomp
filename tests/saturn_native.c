#include "machine.h"
#include <assert.h>
#include <stdio.h>

static sat_machine m;
static sat_vector vectors[] = {{1, 0x8000, 0x06100000, SAT_LOW, SAT_LOW + 2048, SAT_HIGH + 16, SAT_TO_SLAVE},
                               {2, 0x8000, 0x060ff000, SAT_LOW + 1024, SAT_LOW + 2048, SAT_HIGH + 16, SAT_TO_MASTER}};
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
  uint32_t rejected = 0;
  assert(sat_bus(slave->ctx, SAT_LOW, 4, 0, &rejected) == SH2_BUS_ERROR);
  sat_slave(&m, 1);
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
  sat_slave(&m, 1);
  master->image = 5;
  master->pc = SAT_HIGH;
  store(master, SAT_HIGH, 4, 0xa0007101);
  assert(sh2_run(master, 1) == SH2_BUDGET && master->pending);
  master->image = 2;
  assert(sh2_run(master, 1) == SH2_SLOT_MISMATCH);
  master->image = 5;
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

static uint64_t digest;
static void mix(uint64_t x) {
  digest = (digest ^ x) * UINT64_C(1099511628211);
}

static void record(void *ctx, uint64_t time, unsigned id, uint32_t addr, unsigned width,
                   int write, uint32_t value) {
  (void)ctx;
  mix(time);
  mix(id);
  mix(addr);
  mix(width);
  mix(write);
  mix(value);
}

static void finish(unsigned budget) {
  for (int j = 0; j < 128; ++j) {
    sh2_stop result = sat_run(&m, budget);
    if (result == SH2_SLEEPING)
      return;
    assert(result == SH2_BUDGET);
  }
  assert(0);
}

static uint64_t replay(unsigned budget, int irq) {
  boot();
  if (irq) {
    for (unsigned i = 0; i < 2; ++i) {
      sat_chip *c = &m.chip[i];
      c->boot.image = c->cpu.image = 3 + i;
      c->boot.entry = c->cpu.pc = 0x9000;
      store(master, c->boot.vbr + 4 * SAT_CAPTURE, 4, 0x900c);
    }
    master->r[6] = SAT_SSHON;
    master->r[7] = SAT_COMREG;
  } else {
    sat_slave(&m, 1);
    master->wait_states = 5;
  }
  digest = 0;
  m.trace = record;
  finish(budget);
  m.trace = NULL;
  assert(get(master, SAT_LOW + 2048, 4) == 41 && get(master, SAT_HIGH + 16, 4) == 42);
  assert(master->r[0] == 42 && slave->r[0] == 42);
  for (unsigned i = 0; i < 2; ++i) {
    sat_chip *c = &m.chip[i];
    sh2_state *s = &c->cpu;
    assert(s->sleeping && !s->pending && !s->wait_states && !s->irq_level);
    assert(s->r[15] == vectors[i].stack_top && s->image == i + (irq ? 3 : 1));
    if (irq) {
      assert(c->captures == 1 && c->acknowledgements == 1 && s->r[9] == 1);
      assert(get(s, s->r[15] - 8, 4) == (i ? 0x9002u : 0x900au));
      assert(!get(s, s->r[15] - 4, 4) && !s->sr);
    } else {
      assert(!c->captures && s->r[8] == 1);
    }
    mix(s->cycles);
    mix(c->ready);
    mix(s->pc);
    mix(s->image);
    mix(s->sr);
    for (unsigned k = 0; k < 16; ++k)
      mix(s->r[k]);
  }
  mix(m.now);
  mix(m.completed);
  return digest;
}

static void controls(void) {
  boot();
  uint32_t x = 0xe;
  assert(sat_bus(master->ctx, SAT_COMREG, 1, 1, &x) == SH2_BUS_ERROR);
  store(master, SAT_COMREG, 1, SAT_SSHON);
  x = SAT_SSHON;
  assert(sat_bus(master->ctx, SAT_COMREG, 1, 1, &x) == SH2_BUS_ERROR);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.chip[1].held && !slave->cycles);
  m.unknown_control_delay = 1;
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && !m.completed && m.chip[1].held);
  m.unknown_control_delay = 0;
  assert(sat_run(&m, 1) == SH2_BUDGET && m.completed == 1 && slave->pc == 0x8000);
  assert(sat_bus(master->ctx, SAT_COMREG, 1, 1, &x) == SH2_BUS_ERROR);
  assert(sat_run(&m, 1) == SH2_BUDGET && slave->pending);
  assert(sat_bus(master->ctx, SAT_TO_SLAVE, 4, 1, &x) == SH2_BUS_ERROR);
  slave->sr = 0xf0;
  store(master, SAT_TO_SLAVE, 2, 0);
  assert(m.chip[1].capture && !m.chip[0].capture);
  store(master, SAT_COMREG, 1, SAT_SSHOFF);
  m.chip[1].ready = m.command_due;
  assert(sat_run(&m, 1) == SH2_BUDGET && m.chip[1].held && !slave->pending);
  assert(!m.chip[1].capture && !slave->cycles && master->pending);
  store(master, SAT_COMREG, 1, SAT_SSHON);
  finish(7);
  assert(m.completed == 3 && master->r[0] == 42 && !m.chip[1].acknowledgements);

  boot();
  sat_slave(&m, 1);
  master->sleeping = slave->sleeping = 1;
  slave->sr = 0xf0;
  store(master, SAT_TO_SLAVE, 2, 0);
  assert(sat_run(&m, 7) == SH2_SLEEPING && m.chip[1].capture);
  slave->sr = 0;
  m.unknown_wake_delay = 1;
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && slave->sleeping && m.chip[1].capture);
  m.unknown_wake_delay = 0;
  assert(sat_run(&m, 1) == SH2_FRAME_ERROR && m.chip[1].capture);
  assert(slave->r[15] == vectors[1].stack_top && !slave->cycles);
  store(master, slave->vbr + 4 * SAT_CAPTURE, 4, 0x8000);
  store(master, SAT_COMREG, 1, SAT_SSHOFF);
  m.chip[1].ready = m.command_due;
  assert(sat_run(&m, 1) == SH2_BUDGET && !m.chip[1].capture && m.chip[1].held);
  boot();
  master->deadline_enabled = 1;
  master->deadline = 4;
  master->wait_states = 3;
  assert(sat_run(&m, 1) == SH2_DEADLINE && master->wait_states == 3 && !master->cycles);
  master->deadline = 5;
  assert(sat_run(&m, 1) == SH2_BUDGET && master->pending && master->cycles == 5);
  assert(sat_run(&m, 1) == SH2_DEADLINE && master->pending && !master->wait_states);
  m.chip[0].unknown_wait = 1;
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE);
  m.chip[0].unknown_wait = 0;
  m.now = UINT64_MAX;
  assert(sat_run(&m, 1) == SH2_CYCLE_OVERFLOW);
}
static void setup_dma(void) {
  boot();
  sat_slave(&m, 1);
  master->sleeping = slave->sleeping = 1;
  master->pc = 0x900a;
  master->image = 3;
  store(master, master->vbr + 4 * SAT_DMA_END, 4, 0x900c);
  store(master, master->vbr + 4 * SAT_CAPTURE, 4, 0x900c);
  m.cartridge[3] = 41;
  m.cartridge[7] = 42;
}

static uint64_t dma_replay(unsigned budget) {
  setup_dma();
  digest = 0;
  m.trace = record;
  assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH + 12, 8) == SH2_OK);
  finish(budget);
  assert(m.now == 3 && m.dma.pending && master->sleeping && !m.dma.acknowledgements);
  store(slave, SAT_TO_MASTER, 2, 0);
  m.dma.masked = 0;
  assert(sat_run(&m, 1) == SH2_BUDGET);
  assert(m.chip[0].acknowledgements == 1 && m.dma.pending && master->sr == 0x80);
  finish(budget);
  assert(master->r[0] == 42 && master->r[9] == 2 && master->r[15] == vectors[0].stack_top);
  assert(!m.dma.pending && m.dma.acknowledgements == 1 && !slave->cycles);
  mix(master->cycles);
  mix(m.now);
  return digest;
}

static void dma_checks(void) {
  setup_dma();
  uint32_t dst = SAT_HIGH + 12;
  assert(sat_dma_start(&m, SAT_LOW, dst, 8) == SH2_BAD_INPUT);
  assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH + SAT_SIZE - 4, 8) == SH2_BAD_INPUT);
  assert(sat_dma_start(&m, SAT_ABUS, dst, 0) == SH2_BAD_INPUT);
  assert(sat_dma_start(&m, SAT_ABUS, dst, 6) == SH2_BAD_INPUT);
  assert(sat_dma_start(&m, SAT_ABUS + 1020, dst, 8) == SH2_BAD_INPUT);
  assert(!get(master, dst, 4));
  assert(sat_dma_start(&m, SAT_ABUS, dst, 8) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && get(master, dst, 4) == 41);
  sat_dma_reset(&m);
  assert(sat_run(&m, 1) == SH2_SLEEPING && !m.dma.pending && !get(master, dst + 4, 4));
  assert(sat_dma_start(&m, SAT_ABUS, dst, 8) == SH2_OK);
  m.dma.masked = 0;
  assert(sat_run(&m, 1) == SH2_BUDGET && !get(master, dst + 4, 4));
  // Probe exactly the same generated MOV.L on either side of the final beat.
  slave->sleeping = 0;
  slave->pc = 0x8004;
  slave->r[3] = dst + 4;
  assert(sh2_run(slave, 1) == SH2_BUDGET && slave->r[0] == 0);
  slave->sleeping = 1;
  assert(sat_run(&m, 1) == SH2_BUDGET && get(master, dst + 4, 4) == 42);
  slave->sleeping = 0;
  slave->pc = 0x8004;
  assert(sh2_run(slave, 1) == SH2_BUDGET && slave->r[0] == 42);
  slave->sleeping = 1;
  assert(!m.dma.pending && !m.dma.acknowledgements && master->sleeping);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.dma.pending && master->sleeping);
  m.unknown_wake_delay = 1;
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && master->sleeping && m.dma.pending);
  m.unknown_wake_delay = 0;
  finish(1);
  assert(m.dma.acknowledgements == 1 && master->r[0] == 42);
  uint64_t expected = dma_replay(128);
  assert(expected == UINT64_C(0xc0a1c7a49b2677e2));
  assert(dma_replay(1) == expected);
  assert(dma_replay(7) == expected);
  printf("dma digest=%llx\n", (unsigned long long)expected);
}
// Disabled caches are the only known instruction view. A peer or DMA may
// change memory during a slot, but only the original image can finish it.
static void visibility(void) {
  for (unsigned i = 0; i < 2; ++i) {
    boot();
    sat_slave(&m, 1);
    sat_chip *c = &m.chip[i];
    sh2_state *s = &c->cpu, *peer = &m.chip[1 - i].cpu;
    peer->sleeping = 1;
    s->image = 5;
    s->pc = SAT_HIGH;
    store(peer, SAT_HIGH, 4, 0xa0007101);
    c->unknown_visibility = 1;
    assert(sat_run(&m, 1) == SH2_CHANGED && !s->cycles);
    assert(sh2_run(s, 1) == SH2_CHANGED && !s->cycles);
    c->unknown_visibility = 0;
    assert(sat_run(&m, 1) == SH2_BUDGET && s->pending);
    m.cartridge[0] = 0xa0;
    m.cartridge[2] = 0x71;
    m.cartridge[3] = 0x02;
    assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH, 4) == SH2_OK);
    assert(sat_run(&m, 2) == SH2_BUDGET && m.dma.pending);
    assert(sat_run(&m, 1) == SH2_CHANGED && !s->r[1] && s->pending);
    store(peer, SAT_HIGH + 3, 1, 1);
    c->unknown_visibility = 1;
    assert(sat_run(&m, 1) == SH2_CHANGED && s->slot_image == 5 && s->slot_pc == SAT_HIGH + 2);
    c->unknown_visibility = 0;
    assert(sat_run(&m, 1) == SH2_BUDGET && !s->pending && s->r[1] == 1);
  }
}
static void arbitration(void) {
  // Drive the actual store and load with RAM contention, without a
  // scripted ordering of the two cores. A competing grant is not a retry.
  boot();
  sat_slave(&m, 1);
  master->pc = slave->pc = 0x8004;
  master->r[1] = 41;
  assert(sat_plan(&m.chip[0], SAT_WRITE, master->r[3], 4, 3) == SH2_OK);
  assert(sat_plan(&m.chip[1], SAT_READ, slave->r[3], 4, 1) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && get(master, master->r[3], 4) == 41);
  master->sleeping = 1;
  assert(sat_run(&m, 1) == SH2_BUDGET && slave->r[0] == 41);
  assert(m.now == 3 && slave->cycles == 4 && m.chip[1].data_wait == 3);
  for (unsigned i = 0; i < 2; ++i) {
    for (unsigned high = 0; high < 2; ++high) {
      boot();
      sat_slave(&m, 1);
      uint32_t port = high ? SAT_HIGH : SAT_LOW;
      sat_chip *a = &m.chip[i], *b = &m.chip[1 - i];
      // The same MOV.L for both requesters, isolated and contended.
      a->cpu.image = b->cpu.image = 2;
      a->cpu.pc = b->cpu.pc = 0x8004;
      a->cpu.r[3] = b->cpu.r[3] = port;
      store(master, port, 4, 41);
      b->ready = 1;
      assert(sat_plan(a, SAT_READ, port, 4, 5) == SH2_OK);
      assert(sat_plan(b, SAT_READ, port, 4, 2) == SH2_OK);
      assert(sat_run(&m, 1) == SH2_BUDGET && a->cpu.r[0] == 41 && a->ready == 1);
      a->cpu.sleeping = 1;
      b->cpu.deadline_enabled = 1;
      b->cpu.deadline = 4;
      for (int retry = 0; retry < 2; ++retry) {
        assert(sat_run(&m, 1) == SH2_DEADLINE);
        assert(!b->data_wait && !b->cpu.cycles && !b->cpu.r[0] && m.busy_until[high] == 5);
      }
      b->cpu.deadline = 5;
      assert(sat_run(&m, 1) == SH2_BUDGET && b->cpu.r[0] == 41);
      assert(b->ready == 6 && b->cpu.cycles == 5 && b->data_wait == 4 && !b->fetch_wait);
      assert(m.now == 5 && m.busy_until[high] == 7 && !m.busy_until[!high]);
    }
  }

  boot();
  master->image = 5;
  master->pc = SAT_HIGH;
  m.cartridge[0] = 0xa0;
  m.cartridge[2] = 0x71;
  m.cartridge[3] = 1;
  m.dma_occupancy = 1;
  m.chip[0].ready = 1;
  assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH, 4) == SH2_OK);
  assert(sat_plan(&m.chip[0], SAT_FETCH, SAT_HIGH, 2, 1) == SH2_OK);
  assert(sat_run(&m, 3) == SH2_BUDGET && master->pending);
  assert(m.chip[0].fetch_wait == 1 && !m.chip[0].data_wait);
  assert(master->cycles == 3 && m.chip[0].ready == 4);

  boot();
  m.dma_occupancy = 1;
  assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH, 4) == SH2_OK);
  assert(sat_plan(&m.chip[0], SAT_WRITE, SAT_HIGH, 4, 2) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && !master->cycles && !m.now);
  boot();
  assert(sat_plan(&m.chip[0], SAT_READ, SAT_LOW, 4, 1) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && !master->pending && !master->cycles);
}
static void cached_slot(unsigned id, int dma, int purge) {
  boot();
  sat_slave(&m, 1);
  sat_chip *c = &m.chip[id], *other = &m.chip[1 - id];
  sh2_state *s = &c->cpu;
  other->cpu.sleeping = 1;
  s->image = 5;
  s->pc = SAT_HIGH;
  store(s, SAT_HIGH, 4, 0xa0007101);
  store(s, SAT_HIGH + 4, 2, 0x001b);
  assert(sat_fill(c) == SH2_OK && sat_fill(other) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && s->pending);
  if (dma) {
    m.cartridge[0] = 0xa0;
    m.cartridge[2] = 0x71;
    m.cartridge[3] = 2;
    assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH, 4) == SH2_OK);
    assert(sat_run(&m, 2) == SH2_BUDGET && m.dma.pending);
  } else {
    store(&other->cpu, 0x26000003, 1, 2);
  }
  assert(get(s, SAT_HIGH, 4) == 0xa0007101 && get(s, 0x26000000, 4) == 0xa0007102);
  assert(sat_fill(c) == SH2_CHANGED);
  if (purge) {
    sat_purge(c);
    assert(get(s, SAT_HIGH, 4) == 0xa0007102);
    assert(sat_run(&m, 1) == SH2_CHANGED && s->pending && !s->r[1]);
    s->image = 6;
    assert(sat_run(&m, 1) == SH2_SLOT_MISMATCH && !s->r[1]);
    s->image = 5;
    store(&other->cpu, 0x26000003, 1, 1);
  }
  assert(sat_run(&m, 1) == SH2_BUDGET && s->r[1] == 1 && !s->pending);
  sat_purge(c);
  store(&other->cpu, 0x26000003, 1, 2);
  assert(get(&other->cpu, SAT_HIGH, 4) == 0xa0007101);
  s->pc = SAT_HIGH;

  assert(sat_fill(c) == SH2_OK);
  s->image = 6;
  assert(sat_run(&m, 3) == SH2_BUDGET && s->sleeping && s->r[1] == 3);
  assert(!s->pending && s->image == 6);
}

static void timed_edges(unsigned budget) {
  boot();
  master->sleeping = 1;
  m.command_ticks = 3;
  m.release_ticks = 4;
  m.chip[1].boot.image = 4;
  m.chip[1].boot.entry = 0x9000;
  store(master, SAT_COMREG, 1, SAT_SSHON);
  finish(budget);
  assert(m.completed == 1 && m.now == 7 && slave->pc == 0x9002);
  assert(slave->cycles == 3 && m.chip[1].ready == 10);

  for (int dma = 0; dma < 2; ++dma) {
    setup_dma();
    m.capture_ticks = 5;
    m.scu_ticks = 6;
    m.wake_ticks = 7;
    // Capture at tick 5 or DMA completion at 2 reaching INTC at 8.
    uint64_t signal = dma ? 8 : 5;
    if (dma) {
      m.dma.masked = 0;
      assert(sat_dma_start(&m, SAT_ABUS + 4, SAT_HIGH + 16, 4) == SH2_OK);
    } else {
      store(slave, SAT_HIGH + 16, 4, 42);
      store(slave, SAT_TO_MASTER, 2, 0);
    }
    master->deadline_enabled = 1;
    master->deadline = 8;
    sh2_stop result;
    do {
      result = sat_run(&m, budget);
    } while (result == SH2_BUDGET);
    assert(result == SH2_DEADLINE && m.now == signal + 7);
    assert(master->sleeping && !master->cycles && !m.dma.acknowledgements);
    assert(sat_run(&m, 1) == SH2_DEADLINE && m.now == signal + 7);
    master->deadline = 9;
    assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0x900c);
    assert(master->cycles == 9 && m.chip[0].ready == signal + 7 + 9);
    master->deadline_enabled = 0;
    assert(sat_run(&m, 1) == SH2_BUDGET && m.now == signal + 7 + 9);
    assert(master->r[0] == 42 && master->pc == 0x900e);
    finish(budget);
    assert(master->r[9] == 1 && m.dma.acknowledgements == (unsigned)dma);
  }

  setup_dma();
  m.wake_ticks = 5;
  store(master, SAT_TO_SLAVE, 2, 0);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.chip[1].waking);
  m.command_ticks = 5;
  store(master, SAT_COMREG, 1, SAT_SSHOFF);
  finish(budget);
  assert(m.now == 5 && m.chip[1].held && !m.chip[1].waking && !slave->cycles);
  m.chip[0].standby = 1;
  assert(sat_run(&m, 1) == SH2_UNSUPPORTED);
  boot();
  m.now = UINT64_MAX - 2;
  m.release_ticks = 2;
  uint32_t cmd = SAT_SSHON;
  assert(sat_bus(master->ctx, SAT_COMREG, 1, 1, &cmd) == SH2_BUS_ERROR && !m.command);
  m.scu_ticks = 1;
  assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH, 4) == SH2_CYCLE_OVERFLOW);
}
static void registers(void) {
  boot();
  uint32_t x = 0;
  assert(sat_fill(&m.chip[0]) == SH2_OK);
  store(master, 0xfffffe92, 1, 16);
  assert(!m.chip[0].line_valid && !get(master, 0xfffffe92, 1));
  assert(sat_bus(master->ctx, SAT_SCU, 2, 1, &x) == SH2_BUS_ERROR);
  assert(sat_bus(master->ctx, SAT_SCU + 20, 4, 1, &x) == SH2_UNSUPPORTED);
  assert(get(master, SAT_SCU + 0xa0, 4) == 0xbfff);
  store(master, SAT_SCU, 4, SAT_ABUS);
  store(master, SAT_SCU + 4, 4, SAT_HIGH);
  store(master, SAT_SCU + 8, 4, 4);
  store(master, SAT_SCU + 12, 4, 0x102);
  store(master, SAT_SCU + 16, 4, 0x101);
  assert(get(master, SAT_SCU + 0x7c, 4) == 16);
  assert(sat_bus(master->ctx, SAT_SCU, 4, 1, &x) == SH2_BUS_ERROR);
  master->sleeping = 1;
  assert(sat_run(&m, 2) == SH2_BUDGET && get(master, SAT_SCU + 0xa4, 4) == 0x800);
  store(master, SAT_SCU + 0xa4, 4, 0xffffffff);
  assert(m.dma.pending);
  store(master, SAT_SCU + 0xa4, 4, 0xfffff7ff);
  assert(!get(master, SAT_SCU + 0xa4, 4) && !get(master, SAT_SCU + 0x7c, 4));
}

static void synchronous(void) {
  boot();
  master->image = 8;
  master->pc = 0xb008;
  unsigned top = master->r[15];
  store(master, SAT_LOW + 32 * 4, 4, 0xb00c);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0xb00c);
  assert(get(master, top - 8, 4) == 0xb00a && get(master, top - 4, 4) == 0);
  assert(sat_run(&m, 2) == SH2_BUDGET && master->pc == 0xb00a && master->r[15] == top);
  assert(!m.chip[0].acknowledgements);
  m.chip[0].capture = 1;
  master->sr = 0xf0;
  master->pc = 0xb008;
  assert(sat_run(&m, 1) == SH2_BUDGET && m.chip[0].capture);
  assert(get(master, top - 4, 4) == 0xf0 && !m.chip[0].acknowledgements);
}

static void atomic_bytes(void) {
  boot();
  master->image = 8;
  master->pc = 0xb000;
  master->gbr = master->r[3] = SAT_LOW + 2048;
  assert(sat_run(&m, 1) == SH2_BUDGET && (master->sr & 1));
  assert(get(master, master->gbr, 1) == 128);
  master->pc = 0xb000;
  assert(sat_run(&m, 1) == SH2_BUDGET && !(master->sr & 1));
  assert(sat_run(&m, 3) == SH2_BUDGET && get(master, master->gbr, 1) == 0x43);
  master->pc = 0xb000;
  master->r[3] = SAT_COMREG;
  assert(sat_run(&m, 1) == SH2_UPDATE_UNAVAILABLE && !m.command && master->pc == 0xb000);
}

int main(void) {
  registers();
  synchronous();
  atomic_bytes();
  for (unsigned i = 0; i < 2; ++i)
    for (int dma = 0; dma < 2; ++dma)
      for (int purge = 0; purge < 2; ++purge)
        cached_slot(i, dma, purge);
  memory();
  guarded();
  polling();
  controls();
  dma_checks();
  visibility();
  arbitration();
  timed_edges(1);
  timed_edges(7);
  timed_edges(128);
  for (int irq = 0; irq <= 1; ++irq) {
    uint64_t expected = replay(128, irq);
    assert(expected == (irq ? UINT64_C(0xe345aa3b36941536) : UINT64_C(0xd8c72bf29f69f66d)));
    assert(replay(1, irq) == expected);
    assert(replay(7, irq) == expected);
    printf("irq=%d digest=%llx\n", irq, (unsigned long long)expected);
  }
  puts("Saturn replay passed");
  return 0;
}
