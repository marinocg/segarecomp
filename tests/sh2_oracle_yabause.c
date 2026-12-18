// External fixture generator only. Never linked into product or CI.
// See sh2_oracle.py for the pinned source revision and build.
#include "sh2_oracle_inputs.h"
#include "sh2int.c"
#include <stdlib.h>

yabsys_struct yabsys;
int sh2_a_bus_check_wait(u32 addr, int size) { abort(); }
int BiosHandleFunc(SH2_struct *sh) { abort(); }
u16 DataArrayReadWord(SH2_struct *sh, u32 addr) { abort(); }
void YabSetError(int type, const void *extra) { abort(); }

static u32 slot, slot_pc, fetched, address, width, store, payload;

static u32 fetch(SH2_struct *sh, u32 addr) {
  if (addr != slot_pc || fetched++)
    abort();
  return slot;
}
static void access_bus(u32 addr, u32 bytes, u32 write, u32 value) {
  if (width) {
    // Record a byte read followed by a write at the same address as 2.
    if (width != 1 || bytes != 1 || address != addr || store || !write)
      abort();
    write = 2;
  }
  address = addr;
  width = bytes;
  store = write;
  payload = value;
}

#define BUS(T, N)                                                                                  \
  static T read##N(SH2_struct *sh, u32 addr) {                                                     \
    access_bus(addr, sizeof(T), 0, (T)payload);                                                    \
    return (T)payload;                                                                             \
  }                                                                                                \
  static void write##N(SH2_struct *sh, u32 addr, T value) { access_bus(addr, sizeof(T), 1, value); }
BUS(u8, 8)
BUS(u16, 16)
BUS(u32, 32)

static SH2_struct cpu;

static void execute(unsigned word) {
  cpu.instruction = word;
  ((opcodefunc *)cpu.opcodes)[word](&cpu);
}

int main(int argc, char **argv) {
  cpu.model = SHMT_SH2;
  for (unsigned i = 0; i < 65536; i++)
    cpu.opcodes[i] = decode(cpu.model, i);
  if (argc == 2 && !strcmp(argv[1], "--catalog")) {
    for (unsigned i = 0; i < 65536; i++)
      putchar(((opcodefunc *)cpu.opcodes)[i] == SH2undecoded ? '0' : '1');
    return 0;
  }
  for (unsigned i = 0; i < 256; i++)
    cpu.fetchlist[i] = fetch;
  cpu.MappedMemoryReadByte = read8;
  cpu.MappedMemoryReadWord = read16;
  cpu.MappedMemoryReadLong = read32;
  cpu.MappedMemoryWriteByte = write8;
  cpu.MappedMemoryWriteWord = write16;
  cpu.MappedMemoryWriteLong = write32;
  unsigned word, row = 0;
  while (scanf("%x%x", &word, &slot) == 2) {
    if (word > 65535 || slot > 65535)
      abort();
    printf("// %04x %04x\n", word, slot);
    for (unsigned t = 0; t < oracle_trials; ++t) {
      oracle_input v = oracle_seed(row, t);
      slot_pc = v.pc + 2;
      fetched = address = width = store = 0;
      payload = v.payload;
      cpu.cycles = 0;
      sh2regs_struct *r = &cpu.regs;
      memcpy(r->R, v.r, sizeof v.r);
      r->PC = v.pc;
      r->SR.all = v.sr;
      r->PR = v.pr;
      r->GBR = v.gbr;
      r->VBR = v.vbr;
      r->MACH = v.mach;
      r->MACL = v.macl;
      execute(word);
      // Yabause executes the slot internally on taken transfers. For
      // untaken BT/S and BF/S it returns at the second instruction.
      unsigned steps = fetched || slot != 9 ? 2 : 1;
      if (!fetched && steps == 2) {
        if (r->PC != slot_pc)
          abort();
        execute(slot);
      }
      for (unsigned i = 0; i < 16; ++i)
        if (i > 3 && r->R[i] != v.r[i])
          abort();
      printf("{%u,%u,0x%x,0x%x,0x%x,0x%x,0x%x,0x%x,%u,%u,0x%x,0x%x,0x%x,0x%x,0x%x,0x%x,0x%x},\n",
             steps, (unsigned)cpu.cycles, r->R[1], r->R[2], r->R[3], r->PC, r->PR, r->SR.all, width,
             store, address, width ? payload : 0, r->R[0], r->MACH, r->MACL, r->VBR, r->GBR);
    }
    ++row;
  }
  return !feof(stdin) || !row;
}
