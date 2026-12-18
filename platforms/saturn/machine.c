#include "machine.h"
#include <string.h>

static uint8_t *ram(sat_machine *m, uint32_t address, unsigned width) {
  if (width != 1 && width != 2 && width != 4)
    return NULL;
  if (address & (width - 1))
    return NULL;
  if (address - SAT_LOW <= SAT_SIZE - width)
    return m->low + (address - SAT_LOW);
  if (address - SAT_HIGH <= SAT_SIZE - width)
    return m->high + (address - SAT_HIGH);
  return NULL;
}

static uint32_t read_be(const uint8_t *bytes, unsigned width) {
  uint32_t value = 0;
  for (unsigned i = 0; i < width; ++i)
    value = value << 8 | bytes[i];
  return value;
}

static void write_be(uint8_t *bytes, unsigned width, uint32_t value) {
  while (width) {
    bytes[--width] = (uint8_t)value;
    value >>= 8;
  }
}

sh2_stop sat_bus(void *ctx, uint32_t address, unsigned width, int write, uint32_t *value) {
  sat_chip *c = ctx;
  sat_machine *m = c->board;
  if (c->held)
    return SH2_BUS_ERROR;
  uint8_t *bytes = ram(m, address, width);
  if (address == SAT_COMREG) {
    if (!write || width != 1 || c->id != SAT_MASTER || m->command ||
        (*value != SAT_SSHON && *value != SAT_SSHOFF) ||
        (*value == SAT_SSHON) != m->chip[SAT_SLAVE].held || m->now == UINT64_MAX)
      return SH2_BUS_ERROR;
    m->command = *value;
    m->command_due = m->now + 1;
  } else if (address == SAT_TO_SLAVE || address == SAT_TO_MASTER) {
    unsigned target = address == SAT_TO_SLAVE ? SAT_SLAVE : SAT_MASTER;
    sat_chip *peer = &m->chip[target];
    if (!write || width != 2 || target == c->id || peer->held)
      return SH2_BUS_ERROR;
    if (!peer->capture) {
      peer->capture = 1;
      ++peer->captures;
    }
  } else if (!bytes)
    return SH2_BUS_ERROR;
  else if (write)
    write_be(bytes, width, *value);
  else
    *value = read_be(bytes, width);
  if (m->trace)
    m->trace(m->observer, m->now, c->id, address, width, write, *value & sh2_mask(width));
  return SH2_OK;
}

static int matches(void *ctx, uint32_t image, uint32_t pc, uint16_t word) {
  sat_chip *c = ctx;
  const uint8_t *bytes = ram(c->board, pc, 2);
  return !c->unknown_visibility && image == c->cpu.image && bytes && read_be(bytes, 2) == word;
}

static sh2_stop pair(void *ctx, uint32_t first, uint32_t second, unsigned width,
                     uint32_t *a, uint32_t *b) {
  sat_machine *m = ((sat_chip *)ctx)->board;
  const uint8_t *x = ram(m, first, width), *y = ram(m, second, width);
  if (!x || !y)
    return SH2_PAIR_UNAVAILABLE;
  *a = read_be(x, width);
  *b = read_be(y, width);
  return SH2_OK;
}

static sh2_stop frame(void *ctx, const sh2_frame *f, uint32_t *handler) {
  sat_chip *c = ctx;
  sat_machine *m = c->board;
  uint32_t top = c->boot.stack_top;
  uint8_t *sr = ram(m, f->sr_address, 4), *pc = ram(m, f->pc_address, 4);
  const uint8_t *vector = ram(m, f->vector_address, 4);
  if (!c->cpu.irq_level || !sr || !pc || !vector || f->pc_address < top - 4096 || f->sr_address >= top ||
      f->vector_address != c->boot.vbr + c->cpu.irq_vector * 4)
    return SH2_FRAME_ERROR;
  *handler = read_be(vector, 4);
  if (!*handler || (*handler & 1))
    return SH2_FRAME_ERROR;
  write_be(sr, 4, f->sr);
  write_be(pc, 4, f->pc);
  return SH2_OK;
}

static void restart(sat_chip *c, int start) {
  c->held = !start;
  c->capture = 0;
  c->ready = c->board->now;
  c->cpu = (sh2_state){
      .ctx = c, .frame = frame, .read_pair = pair, .bus = sat_bus, .matches = matches,
      .pc = c->boot.entry, .image = c->boot.image, .vbr = c->boot.vbr,
      .r = {[3] = c->boot.request, [4] = c->boot.reply,
            [5] = c->boot.notify, [15] = c->boot.stack_top}};
}

void sat_slave(sat_machine *m, int start) {
  restart(&m->chip[SAT_SLAVE], start);
}

sh2_stop sat_init(sat_machine *m, const sat_vector v[2], unsigned hz) {
  if (!m || !v || hz != SAT_HZ)
    return SH2_BAD_INPUT;
  for (unsigned i = 0; i < 2; ++i) {
    if (!v[i].image || !v[i].entry || (v[i].entry & 1) ||
        v[i].stack_top != SAT_HIGH + SAT_SIZE - i * 4096 ||
        v[i].vbr != SAT_LOW + i * 1024)
      return SH2_BAD_INPUT;
  }
  memset(m, 0, sizeof(*m));
  m->sound_held = 1;
  sat_dma_reset(m);
  for (unsigned i = 0; i < 2; ++i) {
    sat_chip *c = &m->chip[i];
    c->board = m;
    c->id = i;
    c->boot = v[i];
    restart(c, i == SAT_MASTER);
  }
  return SH2_OK;
}

void sat_dma_reset(sat_machine *m) {
  memset(&m->dma, 0, sizeof m->dma);
  m->dma.masked = 1;
}

// Only the contiguous, aligned A-bus -> high work RAM direct-mode path.
sh2_stop sat_dma_start(sat_machine *m, uint32_t src, uint32_t dst, uint32_t length) {
  if (m->dma.remaining || m->dma.finishing || m->dma.pending ||
      !length || ((src | dst | length) & 3) || length > sizeof m->cartridge ||
      src - SAT_ABUS > sizeof m->cartridge - length || dst - SAT_HIGH > SAT_SIZE - length)
    return SH2_BAD_INPUT;
  if (UINT64_MAX - m->now < length / 4 + 1)
    return SH2_CYCLE_OVERFLOW;
  m->dma.src = src;
  m->dma.dst = dst;
  m->dma.remaining = length;
  m->dma.due = m->now + 1;
  return SH2_OK;
}

static void dma_edge(sat_machine *m) {
  m->now = m->dma.due;
  if (m->dma.finishing) {
    m->dma.finishing = 0;
    m->dma.pending = 1;
    return;
  }
  uint32_t value = read_be(m->cartridge + (m->dma.src - SAT_ABUS), 4);
  write_be(ram(m, m->dma.dst, 4), 4, value);
  if (m->trace) {
    m->trace(m->observer, m->now, SAT_DMA, m->dma.src, 4, 0, value);
    m->trace(m->observer, m->now, SAT_DMA, m->dma.dst, 4, 1, value);
  }
  m->dma.src += 4;
  m->dma.dst += 4;
  m->dma.remaining -= 4;
  m->dma.finishing = !m->dma.remaining;
  ++m->dma.due;
}

// A sleeping chip participates only when a level can wake it. Keep device
// latches separate from the CPU's single sampled input until arbitration.
static void inputs(sat_chip *c) {
  int dma = c->id == SAT_MASTER && c->board->dma.pending && !c->board->dma.masked;
  c->cpu.irq_level = c->capture ? 8 : dma ? 5 : 0;
  c->cpu.irq_vector = c->capture ? SAT_CAPTURE : dma ? SAT_DMA_END : 0;
}

sh2_stop sat_run(sat_machine *m, uint64_t budget) {
  while (budget--) {
    sat_chip *next = NULL;
    uint64_t when = 0;
    for (unsigned i = 0; i < 2; ++i) {
      sat_chip *c = &m->chip[i];
      if (c->held)
        continue;
      inputs(c);
      if (c->cpu.sleeping && c->cpu.irq_level <= ((c->cpu.sr >> 4) & 15u))
        continue;
      uint64_t time = c->ready > m->now ? c->ready : m->now;
      if (!next || time < when) {
        next = c;
        when = time;
      }
    }
    int transfer = m->dma.remaining || m->dma.finishing;
    if (m->command && (!next || m->command_due <= when) &&
        (!transfer || m->command_due <= m->dma.due)) {
      if (m->unknown_control_delay)
        return SH2_TIMING_UNAVAILABLE;
      m->now = m->command_due;
      sat_slave(m, m->command == SAT_SSHON);
      m->command = 0;
      ++m->completed;
      continue;
    }
    if (transfer && (!next || m->dma.due <= when)) {
      dma_edge(m);
      continue;
    }
    if (!next)
      return SH2_SLEEPING;
    if (next->unknown_wait || (next->cpu.sleeping && m->unknown_wake_delay))
      return SH2_TIMING_UNAVAILABLE;
    if (next->unknown_visibility)
      return SH2_CHANGED;
    // Reserve room for the largest admitted boundary before any callback.
    sh2_state *s = &next->cpu;
    if (UINT64_MAX - when < 10ull + s->wait_states)
      return SH2_CYCLE_OVERFLOW;
    m->now = when;
    uint64_t before = s->cycles;
    sh2_stop status = sh2_run(s, 1);
    if (status != SH2_BUDGET && status != SH2_SLEEPING && status != SH2_EVENT)
      return status;
    next->ready = when + (s->cycles - before);
    if (status == SH2_EVENT) {
      if (s->irq_vector == SAT_DMA_END) {
        m->dma.pending = 0;
        ++m->dma.acknowledgements;
      } else {
        next->capture = 0;
        ++next->acknowledgements;
      }
      inputs(next);
    }
  }
  return SH2_BUDGET;
}
