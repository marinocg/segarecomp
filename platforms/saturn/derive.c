#include "derive.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RECORD = 24, SENTINEL = 0x7ffffff0 };

typedef struct {
  uint8_t ram[2][SAT_SIZE];
  uint8_t defined[2][SAT_SIZE / 8];
  const uint8_t *rom;
  const char *reason;
  uint32_t at;
} isolated;

static uint32_t plain(uint32_t a) { return a >> 29 == 1 ? a & 0x1fffffffu : a; }

static uint32_t be(const uint8_t *p, unsigned w) {
  uint32_t v = 0;
  for (unsigned i = 0; i < w; ++i)
    v = v << 8 | p[i];
  return v;
}

// Work RAM bank and offset, or -1.
static int bank(uint32_t a, unsigned w, uint32_t *off) {
  a = plain(a);
  if (a - SAT_LOW <= SAT_SIZE - w) {
    *off = a - SAT_LOW;
    return 0;
  }
  if (a - SAT_HIGH <= SAT_SIZE - w) {
    *off = a - SAT_HIGH;
    return 1;
  }
  return -1;
}

static int is_defined(const isolated *x, int b, uint32_t off, unsigned w) {
  for (unsigned i = 0; i < w; ++i)
    if (!(x->defined[b][(off + i) / 8] & (1u << ((off + i) & 7))))
      return 0;
  return 1;
}

static void define(isolated *x, int b, uint32_t off, uint32_t n) {
  for (uint32_t i = 0; i < n; ++i)
    x->defined[b][(off + i) / 8] |= (uint8_t)(1u << ((off + i) & 7));
}

static sh2_stop refuse(isolated *x, const char *reason, uint32_t at) {
  if (!x->reason) {
    x->reason = reason;
    x->at = at;
  }
  return SH2_BUS_ERROR;
}

static sh2_stop access(isolated *x, uint32_t address, unsigned width, int write, uint32_t *value) {
  if ((width != 1 && width != 2 && width != 4) || (address & (width - 1)))
    return refuse(x, "misaligned access", address);
  uint32_t off;
  int b = bank(address, width, &off);
  if (b < 0) {
    if (!write && plain(address) <= SAT_ROM_SIZE - width) {
      *value = be(x->rom + plain(address), width);
      return SH2_OK;
    }
    return refuse(
        x, write && plain(address) < SAT_ROM_SIZE ? "write to the firmware" : "device access",
        address);
  }
  if (write) {
    for (unsigned i = 0; i < width; ++i)
      x->ram[b][off + i] = (uint8_t)(*value >> (8 * (width - 1 - i)));
    define(x, b, off, width);
    return SH2_OK;
  }
  if (!is_defined(x, b, off, width))
    return refuse(x, "read of undeclared memory", address);
  *value = be(x->ram[b] + off, width);
  return SH2_OK;
}

static sh2_stop bus(void *ctx, uint32_t address, unsigned width, int write, uint32_t *value) {
  return access(ctx, address, width, write, value);
}

static sh2_stop pair(void *ctx, uint32_t first, uint32_t second, unsigned width, uint32_t *a,
                     uint32_t *b) {
  sh2_stop s = access(ctx, first, width, 0, a);
  return s != SH2_OK ? s : access(ctx, second, width, 0, b);
}

static sh2_stop update(void *ctx, uint32_t address, uint8_t keep, uint8_t flip, int locked,
                       uint8_t *old) {
  (void)locked;
  uint32_t v = 0;
  sh2_stop s = access(ctx, address, 1, 0, &v);
  if (s != SH2_OK)
    return s;
  *old = (uint8_t)v;
  v = (uint32_t)((*old & keep) ^ flip);
  return access(ctx, address, 1, 1, &v);
}

static sh2_stop frame(void *ctx, const sh2_frame *f, uint32_t *handler) {
  (void)handler;
  return refuse(ctx, "exception", f->vector_address), SH2_FRAME_ERROR;
}

static int matches(void *ctx, uint32_t image, uint32_t pc, uint16_t word) {
  (void)image;
  isolated *x = ctx;
  uint32_t off;
  int b = bank(pc, 2, &off);
  if (b < 0)
    return plain(pc) <= SAT_ROM_SIZE - 2 && be(x->rom + plain(pc), 2) == word;
  return is_defined(x, b, off, 2) && be(x->ram[b] + off, 2) == word;
}

size_t sat_derivation_words_size(const uint32_t *w) { return RECORD + 2u * w[RECORD - 1]; }

size_t sat_derivation_input_size(const uint32_t *w) {
  size_t n = 0;
  for (uint32_t i = 0; i < w[RECORD - 1]; ++i)
    n += w[RECORD + 2 * i + 1];
  return n;
}

int sat_derive(const uint8_t *rom, const sat_dynamic *dynamic, unsigned count, const uint32_t *w,
               const uint8_t *inputs, uint8_t *out, char *why, size_t why_size) {
  isolated *x = calloc(1, sizeof *x);
  if (!x) {
    snprintf(why, why_size, "out of memory");
    return 2;
  }
  x->rom = rom;
  for (uint32_t i = 0; i < w[RECORD - 1]; ++i) {
    uint32_t address = w[RECORD + 2 * i], length = w[RECORD + 2 * i + 1], off;
    int b = bank(address, length, &off);
    if (b < 0) {
      free(x);
      snprintf(why, why_size, "input outside Work RAM");
      return 2;
    }
    memcpy(x->ram[b] + off, inputs, length);
    define(x, b, off, length);
    inputs += length;
  }
  uint32_t stage = w[1];
  sh2_state s = {.ctx = x,
                 .bus = bus,
                 .read_pair = pair,
                 .update_byte = update,
                 .frame = frame,
                 .matches = matches,
                 .pc = w[0],
                 .image = stage,
                 .pr = SENTINEL,
                 .sr = w[18],
                 .gbr = w[19]};
  memcpy(s.r, w + 2, sizeof s.r);
  uint32_t output = w[20], length = w[21], budget = w[22];
  int result = 2, switches = 0;
  while (budget) {
    sh2_stop status = sh2_run(&s, 1);
    if (status == SH2_BUDGET) {
      --budget;
      switches = 0;
      continue;
    }
    if ((status == SH2_MISSING || status == SH2_CHANGED) && !s.pending && !x->reason) {
      if (s.pc == SENTINEL) {
        uint32_t off = 0;
        int b = bank(output, length, &off);
        memcpy(out, x->ram[b] + off, length);
        result = 0;
        break;
      }
      // Another compiled image may own the PC: the stage, or a dynamic image
      // Work RAM is an exact copy of (ADR 0385).
      uint32_t image = 0, base = 0, before = s.image;
      int found = 0;
      if (s.image != stage) {
        s.image = stage;
        s.dynamic_base = 0;
        found = 1;
      } else if (sat_identify(dynamic, count, x->ram[0], x->ram[1], s.pc, NULL, NULL, 0, &image,
                              &base)) {
        s.image = image;
        s.dynamic_base = base;
        found = 1;
      }
      if (found && s.image != before && ++switches <= 2)
        continue;
    }
    snprintf(why, why_size, "stop %d at pc 0x%x: %s 0x%x", (int)status, (unsigned)s.pc,
             x->reason ? x->reason : "no compiled code", (unsigned)x->at);
    break;
  }
  if (!budget && result)
    snprintf(why, why_size, "budget exhausted at pc 0x%x", (unsigned)s.pc);
  free(x);
  return result;
}
