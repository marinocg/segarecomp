#ifndef SEGARECOMP_SH2_RUNTIME_H
#define SEGARECOMP_SH2_RUNTIME_H
#include <stdint.h>
typedef enum {
  SH2_OK,
  SH2_BUDGET,
  SH2_MISSING,
  SH2_MISSING_SLOT,
  SH2_SLOT_MISMATCH,
  SH2_ILLEGAL,
  SH2_ILLEGAL_SLOT,
  SH2_UNSUPPORTED,
  SH2_UNSUPPORTED_SLOT,
  SH2_CHANGED,
  SH2_ALIGNMENT,
  SH2_BUS_ERROR,
  SH2_CYCLE_OVERFLOW,
  SH2_UPDATE_UNAVAILABLE
} sh2_stop;

// A failed access must have no side effects. Bus values are guest integers, widths in bytes.
// The image selector and guard belong to the caller. Guard compares the instruction-visible view,
// never a device read. A null guard fails closed on every mutable entry.
typedef struct {
  uint32_t r[16], pc, sr, gbr, vbr, pr, mach, macl;
  uint32_t target;
  // Valid only while pending. A caller may switch images after the slot retires.
  uint32_t slot_image, slot_pc;
  int pending;
  uint64_t cycles;
  uint32_t image;
  void *ctx;
  sh2_stop (*bus)(void *, uint32_t, unsigned, int, uint32_t *);
  int (*matches)(void *, uint32_t, uint32_t, uint16_t);
  // One ordered byte read and write of (old & keep) ^ flip. Return old on success.
  // locked requires indivisibility across bus masters. Reject before effects if
  // unavailable. Any failure must leave no committed read or write side effects.
  sh2_stop (*update_byte)(void *ctx, uint32_t address, uint8_t keep, uint8_t flip, int locked,
                          uint8_t *old);
} sh2_state;
sh2_stop sh2_run(sh2_state *s, uint64_t instruction_budget);
static inline uint32_t sh2_mask(unsigned width) { return UINT32_MAX >> ((4u - width) * 8u); }
static inline uint32_t sh2_extend(uint32_t value, unsigned width) {
  const uint32_t sign = UINT32_C(1) << (width * 8u - 1u);
  return ((value & sh2_mask(width)) ^ sign) - sign;
}
static inline sh2_stop sh2_access(sh2_state *s, uint32_t address, unsigned width, int write,
                                  uint32_t *reg) {
  if (address & (width - 1u))
    return SH2_ALIGNMENT;
  if (!s->bus)
    return SH2_BUS_ERROR;
  uint32_t value = write ? (*reg & sh2_mask(width)) : 0;
  sh2_stop result = s->bus(s->ctx, address, width, write, &value);
  if (result == SH2_OK && !write)
    *reg = sh2_extend(value, width);
  return result == SH2_OK || result == SH2_ALIGNMENT ? result : SH2_BUS_ERROR;
}
#endif
