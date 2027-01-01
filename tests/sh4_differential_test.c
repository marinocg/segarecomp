// Runs the program of tools/sh4_oracle.py as generated C and compares its output with what QEMU answered.
#include "segarecomp/codegen/c11/runtime/sh4_runtime.h"
#include <stdio.h>
#include <stdlib.h>

static const uint32_t program[] = {
#include "sh4_oracle_program.inc"
};
static const uint32_t expected[] = {
#include "sh4_oracle_expected.inc"
};

uint8_t sh4_ram[SH4_RAM_BYTES];
static sh4_cpu cpu;

_Noreturn void sh4_fail(sh4_stop why, uint32_t detail) {
  printf("stop %d at 0x%x\n", (int)why, (unsigned)detail);
  exit(1);
}
uint32_t sh4_bus_read(uint32_t address, unsigned width) { (void)width; sh4_fail(SH4_BUS, address); }
void sh4_bus_write(uint32_t address, uint32_t value, unsigned width) { (void)value, (void)width; sh4_fail(SH4_BUS, address); }
void sh4_prefetch(uint32_t address) { (void)address; }

int main(void) {
  memcpy(sh4_ram + 0x10000, program, sizeof program);
  cpu.pc = 0x0c010000u;
  cpu.sr = 0x40000000u;
  cpu.fpscr = 0x40001u;
  cpu.left = 100000000;
  sh4_host_rounding(cpu.fpscr);
  while (cpu.left > 0) {
    const uint32_t before = cpu.pc;
    size_t k = 0;
    while (k < sh4_image.entry_count && sh4_image.entries[k].pc != before) ++k;
    if (k == sh4_image.entry_count) {
      if (before == cpu.vbr + 0x100u) break;  // the program's last TRAPA: write(1, results, bytes)
      sh4_fail(SH4_MISSING, before);
    }
    sh4_image.functions[sh4_image.entries[k].function](&cpu, sh4_image.entries[k].label);
  }
  sh4_host_rounding(0);
  const uint32_t at = cpu.r[5] & 0xffffffu, bytes = cpu.bank[6] ? cpu.bank[6] : cpu.r[6];
  const uint32_t from = (cpu.bank[5] ? cpu.bank[5] : at) & 0xffffffu;
  if (bytes != sizeof expected) return printf("%u result bytes, expected %u\n", (unsigned)bytes, (unsigned)sizeof expected), 1;
  unsigned wrong = 0;
  for (size_t k = 0; k < sizeof expected / 4; ++k) {
    uint32_t v;
    memcpy(&v, sh4_ram + from + 4 * k, 4);
    if (v != expected[k] && ++wrong <= 20) printf("case %u word %u: 0x%08x, expected 0x%08x\n", (unsigned)(k / 14), (unsigned)(k % 14), (unsigned)v, (unsigned)expected[k]);
  }
  printf("%u words, %u wrong\n", (unsigned)(sizeof expected / 4), wrong);
  return wrong != 0;
}
