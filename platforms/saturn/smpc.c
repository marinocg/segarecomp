#include "video.h"
#include <string.h>

// The frontend supplies pressed bits in wire order, with 1 meaning down.
// Sample both ports on the same command edge, independent of host time.
void sat_pad(sat_machine *m, unsigned port, int connected, uint16_t pressed) {
  if (port < 2) {
    m->smpc.tap[port] = 0;
    m->smpc.peripheral[port][0][0] = 0;
    m->smpc.connected[port] = connected != 0;
    m->smpc.buttons[port] = (uint16_t)(~pressed | 7);
  }
}

int sat_device(sat_machine *m, unsigned port, unsigned slot, int tap, const uint8_t *device,
               unsigned length) {
  if (port >= 2 || slot >= (tap ? 6u : 1u) || (!device && length) ||
      (device && !((length == 3 && device[0] == 2) || (length == 7 && device[0] == 0x16))))
    return 0;
  if (m->smpc.tap[port] != !!tap)
    memset(m->smpc.peripheral[port], 0, sizeof m->smpc.peripheral[port]);
  m->smpc.tap[port] = tap != 0;
  uint8_t *dst = m->smpc.peripheral[port][slot];
  if (device)
    memcpy(dst, device, length);
  else
    dst[0] = 0;
  if (!tap) {
    m->smpc.connected[port] = device != NULL;
    m->smpc.buttons[port] = device ? (uint16_t)(device[1] * 256 + device[2]) : UINT16_MAX;
  }
  return 1;
}

// Capture the wires once. Continuations drain that same snapshot.
static void capture(sat_machine *m) {
  uint8_t *p = m->smpc.packet;
  for (unsigned i = 0; i < 2; i++) {
    int tap = m->smpc.tap[i];
    if (!tap && !m->smpc.connected[i]) {
      *p++ = 0xf0;
      continue;
    }
    *p++ = tap ? 0x16 : 0xf1;
    for (unsigned j = 0; j < (tap ? 6u : 1u); j++) {
      const uint8_t *d = m->smpc.peripheral[i][j];
      if (*d) {
        unsigned size = 1 + (*d & 15);
        memcpy(p, d, size);
        p += size;
      } else if (tap)
        *p++ = 0xff;
      else {
        *p++ = 2;
        *p++ = (uint8_t)(m->smpc.buttons[i] >> 8);
        *p++ = (uint8_t)m->smpc.buttons[i];
      }
    }
  }
  m->smpc.length = (uint8_t)(p - m->smpc.packet);
  m->smpc.position = 0;
}

static unsigned decimal(unsigned b) {
  return (b & 15) > 9 || (b >> 4) > 9 ? 100 : (b >> 4) * 10 + (b & 15);
}

static uint8_t bcd(unsigned n) { return (uint8_t)(n / 10 * 16 + n % 10); }

static unsigned days(unsigned year, unsigned month) {
  static const unsigned lengths[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return lengths[month] + (month == 2 && !(year % 4) && (year % 100 || !(year % 400)));
}

static int valid(const uint8_t *t) {
  unsigned year = decimal(t[0]) * 100 + decimal(t[1]), month = t[2] & 15;
  return decimal(t[0]) < 100 && decimal(t[1]) < 100 && month && month <= 12 && t[2] < 0x70 &&
         t[3] && decimal(t[3]) <= days(year, month) && decimal(t[4]) < 24 && decimal(t[5]) < 60 &&
         decimal(t[6]) < 60;
}

// Common denominator for both master clocks, preserving fractional seconds
// exactly even when the guest switches clock modes repeatedly.
static const uint64_t rtc_units = 3843377153200ull;
static uint64_t phase(const sat_machine *m) {
  return m->smpc.fraction + ((m->now - m->smpc.epoch) % m->smpc.hz) * (rtc_units / m->smpc.hz);
}
static void clock_at(const sat_machine *m, uint8_t *t) {
  const uint8_t *base = m->smpc.time;
  unsigned year = decimal(base[0]) * 100 + decimal(base[1]), month = base[2] & 15;
  uint64_t seconds = (m->now - m->smpc.epoch) / m->smpc.hz + phase(m) / rtc_units +
                     decimal(base[4]) * 3600 + decimal(base[5]) * 60 + decimal(base[6]);
  t[6] = bcd((unsigned)(seconds % 60));
  t[5] = bcd((unsigned)(seconds / 60 % 60));
  t[4] = bcd((unsigned)(seconds / 3600 % 24));
  unsigned elapsed = (unsigned)(seconds / 86400);
  unsigned day = decimal(base[3]) + elapsed;
  while (day > days(year, month)) {
    day -= days(year, month);
    if (++month == 13) {
      month = 1;
      year = (year + 1) % 10000;
    }
  }
  t[0] = bcd(year / 100);
  t[1] = bcd(year % 100);
  t[2] = (uint8_t)((((base[2] >> 4) + elapsed) % 7) * 16 + month);
  t[3] = bcd(day);
}

sh2_stop sat_smpc(sat_machine *m, unsigned off, int write, uint32_t *x) {
  if (!(off & 1))
    return SH2_BUS_ERROR;
  if (off == 0x7f) {
    if (write)
      m->smpc.exle = (uint8_t)(*x & 3);
    else
      *x = m->smpc.exle;
    return SH2_OK;
  }
  if (off == 0x7d) {
    if (!write)
      *x = m->smpc.iosel;
    else if (*x <= 3 && (!m->command || m->command == 0x10))
      m->smpc.iosel = (uint8_t)*x;
    else
      return SH2_UNSUPPORTED;
    return SH2_OK;
  }
  if (off >= 0x75 && off <= 0x7b) {
    unsigned port = (off >> 1) & 1;
    // The ports are the processor's own while the SMPC gathers what INTBACK asked for.
    if ((m->command && m->command != 0x10) || (off < 0x79 && !(m->smpc.iosel & (1u << port))))
      return SH2_BUS_ERROR;
    if (off >= 0x79) {
      if (!write)
        *x = m->smpc.ddr[port];
      else if (*x == 0x60 || !*x)
        m->smpc.ddr[port] = (uint8_t)*x;
      else
        return SH2_UNSUPPORTED;
    } else if (m->smpc.ddr[port] != 0x60)
      return SH2_UNSUPPORTED;
    else if (write)
      m->smpc.pdr[port] = (uint8_t)*x;
    else {
      unsigned select = (m->smpc.pdr[port] >> 5) & 3;
      unsigned pad = m->smpc.buttons[port];
      const unsigned shift[] = {4, 12, 8};
      unsigned data = select == 3 ? 4 | (pad & 8) : (pad >> shift[select]) & 15;
      *x = (m->smpc.pdr[port] & 0x80u) | (m->smpc.connected[port] ? 16 | data : 31);
    }
    return SH2_OK;
  }
  if (!write) {
    if (off == 0x63)
      *x = m->command != 0 || m->smpc.sf;
    else if (off == 0x61)
      *x = m->smpc.status;
    else if (off >= 0x21 && off <= 0x5f)
      *x = m->smpc.out[(off - 0x21) / 2];
    else
      return SH2_UNSUPPORTED;
    return SH2_OK;
  }
  if (m->command == 0x10 && off <= 13) { // it has read its own already
    m->smpc.in[off / 2] = (uint8_t)*x;
    return SH2_OK;
  }
  if (m->command == 0x10 && off == 0x63 && *x == 1)
    return SH2_OK;
  // A command nothing can refuse waits its turn: sound on and off, and the reset button.
  if (m->command == 0x10 && off == 0x1f && (*x == 6 || *x == 7 || *x == 0x19 || *x == 0x1a)) {
    m->smpc.waiting = (uint8_t)(0x80 | *x);
    return SH2_OK;
  }
  if (m->command)
    return SH2_BUS_ERROR;
  if (off == 1 && m->smpc.position < m->smpc.length) {
    if (*x & 64) {
      m->smpc.position = m->smpc.length = 0;
      m->smpc.status = 0;
      return SH2_OK;
    }
    if ((*x ^ m->smpc.in[0]) & 128) {
      if (!m->command_ticks || UINT64_MAX - m->now < m->command_ticks)
        return SH2_BUS_ERROR;
      m->smpc.in[0] = (uint8_t)*x;
      m->command = 0x110;
      m->command_due = m->now + m->command_ticks;
      return SH2_OK;
    }
    // Neither continue nor break: the register is only stored, for the next command,
    // which ends this one.
  }
  if (off <= 13) {
    m->smpc.in[off / 2] = (uint8_t)*x;
    return SH2_OK;
  }
  if (off == 0x63 && *x <= 1) {
    m->smpc.sf = (uint8_t)*x;
    return SH2_OK;
  }
  const uint32_t after = *x == SAT_SSHON ? m->release_ticks : *x == 0x10 ? m->intback_ticks : 0;
  if (off != 0x1f || !m->command_ticks || UINT64_MAX - m->now < (uint64_t)m->command_ticks + after)
    return SH2_BUS_ERROR;
  // MSHON: the master SH-2 is already running, so the command only
  // completes. Its code is zero, the idle sentinel, so track it as 0x100.
  if (!*x) {
    m->command = 0x100;
    m->command_due = m->now + m->command_ticks;
    return SH2_OK;
  }
  switch (*x) {
  // SSHOFF of a held slave only reasserts its reset, which titles do
  // before SSHON. SSHON of a running slave stays refused.
  case SAT_SSHON:
    if (!m->chip[SAT_SLAVE].held)
      return SH2_BUS_ERROR;
    break;
  case SAT_SSHOFF:
    break;
  case 6:
  case 7:
  case 0xd:
  case 0x18:
    break;
  case 0xe:
  case 0xf:
    if (!m->video)
      return SH2_BUS_ERROR;
    break;
  case 0x10:
    if (m->smpc.iosel || !((m->smpc.in[0] == 1 &&
                            (m->smpc.in[1] == 0 || m->smpc.in[1] == 2 || (m->smpc.in[1] & 8))) ||
                           (!m->smpc.in[0] && (m->smpc.in[1] & 8))))
      return SH2_UNSUPPORTED;
    break;
  case 0x16:
    if (!valid(m->smpc.in))
      return SH2_BAD_INPUT;
    break;
  case 0x17:
  case 0x19:
  case 0x1a:
    break;
  default:
    return SH2_BUS_ERROR;
  }
  m->command = *x;
  m->smpc.asked[0] = m->smpc.in[0], m->smpc.asked[1] = m->smpc.in[1];
  m->command_due = m->now + m->command_ticks;
  // The SMPC gathers the clock and the pads first. A program may note that it asked after asking,
  // and its interrupt must not come before that.
  if (*x == 0x10)
    m->command_due += m->intback_ticks;
  // A change of the clock takes a tenth of a second. The firmware sleeps in standby meanwhile.
  if (*x == 0xe || *x == 0xf)
    m->command_due += SAT_HZ / 10;
  return SH2_OK;
}

void sat_reset_button(sat_machine *m, int pressed) {
  if (pressed && !m->smpc.reset_pressed && !m->smpc.reset_disabled)
    m->chip[0].cpu.nmi = 1;
  m->smpc.reset_pressed = !!pressed;
}

void sat_smpc_complete(sat_machine *m) {
  uint8_t *out = m->smpc.out;
  switch (m->command) {
  case 6:
  case 7:
    if (m->command == 7)
      m->audio.started = 0;
    m->sound_held = m->command == 7;
    break;
  case 0x18:
    m->chip[0].cpu.nmi = 1;
    break;
  case 0xd:
    sat_system_reset(m);
    break;
  case 0xe:
  case 0xf: {
    uint8_t now[7];
    clock_at(m, now);
    m->smpc.fraction = phase(m) % rtc_units;
    memcpy(m->smpc.time, now, 7);
    m->smpc.epoch = m->now;
    m->smpc.hz = m->command == 14 ? SAT_HZ : 26842600;
    sat_slave(m, 0);
    m->audio.started = 0;
    m->sound_held = 1;
    sat_video_reset(m->video, m->now);
    m->video->reg[1] = (uint8_t)(m->command == 14);
    m->video->width = m->command == 14 ? 352 : 320;
    m->chip[0].cpu.nmi = 1;
    break;
  }
  case 0x19:
  case 0x1a:
    m->smpc.reset_disabled = m->command == 0x1a;
    break;
  case 0x100:
    break;
  case SAT_SSHON:
  case SAT_SSHOFF:
    sat_slave(m, m->command == SAT_SSHON);
    if (m->command == SAT_SSHON)
      m->chip[SAT_SLAVE].ready += m->release_ticks;
    break;
  case 0x16:
    m->smpc.time_set = 1;
    m->smpc.fraction = 0;
    memcpy(m->smpc.time, m->smpc.in, 7);
    m->smpc.epoch = m->now;
    break;
  case 0x17:
    memcpy(m->smpc.settings, m->smpc.in, 4);
    break;
  case 0x110:
  case 0x10:
    memset(out, 0, 32);
    if (m->command == 16) {
      m->smpc.length = m->smpc.position = 0;
      if (m->smpc.asked[1] & 8)
        capture(m);
    }
    if (m->command == 16 && m->smpc.asked[0]) {
      out[9] = m->smpc.region;
      out[10] = (uint8_t)(m->smpc.hz == SAT_HZ ? 0x40 : 0);
      m->smpc.status = m->smpc.length ? 0x60 : 0x40;
      out[0] = (uint8_t)((m->smpc.reset_disabled ? 0x40 : 0) | (m->smpc.time_set ? 0x80 : 0));
      clock_at(m, out + 1);
      memcpy(out + 12, m->smpc.settings, 4);
    } else {
      unsigned size = (unsigned)m->smpc.length - m->smpc.position;
      // Bit 6 marks the first peripheral data of a command. Some titles drop a packet without it.
      m->smpc.status = (uint8_t)(0x80 | (m->smpc.position ? 0 : 0x40) | (size > 32 ? 0x20 : 0));
      if (size > 32)
        size = 32;
      memcpy(out, m->smpc.packet + m->smpc.position, size);
      m->smpc.position += (uint8_t)size;
      if (size >= 32) {
        m->smpc.pending = 1;
        m->smpc.sf = 0;
        m->command = 0;
        ++m->completed;
        return;
      }
    }
    m->smpc.pending = 1;
    break;
  }
  out[31] = (uint8_t)m->command;
  m->smpc.sf = 0;
  m->command = 0;
  ++m->completed;
  if (m->smpc.waiting) {
    uint32_t next = m->smpc.waiting & 0x7f;
    m->smpc.waiting = 0;
    (void)sat_smpc(m, 0x1f, 1, &next);
  }
}
