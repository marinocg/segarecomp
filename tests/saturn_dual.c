// The guest owns both control ports, both FRTs, the SCU and all vectors.
// Only the reset profile, clocks and cartridge bytes are host inputs.
#include "headless.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sat_headless h;
static int emit_trace;

typedef struct {
  uint64_t digest;
  unsigned starts, events, writes, frames, steps;
} replay;

static void mix(replay *r, uint64_t value) {
  r->digest = (r->digest ^ value) * UINT64_C(1099511628211);
}

static void instruction(void *ctx, const sat_boundary *s) {
  replay *r = ctx;
  assert(s->image == 1 && s->chip <= 1 && !s->grant_wait && !s->extra_wait && !s->bus_wait);
  assert(s->ready == s->issue + s->intrinsic);
  if (s->chip == SAT_SLAVE && s->pc == SAT_ENTRY) {
    // SSHON at 23 and 119, command + release = 3.
    assert(r->starts < 2 && s->issue == 26 + 96 * r->starts);
    ++r->starts;
  }
  if (s->result == SH2_EVENT) {
    // Notify at 58/84, propagation 3 and recovery 4. DMA reaches
    // the already running master after the guest unmasks completion.
    static const unsigned tick[] = {65, 91, 161, 187, 236};
    static const unsigned handler[] = {0xea, 0xb0, 0xea, 0xb0, 0xc0};
    unsigned i = r->events++;
    assert(i < 5 && s->issue == tick[i] && s->next_pc == SAT_ENTRY + handler[i]);
    assert(s->chip == (unsigned)(i == 0 || i == 2) && s->intrinsic == 9);
    assert(r->frames == r->events);
  }
  if (emit_trace)
    printf("cpu,%llu,%u,%08x,%08x,%llu,%llu,%u\n", (unsigned long long)s->issue, s->chip,
           s->pc, s->next_pc, (unsigned long long)s->ready, (unsigned long long)s->intrinsic,
           (unsigned)s->result);
  ++r->steps;
  mix(r, s->issue);
  mix(r, s->ready);
  mix(r, s->chip);
  mix(r, s->pc);
  mix(r, s->next_pc);
  mix(r, s->result);
}

static void transaction(void *ctx, uint64_t tick, unsigned id, uint32_t addr, unsigned width,
                        int write, uint32_t value) {
  replay *r = ctx;
  if (write && (addr == SAT_LOW + 0x804 || addr == SAT_HIGH + 16 ||
                addr == SAT_TO_SLAVE || addr == SAT_TO_MASTER)) {
    static const unsigned port[] = {SAT_LOW + 0x804, SAT_TO_SLAVE, SAT_HIGH + 16, SAT_TO_MASTER};
    unsigned i = r->writes++ % 4;
    assert(addr == port[i] && id == i / 2 && width == (i % 2 ? 2u : 4u));
    assert(value == (i == 1 ? 0u : 41 + id));
  }
  if (write && id < 2 && addr == SAT_HIGH + SAT_SIZE - id * 4096 - 8) {
    static const unsigned saved[] = {0xe8, 0x46, 0xe8, 0x6e, 0xa8};
    assert(r->frames < 5 && width == 4 && value == SAT_ENTRY + saved[r->frames]);
    ++r->frames;
  }
  if (emit_trace)
    printf("bus,%llu,%u,%08x,%u,%d,%08x\n", (unsigned long long)tick, id, addr, width, write, value);
  mix(r, tick);
  mix(r, id);
  mix(r, addr);
  mix(r, width);
  mix(r, (unsigned)write);
  mix(r, value);
}

static uint64_t run(unsigned budget) {
  assert(sat_start(&h, &sat_compiled, NULL, 0) == SH2_OK);
  sat_machine *m = &h.machine;
  replay r = {0};
  m->observer = &r;
  m->trace = transaction;
  m->boundary = instruction;
  m->capture_ticks = 3;
  m->wake_ticks = 4;
  m->release_ticks = 2;
  m->scu_ticks = 2;
  memcpy(m->cartridge, "\x11\x22\x33\x44", 4);
  // Configured timers keep ticking after SLEEP. Compare equal edge counts.
  for (unsigned left = 512; left;) {
    unsigned n = left < budget ? left : budget;
    assert(sat_run(m, n) == SH2_BUDGET);
    left -= n;
  }
  const sh2_state *a = &m->chip[0].cpu, *b = &m->chip[1].cpu;
  assert(r.starts == 2 && r.writes == 8 && r.frames == 5 && r.events == 5);
  assert(a->sleeping && a->r[8] == 42 && a->r[9] == 2 && a->r[10] == 0x11223344 && a->r[11] == 1);
  assert(a->r[15] == 0x06100000 && b->r[15] == 0x060ff000 && !a->pending && !b->pending);
  assert(m->completed == 4 && m->chip[1].held && !b->cycles && b->pc == SAT_ENTRY);
  assert(m->chip[0].captures == 2 && m->chip[1].captures == 2);
  assert(!(m->chip[0].io.flags & 128) && !m->chip[1].io.configured);
  assert(m->dma.acknowledgements == 1 && !m->dma.pending && m->sound_held);
  mix(&r, r.steps);
  mix(&r, m->now);
  mix(&r, a->cycles);
  return r.digest;
}

int main(int argc, char **argv) {
  emit_trace = argc == 2 && !strcmp(argv[1], "--trace");
  uint64_t expected = run(512);
  assert(expected == UINT64_C(0x171dc5330d243b48));
  if (emit_trace)
    return 0;
  assert(run(1) == expected && run(7) == expected);
  printf("dual guest %llx\n", (unsigned long long)expected);
}
