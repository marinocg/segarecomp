#include "sound.h"
#include <assert.h>
#include <stdio.h>

static sat_machine m;

static void command(unsigned cmd) {
  assert(sat_bus(m.chip, SAT_COMREG, 1, 1, &cmd) == SH2_OK);
  assert(sat_run(&m, 1) == SH2_BUDGET && !m.command);
}

int main(int argc, char **argv) {
  const sat_vector vectors[] = {{7, 0xa000, 0x06100000, SAT_LOW, 0, 0, 0},
                                {2, 0x8000, 0x060ff000, SAT_LOW + 1024, 0, 0, 0}};
  assert(argc == 2 && sat_init(&m, vectors, SAT_HZ) == SH2_OK);
  m.chip[0].cpu.sleeping = 1;
  FILE *fp = fopen(argv[1], "rb");
  assert(fp && fread(m.sound_ram, 1, sizeof m.sound_ram, fp) == sizeof m.sound_ram);
  fclose(fp);
  m.audio.step = sat_audio_step;
  uint32_t data = 42;
  assert(sat_bus(m.chip, 0x25a00100, 1, 1, &data) == SH2_OK);
  command(6);
  assert(!m.sound_held && !m.audio.started);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.audio.d[0] == 42);
  assert(m.audio.a[7] == 0x70000 && m.audio.pc == 12);
  data = 99;
  assert(sat_bus(m.chip, 0x25a00100, 1, 1, &data) == SH2_OK);
  assert(sat_run(&m, 4) == SH2_BUDGET && m.audio.stopped);
  assert(m.audio.a[7] == 0x70000 && m.audio.ready > m.now);
  assert(sat_bus(m.chip, 0x25a00101, 1, 0, &data) == SH2_OK && data == 42);
  assert(!sat_audio_write(&m, 1, 2, 3) && !sat_audio_read(&m, 0x80000, 1, &data));
  assert(sat_audio_write(&m, 0x100000, 2, 0x1800) && m.sound_keys == 1);
  assert(sat_audio_write(&m, 0x100420, 2, 0x20));
  assert(sat_audio_write(&m, 0x100424, 2, 0x20));
  assert(sat_audio_read(&m, 0x100420, 2, &data) && data == 32);
  assert(m.audio.stopped);
  assert(sat_audio_write(&m, 0x10041e, 2, 0x20));
  assert(sat_run(&m, 1) == SH2_BUDGET && m.audio.pc == 128 && !m.audio.stopped);
  assert(m.audio.a[7] == 0x6fffa && m.audio.sr == 0x2100);
  assert(sat_audio_write(&m, 0x100422, 2, 0x20));
  assert(sat_audio_read(&m, 0x100420, 2, &data) && !data);
  assert(sat_run(&m, 1) == SH2_BUDGET && m.audio.pc == 18);
  assert(m.audio.a[7] == 0x70000 && m.audio.sr == 0x2000);
  command(7);
  assert(m.sound_held && !m.audio.started);
  command(6);
  m.sound_ram[11] ^= 1;
  assert(sat_run(&m, 1) == SH2_CHANGED && m.audio.pc == 8);
  assert(!m.audio.d[0] && m.sound_ram[0x101] == 42);
  // Cleared memory is ORI.B #0,D0 over and over, compiled or not.
  for (unsigned i = 8; i < 64; ++i)
    m.sound_ram[i] = 0;
  m.audio.d[0] = 0x180, m.audio.sr |= 31;
  assert(sat_run(&m, 1) == SH2_BUDGET && m.audio.pc == 12 && m.audio.d[0] == 0x180);
  assert((m.audio.sr & 31) == 24);
  m.audio.d[0] = 0;
  assert(sat_run(&m, 1) == SH2_BUDGET && m.audio.pc == 16 && (m.audio.sr & 31) == 20);
  // Other words in its way stop a program, but not a processor whose program is wiped: it is lost
  // there.
  m.sound_ram[16] = 0x80;
  assert(sat_run(&m, 1) == SH2_MISSING && m.audio.pc == 16);
  for (unsigned i = 0; i < 8; ++i)
    m.sound_ram[i] = 0;
  const uint64_t ready = m.audio.ready;
  assert(sat_run(&m, 1) == SH2_BUDGET && m.audio.pc == 16 && m.audio.ready > ready);
  return 0;
}
