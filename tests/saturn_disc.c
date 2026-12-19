#include "cd.h"
#include "modules.h"
#include "saturn_writer.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static sat_machine board;
static sat_chip *const cpu = &board.chip[0];
static uint8_t bytes[22 * 2048];

static void put(unsigned a, uint32_t x) {
  assert(sat_bus(cpu, a, 2, 1, &x) == SH2_OK);
}

static unsigned get(unsigned a) {
  uint32_t x;
  assert(sat_bus(cpu, a, 2, 0, &x) == SH2_OK);
  return x;
}

static sh2_stop play(unsigned block) {
  put(SAT_CR1, 0x1080);
  put(SAT_CR1 + 4, block + 150);
  put(SAT_CR1 + 8, 0x8000);
  uint32_t length = 1;
  return sat_bus(cpu, SAT_CR1 + 12, 2, 1, &length);
}

static void transfer(unsigned block) {
  const guest_write request[] = {{SAT_CR1, 0x1080}, {SAT_CR1 + 4, block + 150},
                                 {SAT_CR1 + 8, 0x8000}, {SAT_CR1 + 12, 1}};
  guest(&board, 3, request, 4);
  assert(get(SAT_CR1) == 0x300 && get(SAT_HIRQ) == (SAT_CMOK | SAT_CSCT));
  assert(sat_cd_transfer(&board) == SH2_BAD_INPUT);
  const guest_write fetch[] = {{SAT_HIRQ, 0}, {SAT_CR1, 0x6300}, {SAT_CR1 + 4, 0},
                               {SAT_CR1 + 8, 0}, {SAT_CR1 + 12, 1}};
  guest(&board, 3, fetch, 5);
  assert(get(SAT_CR1) == 0x4300 && get(SAT_HIRQ) == (SAT_CMOK | SAT_DRDY));
  put(SAT_HIRQ, SAT_DRDY);
  assert(sat_dma_start(&board, SAT_CD_DATA, SAT_HIGH, 4) == SH2_BAD_INPUT);
  assert(sat_cd_transfer(&board) == SH2_OK);
  assert(sat_run(&board, 1) == SH2_BUDGET && board.dma.remaining == 4);
  assert(sat_activate(cpu) == SH2_CHANGED);
}

int main(int argc, char **argv) {
  assert(argc == 2);
  FILE *file = fopen(argv[1], "rb");
  assert(file && fread(bytes, 1, sizeof bytes, file) == sizeof bytes);
  fclose(file);
  const sat_vector vectors[] = {{1, SAT_HIGH, 0x06100000, SAT_LOW, 0, 0, 0},
                                {2, SAT_HIGH, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  assert(sat_init(&board, vectors, SAT_HZ) == SH2_OK);
  sat_cd cd = {.modules = modules, .count = 2, .disc = bytes, .sectors = 22};
  board.cd = &cd;
  cpu->cpu.sleeping = 1;
  uint32_t value = 0;
  assert(sat_bus(cpu, SAT_CR1 + 4, 2, 1, &value) == SH2_BUS_ERROR);
  sat_module probe = {.address = SAT_HIGH + 4, .length = 20};
  value = 17;
  assert(sat_bus(cpu, 0xfffffe92, 1, 1, &value) == SH2_OK);
  assert(get(SAT_HIGH + 16) == 0);
  put(0x26000010, 0x1234);
  probe.bytes[12] = 0x12;
  probe.bytes[13] = 0x34;
  assert(!sat_visible(cpu, &probe));
  value = 16;
  assert(sat_bus(cpu,0xfffffe92,1,1,&value)==SH2_OK && sat_visible(cpu,&probe));
  transfer(19);
  sat_dma_reset(&board);
  assert(sat_activate(cpu) == SH2_CHANGED);
  for (unsigned i = 0; i < 2; ++i) {
    if (i)
      assert(sat_fill(cpu) == SH2_OK);
    transfer(19 + i);
    assert(sat_run(&board, 1) == SH2_BUDGET && sat_activate(cpu) == SH2_CHANGED);
    assert(sat_run(&board, 1) == SH2_BUDGET && get(SAT_HIRQ) == SAT_EHST);
    assert(board.dma.pending && !memcmp(board.high, bytes + (19 + i) * 2048, 8));
    if (i) {
      assert(get(SAT_HIGH) == 0xe101 && sat_activate(cpu) == SH2_CHANGED);
      sat_purge(cpu);
    }
    cpu->cpu.image = i + 1;
    cpu->cpu.pc = SAT_HIGH;
    cpu->cpu.sleeping = 0;
    assert(sat_run(&board, 1) == SH2_CHANGED);
    cpu->cpu.pending = 1;
    assert(sat_activate(cpu) == SH2_CHANGED);
    cpu->cpu.pending = 0;
    assert(sat_activate(cpu) == SH2_OK);
    assert(cpu->cpu.image == i + 1 && cpu->cpu.pc == SAT_HIGH);
    put(SAT_HIGH + 6, 0);
    assert(sat_run(&board, 1) == SH2_CHANGED && cpu->cpu.pc == SAT_HIGH);
    put(SAT_HIGH + 6, 9);
    assert(sat_run(&board, 8) == SH2_SLEEPING && cpu->cpu.r[1] == i + 5);
    put(SAT_HIRQ, 0);
    sat_dma_reset(&board);
  }
  // Retry exactly the faulting bus transaction, never restart at CR1.
  assert(play(21) == SH2_MISSING && cd.index == 3);
  value = 1;
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &value) == SH2_MISSING && cd.index == 3);
  cd = (sat_cd){.modules = modules, .count = 2, .disc = bytes, .sectors = 22};
  assert(play(22) == SH2_BUS_ERROR);
  cd = (sat_cd){.modules = modules, .count = 2, .disc = bytes, .sectors = 22};
  bytes[19 * 2048] ^= 1;
  assert(play(19) == SH2_CHANGED && cd.index == 3 && !cd.buffered && !cd.sector[0]);
  bytes[19 * 2048] ^= 1;
  assert(sat_bus(cpu, SAT_CR1 + 12, 2, 1, &value) == SH2_OK);
  assert(!cd.index && cd.buffered == modules && cd.sector[0] == 0xe1);
}
