#include "synth.h"
#include <string.h>

// Register fields: SCSP User's Manual. Envelope, LFO, loop and level rules
// follow the Mednafen reference, are checked against it (ADR 0384), and are not hardware-qualified.
enum { ATTACK, DECAY1, DECAY2, RELEASE, SILENT = 0x3ff };

static unsigned field(const uint8_t *slot, unsigned word) {
  return (unsigned)slot[2 * word] << 8 | slot[2 * word + 1];
}

void sat_synth_init(sat_synth *s) {
  memset(s, 0, sizeof *s);
  s->noise = 1;
  s->fx.ring = UINT32_MAX;
  for (unsigned i = 0; i < 32; ++i) {
    s->voice[i].level = SILENT;
    s->voice[i].stage = RELEASE;
    s->voice[i].lfo_left = 1;
  }
}

// Key rate scaling adds the octave and KRS to every rate.
static unsigned rate_scale(const uint8_t *slot) {
  unsigned krs = field(slot, 5) >> 10 & 15;
  int octave = (int)((field(slot, 8) >> 11 & 15) ^ 8) - 8, scale = (int)krs + octave;
  return krs == 15 || scale < 0 ? 0 : scale > 15 ? 15u : (unsigned)scale;
}

void sat_synth_keys(sat_synth *s, uint32_t keys) {
  s->keys = keys;
  s->execute = 1;
}

static void key(sat_voice *v, const uint8_t *slot, int on) {
  if (!on)
    v->stage = RELEASE;
  else if (v->stage == RELEASE) {
    v->at = 0;
    v->fraction = 0;
    v->looped = v->backward = 0;
    v->playing = 1;
    v->stage = ATTACK;
    v->level = (field(slot, 4) & 31) + rate_scale(slot) >= 32 ? 0 : 0x280;
  }
}

static void envelope(sat_voice *v, const uint8_t *slot, uint32_t clock) {
  const unsigned a = field(slot, 4), b = field(slot, 5);
  const unsigned rates[] = {a & 31, a >> 6 & 31, a >> 11 & 31, b & 31};
  const unsigned before = v->level, rate = rates[v->stage], raw = rate + rate_scale(slot);
  const unsigned scaled = raw < 31 ? raw : 31;
  // A faster rate steps more often; from 24 on it takes larger steps instead.
  const unsigned slow = scaled < 24 ? (24 - scaled) / 2 : 0, odd = scaled < 24 && (scaled & 1);
  unsigned zeros = 0;
  while (zeros < 31 && !(clock >> zeros & 1u))
    ++zeros;
  int step = odd ? zeros == slow + 1 || zeros == slow + 2 : slow ? zeros == slow : zeros > 0;
  if (rate && step && !(v->stage == ATTACK && raw >= 32)) {
    const unsigned fast = scaled < 24 ? 24 : scaled > 30 ? 30 : scaled;
    const unsigned shift = (32 - fast) / 2 + ((fast & 1) & (clock >> (slow + 1)));
    // The attack closes a fraction of what is left, so it slows down as it nears full volume.
    int level = v->stage == ATTACK ? (int)before - (int)((before + (1u << shift)) >> shift)
                                   : (int)before + (16 >> shift);
    v->level = (uint16_t)(level < 0 ? 0 : level > SILENT ? SILENT : level);
  }
  if (v->stage == DECAY1 && before >> 5 == (b >> 5 & 31))
    v->stage = DECAY2;
  else if (v->stage == ATTACK && ((b & 0x4000) ? v->looped : before == 0))
    v->stage = DECAY1;
}

// Keeps the 16-bit position inside the loop, or ends the voice. One correction
// a sample, so a pitch that crosses a short loop faster than that runs away. A
// direction change mirrors the position at the loop point it passed.
static void loop(sat_voice *v, const uint8_t *slot) {
  const unsigned mode = field(slot, 0) >> 5 & 3;
  const uint32_t start = field(slot, 2), end = field(slot, 3), length = end - start;
  if (!v->looped) {
    if (v->at < start || v->at == 0xffff)
      return;
    v->looped = 1;
    if (mode == 2) { // forwards to the loop, then backwards through it for good
      v->backward = 1;
      v->at = (uint16_t)(start + end - 1 - v->at);
    }
    return;
  }
  const uint32_t after = (v->at + 1u) & 0xffff;
  if (v->backward ? after > (mode & 2 ? start : end) : after <= end)
    return;
  if (mode == 0)
    v->playing = 0;
  if (mode == 3) {
    v->at = (uint16_t)(2 * (v->backward ? start : end) - 1 - v->at);
    v->backward ^= 1;
  } else
    v->at = (uint16_t)(v->backward && mode == 2 ? v->at + length : v->at - length);
}

static int lfo_wave(unsigned wave, unsigned phase, uint32_t noise, int centred) {
  switch (wave) {
  case 1: // square
    return centred ? (phase & 128 ? -128 : 126) : (phase & 128 ? 254 : 0);
  case 2: { // triangle, starting at its lowest or central point
    if (!centred)
      return (int)((phase & 128 ? 255 - phase : phase) << 1);
    int up = (int)(phase & 64 ? 63 - (phase & 63) : phase & 63) * 2;
    return phase & 128 ? -up - 2 : up;
  }
  case 3:
    return centred ? (int8_t)(noise & 254) : (int)(noise & 254);
  default: // saw
    return centred ? (int8_t)(phase & 254) : (int)(phase & 254);
  }
}

// `at` counts samples from the start address. Nothing answers above the RAM.
static int fetch(const sat_machine *m, const uint8_t *slot, uint32_t at) {
  const uint32_t base = (field(slot, 0) & 15) << 16 | field(slot, 1);
  const unsigned end = field(slot, 3) & 0x780;
  if ((field(slot, 8) & 0x8000) && end) // a short wave repeats within 128 to 1024 samples
    at &= (end & (0u - end)) - 1;
  const int bytes = (field(slot, 0) & 16) != 0;
  const uint32_t a = (bytes ? base + at : (base & ~1u) + 2 * at) & 0xfffff;
  if (a >= sizeof m->sound_ram)
    return 0;
  return bytes ? (int8_t)m->sound_ram[a] * 256
               : (int16_t)(uint16_t)(m->sound_ram[a] << 8 | m->sound_ram[a + 1]);
}

// Send level 7 is full, each step below it halves. Panning lowers one side by
// 3 dB steps, which this chip makes from halves and three quarters.
static void levels(unsigned level, unsigned pan, int side[2]) {
  const int full = level ? 0x80 << level : 0;
  int less = full >> ((pan & 15) >> 1);
  if (pan & 1)
    less -= less >> 2;
  if ((pan & 15) == 15)
    less = 0;
  side[pan >> 4 & 1] = less;
  side[~pan >> 4 & 1] = full;
}

static int32_t extend(uint32_t x, unsigned bits) {
  const uint32_t sign = 1u << (bits - 1);
  x &= (sign << 1) - 1;
  return (int32_t)(x ^ sign) - (int32_t)sign;
}

static void advance(sat_synth *s, const sat_machine *m, unsigned i, uint32_t clock) {
  sat_voice *v = &s->voice[i];
  const uint8_t *slot = m->sound_slots[i];
  if (v->level >= 0x3c0 && !(field(slot, 5) & 0x8000))
    v->playing = 0;
  envelope(v, slot, clock);
  if (s->execute)
    key(v, slot, s->keys >> i & 1u);
  loop(v, slot);
}

// How far past its position a voice is, in 1/64 samples. The position of a
// voice that runs backwards is the sample below the point it has reached.
static unsigned part(const sat_voice *v) {
  return (v->fraction >> 8 & 63) ^ (v->backward ? 63 : 0);
}

static int voice(sat_synth *s, const sat_machine *m, unsigned i) {
  static const uint16_t flips[] = {0, 0x7fff, 0x8000, 0xffff}; // SBCTL inverts the data or its sign
  sat_voice *v = &s->voice[i];
  const uint8_t *slot = m->sound_slots[i];
  const unsigned source = field(slot, 0) >> 7 & 3, tuning = field(slot, 9);
  const int flip = flips[field(slot, 0) >> 9 & 3];
  int sample = (int16_t)(uint16_t)((source == 1 ? s->noise << 8 & 0xffff : 0) ^ (unsigned)flip);
  if (v->playing) {
    const unsigned pitch = field(slot, 8), depth = field(slot, 7) >> 12;
    int by = 0;
    if (depth > 4) { // frequency modulation by two earlier outputs
      const unsigned x = field(slot, 7) >> 6 & 63, y = field(slot, 7) & 63;
      by = (s->stack[(s->position + x) & 63] + s->stack[(s->position + y) & 63]) * 64;
      by = (by >> (16 - depth)) & ~1;
    }
    if (!source) {
      // The second of the two samples is placed with the next voice's fraction,
      // which only shows when there is modulation to add it to.
      const unsigned a = (unsigned)(by + (int)part(v)),
                     b = (unsigned)(by + (int)part(&s->voice[(i + 1) & 31]));
      const uint32_t first = (uint32_t)extend(a >> 6, 11) + v->at,
                     second = (uint32_t)extend(b >> 6, 11) + (uint16_t)(v->at + 1);
      const int low = (int16_t)(uint16_t)(fetch(m, slot, first) ^ flip);
      const int high = (int16_t)(uint16_t)(fetch(m, slot, second) ^ flip);
      sample = (low * (int)(64 - (a & 63)) + high * (int)(a & 63)) >> 6;
    }
    const unsigned vibrato = tuning >> 5 & 7;
    int fine = (int)((pitch & 0x7ff) ^ 0x400);
    if (vibrato) {
      int wave = lfo_wave(tuning >> 8 & 3, v->lfo, s->noise, 1) >> (7 - vibrato);
      fine += (int)(64 ^ ((pitch & 0x7ff) >> 4)) * wave >> 6;
    }
    v->fraction += (uint32_t)fine << ((pitch >> 11 & 15) ^ 8) >> 4;
    const uint32_t moved = v->fraction >> 14;
    v->fraction &= 16383;
    v->at = (uint16_t)(v->backward ? v->at - moved : v->at + moved);
  }
  if (!--v->lfo_left) {
    const unsigned f = tuning >> 10 & 31;
    ++v->lfo;
    v->lfo_left = (uint16_t)(((8 - (f & 3)) << 7 >> (f >> 2)) - 4);
  }
  if (tuning & 0x8000)
    v->lfo = 0;
  s->noise = s->noise >> 1 | ((s->noise >> 5 ^ s->noise) & 1) << 16;
  if (!(field(slot, 6) & 0x100)) { // SDIR sends the sample past every volume
    const int bypass = (field(slot, 5) & 0x8000) || (v->stage == ATTACK && (field(slot, 4) & 32));
    unsigned down = bypass ? 0 : v->level;
    down += (field(slot, 6) & 255) << 2;
    if (tuning & 7)
      down += (unsigned)lfo_wave(tuning >> 3 & 3, v->lfo, s->noise, 0) >> (7 - (tuning & 7));
    if (down > SILENT)
      down = SILENT;
    sample = sample * (int)((down & 63) ^ 127) >> ((down >> 6) + 7);
  }
  return sample;
}

// Delay memory holds 24-bit values as a sign, a 4-bit exponent and 11 bits.
static int32_t unpack(uint16_t x) {
  const unsigned exponent = x >> 11 & 15;
  // The bit after the sign is implied unless the value is too small to have it.
  const uint32_t mantissa = (x & 0x7ffu) | (exponent < 12 ? 0x800u : 0);
  return extend(mantissa << 11 ^ (x & 0x8000 ? 0xc00000u : 0), 24) >>
         (exponent > 11 ? 11 : exponent);
}

static uint16_t pack(int32_t value) {
  const uint32_t x = (uint32_t)value & 0xffffff;
  uint32_t magnitude = (value < 0 ? ~x : x) << 1 & 0xffffff;
  unsigned exponent = 0;
  while (exponent < 12 && !(magnitude & 0x800000)) {
    magnitude <<= 1;
    ++exponent;
  }
  const unsigned shift = exponent < 12 ? exponent : 11;
  return (uint16_t)(((x << shift) >> 11 & 0x7ff) | exponent << 11 | (value < 0 ? 0x8000u : 0));
}

// The steps after which nothing but the sum is still at work.
static unsigned effect_steps(const sat_machine *m) {
  unsigned steps = 128;
  while (steps &&
         !(field(m->sound_dsp + 0x100, 4 * steps - 4) | field(m->sound_dsp + 0x100, 4 * steps - 3) |
           field(m->sound_dsp + 0x100, 4 * steps - 2) | field(m->sound_dsp + 0x100, 4 * steps - 1)))
    --steps;
  return steps;
}

static void effects(sat_effects *x, const sat_machine *m, unsigned steps,
                    const int16_t external[2]) {
  const unsigned ring = field(m->sound_control, 1) & 0x1ff, size = 0x2000u << (ring >> 7 & 3);
  const uint32_t base = (ring & 127) << 12;
  const uint8_t *coef = m->sound_dsp, *madrs = m->sound_dsp + 0x80, *program = m->sound_dsp + 0x100;
  if (!steps)
    x->ring = UINT32_MAX; // the memory may serve something else until a program returns
  else if (ring != x->ring) {
    // What the console left there, from now on kept apart. RAM nobody wrote is
    // taken as silence: an all-zero word is a quarter of full scale here, and
    // what a console powers on with is not known.
    unsigned used = 0;
    for (unsigned i = 0; i < size; ++i) {
      x->echo[i] = base + i < 0x40000 ? (uint16_t)field(m->sound_ram, base + i) : 0;
      used |= x->echo[i];
    }
    for (unsigned i = 0; !used && i < size; ++i)
      x->echo[i] = 0x6000;
    x->ring = ring;
  }
  for (unsigned step = 0; step < 128; ++step) {
    if (step == steps + 1 && step < 127)
      step = 127; // empty steps only replace the sum: the last one decides it
    const unsigned a = field(program, 4 * step), b = field(program, 4 * step + 1);
    const unsigned c = field(program, 4 * step + 2), d = field(program, 4 * step + 3);
    const unsigned source = b >> 6 & 63, shift = c >> 4 & 3;
    if (!(source & 32))
      x->input = x->mems[source];
    else if (!(source & 16))
      x->input = extend((uint32_t)x->mixs[source & 15], 20) * 16;
    else if (!(source & 14))
      x->input = external[source & 1] * 256; // CD audio
    const int32_t temp = x->temp[((a >> 8) + x->turn) & 127];
    const unsigned pick = b >> 13 & 3;
    const uint32_t y = pick == 0   ? x->frc
                       : pick == 1 ? field(coef, d >> 9 & 63) >> 3
                       : pick == 2 ? (uint32_t)x->y >> 11 & 0x1fff
                                   : (uint32_t)x->y >> 4 & 0xfff;
    if (c & 8)
      x->y = x->input & 0xffffff;
    // The previous sum, doubled and limited as the step asks.
    int64_t sum = x->shifted;
    if (shift == 1 || shift == 2)
      sum *= 2;
    if (shift < 2)
      sum = sum > 0x7fffff ? 0x7fffff : sum < -0x800000 ? -0x800000 : sum;
    const int32_t out = extend((uint32_t)sum, 24);
    if (c & 0x40)
      x->frc = (uint16_t)(shift == 3 ? out & 0xfff : out >> 11 & 0x1fff);
    int32_t add = c & 2 ? 0 : c & 1 ? x->shifted : temp;
    if (c & 4)
      add = -add;
    x->shifted = extend((uint32_t)((int64_t)extend(y, 13) * (b & 0x8000 ? x->input : temp) >> 12) +
                            (uint32_t)add,
                        26);
    if (c & 0x1000)
      x->efreg[c >> 8 & 15] = (uint16_t)(out >> 8);
    if (a & 0x80)
      x->temp[((a & 127) + x->turn) & 127] = out;
    if (b & 32)
      x->mems[b & 31] = x->read_value;
    // The memory access an earlier step asked for.
    // Words above the RAM read as zero and keep nothing.
    if (x->reading) {
      const uint32_t at = x->address - base;
      const uint16_t word = x->address > 0x3ffff ? 0
                            : at < size          ? x->echo[at]
                                                 : (uint16_t)field(m->sound_ram, x->address);
      x->read_value = x->reading == 2 ? (int16_t)word * 256 : unpack(word);
      x->reading = 0;
    } else if (x->writing) {
      const uint32_t at = x->address - base;
      if (at < size)
        x->echo[at] = x->write_value;
      x->writing = 0;
    }
    unsigned address = field(madrs, d >> 2 & 31) + (d & 1);
    if (d & 2)
      address += (unsigned)extend(x->adrs, 12);
    if (!(c & 0x8000))
      address = (address + x->turn) & (size - 1);
    x->address = ((address & 0xffff) + base) & 0x7ffff;
    if (c & 0x2000)
      x->reading = d & 0x100 ? 2 : 1;
    if (c & 0x4000) {
      x->writing = 1;
      x->write_value = d & 0x100 ? (uint16_t)(out >> 8) : pack(out);
    }
    if (c & 0x80)
      x->adrs = (uint16_t)(shift == 3 ? out >> 12 & 0xfff : x->input >> 16 & 0xfff);
  }
  x->turn = (uint16_t)((x->turn ? x->turn : size) - 1);
}

void sat_synth_cd(sat_synth *s, const uint8_t *frame) {
  // A drive that starts is given half a frame of silence, so that the next
  // frame arrives before this one runs out.
  if (!s->cd_count) {
    memset(s->cd, 0, sizeof s->cd);
    s->cd_at = 0;
    s->cd_count = 294;
  }
  for (unsigned i = 0; i < 588 && s->cd_count < SAT_SYNTH_CD; ++i, ++s->cd_count)
    for (unsigned k = 0; k < 2; ++k)
      s->cd[(s->cd_at + s->cd_count) % SAT_SYNTH_CD][k] =
          (int16_t)(uint16_t)(frame[4 * i + 2 * k] | frame[4 * i + 2 * k + 1] << 8);
}

void sat_synth_run(sat_synth *s, const sat_machine *m, uint64_t sample) {
  // The master volume is made like the panning: halves and three quarters.
  const unsigned volume = m->sound_control[1] & 15, power = 2u << (volume >> 1);
  const int master = (int)(!volume ? 0 : volume & 1 ? power : power - (power >> 2));
  int gain[32][2], wet[18][2];
  for (unsigned i = 0; i < 32; ++i)
    levels(field(m->sound_slots[i], 11) >> 13, field(m->sound_slots[i], 11) >> 8 & 31, gain[i]);
  for (unsigned i = 0; i < 18; ++i)
    levels(field(m->sound_slots[i], 11) >> 5 & 7, field(m->sound_slots[i], 11) & 31, wet[i]);
  const unsigned steps = effect_steps(m);
  for (; s->sample < sample; ++s->sample) {
    int mix[2] = {0, 0};
    // Without a program the effect outputs keep their last value.
    if (s->cd_count) {
      memcpy(s->external, s->cd[s->cd_at], sizeof s->external);
      s->cd_at = (s->cd_at + 1) % SAT_SYNTH_CD;
      --s->cd_count;
    } else
      s->external[0] = s->external[1] = 0;
    effects(&s->fx, m, steps, s->external);
    memset(s->fx.mixs, 0, sizeof s->fx.mixs);
    for (unsigned i = 0; i < 16; ++i)
      for (unsigned k = 0; k < 2; ++k)
        mix[k] += (int16_t)s->fx.efreg[i] * wet[i][k] >> 14;
    for (unsigned i = 0; i < 2; ++i) // voices 16 and 17 set the level of the CD's two channels
      for (unsigned k = 0; k < 2; ++k)
        mix[k] += s->external[i] * wet[16 + i][k] >> 14;
    for (unsigned i = 0; i < 32; ++i)
      advance(s, m, i, (uint32_t)s->sample);
    for (unsigned i = 0; i < 32; ++i) {
      const int out = voice(s, m, i);
      // Outputs reach the modulation stack four voices later.
      if (!(field(m->sound_slots[(i - 4) & 31], 6) & 0x200))
        s->stack[(s->position - 4) & 63] = s->delay[s->position & 3];
      s->delay[s->position & 3] = (int16_t)out;
      ++s->position;
      const unsigned send = field(m->sound_slots[i], 10);
      if (send & 7)
        s->fx.mixs[send >> 3 & 15] += out * 16 >> (7 - (send & 7));
      mix[0] += out * gain[i][0] >> 14;
      mix[1] += out * gain[i][1] >> 14;
    }
    s->execute = 0;
    if (s->count == SAT_SYNTH_FRAMES) {
      ++s->lost;
      continue;
    }
    for (unsigned k = 0; k < 2; ++k) {
      int y = mix[k] * master >> 8;
      s->out[s->count][k] = (int16_t)(y < -32768 ? -32768 : y > 32767 ? 32767 : y);
    }
    ++s->count;
  }
}
