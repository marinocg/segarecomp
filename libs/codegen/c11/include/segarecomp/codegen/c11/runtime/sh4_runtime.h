#ifndef SEGARECOMP_SH4_RUNTIME_H
#define SEGARECOMP_SH4_RUNTIME_H
// What C11 code generated from SH-4 instructions needs of its host. Little-endian guest, little-endian host.
#include <math.h>
#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#define SH4_NORETURN [[noreturn]]
#define SH4_RESTRICT
#else
#define SH4_NORETURN _Noreturn
#define SH4_RESTRICT restrict
#endif

typedef enum {
  SH4_OK,
  SH4_MISSING,    // control reached an address that was not compiled
  SH4_ILLEGAL,    // an instruction this translator does not admit
  SH4_BUS,        // a misaligned access, or one to nothing we know
  SH4_CHANGED,    // compiled code is no longer what is in memory
  SH4_DEVICE,     // a device was asked for something that does not exist here
  SH4_DEADLINE
} sh4_stop;

typedef struct sh4_cpu {
  uint32_t r[16], bank[8];  // bank: the eight registers SR.RB does not select
  float fr[16], xf[16];     // bit patterns. xf: the bank FPSCR.FR does not select
  uint32_t pc, pr, sr, ssr, spc, sgr, gbr, vbr, dbr, mach, macl, fpul, fpscr;
  int32_t left;             // cycles until the next event, about one for each instruction
  int sleeping;
} sh4_cpu;

typedef void (*sh4_function)(sh4_cpu *SH4_RESTRICT, unsigned);
typedef struct { uint32_t pc; uint16_t function, label; } sh4_entry;
typedef struct { uint32_t start, end; } sh4_range;
typedef struct { uint32_t base, source, size; } sh4_copy;  // code of the image that runs at `base`
typedef struct {
  uint32_t base, size;
  const char *sha256;              // of the image the code was made from
  const sh4_function *functions;
  const sh4_entry *entries;
  size_t entry_count;
  const sh4_range *ranges;         // the bytes that were compiled, constants included
  size_t range_count;
  const sh4_copy *copies;
  size_t copy_count;
} sh4_program;
extern const sh4_program sh4_image;

#define SH4_RAM_BYTES 0x1000000u
extern uint8_t sh4_ram[SH4_RAM_BYTES];

// The machine.
uint32_t sh4_bus_read(uint32_t address, unsigned width);
void sh4_bus_write(uint32_t address, uint32_t value, unsigned width);
void sh4_prefetch(uint32_t address);
SH4_NORETURN void sh4_fail(sh4_stop why, uint32_t detail);

void sh4_set_sr(sh4_cpu *c, uint32_t value);
void sh4_set_fpscr(sh4_cpu *c, uint32_t value);  // also sets the host's rounding
void sh4_host_rounding(uint32_t fpscr);
void sh4_trap(sh4_cpu *c, uint32_t code);        // TRAPA. c->pc is the next instruction
void sh4_sincos(uint32_t angle, float *s, float *co);

#ifndef __cplusplus  // the rest is for generated code and the machine
#define SH4_IN_RAM(a, low) (((a) & (0x1c000000u | (low))) == 0x0c000000u)

static inline uint32_t sh4_r8(uint32_t a) {
  return SH4_IN_RAM(a, 0u) ? (uint32_t)(int32_t)(int8_t)sh4_ram[a & 0xffffffu] : (uint32_t)(int32_t)(int8_t)sh4_bus_read(a, 1);
}
static inline uint32_t sh4_r16(uint32_t a) {
  if (SH4_IN_RAM(a, 1u)) {
    int16_t v;
    memcpy(&v, sh4_ram + (a & 0xffffffu), 2);
    return (uint32_t)(int32_t)v;
  }
  return (uint32_t)(int32_t)(int16_t)sh4_bus_read(a, 2);
}
static inline uint32_t sh4_r32(uint32_t a) {
  if (SH4_IN_RAM(a, 3u)) {
    uint32_t v;
    memcpy(&v, sh4_ram + (a & 0xffffffu), 4);
    return v;
  }
  return sh4_bus_read(a, 4);
}
static inline void sh4_w8(uint32_t a, uint32_t v) {
  if (SH4_IN_RAM(a, 0u)) sh4_ram[a & 0xffffffu] = (uint8_t)v;
  else sh4_bus_write(a, v & 0xffu, 1);
}
static inline void sh4_w16(uint32_t a, uint32_t v) {
  if (SH4_IN_RAM(a, 1u)) {
    const uint16_t x = (uint16_t)v;
    memcpy(sh4_ram + (a & 0xffffffu), &x, 2);
  } else sh4_bus_write(a, v & 0xffffu, 2);
}
static inline void sh4_w32(uint32_t a, uint32_t v) {
  if (SH4_IN_RAM(a, 3u)) memcpy(sh4_ram + (a & 0xffffffu), &v, 4);
  else sh4_bus_write(a, v, 4);
}

static inline float sh4_f(uint32_t v) { float f; memcpy(&f, &v, 4); return f; }
static inline uint32_t sh4_u(float f) { uint32_t v; memcpy(&v, &f, 4); return v; }
static inline double sh4_d(float high, float low) {
  const uint64_t v = (uint64_t)sh4_u(high) << 32 | sh4_u(low);
  double d;
  memcpy(&d, &v, 8);
  return d;
}
static inline uint64_t sh4_du(double d) { uint64_t v; memcpy(&v, &d, 8); return v; }
#define SH4_PUT_D(high, low, value) do { const uint64_t v_ = sh4_du(value); high = sh4_f((uint32_t)(v_ >> 32)); low = sh4_f((uint32_t)v_); } while (0)

static inline uint32_t sh4_shad(uint32_t v, uint32_t by) {
  if (!(by >> 31)) return v << (by & 31u);
  const uint32_t n = (~by & 31u) + 1u, sign = 0u - (v >> 31);
  return n == 32 ? sign : v >> n | (sign << (32u - n));
}
static inline uint32_t sh4_shld(uint32_t v, uint32_t by) {
  if (!(by >> 31)) return v << (by & 31u);
  const uint32_t n = (~by & 31u) + 1u;
  return n == 32 ? 0 : v >> n;
}
static inline uint32_t sh4_sar(uint32_t v, unsigned n) { return v >> n | (v >> 31 ? ~(0xffffffffu >> n) : 0u); }
static inline uint32_t sh4_has_equal_byte(uint32_t a, uint32_t b) {
  const uint32_t x = a ^ b;
  return !(x & 0xffu) || !(x & 0xff00u) || !(x & 0xff0000u) || !(x & 0xff000000u);
}
// SR.Q is bit 8, SR.M bit 9. Returns T.
static inline uint32_t sh4_div1(uint32_t *sr, uint32_t *n, uint32_t m, uint32_t t) {
  const uint32_t old_q = *sr >> 8 & 1u, sign = *sr >> 9 & 1u, top = *n >> 31, before = *n << 1 | t;
  const uint32_t after = old_q == sign ? before - m : before + m;
  const uint32_t carry = old_q == sign ? after > before : after < before, q = top ^ sign ^ carry;
  *n = after;
  *sr = (*sr & ~0x100u) | q << 8;
  return q == sign;
}
static inline void sh4_mac_l(sh4_cpu *c, uint32_t a, uint32_t b) {
  const uint64_t sum = ((uint64_t)c->mach << 32 | c->macl);
  const int64_t product = (int64_t)(int32_t)a * (int32_t)b;
  uint64_t out = sum + (uint64_t)product;
  if (c->sr & 2u) {  // 48-bit saturation
    const uint64_t low = sum & 0xffffffffffffu, sign = low >> 47;
    const int64_t s = (int64_t)(low | (sign ? 0xffff000000000000u : 0u)), r = s + product;  // |product| <= 2^62, so this cannot overflow
    out = r > 0x7fffffffffff ? 0x7fffffffffffu : r < -0x800000000000 ? 0xffff800000000000u : (uint64_t)r;
  }
  c->mach = (uint32_t)(out >> 32);
  c->macl = (uint32_t)out;
}
static inline void sh4_mac_w(sh4_cpu *c, uint32_t a, uint32_t b) {
  const int32_t product = (int32_t)(int16_t)a * (int16_t)b;
  if (c->sr & 2u) {
    const int64_t r = (int64_t)(int32_t)c->macl + product;
    if (r > INT32_MAX) c->macl = 0x7fffffffu, c->mach |= 1u;
    else if (r < INT32_MIN) c->macl = 0x80000000u, c->mach |= 1u;
    else c->macl = (uint32_t)(int32_t)r;
  } else {
    const uint64_t out = ((uint64_t)c->mach << 32 | c->macl) + (uint64_t)(int64_t)product;
    c->mach = (uint32_t)(out >> 32);
    c->macl = (uint32_t)out;
  }
}
static inline uint32_t sh4_to_int(double v) {
  return v != v || v <= -2147483648.0 ? 0x80000000u : v >= 2147483647.0 ? 0x7fffffffu : (uint32_t)(int32_t)v;
}
// The product of two singles is exact in a double. With rounding toward zero, which Dreamcast programs use, the result is the
// one a single rounding gives.
static inline float sh4_fmac(float a, float b, float c) { return (float)((double)a * b + c); }
static inline float sh4_fipr(const float a[4], const float b[4]) {
  return (float)((double)a[0] * b[0] + (double)a[1] * b[1] + (double)a[2] * b[2] + (double)a[3] * b[3]);
}
#else
}
#endif
#endif
