#include "machine.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sat_machine m;
static sat_vector vectors[] = {
    {1, 0x8000, 0x06100000, SAT_LOW, SAT_LOW + 2048, SAT_HIGH + 16, SAT_TO_SLAVE},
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

// An access to nothing completes, changes nothing and is counted. A load gives `value`.
static void gap(sh2_state *s, uint32_t a, unsigned w, int write, uint32_t value) {
  const uint64_t before = m.ignored;
  uint32_t x = 0x12345678;
  assert(sat_bus(s->ctx, a, w, write, &x) == SH2_OK && m.ignored == before + 1);
  assert(write || x == (value & sh2_mask(w)));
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
    // Work RAM-H repeats through 0x07ffffff, so only the low bank ends here.
    if (!i)
      gap(master, end, 4, 1, 0);
    gap(master, 0, 4, 1, 0);
    gap(master, 0x05d00000, 4, 1, 0);
    uint32_t invalid[] = {end - 3, 0xa6000000, UINT32_MAX};
    uint32_t x = 0;
    for (unsigned j = 0; j < sizeof invalid / sizeof *invalid; ++j)
      assert(sat_bus(master->ctx, invalid[j], 4, 1, &x) == SH2_BUS_ERROR);
    assert(get(master, end - 4, 4) == 0x432156ab);
  }
  m.va2_low_mirror = 1;
  store(master, SAT_LOW + SAT_SIZE, 4, 0x1234abcd);
  assert(get(slave, SAT_LOW, 4) == 0x1234abcd);
  store(slave, SAT_LOW + SAT_SIZE - 2, 2, 0x5678);
  assert(get(master, 0x20000000u + SAT_LOW + 2 * SAT_SIZE - 2, 2) == 0x5678);
  gap(master, SAT_LOW + 2 * SAT_SIZE, 4, 1, 0);
  // The bus has 27 address lines, so the two bits above them select nothing.
  store(master, 0x20000000u + SAT_HIGH, 4, 0x13579bdf);
  assert(get(master, 0x38000000u + SAT_HIGH, 4) == 0x13579bdf);
  m.va2_low_mirror = 0;
  // Mirrors share the same bytes, including the cache-through alias.
  assert(get(master, SAT_HIGH + SAT_SIZE + SAT_SIZE - 4, 4) == 0x432156ab);
  store(slave, SAT_HIGH + 31 * SAT_SIZE + 8, 2, 0xbeef);
  assert(get(master, SAT_HIGH + 8, 2) == 0xbeef && get(master, 0x27f00008u, 2) == 0xbeef);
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

static void deferred_irq(void) {
  boot();
  master->image = 5;
  master->pc = SAT_HIGH;
  store(master, SAT_HIGH, 4, 0xa0007101);
  store(master, SAT_LOW + 0x47 * 4, 4, SAT_HIGH);
  assert(sh2_run(master, 1) == SH2_BUDGET && master->pending);
  master->untaken = 1;
  master->sr = 0;
  m.smpc.pending = 1;
  m.ims &= ~0x80u;
  assert(sat_run(&m, 1) == SH2_UNSUPPORTED_SLOT && m.smpc.pending);
  m.defer_slot_irq = 1;
  assert(sat_run(&m, 1) == SH2_BUDGET && !master->pending && master->r[1] == 1 && m.smpc.pending);
  assert(sat_run(&m, 1) == SH2_BUDGET && !m.smpc.pending && master->pc == SAT_HIGH);
  // An on-chip source, here the watchdog's interval timer, waits for the slot as well.
  boot();
  master->image = 5;
  master->pc = SAT_HIGH;
  store(master, SAT_HIGH, 4, 0xa0007101);
  store(master, SAT_LOW + 0x51 * 4, 4, SAT_HIGH);
  assert(sh2_run(master, 1) == SH2_BUDGET && master->pending);
  master->untaken = 1;
  master->sr = 0;
  m.chip[0].io.ipra = 0xf0;
  m.chip[0].io.vcrwdt = 0x5100;
  m.chip[0].io.wtcsr |= 128;
  assert(sat_run(&m, 1) == SH2_UNSUPPORTED_SLOT);
  m.defer_slot_irq = 1;
  assert(sat_run(&m, 1) == SH2_BUDGET && !master->pending && master->r[1] == 1);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == SAT_HIGH && ((master->sr >> 4) & 15) == 15);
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
static void mix(uint64_t x) { digest = (digest ^ x) * UINT64_C(1099511628211); }

static void record(void *ctx, uint64_t time, unsigned id, uint32_t addr, unsigned width, int write,
                   uint32_t value) {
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
  // A redundant SSHOFF is accepted, completes, and leaves the slave held.
  store(master, SAT_COMREG, 1, SAT_SSHOFF);
  for (int j = 0; j < 4096 && m.command; ++j)
    assert(sat_run(&m, 1) == SH2_BUDGET);
  assert(!m.command && m.chip[1].held);
  x = SAT_SSHOFF;
  assert(sat_bus(master->ctx, SAT_COMREG, 1, 1, &x) == SH2_OK);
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
  assert(expected == UINT64_C(0x943372df45a2914f));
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
  // Fewer than four bytes reach their lanes of a register.
  store(master, SAT_SCU, 4, SAT_ABUS);
  store(master, SAT_SCU + 2, 2, 0x124);
  assert(get(master, SAT_SCU, 4) == SAT_ABUS + 0x124 && get(master, SAT_SCU + 3, 1) == 0x24);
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

typedef struct {
  uint32_t address, value;
  unsigned width;
  int write;
} beat;

static beat logbook[5];
static unsigned count;

static void observe(void *ctx, uint64_t time, unsigned id, uint32_t address, unsigned width,
                    int write, uint32_t value) {
  (void)ctx;
  assert(time == m.now && !id && count < 5);
  logbook[count++] = (beat){address, value, width, write};
}

static void check_beat(unsigned n, uint32_t address, uint32_t value, unsigned width, int write) {
  assert(n < count && logbook[n].address == address && logbook[n].value == value);
  assert(logbook[n].width == width && logbook[n].write == write);
}

static void wake_frame(unsigned budget) {
  boot();
  master->image = 8;
  master->pc = 0xb018;
  master->r[4] = 0;
  master->sr = 0x321;
  master->irq_level = 2;
  const uint32_t top = master->r[15], vector = SAT_LOW + 44;
  store(master, vector, 4, 0xb00c);
  store(master, top - 8, 4, 42);
  store(master, top - 4, 4, 43);
  count = 0;
  m.trace = observe;
  assert(sh2_run(master, budget) == SH2_SLEEPING);
  assert(sh2_run(master, budget) == SH2_SLEEPING && master->cycles == 3);
  master->nmi = 1;
  for (unsigned bank = 0; bank < 2; ++bank) {
    m.busy_until[bank] = m.now + 1;
    assert(sh2_run(master, budget) == SH2_FRAME_ERROR && !count);
    assert(master->sleeping && master->nmi && master->pc == 0xb01a && master->sr == 0x321);
    assert(master->r[15] == top && master->cycles == 3);
    ++m.now;
  }
  m.trace = NULL;
  assert(get(master, top - 8, 4) == 42 && get(master, top - 4, 4) == 43);
  m.trace = observe;
  assert(sh2_run(master, budget) == SH2_EVENT && count == 3 && !master->nmi);
  check_beat(0, top - 4, 0x321, 4, 1);
  check_beat(1, top - 8, 0xb01a, 4, 1);
  check_beat(2, vector, 0xb00c, 4, 0);
  m.busy_until[1] = m.now + 1;
  assert(sh2_run(master, budget) == SH2_FRAME_ERROR && count == 3);
  assert(master->r[15] == top - 8 && master->sr == 0x3f1 && master->cycles == 12);
  ++m.now;
  assert(sh2_run(master, budget) == SH2_BUDGET);
  if (budget == 1) {
    assert(master->pending && master->r[15] == top && master->sr == 0x321);
    assert(sh2_run(master, 1) == SH2_BUDGET);
  }
  assert(count == 5 && !master->pending && master->r[4] == 1 && master->irq_level == 2);
  assert(master->pc == 0xb01a && master->r[15] == top && master->sr == 0x321);
  check_beat(3, top - 8, 0xb01a, 4, 0);
  check_beat(4, top - 4, 0x321, 4, 0);
}

// A title multiplies with a stray pointer: what a load gives there is what MAC gets.
static void mac_backup(void) {
  const uint32_t at = SAT_BACKUP + 8;
  boot();
  master->image = 8;
  master->pc = 0xb010;
  store(master, SAT_LOW, 2, 3);
  m.backup[4] = 0x12, m.backup[5] = 5;
  uint32_t value = 0;
  assert(sat_bus(master->ctx, at, 2, 0, &value) == SH2_OK && value == 0xff12);
  master->r[1] = SAT_LOW, master->r[2] = at;
  master->mach = master->macl = 0;
  count = 0;
  m.trace = observe;
  assert(sh2_run(master, 1) == SH2_BUDGET && count == 2);
  check_beat(1, at, 0xff12, 2, 0);
  assert(master->macl == (uint32_t)(3 * (0xff12 - 0x10000)));
  // Behind it there is nothing.
  master->pc = 0xb010;
  master->r[1] = SAT_LOW, master->r[2] = at + 2 * SAT_BACKUP_SIZE;
  const uint64_t before = m.ignored;
  const uint32_t sum = master->macl;
  assert(sh2_run(master, 1) == SH2_BUDGET && m.ignored == before + 1 && master->macl == sum);
  m.trace = NULL;
}

static void mac_pairs(void) {
  for (unsigned alias = 0; alias <= 1; ++alias) {
    for (unsigned w = 2; w <= 4; w += 2) {
      boot();
      master->image = 8;
      master->pc = 0xb010 + 4 * alias + w - 2;
      uint32_t first = SAT_LOW, second = alias ? first + w : SAT_HIGH;
      store(master, first, w, 3);
      store(master, second, w, 7);
      master->r[1] = first;
      master->r[2] = second;
      master->sr = 0x3f3;
      master->mach = w == 2 ? 0xabcdefff : 0x7fff;
      master->macl = w == 2 ? 0x7ffffffe : 0xfffffffe;
      count = 0;
      m.trace = observe;
      if (!alias) {
        master->r[2] = SAT_SCU;
        assert(sh2_run(master, 1) == SH2_PAIR_UNAVAILABLE && !count);
        master->r[2] = second;
      }
      m.busy_until[alias ? 0 : 1] = 1;
      assert(sh2_run(master, 1) == SH2_PAIR_UNAVAILABLE && !count && !master->cycles);
      assert(master->r[1] == first && master->r[2] == second);
      m.now = 1;
      assert(sh2_run(master, 1) == SH2_BUDGET && count == 2 && master->cycles == 3);
      check_beat(0, first, 3, w, 0);
      check_beat(1, second, 7, w, 0);
      assert(master->r[1] == first + w * (1 + alias) && master->r[2] == second + w * !alias);
      assert(master->mach == (w == 2 ? 0xabcdefffu : 0x7fffu));
      assert(master->macl == (w == 2 ? 0x7fffffffu : UINT32_MAX) && master->sr == 0x3f3);
    }
  }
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
  m.busy_until[0] = 1;
  assert(sat_run(&m, 1) == SH2_UPDATE_UNAVAILABLE && master->pc == 0xb000);
  assert(!master->cycles && !master->sr && !get(master, master->gbr, 1));
  m.now = 1;
  assert(sat_run(&m, 1) == SH2_BUDGET && (master->sr & 1));
  assert(get(master, master->gbr, 1) == 128);
  master->pc = 0xb000;
  assert(sat_run(&m, 1) == SH2_BUDGET && !(master->sr & 1));
  assert(sat_run(&m, 3) == SH2_BUDGET && get(master, master->gbr, 1) == 0x43);
  master->pc = 0xb000;
  master->r[3] = SAT_COMREG;
  assert(sat_run(&m, 1) == SH2_UPDATE_UNAVAILABLE && !m.command && master->pc == 0xb000);
}

static uint8_t firmware[SAT_ROM_SIZE] = {0, 0, 0x80, 0, 6, 0x10, 0, 0,
                                         0, 0, 0x90, 0, 6, 0x10, 0, 0};

static void windows(void) {
  boot();
  m.rom = firmware;
  sat_slave(&m, 1);
  for (unsigned i = 0; i < 2; ++i) {
    sh2_state *s = &m.chip[i].cpu;
    for (unsigned w = 1; w <= 4; w *= 2) {
      uint32_t v = 1;
      assert(get(s, 0x20000000, w) == get(s, 0, w));
      gap(s, SAT_ROM_SIZE - w, w, 1, 0);
      gap(s, SAT_ROM_SIZE, w, 0, 0);
      store(s, SAT_BACKUP, w, v); // the even bytes float
      assert(get(s, SAT_BACKUP, w) == (w == 1 ? 0xffu : w == 2 ? 0xff01u : 0xff00ff01u));
      for (unsigned j = 0; j < 2; ++j) {
        uint32_t a = (j ? SAT_HIGH : SAT_LOW) + SAT_SIZE - w;
        store(s, a | 0x20000000, w, 0xdeadbeef);
        assert(get(s, a, w) == (0xdeadbeef & sh2_mask(w)));
        if (!j) // Work RAM-H repeats past its first megabyte.
          gap(s, 0x20000000 + a + w, w, 0, 0);
        else
          assert(get(s, 0x20000000 + a + w, w) == get(s, SAT_HIGH, w));
      }
    }
    store(s, 0x2018ffff, 1, 77);
    assert(get(s, 0x18ffff, 1) == 77);
    gap(s, 0x190001, 1, 1, 0);
    gap(s, SAT_ABUS, 1, 1, 0);
    assert(get(s, SAT_ABUS + 1023, 1) == 0);
    gap(s, SAT_ABUS + 1024, 1, 0, UINT32_MAX); // the lines of the slot float high
  }
  assert(sat_dma_start(&m, SAT_ABUS, 0x26000000, 4) == SH2_BAD_INPUT);
  master->reset = SH2_POWER_ON;
  assert(sh2_run(master, 1) == SH2_EVENT && master->pc == 0x8000 && get(master, 0x18ffff, 1) == 77);
}

#define CCR 0xfffffe92u
#define IO 0xfffffe00u
#define DIV 0xffffff00u
#define DMA 0xffffff80u

static void caches(void) {
  for (unsigned i = 0; i < 2; i++) {
    boot();
    sat_slave(&m, 1);
    sh2_state *s = &m.chip[i].cpu, *peer = &m.chip[1 - i].cpu;
    store(s, CCR, 1, 17);
    for (unsigned j = 0; j < 4; j++) {
      store(peer, SAT_HIGH + j * 1024, 4, j + 1);
      assert(get(s, SAT_HIGH + j * 1024, 4) == j + 1);
      assert(get(s, 0xc0000000u + (3 - j) * 1024, 4) == j + 1);
    }
    store(peer, SAT_HIGH, 4, 91);
    store(peer, SAT_HIGH + 1024, 4, 92);
    assert(get(s, SAT_HIGH, 4) == 1 && get(s, 0x26000000, 4) == 91);
    (void)get(s, SAT_HIGH + 4096, 4); // after a way-3 hit, way 2 is oldest
    assert(get(s, SAT_HIGH + 1024, 4) == 92);
    store(s, SAT_HIGH, 4, 99);
    assert(get(peer, SAT_HIGH, 4) == 99);
    store(s, CCR, 1, 0xc1);
    assert((get(s, 0x60000000, 4) & 0x1ffffc04) == (SAT_HIGH | 4));
    store(s, 0x46000000, 4, 0);
    assert(!(get(s, 0x60000000, 4) & 4));
    assert(get(s, 0x46000001, 1) == 255); // a load there finds nothing, and no fault
    store(s, CCR, 1, 0x19);
    store(s, 0xc0000000u, 4, 42);
    for (unsigned j = 0; j < 5; j++)
      (void)get(s, SAT_HIGH + j * 1024, 4);
    assert(get(s, 0xc0000000u, 4) == 42);
    // The reserved area 100 is the same array and wraps.
    assert(get(s, 0x80000000u, 4) == 42 && get(s, 0x86041002u, 2) == 42);
    store(s, 0x9d0a1000u, 4, 43);
    assert(get(s, 0xc0000000u, 4) == 43);
    uint32_t reserved = 1;
    assert(sat_bus(s->ctx, 0xa0000000u, 4, 0, &reserved) == SH2_BUS_ERROR);
    store(peer, SAT_HIGH, 4, 0xa0007101);
    store(s, CCR, 1, 17);
    s->image = 5;
    s->pc = SAT_HIGH;
    assert(sh2_run(s, 1) == SH2_BUDGET && s->pending);
    store(peer, SAT_HIGH + 3, 1, 2);
    assert(sh2_run(s, 1) == SH2_BUDGET && s->r[1] == 1);
    s->pc = SAT_HIGH;
    store(s, CCR, 1, 17);
    assert(sh2_run(s, 2) == SH2_CHANGED && s->pending && s->r[1] == 1);
  }
}

static sat_boundary last_step;
static unsigned steps;

static void observe_step(void *ctx, const sat_boundary *step) {
  (void)ctx;
  ++steps;
  last_step = *step;
  assert(step->ready == step->issue + step->intrinsic + step->extra_wait + step->bus_wait);
}

static void grant_matrix(void) {
  for (unsigned id = 0; id < 2; ++id)
    for (unsigned high = 0; high < 2; ++high)
      for (unsigned kind = SAT_FETCH; kind <= SAT_WRITE; ++kind)
        for (unsigned delay = 0; delay <= 4; delay += 4) {
          boot();
          sat_slave(&m, 1);
          sat_chip *c = &m.chip[id], *peer = &m.chip[1 - id];
          uint32_t port = high ? SAT_HIGH : SAT_LOW;
          store(master, port, 4, 0xa0007101);
          c->ready = 1;
          c->cpu.pc = kind == SAT_FETCH ? port : 0x8004;
          c->cpu.image = kind == SAT_FETCH ? 5 : kind == SAT_READ ? 2 : 1;
          c->cpu.r[3] = port;
          c->cpu.r[1] = 42;
          peer->cpu.pc = 0x8004;
          peer->cpu.image = 2;
          peer->cpu.r[3] = port;
          assert(sat_plan(peer, SAT_READ, port, 4, delay + 1) == SH2_OK);
          assert(sat_plan(c, (sat_access)kind, port, kind == SAT_FETCH ? 2 : 4, 2) == SH2_OK);
          assert(sat_run(&m, 1) == SH2_BUDGET && peer->cpu.r[0] == 0xa0007101);
          peer->cpu.sleeping = 1;
          m.boundary = observe_step;
          steps = 0;
          unsigned cost = kind == SAT_FETCH ? 2 : 1;
          c->cpu.deadline_enabled = 1;
          c->cpu.deadline = delay + cost - 1;
          for (unsigned retry = 0; retry < 2; ++retry) {
            assert(sat_run(&m, 1) == SH2_DEADLINE && !steps && !c->cpu.cycles);
            assert(c->request.requested == 1 && get(master, port, 4) == 0xa0007101);
          }
          ++c->cpu.deadline;
          assert(sat_run(&m, 1) == SH2_BUDGET && steps == 1);
          assert(last_step.chip == id && last_step.grant.kind == (sat_access)kind);
          assert(last_step.grant.address == port && last_step.grant.occupancy == 2);
          assert(last_step.grant_wait == delay && last_step.intrinsic == cost);
          assert(last_step.issue == 1 + delay && c->ready == 1 + delay + cost);
          assert(c->cpu.cycles == delay + cost && !c->request.occupancy);
          assert(m.busy_until[high] == 3 + delay && !m.busy_until[!high]);
          if (kind == SAT_WRITE)
            assert(get(master, port, 4) == 42);
          else if (kind == SAT_READ)
            assert(c->cpu.r[0] == 0xa0007101);
          else
            assert(c->cpu.pending && c->cpu.slot_pc == port + 2);
        }

  boot();
  master->pc = 0x8004;
  master->r[1] = 42;
  m.busy_until[0] = 4;
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && !master->cycles);
  assert(!get(master, master->r[3], 4));
  assert(sat_plan(&m.chip[0], SAT_WRITE, master->r[3], 4, 1) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->cycles == 5);

  boot();
  master->image = 5;
  master->pc = SAT_HIGH;
  store(master, SAT_HIGH, 4, 0xa0007101);
  m.busy_until[1] = 3;
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && !master->pending);
  assert(sat_plan(&m.chip[0], SAT_FETCH, SAT_HIGH, 2, 1) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->cycles == 5 && m.now == 3);

  boot();
  master->image = 2;
  master->pc = 0x8004;
  store(master, CCR, 1, 17);
  assert(get(master, master->r[3], 4) == 0);
  assert(sat_plan(&m.chip[0], SAT_READ, master->r[3], 4, 1) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && !master->cycles && !m.busy_until[0]);
  sat_purge(&m.chip[0]);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->cycles == 1 && m.busy_until[0] == 1);
}

static void guarded_retry(void) {
  for (unsigned id = 0; id < 2; ++id)
    for (unsigned dma = 0; dma < 2; ++dma) {
      boot();
      sat_slave(&m, 1);
      sat_chip *c = &m.chip[id];
      sh2_state *s = &c->cpu, *peer = &m.chip[1 - id].cpu;
      peer->sleeping = 1;
      store(peer, SAT_HIGH, 4, 0xa0007101);
      store(s, CCR, 1, 17);
      s->image = 5;
      s->pc = SAT_HIGH;
      s->deadline_enabled = 1;
      s->deadline = 1;
      sat_cache original;
      memcpy(&original, &c->io.cache, sizeof original);
      assert(sat_run(&m, 1) == SH2_DEADLINE && !s->pending);
      assert(!memcmp(&original, &c->io.cache, sizeof original));
      // A refused fetch must not keep the original slot visible on retry.
      store(peer, SAT_HIGH + 3, 1, 2);
      s->deadline_enabled = 0;
      assert(sat_run(&m, 1) == SH2_BUDGET && s->pending);
      if (dma) {
        memcpy(m.cartridge, "\xa0\x00\x71\x01", 4);
        assert(sat_dma_start(&m, SAT_ABUS, SAT_HIGH, 4) == SH2_OK);
        assert(sat_run(&m, 2) == SH2_BUDGET && m.dma.pending);
      } else {
        store(peer, 0x26000003, 1, 1);
      }
      assert(get(s, SAT_HIGH, 4) == 0xa0007102 && get(s, 0x26000000, 4) == 0xa0007101);
      assert(sat_run(&m, 1) == SH2_CHANGED && s->pending);
      store(s, 0x46000000, 4, 0);
      s->image = 6;
      assert(sat_run(&m, 1) == SH2_SLOT_MISMATCH && !s->r[1]);
      s->image = 5;
      c->unknown_visibility = 1;
      assert(sat_run(&m, 1) == SH2_CHANGED);
      c->unknown_visibility = 0;
      assert(sat_run(&m, 1) == SH2_BUDGET && !s->pending && s->r[1] == 1);
    }
}

static void reset_edges(void) {
  boot();
  m.rom = firmware;
  m.wake_ticks = 17;
  master->sleeping = 1;
  master->nmi = 1;
  assert(sat_run(&m, 1) == SH2_BUDGET && m.chip[0].waking);
  m.unknown_wake_delay = 1;
  master->reset = SH2_POWER_ON;
  assert(sat_run(&m, 1) == SH2_BUDGET && !m.now && master->pc == 0x8000);
  assert(!master->sleeping && !master->nmi && !m.chip[0].waking && !m.chip[0].wake_due);
  master->pc = 0x8004;
  assert(sat_plan(&m.chip[0], SAT_WRITE, master->r[3], 4, 2) == SH2_OK);
  m.busy_until[0] = 25;
  master->reset = SH2_MANUAL;
  master->deadline_enabled = 1;
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && m.chip[0].request.occupancy == 2);
  master->deadline_enabled = 0;
  assert(sat_run(&m, 1) == SH2_BUDGET && !m.now && master->pc == 0x9000);
  assert(!m.chip[0].request.occupancy && !master->cycles && m.busy_until[0] == 25);

  // A slave released under staged firmware starts in the master's stage.
  static const unsigned entries[] = {3, 0x6004000, 0x6008000};
  for (unsigned stage = 1; stage <= 3; stage += 2) {
    boot();
    m.rom = firmware;
    m.firmware_image = 1;
    m.stage_entries = entries;
    master->image = stage;
    master->sleeping = 1;
    sat_slave(&m, 1);
    assert(slave->reset == SH2_POWER_ON);
    assert(sat_run(&m, 1) == SH2_BUDGET && !slave->reset && slave->pc == 0x8000);
    assert(slave->image == (stage == 1 ? m.chip[1].boot.image : stage) && master->image == stage);
    m.stage_entries = NULL;
    m.firmware_image = 0;
  }

  // Guarded images 46 and 47 share entry 0x060fc000 (the last two fixture
  // images). The entry still holding stage 45 code keeps that stage;
  // the next stage's code advances.
  static unsigned shared[48];
  for (unsigned i = 1; i < 48; ++i)
    shared[i] = 0x6004000;
  shared[0] = 47;
  shared[46] = 0x060fc000;
  for (unsigned next = 0; next < 2; ++next) {
    boot();
    m.rom = firmware;
    m.firmware_image = 1;
    m.stage_entries = shared;
    store(master, 0x060fc000, 2, next ? 0x0008 : 0x0009);
    master->image = 46;
    master->pc = 0x060fc000;
    master->sr |= 1;
    assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0x060fc002);
    assert(next ? master->image == 47 && !(master->sr & 1)
                : master->image == 46 && (master->sr & 1));
    m.stage_entries = NULL;
    m.firmware_image = 0;
  }

  boot();
  store(master, SAT_SCU + 0xa0, 4, 0xb7ff);
  store(master, SAT_SCU, 4, SAT_ABUS);
  store(master, SAT_SCU + 4, 4, SAT_HIGH);
  store(master, SAT_SCU + 8, 4, 4);
  store(master, SAT_SCU + 12, 4, 0x102);
  sat_dma_reset(&m);
  assert(get(master, SAT_SCU + 0xa0, 4) == 0xbfff && m.dma.masked);
  uint32_t start = 0x101;
  assert(sat_bus(master->ctx, SAT_SCU + 16, 4, 1, &start) == SH2_UNSUPPORTED);
  assert(!m.dma.remaining && !m.dma.pending);
}

static void divider(void) {
  boot();
  store(master, DIV, 4, 7);
  store(master, DIV + 4, 4, 0u - 100);
  assert(get(master, DIV + 0x34, 4) == 0u - 14 && get(master, DIV + 0x30, 4) == 0u - 2);
  store(master, DIV + 0x10, 4, 1);
  store(master, DIV + 0x14, 4, 5);
  assert(get(master, DIV + 4, 4) == 613566757 && get(master, DIV + 0x10, 4) == 2);
  store(master, DIV, 4, UINT32_MAX);
  store(master, DIV + 0x10, 4, 0x80000000u);
  store(master, DIV + 0x14, 4, 0);
  assert(get(master, DIV + 8, 4) == 1 && get(master, DIV + 4, 4) == 0x7fffffffu);
  store(master, DIV + 8, 4, 0);
  store(master, DIV, 4, 0);
  store(master, DIV + 4, 4, 0x80000000u);
  assert(get(master, DIV + 4, 4) == 0x80000000u);
  store(master, DIV + 8, 4, 2);
  store(master, DIV + 12, 4, 97);
  store(master, IO + 0xe2, 2, 0xa000);
  store(master, SAT_LOW + 97 * 4, 4, 0x8004);
  store(master, DIV + 4, 4, 123);
  uint32_t v = 0;
  assert(sat_bus(master->ctx, DIV + 4, 4, 0, &v) == SH2_UNSUPPORTED);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0x8004 && master->sr == 0xa0);
  store(master, DIV + 8, 4, 0);
  assert(get(master, DIV + 8, 4) == 0);
}

static void local_dma(void) {
  boot();
  master->sleeping = 1;
  store(master, CCR, 1, 17);
  assert(get(master, SAT_HIGH, 4) == 0);
  for (unsigned i = 0; i < 2; i++) {
    unsigned base = DMA + 16 * i;
    store(master, SAT_LOW + 2048 + 4 * i, 4, 0xa0007101 + i);
    store(master, base, 4, SAT_LOW + 2048 + 4 * i);
    store(master, base + 4, 4, SAT_HIGH + 4 * i);
    store(master, base + 8, 4, 1);
    store(master, base + 12, 4, 0x5a05);
  }
  store(master, DMA + 32, 4, 78);
  store(master, IO + 0xe2, 2, 0x500);
  store(master, SAT_LOW + 78 * 4, 4, 0x8004);
  store(master, DMA + 48, 4, 1);
  assert(sat_run(&m, 1) == SH2_BUDGET && get(master, DMA + 8, 4) == 0 &&
         get(master, DMA + 24, 4) == 1);
  assert(get(master, SAT_HIGH, 4) == 0 && get(master, 0x26000000, 4) == 0xa0007101);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0x8004 && master->sr == 0x50);
  assert(sat_run(&m, 1) == SH2_BUDGET && get(master, 0x26000004, 4) == 0xa0007102);
  assert(get(master, DMA + 28, 4) == 0x5a07);
  store(master, DMA + 28, 4, 0);
  store(master, DMA + 24, 4, 0);
  store(master, DMA + 28, 4, 0xa01);
  assert(sat_run(&m, 1) == SH2_BUDGET && get(master, DMA + 24, 4) == 0xffffff);
  store(master, DMA + 28, 4, 0);
  master->sleeping = 1;
  assert(sat_run(&m, 1) == SH2_SLEEPING);
  store(master, DMA + 16, 4, SAT_LOW + 1);
  store(master, DMA + 28, 4, 0x801);
  assert(sat_run(&m, 1) == SH2_SLEEPING);
  assert(sat_request_dma(&m.chip[0], 1) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && get(master, DMA + 48, 4) == 5 && master->dma_error);
  assert(sat_run(&m, 1) == SH2_FRAME_ERROR && master->dma_error);
  store(master, SAT_LOW + 40, 4, 0x8006);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0x8006 && !master->dma_error);
  assert(get(master, DMA + 24, 4) == 0xffffff);
}

static void timer_irqs(void) {
  for (unsigned i = 0; i < 2; i++) {
    boot();
    sat_slave(&m, 1);
    sh2_state *s = &m.chip[i].cpu, *peer = &m.chip[1 - i].cpu;
    s->sleeping = peer->sleeping = 1;
    store(s, IO + 0x60, 2, 0x900);
    store(s, IO + 0x66, 2, 0x6162);
    store(s, IO + 0x68, 2, 0x6300);
    store(s, IO + 0x14, 2, 0);
    store(s, IO + 0x12, 2, 0xffff);
    store(s, IO + 0x10, 1, 0x8e);
    store(s, s->vbr + 97 * 4, 4, 0x900c);
    s->sr = 0x90;
    m.capture_ticks = 8;
    store(peer, i ? SAT_TO_SLAVE : SAT_TO_MASTER, 2, 0);
    assert(sat_run(&m, 1) == SH2_BUDGET && m.now == 8 && s->sleeping);
    assert(get(s, IO + 0x18, 2) == 0 && get(s, IO + 0x11, 1) == 0x8a);
    s->sr = 0;
    assert(sat_run(&m, 1) == SH2_BUDGET && s->pc == 0x900c && s->sr == 0x90);
    assert(get(s, s->r[15], 4) == 0x8000);
    store(s, IO + 0x11, 1, 0);
    assert(!get(s, IO + 0x11, 1));
  }
}
static void watchdog_events(void) {
  boot();
  master->sleeping = 1;
  store(master, IO + 0x80, 2, 0xffff);
  assert(get(master, IO + 0x80, 1) == 24 && !get(master, IO + 0x81, 1));
  store(master, IO + 0xe2, 2, 0x60);
  store(master, IO + 0xe4, 2, 0x4600);
  store(master, SAT_LOW + 70 * 4, 4, 0x8006);
  store(master, IO + 0x80, 2, 0x5aff);
  store(master, IO + 0x80, 2, 0xa520);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.now == 2 && master->sleeping);
  assert(get(master, IO + 0x80, 1) == 0xb8);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0x8006 && master->sr == 0x60);
  store(master, IO + 0x80, 2, 0xa500);
  assert(get(master, IO + 0x80, 1) == 24);
  boot();
  m.rom = firmware;
  master->sleeping = 1;
  store(master, IO + 0x82, 2, 0x5a60);
  store(master, IO + 0x80, 2, 0x5aff);
  store(master, IO + 0x80, 2, 0xa560);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->reset == SH2_MANUAL);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0x9000 && !master->sleeping);
  boot();
  store(master, IO + 0x91, 1, 128);
  store(master, IO + 0x10, 1, 0x80);
  m.chip[0].io.flags = 0x80; // a capture nobody has looked at, which standby forgets
  master->sr = 0xf0;
  master->pc = 0x800c;
  assert(sat_run(&m, 1) == SH2_BUDGET && m.chip[0].standby);
  assert(m.chip[0].io.tier == 1 && !m.chip[0].io.flags && !m.chip[0].io.configured);
  assert(sat_run(&m, 1) == SH2_SLEEPING);
  store(master, SAT_LOW + 44, 4, 0x8004);
  master->nmi = 1;
  m.unknown_wake_delay = 1;
  assert(sat_run(&m, 1) == SH2_TIMING_UNAVAILABLE && master->nmi);
  m.unknown_wake_delay = 0;
  assert(sat_run(&m, 1) == SH2_BUDGET && m.now == 512 && !master->nmi && master->pc == 0x8004);
}

static unsigned characters;
static void loopback(void *ctx, unsigned id, uint8_t value) {
  (void)ctx;
  assert(!id && value == 65 + characters);
  ++characters;
  assert(sat_receive(&m.chip[0], value, 0) == SH2_OK);
}
static void serial_events(void) {
  boot();
  m.serial_tx = loopback;
  master->sleeping = 1;
  store(master, IO + 1, 1, 0);
  store(master, IO + 2, 1, 0x70);
  for (unsigned i = 0; i < 2; ++i) {
    store(master, IO + 3, 1, 65 + i);
    store(master, IO + 4, 1, get(master, IO + 4, 1) & 127);
  }
  assert(sat_run(&m, 1) == SH2_BUDGET && characters == 1 && m.now == 320);
  assert(get(master, IO + 5, 1) == 65 && get(master, IO + 4, 1) == 0xc0);
  assert(sat_run(&m, 1) == SH2_BUDGET && characters == 2 && m.now == 640);
  assert(get(master, IO + 4, 1) == 0xe4 && get(master, IO + 5, 1) == 65);
  store(master, IO + 0x60, 2, 0x4000);
  store(master, IO + 0x62, 2, 0x4748);
  store(master, SAT_LOW + 71 * 4, 4, 0x8002);
  assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0x8002);
  store(master, IO + 4, 1, 0x84);
  assert(sat_receive(&m.chip[0], 0, 1) == SH2_OK && get(master, IO + 4, 1) == 0x94);
}

static void synchronous_serial(void) {
  boot();
  master->sleeping = 1;
  store(master, IO, 1, 0x81);
  store(master, IO + 1, 1, 2);
  store(master, IO + 2, 1, 0x30);
  assert(get(master, IO, 1) == 0x81);
  assert(sat_receive_frame(m.chip, 0x100, 8) == SH2_BAD_INPUT);
  assert(sat_receive_frame(m.chip, 0xa5, 10) == SH2_BAD_INPUT);
  assert(sat_receive_frame(m.chip, 0xa5, 8) == SH2_OK);
  assert(get(master, IO + 4, 1) == 132);
  store(master, IO + 3, 1, 0x9b);
  store(master, IO + 4, 1, 4);
  assert(m.chip[0].io.serial_due == 384 && m.chip[0].io.rx_due == 384);
  assert(m.chip[0].io.shift == 0x9b);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.now == 384);
  assert(get(master, IO + 5, 1) == 0xa5 && get(master, IO + 4, 1) == 196);
  assert(sat_serial_clock(m.chip, 1) == SH2_BAD_INPUT);
  store(master, IO + 4, 1, 132);
  store(master, IO + 2, 1, 0x32);
  assert(sat_receive_frame(m.chip, 0x81, 8) == SH2_BAD_INPUT);
  store(master, IO + 3, 1, 0x42);
  store(master, IO + 4, 1, get(master, IO + 4, 1) & 127);
  assert(!m.chip[0].io.serial_due && m.chip[0].io.transmitting);
  for (unsigned i = 0; i < 8; ++i) {
    assert(get(master, IO + 4, 1) == 128);
    assert(sat_serial_clock(m.chip, (0xd1u >> i) & 1) == SH2_OK);
  }
  assert(get(master, IO + 5, 1) == 0xd1 && get(master, IO + 4, 1) == 196);
}

static void serial_frames(void) {
  boot();
  master->sleeping = 1;
  store(master, IO, 1, 0x68); // seven data bits, even parity, two stops
  store(master, IO + 1, 1, 0);
  store(master, IO + 2, 1, 16);
  unsigned frame = (3u << 9) | (1u << 8) | (7u << 1);
  assert(sat_receive_frame(m.chip, frame, 10) == SH2_BAD_INPUT);
  assert(sat_receive_frame(m.chip, frame, 11) == SH2_OK);
  assert(sat_receive_frame(m.chip, frame, 11) == SH2_BAD_INPUT && get(master, IO + 4, 1) == 132);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.now == 352);
  assert(get(master, IO + 5, 1) == 7 && get(master, IO + 4, 1) == 196);
  store(master, IO + 4, 1, 132);
  assert(sat_receive_frame(m.chip, frame ^ 0x500, 11) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && get(master, IO + 4, 1) == 156);
  assert(sat_receive_frame(m.chip, frame, 11) == SH2_OK);
  store(master, IO + 2, 1, 0);
  assert(!m.chip[0].io.rx_due);
}

static void bus_controls(void) {
  // The firmware's soft reset clears the break registers by halves.
  boot();
  store(master, 0xffffff40, 4, 0x12345678);
  store(master, 0xffffff42, 2, 0xabcd);
  assert(get(master, 0xffffff40, 4) == 0x1234abcd && get(master, 0xffffff40, 2) == 0x1234);
  for (unsigned at = 0; at < 8; at += 2)
    store(master, 0xffffff40 + at, 2, 0);
  assert(!get(master, 0xffffff40, 4) && !get(master, 0xffffff44, 4));
  for (unsigned wait = 1; wait <= 2; wait++) {
    boot();
    master->pc = 0x8006; // MOV.L @R4,R0
    store(master, SAT_LOW + 48, 4, 0x8000);
    store(master, 0xffffff40, 4, master->r[4]);
    store(master, 0xffffff48, 2, 0x67);
    store(master, master->r[4], 4, 77);
    assert(!m.chip[0].io.breakpoint);
    store(master, 0xffffffe8, 4, 0xa55a0000u | (wait << 6));
    assert(sat_run(&m, 1) == SH2_BUDGET && master->r[0] == 77 && master->pc == 0x8008);
    assert(m.chip[0].ready == master->cycles + wait);
    assert(sat_run(&m, 1) == SH2_BUDGET && master->pc == 0x8000 && master->sr == 0xf0);
    assert(get(master, master->r[15], 4) == 0x8008 && get(master, 0xffffff78, 2) == 0x8000);
  }
  boot();
  store(master, 0xffffff60, 4, SAT_HIGH);
  store(master, 0xffffff68, 2, 0x6b);
  store(master, 0xffffff70, 4, 0x1234);
  store(master, 0xffffff74, 4, 0x000f);
  store(master, 0xffffff78, 2, 8);
  store(master, SAT_HIGH, 4, 0x1244);
  assert(!m.chip[0].io.breakpoint);
  store(master, SAT_HIGH, 4, 0x1235);
  assert(m.chip[0].io.breakpoint && get(master, 0xffffff78, 2) == 0x88);
  boot();
  master->sleeping = 1;
  store(master, 0xfffffff8, 4, 0xa55a0002);
  store(master, 0xfffffff0, 4, 0xa55a0008);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.now == 4 && get(master, 0xfffffff4, 4) == 1);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.now == 8 && get(master, 0xfffffff0, 4) == 0x88);
  uint32_t v = 3;
  assert(sat_bus(master->ctx, IO + 0x16, 1, 1, &v) == SH2_TIMING_UNAVAILABLE);
}
// The same RAM images are used on a debugger. Only the first 32 bytes
// are compiled here. Stop at handler entry, before fetching its loop.
static void probe_images(const char *path) {
  FILE *file = fopen(path, "rb");
  assert(file);
  const uint32_t base = 0x060ff800;
  for (unsigned i = 0; i < 37; ++i) {
    boot();
    assert(fread(m.high + (base - SAT_HIGH), 1, 2048, file) == 2048);
    master->image = 9 + i;
    master->pc = base;
    assert(sh2_run(master, 12) == SH2_BUDGET && master->pc == base + 24);
    assert(master->r[15] == base + 2048 && master->vbr == base + 256);
    assert(master->r[1] == base + 128 && master->r[2] == base + 144);
    assert(master->mach == get(master, base + 80, 4) && master->macl == get(master, base + 84, 4));
    uint32_t sr = get(master, base + 88, 4);
    assert(master->sr == sr);
    sh2_stop stop = sh2_run(master, 2);
    if (i < 12) {
      int taken = (i < 6) == (int)(sr & 1);
      if (taken && i % 3 != 2) {
        assert(stop == SH2_EVENT && master->pc == base + 0x518);
        assert(get(master, base + 2040, 4) == base + 28 && get(master, base + 2044, 4) == sr);
      } else {
        assert(stop == SH2_UNSUPPORTED_SLOT && master->pending && master->pc == base + 26);
      }
    } else if (i == 12) {
      assert(stop == SH2_SLEEPING && master->pc == base + 26);
    } else {
      // Both widths start at the corresponding signed limit. The
      // product is +1 at the upper limit and -1 at the lower limit.
      unsigned w = i < 21 ? 2 : 4;
      int alias = i < 21 ? i >= 17 : i >= 29;
      int refused = w == 4 && (sr & 2) && (i - 21) % 2;
      uint64_t acc = ((uint64_t)get(master, base + 80, 4) << 32) | get(master, base + 84, 4);
      if (!(sr & 2))
        acc += get(master, base + 128, w) == 1 ? 1 : UINT64_MAX;
      assert(stop == (refused ? SH2_MAC_CONTEXT : SH2_BUDGET));
      assert(master->pc == base + (refused ? 24u : 28u) && master->sr == sr);
      assert(master->mach == (acc >> 32) && master->macl == (uint32_t)acc);
      unsigned step = refused ? 0 : w;
      assert(master->r[1] == base + 128 + step * (1 + alias));
      assert(master->r[2] == base + 144 + step * !alias);
    }
  }
  assert(fgetc(file) == EOF && !ferror(file));
  fclose(file);
}

int main(int argc, char **argv) {
  if (argc == 2)
    probe_images(argv[1]);
  watchdog_events();
  serial_events();
  serial_frames();
  synchronous_serial();
  bus_controls();
  windows();
  caches();
  guarded_retry();
  grant_matrix();
  reset_edges();
  divider();
  local_dma();
  timer_irqs();
  registers();
  wake_frame(1);
  wake_frame(2);
  mac_backup();
  mac_pairs();
  synchronous();
  atomic_bytes();
  for (unsigned i = 0; i < 2; ++i)
    for (int dma = 0; dma < 2; ++dma)
      for (int purge = 0; purge < 2; ++purge)
        cached_slot(i, dma, purge);
  memory();
  deferred_irq();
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
    assert(expected == (irq ? UINT64_C(0x9b8b37f7187bff79) : UINT64_C(0xd8c72bf29f69f66d)));
    assert(replay(1, irq) == expected);
    assert(replay(7, irq) == expected);
    printf("irq=%d digest=%llx\n", irq, (unsigned long long)expected);
  }
  puts("Saturn replay passed");
  return 0;
}
