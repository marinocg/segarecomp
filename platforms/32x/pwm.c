// The PWM sound part (X, PWM): two channels with a FIFO of three samples each. Its timer also
// raises the processors' PWM interrupt and asks DMA channel 1 for the next samples.
#include "machine.h"

enum { CONTROL = 24, CYCLE = 25 };
static const uint64_t kHz = UINT64_C(53693175) * 3; // one SH-2 cycle is 7 of these

static uint32_t period(const s32x_machine *m) {
  const uint32_t n = (m->regs[CYCLE] - 1u) & 0xfff;
  return n ? n : 0x1000;
}

// The output is the average over each 44.1 kHz window, without its resting level.
static void sound(s32x_machine *m, uint64_t cycle) {
  const uint64_t to = cycle * 7;
  int32_t level[2];
  const int32_t whole = (int32_t)period(m);
  for (unsigned i = 0; i < 2; ++i)
    level[i] = (int32_t)(((int64_t)m->pwm_level[i] * 2 - whole) * 14000 / whole);
  if (whole < 32) // the part is off
    level[0] = level[1] = 0;
  while (m->audio_mark < to) {
    const uint64_t start = (m->audio_write * kHz + S32X_RATE - 1) / S32X_RATE;
    const uint64_t end = ((m->audio_write + 1) * kHz + S32X_RATE - 1) / S32X_RATE;
    const uint64_t stop = end < to ? end : to;
    for (unsigned i = 0; i < 2; ++i)
      m->audio_sum[i] += (int64_t)level[i] * (int64_t)(stop - m->audio_mark);
    m->audio_mark = stop;
    if (stop < end)
      break;
    for (unsigned i = 0; i < 2; ++i) {
      m->audio[m->audio_write % S32X_AUDIO_RING][i] = (int16_t)(m->audio_sum[i] / (int64_t)(end - start));
      m->audio_sum[i] = 0;
    }
    ++m->audio_write;
  }
}

void s32x_pwm_run(s32x_machine *m, uint64_t cycle) {
  if (m->pwm_next + (1u << 20) < cycle) // long after it was last looked at: nothing was playing
    m->pwm_next = cycle;
  while (m->pwm_next <= cycle) {
    sound(m, m->pwm_next);
    const unsigned control = m->regs[CONTROL];
    for (unsigned i = 0; i < 2; ++i)
      if (m->pwm_count[i]) {
        m->pwm_level[i] = m->pwm[i][0];
        m->pwm[i][0] = m->pwm[i][1], m->pwm[i][1] = m->pwm[i][2];
        --m->pwm_count[i];
      }
    if (m->pwm_timer <= 1) {
      m->pwm_timer = ((control >> 8) & 15) ? (control >> 8) & 15 : 16;
      s32x_raise(m, S32X_PWM);
      if (control & 0x80)
        s32x_dreq(m, 1);
    } else
      --m->pwm_timer;
    m->pwm_next += period(m);
  }
}

uint16_t s32x_pwm_register(s32x_machine *m, uint32_t at) {
  const unsigned n = (at & 0x3f) >> 1;
  if (n < 26)
    return m->regs[n];
  const unsigned left = m->pwm_count[0], right = m->pwm_count[1];
  const unsigned full = n == 26 ? left == 3 : n == 27 ? right == 3 : left == 3 || right == 3;
  const unsigned empty = n == 26 ? !left : n == 27 ? !right : !left && !right;
  return (uint16_t)(full << 15 | empty << 14);
}

static void push(s32x_machine *m, unsigned i, uint16_t v) {
  if (m->pwm_count[i] == 3)
    m->pwm[i][0] = m->pwm[i][1], m->pwm[i][1] = m->pwm[i][2], --m->pwm_count[i];
  m->pwm[i][m->pwm_count[i]++] = (uint16_t)((v - 1u) & 0xfff);
}

void s32x_pwm_write(s32x_machine *m, uint32_t at, unsigned width, uint32_t value, uint64_t cycle) {
  const unsigned n = (at & 0x3f) >> 1;
  uint16_t v = (uint16_t)value;
  s32x_pwm_run(m, cycle);
  if (width == 1)
    v = (uint16_t)(at & 1 ? (m->regs[n] & 0xff00u) | (value & 0xffu) : (m->regs[n] & 0xffu) | (value & 0xffu) << 8);
  if (n == CONTROL) {
    const unsigned timer = (v >> 8) & 15;
    if (timer != ((m->regs[CONTROL] >> 8) & 15u))
      m->pwm_timer = timer ? timer : 16;
    m->regs[CONTROL] = v & 0x0f8f;
  } else if (n == CYCLE) {
    m->regs[CYCLE] = v & 0xfff;
    m->pwm_next = cycle + period(m);
  } else {
    m->regs[n] = v & 0xfff; // for a write of the other half
    if (width == 1 && !(at & 1)) // the sample goes in with its low byte
      return;
    if (n != 27)
      push(m, 0, v);
    if (n != 26)
      push(m, 1, v);
  }
}
