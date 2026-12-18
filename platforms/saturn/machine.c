#include "machine.h"
#include <string.h>

static uint8_t *ram(sat_machine *m, uint32_t address, unsigned width) {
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

static uint32_t read_be(const uint8_t *bytes, unsigned width) {
  uint32_t value = 0;
  for (unsigned i = 0; i < width; ++i)
    value = value << 8 | bytes[i];
  return value;
}

static void write_be(uint8_t *bytes, unsigned width, uint32_t value) {
  while (width) {
    bytes[--width] = (uint8_t)value;
    value >>= 8;
  }
}

sh2_stop sat_bus(void *ctx, uint32_t address, unsigned width, int write, uint32_t *value) {
  sat_chip *c = ctx;
  sat_machine *m = c->board;
  uint8_t *bytes = ram(m, address, width);
  if (!bytes)
    return SH2_BUS_ERROR;
  if (write)
    write_be(bytes, width, *value);
  else
    *value = read_be(bytes, width);
  if (m->trace)
    m->trace(m->observer, m->now, c->id, address, width, write, *value & sh2_mask(width));
  return SH2_OK;
}

static int matches(void *ctx, uint32_t image, uint32_t pc, uint16_t word) {
  sat_chip *c = ctx;
  const uint8_t *bytes = ram(c->board, pc, 2);
  return image == c->cpu.image && bytes && read_be(bytes, 2) == word;
}

static void restart(sat_chip *c, int start) {
  c->held = !start;
  c->cpu = (sh2_state){.ctx = c, .bus = sat_bus, .matches = matches,
                       .pc = c->boot.entry, .image = c->boot.image,
                       .vbr = c->boot.vbr, .r = {[15] = c->boot.stack_top}};
}

void sat_slave(sat_machine *m, int start) {
  restart(&m->chip[SAT_SLAVE], start);
}

sh2_stop sat_init(sat_machine *m, const sat_vector v[2], unsigned hz) {
  if (!m || !v || hz != SAT_HZ)
    return SH2_BAD_INPUT;
  for (unsigned i = 0; i < 2; ++i) {
    if (!v[i].image || !v[i].entry || (v[i].entry & 1) ||
        v[i].stack_top != SAT_HIGH + SAT_SIZE - i * 4096 ||
        v[i].vbr != SAT_LOW + i * 1024)
      return SH2_BAD_INPUT;
  }
  memset(m, 0, sizeof(*m));
  m->sound_held = 1;
  for (unsigned i = 0; i < 2; ++i) {
    sat_chip *c = &m->chip[i];
    c->board = m;
    c->id = i;
    c->boot = v[i];
    restart(c, i == SAT_MASTER);
  }
  return SH2_OK;
}
