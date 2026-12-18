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
  SH2_UPDATE_UNAVAILABLE,
  SH2_PAIR_UNAVAILABLE,
  SH2_MAC_CONTEXT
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
  // Ordered, side-effect-free reads only. Refuse device or unstable memory.
  sh2_stop (*read_pair)(void *ctx, uint32_t first, uint32_t second, unsigned width, uint32_t *a,
                        uint32_t *b);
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
// Both factors fit signed 32 bits. Avoid out-of-range unsigned-to-signed casts.
static inline int64_t sh2_signed(uint32_t x, unsigned width) {
  uint32_t sign = UINT32_C(1) << (width * 8u - 1u);
  return (int64_t)((x & sh2_mask(width)) ^ sign) - sign;
}
static inline void sh2_split(sh2_state *s, uint64_t value) {
  s->mach = (uint32_t)(value >> 32);
  s->macl = (uint32_t)value;
}
static inline sh2_stop sh2_accumulate(sh2_state *s, uint32_t *rn, uint32_t *rm, unsigned width) {
  const uint32_t first = *rn, second = *rm + (rn == rm ? width : 0u);
  const int saturate = (s->sr & 2u) != 0;
  if ((first | second) & (width - 1u))
    return SH2_ALIGNMENT;
  // Saturated long input must already represent a signed 48-bit value.
  if (saturate && width == 4 && sh2_extend(s->mach, 2) != s->mach)
    return SH2_MAC_CONTEXT;
  if (!s->read_pair)
    return SH2_PAIR_UNAVAILABLE;
  uint32_t a = 0, b = 0;
  sh2_stop status = s->read_pair(s->ctx, first, second, width, &a, &b);
  if (status != SH2_OK)
    return status == SH2_PAIR_UNAVAILABLE ? status : SH2_BUS_ERROR;
  int64_t product = sh2_signed(a, width) * sh2_signed(b, width);
  if (!saturate) {
    uint64_t acc = ((uint64_t)s->mach << 32) | s->macl;
    sh2_split(s, acc + (uint64_t)product);
  } else {
    // At most a signed 48-bit accumulator plus a signed 32 x 32 product.
    int64_t acc = width == 2 ? sh2_signed(s->macl, 4)
                             : sh2_signed(s->mach, 2) * INT64_C(4294967296) + s->macl;
    int64_t limit = INT64_C(1) << (width == 2 ? 31 : 47);
    int64_t sum = acc + product;
    if (sum >= limit)
      sum = limit - 1;
    if (sum < -limit)
      sum = -limit;
    if (width == 2)
      s->macl = (uint32_t)sum;
    else
      sh2_split(s, (uint64_t)sum);
  }
  *rn += width;
  *rm += width;
  return SH2_OK;
}
#endif
