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
  SH2_MAC_CONTEXT,
  SH2_EVENT,
  SH2_SLEEPING,
  SH2_FRAME_ERROR,
  SH2_ADDRESS_ERROR, // Bus completed with a defined value. Latch vector 9.
  SH2_DEADLINE,
  SH2_TIMING_UNAVAILABLE,
  SH2_BAD_INPUT
} sh2_stop;

// The bus stages both writes and the vector read in this order. A failure
// commits nothing, even when the vector aliases a stack location.
typedef struct {
  uint32_t sr_address, sr, pc_address, pc, vector_address;
} sh2_frame;
typedef enum { SH2_NO_RESET, SH2_POWER_ON, SH2_MANUAL } sh2_reset;

// A failed access must have no side effects. Bus values are guest integers, widths in bytes.
// The image selector and guard belong to the caller. Guard compares the instruction-visible view,
// never a device read. A null guard fails closed on every mutable entry.
typedef struct {
  uint32_t r[16], pc, sr, gbr, vbr, pr, mach, macl;
  uint32_t target;
  // Valid only while pending. A caller may switch images after the slot retires.
  uint32_t slot_image, slot_pc;
  int pending, untaken;
  uint64_t cycles;
  // Absolute inclusive retirement limit. One-shot extra bus states are
  // supplied before a step and consumed only on successful retirement.
  uint64_t deadline;
  uint32_t wait_states;
  unsigned previous_load;
  int deadline_enabled, load_interlock;
  // Fixed, uncontended IF and MA only. Remaining first-MA interlock.
  int multiplier_interlock;
  unsigned multiplier_busy;
  uint32_t image;
  // Guest address of source offset 0 while a dynamic (position-independent) image is selected.
  uint32_t dynamic_base;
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
  sh2_stop (*frame)(void *ctx, const sh2_frame *frame, uint32_t *handler);
  sh2_reset reset;
  // Latched requests and one externally arbitrated, level-sensitive IRQ.
  unsigned nmi, address_error, dma_error, irq_level, irq_vector;
  int sleeping, inhibit;
} sh2_state;
sh2_stop sh2_run(sh2_state *s, uint64_t instruction_budget);
// Straight-line execution for a caller that knows no boundary work is due: no
// reset, exception, wait states or interrupt above SR.I (nor one appearing on
// the way). Returns SH2_BUDGET after the first instruction that reaches
// `until`, a PC not above its own, or a stop PC. Any other result belongs to
// the instruction at the current PC. `last` and `from` are the cycle at which
// the last completed instruction issued (SLEEP completes) and its PC; they are
// not written if there was none. The bus leaves in `wait` the cycles it held
// an instruction for. They are added to `waited` and pass before the next one:
// `until` and `last` count them, the state's own cycles do not.
typedef struct {
  uint64_t until, last, waited;
  uint32_t stop[2], from;
  unsigned *wait;
} sh2_span;
sh2_stop sh2_burst(sh2_state *s, sh2_span *span);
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
  if (result == SH2_ADDRESS_ERROR) {
    s->address_error = 1;
    result = SH2_OK;
  }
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
static inline sh2_stop sh2_reserve(const sh2_state *s, unsigned nominal, unsigned stall,
                                   uint64_t *total) {
  *total = (uint64_t)nominal + stall + s->wait_states;
  if (UINT64_MAX - s->cycles < *total)
    return SH2_CYCLE_OVERFLOW;
  if (s->deadline_enabled && s->cycles + *total > s->deadline)
    return SH2_DEADLINE;
  return SH2_OK;
}
static inline void sh2_commit(sh2_state *s, uint64_t total, unsigned loaded, unsigned delay) {
  if (s->multiplier_interlock) {
    unsigned remaining = s->multiplier_busy > total ? s->multiplier_busy - (unsigned)total : 0;
    s->multiplier_busy = delay ? delay : remaining;
  }
  s->cycles += total;
  s->wait_states = 0;
  s->previous_load = loaded;
}
static inline void sh2_clear_slot(sh2_state *s) {
  s->pending = s->untaken = 0;
  s->slot_image = s->slot_pc = s->target = 0;
}
static inline sh2_stop sh2_enter(sh2_state *s, unsigned vector, uint32_t saved_pc, unsigned level,
                                 sh2_stop unavailable, unsigned states) {
  if (s->pending && s->untaken)
    return SH2_UNSUPPORTED_SLOT;
  if (!s->frame)
    return unavailable;
  if ((s->r[15] | s->vbr) & 3u)
    return SH2_FRAME_ERROR;
  // IF-to-handler-IF distance in Hitachi figures 7.93 and 7.95-97.
  // Distinguish causes by the calling path, never by vector number.
  uint64_t total;
  sh2_stop timing = sh2_reserve(s, states, 0, &total);
  if (timing != SH2_OK)
    return timing;
  sh2_frame f = {s->r[15] - 4u, s->sr, s->r[15] - 8u, saved_pc, s->vbr + vector * 4u};
  uint32_t handler = 0;
  if (s->frame(s->ctx, &f, &handler) != SH2_OK)
    return SH2_FRAME_ERROR;
  sh2_commit(s, total, 0, 0);
  s->r[15] = f.pc_address;
  s->pc = handler;
  if (level)
    s->sr = (s->sr & ~0xf0u) | (level << 4);
  sh2_clear_slot(s);
  s->sleeping = s->inhibit = 0;
  return SH2_EVENT;
}

static inline sh2_stop sh2_return(sh2_state *s) {
  uint32_t sp = s->r[15], pc = 0, sr = 0;
  if (sp & 3u)
    return SH2_FRAME_ERROR;
  if (!s->read_pair)
    return SH2_PAIR_UNAVAILABLE;
  if (s->read_pair(s->ctx, sp, sp + 4u, 4, &pc, &sr) != SH2_OK)
    return SH2_FRAME_ERROR;
  s->r[15] += 8u;
  s->sr = sr & 0x3f3u;
  s->target = pc;
  return SH2_OK;
}

// Called only at a positive-budget boundary. An accepted event yields
// before fetching the handler so the caller can select its compiled image.
static inline sh2_stop sh2_boundary(sh2_state *s) {
  if (s->reset != SH2_NO_RESET) {
    if (s->reset != SH2_POWER_ON && s->reset != SH2_MANUAL)
      return SH2_BAD_INPUT;
    if (s->deadline_enabled || s->wait_states)
      return SH2_TIMING_UNAVAILABLE;
    uint32_t base = s->reset == SH2_POWER_ON ? 0u : 8u, pc = 0, sp = 0;
    if (!s->read_pair)
      return SH2_PAIR_UNAVAILABLE;
    if (s->read_pair(s->ctx, base, base + 4u, 4, &pc, &sp) != SH2_OK)
      return SH2_FRAME_ERROR;
    s->pc = pc;
    s->r[15] = sp;
    s->previous_load = s->multiplier_busy = 0;
    s->vbr = 0;
    s->sr = 0xf0u;
    sh2_clear_slot(s);
    s->sleeping = s->inhibit = 0;
    s->nmi = s->address_error = s->dma_error = 0;
    s->reset = SH2_NO_RESET;
    return SH2_EVENT;
  }
  if (s->irq_level > 15 || s->irq_vector > 255 || s->nmi > 1 || s->address_error > 1 || s->dma_error > 1)
    return SH2_BAD_INPUT;
  if (s->multiplier_interlock && s->multiplier_busy && s->wait_states)
    return SH2_TIMING_UNAVAILABLE;
  if (s->pending) {
    if (s->image != s->slot_image || s->pc != s->slot_pc)
      return SH2_SLOT_MISMATCH;
    if (s->untaken && (s->address_error || s->dma_error || s->nmi || s->irq_level > ((s->sr >> 4) & 15u)))
      return SH2_UNSUPPORTED_SLOT;
    return SH2_OK;
  }
  if (s->address_error || (s->pc & 1u)) {
    sh2_stop status = sh2_enter(s, 9, s->pc, 0, SH2_ALIGNMENT, 9);
    if (status == SH2_EVENT)
      s->address_error = 0;
    return status;
  }
  if (s->dma_error) {
    sh2_stop status = sh2_enter(s, 10, s->pc, 0, SH2_FRAME_ERROR, 9);
    if (status == SH2_EVENT)
      s->dma_error = 0;
    return status;
  }
  if (!s->inhibit) {
    if (s->nmi) {
      sh2_stop status = sh2_enter(s, 11, s->pc, 15, SH2_FRAME_ERROR, 9);
      if (status == SH2_EVENT)
        s->nmi = 0;
      return status;
    }
    if (s->irq_level > ((s->sr >> 4) & 15u))
      return sh2_enter(s, s->irq_vector, s->pc, s->irq_level, SH2_FRAME_ERROR, 9);
  }
  return s->sleeping ? SH2_SLEEPING : SH2_OK;
}
#endif
