#ifndef SEGARECOMP_ARM7_RUNTIME_H
#define SEGARECOMP_ARM7_RUNTIME_H
// What C11 code generated from ARM7DI instructions needs of its host. Little-endian guest, little-endian host.
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#define ARM7_RESTRICT
#else
#define ARM7_RESTRICT restrict
#endif

typedef enum { ARM7_MISSING, ARM7_ILLEGAL, ARM7_CHANGED } arm7_stop;

typedef struct arm7_cpu {
  uint32_t r[16];       // of the present mode. r[15] is the next instruction
  uint32_t n, z;        // bit 31 is the N flag; the Z flag is set when z is 0
  uint32_t c, v;        // 0 or 1
  uint32_t status;      // mode and interrupt masks: the low 8 bits of CPSR
  uint32_t saved;       // SPSR of the present mode
  uint32_t bank[5][3];  // user, FIQ, IRQ, supervisor, abort: r13, r14 and SPSR of the modes that are not present
  uint32_t high[2][5];  // r8 to r12 of the other modes, and of FIQ
  int32_t left;         // instructions until the next sample
} arm7_cpu;

typedef void (*arm7_function)(arm7_cpu *ARM7_RESTRICT);
typedef struct {
  const char *path, *sha256;    // the disc's file the code was made from
  uint32_t offset, size;        // the code in that file
  uint32_t address;             // where it is loaded: a multiple of 1024
  const arm7_function *pages;   // one for each 1024 bytes
} arm7_program;
extern const arm7_program arm7_image;  // size 0: none

#define ARM7_RAM_BYTES 0x200000u
#define ARM7_RAM_SPACE 0x800000u  // the memory repeats below this address
extern uint8_t arm7_ram[ARM7_RAM_BYTES];
// One byte for each word of the image: not 0 while memory differs from what was compiled. arm7_altered is how many do.
extern uint8_t *arm7_changed;
extern uint32_t arm7_altered;

// The machine.
uint32_t arm7_bus_read(uint32_t address, unsigned width);
void arm7_bus_write(uint32_t address, uint32_t value, unsigned width);  // also every write to the image
#ifdef __cplusplus
[[noreturn]]
#else
_Noreturn
#endif
void arm7_fail(arm7_stop why, uint32_t detail);

uint32_t arm7_status(const arm7_cpu *c);              // CPSR
void arm7_set_status(arm7_cpu *c, uint32_t value);    // with a change of the registers' bank
void arm7_exception(arm7_cpu *c, uint32_t vector, uint32_t mode, uint32_t from);
void arm7_load_block(arm7_cpu *c, uint32_t at, uint32_t list, int user);
void arm7_store_block(arm7_cpu *c, uint32_t at, uint32_t list, int user);

#ifndef __cplusplus  // for generated code
static inline uint32_t arm7_r32(uint32_t a) {  // a misaligned word is the aligned one, rotated
  uint32_t v;
  if (a < ARM7_RAM_SPACE) memcpy(&v, arm7_ram + (a & (ARM7_RAM_BYTES - 4)), 4);
  else v = arm7_bus_read(a & ~3u, 4);
  const unsigned turn = (a & 3u) * 8;
  return turn ? v >> turn | v << (32 - turn) : v;
}
static inline uint32_t arm7_r8(uint32_t a) { return a < ARM7_RAM_SPACE ? arm7_ram[a & (ARM7_RAM_BYTES - 1)] : arm7_bus_read(a, 1); }
static inline int arm7_plain(uint32_t a) { return a < ARM7_RAM_SPACE && (a & (ARM7_RAM_BYTES - 1)) - arm7_image.address >= arm7_image.size; }
static inline void arm7_w32(uint32_t a, uint32_t v) {
  if (arm7_plain(a)) memcpy(arm7_ram + (a & (ARM7_RAM_BYTES - 4)), &v, 4);
  else arm7_bus_write(a & ~3u, v, 4);
}
static inline void arm7_w8(uint32_t a, uint32_t v) {
  if (arm7_plain(a)) arm7_ram[a & (ARM7_RAM_BYTES - 1)] = (uint8_t)v;
  else arm7_bus_write(a, v & 0xffu, 1);
}
static inline uint32_t arm7_ror(uint32_t v, unsigned n) { return n &= 31u, n ? v >> n | v << (32 - n) : v; }
static inline uint32_t arm7_shift(unsigned kind, uint32_t v, uint32_t by, uint32_t *carry) {  // by a register: its low byte
  by &= 0xffu;
  if (!by) return v;
  switch (kind) {
    case 0: *carry = by > 32 ? 0 : v >> (32 - by) & 1u; return by > 31 ? 0 : v << by;
    case 1: *carry = by > 32 ? 0 : v >> (by - 1) & 1u; return by > 31 ? 0 : v >> by;
    case 2:
      if (by > 31) return *carry = v >> 31, v >> 31 ? 0xffffffffu : 0;
      *carry = v >> (by - 1) & 1u;
      return v >> by | (v >> 31 ? ~(0xffffffffu >> by) : 0);
    default: *carry = v >> ((by - 1) & 31u) & 1u; return arm7_ror(v, by);
  }
}
static inline void arm7_check(uint32_t first, uint32_t count) {  // words of the image
  if (arm7_altered)
    for (uint32_t k = first; k < first + count; ++k)
      if (arm7_changed[k]) arm7_fail(ARM7_CHANGED, arm7_image.address + 4 * k);
}
#endif

#ifdef __cplusplus
}
#endif
#endif
