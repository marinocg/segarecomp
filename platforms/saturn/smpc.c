#include "machine.h"
#include <string.h>

// The frontend supplies pressed bits in wire order, with 1 meaning down.
// Sample both ports on the same command edge, independent of host time.
void sat_pad(sat_machine *m, unsigned port, int connected, uint16_t pressed) {
  if (port < 2) {
    m->smpc.connected[port] = connected != 0;
    m->smpc.buttons[port] = (uint16_t)(~pressed | 7);
  }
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

static void clock_at(const sat_machine *m, uint8_t *t) {
  const uint8_t *base = m->smpc.time;
  unsigned year = decimal(base[0]) * 100 + decimal(base[1]), month = base[2] & 15;
  uint64_t seconds = (m->now - m->smpc.epoch) / SAT_HZ + decimal(base[4]) * 3600 +
                     decimal(base[5]) * 60 + decimal(base[6]);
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
  if (off == 0x7d) {
    if (!write)
      *x = m->smpc.iosel;
    else if (*x <= 3 && !m->command)
      m->smpc.iosel = (uint8_t)*x;
    else
      return SH2_UNSUPPORTED;
    return SH2_OK;
  }
  if (off >= 0x75 && off <= 0x7b) {
    unsigned port = (off >> 1) & 1;
    if (m->command || !(m->smpc.iosel & (1u << port)))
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
  if (m->command)
    return SH2_BUS_ERROR;
  if (off <= 13) {
    m->smpc.in[off / 2] = (uint8_t)*x;
    return SH2_OK;
  }
  if (off == 0x63 && *x <= 1) {
    m->smpc.sf = (uint8_t)*x;
    return SH2_OK;
  }
  if (off != 0x1f || !m->command_ticks ||
      UINT64_MAX - m->now < (uint64_t)m->command_ticks + (*x == SAT_SSHON ? m->release_ticks : 0u))
    return SH2_BUS_ERROR;
  switch (*x) {
  case SAT_SSHON:
  case SAT_SSHOFF:
    if ((*x == SAT_SSHON) != m->chip[SAT_SLAVE].held)
      return SH2_BUS_ERROR;
    break;
  case 0x10: // One packet, either status or both digital ports.
    if (m->smpc.iosel || !((m->smpc.in[0] == 1 && (m->smpc.in[1] == 0 || m->smpc.in[1] == 2)) ||
                           (!m->smpc.in[0] && m->smpc.in[1] == 8)))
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
  m->command_due = m->now + m->command_ticks;
  return SH2_OK;
}

void sat_smpc_complete(sat_machine *m) {
  uint8_t *out = m->smpc.out;
  switch (m->command) {
  case 0x19:
  case 0x1a:
    m->smpc.reset_disabled = m->command == 0x1a;
    break;
  case SAT_SSHON:
  case SAT_SSHOFF:
    sat_slave(m, m->command == SAT_SSHON);
    if (m->command == SAT_SSHON)
      m->chip[SAT_SLAVE].ready += m->release_ticks;
    break;
  case 0x16:
    memcpy(m->smpc.time, m->smpc.in, 7);
    m->smpc.epoch = m->now;
    break;
  case 0x17:
    memcpy(m->smpc.settings, m->smpc.in, 4);
    break;
  case 0x10:
    memset(out, 0, 32);
    if (m->smpc.in[0]) {
      m->smpc.status = 0x40;
      out[0] = m->smpc.reset_disabled ? 0x40 : 0;
      clock_at(m, out + 1);
      memcpy(out + 12, m->smpc.settings, 4);
    } else {
      m->smpc.status = 0x80;
      unsigned n = 0;
      for (unsigned i = 0; i < 2; ++i) {
        if (!m->smpc.connected[i]) {
          out[n++] = 0xf0;
          continue;
        }
        out[n++] = 0xf1;
        out[n++] = 2;
        out[n++] = (uint8_t)(m->smpc.buttons[i] >> 8);
        out[n++] = (uint8_t)m->smpc.buttons[i];
      }
    }
    m->smpc.pending = 1;
    break;
  }
  out[31] = (uint8_t)m->command;
  m->smpc.sf = 0;
  m->command = 0;
  ++m->completed;
}
