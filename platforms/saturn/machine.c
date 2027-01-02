#include "cd.h"
#include "internal.h"
#include "sound.h"
#include "synth.h"
#include "video.h"
#include <stddef.h>
#include <string.h>

int32_t sh2_side;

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
  if (m->expansion && address - SAT_EXPANSION < SAT_EXPANSION_SIZE)
    return m->expansion + (address - SAT_EXPANSION);
  return NULL;
}

// The address on the external bus: 27 bits, whether the CPU's area is cached or not. Titles compute
// table addresses with junk in the two bits above.
uint32_t sat_physical(uint32_t a) { return a < 0x40000000u ? a & 0x07ffffffu : a; }
static uint32_t physical(uint32_t a) { return sat_physical(a); }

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

// A word of memory changed outside the inner loop: whoever waits on it looks again.
void sat_changed(sat_machine *m, const uint8_t *p, unsigned width) {
  for (unsigned id = 0; id < 2; ++id)
    if (m->idle[id].valid)
      for (unsigned i = 0; i < m->idle[id].count; ++i)
        if (m->idle[id].seen[i] < p + width && p < m->idle[id].seen[i] + 4)
          m->idle[id].valid = 0;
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
    m->sound_play[slot].phase += (sample_at(m->now) - sample_at(m->sound_play[slot].since)) * step;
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
  unsigned mode = regs[1] >> 5 & 3, start = sat_read_be(regs + 4, 2),
           end = sat_read_be(regs + 6, 2);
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

sh2_stop sat_ignore(sat_machine *m, uint32_t address, int write, uint32_t *value) {
  if (!m->ignored++) {
    m->ignored_address = address;
    m->ignored_pc = m->chip[0].cpu.pc;
  }
  if (!write)
    *value = 0;
  return SH2_OK;
}

sh2_stop sat_sound(sat_machine *m, uint32_t address, unsigned width, int write, uint32_t *value) {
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
      if (m->synth) // what was heard so far used the old value
        sat_synth_run(m->synth, m, sample_at(m->now));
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
        if (m->synth)
          sat_synth_keys(m->synth, keys);
      }
    } else
      *value = sat_read_be(regs + off, width);
  } else if (address - 0x05b00400u <= sizeof m->sound_control - width) {
    uint8_t *p = m->sound_control + (address - 0x05b00400u);
    timers_run(m);
    if (write && m->synth && address - 0x05b00400u < 2)
      sat_synth_run(m->synth, m, sample_at(m->now));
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
  } else if (address - 0x05b00000u < 0xee4) {
    // Gaps, and the effect processor's inputs and outputs from 0x100e80: the
    // listener that plays the sound has those, the machine does not.
    return sat_ignore(m, address, write, value);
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
  return sat_sound(m, address + 0x05a00000u, width, write, value) == SH2_OK;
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
    sh2_stop status = sat_sound(m, address, width, write, value);
    if (status != SH2_OK)
      return status;
  } else if (address == 0x04ffffff && width == 1 && !write) {
    *value = m->expansion ? 0x5c : 255; // CS1 identification port: 4 MiB, or nothing installed.
  } else if (address - SAT_BACKUP < 2 * SAT_BACKUP_SIZE) {
    // The memory answers on the odd bytes, the even ones float.
    uint32_t whole = 0;
    for (unsigned i = 0; i < width; ++i) {
      uint8_t *lane = &m->backup[(address + i - SAT_BACKUP) / 2];
      const unsigned odd = (address + i) & 1, shift = 8 * (width - 1 - i);
      if (write && odd)
        *lane = (uint8_t)(*value >> shift);
      whole |= (odd ? *lane : 255u) << shift;
    }
    if (!write)
      *value = whole;
  } else if ((address & 0x1fffffffu) - 0x100000u < 128 && address < 0x40000000u) {
    if (width != 1 || c->id != SAT_MASTER)
      return SH2_BUS_ERROR;
    sh2_stop result = sat_smpc(m, address & 127, write, value);
    if (result != SH2_OK)
      return result;
  } else if (address == SAT_TO_SLAVE || address == SAT_TO_MASTER) {
    unsigned target = address == SAT_TO_SLAVE ? SAT_SLAVE : SAT_MASTER;
    sat_chip *peer = &m->chip[target];
    if (!write)
      return sat_ignore(m, address, 0, value);
    if (peer->held)
      return SH2_OK; // nobody there to notice
    m->close = m->now + SAT_CLOSE;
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
  } else if (m->cd && (address == SAT_CD_DATA || address == SAT_CD_PIO ||
                       (address >= SAT_HIRQ && address <= SAT_CR1 + 12))) {
    if (write && m->dma.from_cd && (m->dma.remaining || m->dma.finishing))
      return SH2_BUS_ERROR;
    int commit = write && address == SAT_CR1 + 12 && m->cd->latency;
    if (commit && UINT64_MAX - m->now < m->cd->latency)
      return SH2_CYCLE_OVERFLOW;
    int play = write && address == SAT_CR1 + 12 &&
               ((m->cd->cr[0] >> 8) == 16 || (m->cd->cr[0] >> 8) == 0x74);
    if (play && UINT64_MAX - m->now < (uint64_t)m->cd->latency + m->smpc.hz / 75)
      return SH2_CYCLE_OVERFLOW;
    uint16_t pending = m->cd->disc ? m->cd->hirq : 0;
    sh2_stop result = sat_cd_bus(m->cd, address, width, write, value);
    if (result != SH2_OK)
      return result;
    if (play && m->cd->stop_fad) {
      m->cd->period = m->cd->step ? m->cd->step : m->smpc.hz / sat_cd_rate(m->cd);
      m->cd->sector_due = m->now + m->cd->latency + m->cd->period;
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
  } else if (!source || (write && !bytes)) {
    // Nothing there, or ROM: the bus completes anyway. The lines of the expansion slot float high.
    if (address >= 0x40000000u)
      return SH2_BUS_ERROR;
    (void)sat_ignore(m, original, write, value);
    if (!write && address - SAT_ABUS < 0x03900000u)
      *value = sh2_mask(width);
  } else if (c->line_valid && original - SAT_HIGH < sizeof c->line) {
    if (write || c->unknown_visibility)
      return SH2_BUS_ERROR;
    *value = sat_read_be(c->line + (original - SAT_HIGH), width);
  } else if (write) {
    uint8_t *hit = sat_hit(c, original, 1);
    if (hit)
      sat_write_be(hit, width, *value);
    sat_write_be(bytes, width, *value);
    sat_changed(m, bytes, width);
  } else
    *value = sat_read_be(sat_cached(c, original, source, 0), width);
  if (original < 0x40000000u)
    sat_data_cycle(c, original, width, write, *value);
  if (m->trace)
    m->trace(m->observer, m->now, c->id, original, width, write, *value & sh2_mask(width));
  return SH2_OK;
}

static int dynamic_code(const sat_machine *m, uint32_t image) {
  // The producer numbers them in one run.
  return m->dynamic_count && image - m->dynamic[0].image < m->dynamic_count;
}

static int firmware_code(const sat_chip *c, uint32_t image) {
  const sat_machine *m = c->board;
  return m->rom && m->firmware_image && image &&
         (image == m->firmware_image || (m->stage_entries && image <= m->stage_entries[0]) ||
          dynamic_code(m, image));
}

// Identifies which dynamic image live Work RAM at `pc` is an exact copy of
// (ADR 0385, after ADR 0223): an anchor of live bytes at the PC, every
// occurrence in a candidate extended both ways while bytes stay equal, at
// least SAT_MIN_RUN bytes, the PC on an even source offset. The longest run
// wins. Equal runs hold the same bytes, so any of them runs the same code: the first
// that is not among the `tried` ones, which did not compile the PC (ADR 0424).
int sat_identify(const sat_dynamic *dynamic, unsigned count, const uint8_t *low,
                 const uint8_t *high, uint32_t pc, const uint32_t *tried_image,
                 const uint32_t *tried_base, unsigned tried, uint32_t *image, uint32_t *base) {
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
  for (unsigned d = 0; d < count; ++d) {
    const sat_dynamic *x = &dynamic[d];
    unsigned occurrences = 0;
    for (uint32_t p = 0; x->size >= SAT_ANCHOR && p <= x->size - SAT_ANCHOR; ++p) {
      if (x->bytes[p] != ram[anchor] || memcmp(x->bytes + p, ram + anchor, SAT_ANCHOR))
        continue;
      if (++occurrences > SAT_MAX_OCCURRENCES)
        break;
      // Source offset of the PC under this occurrence.
      if (at - anchor > x->size - p)
        continue;
      uint32_t offset = p + (at - anchor);
      // The source may begin below the RAM: a title or the firmware copies a part from its middle.
      if ((offset & 1u) || offset >= x->size || offset > pc)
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
      if (b & 3u) // literal pools were admitted for a word-aligned base
        continue;
      if (run <= best)
        continue;
      unsigned k = 0;
      while (k < tried && (tried_image[k] != x->image || tried_base[k] != b))
        ++k;
      if (k == tried)
        best = run, found = x->image, found_base = b;
    }
  }
  if (!best)
    return 0;
  *image = found;
  *base = found_base;
  return 1;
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
  const uint32_t at[2] = {first, second};
  uint32_t *to[2] = {a, b};
  const uint8_t *from[2];
  for (unsigned i = 0; i < 2; ++i) { // both or neither: nothing is read twice
    from[i] = sat_source(m, physical(at[i]), width);
    // A title multiplies with a stray pointer. Below the slot no read but the SMPC's has an effect,
    // so it is answered like any other.
    const uint32_t x = physical(at[i]);
    if (!from[i] && (x >= 0x01000000u || x - 0x100000u < 128))
      return SH2_PAIR_UNAVAILABLE;
  }
  for (unsigned i = 0; i < 2; ++i) {
    if (!from[i]) {
      if (sat_bus(c, at[i], width, 0, to[i]) != SH2_OK)
        return SH2_BUS_ERROR;
      continue;
    }
    *to[i] = sat_read_be(sat_cached(c, at[i], from[i], 0), width);
    if (m->trace)
      m->trace(m->observer, m->now, c->id, at[i], width, 0, *to[i]);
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
  sat_changed(m, p, 1);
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
  sat_changed(m, sr, 4);
  sat_changed(m, pc, 4);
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
    if (!v[i].image || !v[i].entry || (v[i].entry & 1) || v[i].stack_top != stack - i * 4096 ||
        v[i].vbr != vbr + i * 1024)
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
  // Beats are longwords where source, target and length allow it.
  const int port = !m->dma.from_cd && m->dma.src == SAT_CD_DATA;
  const unsigned odd = port ? 0 : m->dma.src | m->dma.dst | m->dma.remaining;
  const unsigned w = m->dma.from_cd || !(odd & 3) ? 4 : odd & 1 ? 1 : 2;
  // Every beat waits for its video memory slot before it reads.
  if (m->video && !sat_ram(m, m->dma.dst, w)) {
    const uint64_t grant = sat_video_grant(m->video, m->dma.dst, m->dma.due);
    if (grant > m->dma.due) {
      if (UINT64_MAX - grant < m->dma.remaining + 1ull + m->scu_ticks)
        return SH2_CYCLE_OVERFLOW;
      m->now = m->dma.due;
      m->dma.due = grant;
      return SH2_OK;
    }
  }
  const uint8_t *source = m->dma.from_cd
                              ? m->cd->sector + (m->cd->buffered->length - m->dma.remaining)
                          : port ? NULL
                                 : sat_source(m, m->dma.src, w);
  uint32_t value = 0;
  if (source)
    value = sat_read_be(source, w);
  else if (port) {
    // The data port gives a transfer's words in order; past its end there is nothing.
    if (sat_cd_bus(m->cd, SAT_CD_DATA, 4, 0, &value) != SH2_OK)
      (void)sat_ignore(m, SAT_CD_DATA, 0, &value);
  } else {
    sh2_stop result = SH2_BUS_ERROR;
    if (m->dma.src - 0x05a00000u < 0x00200000u)
      result = sat_sound(m, m->dma.src, w, 0, &value);
    else if (m->video) {
      const uint64_t grant = sat_video_grant(m->video, m->dma.src, m->dma.due);
      if (grant > m->dma.due) {
        m->now = m->dma.due;
        m->dma.due = grant;
        return SH2_OK;
      }
      result = sat_video_bus(m->video, m->dma.due, m->dma.src, w, 0, &value);
    }
    if (result != SH2_OK)
      return result;
  }
  uint8_t *target = sat_ram(m, m->dma.dst, w);
  if (target) {
    sat_write_be(target, w, value);
    sat_changed(m, target, w);
  } else if (m->dma.dst - 0x05a00000u < 0x00200000u) {
    if (sat_sound(m, m->dma.dst, w, 1, &value) != SH2_OK)
      return SH2_BUS_ERROR;
  } else {
    if (!m->video)
      return SH2_BUS_ERROR;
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
  if (!m->dma.from_cd && !port && m->dma.read_step)
    m->dma.src += w;
  m->dma.dst += w == 4 ? m->dma.stride : w;
  m->dma.remaining -= m->dma.remaining < w ? m->dma.remaining : w;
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
  // Optional board convention. Interrupts are sampled after the slot (SH7604 manual 4.6.1), the
  // on-chip ones too, leaving the request latched. A break stays strict.
  if (m->defer_slot_irq && c->cpu.pending && !c->io.breakpoint) {
    c->cpu.irq_level = 0;
    c->cpu.irq_vector = 0;
    c->internal_irq = 0;
    return;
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
                s->image < m->stage_entries[0] && !s->pending && !taking_irq && !s->reset &&
                !s->nmi && !s->address_error && !s->dma_error && !s->sleeping && !planned &&
                m->stage_entries[s->image] == s->pc;
  if (advance)
    ++s->image;
  // Under a dynamic image the static stage still advances at its guest-
  // selected entry, so a later return lands in the current stage.
  if (m->stage_entries && next->id == SAT_MASTER && dynamic_code(m, s->image) &&
      next->stage_image && next->stage_image < m->stage_entries[0] && !s->pending && !taking_irq &&
      !s->reset && !s->nmi && !s->address_error && !s->dma_error && !s->sleeping && !planned &&
      m->stage_entries[next->stage_image] == s->pc)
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
  // image, or one identified now by its live bytes (ADR 0385). Never under a
  // delay slot, after an access, or at an exception entry or reset.
  if ((status == SH2_MISSING || status == SH2_CHANGED) && m->dynamic_count && !attempt.accessed &&
      !attempt.video_retry && !attempt.collision && !original.pending && !taking_irq &&
      !resetting && !nmi && !planned) {
    uint32_t try_image[SAT_BINDINGS + 2 + SAT_CANDIDATES],
        try_base[SAT_BINDINGS + 2 + SAT_CANDIDATES];
    unsigned tries = 0;
    int from_dynamic = dynamic_code(m, image);
    if (from_dynamic && next->stage_image) {
      // The static stage, advanced when the guest selects its entry.
      uint32_t stage = next->stage_image;
      // The slave keeps the stage it was released into.
      if (next->id == SAT_MASTER && m->stage_entries && stage < m->stage_entries[0] &&
          m->stage_entries[stage] == pc) {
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
    int selected = 0;
    unsigned identified = 0;
    for (unsigned k = 0; !selected; ++k) {
      if (k == tries) {
        // Identification scans the candidates: only after every cheap choice failed.
        uint32_t found_image = 0, found_base = 0;
        if (identified++ == SAT_CANDIDATES ||
            !sat_identify(m->dynamic, m->dynamic_count, m->low, m->high, pc, try_image, try_base,
                          tries, &found_image, &found_base))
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
    sat_chip_standby(next);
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
    } else if (s->irq_vector >= 0x49 && s->irq_vector <= SAT_DMA_END) {
      // One status bit a level, whether an earlier transfer or the last one set it.
      const unsigned n = SAT_DMA_END - s->irq_vector;
      m->completed_dma &= ~(0x800u >> n);
      if (n == m->dma.level)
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

// A title clears the sound memory while its driver still runs, and only then loads another one and
// resets the processor. Memory of zeros is a program of one instruction, ORI.B #0,D0, whatever was
// compiled for the place before.
static int cleared(const sat_machine *m, uint32_t pc) {
  return !(pc & 1) && pc <= sizeof m->sound_ram - 4 && !sat_read_be(m->sound_ram + pc, 4);
}

// Without a first stack and a first instruction there is no sound program: the title wiped it, and
// the processor is lost among what lies there until the title resets it. That time passes and
// nothing else.
static int wiped(const sat_machine *m) {
  return !sat_read_be(m->sound_ram, 4) && !sat_read_be(m->sound_ram + 4, 4);
}

static sh2_stop audio_edge(sat_machine *m, uint64_t edge, unsigned level) {
  sat_audio *s = &m->audio;
  if (!s->started) {
    *s = (sat_audio){.step = s->step, .started = 1, .ready = edge, .sr = 0x2700};
    s->a[7] = sat_read_be(m->sound_ram, 4);
    s->pc = sat_read_be(m->sound_ram + 4, 4);
  }
  unsigned cycles = 0;
  m->now = edge; // what the instruction accesses is sampled when it issues
  if (level) {
    uint32_t sp = (s->sr & 0x2000 ? s->a[7] : s->usp) - 6;
    uint32_t target = sat_read_be(m->sound_ram + (24 + level) * 4, 4);
    if ((sp | target) & 1 || sp > sizeof m->sound_ram - 6 || target >= sizeof m->sound_ram) {
      if (!wiped(m))
        return SH2_BUS_ERROR;
    } else {
      sat_write_be(m->sound_ram + sp, 2, s->sr);
      sat_write_be(m->sound_ram + sp + 2, 4, s->pc);
      if (!(s->sr & 0x2000))
        s->usp = s->a[7];
      s->a[7] = sp;
      s->pc = target;
      s->sr = (uint16_t)(0x2000u | (level << 8) | (s->sr & 31u));
      s->stopped = 0;
    }
    cycles = 44;
  } else {
    sh2_stop status = s->step(m, &cycles);
    if (status != SH2_OK && wiped(m)) {
      cycles = 1024; // nobody waits for it, so it need not be asked often
      status = SH2_OK;
    } else if ((status == SH2_MISSING || status == SH2_CHANGED) && cleared(m, s->pc)) {
      const uint32_t low = s->d[0] & 255u;
      s->sr = (uint16_t)((s->sr & ~15u) | (low >> 7) << 3 | (unsigned)!low << 2);
      s->pc += 4;
      cycles = 8;
      status = SH2_OK;
    }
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

// ---- The inner loop (ADR 0391) ----
// Between two events nothing but the SH-2s runs, and an instruction that only
// touches memory cannot create one. Such a stretch needs neither a new choice
// of processor state nor the interrupt inputs again. Whatever is not plain
// (a device access, an exception, an image to select) is left, with no effect
// taken, to the reference scheduler below, which this loop never replaces.

// ROM and Work RAM, by the CPU's own address. Not devices, arrays or registers.
static inline uint8_t *plain(sat_machine *m, uint32_t address, unsigned width, int write) {
  if ((address & (width - 1)) || address >= 0x40000000u)
    return NULL;
  uint32_t a = physical(address);
  if (a - SAT_HIGH < SAT_HIGH_WINDOW)
    return m->high + ((a - SAT_HIGH) & (SAT_SIZE - 1));
  if (a - SAT_LOW < SAT_SIZE)
    return m->low + (a - SAT_LOW);
  if (m->expansion && a - SAT_EXPANSION < SAT_EXPANSION_SIZE)
    return m->expansion + (a - SAT_EXPANSION);
  if (!write && m->rom && a < SAT_ROM_SIZE)
    return (uint8_t *)(uintptr_t)(m->rom + a);
  return NULL;
}

static inline int way_of(const sat_cache *k, uint32_t address) {
  if (!(k->ccr & 1) || address >= 0x20000000u)
    return -1;
  unsigned set = (address >> 4) & 63;
  uint32_t tag = (address & 0x1ffffc00u) | 4;
  for (unsigned way = (k->ccr & 8) ? 2 : 0; way < 4; ++way)
    if (k->tags[way][set] == tag)
      return (int)way;
  return -1;
}

static inline uint32_t big(const uint8_t *p, unsigned width) {
  return width == 4   ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
         : width == 2 ? (uint32_t)p[0] << 8 | p[1]
                      : p[0];
}

static inline void put_big(uint8_t *p, unsigned width, uint32_t v) {
  if (width == 4) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
  } else if (width == 2) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
  } else
    p[0] = (uint8_t)v;
}

static void restless(sat_machine *m, unsigned id) {
  m->idle[id].valid = 0;
  m->idle[id].cool = 8;
}

// Notes a word a possible waiting loop depends on.
static inline void note(sat_chip *c, const uint8_t *p) {
  sat_machine *m = c->board;
  if (!m->idle[c->id].valid)
    return;
  const uint8_t *word = p - ((uintptr_t)p & 3u);
  unsigned n = m->idle[c->id].count;
  for (unsigned i = 0; i < n; ++i)
    if (m->idle[c->id].seen[i] == word)
      return;
  if (n == sizeof m->idle[0].seen / sizeof *m->idle[0].seen) {
    restless(m, c->id);
    m->idle[c->id].cool = 32;
    return;
  }
  m->idle[c->id].seen[n] = word;
  m->idle[c->id].count = n + 1;
}

// A write by `c`. False when a waiting CPU depends on the word: it must first
// be brought up to this moment.
static inline int written(sat_chip *c, const uint8_t *p) {
  sat_machine *m = c->board;
  unsigned other = c->id ^ 1;
  m->idle[c->id].valid = 0;
  if (!m->idle[other].valid)
    return 1;
  const uint8_t *word = p - ((uintptr_t)p & 3u);
  for (unsigned i = 0; i < m->idle[other].count; ++i)
    if (m->idle[other].seen[i] == word) {
      if (m->idle[other].parked) {
        m->wake = 1;
        return 0;
      }
      m->idle[other].valid = 0;
      return 1;
    }
  return 1;
}

static int plain_matches(void *ctx, uint32_t image, uint32_t pc, uint16_t word) {
  sat_chip *c = ctx;
  (void)image;
  sat_cache *k = &c->io.cache;
  // The next instruction is mostly in the same line of the cache.
  const unsigned set = (pc >> 4) & 63;
  if (pc >> 4 == c->fetched && (k->ccr & 1) && (!(k->ccr & 8) || c->fetched_way >= 2) &&
      k->tags[c->fetched_way][set] == ((pc & 0x1ffffc00u) | 4) && pc < 0x20000000u) {
    if (big(k->bytes + c->fetched_way * 1024 + (pc & 1023), 2) != word)
      return 0;
    k->lru[set] = (k->lru[set] & sh2_lru_keep[c->fetched_way]) | sh2_lru_put[c->fetched_way];
    return 1;
  }
  uint8_t *p = plain(c->board, pc, 2, 0);
  if (!p)
    return 0;
  int way = way_of(k, pc);
  if (way >= 0) {
    if (big(k->bytes + way * 1024 + (pc & 1023), 2) != word)
      return 0;
    k->lru[set] = (k->lru[set] & sh2_lru_keep[way]) | sh2_lru_put[way];
    c->fetched = pc >> 4;
    c->fetched_way = (unsigned)way;
    return 1; // its own cache: no other master can change it
  }
  if (big(p, 2) != word)
    return 0;
  if (pc < 0x20000000u && (k->ccr & 3) == 1)
    restless(c->board, c->id); // a line is replaced
  note(c, p);
  (void)sat_cached(c, pc, p, 1);
  return 1;
}

// Device accesses that change nothing for anybody else, nor when anything happens. What they
// read moves only at an event, which ends the stretch: a loop that polls it is a waiting one.
// (The SCU's transfer status is the exception: beats run inside a stretch.)
static int quiet_device(sat_chip *c, uint32_t address, unsigned width, int write, uint32_t *value) {
  sat_machine *m = c->board;
  const uint32_t a = physical(address);
  if (address - 0x20000000u >= 0x08000000u || (address & (width - 1)))
    return 0;
  if (m->cd && a - SAT_CD_DATA < 0x80000) {
    sat_cd *cd = m->cd;
    if (write)
      return 0;
    if (a == SAT_CD_DATA) { // its last word raises an interrupt
      if (cd->put || !cd->buffered || cd->consumed > cd->buffered->length ||
          cd->buffered->length - cd->consumed <= width)
        return 0;
      restless(m, c->id);
    } else if (a != SAT_HIRQ && (a < SAT_CR1 || a > SAT_CR1 + 12))
      return 0;
    return sat_cd_bus(cd, a, width, 0, value) == SH2_OK;
  }
  if (a == SAT_TVMD + 4 && width == 2 && !write)
    return sat_video_bus(m->video, m->now, a, width, 0, value) == SH2_OK;
  if (a - SAT_V1 < sizeof m->video->v1 || a - SAT_FB < sizeof m->video->fb[0] ||
      (width > 1 && a - SAT_CRAM < sizeof m->video->cram)) {
    restless(m, c->id);
    return sat_video_bus(m->video, m->now, a, width, write, value) == SH2_OK;
  }
  if (a == SAT_SCU + 0x7c && width == 4 && !write && c->id == SAT_MASTER) {
    restless(m, c->id);
    return sat_scu(m, 0x7c, 4, 0, value) == SH2_OK;
  }
  return 0;
}

static sh2_stop plain_bus(void *ctx, uint32_t address, unsigned width, int write, uint32_t *value) {
  sat_chip *c = ctx;
  uint8_t *p = plain(c->board, address, width, write);
  if (!p) {
    // The cache's own memory and the divider belong to this CPU alone and answer at once. What
    // they hold is no part of what a waiting loop compares, so writing them ends one.
    if (address - 0xc0000000u < 4096 && !(address & (width - 1))) {
      if (write)
        restless(c->board, c->id);
      return sat_array(c, address, width, write, value);
    }
    if (address - 0xffffff00u < 0x40 && width == 4 && !(address & 3) && !(c->io.dvcr & 2) &&
        ((address & 31) < 8 || (address & 31) >= 16)) {
      if (write)
        restless(c->board, c->id);
      return sat_register(c, address & 511, width, write, value);
    }
    // The timer status, which waiting CPUs poll. Its flags only change at an
    // event, and reading it again changes nothing.
    if (address == 0xfffffe11u && width == 1 && !write && c->io.configured) {
      *value = c->io.seen = c->io.flags;
      return SH2_OK;
    }
    if (quiet_device(c, address, width, write, value)) {
      if (c->io.waits_enabled)
        c->io.wait = (c->io.wcr >> (2 * ((address >> 25) & 3))) & 3;
      return SH2_OK;
    }
    return SH2_BUS_ERROR; // no effect taken: the reference path runs it
  }
  sat_cache *k = &c->io.cache;
  int way = way_of(k, address);
  uint8_t *line = way >= 0 ? k->bytes + way * 1024 + (address & 1023) : NULL;
  if (write) {
    uint32_t v = *value & sh2_mask(width);
    if (big(p, width) != v || (line && big(line, width) != v)) {
      if (!written(c, p))
        return SH2_BUS_ERROR;
    } else
      note(c, p);
  } else if (!line) {
    if (address < 0x20000000u && (k->ccr & 5) == 1)
      restless(c->board, c->id);
    note(c, p);
  }
  if (line) {
    uint8_t *lru = &k->lru[(address >> 4) & 63];
    *lru = (*lru & sh2_lru_keep[way]) | sh2_lru_put[way];
  }
  if (write) {
    if (line)
      put_big(line, width, *value);
    put_big(p, width, *value);
  } else
    *value = line ? big(line, width) : big(sat_cached(c, address, p, 0), width);
  if (c->io.waits_enabled)
    c->io.wait = (c->io.wcr >> (2 * ((address >> 25) & 3))) & 3;
  return SH2_OK;
}

static sh2_stop plain_update(void *ctx, uint32_t address, uint8_t keep, uint8_t flip, int locked,
                             uint8_t *old) {
  sat_chip *c = ctx;
  uint8_t *p = plain(c->board, address, 1, 1);
  return p && written(c, p) ? update(ctx, address, keep, flip, locked, old)
                            : SH2_UPDATE_UNAVAILABLE;
}

static sh2_stop plain_pair(void *ctx, uint32_t first, uint32_t second, unsigned width, uint32_t *a,
                           uint32_t *b) {
  restless(((sat_chip *)ctx)->board, ((sat_chip *)ctx)->id);
  return pair(ctx, first, second, width, a, b);
}

static sh2_stop plain_frame(void *ctx, const sh2_frame *f, uint32_t *handler) {
  (void)ctx, (void)f, (void)handler;
  return SH2_FRAME_ERROR;
}

// Does a waiting CPU depend on this word?
static int awaited(const sat_machine *m, const uint8_t *word) {
  for (unsigned id = 0; id < 2; ++id)
    if (word && m->idle[id].parked)
      for (unsigned i = 0; i < m->idle[id].count; ++i)
        if (m->idle[id].seen[i] == word)
          return 1;
  return 0;
}

static inline void earlier(uint64_t *t, uint64_t at) {
  if (at < *t)
    *t = at;
}

// Whether the loop at `head` only counts its turns in register `n`: a straight
// run of at most 16 instructions and a branch back, whose instructions use the
// register for nothing but adding a constant to it.
static int counts(sat_machine *m, uint32_t head, unsigned n) {
  if (!n) // an operand of too many forms
    return 0;
  for (uint32_t pc = head; pc < head + 32; pc += 2) {
    const uint8_t *p = plain(m, pc, 2, 0);
    if (!p)
      return 0;
    const unsigned w = big(p, 2), kind = w >> 12, high = w >> 8 & 15, low = w >> 4 & 15;
    const int branch = kind == 8 && (high & 9) == 9; // BT, BF and their delayed forms
    if (branch) {
      const uint8_t *slot = high & 4 ? plain(m, pc + 2, 2, 0) : NULL;
      if (slot && (slot[0] >> 4 != 7)) // only an addition is looked at there
        return 0;
      return pc + 4 + 2 * (uint32_t)(int8_t)(w & 255) == head;
    }
    if (kind == 7 || kind == 12)
      continue;
    if (kind == 10 || kind == 11 || kind == 15 || (kind == 0 && (w & 15) < 4) ||
        (kind == 4 && (w & 15) == 11) || (kind == 0 && (w & 15) == 11))
      return 0; // another way out, or not an instruction
    if (kind == 8 ? low == n : high == n || (kind != 9 && kind != 13 && kind != 14 && low == n))
      return 0;
  }
  return 0;
}

// After one instruction: is the CPU back where it was, with nothing changed?
// Then every further turn is the same until an event or another CPU's write.
// A loop found at work is left alone for longer and longer.
static void leave_alone(sat_machine *m, unsigned id) {
  m->idle[id].valid = 0;
  m->idle[id].cool = 0;
  m->idle[id].busy = m->idle[id].busy < 31 ? 2 * m->idle[id].busy + 1 : 31;
  m->idle[id].skip = m->idle[id].busy;
}

static void turn(sat_chip *c) {
  sat_machine *m = c->board;
  sh2_state *s = &c->cpu;
  unsigned id = c->id;
  if (m->idle[id].valid) {
    const sh2_state *o = &m->idle[id].at;
    if (o->pc != s->pc) {
      if (m->idle[id].age <= 24)
        return;
    } else if (!memcmp(o, s, offsetof(sh2_state, cycles)) &&
               !memcmp(&o->deadline, &s->deadline, sizeof *s - offsetof(sh2_state, deadline))) {
      m->idle[id].cost = s->cycles - o->cycles;
      m->idle[id].period = m->idle[id].cost + m->idle[id].wait;
      m->idle[id].step = 0;
      m->idle[id].parked = 1;
      m->idle[id].busy = 0;
      return;
    } else {
      unsigned n = 0, differ = 0;
      for (unsigned i = 0; i < 16; ++i)
        if (o->r[i] != s->r[i])
          n = i, ++differ;
      if (differ == 1 && !memcmp(o->r + 16, s->r + 16, offsetof(sh2_state, cycles) - sizeof o->r) &&
          !memcmp(&o->deadline, &s->deadline, sizeof *s - offsetof(sh2_state, deadline)) &&
          counts(m, s->pc, n)) {
        m->idle[id].cost = s->cycles - o->cycles;
        m->idle[id].period = m->idle[id].cost + m->idle[id].wait;
        m->idle[id].counter = n;
        m->idle[id].step = s->r[n] - o->r[n];
        m->idle[id].parked = 1;
        m->idle[id].busy = 0;
        return;
      }
      leave_alone(m, id);
      return;
    }
  } else if (m->idle[id].cool) {
    leave_alone(m, id);
    return;
  }
  m->idle[id].at = *s;
  m->idle[id].valid = 1;
  m->idle[id].count = m->idle[id].age = 0;
  m->idle[id].wait = 0;
}

// Whole turns of a waiting loop that end by `time`, taken at once.
static void unpark(sat_chip *c, uint64_t time) {
  sat_machine *m = c->board;
  unsigned id = c->id;
  if (time > c->ready) {
    uint64_t turns = (time - c->ready) / m->idle[id].period;
    c->ready += turns * m->idle[id].period;
    c->cpu.cycles += turns * m->idle[id].cost;
    if (m->idle[id].step)
      c->cpu.r[m->idle[id].counter] += (uint32_t)turns * m->idle[id].step;
  }
  m->idle[id].parked = 0;
  // The next turn is measured from here.
  m->idle[id].at.cycles = c->cpu.cycles;
  memcpy(m->idle[id].at.r, c->cpu.r, sizeof c->cpu.r);
  m->idle[id].wait = 0;
  m->idle[id].age = 0;
}

// Runs what issues strictly before the next event: SH-2 instructions that
// touch only memory, and the sound CPU.
static sh2_stop stretch(sat_machine *m) {
  if (!m->video || m->dma_occupancy || m->busy_until[0] > m->now || m->busy_until[1] > m->now)
    return SH2_OK;
  uint64_t limit = sat_video_due(m->video);
  if (m->cd) {
    if (m->cd->due)
      earlier(&limit, m->cd->due);
    if (m->cd->report_due)
      earlier(&limit, m->cd->report_due);
    if (m->cd->sector_due)
      earlier(&limit, m->cd->sector_due);
  }
  if (m->dsp.due)
    earlier(&limit, m->dsp.due);
  if (m->command)
    earlier(&limit, m->command_due);
  if (m->dma.pending && m->dma.irq_due > m->now)
    earlier(&limit, m->dma.irq_due);
  for (unsigned n = 0; n < 3; ++n)
    if ((m->completed_dma & (0x800u >> n)) && m->completed_at[n] > m->now)
      earlier(&limit, m->completed_at[n]);
  int sound = m->audio.step && !m->sound_held;
  unsigned sound_level = 0;
  if (m->audio.step) {
    if (m->audio.started)
      sound_level = audio_irq(m);
    else if (sound)
      return SH2_OK;
    // The sound interrupt level follows the timers, sampled as time passes them.
    if (m->audio.started)
      earlier(&limit, m->sound_due);
  }
  sat_chip *run[2];
  unsigned count = 0, level[2] = {0, 0};
  uint32_t entry[2] = {1, 1}, staged[2] = {1, 1};
  for (unsigned i = 0; i < 2; ++i) {
    sat_chip *c = &m->chip[i];
    if (c->held)
      continue;
    sh2_state *s = &c->cpu;
    if (c->standby || s->reset || s->nmi || s->address_error || s->dma_error ||
        s->deadline_enabled || c->request.occupancy || c->unknown_visibility || c->unknown_wait ||
        c->line_valid || c->io.breakpoint || ((c->io.bbr | c->io.bbrb) & 12) || s->wait_states)
      return SH2_OK;
    earlier(&limit, sat_chip_quiet(c));
    if (s->sleeping) {
      uint64_t time;
      if (eligible(c, &time))
        return SH2_OK;
      continue;
    }
    if (!firmware_code(c, s->image))
      return SH2_OK;
    int pending = s->pending;
    s->pending = 0; // the level itself; the reference path decides on one under a slot
    inputs(c, m->now);
    s->pending = pending;
    level[count] = s->irq_level;
    s->irq_level = s->irq_vector = 0;
    if (c->id == SAT_MASTER && m->stage_entries) {
      if (s->image < m->stage_entries[0])
        entry[count] = m->stage_entries[s->image];
      if (dynamic_code(m, s->image) && c->stage_image && c->stage_image < m->stage_entries[0])
        staged[count] = m->stage_entries[c->stage_image];
    }
    run[count++] = c;
  }
  if (limit <= m->now)
    return SH2_OK;
  struct {
    sh2_stop (*bus)(void *, uint32_t, unsigned, int, uint32_t *);
    int (*matches)(void *, uint32_t, uint32_t, uint16_t);
    sh2_stop (*update)(void *, uint32_t, uint8_t, uint8_t, int, uint8_t *);
    sh2_stop (*pair)(void *, uint32_t, uint32_t, unsigned, uint32_t *, uint32_t *);
    sh2_stop (*frame)(void *, const sh2_frame *, uint32_t *);
  } old[2];
  for (unsigned i = 0; i < count; ++i) {
    sh2_state *s = &run[i]->cpu;
    old[i].bus = s->bus, old[i].matches = s->matches, old[i].update = s->update_byte;
    old[i].pair = s->read_pair, old[i].frame = s->frame;
    s->bus = plain_bus, s->matches = plain_matches, s->update_byte = plain_update;
    s->read_pair = plain_pair, s->frame = plain_frame;
  }
  const uint64_t base = m->now;
  uint64_t now = base, when = limit;
  // A CPU may run up to `lead` ahead of whoever is behind. One that got ahead and now needs more
  // than memory is held until everybody has reached its moment `hold`.
  // After a signal between them the processors talk through RAM, often by a word that changes twice
  // within the lead (Cotton 2's library deadlocked on that): nearly in step for a while.
  const int near = m->now < m->close && m->lead > SAT_NEAR;
  const uint64_t lead = near ? SAT_NEAR : m->lead;
  if (near)
    earlier(&limit, m->close);
  int held = -1;
  uint64_t hold = 0;
  sh2_stop result = SH2_OK;
  m->wake = 0;
  for (;;) {
    // The earlier of the CPUs that do not wait. The master goes first at a tie.
    int i = -1;
    when = held < 0 ? UINT64_MAX : hold;
    for (unsigned k = 0; k < count; ++k) {
      uint64_t t = run[k]->ready > base ? run[k]->ready : base;
      if (!m->idle[run[k]->id].parked && t < when)
        i = (int)k, when = t;
    }
    // DMA beats, which come every tick while one runs.
    uint64_t beat = UINT64_MAX;
    sat_chip *mover = NULL;
    for (unsigned k = 0; k < 2; ++k) {
      sat_chip *c = &m->chip[k];
      if (c->io.dma_due && !c->held && (c->io.dma_due > base ? c->io.dma_due : base) < beat)
        beat = c->io.dma_due > base ? c->io.dma_due : base, mover = c;
    }
    if (!m->dma.armed && (m->dma.remaining || m->dma.finishing) && m->dma.due < beat)
      beat = m->dma.due, mover = NULL;
    if (sound && (!m->audio.stopped || sound_level)) {
      // One that runs is due at its own time, however far ahead an SH-2 got. One that was stopped
      // wakes at the moment reached.
      const uint64_t reached = !m->audio.stopped ? base : now < when ? now : when;
      uint64_t edge = m->audio.ready > reached ? m->audio.ready : reached;
      if (edge < limit && edge <= when && edge <= beat) {
        int raised = m->sound_pending;
        m->unit = "sound";
        result = audio_edge(m, edge, sound_level);
        now = edge > now ? edge : now;
        if (result != SH2_OK)
          break;
        sound_level = audio_irq(m);
        if (m->sound_pending == raised)
          continue;
        limit = edge + 1; // it interrupts a CPU: nothing past this moment is known
        continue;
      }
    }
    if (beat < limit && beat <= when) {
      int waited = 0;
      if (mover)
        for (unsigned k = 0; k < 2; ++k)
          waited |= awaited(m, sat_ram(m, sat_physical(mover->io.channel[k].dst & ~3u), 4));
      else
        waited = awaited(m, sat_ram(m, m->dma.dst & ~3u, 4));
      if (waited) { // bring who waits for that word here first
        for (unsigned k = 0; k < count; ++k)
          if (m->idle[run[k]->id].parked)
            unpark(run[k], beat);
        continue;
      }
      const int last = !mover && m->dma.finishing;
      m->unit = mover ? "timer" : "dma";
      result = mover ? sat_chip_edge(mover, beat) : dma_edge(m);
      now = beat > now ? beat : now;
      if (result != SH2_OK)
        break;
      if (last || (mover && !mover->io.dma_due) || (mover && mover->cpu.dma_error))
        limit = beat + 1; // it is over, and may interrupt a CPU
      continue;
    }
    if (held >= 0 && i < 0 && when < limit) // everybody is there
      i = held, held = -1;
    const int ended = when >= limit;
    int leave = ended;
    if (leave)
      when = limit;
    else {
      sat_chip *c = run[i];
      sh2_state *s = &c->cpu;
      // An interrupt to take, or an image to select, is the reference path's.
      leave = (level[i] > ((s->sr >> 4) & 15u) && !s->inhibit) ||
              (!s->pending && (s->pc == entry[i] || s->pc == staged[i]));
      if (!leave) {
        // Until this moment the CPU has the machine to itself.
        uint64_t alone = limit;
        if (held >= 0)
          earlier(&alone, hold);
        for (unsigned k = 0; k < count; ++k)
          if ((int)k != i && !m->idle[run[k]->id].parked)
            earlier(&alone, (run[k]->ready > base ? run[k]->ready : base) + lead);
        if (sound && !m->audio.stopped)
          earlier(&alone, m->audio.ready + lead);
        if (beat != UINT64_MAX)
          earlier(&alone, beat + lead);
        const unsigned mask = level[i];
        // One instruction at a time where a lower SR.I would admit a pending level.
        const int single = mask != 0;
        sh2_stop status;
        uint64_t before;
        for (;;) {
          before = s->cycles;
          sh2_span span = {.until = before + (alone - when),
                           .hard = before + (lead ? limit - when : alone - when),
                           .single = single,
                           .last = UINT64_MAX,
                           .stop = {entry[i], staged[i]},
                           .wait = &c->io.wait,
                           .cache = &c->io.cache,
                           .turns = m->idle[c->id].skip};
          if (c->io.waits_enabled)
            for (unsigned k = 0; k < 4; ++k)
              span.line_wait[k] = (c->io.wcr >> 2 * k) & 3;
          c->io.wait = 0;
          // MISSING, CHANGED and every refused access come back before any effect.
          status = sh2_burst(s, &span);
          if (status == SH2_SLEEPING) {
            when += span.last - before;
            m->idle[c->id].wait += span.waited;
            before = span.last - span.waited;
            break;
          }
          if (span.last != UINT64_MAX) {
            now = when + (span.last - before) > now ? when + (span.last - before) : now;
            c->ready = when + (s->cycles - before) + span.waited;
            when = c->ready;
            m->idle[c->id].wait += span.waited;
            ++m->idle[c->id].age;
          }
          m->idle[c->id].skip = span.turns;
          if (status != SH2_BUDGET)
            break;
          if (!s->pending && s->pc <= span.from && !span.turns) {
            turn(c);
            if (m->idle[c->id].parked)
              break;
          }
          if (when >= alone || (mask > ((s->sr >> 4) & 15u) && !s->inhibit) ||
              (!s->pending && (s->pc == entry[i] || s->pc == staged[i])))
            break;
        }
        if (status == SH2_BUDGET)
          continue;
        if (status == SH2_SLEEPING) {
          now = when > now ? when : now;
          c->ready = when + (s->cycles - before) + c->io.wait;
          if ((c->io.sbycr & 128) && !(c->io.wtcsr & 32))
            sat_chip_standby(c);
          limit = when + 1; // it may already have its wake-up
          if (held == (int)count - 1)
            held = i;
          run[i] = run[--count];
          s->bus = old[i].bus, s->matches = old[i].matches, s->update_byte = old[i].update;
          s->read_pair = old[i].pair, s->frame = old[i].frame;
          old[i] = old[count];
          level[i] = level[count], entry[i] = entry[count], staged[i] = staged[count];
          continue;
        }
        leave = 1;
      }
      if (lead && i != held) {
        int behind = beat < when || (sound && !m->audio.stopped && m->audio.ready < when);
        for (unsigned k = 0; k < count; ++k)
          behind |= (int)k != i && !m->idle[run[k]->id].parked && run[k]->ready < when;
        if (behind) {
          held = i;
          hold = when;
          continue;
        }
      }
    }
    // Whoever waits is behind. Bring it here first; it then runs up to this
    // moment, and what stopped the loop comes up again.
    m->wake = 0;
    int waited = 0;
    for (unsigned k = 0; k < count; ++k)
      if (m->idle[run[k]->id].parked) {
        unpark(run[k], when);
        waited = 1;
      }
    if (!waited)
      break;
    if (lead && !ended)
      held = i, hold = when;
  }
  m->now = now < when ? now : when;
  for (unsigned i = 0; i < count; ++i) {
    sh2_state *s = &run[i]->cpu;
    s->bus = old[i].bus, s->matches = old[i].matches, s->update_byte = old[i].update;
    s->read_pair = old[i].pair, s->frame = old[i].frame;
    m->idle[run[i]->id].parked = 0;
  }
  // Ticks before the next event, or up to the instruction left behind, are due first anyway.
  for (unsigned i = 0; i < 2; ++i)
    if (!m->chip[i].held)
      sat_chip_skip(&m->chip[i], when < limit ? when : limit - 1);
  return result;
}

sh2_stop sat_run(sat_machine *m, uint64_t budget) {
  const int fast = m->fast && !m->trace && !m->boundary && !m->resident;
  const unsigned field = m->video ? m->video->frames : 0;
  while (budget--) {
    if (fast) {
      sh2_stop status = stretch(m);
      if (status != SH2_OK)
        return status;
    }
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
        c->io.timer_due = c->ready;
        if (c->io.dma_due)
          c->io.dma_due = c->ready;
        if (c->io.refresh_due)
          c->io.refresh_due = c->ready;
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
      m->idle[0].valid = m->idle[1].valid = 0;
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
      unsigned flags = device->io.flags;
      sh2_stop status = sat_chip_edge(device, due);
      if (status != SH2_OK)
        return status;
      // A loop that read the timer flags before this edge has not seen them yet.
      if (flags != device->io.flags)
        m->idle[device->id].valid = 0;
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
        // Streamed voices are refilled while they play: listen in short steps.
        if (m->synth && !(m->video->line & 15))
          sat_synth_run(m->synth, m, sample_at(m->now));
        if (m->field_yield && m->video->frames != field)
          return SH2_BUDGET;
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
    m->idle[next->id].valid = 0; // what it wrote has already restarted the other one
    sh2_stop status = issue(next, when);
    if (status != SH2_OK)
      return status;
  }
  return SH2_BUDGET;
}
