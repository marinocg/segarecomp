// One SH-2 of the 32X: its bus, its cache (H section 8), its DMA controller, and how it runs.
#include "machine.h"

static uint8_t nothing[16]; // behind the cartridge's end, and the boot ROM this machine has not

// Ordinary memory at a 29-bit address, or zero. `line` bytes from it may be used.
static uint8_t *memory(s32x_machine *m, uint32_t a) {
  const unsigned area = a >> 25;
  if (area == 3)
    return m->sdram + (a & (S32X_SDRAM - 1));
  if (area == 1) {
    const uint32_t at = a & (S32X_MAX_ROM - 1);
    return at < m->rom_size ? (uint8_t *)(uintptr_t)(m->rom + at) : nothing + (a & 15);
  }
  if (area == 2)
    return m->frame[m->select ^ 1] + (a & (S32X_FRAME - 1));
  return 0;
}

// What an access holds the processor for, beyond the cycle it issues in (X, bus timing). Lines of
// SDRAM come in one burst; the cartridge and the frame buffer are 16 bits wide.
static unsigned cost(uint32_t a, unsigned width, int write) {
  switch (a >> 25) {
  case 3: return write ? 2 : 11;
  case 2: return write ? (width == 4 ? 4 : 2) : (width == 4 ? 12 : 6);
  case 1: return width == 4 ? 12 : 6;
  }
  return (a & 0x1ff00) == 0x4000 ? 1 : 5;
}

static int adapter(s32x_cpu *c, uint32_t a, unsigned width, int write, uint32_t *v) {
  s32x_machine *m = c->m;
  const uint32_t at = a & 0x3ff;
  const uint64_t master = s32x_time(c) * 7u / 3u;
  if ((a >> 10) != 0x4000 >> 10)
    return 0;
  if (width == 4) {
    uint32_t high = *v >> 16, low = *v & 0xffffu;
    (void)adapter(c, a, 2, write, &high);
    (void)adapter(c, a + 2, 2, write, &low);
    if (!write)
      *v = high << 16 | low;
    return 1;
  }
  if (at < 0x100) {
    if (write)
      s32x_sub_register_write(c, at, width, *v);
    else {
      const uint16_t r = s32x_sub_register(c, at & ~1u);
      *v = width == 2 ? r : at & 1 ? r & 0xffu : (uint32_t)r >> 8;
    }
  } else if (at < 0x200) {
    // Only the side the FM bit names reaches the video part.
    if (write) {
      if (m->regs[0] & 0x8000)
        s32x_video_write(m, at & 15, width, *v, master);
    } else {
      const uint16_t r = s32x_video_register(m, at & 14, master);
      *v = width == 2 ? r : at & 1 ? r & 0xffu : (uint32_t)r >> 8;
    }
  } else {
    uint16_t *p = &m->palette[(at & 0x1ff) >> 1];
    if (!write)
      *v = width == 2 ? *p : at & 1 ? *p & 0xffu : (uint32_t)*p >> 8;
    else if (m->regs[0] & 0x8000)
      *p = (uint16_t)(width == 2 ? *v : at & 1 ? (*p & 0xff00u) | *v : (*p & 0xffu) | *v << 8);
  }
  return 1;
}

int s32x_bus(s32x_cpu *c, uint32_t a, unsigned width, int write, uint32_t *v) {
  s32x_machine *m = c->m;
  a &= 0x1fffffffu;
  uint8_t *p = memory(m, a);
  c->wait += cost(a, width, write);
  if (!p) {
    if (a >= 0x4000)
      return adapter(c, a, width, write, v);
    if (!write)
      *v = 0;
    return 1;
  }
  if (!write)
    *v = s32x_be(p, width);
  else if (a >> 25 == 3)
    s32x_put(p, width, *v);
  else if (a >> 25 == 2 && (m->regs[0] & 0x8000))
    s32x_frame_write(m, a & 0x3ffff, width, *v);
  return 1;
}

static uint8_t *cache_line(s32x_cpu *c, uint32_t a, int fetch) {
  sh2_cache *k = &c->cache;
  const unsigned set = (a >> 4) & 63;
  int way = sh2_way(k, a);
  if (way < 0) {
    if (k->ccr & (fetch ? 2 : 4))
      return 0;
    uint8_t *p = memory(c->m, a & 0x1ffffff0u);
    if (!p)
      return 0;
    const unsigned lru = k->lru[set];
    way = (lru & 1) ? 2 : 3;
    if (!(k->ccr & 8)) {
      if ((lru & 0x38) == 0x38)
        way = 0;
      else if ((lru & 0x26) == 6)
        way = 1;
      else if ((lru & 0x15) == 1)
        way = 2;
      else
        way = 3;
    }
    memcpy(k->bytes + way * 1024 + set * 16, p, 16);
    k->tags[way][set] = (a & 0x1ffffc00u) | 4;
    c->wait += (a >> 25) == 3 ? 11 : 4 * cost(a & 0x1fffffffu, 4, 0);
  }
  sh2_touch(k, a, way);
  return k->bytes + (unsigned)way * 1024u + (a & 1023u);
}

static int access(s32x_cpu *c, uint32_t a, unsigned width, int write, uint32_t *v) {
  sh2_cache *k = &c->cache;
  if (a < 0x20000000u) {
    if (k->ccr & 1) {
      if (!write) {
        const uint8_t *p = cache_line(c, a, 0);
        if (p) {
          *v = s32x_be(p, width);
          return 1;
        }
      } else {
        const int way = sh2_way(k, a);
        if (way >= 0) {
          s32x_put(k->bytes + (unsigned)way * 1024u + (a & 1023u), width, *v);
          sh2_touch(k, a, way);
        }
      }
    }
    return s32x_bus(c, a, width, write, v);
  }
  if (a < 0x40000000u)
    return s32x_bus(c, a, width, write, v);
  const unsigned set = (a >> 4) & 63;
  switch (a >> 29) {
  case 2: // purge the line, whatever the width
    if (write) {
      for (unsigned i = 0; i < 4; ++i)
        if ((k->tags[i][set] & ~4u) == (a & 0x1ffffc00u))
          k->tags[i][set] &= ~4u;
    } else
      *v = 0;
    return 1;
  case 3: {
    uint32_t *tag = &k->tags[k->ccr >> 6][set];
    if (write)
      *tag = a & 0x1ffffc04u, k->lru[set] = (uint8_t)((*v >> 4) & 63);
    else
      *v = *tag | (uint32_t)k->lru[set] << 4;
    return 1;
  }
  case 4:
  case 6: {
    uint8_t *p = k->bytes + (a & 4095);
    write ? s32x_put(p, width, *v) : (void)(*v = s32x_be(p, width));
    return 1;
  }
  case 7:
    if (a >= 0xfffffe00u) {
      const int ok = s32x_chip_access(c, a, width, write, v);
      if (write && ok) {
        s32x_cpu_yield(c); // a timer, a priority or a transfer may have changed
        if ((a & 0x1e0) == 0x180 || (a & 0x1ff) == 0x1b0 || (a & 0x1fc) == 0x1b0)
          s32x_dreq(c->m, 2u + (unsigned)c->id);
      }
      return ok;
    }
    if (a >= 0xffff8000u && a < 0xffffc000u) { // the SDRAM's mode, set once by the boot ROM
      if (!write)
        *v = 0;
      return 1;
    }
  }
  return 0;
}

static sh2_stop bus(void *ctx, uint32_t a, unsigned width, int write, uint32_t *v) {
  s32x_cpu *c = ctx;
  if (access(c, a, width, write, v))
    return SH2_OK;
  // Nothing answers there. A load gives zero, a store is lost, and the machine counts it.
  s32x_ignore(c->m, a);
  if (!write)
    *v = 0;
  return SH2_OK;
}

static int matches(void *ctx, uint32_t image, uint32_t pc, uint16_t word) {
  s32x_cpu *c = ctx;
  const uint8_t *p = 0;
  (void)image;
  if (pc < 0x20000000u && (c->cache.ccr & 1))
    p = cache_line(c, pc, 1);
  if (!p) {
    if (pc < 0x40000000u)
      p = memory(c->m, pc & 0x1fffffffu);
    else if (pc >> 29 == 6)
      p = c->cache.bytes + (pc & 4095);
  }
  return p && (uint16_t)(p[0] << 8 | p[1]) == word;
}

static sh2_stop pair(void *ctx, uint32_t first, uint32_t second, unsigned width, uint32_t *a,
                     uint32_t *b) {
  (void)bus(ctx, first, width, 0, a);
  return bus(ctx, second, width, 0, b);
}

static sh2_stop update(void *ctx, uint32_t a, uint8_t keep, uint8_t flip, int locked, uint8_t *old) {
  s32x_cpu *c = ctx;
  uint32_t v = 0;
  if (locked && a < 0x20000000u) { // TAS.B reads past the cache
    if (!s32x_bus(c, a, 1, 0, &v))
      return SH2_BUS_ERROR;
  } else
    (void)bus(c, a, 1, 0, &v);
  *old = (uint8_t)v;
  v = (v & keep) ^ flip;
  return bus(c, a, 1, 1, &v);
}

static sh2_stop frame(void *ctx, const sh2_frame *f, uint32_t *handler) {
  uint32_t sr = f->sr, pc = f->pc;
  (void)bus(ctx, f->sr_address, 4, 1, &sr);
  (void)bus(ctx, f->pc_address, 4, 1, &pc);
  return bus(ctx, f->vector_address, 4, 0, handler);
}

void s32x_cpu_connect(s32x_cpu *c, s32x_machine *m) {
  c->m = m, c->span = 0;
  c->cpu.ctx = c;
  c->cpu.bus = bus, c->cpu.matches = matches, c->cpu.update_byte = update;
  c->cpu.read_pair = pair, c->cpu.frame = frame;
}

void s32x_cpu_reset(s32x_cpu *c) {
  s32x_machine *m = c->m;
  const int id = c->id;
  const uint64_t waited = s32x_time(c);
  memset(c, 0, sizeof *c);
  s32x_cpu_connect(c, m);
  c->id = id, c->waited = waited;
  c->cpu.sr = 0xf0;
  c->tier = 1, c->tocr = 0xe0, c->ocra = c->ocrb = 0xffff;
  c->frt_at = c->wdt_at = waited;
  c->sci[1] = c->sci[3] = 0xff;
}

void s32x_cpu_start(s32x_cpu *c, uint32_t pc, uint32_t sp, uint32_t vbr) {
  s32x_cpu_reset(c);
  c->cpu.pc = pc, c->cpu.r[15] = sp, c->cpu.vbr = vbr;
  c->cpu.gbr = 0x20004000u;
  c->cache.ccr = 1;
  c->running = 1;
}

void s32x_cpu_yield(s32x_cpu *c) {
  if (c->span)
    c->span->until = 0;
}

// ---- DMA (H section 9). A transfer that needs no request is done at once; the processor is held
// for the bus cycles it takes, which is exact for burst mode and the average for cycle stealing.
static int unit(s32x_cpu *c, s32x_dma *d) {
  static const int8_t step[] = {0, 1, -1, 0};
  const unsigned size = (d->chcr >> 10) & 3, width = size == 3 ? 4 : 1u << size;
  const unsigned repeat = size == 3 ? 4 : 1;
  for (unsigned i = 0; i < repeat; ++i) {
    uint32_t v = 0;
    const uint32_t from = d->sar & ~(width - 1u), to = d->dar & ~(width - 1u);
    if (!s32x_bus(c, from, width, 0, &v) || !s32x_bus(c, to, width, 1, &v)) {
      s32x_ignore(c->m, from);
      c->dmaor |= 4;
      return 0;
    }
    // A 16-byte unit always reads upwards.
    d->sar += (uint32_t)((size == 3 ? 1 : step[(d->chcr >> 12) & 3]) * (int)width);
    d->dar += (uint32_t)(step[(d->chcr >> 14) & 3] * (int)width);
  }
  d->tcr = (d->tcr - repeat) & 0xffffff;
  if (!d->tcr) {
    d->chcr |= 2;
    s32x_cpu_yield(c);
  }
  return 1;
}

static int ready(const s32x_cpu *c, unsigned channel, int automatic) {
  const s32x_dma *d = &c->dma[channel];
  return (d->chcr & 3) == 1 && (c->dmaor & 7) == 1 && ((d->chcr & 0x200) != 0) == (automatic != 0);
}

// Requests from outside: channel 0 is asked by the 68000's FIFO, channel 1 by the PWM timer.
// 2 and 3 look at what a processor itself has just started.
void s32x_dreq(s32x_machine *m, unsigned which) {
  if (which < 2) {
    for (unsigned i = 0; i < 2; ++i)
      if (ready(&m->cpu[i], which, 0))
        (void)unit(&m->cpu[i], &m->cpu[i].dma[which]);
    return;
  }
  s32x_cpu *c = &m->cpu[which - 2];
  for (unsigned i = 0; i < 2; ++i)
    while (ready(c, i, 1))
      if (!unit(c, &c->dma[i]))
        return;
  s32x_fifo_drain(m);
}

void s32x_fifo_drain(s32x_machine *m) {
  for (unsigned i = 0; i < 2; ++i)
    while (m->fifo_count && ready(&m->cpu[i], 0, 0))
      if (!unit(&m->cpu[i], &m->cpu[i].dma[0]))
        return;
}

// ---- Which compiled code lies at the PC ----
static int admitted(const s32x_code *k, uint32_t at) {
  return !(at & 1) && at < k->size && (k->admitted[at / 64] >> (at / 2 % 32) & 1);
}

static const uint8_t *code_at(s32x_cpu *c, uint32_t pc) {
  if (pc >> 29 == 6)
    return c->cache.bytes + (pc & 4095);
  if (pc >= 0x40000000u)
    return 0;
  if (pc < 0x20000000u && (c->cache.ccr & 1)) {
    const int way = sh2_way(&c->cache, pc);
    if (way >= 0)
      return c->cache.bytes + (unsigned)way * 1024u + (pc & 1023u);
  }
  return memory(c->m, pc & 0x1fffffffu);
}

static const s32x_code *code_of(const s32x_program *p, uint32_t image) {
  for (unsigned i = 0; i < p->code_count; ++i)
    if (p->code[i].id == image)
      return &p->code[i];
  return 0;
}

static unsigned same(s32x_cpu *c, const s32x_code *k, uint32_t base, uint32_t pc, unsigned most) {
  unsigned n = 0;
  for (uint32_t at = pc - base; n < most && admitted(k, at); ++n, at += 2, pc += 2) {
    const uint8_t *p = code_at(c, pc);
    if (!p || (uint16_t)(p[0] << 8 | p[1]) != k->words[at / 2])
      break;
  }
  return n;
}

// Every word is compared before it runs, so a wrong choice among equal copies cannot do anything
// but look again. The longest run from the PC is taken, and of equal ones the first.
static int bind(s32x_cpu *c) {
  const s32x_program *p = c->m->program;
  const uint32_t pc = c->cpu.pc;
  s32x_binding best = {0, 0};
  unsigned most = 0;
  for (unsigned i = 0; i < c->bindings; ++i) {
    const s32x_code *k = code_of(p, c->bound[i].image);
    const unsigned n = same(c, k, c->bound[i].base, pc, 8);
    if (n > most)
      most = n, best = c->bound[i];
  }
  if (!most && pc < 0x40000000u && ((pc & 0x1fffffffu) >> 25) == 1) // in place
    for (unsigned i = 0; i < p->code_count; ++i) {
      const s32x_code *k = &p->code[i];
      if (k->rom == UINT32_MAX)
        continue;
      const unsigned n = same(c, k, (pc & 0x3e000000u) + k->rom, pc, 64);
      if (n > most)
        most = n, best = (s32x_binding){k->id, (pc & 0x3e000000u) + k->rom};
    }
  if (!most) { // a copy
    const uint8_t *live = code_at(c, pc);
    for (unsigned i = 0; live && i < p->code_count; ++i) {
      const s32x_code *k = &p->code[i];
      const uint16_t first = (uint16_t)(live[0] << 8 | live[1]);
      for (uint32_t at = pc & 2; at < k->size; at += 4) { // literals keep their alignment
        if (k->words[at / 2] != first || !admitted(k, at))
          continue;
        const unsigned n = same(c, k, pc - at, pc, 64);
        if (n > most)
          most = n, best = (s32x_binding){k->id, pc - at};
      }
    }
  }
  if (!most)
    return 0;
  unsigned i = 0;
  while (i < c->bindings && (c->bound[i].image != best.image || c->bound[i].base != best.base))
    ++i;
  if (i == c->bindings) {
    if (c->bindings < S32X_BINDINGS)
      ++c->bindings;
    else
      --i;
  }
  for (; i; --i)
    c->bound[i] = c->bound[i - 1];
  c->bound[0] = best;
  c->cpu.image = best.image, c->cpu.dynamic_base = best.base;
  if (c->cpu.pending)
    c->cpu.slot_image = best.image;
  if (c->m->on_bind)
    c->m->on_bind(c->m->watch_context, c->m, c->id, pc, best.image, best.base);
  return 1;
}

void s32x_cpu_run(s32x_cpu *c, uint64_t until) {
  sh2_state *s = &c->cpu;
  s32x_machine *m = c->m;
  uint32_t refused = 1; // the PC the last binding refused at
  while (c->running && !m->end && s32x_time(c) < until) {
    const uint64_t now = s32x_time(c);
    const uint64_t next = s32x_chip_timers(c, now);
    const uint64_t limit = next < until ? next : until;
    unsigned vector = 0;
    const unsigned level = s32x_chip_level(c, &vector), mask = (s->sr >> 4) & 15;
    s->irq_level = level, s->irq_vector = vector;
    sh2_stop status;
    if (level > mask && !s->pending && !s->inhibit) {
      status = sh2_run(s, 1);
      c->waited += c->wait, c->wait = 0;
      if (status != SH2_EVENT) {
        s32x_stop(m, S32X_SUB_FORM, (unsigned)c->id, s->pc, s->r[15], (uint32_t)status);
        return;
      }
      continue;
    }
    if (s->sleeping) {
      c->waited += limit > now ? limit - now : 1;
      continue;
    }
    sh2_span span = {.until = s->cycles + (limit > now ? limit - now : 1),
                     .hard = UINT64_MAX,
                     .stop = {1, 1},
                     .wait = &c->wait,
                     .cache = &c->cache,
                     .single = level > 0,
                     .turns = UINT32_MAX};
    if (level > mask) // one instruction that no interrupt may follow
      span.until = s->cycles + 1, span.single = 1;
    c->span = &span;
    status = sh2_burst(s, &span);
    c->span = 0;
    c->waited += span.waited + c->wait;
    c->wait = 0;
    switch (status) {
    case SH2_BUDGET:
    case SH2_EVENT:
    case SH2_SLEEPING:
      refused = 1;
      break;
    case SH2_MISSING:
    case SH2_MISSING_SLOT:
    case SH2_CHANGED:
      if (s->pc == refused || !bind(c)) {
        s32x_stop(m, S32X_SUB_MISSING, (unsigned)c->id, s->pc, s->pr, (uint32_t)status);
        return;
      }
      refused = s->pc;
      break;
    default:
      s32x_stop(m, S32X_SUB_FORM, (unsigned)c->id, s->pc, s->r[15], (uint32_t)status);
      return;
    }
  }
}
