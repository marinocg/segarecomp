#ifndef SEGARECOMP_SH2_RUNTIME_H
#define SEGARECOMP_SH2_RUNTIME_H
#include <stdint.h>
#include <string.h>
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
// With `single` it returns after every instruction it runs one at a time: a level
// above SR.I would be admitted by a lower mask, and only those can lower it.
// `cache`, if given, lets whole blocks run (ADR 0396); `line_wait` are the
// cycles an access that hits it is held for, by address bits 25 and 26.
typedef struct {
  uint32_t tags[4][64]; // address bits 28-10, bit 2 valid
  uint8_t bytes[4096], lru[64], ccr;
} sh2_cache;
// A block may run past `until` by what is left of it, but no instruction of one issues at `hard`.
typedef struct {
  uint64_t until, hard, last, waited;
  uint32_t stop[2], from;
  unsigned *wait;
  sh2_cache *cache;
  uint8_t line_wait[4];
  int single;
  unsigned held, held_before; // waits of a block so far, and before its last access
  unsigned turns;             // jumps backward it may still take without returning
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

// ---- Blocks (ADR 0396): what one needs beside the instructions' own effects ----
// Where a block may be left: the PC it goes on at, and what the instruction completed last left.
typedef struct {
  uint16_t pc, from, cycles, last, loaded;
  uint8_t inhibit, access;
} sh2_exit;
// Zero: the instruction at the PC has to run by itself. A block without cycles did nothing.
typedef int (*sh2_block)(sh2_state *, sh2_span *, unsigned entry);
enum { SH2_BLOCK_BYTES = 128 };
#if defined(__GNUC__) || defined(__clang__) // clang for Windows is only the second
#define SH2_COLD static __attribute__((noinline, unused))
#else
#define SH2_COLD static
#endif
#define SH2_SPLIT(value)                                                                           \
  do {                                                                                             \
    const uint64_t wide_ = (value);                                                                \
    mach = (uint32_t)(wide_ >> 32);                                                                \
    macl = (uint32_t)wide_;                                                                        \
  } while (0)
static const uint8_t sh2_lru_keep[] = {7, 0x19, 0x2a, 0x34}, sh2_lru_put[] = {0, 0x20, 0x14, 0xb};
static inline int sh2_way(const sh2_cache *k, uint32_t address) {
  const unsigned set = (address >> 4) & 63u;
  const uint32_t tag = (address & 0x1ffffc00u) | 4u;
  if (k->tags[2][set] == tag)
    return 2;
  if (k->tags[3][set] == tag)
    return 3;
  if (!(k->ccr & 8u)) {
    if (k->tags[0][set] == tag)
      return 0;
    if (k->tags[1][set] == tag)
      return 1;
  }
  return -1;
}
static inline void sh2_touch(sh2_cache *k, uint32_t address, int way) {
  uint8_t *lru = &k->lru[(address >> 4) & 63u];
  *lru = (uint8_t)((*lru & sh2_lru_keep[way]) | sh2_lru_put[way]);
}
static inline int sh2_same_set(uint32_t a, uint32_t b) { return !((a ^ b) & 0x3f0u); }
// The rest of a cache line, as this program was compiled from it.
SH2_COLD int sh2_line(sh2_state *s, sh2_span *b, uint32_t pc, const uint8_t *code, size_t size) {
  sh2_cache *k = b->cache;
  int way = sh2_way(k, pc);
  if (way < 0) {
    if (s->matches(s->ctx, s->image, pc, (uint16_t)(code[0] << 8 | code[1])) != 1 ||
        (way = sh2_way(k, pc)) < 0)
      return 0;
  }
  const uint8_t *line = k->bytes + (unsigned)way * 1024u + (pc & 1023u);
  if (size == 16 ? memcmp(line, code, 16) : memcmp(line, code, size))
    return 0;
  sh2_touch(k, pc, way);
  return 1;
}
// Accesses of a block. 0: refused, nothing done. 1: done. 2: done, in the set `pc` is cached in,
// so the code after it has to be looked at again.
static inline int sh2_done(sh2_span *b, uint32_t a, uint32_t pc) {
  b->held_before = b->held;
  b->held += *b->wait;
  *b->wait = 0;
  return 1 + sh2_same_set(a, pc);
}
// The value is below the answer's 32 bits.
SH2_COLD uint64_t sh2_load(sh2_state *s, sh2_span *b, uint32_t pc, uint32_t a, unsigned width) {
  uint32_t x = 0;
  if (a & (width - 1u))
    return 0;
  sh2_cache *k = b->cache;
  const int way = a < 0x20000000u ? sh2_way(k, a) : -1;
  if (way >= 0) {
    const uint8_t *p = k->bytes + (unsigned)way * 1024u + (a & 1023u);
    x = width == 4   ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
        : width == 2 ? (uint32_t)p[0] << 8 | p[1]
                     : p[0];
    sh2_touch(k, a, way);
    *b->wait = b->line_wait[(a >> 25) & 3u];
  } else if (s->bus(s->ctx, a, width, 0, &x) != SH2_OK) {
    *b->wait = 0;
    return 0;
  }
  return (uint64_t)sh2_done(b, a, pc) << 32 | sh2_extend(x, width);
}
SH2_COLD int sh2_store(sh2_state *s, sh2_span *b, uint32_t pc, uint32_t a, unsigned width,
                       uint32_t v) {
  uint32_t x = v & sh2_mask(width);
  if ((a & (width - 1u)) || s->bus(s->ctx, a, width, 1, &x) != SH2_OK) {
    *b->wait = 0;
    return 0;
  }
  return sh2_done(b, a, pc);
}
SH2_COLD int sh2_mac(sh2_state *s, sh2_span *b, uint32_t pc, uint32_t *rn, uint32_t *rm,
                     unsigned width) {
  const uint32_t first = *rn, second = *rm + (rn == rm ? width : 0u);
  if (sh2_accumulate(s, rn, rm, width) != SH2_OK) {
    *b->wait = 0;
    return 0;
  }
  return sh2_done(b, sh2_same_set(second, pc) ? second : first, pc);
}
static inline int sh2_turn(sh2_span *b) {
  if (!b->turns)
    return 0;
  --b->turns;
  return 1;
}
SH2_COLD void sh2_settle(sh2_state *s, sh2_span *b, const sh2_exit *x, unsigned base,
                         uint32_t pc0) {
  b->last = s->cycles + b->waited + (x->last - base) + (x->access ? b->held_before : b->held);
  b->from = pc0 + x->from;
  s->cycles += x->cycles - base;
  b->waited += b->held;
  b->held = 0;
  s->inhibit = x->inhibit;
  s->previous_load = x->loaded;
}
SH2_COLD int sh2_leave(sh2_state *s, sh2_span *b, const sh2_exit *x, unsigned base, uint32_t pc0,
                       uint32_t to) {
  if (x->cycles != base)
    sh2_settle(s, b, x, base, pc0);
  s->pc = to;
  return 1;
}
// After a jump inside a block: whether it may go on there. Everything up to it is settled.
SH2_COLD int sh2_again(sh2_state *s, sh2_span *b, const sh2_exit *x, unsigned *base, uint32_t pc0,
                       uint32_t to, unsigned before, unsigned longest, const uint8_t *code,
                       size_t size) {
  sh2_settle(s, b, x, *base, pc0);
  *base = before;
  const uint64_t t = s->cycles + b->waited;
  if (t >= b->until || t + longest >= b->hard || b->stop[0] - pc0 < SH2_BLOCK_BYTES ||
      b->stop[1] - pc0 < SH2_BLOCK_BYTES)
    return 0;
  if (to <= b->from && !b->turns)
    return 0;
  if (!sh2_line(s, b, to, code, size))
    return 0;
  if (to <= b->from)
    --b->turns;
  return 1;
}
SH2_COLD int sh2_leave_slot(sh2_state *s, sh2_span *b, const sh2_exit *x, unsigned base,
                            uint32_t pc0, uint32_t to, int untaken) {
  (void)sh2_leave(s, b, x, base, pc0, pc0 + x->pc);
  s->pending = 1;
  s->untaken = untaken;
  s->target = to;
  s->slot_image = s->image;
  s->slot_pc = s->pc;
  return 0;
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
  if (s->irq_level > 15 || s->irq_vector > 255 || s->nmi > 1 || s->address_error > 1 ||
      s->dma_error > 1)
    return SH2_BAD_INPUT;
  if (s->multiplier_interlock && s->multiplier_busy && s->wait_states)
    return SH2_TIMING_UNAVAILABLE;
  if (s->pending) {
    if (s->image != s->slot_image || s->pc != s->slot_pc)
      return SH2_SLOT_MISMATCH;
    if (s->untaken &&
        (s->address_error || s->dma_error || s->nmi || s->irq_level > ((s->sr >> 4) & 15u)))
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
