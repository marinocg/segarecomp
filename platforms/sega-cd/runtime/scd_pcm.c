/* SEG-064-T004 / SEG-102 / SEG-107: the sub's PCM sound chip (RF5C164). SEG-064 modelled the register file and wave RAM; SEG-102 (ADR 0233) adds
 * the per-channel running wave address and the sample clock that advances it, so the wave-address-pointer registers can be read back.
 * SEG-107 (ADR 0251) produces the chip's stereo samples from that same clock and state - one sample per sample event, taken before the address
 * advances - and places them on the single 44.1 kHz guest-time output timeline together with CD-DA (see ScdMix in scd_runtime.h). Generation is
 * optional and one-way: it reads the chip state and never changes it, so what the sub processor can observe is exactly as before. Every access
 * not independently verified is the typed stop pcm_unsupported.
 *
 * Source: Genesis Plus GX core/cd_hw/pcm.c (consulted only) and the SEG-064-T001 reference's boot access inventory (write-only).
 * Layout (GPGX scd_write_byte/scd_write_word, scd.c): the PCM area $FF0000-$FF7FFF is decoded on /LDS only: a byte write at an odd
 * address, or a word write (its low byte), reaches the chip at (address >> 1) & $1FFF; a byte write at an even address is an
 * unused-area write (dropped). Chip offsets $0000-$0FFF are registers ($00 ENV, $01 PAN, $02/$03 FD low/high, $04/$05 LS low/high,
 * $06 ST, $07 CTRL, $08 ON/OFF, others illegal and ignored), $1000-$1FFF the selected 4 KiB wave RAM bank. CTRL with bit 6 set
 * selects the channel (bits 2-0), otherwise the bank (bits 3-0); bit 7 is the chip enable. The channel registers belong to the
 * selected channel at the time of the write.
 *
 * Sample clock (ADR 0233): the chip runs at one sample per 384 sub cycles (the stopwatch's unit; GPGX PCM_SCYCLES_RATIO 1536 of its
 * 4-per-sub-cycle clock; MAME rf5c68 clock/384), on the machine's profile-aware sub cycle. Sample events fall at origin + k x period
 * (k = 0, 1, ...), origin = the last chip reset. An access at tick t observes exactly the events strictly before t (an access on an
 * event instant sees the state before the event; the reference's ceil rule). Each event, for every running channel while the chip is
 * enabled: read the wave byte at address bits 26-11; a $FF loop marker replaces the address by the loop address << 11 (no increment
 * on that event), otherwise the address increases by the channel's frequency step, modulo 2^27. A state-changing write synchronizes
 * the chip to its own tick first. The pointer registers are chip offsets $10-$1F: an even offset is address bits 18-11, an odd one
 * bits 26-19 (channel = (offset >> 1) & 7). */
#include "scd_runtime.h"

#include <stdio.h>
#include <string.h>

/* GPGX scd_reset() ends with pcm_reset() for the power-on and the peripheral reset alike: the chip clears with the external wave RAM, the
 * default bank and channel 0 are selected and every channel's panning is $FF. */
void scd_pcm_reset(ScdMachine *m) {
  uint32_t c;
  uint64_t syncs, advanced, steps, catchup;
  if (m->mix.enabled) {
    scd_mix_advance(m, m->now); /* the old chip's output up to the reset instant */
    m->mix.held[0] = m->mix.held[1] = 0;
  }
  syncs = m->pcm.syncs;
  advanced = m->pcm.advanced;
  steps = m->pcm.channel_steps;
  catchup = m->pcm.max_catchup;
  if (m->pcm_trace != NULL) fprintf((FILE *)m->pcm_trace, "Z %llu %llu\n", (unsigned long long)m->vdp_frames, (unsigned long long)m->now);
  memset(&m->pcm, 0, sizeof m->pcm);
  for (c = 0; c < 8U; ++c) m->pcm.pan[c] = 0xFFU;
  m->pcm.origin = m->now; /* the sample grid restarts at the reset instant (power-on: tick 0) */
  m->pcm.syncs = syncs;
  m->pcm.advanced = advanced;
  m->pcm.channel_steps = steps;
  m->pcm.max_catchup = catchup;
}

#define SCD_PCM_ADDR_MASK UINT32_C(0x7FFFFFF)
#define SCD_MIX_RATE UINT32_C(44100)

/* One channel event (ADR 0251, GPGX pcm_run / MAME rf5c68): read the byte at the current address; $FF is the loop marker (the address becomes LS << 11
 * and the byte at LS is read instead, with no increment on this event), otherwise the address advances by FD. Returns the byte to output, or -1 for
 * none (a loop onto a loop marker). The address progression is the SEG-102 pointer model, unchanged: it is the only advancement there is. */
static int scd_pcm_step(ScdPcm *p, uint32_t c) {
  const uint32_t data = p->ram[(p->addr[c] >> 11) & 0xFFFFU];
  if (data == 0xFFU) {
    p->addr[c] = (uint32_t)p->ls[c] << 11;
    return p->ram[p->ls[c]] == 0xFFU ? -1 : (int)p->ram[p->ls[c]];
  }
  p->addr[c] = (p->addr[c] + p->fd[c]) & SCD_PCM_ADDR_MASK;
  return (int)data;
}

/* (value x ENV x PAN-nibble) >> 5 of a signed product, rounding toward minus infinity (GPGX; MAME rounds the magnitude, at most 1 LSB apart). */
static int32_t scd_pcm_gain(int32_t product) { return product >= 0 ? product / 32 : -((-product + 31) / 32); }

static void scd_mix_clamp16(int32_t *v, uint64_t *saturated) {
  if (*v < -32768) { *v = -32768; ++*saturated; }
  else if (*v > 32767) { *v = 32767; ++*saturated; }
}

static void scd_mix_flush_chunk(ScdMachine *m) {
  ScdMix *const x = &m->mix;
  if (x->chunk_count == 0U) return;
  if (x->sink != NULL && x->sink(x->sink_context, x->chunk, x->chunk_count) != 0) x->sink_refused += 1U;
  x->chunk_count = 0U;
}

static void scd_mix_enqueue(ScdMix *x, const int16_t *raw, uint32_t count) {
  uint32_t i, tail = (x->q_head + x->q_count) % SCD_MIX_QUEUE_FRAMES;
  if (count > SCD_MIX_QUEUE_FRAMES - x->q_count) {
    x->cdda_dropped += count;
    return;
  }
  for (i = 0; i < count; ++i) {
    x->queue[2U * tail] = raw[2U * i];
    x->queue[2U * tail + 1U] = raw[2U * i + 1U];
    tail = (tail + 1U) % SCD_MIX_QUEUE_FRAMES;
  }
  x->q_count += count;
  x->cdda_frames += count;
}

/* The queue ran dry while the drive still reports the run: queue the next contiguous sector of the track from the disc. */
static void scd_mix_read_ahead(ScdMachine *m) {
  ScdMix *const x = &m->mix;
  int16_t raw[2U * SCD_CDDA_SECTOR_FRAMES];
  if (!x->cd_active || x->cd_next >= x->cd_end) return;
  if (scd_disc_read_cdda(m->disc, (uint32_t)x->cd_next, raw) != SCD_DISC_OK) { /* not audio, or unreadable: the drive tick decides what happens next */
    x->cd_active = 0U;
    return;
  }
  scd_mix_enqueue(x, raw, SCD_CDDA_SECTOR_FRAMES);
  x->cd_next += 1;
  x->cdda_readahead += 1U;
}

/* Produce every output frame n with T_n < limit from the held PCM sample and the CD-DA queue. */
static void scd_mix_emit_until(ScdMachine *m, uint64_t limit) {
  ScdMix *const x = &m->mix;
  if (m->z80 != NULL && scd_z80_registered_ops()->audio_sync != NULL) scd_z80_registered_ops()->audio_sync(m, limit); /* SEG-115: every FM/PSG frame this output frame needs has closed (monotone: earlier limits do nothing) */
  const uint64_t quotient = scd_tv(m)->ticks_per_second / SCD_MIX_RATE;
  const uint32_t remainder = (uint32_t)(scd_tv(m)->ticks_per_second % SCD_MIX_RATE);
  while (x->tick < limit) {
    int32_t l = x->held[0], r = x->held[1];
    const uint32_t pcm_abs = (uint32_t)(l < 0 ? -l : l) > (uint32_t)(r < 0 ? -r : r) ? (uint32_t)(l < 0 ? -l : l) : (uint32_t)(r < 0 ? -r : r);
    if (pcm_abs != 0U) x->pcm_frames += 1U;
    if (pcm_abs > x->peak) x->peak = pcm_abs;
    if (x->q_count == 0U) scd_mix_read_ahead(m);
    if (m->z80 != NULL && scd_z80_registered_ops()->audio_frame != NULL) { /* SEG-115: the shared YM2612 + PSG, a fixed two frames behind (their window must have closed) */
      int32_t fm[2];
      if (scd_z80_registered_ops()->audio_frame(m, x->frames, fm) != 0) {
        l += fm[0];
        r += fm[1];
        x->fm_frames += 1U;
      }
    }
    if (x->q_count != 0U) {
      l += scd_cdda_scale(x->queue[2U * x->q_head], x->fader_volume);
      r += scd_cdda_scale(x->queue[2U * x->q_head + 1U], x->fader_volume);
      if (x->fader_volume < m->cdda.fader_target) x->fader_volume = (uint16_t)(x->fader_volume + 1U);
      else if (x->fader_volume > m->cdda.fader_target) x->fader_volume = (uint16_t)(x->fader_volume - 1U);
      x->q_head = (x->q_head + 1U) % SCD_MIX_QUEUE_FRAMES;
      x->q_count -= 1U;
      x->cdda_mixed += 1U;
    } else if (x->cd_active) {
      x->cdda_gaps += 1U;
    }
    scd_mix_clamp16(&l, &x->saturated);
    scd_mix_clamp16(&r, &x->saturated);
    x->chunk[2U * x->chunk_count] = (int16_t)l;
    x->chunk[2U * x->chunk_count + 1U] = (int16_t)r;
    if (++x->chunk_count == SCD_MIX_CHUNK_FRAMES) scd_mix_flush_chunk(m);
    x->frames += 1U;
    x->tick += quotient;
    x->rem += remainder;
    if (x->rem >= SCD_MIX_RATE) {
      x->rem -= SCD_MIX_RATE;
      x->tick += 1U;
    }
  }
}

/* Bring the chip to `tick` (events strictly before it) and, with the mix on, produce the samples those events define. */
static void scd_pcm_run(ScdMachine *m, uint64_t tick) {
  ScdPcm *p = &m->pcm;
  const uint64_t period = SCD_TIMER_UNIT_SUB_CYCLES * scd_sub_cycle_ticks(m);
  uint64_t due, n, k;
  if (tick <= p->origin) return;
  due = (tick - p->origin + period - 1U) / period; /* events at origin + k x period strictly before tick: k < (tick - origin) / period */
  if (due <= p->samples) return;
  k = p->samples;
  n = due - p->samples;
  p->samples = due;
  p->advanced += n;
  if (n > p->max_catchup) p->max_catchup = n;
  if (!p->enabled || p->running == 0U) { /* time passes; no address moves */
    if (m->mix.enabled && (m->mix.held[0] != 0 || m->mix.held[1] != 0)) {
      scd_mix_emit_until(m, p->origin + k * period); /* the frames before the first silent event keep the previous sample */
      m->mix.held[0] = m->mix.held[1] = 0;
    }
    return;
  }
  for (; n != 0U; --n, ++k) {
    uint32_t c;
    int32_t l = 0, r = 0;
    for (c = 0; c < 8U; ++c)
      if ((p->running >> c) & 1U) {
        const int data = scd_pcm_step(p, c);
        ++p->channel_steps;
        if (m->mix.enabled && data >= 0) {
          const int32_t mag = (data & 0x80) != 0 ? (int32_t)(data & 0x7F) : -(int32_t)(data & 0x7F); /* bit 7 set = positive */
          l += scd_pcm_gain(mag * (int32_t)p->env[c] * (int32_t)(p->pan[c] & 0x0FU));
          r += scd_pcm_gain(mag * (int32_t)p->env[c] * (int32_t)(p->pan[c] >> 4));
        }
      }
    if (m->mix.enabled) {
      scd_mix_clamp16(&l, &m->mix.saturated);
      scd_mix_clamp16(&r, &m->mix.saturated);
      scd_mix_emit_until(m, p->origin + k * period); /* frames before this event still hold the previous sample */
      m->mix.held[0] = (int16_t)l;
      m->mix.held[1] = (int16_t)r;
      m->mix.pcm_events += 1U;
    }
  }
}

void scd_pcm_sync(ScdMachine *m, uint64_t tick) {
  ++m->pcm.syncs;
  scd_pcm_run(m, tick);
}

void scd_mix_advance(ScdMachine *m, uint64_t tick) {
  if (!m->mix.enabled) return;
  scd_pcm_run(m, tick);
  scd_mix_emit_until(m, tick);
  scd_mix_flush_chunk(m);
}

void scd_mix_cdda(ScdMachine *m, const int16_t *raw, int32_t lba, uint32_t track_index, int new_run) {
  ScdMix *const x = &m->mix;
  if (!x->enabled) return;
  scd_mix_advance(m, m->now); /* everything before the sector's arrival is already on the timeline */
  if (!new_run && x->cd_active && lba < x->cd_next) { /* already read ahead */
    x->cdda_skipped += 1U;
    return;
  }
  x->cd_active = 1U;
  x->cd_next = lba + 1;
  x->cd_end = (int32_t)(m->disc->tracks[track_index].first_lba + m->disc->tracks[track_index].sector_count);
  scd_mix_enqueue(x, raw, SCD_CDDA_SECTOR_FRAMES);
}

void scd_mix_cdda_end(ScdMachine *m) {
  if (!m->mix.enabled) return;
  scd_mix_advance(m, m->now); /* the run still fed the frames before this instant */
  m->mix.cd_active = 0U;
}

static int scd_pcm_unsupported(ScdMachine *m, uint32_t offset, uint32_t width, int is_write, uint32_t pc) {
  return scd_fail_access(m, SCD_SUB, SCD_STOP_PCM_UNSUPPORTED, pc, 0xFF0000U + offset, width, is_write);
}

static void scd_pcm_write_chip(ScdMachine *m, uint32_t address, uint32_t data) {
  ScdPcm *p = &m->pcm;
  const uint32_t c = p->index;
  uint32_t k;
  if (address >= 0x1000U) {
    p->ram[((uint32_t)p->bank << 12) | (address & 0xFFFU)] = (uint8_t)data;
    return;
  }
  switch (address) {
  case 0x00: p->env[c] = (uint8_t)data; break;
  case 0x01: p->pan[c] = (uint8_t)data; break;
  case 0x02: p->fd[c] = (uint16_t)((p->fd[c] & 0xFF00U) | data); break;
  case 0x03: p->fd[c] = (uint16_t)((p->fd[c] & 0x00FFU) | (data << 8)); break;
  case 0x04: p->ls[c] = (uint16_t)((p->ls[c] & 0xFF00U) | data); break;
  case 0x05: p->ls[c] = (uint16_t)((p->ls[c] & 0x00FFU) | (data << 8)); break;
  case 0x06:
    p->st[c] = (uint8_t)data;
    if (!((p->running >> c) & 1U)) p->addr[c] = (uint32_t)data << 19; /* an OFF channel's address follows its start address */
    break;
  case 0x07:
    if (data & 0x40U) p->index = (uint8_t)(data & 7U);
    else p->bank = (uint8_t)(data & 15U);
    p->enabled = (uint8_t)((data >> 7) & 1U);
    break;
  case 0x08:
    p->onoff = (uint8_t)data;
    p->running = (uint8_t)~data;
    for (k = 0; k < 8U; ++k)
      if ((data >> k) & 1U) p->addr[k] = (uint32_t)p->st[k] << 19; /* every channel turned (or kept) OFF reloads from its start address */
    break;
  default: break; /* illegal registers: no effect (GPGX) */
  }
}

/* The pointer registers (chip offsets $10-$1F) are the only independently verified reads (ADR 0233). */
static int scd_pcm_is_pointer(uint32_t chip_offset) { return chip_offset >= 0x10U && chip_offset < 0x20U; }

int scd_pcm_access(ScdMachine *m, uint32_t offset, uint32_t width, int is_write, uint32_t *value, uint32_t pc) {
  if (!is_write) {
    /* Only /LDS carries the chip (contract section 17): a byte read at an even address is the unused lane, whose open-bus value is not
     * modelled. A word read returns the chip byte in its low lane; the upper lane is the reference's zero (not hardware-verified). A refused
     * read changes nothing (no synchronization). */
    const uint32_t chip = (offset >> 1) & 0x1FFFU;
    uint32_t byte;
    if (width == 1U && (offset & 1U) && chip < 0x10U) { /* a write-only register: the reference (GPGX pcm_read, "illegal access") returns $FF */
      *value = 0xFFU;
      scd_log(m, 0x3AU, offset, 0xFFU);
      return 0;
    }
    if ((width == 1U && !(offset & 1U)) || !scd_pcm_is_pointer(chip)) return scd_pcm_unsupported(m, offset, width, 0, pc);
    scd_pcm_sync(m, m->now);
    byte = (m->pcm.addr[(chip >> 1) & 7U] >> ((chip & 1U) ? 19 : 11)) & 0xFFU;
    *value = byte;
    scd_log(m, 0x3AU, offset, byte);
    if (m->pcm_trace != NULL) /* SEG-102 diagnostic: onsets so far, machine tick, bus offset, width, value, channel address, samples applied */
      fprintf((FILE *)m->pcm_trace, "R %llu %llu %X %u %X %X %llu\n", (unsigned long long)m->vdp_frames, (unsigned long long)m->now, offset, width, byte,
              m->pcm.addr[(chip >> 1) & 7U], (unsigned long long)m->pcm.samples);
    return 0;
  }
  if (width == 1U && !(offset & 1U)) { /* /LDS not asserted: an unused-area write */
    ++m->ignored_writes;
    scd_log(m, 0x51U, 0xFF0000U + offset, *value);
    return 0;
  }
  scd_log(m, 0x39U, offset, *value);
  scd_pcm_sync(m, m->now);
  if (m->pcm_trace != NULL) /* SEG-102 diagnostic: onsets so far, machine tick, chip offset, value, samples applied (before the write) */
    fprintf((FILE *)m->pcm_trace, "W %llu %llu %X %X %llu\n", (unsigned long long)m->vdp_frames, (unsigned long long)m->now, (offset >> 1) & 0x1FFFU,
            (unsigned)(*value & 0xFFU), (unsigned long long)m->pcm.samples);
  scd_pcm_write_chip(m, (offset >> 1) & 0x1FFFU, *value & 0xFFU);
  return 0;
}

int scd_pcm_trace_open(ScdMachine *m, const char *path) {
  m->pcm_trace = fopen(path, "w");
  return m->pcm_trace == NULL;
}

void scd_pcm_trace_close(ScdMachine *m) {
  if (m->pcm_trace != NULL) fclose((FILE *)m->pcm_trace);
  m->pcm_trace = NULL;
}
