#include "sound.h"

// The sound processor reaches the 68000's bus: the cartridge in all its windows, and work RAM.
static int bank_read(void *context, uint32_t a, uint8_t *value) {
  const s32x_machine *m = ((s32x_sound *)context)->m;
  uint32_t at = a;
  if (a >= 0xe00000u) {
    *value = m->genesis->work_ram[a & 0xffff];
    return 1;
  }
  if (m->regs[0] & 1) {
    if (a - 0x880000u < 0x80000u)
      at = a - 0x880000u;
    else if (a - 0x900000u < 0x100000u)
      at = a - 0x900000u + ((uint32_t)m->regs[2] << 20);
    else if (a >= 0x400000u)
      return 0;
  } else if (a >= 0x400000u)
    return 0;
  *value = at < m->rom_size ? m->rom[at] : 0xff;
  return 1;
}

static int bank_write(void *context, uint32_t a, uint8_t value) {
  s32x_machine *m = ((s32x_sound *)context)->m;
  if (a < 0xe00000u)
    return a < 0x400000u || a - 0x880000u < 0x180000u; // the cartridge keeps nothing
  m->genesis->work_ram[a & 0xffff] = value;
  return 1;
}

static void unknown(void *context, uint32_t epoch, const uint8_t *ram, const uint8_t *written) {
  (void)epoch, (void)ram, (void)written;
  ++((s32x_sound *)context)->unknown;
}

void s32x_sound_attach(s32x_sound *s, s32x_machine *m) {
  memset(s, 0, sizeof *s);
  s->m = m;
  genesis_z80_machine_attach(&s->z80, m->genesis);
  s->bank = (GenesisZ80BankView){s, bank_read, bank_write};
  s->z80.bank_view = &s->bank;
  s->z80.isolate_view_stops = 1;
  s->z80.rearm_faulted_on_epoch = 1;
  // An upload without compiled code leaves the sound processor still; the program goes on.
  s->z80.quiesce_unknown_image = 1;
  s->z80.on_unknown_image = unknown;
  s->z80.unknown_image_context = s;
  m->genesis->z80_epoch.accumulate_until_epoch = 1;
  genesis_audio_attach(&s->audio, m->genesis);
}

void s32x_sound_detach(s32x_sound *s) { genesis_audio_detach(&s->audio); }

unsigned s32x_sound_read(s32x_sound *s, int16_t *out, unsigned frames) {
  s32x_machine *m = s->m;
  GenesisRuntimeStop stop;
  const uint64_t time = m->genesis->scheduler.master_ticks;
  if (!genesis_z80_machine_run_to(&s->z80, time, &stop))
    genesis_audio_sync(&s->audio, time);
  const uint64_t waiting = m->audio_write - m->audio_read;
  unsigned n = genesis_mixer_ring_available(&s->audio.mixer);
  n = n < waiting ? n : (unsigned)waiting;
  n = n < frames ? n : frames;
  n = genesis_mixer_ring_read(&s->audio.mixer, out, n);
  for (unsigned i = 0; i < n; ++i, ++m->audio_read)
    for (unsigned k = 0; k < 2; ++k) {
      const int v = out[2 * i + k] + m->audio[m->audio_read % S32X_AUDIO_RING][k];
      out[2 * i + k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
  return n;
}
