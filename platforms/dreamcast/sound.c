// The AICA's registers, timers and interrupts, and the time of the ARM7DI that runs the program's sound driver.
#include "sound.h"

#include <stdlib.h>

enum {
  VOICES = 0x2000, EFFECT_MIX = 0x2000, COMMON = 0x2800, VOLUME = 0x2800, MIDI_IN = 0x2808, MONITOR = 0x280c, STATE = 0x2810, POSITION = 0x2814, DMA_START = 0x288c, TIMERS = 0x2890,
  ARM_ENABLE = 0x289c, ARM_PENDING = 0x28a0, ARM_CLEAR = 0x28a4, ARM_LEVEL = 0x28a8, MAIN_ENABLE = 0x28b4, MAIN_PENDING = 0x28b8, MAIN_CLEAR = 0x28bc, ARM_RESET = 0x2c00, ARM_REQUEST = 0x2d00,
  EFFECTS = 0x3000, WORK = 0x4000
};
enum { SAMPLE_INTERRUPT = 1 << 10, SOFTWARE_INTERRUPT = 1 << 5, TIMER_INTERRUPT = 1 << 6 };
// Instructions the ARM makes in a sample: 512 cycles of its clock, of which each takes about four with the waits of the shared memory.
enum { INSTRUCTIONS = 128 };

uint32_t dc_sound_registers[0x2000];
int16_t dc_audio[DC_AUDIO_FRAMES][2];
unsigned dc_audio_count;
uint8_t *arm7_changed;
uint32_t arm7_altered;

static arm7_cpu arm;
static uint8_t *pristine;
static uint64_t sample;
static uint32_t touched, touched_end;  // the part of the driver that may have been written over since it was compared
static int from_arm;
#define REG(address) dc_sound_registers[(address) >> 2]

int dc_sound_start(const uint8_t *driver) {
  const uint32_t size = arm7_image.size;
  free(pristine), free(arm7_changed);
  pristine = NULL, arm7_changed = NULL;
  if (size) {
    if (!driver || arm7_image.address > DC_SOUND_RAM_BYTES || size > DC_SOUND_RAM_BYTES - arm7_image.address || !(pristine = malloc(size)) || !(arm7_changed = calloc(size / 4, 1))) return 0;
    memcpy(pristine, driver, size);
  }
  memset(arm7_ram, 0, sizeof arm7_ram);
  memset(dc_sound_registers, 0, sizeof dc_sound_registers);
  REG(ARM_RESET) = 1;  // held
  memset(&arm, 0, sizeof arm);
  arm7_altered = 0, sample = 0, from_arm = 0, touched = 0, touched_end = size, dc_audio_count = 0;
  dc_synth_start();
  return 1;
}

static void compare(uint32_t word) {
  const uint8_t now = memcmp(arm7_ram + arm7_image.address + 4 * word, pristine + 4 * word, 4) != 0;
  arm7_altered += now, arm7_altered -= arm7_changed[word];
  arm7_changed[word] = now;
}
void dc_sound_touched(uint32_t offset, uint32_t bytes) {
  const uint32_t image = arm7_image.address, size = arm7_image.size;
  if (offset >= image + size || offset + bytes <= image) return;
  const uint32_t from = offset < image ? 0 : offset - image, to = offset + bytes - image < size ? offset + bytes - image : size;
  if (!touched_end || from < touched) touched = from;
  if (to > touched_end) touched_end = to;
}

// --- Interrupts --------------------------------------------------------------------------------------------------------------

static uint32_t pending(void) { return REG(ARM_PENDING) & REG(ARM_ENABLE) & 0x7ffu; }
static uint32_t level(void) {  // of the lowest cause; those from the second timer on share one
  const uint32_t causes = pending();
  unsigned n = 0;
  if (!causes) return 0;
  while (!(causes >> n & 1u)) ++n;
  if (n > 7) n = 7;
  return (REG(ARM_LEVEL) >> n & 1u) | (REG(ARM_LEVEL + 4) >> n & 1u) << 1 | (REG(ARM_LEVEL + 8) >> n & 1u) << 2;
}
static void raise(uint32_t causes) { REG(ARM_PENDING) |= causes, REG(MAIN_PENDING) |= causes; }
int dc_sound_interrupt(void) { return (REG(MAIN_PENDING) & REG(MAIN_ENABLE) & 0x7ffu) != 0; }

// --- Registers ---------------------------------------------------------------------------------------------------------------

// The effect processor's own memories: a value's low bits at one address and the 16 above them at the next.
static int32_t *work(uint32_t offset, unsigned *low) {
  const unsigned n = (offset - WORK) >> 3;
  *low = offset < 0x4500 ? 8 : 4;
  return offset < 0x4400 ? dc_effect.temp + n : offset < 0x4500 ? dc_effect.mems + (n - 128) : offset < 0x4580 ? dc_effect.mixs + (n - 160) : NULL;
}

static uint32_t read_register(uint32_t a) {
  if (a < COMMON || (a >= EFFECTS && a < WORK)) return REG(a);
  if (a >= WORK) {
    unsigned low = 0;
    const int32_t *value = work(a, &low);
    if (value) return (a & 4u ? (uint32_t)*value >> low : (uint32_t)*value & ((1u << low) - 1)) & 0xffffu;
    return a < 0x45c0 ? (uint16_t)dc_effect.efreg[(a - 0x4580) >> 2] : a < 0x45c8 ? (uint16_t)dc_effect.exts[(a - 0x45c0) >> 2] : 0;
  }
  dc_voice *v = dc_voices + (REG(MONITOR) >> 8 & 63u);
  switch (a) {
    case VOLUME: return (REG(a) & ~0xf0u) | 0x10u;  // version
    case MIDI_IN: return 0x900;                     // nothing came, and all was sent
    case STATE: {
      const uint32_t state = (uint32_t)v->looped << 15 | (uint32_t)v->stage << 13 | (REG(MONITOR) & 0x4000u ? v->cutoff : v->level >= 0x3c0 ? 0x1fffu : (uint32_t)v->level << 3);
      v->looped = 0;
      return state;
    }
    case POSITION: return v->at;
    case ARM_REQUEST: return level();
    default: return REG(a);
  }
}
uint32_t dc_sound_read(uint32_t a, unsigned width) {
  const uint32_t v = a & 2u ? 0 : read_register(a & 0x7ffcu);
  return width == 1 ? v >> (a & 1u) * 8 & 0xffu : v;
}

void dc_sound_write(uint32_t a, uint32_t value, unsigned width) {
  if (a & 2u) return;
  const uint32_t at = a & 0x7ffcu, old = REG(at), high = (a & 1u) * 8;
  const uint32_t v = width == 1 ? (old & 0xff00u >> high) | (value & 0xffu) << high : value & 0xffffu;
  const uint32_t given = width == 1 ? (value & 0xffu) << high : value & 0xffffu;
  if (at < VOICES) {
    REG(at) = v;
    if (!(at & 0x7cu) && (v & 0x8000u)) REG(at) = v & 0x7fffu, dc_synth_keys();
    return;
  }
  if (at >= WORK) {
    unsigned low = 0;
    int32_t *to = work(at, &low);
    if (to) {
      const uint32_t part = (1u << low) - 1, all = low == 8 ? 0xffffffu : 0xfffffu, before = (uint32_t)*to;
      const uint32_t now = (at & 4u ? (before & part) | v << low : (before & ~part) | (v & part)) & all;
      *to = (int32_t)(now ^ ((all + 1) >> 1)) - (int32_t)((all + 1) >> 1);
    }
    return;
  }
  switch (at) {
    case DMA_START: if (v & 1u) sh4_fail(SH4_DEVICE, 0x700000u + at); return;
    case ARM_PENDING: if (given & SOFTWARE_INTERRUPT) REG(at) |= SOFTWARE_INTERRUPT; return;
    case MAIN_PENDING: if (given & SOFTWARE_INTERRUPT) REG(at) |= SOFTWARE_INTERRUPT; return;
    case ARM_CLEAR: REG(ARM_PENDING) &= ~given; return;
    case MAIN_CLEAR: REG(MAIN_PENDING) &= ~given; return;
    case ARM_RESET:
      if (from_arm) return;
      REG(at) = v;
      if ((old & 1u) && !(v & 1u)) {
        memset(&arm, 0, sizeof arm);
        arm.status = 0xd3, arm.z = 1;
      }
      return;
    default: REG(at) = v; return;
  }
}

// --- The processor -----------------------------------------------------------------------------------------------------------

uint32_t arm7_bus_read(uint32_t address, unsigned width) {
  if (address < 0x800000u || address >= 0x808000u) sh4_fail(SH4_BUS, address);
  return dc_sound_read(address & 0x7fffu, width);
}
void arm7_bus_write(uint32_t address, uint32_t value, unsigned width) {
  if (address < ARM7_RAM_SPACE) {
    address &= ARM7_RAM_BYTES - 1;
    memcpy(arm7_ram + address, &value, width);
    compare((address - arm7_image.address) >> 2);
  } else if (address < 0x808000u && address >= 0x800000u) dc_sound_write(address & 0x7fffu, value, width);
  else sh4_fail(SH4_BUS, address);
}
_Noreturn void arm7_fail(arm7_stop why, uint32_t detail) { sh4_fail(why == ARM7_MISSING ? SH4_MISSING : why == ARM7_ILLEGAL ? SH4_ILLEGAL : SH4_CHANGED, detail); }

static void run(void) {
  if (touched_end) {
    for (uint32_t k = touched / 4; k < (touched_end + 3) / 4; ++k) compare(k);
    touched_end = 0;
  }
  from_arm = 1;
  arm.left += INSTRUCTIONS;
  while (arm.left > 0) {
    if (pending() && !(arm.status & 0x40u)) arm7_exception(&arm, 0x1c, 0x11, arm.r[15] + 4);
    const uint32_t at = arm.r[15] - arm7_image.address;
    if (at >= arm7_image.size) arm7_fail(ARM7_MISSING, arm.r[15]);
    arm7_image.pages[at >> 10](&arm);
  }
  from_arm = 0;
}
int dc_sound_stopped(uint32_t *pc) {
  const int inside = from_arm;
  from_arm = 0;
  *pc = arm.r[15];
  return inside;
}

static void timers(void) {
  raise(SAMPLE_INTERRUPT);
  for (unsigned n = 0; n < 3; ++n) {
    const uint32_t at = TIMERS + 4 * n, v = REG(at);
    if (sample & ((1u << (v >> 8 & 7u)) - 1)) continue;
    if ((v & 0xffu) == 0xffu) raise((uint32_t)TIMER_INTERRUPT << n);
    REG(at) = (v & 0x700u) | ((v + 1) & 0xffu);
  }
}

void dc_sound_run(uint64_t until) {
  for (; sample < until; ++sample) {
    timers();
    if (!(REG(ARM_RESET) & 1u)) run();
    dc_synth_sample();
  }
}
