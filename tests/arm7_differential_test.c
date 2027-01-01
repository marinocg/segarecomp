// Runs the program of tools/arm7_oracle.py as generated C and compares its output with what QEMU answered. Then, by the data sheet,
// what QEMU's user mode has not: misaligned words, modes, exceptions, and the stops.
#include "segarecomp/codegen/c11/runtime/arm7_runtime.h"
#include <setjmp.h>
#include <stdio.h>

static const uint32_t program[] = {
#include "arm7_oracle_program.inc"
};
static const uint32_t expected[] = {
#include "arm7_oracle_expected.inc"
};
enum { EXTRA = 12 };  // the words tests/arm7_fixture.cpp adds

uint8_t arm7_ram[ARM7_RAM_BYTES];
static uint8_t changed[sizeof program / 4 + EXTRA];
uint8_t *arm7_changed = changed;
uint32_t arm7_altered;
static arm7_cpu cpu;
static jmp_buf stopped;
static int stop;
static uint32_t detail;

_Noreturn void arm7_fail(arm7_stop why, uint32_t at) {
  stop = (int)why, detail = at;
  longjmp(stopped, 1);
}
uint32_t arm7_bus_read(uint32_t address, unsigned width) { return width == 4 ? address ^ 0x55u : 0; }
void arm7_bus_write(uint32_t address, uint32_t value, unsigned width) { memcpy(arm7_ram + address, &value, width); }

static int run(uint32_t pc) {  // until control leaves the image or a stop
  cpu.r[15] = pc;
  if (setjmp(stopped)) return stop;
  while (cpu.r[15] - arm7_image.address < arm7_image.size) cpu.left = 50, arm7_image.pages[(cpu.r[15] - arm7_image.address) >> 10](&cpu);
  return -1;
}

#define CHECK(x) ((x) ? (void)0 : (void)(printf("line %d: %s\n", __LINE__, #x), ++wrong))

int main(void) {
  unsigned wrong = 0;
  memcpy(arm7_ram + 0x10000, program, sizeof program);
  cpu.status = 0x10;
  cpu.z = 1;
  CHECK(run(0x10000) == -1 && cpu.r[15] == 8);  // the system call write(1, results, bytes)
  const uint32_t at = cpu.bank[0][0], bytes = cpu.r[2], from = cpu.r[1];
  (void)at;
  if (bytes != sizeof expected) return printf("%u result bytes, expected %u\n", (unsigned)bytes, (unsigned)sizeof expected), 1;
  for (size_t k = 0; k < sizeof expected / 4; ++k) {
    uint32_t v;
    memcpy(&v, arm7_ram + from + 4 * k, 4);
    if (v != expected[k] && ++wrong <= 20) printf("word %u: 0x%08x, expected 0x%08x\n", (unsigned)k, (unsigned)v, (unsigned)expected[k]);
  }
  printf("%u words, %u wrong\n", (unsigned)(sizeof expected / 4), wrong);

  const uint32_t extra = 0x10000u + (uint32_t)sizeof program;
  static const uint32_t data[3] = {0x44332211u, 0, 0};
  uint32_t out[2];
  memset(&cpu, 0, sizeof cpu);
  cpu.status = 0x13, cpu.z = 1;
  cpu.bank[0][0] = 0xaaaa, cpu.bank[0][1] = 0xbbbb;
  memcpy(arm7_ram + 0x1000, data, sizeof data);
  cpu.r[1] = 0x1000, cpu.r[2] = 77, cpu.r[4] = 0x600000d1u, cpu.r[8] = 5, cpu.r[13] = 6, cpu.r[14] = 7;
  cpu.bank[1][1] = extra + 36, cpu.bank[1][2] = 0x80000013u;  // FIQ's link and saved status
  cpu.r[5] = 1, cpu.r[7] = 16;
  CHECK(run(extra) == -1 && cpu.r[15] == 8);
  CHECK(cpu.r[0] == 0x11443322u && cpu.r[3] == 0x13);
  memcpy(out, arm7_ram + 0x1004, 4);
  CHECK(out[0] == 0xbbbb);  // the stored 77 was replaced by the user's r14
  memcpy(out, arm7_ram + 0x1000, 4);
  CHECK(out[0] == 0xaaaa);
  CHECK(cpu.r[8] == 5 && cpu.high[1][0] == 1 && cpu.bank[1][0] == 2);
  CHECK(cpu.r[5] == 1);                                   // shifted by the low byte of r1, which is 0
  CHECK(cpu.r[6] == extra + 36 + 12 + 32);
  CHECK((cpu.status & 31u) == 0x13 && cpu.saved == 0x80000013u && cpu.r[14] == extra + 44);  // the exception, from the mode the return restored
  CHECK(run(extra + 44) == ARM7_ILLEGAL && detail == extra + 44);
  arm7_changed[sizeof program / 4 + 9] = 1, arm7_altered = 1;
  CHECK(run(extra + 32) == ARM7_CHANGED && detail == extra + 36);
  return wrong != 0;
}
