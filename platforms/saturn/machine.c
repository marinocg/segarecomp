#include "cd.h"
#include "internal.h"
#include "video.h"
#include <string.h>

uint8_t *sat_ram(sat_machine *m, uint32_t address, unsigned width) {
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

static uint32_t physical(uint32_t a) { return a >> 29 == 1 ? a & 0x1fffffffu : a; }

const uint8_t *sat_source(sat_machine *m, uint32_t a, unsigned w) {
  if ((w != 1 && w != 2 && w != 4) || (a & (w - 1)))
    return NULL;
  if (m->rom && a <= SAT_ROM_SIZE - w)
    return m->rom + a;
  if (a - SAT_ABUS <= sizeof m->cartridge - w)
    return m->cartridge + (a - SAT_ABUS);
  return sat_ram(m, a, w);
}

static unsigned bank(uint32_t address) { return physical(address) >= SAT_HIGH; }

// Include cache-through aliases when checking external RAM reservations.
static int occupied(sat_machine *m, uint32_t address) {
  return sat_ram(m, physical(address), 1) && m->busy_until[bank(address)] > m->now;
}

sh2_stop sat_plan(sat_chip *c, sat_access kind, uint32_t address, unsigned width,
                  uint32_t occupancy) {
  if (c->held || c->request.occupancy || !occupancy ||
      !sat_ram(c->board, physical(address), width) ||
      (kind != SAT_READ && kind != SAT_WRITE && kind != SAT_FETCH) ||
      (kind == SAT_FETCH && (width != 2 || address != c->cpu.pc)))
    return SH2_BAD_INPUT;
  uint64_t start = c->board->now > c->ready ? c->board->now : c->ready;
  c->request = (sat_request){c->cpu.image, c->cpu.pc, address, width, occupancy, kind, start};
  return SH2_OK;
}

uint32_t sat_read_be(const uint8_t *bytes, unsigned width) {
  uint32_t value = 0;
  for (unsigned i = 0; i < width; ++i)
    value = value << 8 | bytes[i];
  return value;
}

void sat_write_be(uint8_t *bytes, unsigned width, uint32_t value) {
  while (width) {
    bytes[--width] = (uint8_t)value;
    value >>= 8;
  }
}

sh2_stop sat_fill(sat_chip *c) {
  if (c->held || c->unknown_visibility || c->line_valid || (c->io.cache.ccr & 1))
    return SH2_CHANGED;
  memcpy(c->line, c->board->high, sizeof c->line);
  c->line_valid = c->line_enabled = 1;
  return SH2_OK;
}

void sat_purge(sat_chip *c) {
  c->line_valid = 0;
  memset(c->io.cache.lru, 0, sizeof c->io.cache.lru);
  for (unsigned i = 0; i < 4; i++)
    for (unsigned j = 0; j < 64; j++)
      c->io.cache.tags[i][j] &= ~4u;
}

sh2_stop sat_bus(void *ctx, uint32_t address, unsigned width, int write, uint32_t *value) {
  sat_chip *c = ctx;
  sat_machine *m = c->board;
  if (c->held || !value || (width != 1 && width != 2 && width != 4) || (address & (width - 1)))
    return SH2_BUS_ERROR;
  // Direct diagnostic reads outside scheduled execution are observations.
  // An unplanned CPU access cannot silently borrow a reserved RAM bank.
  if (c->attempt && occupied(m, address)) {
    c->attempt->collision = 1;
    return SH2_BUS_ERROR;
  }
  if (c->attempt && c->attempt->planned) {
    const sat_request *r = &c->request;
    if (r->address != address || r->width != width || c->attempt->accessed ||
        r->kind != (write ? SAT_WRITE : SAT_READ)) {
      c->attempt->collision = 1;
      return SH2_BUS_ERROR;
    }
    c->attempt->accessed = 1;
  }
  uint32_t original = address;
  address = physical(original);
  if (address == physical(SAT_COMREG) || address == physical(SAT_TO_SLAVE) ||
      address == physical(SAT_TO_MASTER))
    address |= 0x20000000u;
  uint8_t *bytes = sat_ram(m, address, width);
  const uint8_t *source = sat_source(m, address, width);
  if (address == 0xfffffe92u || address >> 29 == 2 || address >> 29 == 3 || address >> 29 == 6) {
    sh2_stop result = sat_array(c, address, width, write, value);
    if (result != SH2_OK)
      return result;
  } else if (address == 0xffff8848u || address == 0xffff8888u || address == 0xffff88c8u) {
    // H 7.5, 32-bit SDRAM. Address pins carry the mode, data is ignored.
    if (!write || width != 2 || !(c->io.bcr1 & 1) || !(c->io.mcr & 0x40))
      return SH2_BUS_ERROR;
    c->io.sdram_mode = (uint16_t)(address - 0xffff8000u);
  } else if (address >= 0xfffffe00u) {
    sh2_stop result = sat_register(c, address & 511, width, write, value);
    if (result != SH2_OK)
      return result;
  } else if (address - SAT_BACKUP < 2 * SAT_BACKUP_SIZE) {
    if (width != 1 || !(address & 1))
      return SH2_BUS_ERROR;
    uint8_t *lane = &m->backup[(address - SAT_BACKUP) / 2];
    if (write)
      *lane = (uint8_t)*value;
    else
      *value = *lane;
  } else if ((address & 0x1fffffffu) - 0x100000u < 128 && address < 0x40000000u) {
    if (width != 1 || c->id != SAT_MASTER)
      return SH2_BUS_ERROR;
    sh2_stop result = sat_smpc(m, address & 127, write, value);
    if (result != SH2_OK)
      return result;
  } else if (address == SAT_TO_SLAVE || address == SAT_TO_MASTER) {
    unsigned target = address == SAT_TO_SLAVE ? SAT_SLAVE : SAT_MASTER;
    sat_chip *peer = &m->chip[target];
    if (!write || width != 2 || target == c->id || peer->held)
      return SH2_BUS_ERROR;
    if (!peer->capture) {
      if (UINT64_MAX - m->now < m->capture_ticks)
        return SH2_BUS_ERROR;
      peer->capture_due = m->now + m->capture_ticks;
      peer->capture = 1;
      ++peer->captures;
    }
  } else if (address - SAT_SCU < 0x100) {
    if (c->id != SAT_MASTER)
      return SH2_BUS_ERROR;
    sh2_stop result = sat_scu(m, address - SAT_SCU, width, write, value);
    if (result != SH2_OK)
      return result;
  } else if (m->cd && (address == SAT_CD_DATA || (address >= SAT_HIRQ && address <= SAT_CR1 + 12))) {
    if (write && m->dma.from_cd && (m->dma.remaining || m->dma.finishing))
      return SH2_BUS_ERROR;
    int commit = write && address == SAT_CR1 + 12 && m->cd->latency;
    if (commit && UINT64_MAX - m->now < m->cd->latency)
      return SH2_CYCLE_OVERFLOW;
    sh2_stop result = sat_cd_bus(m->cd, address, width, write, value);
    if (result != SH2_OK)
      return result;
    if (commit) {
      m->cd->due = m->now + m->cd->latency;
      m->cd->response = m->cd->hirq;
      m->cd->hirq = 0;
    }
  } else if (m->video && address >= SAT_V1 && address < SAT_TVMD + 256) {
    sh2_stop result = sat_video_bus(m->video, m->now, address, width, write, value);
    if (result != SH2_OK)
      return result;
  } else if (!source || (write && !bytes))
    return SH2_BUS_ERROR;
  else if (c->line_valid && original - SAT_HIGH < sizeof c->line) {
    if (write || c->unknown_visibility)
      return SH2_BUS_ERROR;
    *value = sat_read_be(c->line + (original - SAT_HIGH), width);
  } else if (write) {
    uint8_t *hit = sat_hit(c, original, 1);
    if (hit)
      sat_write_be(hit, width, *value);
    sat_write_be(bytes, width, *value);
  } else
    *value = sat_read_be(sat_cached(c, original, source, 0), width);
  if (original < 0x40000000u)
    sat_data_cycle(c, original, width, write, *value);
  if (m->trace)
    m->trace(m->observer, m->now, c->id, original, width, write, *value & sh2_mask(width));
  return SH2_OK;
}

static int matches(void *ctx, uint32_t image, uint32_t pc, uint16_t word) {
  sat_chip *c = ctx;
  const sat_cd *cd = c->board->cd;
  if (cd && image != c->board->resident && !(c->board->rom && image == c->board->firmware_image) &&
      (cd->active[c->id] != cd->complete || !sat_visible(c, cd->complete) ||
       image != cd->complete->image))
    return 0;
  if (c->held || c->unknown_visibility || image != c->cpu.image)
    return 0;
  if (c->attempt && occupied(c->board, pc)) {
    c->attempt->collision = 1;
    return 0;
  }
  const uint8_t *bytes = sat_source(c->board, physical(pc), 2);
  if (!bytes)
    return 0;
  const uint8_t *hit = sat_peek(c, pc);
  if (hit)
    bytes = hit;
  if (c->line_valid && pc - SAT_HIGH < sizeof c->line)
    bytes = c->line + (pc - SAT_HIGH);
  if (sat_read_be(bytes, 2) != word)
    return 0;
  if (!c->line_valid)
    (void)sat_cached(c, pc, sat_source(c->board, physical(pc), 2), 1);
  return 1;
}

static sh2_stop pair(void *ctx, uint32_t first, uint32_t second, unsigned width, uint32_t *a,
                     uint32_t *b) {
  sat_chip *c = ctx;
  if (c->held || c->unknown_visibility || (c->attempt && c->attempt->planned) ||
      (c->line_valid && (first - SAT_HIGH < sizeof c->line || second - SAT_HIGH < sizeof c->line)))
    return SH2_PAIR_UNAVAILABLE;
  sat_machine *m = c->board;
  if (occupied(m, first) || occupied(m, second))
    return SH2_PAIR_UNAVAILABLE;
  const uint8_t *x = sat_source(m, physical(first), width),
                *y = sat_source(m, physical(second), width);
  if (!x || !y)
    return SH2_PAIR_UNAVAILABLE;
  x = sat_cached(c, first, x, 0);
  *a = sat_read_be(x, width);
  y = sat_cached(c, second, y, 0);
  *b = sat_read_be(y, width);
  if (m->trace) {
    m->trace(m->observer, m->now, c->id, first, width, 0, *a);
    m->trace(m->observer, m->now, c->id, second, width, 0, *b);
  }
  return SH2_OK;
}

// No other master can issue between the read and write on this scheduler.
// Exclude devices, legacy replay snapshots and single-access contention plans before
// observing the old byte. TAS and GBR updates share this transaction.
static sh2_stop update(void *ctx, uint32_t address, uint8_t keep, uint8_t flip, int locked,
                       uint8_t *old) {
  sat_chip *c = ctx;
  sat_machine *m = c->board;
  uint8_t *p = sat_ram(m, physical(address), 1);
  uint8_t *hit = sat_hit(c, address, 0);
  (void)locked;
  if (!p || c->held || (c->attempt && c->attempt->planned) || c->unknown_visibility ||
      (c->line_valid && address - SAT_HIGH < sizeof c->line) ||
      m->busy_until[bank(address)] > m->now)
    return SH2_UPDATE_UNAVAILABLE;
  *old = hit ? *hit : *p;
  *p = (uint8_t)((*old & keep) ^ flip);
  if (hit)
    *hit = *p;
  if (m->trace) {
    m->trace(m->observer, m->now, c->id, address, 1, 0, *old);
    m->trace(m->observer, m->now, c->id, address, 1, 1, *p);
  }
  return SH2_OK;
}

static sh2_stop frame(void *ctx, const sh2_frame *f, uint32_t *handler) {
  sat_chip *c = ctx;
  sat_machine *m = c->board;
  uint32_t top = c->boot.stack_top;
  uint8_t *sr = sat_ram(m, f->sr_address, 4), *pc = sat_ram(m, f->pc_address, 4);
  const uint8_t *vector = sat_source(m, physical(f->vector_address), 4);
  if (c->held || c->unknown_visibility || occupied(m, f->sr_address) ||
      occupied(m, f->pc_address) || occupied(m, f->vector_address) ||
      (c->attempt && c->attempt->planned) || !sr || !pc || !vector ||
      f->pc_address < top - 4096 || f->sr_address >= top ||
      f->vector_address - c->cpu.vbr >= 1024 ||
      (c->line_valid && f->vector_address - SAT_HIGH < sizeof c->line))
    return SH2_FRAME_ERROR;
  uint8_t *sr_hit = sat_hit(c, f->sr_address, 0), *pc_hit = sat_hit(c, f->pc_address, 0);
  const uint8_t *hit = sat_hit(c, f->vector_address, 0);
  if (hit && vector != sr && vector != pc)
    vector = hit;
  // The staged PC and SR writes precede the vector read.
  *handler = vector == pc ? f->pc : vector == sr ? f->sr : sat_read_be(vector, 4);
  if (!*handler || (*handler & 1))
    return SH2_FRAME_ERROR;
  if (sr_hit)
    sat_write_be(sr_hit, 4, f->sr);
  if (pc_hit)
    sat_write_be(pc_hit, 4, f->pc);
  sat_write_be(sr, 4, f->sr);
  sat_write_be(pc, 4, f->pc);
  if (m->trace) {
    m->trace(m->observer, m->now, c->id, f->sr_address, 4, 1, f->sr);
    m->trace(m->observer, m->now, c->id, f->pc_address, 4, 1, f->pc);
    m->trace(m->observer, m->now, c->id, f->vector_address, 4, 0, *handler);
  }
  return SH2_OK;
}

static void restart(sat_chip *c, int start) {
  if (c->board->cd)
    c->board->cd->active[c->id] = NULL;
  c->request = (sat_request){0};
  c->fetch_wait = c->data_wait = 0;
  c->line_valid = c->line_enabled = 0;
  sat_chip_reset(c);
  c->held = !start;
  c->capture_due = c->wake_due = 0;
  c->waking = c->standby = 0;
  c->capture = 0;
  c->ready = c->board->now;
  c->cpu = (sh2_state){.ctx = c,
                       .frame = frame,
                       .update_byte = update,
                       .read_pair = pair,
                       .bus = sat_bus,
                       .matches = matches,
                       .pc = c->boot.entry,
                       .image = c->boot.image,
                       .vbr = c->boot.vbr,
                       .r = {[3] = c->boot.request,
                             [4] = c->boot.reply,
                             [5] = c->boot.notify,
                             [15] = c->boot.stack_top}};
}

void sat_slave(sat_machine *m, int start) {
  sat_chip *slave = &m->chip[SAT_SLAVE];
  restart(slave, start);
  if (start && m->firmware_image)
    slave->cpu.reset = SH2_POWER_ON;
}

sh2_stop sat_init(sat_machine *m, const sat_vector v[2], unsigned hz) {
  if (!m || !v || hz != SAT_HZ)
    return SH2_BAD_INPUT;
  for (unsigned i = 0; i < 2; ++i) {
    if (!v[i].image || !v[i].entry || (v[i].entry & 1) ||
        v[i].stack_top != SAT_HIGH + SAT_SIZE - i * 4096 || v[i].vbr != SAT_LOW + i * 1024)
      return SH2_BAD_INPUT;
  }
  memset(m, 0, sizeof(*m));
  memset(m->backup, 0xff, sizeof m->backup);
  m->smpc.time[0] = 0x20; // Saturday, 2000-01-01 at power-on.
  m->smpc.time[2] = 0x61;
  m->smpc.time[3] = 1;
  m->ims = 0xbfff;
  m->command_ticks = 1;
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
  if (m->dma.from_cd && (m->dma.remaining || m->dma.finishing)) {
    m->cd->buffered = NULL;
    m->cd->hirq = 0;
  }
  memset(&m->dma, 0, sizeof m->dma);
  memset(m->channel, 0, sizeof m->channel);
  m->ims |= 0xe00;
  m->dma.masked = 1;
}

// Only the contiguous, aligned A-bus -> high work RAM direct-mode path.
sh2_stop sat_dma_start(sat_machine *m, uint32_t src, uint32_t dst, uint32_t length) {
  int cd = src == SAT_CD_DATA;
  if (cd) {
    const sat_module *p = m->cd ? m->cd->buffered : NULL;
    if (!p || m->cd->consumed || length > sizeof p->bytes || m->cd->hirq != SAT_DRDY || p->length != length || (p != &m->cd->data_port && p->address != dst))
      return SH2_BAD_INPUT;
  } else if (length > sizeof m->cartridge || src - SAT_ABUS > sizeof m->cartridge - length)
    return SH2_BAD_INPUT;
  if (m->dma.armed || m->dma.stopped || m->dma.remaining || m->dma.finishing || m->dma.pending || !length ||
      ((src | dst | length) & 3) || dst - SAT_HIGH > SAT_SIZE - length)
    return SH2_BAD_INPUT;
  if (m->dma_occupancy > 1)
    return SH2_TIMING_UNAVAILABLE;
  if (UINT64_MAX - m->now < length / 4 + 1ull + m->scu_ticks)
    return SH2_CYCLE_OVERFLOW;
  if (m->dma.level)
    m->dma.masked = (m->ims & 0x800) != 0;
  m->dma.level = m->dma.index = m->dma.count = 0;
  m->dma.from_cd = cd;
  if (cd) {
    m->cd->active[0] = m->cd->active[1] = NULL;
    m->cd->complete = NULL;
    m->cd->hirq = 0;
  }
  m->dma.src = src;
  m->dma.dst = dst;
  m->dma.remaining = length;
  m->dma.due = m->now + 1;
  return SH2_OK;
}

static void dma_edge(sat_machine *m) {
  m->now = m->dma.due;
  if (m->dma.finishing) {
    if (m->dma.from_cd) {
      m->cd->complete = m->cd->buffered == &m->cd->data_port ? NULL : m->cd->buffered;
      m->cd->buffered = NULL;
      m->cd->hirq = SAT_EHST;
    }
    m->dma.finishing = 0;
    m->dma.pending = 1;
    m->dma.irq_due = m->now + m->scu_ticks;
    return;
  }
  if (m->dma_occupancy)
    m->busy_until[1] = m->now + m->dma_occupancy;
  const uint8_t *source = m->dma.from_cd
                              ? m->cd->sector + (m->cd->buffered->length - m->dma.remaining)
                              : m->cartridge + (m->dma.src - SAT_ABUS);
  uint32_t value = sat_read_be(source, 4);
  sat_write_be(sat_ram(m, m->dma.dst, 4), 4, value);
  if (m->trace) {
    m->trace(m->observer, m->now, SAT_DMA, m->dma.src, 4, 0, value);
    m->trace(m->observer, m->now, SAT_DMA, m->dma.dst, 4, 1, value);
  }
  if (!m->dma.from_cd)
    m->dma.src += 4;
  m->dma.dst += 4;
  m->dma.remaining -= 4;
  if (!m->dma.remaining && m->dma.index + 1 < m->dma.count) {
    struct sat_span span = m->dma.spans[++m->dma.index];
    m->dma.src = span.src;
    m->dma.dst = span.dst;
    m->dma.remaining = span.length;
  }
  m->dma.finishing = !m->dma.remaining;
  ++m->dma.due;
}

// A sleeping chip participates only when a level can wake it. Keep device
// latches separate from the CPU's single sampled input until arbitration.
static void inputs(sat_chip *c, uint64_t time) {
  sat_machine *m = c->board;
  int dma = c->id == SAT_MASTER && m->dma.pending && !m->dma.masked && m->dma.irq_due <= time;
  int capture = c->capture && !c->io.configured && c->capture_due <= time;
  int pad = c->id == SAT_MASTER && m->smpc.pending && !(m->ims & 0x80);
  c->cpu.irq_level = pad ? 8 : capture ? 8 : dma ? (m->dma.level ? 6 : 5) : 0;
  c->cpu.irq_vector = pad ? 0x47 : capture ? SAT_CAPTURE : dma ? SAT_DMA_END - m->dma.level : 0;
  unsigned vector = 0;
  unsigned level = c->id == SAT_MASTER ? sat_video_irq(m->video, &vector) : 0;
  if (c->id == SAT_MASTER && m->dsp.pending && !(m->ims & 32) && level < 10) {
    level = 10;
    vector = 0x45;
  }
  if (level > c->cpu.irq_level) {
    c->cpu.irq_level = level;
    c->cpu.irq_vector = vector;
  }
  level = sat_priority(c, &vector);
  c->internal_irq = level > c->cpu.irq_level || c->io.breakpoint;
  if (c->internal_irq) {
    c->cpu.irq_level = level;
    c->cpu.irq_vector = vector;
  }
}

// A pending line can arrive while the other CPU runs. Only arm recovery
// when the scheduler actually reaches its edge, so an earlier reset wins.
static int eligible(sat_chip *c, uint64_t *time) {
  sat_machine *m = c->board;
  *time = c->ready > m->now ? c->ready : m->now;
  if (!c->cpu.sleeping || c->cpu.reset)
    return 1;
  unsigned mask = (c->cpu.sr >> 4) & 15u;
  int capture = c->capture && !c->io.configured && mask < 8;
  int dma = c->id == SAT_MASTER && m->dma.pending && !m->dma.masked && mask < (m->dma.level ? 6u : 5u);
  unsigned vector = 0;
  int immediate = c->id == SAT_MASTER && sat_video_irq(m->video, &vector) > mask;
  if (c->id == SAT_MASTER && m->dsp.pending && !(m->ims & 32) && mask < 10)
    immediate = 1;
  if (c->id == SAT_MASTER && m->smpc.pending && !(m->ims & 0x80) && mask < 8)
    immediate = 1;
  if (c->cpu.nmi || c->cpu.address_error || c->cpu.dma_error ||
      sat_priority(c, &vector) > mask)
    immediate = 1;
  if (!capture && !dma && !immediate)
    return 0;
  uint64_t signal =
      capture && (!dma || c->capture_due < m->dma.irq_due) ? c->capture_due : m->dma.irq_due;
  if (!immediate && *time < signal)
    *time = signal;
  if (c->waking && *time < c->wake_due)
    *time = c->wake_due;
  return 1;
}

static sh2_stop issue(sat_chip *next, uint64_t when) {
  sat_machine *m = next->board;
  inputs(next, when);
  if (next->unknown_visibility)
    return SH2_CHANGED;
  // Reserve room for the largest admitted boundary before any callback.
  sh2_state *s = &next->cpu;
  sat_request *r = &next->request;
  uint64_t stall = 0;
  int planned = r->occupancy && !s->reset;
  if (planned) {
    // A hit would not consume the declared external RAM transaction.
    if (sat_peek(next, r->address) ||
        (next->line_valid && r->address - SAT_HIGH < sizeof next->line))
      return SH2_TIMING_UNAVAILABLE;
    if (s->image != r->image || s->pc != r->pc || s->sleeping || s->wait_states ||
        s->nmi || s->address_error || s->dma_error ||
        (!s->pending && !s->inhibit && s->irq_level > ((s->sr >> 4) & 15u)))
      return SH2_TIMING_UNAVAILABLE;
    if (UINT64_MAX - when < r->occupancy)
      return SH2_CYCLE_OVERFLOW;
    if (!m->dma.armed && bank(r->address) && m->dma_occupancy && m->dma.remaining &&
        when + r->occupancy > m->dma.due)
      return SH2_TIMING_UNAVAILABLE;
    stall = when - r->requested;
    if (stall > UINT32_MAX)
      return SH2_CYCLE_OVERFLOW;
  }
  if (UINT64_MAX - when < 12ull + s->wait_states)
    return SH2_CYCLE_OVERFLOW;
  m->now = when;
  uint64_t before = s->cycles;
  uint32_t extra = s->wait_states;
  sh2_state original;
  if (planned) {
    original = *s;
    s->wait_states = (uint32_t)stall;
  }
  // Only IRQ entry raises SR.I to the sampled level. A synchronous
  // exception may use the very same vector while a masked line is pending.
  unsigned mask = (s->sr >> 4) & 15u;
  int taking_irq = s->irq_level > mask && !s->pending && !s->inhibit && !s->reset &&
                   !s->address_error && !s->dma_error && !(s->pc & 1) && !s->nmi;
  // A retired guest jump selects a guarded overlay only at its root.
  // Never switch under a slot, a planned access or an exception entry.
  if (m->resident && !s->pending && !taking_irq && !s->reset && !s->nmi && !s->address_error &&
      !s->dma_error && !s->sleeping && !r->occupancy) {
    if (s->pc - next->boot.entry < m->code_size)
      s->image = m->resident;
    else if (s->image == m->resident) {
      if (!m->cd || !m->cd->complete || s->pc != m->cd->complete->address)
        return SH2_MISSING;
      if (sat_activate(next) != SH2_OK)
        return SH2_CHANGED;
    }
  }
  next->io.wait = 0;
  int resetting = s->reset != SH2_NO_RESET;
  int nmi = s->nmi != 0;
  uint32_t pc = s->pc, image = s->image;
  sat_attempt attempt = {.planned = planned};
  next->attempt = &attempt;
  sh2_stop status = sh2_run(s, 1);
  next->attempt = NULL;
  if (attempt.collision)
    status = SH2_TIMING_UNAVAILABLE;
  if (status == SH2_EVENT && resetting) {
    uint8_t rst = next->io.rstcsr;
    sat_chip_reset(next);
    next->io.rstcsr = rst;
    next->line_enabled = next->line_valid = next->capture = next->standby = 0;
    next->capture_due = 0;
    *r = (sat_request){0};
  } else if (status == SH2_EVENT && nmi && !s->nmi) {
    next->io.dmaor |= 2;
    next->io.dma_due = 0;
  }
  if (planned) {
    s->wait_states = 0;
    if (r->kind != SAT_FETCH && !attempt.accessed &&
        (status == SH2_BUDGET || status == SH2_SLEEPING)) {
      *s = original;
      status = SH2_TIMING_UNAVAILABLE;
    }
  }
  if (status != SH2_BUDGET && status != SH2_SLEEPING && status != SH2_EVENT) {
    sat_undo_fetch(&attempt);
    return status;
  }
  sat_request grant = *r;
  if (planned) {
    m->busy_until[bank(r->address)] = when + r->occupancy;
    if (r->kind == SAT_FETCH)
      next->fetch_wait += stall;
    else
      next->data_wait += stall;
    *r = (sat_request){0};
  }
  // Elapsed board time already includes the grant delay.
  next->ready = when + (s->cycles - before - stall);
  next->ready += next->io.wait;
  if (status == SH2_SLEEPING && (next->io.sbycr & 128) && !(next->io.wtcsr & 32))
    next->standby = 1;
  if (status == SH2_EVENT && taking_irq) {
    if (next->internal_irq) {
      if (next->io.breakpoint && s->irq_vector == 12)
        next->io.breakpoint = 0;
    } else if (m->video && (s->irq_vector == SAT_DRAW ||
                            (s->irq_vector >= SAT_VIN && s->irq_vector <= SAT_TIMER1))) {
      m->video->pending &= ~(1u << (s->irq_vector - SAT_VIN));
    } else if (s->irq_vector == 0x45) {
      m->dsp.pending = 0;
    } else if (s->irq_vector == 0x47) {
      m->smpc.pending = 0;
    } else if (s->irq_vector == SAT_DMA_END - m->dma.level) {
      m->dma.pending = 0;
      ++m->dma.acknowledgements;
    } else {
      next->capture = 0;
      ++next->acknowledgements;
    }
    inputs(next, when);
  }
  if (status == SH2_EVENT) {
    next->waking = 0;
    next->wake_due = 0;
  }
  if (m->boundary) {
    sat_boundary step = {when, next->ready, s->cycles - before - stall - extra,
                         image, pc, s->pc, (uint32_t)stall, extra, next->io.wait,
                         grant, next->id, status};
    m->boundary(m->observer, &step);
  }
  return SH2_OK;
}

sh2_stop sat_run(sat_machine *m, uint64_t budget) {
  while (budget--) {
    sat_chip *next = NULL;
    uint64_t when = 0;
    for (unsigned i = 0; i < 2; ++i) {
      sat_chip *c = &m->chip[i];
      if (c->held)
        continue;
      if (c->standby && !c->cpu.reset) {
        if (!(c->io.sbycr & 128))
          return SH2_UNSUPPORTED;
        if (!c->cpu.nmi)
          continue;
        if (m->unknown_wake_delay)
          return SH2_TIMING_UNAVAILABLE;
        static const unsigned clocks[] = {2, 64, 128, 256, 512, 1024, 4096, 8192};
        uint64_t delay = clocks[c->io.wtcsr & 7] * (256u - c->io.wtcnt);
        if (UINT64_MAX - m->now < delay)
          return SH2_CYCLE_OVERFLOW;
        c->ready = m->now + delay;
        if (c->io.configured)
          c->io.timer_due = c->ready;
        if (c->io.dma_due)
          c->io.dma_due = c->ready;
        if (c->io.refresh_due)
          c->io.refresh_due = c->ready;
        if (c->io.serial_due)
          c->io.serial_due = c->ready;
        c->io.wtcnt = 0;
        c->standby = 0;
      }
      uint64_t time;
      if (!eligible(c, &time))
        continue;
      if (c->request.occupancy && !c->cpu.reset) {
        uint64_t available = m->busy_until[bank(c->request.address)];
        if (time < available)
          time = available;
      }
      if (!next || time < when) {
        next = c;
        when = time;
      }
    }
    int transfer = !m->dma.armed && (m->dma.remaining || m->dma.finishing);
    sat_chip *device = NULL;
    uint64_t due = UINT64_MAX;
    for (unsigned i = 0; i < 2; i++) {
      sat_chip *c = &m->chip[i];
      if (c->held || c->standby || c->cpu.reset)
        continue;
      uint64_t d = sat_chip_due(c);
      if (d < m->now)
        d = m->now;
      if (d < due) {
        device = c;
        due = d;
      }
    }
    uint64_t dsp = m->dsp.due;
    if (dsp && dsp <= due && (!next || dsp <= when) && (!transfer || dsp <= m->dma.due) &&
        (!m->command || dsp <= m->command_due) && (!m->video || dsp <= sat_video_due(m->video)) &&
        (!m->cd || !m->cd->due || dsp <= m->cd->due)) {
      if (dsp == UINT64_MAX)
        return SH2_CYCLE_OVERFLOW;
      if (!m->dsp.image || m->dsp.pc >= m->dsp.image->count)
        return SH2_MISSING;
      m->now = dsp;
      ++m->dsp.due;
      m->dsp.image->step(&m->dsp);
      continue;
    }
    if (m->cd && m->cd->due) {
      uint64_t edge = m->cd->due;
      if (edge <= due && (!next || edge <= when) && (!transfer || edge <= m->dma.due) &&
          (!m->command || edge <= m->command_due) && (!m->video || edge <= sat_video_due(m->video))) {
        m->now = edge;
        m->cd->due = 0;
        m->cd->hirq |= m->cd->response;
        m->cd->response = 0;
        continue;
      }
    }
    if (device && (!next || due <= when) && (!transfer || due <= m->dma.due) &&
        (!m->command || due < m->command_due) && (!m->video || due <= sat_video_due(m->video))) {
      sh2_stop status = sat_chip_edge(device, due);
      if (status != SH2_OK)
        return status;
      m->now = due;
      continue;
    }
    if (m->video) {
      uint64_t edge = sat_video_due(m->video);
      if ((!next || edge <= when) && (!transfer || edge <= m->dma.due) &&
          (!m->command || edge <= m->command_due)) {
        if (m->dma.armed && UINT64_MAX - edge < m->dma.remaining / 4 + 1ull + m->scu_ticks)
          return SH2_CYCLE_OVERFLOW;
        sh2_stop result = sat_video_edge(m->video);
        if (result != SH2_OK)
          return result;
        m->now = edge;
        if (m->dma.armed & m->video->signals) {
          m->dma.armed = 0;
          m->dma.due = edge + 1;
        }
        continue;
      }
    }
    if (m->command && (!next || m->command_due <= when) &&
        (!transfer || m->command_due <= m->dma.due)) {
      if (m->unknown_control_delay)
        return SH2_TIMING_UNAVAILABLE;
      if (m->command == SAT_SSHON && UINT64_MAX - m->command_due < m->release_ticks)
        return SH2_CYCLE_OVERFLOW;
      m->now = m->command_due;
      sat_smpc_complete(m);
      continue;
    }
    if (transfer && (!next || m->dma.due <= when)) {
      // DMA cadence is fixed. Refuse a collision that would require
      // splitting a beat or silently changing the completion time.
      if (m->dma.remaining && m->dma_occupancy) {
        if (m->busy_until[1] > m->dma.due)
          return SH2_TIMING_UNAVAILABLE;
        if (UINT64_MAX - m->dma.due < m->dma_occupancy)
          return SH2_CYCLE_OVERFLOW;
      }
      if (m->dma.finishing && UINT64_MAX - m->dma.due < m->scu_ticks)
        return SH2_CYCLE_OVERFLOW;
      dma_edge(m);
      continue;
    }
    if (!next)
      return SH2_SLEEPING;
    int recover = next->cpu.sleeping && !next->cpu.reset;
    if (next->unknown_wait || (recover && m->unknown_wake_delay))
      return SH2_TIMING_UNAVAILABLE;
    if (recover && !next->waking && m->wake_ticks) {
      if (UINT64_MAX - when < m->wake_ticks)
        return SH2_CYCLE_OVERFLOW;
      m->now = when;
      next->waking = 1;
      next->wake_due = when + m->wake_ticks;
      continue;
    }
    sh2_stop status = issue(next, when);
    if (status != SH2_OK)
      return status;
  }
  return SH2_BUDGET;
}
