// What makes the AICA's samples. Register fields: the AICA chapter of the Dreamcast/Dev.Box System Architecture. Where that is silent, the
// rules are those of its predecessor, the SCSP (platforms/saturn/synth.c), or follow public descriptions of the chip (Neill Corlett's
// notes, MAME's aica.cpp for comparison). Nothing was compared with a console.
#include "sound.h"

dc_voice dc_voices[DC_VOICES];
dc_effects dc_effect;
static uint32_t noise;

static unsigned field(const uint32_t *slot, unsigned word) { return slot[word] & 0xffffu; }

void dc_synth_start(void) {
  memset(dc_voices, 0, sizeof dc_voices);
  memset(&dc_effect, 0, sizeof dc_effect);
  for (unsigned n = 0; n < DC_VOICES; ++n) dc_voices[n].stage = DC_RELEASE, dc_voices[n].level = DC_SILENT, dc_voices[n].lfo_left = 1;
  noise = 1;
}

// --- Samples -----------------------------------------------------------------------------------------------------------------

static int16_t fetch(dc_voice *v, const uint32_t *slot, uint32_t at) {
  const uint32_t base = (field(slot, 0) & 0x7fu) << 16 | field(slot, 1);
  switch (field(slot, 0) >> 7 & 3u) {
    case 0: {
      int16_t s;
      memcpy(&s, dc_sound_ram + ((base + 2 * at) & (DC_SOUND_RAM_BYTES - 2)), 2);
      return s;
    }
    case 1: return (int16_t)(uint16_t)(dc_sound_ram[(base + at) & (DC_SOUND_RAM_BYTES - 1)] << 8);
    default: {  // four bits a sample, the low ones first
      static const int16_t scale[8] = {230, 230, 230, 230, 307, 409, 512, 614};
      const unsigned code = dc_sound_ram[(base + (at >> 1)) & (DC_SOUND_RAM_BYTES - 1)] >> (at & 1u) * 4 & 15u;
      int32_t by = v->quant * (int32_t)(2 * (code & 7u) + 1) / 8;
      if (by > 32767) by = 32767;
      const int32_t s = v->signal + (code & 8u ? -by : by);
      v->signal = s > 32767 ? 32767 : s < -32768 ? -32768 : s;
      const int32_t q = v->quant * scale[code & 7u] >> 8;
      v->quant = q < 127 ? 127 : q > 24576 ? 24576 : q;
      return (int16_t)v->signal;
    }
  }
}

// `at` has reached the sample that was ahead: get the one after it.
static void look_ahead(dc_voice *v, const uint32_t *slot) {
  const unsigned mode = field(slot, 0), kind = mode >> 7 & 3u, start = field(slot, 2);
  unsigned end = field(slot, 3);
  if (kind == 3) end = (end + 3) & ~3u;  // a stream's blocks are whole words
  uint32_t to = v->at + 1u;
  v->looping = 0;
  if (to >= end && (to >= start || (mode & 0x200u))) {
    if (!(mode & 0x200u)) { v->ending = 1, v->next = 0; return; }
    to = start;
    v->looping = 1;
    if (kind == 2) v->signal = v->loop_signal, v->quant = v->loop_quant;  // a stream goes on with what it has
  } else if (to == start) v->loop_signal = v->signal, v->loop_quant = v->quant;
  v->ahead = (uint16_t)to;
  v->next = fetch(v, slot, to);
}

static void forward(dc_voice *v, const uint32_t *slot, uint32_t by) {
  while (by-- && v->playing) {
    if (v->ending) { v->playing = 0, v->looped = 1, v->stage = DC_RELEASE, v->level = DC_SILENT; return; }
    if (v->looping) v->looped = 1;
    v->at = v->ahead;
    v->current = v->next;
    look_ahead(v, slot);
  }
}

// --- Envelopes ---------------------------------------------------------------------------------------------------------------

// Rate scaling adds twice KRS, the octave and the highest bit of the pitch.
static unsigned rate(const uint32_t *slot, unsigned r) {
  if (!r) return 0;
  const unsigned krs = field(slot, 5) >> 10 & 15u, pitch = field(slot, 6);
  const int scaled = (int)(2 * r) + (krs == 15 ? 0 : (int)(2 * krs + (pitch >> 9 & 1u)) + (int)((pitch >> 11 & 15u) ^ 8u) - 8);
  return scaled < 0 ? 0 : scaled > 63 ? 63u : (unsigned)scaled;
}

// Steps this sample. Four rates double the speed; the slowest that moves takes 89 dB in 118 seconds, as the manual's table says.
static unsigned steps(uint32_t *clock, unsigned r) {
  if (r < 2) return 0;
  *clock += (4 + (r & 3u)) << (r >> 2);
  const unsigned n = *clock >> 15;
  *clock &= 0x7fffu;
  return n;
}

static void envelope(dc_voice *v, const uint32_t *slot) {
  const unsigned rates = field(slot, 4), other = field(slot, 5);
  switch (v->stage) {
    case DC_ATTACK: {
      const unsigned r = rate(slot, rates & 31u);
      if (r > 61) v->level = 0;
      for (unsigned n = steps(&v->clock, r); n && v->level; --n) v->level = (uint16_t)(v->level - (v->level >> 4) - 1);
      if (other & 0x4000u ? v->at >= field(slot, 2) : !v->level) v->stage = DC_DECAY1;
      return;
    }
    case DC_DECAY1:
      if (v->level >> 5 >= (other >> 5 & 31u)) { v->stage = DC_DECAY2; return; }
      v->level = (uint16_t)(v->level + steps(&v->clock, rate(slot, rates >> 6 & 31u)));
      break;
    case DC_DECAY2: v->level = (uint16_t)(v->level + steps(&v->clock, rate(slot, rates >> 11))); break;
    default: v->level = (uint16_t)(v->level + steps(&v->clock, rate(slot, other & 31u))); break;
  }
  if (v->level >= 0x3c0u) v->level = DC_SILENT, v->playing = 0, v->stage = DC_RELEASE;
}

static int32_t filter(dc_voice *v, const uint32_t *slot, int32_t sample) {
  // The cutoff goes from value to value: 0 to 1, 1 to 2, 2 to 3, and to 4 when the key is released.
  const unsigned stage = v->stage == DC_RELEASE ? 3 : v->filter_stage, rates = field(slot, stage < 2 ? 16 : 17);
  const unsigned target = field(slot, 12 + stage) & 0x1fffu, r = stage & 1u ? rates & 31u : rates >> 8 & 31u;
  const unsigned by = 8 * steps(&v->filter_clock, rate(slot, r));
  if (v->cutoff < target) v->cutoff = (uint16_t)(target - v->cutoff <= by ? target : v->cutoff + by);
  else v->cutoff = (uint16_t)(v->cutoff - target <= by ? target : v->cutoff - by);
  if (v->cutoff == target && stage < 2) ++v->filter_stage;
  const int32_t f = (int32_t)((((v->cutoff & 0xffu) | 0x100u) << 4) >> ((v->cutoff >> 8) ^ 31u)), q = 0xe00 + 0x80 * (int32_t)(field(slot, 10) & 31u);
  const int64_t out = ((int64_t)f * sample + (int64_t)(0x2000 - f + q) * v->before[0] - (int64_t)q * v->before[1]) >> 13;
  v->before[1] = v->before[0];
  v->before[0] = out > 32767 ? 32767 : out < -32768 ? -32768 : (int32_t)out;
  return v->before[0];
}

static void key_on(dc_voice *v, const uint32_t *slot) {
  const uint8_t lfo = v->lfo;
  const uint16_t left = v->lfo_left;
  memset(v, 0, sizeof *v);
  v->lfo = lfo, v->lfo_left = left;
  v->playing = 1;
  v->quant = v->loop_quant = 127;
  v->level = 0x280;
  v->cutoff = (uint16_t)(field(slot, 11) & 0x1fffu);
  v->current = fetch(v, slot, 0);
  look_ahead(v, slot);
}

void dc_synth_keys(void) {
  for (unsigned n = 0; n < DC_VOICES; ++n) {
    const uint32_t *slot = dc_sound_registers + 32 * n;
    if (!(field(slot, 0) & 0x4000u)) dc_voices[n].stage = DC_RELEASE;
    else if (dc_voices[n].stage == DC_RELEASE) key_on(dc_voices + n, slot);
  }
}

// --- A voice -----------------------------------------------------------------------------------------------------------------

static int wave(unsigned kind, unsigned phase, int centred) {
  switch (kind) {
    case 0: return centred ? (int8_t)phase : (int)phase;
    case 1: return centred ? (phase & 128u ? -128 : 127) : (phase & 128u ? 255 : 0);
    case 2: {
      if (!centred) return (int)((phase & 128u ? 255 - phase : phase) << 1);
      const int up = (int)(phase & 64u ? 63 - (phase & 63u) : phase & 63u) * 2;
      return phase & 128u ? -up : up;
    }
    default: return centred ? (int8_t)(noise & 255u) : (int)(noise & 255u);
  }
}

// 15 is full and each step below it 3 dB, made from halves and three quarters; 0 is silence. In 1/4096.
static int loudness(unsigned level) { return !level ? 0 : level & 1u ? 4096 >> (15 - level) / 2 : 4096 * 3 / 4 >> (14 - level) / 2; }
static void pan(int32_t *mix, int32_t sample, unsigned send, unsigned position) {
  if (dc_sound_registers[0xa00] & 0x8000u) position = 0;  // mono
  const int32_t full = sample * loudness(send & 15u) >> 12, less = (position & 15u) == 15 ? 0 : full * loudness(15 - (position & 15u)) >> 12;
  mix[position >> 4 & 1u] += less;
  mix[~position >> 4 & 1u] += full;
}

static int32_t voice(dc_voice *v, const uint32_t *slot) {
  const unsigned lfo = field(slot, 7), tone = field(slot, 10), pitch = field(slot, 6);
  if (!--v->lfo_left) {
    const unsigned f = lfo >> 10 & 31u;
    ++v->lfo;
    v->lfo_left = (uint16_t)(((8 - (f & 3u)) << 7 >> (f >> 2)) - 4);
  }
  if (lfo & 0x8000u) v->lfo = 0;
  const int32_t part = (int32_t)(v->fraction & 1023u);
  int32_t sample = field(slot, 0) & 0x400u ? (int16_t)(uint16_t)(noise << 8) : (v->current * (1024 - part) + v->next * part) >> 10;

  const unsigned octave = (pitch >> 11 & 15u) ^ 8u;
  uint32_t step = (0x400u | (pitch & 0x3ffu)) << octave;  // in 1/2^18
  if (lfo >> 5 & 7u) {  // vibrato, up to 7 to 494 cents
    static const int16_t deep[8] = {0, 265, 511, 1022, 2082, 4240, 8707, 18702};  // ln 2 / 1200 a cent, in 1/65536
    const int64_t x = (int64_t)deep[lfo >> 5 & 7u] * wave(lfo >> 8 & 3u, v->lfo, 1) / 128;
    step = (uint32_t)((int64_t)step + ((int64_t)step * (x + x * x / 131072) >> 16));
  }
  v->fraction += step >> 8;
  const uint32_t by = v->fraction >> 10;
  v->fraction &= 1023u;
  forward(v, slot, by);

  if (!(tone & 0x20u)) sample = filter(v, slot, sample);
  envelope(v, slot);
  if (tone & 0x40u) return sample;  // VOFF: full volume
  unsigned down = v->level + 4 * (tone >> 8);
  if (lfo & 7u) down += (unsigned)wave(lfo >> 3 & 3u, v->lfo, 0) >> (7 - (lfo & 7u));
  return down >= DC_SILENT ? 0 : sample * (int32_t)((down & 63u) ^ 127u) >> ((down >> 6) + 7);
}

// --- The effect processor ----------------------------------------------------------------------------------------------------

static int32_t extend(uint32_t x, unsigned bits) {
  const uint32_t sign = 1u << (bits - 1);
  x &= (sign << 1) - 1;
  return (int32_t)(x ^ sign) - (int32_t)sign;
}
// Delay memory holds 24-bit values as a sign, a 4-bit exponent and 11 bits; the bit after the sign is implied unless the value is too small.
static int32_t unpack(unsigned x) {
  const unsigned exponent = x >> 11 & 15u;
  return extend(((x & 0x7ffu) | (exponent < 12 ? 0x800u : 0)) << 11 ^ (x & 0x8000u ? 0xc00000u : 0), 24) >> (exponent > 11 ? 11 : exponent);
}
static uint16_t pack(int32_t value) {
  const uint32_t x = (uint32_t)value & 0xffffffu;
  uint32_t size = (value < 0 ? ~x : x) << 1 & 0xffffffu;
  unsigned exponent = 0;
  while (exponent < 12 && !(size & 0x800000u)) size <<= 1, ++exponent;
  return (uint16_t)((x << (exponent < 12 ? exponent : 11)) >> 11 & 0x7ffu) | (uint16_t)(exponent << 11) | (uint16_t)(value < 0 ? 0x8000u : 0);
}

static void effects(void) {
  dc_effects *x = &dc_effect;
  const uint32_t *coefficients = dc_sound_registers + 0xc00, *addresses = dc_sound_registers + 0xc80, *program = dc_sound_registers + 0xd00;
  unsigned length = 128;
  while (length && !(program[4 * length - 4] | program[4 * length - 3] | program[4 * length - 2] | program[4 * length - 1])) --length;
  const unsigned ring = field(dc_sound_registers, 0xa01), size = 0x2000u << (ring >> 13 & 3u);  // in 16-bit words
  const uint32_t base = (ring & 0xfffu) << 10;
  int32_t sum = 0, input = 0, y_register = 0, read = 0;
  uint32_t fraction = 0, offset = 0;
  for (unsigned step = 0; step < length; ++step) {
    const unsigned a = field(program, 4 * step), b = field(program, 4 * step + 1), c = field(program, 4 * step + 2), d = field(program, 4 * step + 3);
    const unsigned source = b >> 7 & 63u, shift = c >> 4 & 3u, chosen = b >> 13 & 3u;
    if (b & 0x40u) x->mems[b >> 1 & 31u] = read;
    input = source < 32 ? x->mems[source] : source < 48 ? extend((uint32_t)x->mixs[source - 32], 20) * 16 : source < 50 ? x->exts[source - 48] * 256 : 0;
    const int32_t temp = x->temp[((a >> 9) + x->turn) & 127u];
    const uint32_t y = chosen == 0 ? fraction : chosen == 1 ? field(coefficients, step) >> 3 : chosen == 2 ? (uint32_t)y_register >> 11 & 0x1fffu : (uint32_t)y_register >> 4 & 0xfffu;
    if (c & 8u) y_register = input;
    int64_t doubled = shift == 1 || shift == 2 ? 2 * (int64_t)sum : sum;
    if (shift < 2) doubled = doubled > 0x7fffff ? 0x7fffff : doubled < -0x800000 ? -0x800000 : doubled;
    const int32_t out = extend((uint32_t)doubled, 24);
    int32_t add = c & 2u ? 0 : c & 1u ? sum : temp;
    if (c & 4u) add = -add;
    sum = extend((uint32_t)((int64_t)extend(y, 13) * (b & 0x8000u ? input : temp) >> 12) + (uint32_t)add, 26);
    if (a & 0x100u) x->temp[((a >> 1 & 127u) + x->turn) & 127u] = out;
    if (c & 0x40u) fraction = (uint32_t)(shift == 3 ? out & 0xfff : out >> 11 & 0x1fff);
    if (c & 0x6000u) {
      uint32_t address = field(addresses, d >> 9 & 63u) + (d & 0x100u ? offset & 0xfffu : 0) + (d >> 7 & 1u);
      address = c & 0x8000u ? address & 0xffffu : (address + x->turn) & (size - 1);
      uint8_t *at = dc_sound_ram + 2 * ((base + address) & (DC_SOUND_RAM_BYTES / 2 - 1));
      uint16_t word;
      if ((c & 0x2000u) && (step & 1u)) memcpy(&word, at, 2), read = d & 0x8000u ? (int16_t)word * 256 : unpack(word);
      if ((c & 0x4000u) && (step & 1u)) {
        word = d & 0x8000u ? (uint16_t)(out >> 8) : pack(out);
        memcpy(at, &word, 2);
        dc_sound_touched((uint32_t)(at - dc_sound_ram), 2);
      }
    }
    if (c & 0x80u) offset = (uint32_t)(shift == 3 ? out >> 12 : input >> 16) & 0xfffu;
    if (c & 0x1000u) x->efreg[c >> 8 & 15u] = (int16_t)(out >> 8);
  }
  if (!length) memset(x->efreg, 0, sizeof x->efreg);
  --x->turn;
}

// --- A sample ----------------------------------------------------------------------------------------------------------------

void dc_synth_sample(void) {
  int32_t mix[2] = {0, 0}, sends[16] = {0};
  for (unsigned n = 0; n < DC_VOICES; ++n) {
    dc_voice *v = dc_voices + n;
    noise = noise >> 1 | ((noise >> 5 ^ noise) & 1u) << 16;
    if (!v->playing) continue;
    const uint32_t *slot = dc_sound_registers + 32 * n;
    const int32_t out = voice(v, slot);
    const unsigned effect = field(slot, 8), direct = field(slot, 9);
    sends[effect & 15u] += out * loudness(effect >> 4 & 15u) >> 8;  // 20 bits
    pan(mix, out, direct >> 8, direct);
  }
  for (unsigned n = 0; n < 16; ++n) dc_effect.mixs[n] = sends[n] > 0x7ffff ? 0x7ffff : sends[n] < -0x80000 ? -0x80000 : sends[n];
  effects();
  for (unsigned n = 0; n < 18; ++n) {
    const unsigned level = field(dc_sound_registers, 0x800 + n);
    pan(mix, n < 16 ? dc_effect.efreg[n] : dc_effect.exts[n - 16], level >> 8, level);
  }
  for (unsigned k = 0; k < 2; ++k) {
    const int32_t y = (int32_t)((int64_t)mix[k] * loudness(dc_sound_registers[0xa00] & 15u) >> (dc_sound_registers[0xa00] & 0x100u ? 14 : 12));
    if (dc_audio_count < DC_AUDIO_FRAMES) dc_audio[dc_audio_count][k] = (int16_t)(y < -32768 ? -32768 : y > 32767 ? 32767 : y);
  }
  if (dc_audio_count < DC_AUDIO_FRAMES) ++dc_audio_count;
}
