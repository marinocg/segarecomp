#include "sound.h"
#include "cd.h"
#include "internal.h"
#include "video.h"
#include <string.h>

uint8_t *sat_ram(sat_machine *m, uint32_t address, unsigned width) {
  if (width != 1 && width != 2 && width != 4)
    return NULL;
  if (address & (width - 1))
    return NULL;
  if (address - SAT_LOW < (m->va2_low_mirror ? 2u : 1u) * SAT_SIZE)
    return m->low + ((address - SAT_LOW) & (SAT_SIZE - 1));
  // Work RAM-H repeats every megabyte through the rest of 0x06000000..0x07ffffff.
  if (address - SAT_HIGH < SAT_HIGH_WINDOW)
    return m->high + ((address - SAT_HIGH) & (SAT_SIZE - 1));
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

// SCSP playback positions. The slots make no sound here, but a title streams
// voice by watching how far a slot has played, so the position must run.
static uint64_t sample_at(uint64_t tick) {
  return tick / SAT_HZ * 44100u + tick % SAT_HZ * 44100u / SAT_HZ;
}

static uint64_t sample_tick(uint64_t sample) {
  return sample / 44100u * SAT_HZ + (sample % 44100u * SAT_HZ + 44099u) / 44100u;
}

static void timers_due(sat_machine *m) {
  uint64_t next = m->sound_timer[0];
  for (unsigned i = 1; i < 3; ++i)
    next = m->sound_timer[i] < next ? m->sound_timer[i] : next;
  if (m->sound_control[0x1e] & 4) // the one-sample interrupt is enabled
    next = m->sound_sample + 1;
  m->sound_due = sample_tick(next);
}

// SCSP timers A, B and C count samples divided by 2^TxCTL and raise SCIPD bits
// 6 to 8 on reaching 0xff, then run on through 256 counts. Bit 10 is raised by
// every sample.
static void timers_run(sat_machine *m) {
  uint64_t sample = sample_at(m->now);
  unsigned pending = sample > m->sound_sample ? 0x400u : 0;
  m->sound_sample = sample;
  for (unsigned i = 0; i < 3; ++i)
    if (m->sound_timer[i] <= sample) {
      uint64_t period = 256u << (m->sound_control[0x18 + 2 * i] & 7);
      m->sound_timer[i] += ((sample - m->sound_timer[i]) / period + 1) * period;
      pending |= 0x40u << i;
    }
  m->sound_control[0x20] |= (uint8_t)(pending >> 8);
  m->sound_control[0x21] |= (uint8_t)pending;
  timers_due(m);
}

// A written count is loaded at the timer's next clock.
static void timer_load(sat_machine *m, unsigned i) {
  unsigned shift = m->sound_control[0x18 + 2 * i] & 7;
  uint64_t clock = ((sample_at(m->now) >> shift) + 1) << shift;
  m->sound_timer[i] = clock + ((uint64_t)(0xff - m->sound_control[0x19 + 2 * i]) << shift);
  timers_due(m);
}

static void slot_settle(sat_machine *m, unsigned slot) {
  if (m->sound_keys >> slot & 1u) {
    unsigned pitch = sat_read_be(m->sound_slots[slot] + 16, 2);
    uint32_t step = ((0x400u ^ (pitch & 0x7ff)) << ((pitch >> 11 & 15) ^ 8)) >> 4;
    m->sound_play[slot].phase +=
        (sample_at(m->now) - sample_at(m->sound_play[slot].since)) * step;
  }
  m->sound_play[slot].since = m->now;
}

// The slot monitor word: CA (address bits 15-12), SGC and EG. The envelope is
// not modeled: a keyed slot reads as sustained at full level, any other as
// released and silent.
static unsigned slot_monitor(sat_machine *m, unsigned slot) {
  slot_settle(m, slot);
  const uint8_t *regs = m->sound_slots[slot];
  uint64_t at = m->sound_play[slot].phase >> 14;
  unsigned mode = regs[1] >> 5 & 3, start = sat_read_be(regs + 4, 2), end = sat_read_be(regs + 6, 2);
  uint64_t length = end > start ? end - start : 0;
  if (!length)
    at = at < end ? at : end;
  else if (mode == 2 && at > start)
    at = end - (at - start) % length;
  else if (mode == 3 && at > end)
    at = (at - end) / length % 2 ? start + (at - end) % length : end - (at - end) % length;
  else if (mode != 2 && at >= end)
    at = start + (at - end) % length;
  return (unsigned)(at >> 12 & 15) << 7 | (m->sound_keys >> slot & 1u ? 0x40u : 0x7fu);
}

static sh2_stop sound_access(sat_machine *m, uint32_t address, unsigned width, int write,
                             uint32_t *value) {
  if (address - 0x05a00000u <= sizeof m->sound_ram - width) {
    uint8_t *p = m->sound_ram + (address - 0x05a00000u);
    if (write)
      sat_write_be(p, width, *value);
    else
      *value = sat_read_be(p, width);
  } else if (address - 0x05b00000u < sizeof m->sound_slots) {
    unsigned slot = (address - 0x05b00000u) / 32, off = address & 31;
    if (off + width > 24)
      return SH2_BUS_ERROR;
    uint8_t *regs = m->sound_slots[slot];
    if (write) {
      slot_settle(m, slot); // a new pitch counts from now
      sat_write_be(regs + off, width, *value);
      if (!off && (regs[0] & 16)) {
        // KYONEX samples KYONB across all slots, then self-clears.
        regs[0] &= 0xef;
        uint32_t keys = 0;
        for (unsigned n = 0; n < 32; n++) {
          slot_settle(m, n);
          if (m->sound_slots[n][0] & 8)
            keys |= 1u << n;
          if (keys & ~m->sound_keys & 1u << n)
            m->sound_play[n].phase = 0; // key on restarts the wave
        }
        m->sound_keys = keys;
      }
    } else
      *value = sat_read_be(regs + off, width);
  } else if (address - 0x05b00400u <= sizeof m->sound_control - width) {
    uint8_t *p = m->sound_control + (address - 0x05b00400u);
    timers_run(m);
    if (write) {
      // SCSP 4.2.12. Only the software source can be set via SCIPD.
      for (unsigned i = 0; i < width; ++i) {
        unsigned offset = address - 0x05b00400u + i;
        uint8_t byte = (uint8_t)(*value >> (8 * (width - 1 - i)));
        if (offset == 0x21)
          m->sound_control[offset] |= byte & 32;
        else if (offset == 0x22 || offset == 0x23)
          m->sound_control[offset - 2] &= (uint8_t)~byte;
        else if (offset != 0x20)
          m->sound_control[offset] = byte;
        if (offset >= 0x18 && offset < 0x1e && (offset & 1))
          timer_load(m, (offset - 0x18) / 2);
      }
      timers_due(m);
    } else {
      uint8_t control[sizeof m->sound_control];
      memcpy(control, m->sound_control, sizeof control);
      if (address - 0x05b00400u < 10 && address - 0x05b00400u + width > 8)
        sat_write_be(control + 8, 2, slot_monitor(m, m->sound_control[8] >> 3));
      *value = sat_read_be(control + (p - m->sound_control), width);
    }
  } else if (address - 0x05b00700u <= sizeof m->sound_dsp - width) {
    // COEF, MADRS and MPRO, then TEMP and MEMS work storage through
    // 0x100e7f. The sound DSP does not execute, so these only store.
    unsigned off = address - 0x05b00700u;
    if (write) {
      if (off < 0xa0 || off >= 0x100)
        sat_write_be(m->sound_dsp + off, width, *value);
    } else {
      if (off >= 0xa0 && off < 0xc0)
        off -= 0x20;
      *value = sat_read_be(m->sound_dsp + off, width);
    }
  } else
    return SH2_BUS_ERROR;
  return SH2_OK;
}

static int audio_bus(sat_machine *m, uint32_t address, unsigned width, int write, uint32_t *value) {
  address &= 0xffffff;
  if ((width != 1 && width != 2 && width != 4) || (width != 1 && (address & 1)))
    return 0;
  if (write && address - 0x100000u < 1024 && (address & 31) >= 24)
    return 1; // Slot padding on the sound bus ignores writes.
  return sound_access(m, address + 0x05a00000u, width, write, value) == SH2_OK;
}

int sat_audio_read(sat_machine *m, uint32_t address, unsigned width, uint32_t *value) {
  return audio_bus(m, address, width, 0, value);
}

int sat_audio_write(sat_machine *m, uint32_t address, unsigned width, uint32_t value) {
  return audio_bus(m, address, width, 1, &value);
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
  }
  if (c->attempt)
    ++c->attempt->accessed;
  uint32_t original = address;
  address = physical(original);
  if (address == physical(SAT_COMREG) || address == physical(SAT_TO_SLAVE) ||
      address == physical(SAT_TO_MASTER))
    address |= 0x20000000u;
  uint8_t *bytes = sat_ram(m, address, width);
  const uint8_t *source = sat_source(m, address, width);
  if (address == 0xfffffe92u || address >> 29 == 2 || address >> 29 == 3 || address >> 29 == 4 ||
      address >> 29 == 6) {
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
  } else if (address - 0x05a00000u < 0x101000u) {
    sh2_stop status = sound_access(m, address, width, write, value);
    if (status != SH2_OK)
      return status;
  } else if (address == 0x04ffffff && width == 1 && !write) {
    *value = 255; // CS1 identification port, no expansion installed.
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
    // A scheduled CPU transfer cannot reprogram the live DMA descriptor.
    // Retry a first access after the remaining beats and completion edge.
    // Armed channels can wait indefinitely and must not stall the CPU.
    if (write && width == 4 && address - SAT_SCU < 0x60 &&
        (address - SAT_SCU) / 32 == m->dma.level && !m->dma.armed &&
        (m->dma.remaining || m->dma.finishing) && c->attempt && !c->attempt->planned &&
        c->attempt->accessed == 1) {
      uint64_t ticks = m->dma.remaining / 4 + 1ull;
      if (UINT64_MAX - m->dma.due < ticks)
        return SH2_CYCLE_OVERFLOW;
      c->attempt->video_retry = m->dma.due + ticks;
      return SH2_TIMING_UNAVAILABLE;
    }
    sh2_stop result = sat_scu(m, address - SAT_SCU, width, write, value);
    if (result != SH2_OK)
      return result;
  } else if (m->cd &&
             (address == SAT_CD_DATA || address == SAT_CD_PIO ||
              (address >= SAT_HIRQ && address <= SAT_CR1 + 12))) {
    if (write && m->dma.from_cd && (m->dma.remaining || m->dma.finishing))
      return SH2_BUS_ERROR;
    int commit = write && address == SAT_CR1 + 12 && m->cd->latency;
    if (commit && UINT64_MAX - m->now < m->cd->latency)
      return SH2_CYCLE_OVERFLOW;
    int play = write && address == SAT_CR1 + 12 &&
               ((m->cd->cr[0] >> 8) == 16 || (m->cd->cr[0] >> 8) == 0x74);
    unsigned period = m->cd->period ? m->cd->period : m->smpc.hz / 75;
    if (play && UINT64_MAX - m->now < (uint64_t)m->cd->latency + period)
      return SH2_CYCLE_OVERFLOW;
    uint16_t pending = m->cd->disc ? m->cd->hirq : 0;
    sh2_stop result = sat_cd_bus(m->cd, address, width, write, value);
    if (result != SH2_OK)
      return result;
    if (play && m->cd->stop_fad) {
      m->cd->period = period;
      m->cd->sector_due = m->now + m->cd->latency + period;
    }
    if (commit) {
      m->cd->due = m->now + m->cd->latency;
      m->cd->response = m->cd->hirq & (uint16_t)~pending;
      m->cd->hirq = pending;
    }
  } else if (m->video && address >= SAT_V1 && address < SAT_TVMD + 0x120) {
    // Retry only before any data access has committed. Direct diagnostic
    // calls and explicitly scheduled requests retain their existing contract.
    if (c->attempt && !c->attempt->planned && address - SAT_V2 < sizeof m->video->v2) {
      uint64_t due = sat_video_grant(m->video, address, m->now);
      if (due > m->now) {
        if (c->attempt->accessed == 1)
          c->attempt->video_retry = due;
        return SH2_TIMING_UNAVAILABLE;
      }
    }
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

static int dynamic_code(const sat_machine *m, uint32_t image) {
  for (unsigned i = 0; i < m->dynamic_count; ++i)
    if (m->dynamic[i].image == image)
      return 1;
  return 0;
}

static int firmware_code(const sat_chip *c, uint32_t image) {
  const sat_machine *m = c->board;
  return m->rom && m->firmware_image && image &&
         (image == m->firmware_image || (m->stage_entries && image <= m->stage_entries[0]) ||
          dynamic_code(m, image));
}

// Identifies which dynamic image live Work RAM at `pc` is an exact copy of
// (ADR 0377, after ADR 0223): an anchor of live bytes at the PC, every
// occurrence in a candidate extended both ways while bytes stay equal, at
// least SAT_MIN_RUN bytes, the PC on an even source offset. The longest run
// wins; a tie between two bindings is ambiguous (-1), never decided by order.
int sat_identify(const sat_dynamic *dynamic, unsigned count, const uint8_t *low,
                 const uint8_t *high, uint32_t pc, uint32_t *image, uint32_t *base) {
  uint32_t a = physical(pc);
  const uint8_t *ram;
  uint32_t at;
  if (a - SAT_LOW < SAT_SIZE) {
    ram = low;
    at = a - SAT_LOW;
  } else if (a - SAT_HIGH < SAT_SIZE) {
    ram = high;
    at = a - SAT_HIGH;
  } else {
    return 0;
  }
  uint32_t anchor = at <= SAT_SIZE - SAT_ANCHOR ? at : SAT_SIZE - SAT_ANCHOR;
  uint32_t best = 0, found = 0, found_base = 0;
  int tie = 0;
  for (unsigned d = 0; d < count; ++d) {
    const sat_dynamic *x = &dynamic[d];
    unsigned occurrences = 0;
    for (uint32_t p = 0; x->size >= SAT_ANCHOR && p <= x->size - SAT_ANCHOR; ++p) {
      if (x->bytes[p] != ram[anchor] || memcmp(x->bytes + p, ram + anchor, SAT_ANCHOR))
        continue;
      if (++occurrences > SAT_MAX_OCCURRENCES)
        return -1;
      // Source offset of the PC under this occurrence.
      if (at - anchor > x->size - p)
        continue;
      uint32_t offset = p + (at - anchor);
      if ((offset & 1u) || offset >= x->size || offset > at)
        continue;
      uint32_t lo = p, hi = p + SAT_ANCHOR, ram_lo = anchor;
      while (lo && ram_lo && x->bytes[lo - 1] == ram[ram_lo - 1])
        --lo, --ram_lo;
      while (hi < x->size && anchor + (hi - p) < SAT_SIZE && x->bytes[hi] == ram[anchor + (hi - p)])
        ++hi;
      uint32_t run = hi - lo;
      if (run < SAT_MIN_RUN || offset < lo || offset + 2 > hi)
        continue;
      uint32_t b = pc - offset;
      if (b & 3u)  // literal pools were admitted for a word-aligned base
        continue;
      if (run > best) {
        best = run, found = x->image, found_base = b, tie = 0;
      } else if (run == best && (x->image != found || b != found_base)) {
        tie = 1;
      }
    }
  }
  if (tie)
    return -1;
  if (!best)
    return 0;
  *image = found;
  *base = found_base;
  return 1;
}

static int identify(sat_machine *m, uint32_t pc, uint32_t *image, uint32_t *base) {
  return sat_identify(m->dynamic, m->dynamic_count, m->low, m->high, pc, image, base);
}

static void remember(sat_chip *c, uint32_t image, uint32_t base) {
  unsigned i = 0;
  while (i < c->bindings && (c->bound[i].image != image || c->bound[i].base != base))
    ++i;
  if (i == c->bindings && c->bindings < SAT_BINDINGS)
    ++c->bindings;
  if (i == SAT_BINDINGS)
    i = SAT_BINDINGS - 1;
  for (; i; --i)
    c->bound[i] = c->bound[i - 1];
  c->bound[0].image = image;
  c->bound[0].base = base;
}

static int matches(void *ctx, uint32_t image, uint32_t pc, uint16_t word) {
  sat_chip *c = ctx;
  const sat_cd *cd = c->board->cd;
  if (cd && image != c->board->resident && !firmware_code(c, image) &&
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
  // Firmware sets its own R15 via the reset vectors and may later relocate
  // it. Keep the 4 KiB stack contract for fixed post-firmware programs.
  int firmware = firmware_code(c, c->cpu.image);
  uint8_t *sr = sat_ram(m, physical(f->sr_address), 4),
          *pc = sat_ram(m, physical(f->pc_address), 4);
  const uint8_t *vector = sat_source(m, physical(f->vector_address), 4);
  if (c->held || c->unknown_visibility || occupied(m, f->sr_address) ||
      occupied(m, f->pc_address) || occupied(m, f->vector_address) ||
      (c->attempt && c->attempt->planned) || !sr || !pc || !vector ||
      (!firmware && (f->pc_address < top - 4096 || f->sr_address >= top)) ||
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

// Separate SCU pins from SMPC command completion and CPU-local DMA faults.
// A rejected host request does not imply a hardware illegal DMA interrupt.
void sat_pad_interrupt(sat_machine *m) { m->scu_requests |= 0x100; }
void sat_dma_illegal(sat_machine *m) { m->scu_requests |= 0x1000; }

sh2_stop sat_sound_request(sat_machine *m) {
  if (m->sound_held)
    return SH2_BAD_INPUT;
  if (m->now == UINT64_MAX)
    return SH2_CYCLE_OVERFLOW;
  m->sound_pending = 1;
  sat_arbitrate(m, 32);
  return SH2_OK;
}
void sat_system_reset(sat_machine *m) {
  sat_dma_reset(m);
  m->ims = 0xbfff;
  m->scu_requests = 0;
  m->sound_pending = 0;
  m->sound_keys = 0;
  memset(m->sound_slots, 0, sizeof m->sound_slots);
  memset(m->sound_play, 0, sizeof m->sound_play);
  m->sound_held = 1;
  m->audio.started = 0;
  memset(m->sound_control, 0, sizeof m->sound_control);
  for (unsigned t = 0; t < 3; ++t)
    timer_load(m, t);
  memset(m->sound_dsp, 0, sizeof m->sound_dsp);
  const sat_dsp_image *image = m->dsp.image;
  memset(&m->dsp, 0, sizeof m->dsp);
  m->dsp.image = image;
  if (m->video)
    sat_video_reset(m->video, m->now);
  m->smpc.pending = m->smpc.length = m->smpc.position = 0;
  restart(m->chip, 1);
  if (m->firmware_image)
    m->chip[0].cpu.reset = SH2_POWER_ON;
  sat_slave(m, 0);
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
  int defaults = v[0].stack_top == SAT_HIGH + 8192;
  unsigned stack = defaults ? SAT_HIGH + 8192 : SAT_HIGH + SAT_SIZE;
  unsigned vbr = defaults ? SAT_HIGH : SAT_LOW;
  for (unsigned i = 0; i < 2; ++i) {
    if (!v[i].image || !v[i].entry || (v[i].entry & 1) ||
        v[i].stack_top != stack - i * 4096 || v[i].vbr != vbr + i * 1024)
      return SH2_BAD_INPUT;
  }
  memset(m, 0, sizeof(*m));
  memset(m->backup, 0xff, sizeof m->backup);
  m->smpc.reset_disabled = 1;
  m->smpc.hz = hz;
  m->smpc.time[0] = 0x20; // Saturday, 2000-01-01 at power-on.
  m->smpc.time[2] = 0x61;
  m->smpc.time[3] = 1;
  m->ims = 0xbfff;
  m->command_ticks = 1;
  m->sound_pending = 0;
  m->sound_keys = 0;
  memset(m->sound_slots, 0, sizeof m->sound_slots);
  memset(m->sound_play, 0, sizeof m->sound_play);
  m->sound_held = 1;
  m->audio.started = 0;
  memset(m->sound_control, 0, sizeof m->sound_control);
  for (unsigned t = 0; t < 3; ++t)
    timer_load(m, t);
  memset(m->sound_dsp, 0, sizeof m->sound_dsp);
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
    m->cd->hirq &= (uint16_t)~SAT_DRDY;
  }
  memset(&m->dma, 0, sizeof m->dma);
  memset(m->waiting, 0, sizeof m->waiting);
  m->completed_dma = 0;
  memset(m->channel, 0, sizeof m->channel);
  m->ims |= 0xe00;
  m->dma.masked = 1;
}

// Only the contiguous, aligned A-bus -> high work RAM direct-mode path.
sh2_stop sat_dma_start(sat_machine *m, uint32_t src, uint32_t dst, uint32_t length) {
  int cd = src == SAT_CD_DATA;
  if (cd) {
    const sat_module *p = m->cd ? m->cd->buffered : NULL;
    if (!p || m->cd->put || m->cd->consumed ||
        length > (p == &m->cd->data_port ? sizeof m->cd->sector : 2048) ||
        (m->cd->hirq & (SAT_DRDY | SAT_CMOK)) != SAT_DRDY || p->length != length ||
        (p != &m->cd->data_port && p->address != dst))
      return SH2_BAD_INPUT;
  } else if (length > sizeof m->cartridge || src - SAT_ABUS > sizeof m->cartridge - length)
    return SH2_BAD_INPUT;
  if (m->dma.armed || m->dma.stopped || m->dma.remaining || m->dma.finishing || m->dma.pending ||
      !length || ((src | dst | length) & 3) || dst - SAT_HIGH > SAT_SIZE - length)
    return SH2_BAD_INPUT;
  if (m->dma_occupancy > 1)
    return SH2_TIMING_UNAVAILABLE;
  if (UINT64_MAX - m->now < length / 4 + 1ull + m->scu_ticks)
    return SH2_CYCLE_OVERFLOW;
  if (m->dma.level)
    m->dma.masked = (m->ims & 0x800) != 0;
  m->dma.level = m->dma.index = m->dma.count = 0;
  m->dma.stride = 4;
  m->dma.read_step = 4;
  m->dma.from_cd = cd;
  if (cd) {
    m->cd->active[0] = m->cd->active[1] = NULL;
    m->cd->complete = NULL;
    m->cd->hirq &= (uint16_t)~SAT_DRDY;
  }
  m->dma.src = src;
  m->dma.dst = dst;
  m->dma.remaining = length;
  m->dma.due = m->now + 1;
  return SH2_OK;
}

// All channels keep independent transfer snapshots. Prefer lower
// numbered runnable levels at beat boundaries. Never preempt completion.
void sat_arbitrate(sat_machine *m, unsigned signals) {
  struct sat_transfer *d = &m->dma;
  if (d->armed & signals) {
    d->armed = 0;
    d->due = m->now + 1;
  }
  for (unsigned i = 0; i < 3; i++) {
    struct sat_transfer *q = m->waiting + i;
    if (q->armed & signals)
      q->armed = 0;
    if (!q->remaining || d->finishing ||
        (d->remaining && (!d->armed && (q->armed || d->level < i))))
      continue;
    if (d->remaining && q->armed && d->level < i)
      continue;
    if (d->pending) {
      m->completed_dma |= 0x800u >> d->level;
      m->completed_at[d->level] = d->irq_due;
    }
    uint64_t count = d->acknowledgements;
    if (d->remaining)
      m->waiting[d->level] = *d;
    *d = *q;
    *q = (struct sat_transfer){0};
    d->due = m->now + 1;
    d->masked = (m->ims & (0x800u >> i)) != 0;
    d->acknowledgements = count;
  }
}

static sh2_stop dma_edge(sat_machine *m) {
  if (m->dma.finishing) {
    if (m->dma.from_cd) {
      m->cd->words = m->cd->buffered->length / 2;
      m->cd->complete = m->cd->buffered == &m->cd->data_port ? NULL : m->cd->buffered;
      m->cd->buffered = NULL;
      m->cd->hirq = (uint16_t)((m->cd->hirq & ~SAT_DRDY) | SAT_EHST);
    }
    unsigned n = m->dma.level;
    if (m->channel[n].update & 0x10000)
      m->channel[n].src = m->dma.src;
    if (m->channel[n].update & 0x100)
      m->channel[n].dst = m->dma.count ? m->channel[n].dst + 12 * m->dma.count : m->dma.dst;
    m->now = m->dma.due;
    m->dma.finishing = 0;
    m->dma.pending = 1;
    m->dma.irq_due = m->now + m->scu_ticks;
    sat_arbitrate(m, 0);
    return SH2_OK;
  }
  // A validated halfword-aligned video span moves as halfword beats.
  unsigned w = !m->dma.from_cd && ((m->dma.src | m->dma.dst | m->dma.remaining) & 2) ? 2 : 4;
  const uint8_t *source = m->dma.from_cd
                              ? m->cd->sector + (m->cd->buffered->length - m->dma.remaining)
                              : sat_source(m, m->dma.src, w);
  if (!source)
    return SH2_BUS_ERROR;
  uint32_t value = sat_read_be(source, w);
  uint8_t *target = sat_ram(m, m->dma.dst, w);
  if (target)
    sat_write_be(target, w, value);
  else if (m->dma.dst - 0x05a00000u <= sizeof m->sound_ram - w)
    sat_write_be(m->sound_ram + (m->dma.dst - 0x05a00000u), w, value);
  else {
    if (!m->video)
      return SH2_BUS_ERROR;
    uint64_t grant = sat_video_grant(m->video, m->dma.dst, m->dma.due);
    if (grant > m->dma.due) {
      if (UINT64_MAX - grant < m->dma.remaining / 4 + 1ull + m->scu_ticks)
        return SH2_CYCLE_OVERFLOW;
      m->now = m->dma.due;
      m->dma.due = grant;
      return SH2_OK;
    }
    sh2_stop result = sat_video_bus(m->video, m->dma.due, m->dma.dst, w, 1, &value);
    if (result != SH2_OK)
      return result;
  }
  m->now = m->dma.due;
  if (m->dma_occupancy)
    m->busy_until[bank(target ? m->dma.dst : m->dma.src)] = m->now + m->dma_occupancy;
  if (m->trace) {
    m->trace(m->observer, m->now, SAT_DMA, m->dma.src, w, 0, value);
    m->trace(m->observer, m->now, SAT_DMA, m->dma.dst, w, 1, value);
  }
  if (!m->dma.from_cd && m->dma.read_step)
    m->dma.src += w == 4 ? m->dma.read_step : 2;
  m->dma.dst += w == 4 ? m->dma.stride : 2;
  m->dma.remaining -= w;
  if (!m->dma.remaining && m->dma.index + 1 < m->dma.count) {
    struct sat_span span = m->dma.spans[++m->dma.index];
    m->dma.src = span.src;
    m->dma.dst = span.dst;
    m->dma.remaining = span.length;
  }
  m->dma.finishing = !m->dma.remaining;
  ++m->dma.due;
  return SH2_OK;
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
  if (c->id == SAT_MASTER) {
    for (unsigned n = 0; n < 3; n++) {
      unsigned bit = 0x800u >> n, priority = n ? 6u : 5u;
      if ((m->completed_dma & ~m->ims & bit) && m->completed_at[n] <= time && priority > level) {
        level = priority;
        vector = SAT_DMA_END - n;
      }
    }
    unsigned pins = m->scu_requests & ~m->ims;
    if ((pins & 0x100) && level < 8) {
      level = 8;
      vector = 0x48;
    }
    if ((pins & 0x1000) && level < 3) {
      level = 3;
      vector = 0x4c;
    }
    if (m->sound_pending && !(m->ims & 64) && level < 9) {
      level = 9;
      vector = 0x46;
    }
    if (m->cd && m->abus_ack && !(m->ims & 0x8000) && (m->cd->hirq & m->cd->mask) && level < 7) {
      level = 7;
      vector = 0x50;
    }
  }
  if (level > c->cpu.irq_level) {
    c->cpu.irq_level = level;
    c->cpu.irq_vector = vector;
  }
  // Optional board convention. Sample external pins after the slot,
  // leaving the device request latched. CPU-local events stay strict.
  if (m->defer_slot_irq && c->cpu.pending) {
    c->cpu.irq_level = 0;
    c->cpu.irq_vector = 0;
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
  int dma =
      c->id == SAT_MASTER && m->dma.pending && !m->dma.masked && mask < (m->dma.level ? 6u : 5u);
  unsigned vector = 0;
  int immediate = c->id == SAT_MASTER && sat_video_irq(m->video, &vector) > mask;
  if (c->id == SAT_MASTER && m->dsp.pending && !(m->ims & 32) && mask < 10)
    immediate = 1;
  if (c->id == SAT_MASTER && m->smpc.pending && !(m->ims & 0x80) && mask < 8)
    immediate = 1;
  if (c->cpu.nmi || c->cpu.address_error || c->cpu.dma_error || sat_priority(c, &vector) > mask)
    immediate = 1;
  if (c->id == SAT_MASTER && m->sound_pending && !(m->ims & 64) && mask < 9)
    immediate = 1;
  if (c->id == SAT_MASTER) {
    unsigned pins = m->scu_requests & ~m->ims;
    if (((pins & 0x100) && mask < 8) || ((pins & 0x1000) && mask < 3))
      immediate = 1;
  }
  uint64_t extra = UINT64_MAX;
  if (c->id == SAT_MASTER) {
    if (m->cd && m->abus_ack && !(m->ims & 0x8000) && (m->cd->hirq & m->cd->mask) && mask < 7)
      immediate = 1;
    for (unsigned n = 0; n < 3; n++)
      if ((m->completed_dma & ~m->ims & (0x800u >> n)) && mask < (n ? 6u : 5u) &&
          m->completed_at[n] < extra)
        extra = m->completed_at[n];
  }
  if (!capture && !dma && !immediate && extra == UINT64_MAX)
    return 0;
  uint64_t signal =
      capture && (!dma || c->capture_due < m->dma.irq_due) ? c->capture_due : m->dma.irq_due;
  if ((!capture && !dma) || extra < signal)
    signal = extra;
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
    if (s->image != r->image || s->pc != r->pc || s->sleeping || s->wait_states || s->nmi ||
        s->address_error || s->dma_error ||
        (!s->pending && !s->inhibit && s->irq_level > ((s->sr >> 4) & 15u)))
      return SH2_TIMING_UNAVAILABLE;
    if (UINT64_MAX - when < r->occupancy)
      return SH2_CYCLE_OVERFLOW;
    if (!m->dma.armed &&
        bank(r->address) == bank(sat_ram(m, m->dma.dst, 4) ? m->dma.dst : m->dma.src) &&
        m->dma_occupancy && m->dma.remaining && when + r->occupancy > m->dma.due)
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
  sh2_state original = *s;
  if (planned)
    s->wait_states = (uint32_t)stall;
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
  // Advance only on a guest-selected PC. The generated stage still checks
  // every fetched word. The slave keeps the image it was released into.
  int advance = m->stage_entries && next->id == SAT_MASTER && firmware_code(next, s->image) &&
                s->image < m->stage_entries[0] && !s->pending && !taking_irq &&
                !s->reset && !s->nmi && !s->address_error && !s->dma_error && !s->sleeping &&
                !planned && m->stage_entries[s->image] == s->pc;
  if (advance)
    ++s->image;
  // Under a dynamic image the static stage still advances at its guest-
  // selected entry, so a later return lands in the current stage.
  if (m->stage_entries && next->id == SAT_MASTER && dynamic_code(m, s->image) &&
      next->stage_image && next->stage_image < m->stage_entries[0] && !s->pending &&
      !taking_irq && !s->reset && !s->nmi && !s->address_error && !s->dma_error &&
      !s->sleeping && !planned && m->stage_entries[next->stage_image] == s->pc)
    ++next->stage_image;
  next->io.wait = 0;
  int resetting = s->reset != SH2_NO_RESET;
  int nmi = s->nmi != 0;
  uint32_t pc = s->pc, image = s->image;
  sat_attempt attempt = {.planned = planned};
  next->attempt = &attempt;
  sh2_stop status = sh2_run(s, 1);
  next->attempt = NULL;
  // A stage entry is guarded by the next stage's code. When the memory at
  // that PC still holds the current stage's code (an overlay slot reused at
  // the same address), stay in the current stage.
  if (advance && status == SH2_CHANGED && !attempt.accessed && !attempt.video_retry &&
      !attempt.collision) {
    sat_undo_fetch(&attempt);
    *s = original;
    advance = 0;
    image = s->image;
    attempt = (sat_attempt){.planned = planned};
    next->attempt = &attempt;
    status = sh2_run(s, 1);
    next->attempt = NULL;
  }
  // A PC the selected image does not own, or whose bytes changed, may be
  // code of another compiled image: the static stage image, a bound dynamic
  // image, or one identified now by its live bytes (ADR 0377). Never under a
  // delay slot, after an access, or at an exception entry or reset.
  if ((status == SH2_MISSING || status == SH2_CHANGED) && m->dynamic_count && !attempt.accessed &&
      !attempt.video_retry && !attempt.collision && !original.pending && !taking_irq &&
      !resetting && !nmi && !planned) {
    uint32_t try_image[SAT_BINDINGS + 3], try_base[SAT_BINDINGS + 3];
    unsigned tries = 0;
    int from_dynamic = dynamic_code(m, image);
    if (from_dynamic && next->stage_image) {
      // The static stage, advanced when the guest selects its entry.
      uint32_t stage = next->stage_image;
      // The slave keeps the stage it was released into.
      if (next->id == SAT_MASTER && m->stage_entries && stage < m->stage_entries[0] && m->stage_entries[stage] == pc) {
        try_image[tries] = stage + 1;
        try_base[tries++] = 0;
      }
      try_image[tries] = stage;
      try_base[tries++] = 0;
    }
    for (unsigned i = 0; i < next->bindings; ++i)
      if (next->bound[i].image != image || next->bound[i].base != original.dynamic_base) {
        try_image[tries] = next->bound[i].image;
        try_base[tries++] = next->bound[i].base;
      }
    int selected = 0, identified = 0;
    for (unsigned k = 0; !selected; ++k) {
      if (k == tries) {
        // Identification scans the candidates: only after every cheap choice failed.
        uint32_t found_image = 0, found_base = 0;
        if (identified || identify(m, pc, &found_image, &found_base) != 1)
          break;
        identified = 1;
        unsigned j = 0;
        while (j < tries && (try_image[j] != found_image || try_base[j] != found_base))
          ++j;
        if (j < tries)
          break;
        try_image[tries] = found_image;
        try_base[tries++] = found_base;
      }
      sat_undo_fetch(&attempt);
      *s = original;
      s->image = try_image[k];
      s->dynamic_base = try_base[k];
      attempt = (sat_attempt){.planned = planned};
      next->attempt = &attempt;
      status = sh2_run(s, 1);
      next->attempt = NULL;
      selected = (status != SH2_MISSING && status != SH2_CHANGED) || attempt.accessed;
      if (selected) {
        if (!from_dynamic)
          next->stage_image = image;
        else if (!dynamic_code(m, try_image[k]))
          next->stage_image = try_image[k];
        if (dynamic_code(m, try_image[k]))
          remember(next, try_image[k], try_base[k]);
        image = s->image;
      }
    }
    if (!selected && tries) {
      // Reproduce the first refusal exactly.
      sat_undo_fetch(&attempt);
      *s = original;
      s->image = image;
      attempt = (sat_attempt){.planned = planned};
      next->attempt = &attempt;
      status = sh2_run(s, 1);
      next->attempt = NULL;
    }
  }
  if (attempt.video_retry) {
    sat_undo_fetch(&attempt);
    *s = original;
    uint64_t delay = attempt.video_retry - when;
    if (UINT64_MAX - s->cycles < delay || UINT64_MAX - next->data_wait < delay)
      return SH2_CYCLE_OVERFLOW;
    next->ready = attempt.video_retry;
    next->data_wait += delay;
    s->cycles += delay;
    return SH2_OK;
  }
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
    if (advance)
      s->image = original.image;
    return status;
  }
  // A slave released after the master left the firmware image starts in
  // the master's stage, which describes the memory it will execute. Only
  // the master advances stages.
  if (resetting && m->stage_entries) {
    // A master inside a dynamic image releases the slave into its static stage.
    uint32_t staged = dynamic_code(m, m->chip[SAT_MASTER].cpu.image)
                          ? m->chip[SAT_MASTER].stage_image
                          : m->chip[SAT_MASTER].cpu.image;
    s->image = next->id == SAT_SLAVE && staged != m->firmware_image &&
                       firmware_code(&m->chip[SAT_MASTER], staged)
                   ? staged
                   : next->boot.image;
    s->dynamic_base = 0;
    next->stage_image = 0;
    next->bindings = 0;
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
    } else if (s->irq_vector == 0x46) {
      m->sound_pending = 0;
    } else if (s->irq_vector == 0x47) {
      m->smpc.pending = 0;
    } else if (s->irq_vector == 0x48 || s->irq_vector == 0x4c) {
      m->scu_requests &= ~(1u << (s->irq_vector - 0x40));
    } else if (s->irq_vector == 0x50) {
      m->abus_ack = 0;
    } else if (s->irq_vector >= 0x49 && s->irq_vector <= SAT_DMA_END &&
               s->irq_vector != SAT_DMA_END - m->dma.level) {
      m->completed_dma &= ~(0x800u >> (SAT_DMA_END - s->irq_vector));
      ++m->dma.acknowledgements;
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
    sat_boundary step = {when,
                         next->ready,
                         s->cycles - before - stall - extra,
                         image,
                         pc,
                         s->pc,
                         (uint32_t)stall,
                         extra,
                         next->io.wait,
                         grant,
                         next->id,
                         status};
    m->boundary(m->observer, &step);
  }
  return SH2_OK;
}

// A generated DMA issue supplies a descriptor. The scheduler only
// moves one word per edge and never examines program bits.
static sh2_stop dsp_transfer(sat_machine *m) {
  sat_dsp *d = &m->dsp;
  uint32_t address = d->dma_address * 4;
  uint8_t *ram = sat_ram(m, address, 4);
  if (!ram && address - 0x05a00000u <= sizeof m->sound_ram - 4)
    ram = m->sound_ram + (address - 0x05a00000u);
  if (!ram && m->video && address - SAT_V1 <= sizeof m->video->v1 - 4)
    ram = m->video->v1 + (address - SAT_V1);
  if (!ram)
    return SH2_BUS_ERROR;
  if (sat_ram(m, address, 4) && m->busy_until[bank(address)] > d->due)
    return SH2_TIMING_UNAVAILABLE;
  unsigned b = d->dma_bank;
  if (b == 4) {
    // PRG starts at word zero on each transfer and has no output path.
    if (d->dma_write || d->dma_position >= 256)
      return SH2_BUS_ERROR;
    d->program[d->dma_position++] = sat_read_be(ram, 4);
  } else {
    if (b > 3)
      return SH2_BUS_ERROR;
    uint32_t *cell = &d->ram[b][d->ct[b]];
    if (d->dma_write)
      sat_write_be(ram, 4, *cell);
    else
      *cell = sat_read_be(ram, 4);
    d->ct[b] = (d->ct[b] + 1) & 63;
  }
  d->dma_address = (d->dma_address + d->dma_stride) & 0x1ffffff;
  if (!--d->dma_count && !d->dma_hold) {
    if (d->dma_write)
      d->write_address = d->dma_address;
    else
      d->read_address = d->dma_address;
  }
  m->now = d->due++;
  return SH2_OK;
}

int sat_audio_return(sat_machine *m, int full, uint32_t *pc) {
  sat_audio *s = &m->audio;
  uint32_t sp = s->a[7];
  if ((sp & 1) || sp > sizeof m->sound_ram - 6)
    return 0;
  unsigned sr = sat_read_be(m->sound_ram + sp, 2);
  if (full && (sr & 0x8000))
    return 0;
  *pc = sat_read_be(m->sound_ram + sp + 2, 4);
  s->a[7] = sp + 6;
  if (full && !(sr & 0x2000)) {
    s->a[7] = s->usp;
    s->usp = sp + 6;
  }
  s->sr = (uint16_t)((full ? sr & 0x2700u : s->sr & 0xff00u) | (sr & 31u));
  return 1;
}

static unsigned audio_irq(sat_machine *m) {
  if (m->now >= m->sound_due)
    timers_run(m);
  const uint8_t *r = m->sound_control;
  unsigned active = r[0x1f] & r[0x21];
  if (r[0x1e] & r[0x20] & 7) // sources 8 to 10 share level bit 7
    active |= 128;
  if (!active)
    return 0;
  // Each source has a three-bit level. The highest level wins.
  unsigned level = 0;
  for (unsigned i = 0; i < 8; ++i)
    if (active >> i & 1) {
      unsigned one = (r[0x25] >> i & 1u) | (r[0x27] >> i & 1u) << 1 | (r[0x29] >> i & 1u) << 2;
      level = one > level ? one : level;
    }
  return level > ((m->audio.sr >> 8) & 7u) ? level : 0;
}

static sh2_stop audio_edge(sat_machine *m, uint64_t edge, unsigned level) {
  sat_audio *s = &m->audio;
  if (!s->started) {
    *s = (sat_audio){.step = s->step, .started = 1, .ready = edge, .sr = 0x2700};
    s->a[7] = sat_read_be(m->sound_ram, 4);
    s->pc = sat_read_be(m->sound_ram + 4, 4);
  }
  unsigned cycles = 0;
  if (level) {
    uint32_t sp = (s->sr & 0x2000 ? s->a[7] : s->usp) - 6;
    uint32_t target = sat_read_be(m->sound_ram + (24 + level) * 4, 4);
    if ((sp | target) & 1 || sp > sizeof m->sound_ram - 6 || target >= sizeof m->sound_ram)
      return SH2_BUS_ERROR;
    sat_write_be(m->sound_ram + sp, 2, s->sr);
    sat_write_be(m->sound_ram + sp + 2, 4, s->pc);
    if (!(s->sr & 0x2000))
      s->usp = s->a[7];
    s->a[7] = sp;
    s->pc = target;
    s->sr = (uint16_t)(0x2000u | (level << 8) | (s->sr & 31u));
    s->stopped = 0;
    cycles = 44;
  } else {
    sh2_stop status = s->step(m, &cycles);
    if (status != SH2_OK)
      return status;
    if (!cycles)
      return SH2_BAD_INPUT;
  }
  // Preserve the fractional board tick across 11.2896 MHz retirements.
  uint64_t elapsed = s->fraction + (uint64_t)cycles * m->smpc.hz;
  if (UINT64_MAX - edge < elapsed / 11289600)
    return SH2_CYCLE_OVERFLOW;
  m->now = edge;
  s->ready = edge + elapsed / 11289600;
  s->fraction = elapsed % 11289600;
  return SH2_OK;
}

// The state the firmware's own format leaves (observed with the Japanese 1.00
// firmware; not hardware-qualified): the 16-byte signature four times on the
// odd lanes, every other lane zero.
void sat_backup_format(sat_machine *m) {
  static const char signature[] = "BackUpRam Format";
  memset(m->backup, 0, sizeof m->backup);
  for (unsigned i = 0; i < 64; ++i)
    m->backup[i] = (uint8_t)signature[i & 15];
}

sh2_stop sat_run(sat_machine *m, uint64_t budget) {
  while (budget--) {
    m->unit = "scheduler";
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
    uint64_t cd_edge = m->cd ? m->cd->due : 0;
    if (m->cd && m->cd->report_due && (!cd_edge || m->cd->report_due < cd_edge))
      cd_edge = m->cd->report_due;
    if (m->cd && m->cd->sector_due && (!cd_edge || m->cd->sector_due < cd_edge))
      cd_edge = m->cd->sector_due;
    uint64_t dsp = m->dsp.due;
    sat_audio *s = &m->audio;
    unsigned level = s->step && s->started ? audio_irq(m) : 0;
    if (s->step && !m->sound_held && (!s->started || !s->stopped || level)) {
      uint64_t edge = s->started && s->ready > m->now ? s->ready : m->now;
      if (edge <= due && (!next || edge <= when) && (!transfer || edge <= m->dma.due) &&
          (!m->command || edge < m->command_due) && (!m->video || edge < sat_video_due(m->video)) &&
          (!cd_edge || edge < cd_edge) && (!dsp || edge < dsp)) {
        m->unit = "sound";
        sh2_stop status = audio_edge(m, edge, level);
        if (status != SH2_OK)
          return status;
        continue;
      }
    }
    if (dsp && dsp <= due && (!next || dsp <= when) && (!transfer || dsp <= m->dma.due) &&
        (!m->command || dsp <= m->command_due) && (!m->video || dsp <= sat_video_due(m->video)) &&
        (!cd_edge || dsp <= cd_edge)) {
      m->unit = "dsp";
      if (dsp == UINT64_MAX)
        return SH2_CYCLE_OVERFLOW;
      if (!m->dsp.active || m->dsp.pc >= m->dsp.active->count)
        return SH2_MISSING;
      if (m->dsp.dma_count) {
        sh2_stop result = dsp_transfer(m);
        if (result != SH2_OK)
          return result;
        continue;
      }
      // A program upload can invalidate a previously compiled entry.
      // Compare only the fetched word. A write to retired code is legal.
      if (m->dsp.program[m->dsp.pc] != m->dsp.active->words[m->dsp.pc])
        return SH2_CHANGED;
      m->now = dsp;
      ++m->dsp.due;
      m->dsp.active->step(&m->dsp);
      continue;
    }
    if (cd_edge) {
      uint64_t edge = cd_edge;
      if (edge <= due && (!next || edge <= when) && (!transfer || edge <= m->dma.due) &&
          (!m->command || edge <= m->command_due) &&
          (!m->video || edge <= sat_video_due(m->video))) {
        m->unit = "cd";
        if (edge != m->cd->due) {
          sh2_stop status = edge == m->cd->sector_due ? sat_cd_edge(m->cd) : sat_cd_report(m->cd);
          if (status != SH2_OK)
            return status;
          m->now = edge;
          continue;
        }
        m->now = edge;
        m->cd->due = 0;
        m->cd->hirq |= m->cd->response;
        m->cd->response = 0;
        continue;
      }
    }
    if (device && (!next || due <= when) && (!transfer || due <= m->dma.due) &&
        (!m->command || due < m->command_due) && (!m->video || due <= sat_video_due(m->video))) {
      m->unit = "timer";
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
        m->unit = "video";
        sh2_stop result = sat_video_edge(m->video);
        if (result != SH2_OK)
          return result;
        m->now = edge;
        sat_arbitrate(m, m->video->signals);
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
        if (m->busy_until[bank(sat_ram(m, m->dma.dst, 4) ? m->dma.dst : m->dma.src)] > m->dma.due)
          return SH2_TIMING_UNAVAILABLE;
        if (UINT64_MAX - m->dma.due < m->dma_occupancy)
          return SH2_CYCLE_OVERFLOW;
      }
      if (m->dma.finishing && UINT64_MAX - m->dma.due < m->scu_ticks)
        return SH2_CYCLE_OVERFLOW;
      if (m->dma.remaining && m->dma.due == UINT64_MAX)
        return SH2_CYCLE_OVERFLOW;
      m->unit = "dma";
      sh2_stop result = dma_edge(m);
      if (result != SH2_OK)
        return result;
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
    m->unit = "sh2";
    sh2_stop status = issue(next, when);
    if (status != SH2_OK)
      return status;
  }
  return SH2_BUDGET;
}
