// The adapter's registers (X, system registers) as both sides see them.
//
// regs[] numbers words as the 68000 does from 0xa15100: 0 adapter control, 1 interrupt control,
// 2 bank, 3 DREQ control, 4-7 DREQ addresses, 8 DREQ length, 9 FIFO, 13 TV, 16-23 communication.
#include "machine.h"

enum { ADEN = 1, NRES = 2, REN = 0x80, FM = 0x8000 };
enum { RV = 1, SEND = 4, FULL = 0x80, EMPTY = 0x40 };

static void command(s32x_machine *m) {
  for (unsigned i = 0; i < 2; ++i) {
    s32x_cpu *c = &m->cpu[i];
    if ((m->regs[1] >> i & 1) && (c->mask & S32X_CMD))
      c->raised |= S32X_CMD;
    else
      c->raised &= (uint8_t)~S32X_CMD;
  }
}

void s32x_raise(s32x_machine *m, uint8_t which) {
  for (unsigned i = 0; i < 2; ++i)
    m->cpu[i].raised |= which & m->cpu[i].mask;
}

// Where the 68000 enters an exception: its vectors are the cartridge's until the adapter is on,
// then the adapter's own, which lead to a table of jumps at 0x880200.
static uint32_t vector(const s32x_machine *m, unsigned n) {
  if (!(m->regs[0] & ADEN))
    return s32x_be(m->rom + 4 * n, 4);
  return n == 28 ? m->hint_vector : 0x880200u + (n - 1) * 6;
}

void s32x_vectors(s32x_machine *m) {
  GenesisRuntime *g = m->genesis;
  g->irq6_handler_entry = vector(m, 30);
  g->irq6_handler_present = 1;
  g->divide_by_zero_handler_entry = vector(m, 5);
  g->divide_by_zero_handler_present = 1;
  g->privilege_violation_handler_entry = vector(m, 8);
  g->privilege_violation_handler_present = 1;
  for (unsigned n = 4; n < GENESIS_M68K_SOFTWARE_EXCEPTION_VECTOR_LIMIT; ++n)
    if (n == 4 || n == 6 || n == 7 || n == 10 || n == 11 || n == 28 || n >= 32) {
      g->software_exception_handler_entry[n] = vector(m, n);
      g->software_exception_handler_present[n] = 1;
    }
  genesis_runtime_unquiet(g);
}

// What the two boot ROMs leave behind (X, boot sequence): the cartridge's initial program in
// SDRAM, the stacks, the vectors and the communication words the 68000's start-up waits for. The
// ROMs themselves are neither needed nor contained.
static void boot(s32x_machine *m) {
  const uint8_t *h = m->rom + 0x3c0;
  const uint32_t from = s32x_be(h + 0x14, 4), to = s32x_be(h + 0x18, 4), size = s32x_be(h + 0x1c, 4);
  if (from > m->rom_size || size > m->rom_size - from || to > S32X_SDRAM || size > S32X_SDRAM - to) {
    s32x_stop(m, S32X_BAD_PROGRAM, 0, 0, from, size);
    return;
  }
  memcpy(m->sdram + to, m->rom + from, size);
  for (unsigned i = 0; i < 2; ++i) {
    m->cpu[i].waited = s32x_cycles(m->genesis->scheduler.master_ticks) - m->cpu[i].cpu.cycles;
    s32x_cpu_start(&m->cpu[i], s32x_be(h + 0x20 + 4 * i, 4), i ? 0x0603f800u : 0x06040000u,
                   s32x_be(h + 0x28 + 4 * i, 4));
  }
  static const uint8_t done[] = {'M', '_', 'O', 'K', 'S', '_', 'O', 'K'};
  for (unsigned i = 0; i < 4; ++i)
    m->regs[16 + i] = (uint16_t)(done[2 * i] << 8 | done[2 * i + 1]);
  m->regs[20] = (uint16_t)s32x_be(m->rom + 0x18e, 2);
}

static uint16_t dreq(const s32x_machine *m) {
  uint16_t v = m->regs[3] & (RV | 2 | SEND);
  if (m->fifo_count >= S32X_FIFO)
    v |= FULL;
  return v;
}

static void fifo_push(s32x_machine *m, uint16_t v) {
  if (!(m->regs[3] & SEND))
    return;
  if (m->fifo_count < S32X_FIFO)
    m->fifo[(m->fifo_at + m->fifo_count++) % S32X_FIFO] = v;
  s32x_fifo_drain(m);
  m->regs[8] = (uint16_t)(m->regs[8] - 1);
  if (!m->regs[8])
    m->regs[3] &= (uint16_t)~SEND;
}

static uint16_t fifo_pop(s32x_machine *m) {
  const uint16_t v = m->fifo[m->fifo_at];
  if (m->fifo_count)
    m->fifo_at = (m->fifo_at + 1) % S32X_FIFO, --m->fifo_count;
  return v;
}

uint16_t s32x_main_register(s32x_machine *m, uint32_t at) {
  const unsigned n = (at & 0x3f) >> 1;
  if (n >= 0x18 && n < 0x1d)
    return s32x_pwm_register(m, at);
  if (n == 3)
    return dreq(m);
  if (n == 9)
    return 0;
  return m->regs[n & 31];
}

// The bits of a word that an access of `width` bytes at `at` changes.
static uint16_t merged(uint16_t old, uint32_t at, unsigned width, uint32_t v) {
  return (uint16_t)(width == 2 ? v : at & 1 ? (old & 0xff00u) | (v & 0xffu) : (old & 0xffu) | (v & 0xffu) << 8);
}

void s32x_main_register_write(s32x_machine *m, uint32_t at, unsigned width, uint32_t value) {
  const unsigned n = (at & 0x3f) >> 1;
  const uint16_t old = m->regs[n & 31], v = merged(old, at, width, value);
  if (n >= 16 && n < 24) {
    m->regs[n] = v;
    return;
  }
  if (n >= 0x18 && n < 0x1d) {
    s32x_pwm_write(m, at, width, value, s32x_cycles(m->genesis->scheduler.master_ticks));
    return;
  }
  switch (n) {
  case 0:
    m->regs[0] = (uint16_t)((v & (FM | NRES | ADEN)) | REN);
    if ((m->regs[0] ^ old) & ADEN)
      s32x_vectors(m);
    if (!(v & NRES))
      m->cpu[0].running = m->cpu[1].running = 0;
    else if ((v & ADEN) && !((old & NRES) && (old & ADEN)))
      boot(m);
    break;
  case 1:
    m->regs[1] = v & 3;
    command(m);
    break;
  case 2:
    if ((v & 3) != old && m->genesis->z80_hooks) { // the sound processor reads through the bank
      GenesisRuntimeStop ignored;
      memset(&ignored, 0, sizeof ignored);
      (void)m->genesis->z80_hooks->run_to(m->genesis->z80_hooks->context, m->genesis,
                                          m->genesis->scheduler.master_ticks, &ignored);
    }
    m->regs[2] = v & 3;
    break;
  case 3:
    if ((old & SEND) && !(v & SEND))
      m->fifo_count = 0;
    m->regs[3] = v & (RV | 2 | SEND);
    break;
  case 4: m->regs[4] = v & 0xff; break;
  case 5: m->regs[5] = v & 0xfffe; break;
  case 6: m->regs[6] = v & 0xff; break;
  case 7: m->regs[7] = v; break;
  case 8: m->regs[8] = v & 0xfffc; break;
  case 9: fifo_push(m, width == 2 ? (uint16_t)value : v); break;
  case 13: m->regs[13] = v & 0x0101; break;
  default: s32x_ignore(m, 0xa15100u + at);
  }
}

uint16_t s32x_sub_register(s32x_cpu *c, uint32_t at) {
  s32x_machine *m = c->m;
  const unsigned n = at >> 1;
  if (n >= 16 && n < 24)
    return m->regs[n];
  if (n >= 0x18 && n < 0x1d) {
    s32x_pwm_run(m, s32x_time(c));
    return s32x_pwm_register(m, at);
  }
  switch (n) {
  case 0:
    return (uint16_t)((m->regs[0] & FM) | (m->regs[0] & ADEN) << 9 | (m->hen ? 0x80 : 0) | c->mask);
  case 2: return m->hcount;
  case 3: return (uint16_t)(dreq(m) | (m->fifo_count ? 0 : EMPTY));
  case 4:
  case 5:
  case 6:
  case 7:
  case 8: return m->regs[n];
  case 9: return fifo_pop(m);
  }
  return 0;
}

void s32x_sub_register_write(s32x_cpu *c, uint32_t at, unsigned width, uint32_t value) {
  s32x_machine *m = c->m;
  const unsigned n = at >> 1;
  if (n >= 16 && n < 24) {
    m->regs[n] = merged(m->regs[n], at, width, value);
    return;
  }
  if (n >= 0x18 && n < 0x1d) {
    s32x_pwm_write(m, at, width, value, s32x_time(c));
    return;
  }
  switch (n) {
  case 0: {
    const uint16_t v = merged(s32x_sub_register(c, 0), at, width, value);
    m->regs[0] = (uint16_t)((m->regs[0] & ~FM) | (v & FM));
    m->hen = (v & 0x80) != 0;
    c->mask = v & 15;
    command(m);
    break;
  }
  case 2: m->hcount = (uint8_t)merged(m->hcount, at, width, value); break;
  case 10: c->raised &= 15; break; // VRES is never raised: there is no reset button
  case 11: c->raised &= (uint8_t)~S32X_V; break;
  case 12: c->raised &= (uint8_t)~S32X_H; break;
  case 13:
    m->regs[1] &= (uint16_t)~(1u << c->id);
    command(m);
    break;
  case 14: c->raised &= (uint8_t)~S32X_PWM; break;
  default: return;
  }
  s32x_cpu_yield(c);
}
