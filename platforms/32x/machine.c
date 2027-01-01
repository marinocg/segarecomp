// The machine: the 68000's side of the bus, the order the processors run in, and time.
#include "machine.h"

const char *s32x_end_name(s32x_end e) {
  static const char *const name[] = {"running",     "budget",      "main_missing", "main_access", "main_device", "main_form",
                                     "sub_missing", "sub_access", "sub_form",     "bad_program"};
  return (unsigned)e < sizeof name / sizeof *name ? name[e] : "unknown";
}

void s32x_stop(s32x_machine *m, s32x_end why, unsigned cpu, uint32_t pc, uint32_t address, uint32_t detail) {
  if (m->end)
    return;
  m->end = why, m->end_cpu = cpu, m->end_pc = pc, m->end_address = address, m->end_detail = detail;
}

void s32x_ignore(s32x_machine *m, uint32_t address) {
  if (!m->ignored++)
    m->ignored_first = address;
}

// ---- The 68000's bus ----
// What of it is the adapter's: 1 and the value, 0 for the Genesis runtime, -1 for nothing there.
static uint8_t *window(s32x_machine *m, uint32_t a, unsigned width) {
  if (!(m->regs[0] & 1))
    return 0;
  uint32_t at;
  if (a - 0x880000u < 0x80000u)
    at = a - 0x880000u;
  else if (a - 0x900000u < 0x100000u)
    at = (a - 0x900000u) + ((uint32_t)m->regs[2] << 20);
  else
    return 0;
  static uint8_t nothing[4];
  return at + width <= m->rom_size ? (uint8_t *)(uintptr_t)(m->rom + at) : nothing;
}

static int adapter(s32x_machine *m, uint32_t a, unsigned width, int write, uint32_t *v) {
  if (a - 0xa130ecu < 4 && !write) {
    static const uint8_t name[8] = {'M', 'A', 'R', 'S', 0, 0, 0, 0};
    *v = s32x_be(name + (a - 0xa130ecu), width);
    return 1;
  }
  if (a == 0xa130f1u && !write) {
    *v = m->genesis->cartridge_sram_control;
    return 1;
  }
  if (a - 0xa15100u >= 0x300)
    return 0;
  if (width == 4) {
    uint32_t high = *v >> 16, low = *v & 0xffffu;
    (void)adapter(m, a, 2, write, &high);
    (void)adapter(m, a + 2, 2, write, &low);
    if (!write)
      *v = high << 16 | low;
    return 1;
  }
  const uint32_t at = a - 0xa15100u;
  const uint64_t master = m->genesis->scheduler.master_ticks;
  uint16_t r = 0;
  if (at < 0x40) {
    if (write) {
      s32x_main_register_write(m, at, width, *v);
      return 1;
    }
    r = s32x_main_register(m, at);
  } else if (at >= 0x80 && at < 0x90) {
    if (write) {
      if (!(m->regs[0] & 0x8000))
        s32x_video_write(m, at & 15, width, *v, master);
      return 1;
    }
    r = s32x_video_register(m, at & 14, master);
  } else if (at >= 0x100) {
    uint16_t *p = &m->palette[((at - 0x100) & 0x1ff) >> 1];
    if (write) {
      if (!(m->regs[0] & 0x8000))
        *p = (uint16_t)(width == 2 ? *v : at & 1 ? (*p & 0xff00u) | (*v & 0xffu) : (*p & 0xffu) | (*v & 0xffu) << 8);
      return 1;
    }
    r = *p;
  } else if (write)
    return 1;
  *v = width == 2 ? r : at & 1 ? r & 0xffu : (uint32_t)r >> 8;
  return 1;
}

// The battery-backed memory lies over the cartridge while the program has switched it in.
static int saved(const s32x_machine *m, uint32_t a) {
  return m->genesis->cartridge_sram && a >= m->save.start - 1 && a <= m->save.end + 1 && a < 0x400000u &&
         (m->save.always_mapped || (m->genesis->cartridge_sram_control & SEGARECOMP_GENESIS_CARTRIDGE_SRAM_CONTROL_MAP));
}

// The picture chip takes any command. One that names no memory to write leaves it with a target that is not there: later data goes nowhere. The Genesis runtime
// refuses both, so that nothing unknown passes silently; here they are counted. A transfer it does not know (a copy inside video memory) still stops.
static int video_write(s32x_machine *m, uint32_t a, unsigned width, uint32_t v) {
  GenesisVdpState *vdp = &m->genesis->devices.vdp;
  if (vdp->dma.phase != GENESIS_VDP_DMA_IDLE)
    return 0;
  if ((a & 0x1c) == 4) {
    if (!vdp->control_port_awaiting_second_word || ((v & 0x80) && (vdp->registers[1] & 0x10)))
      return 0;
    vdp->addressed_pointer = (v & 3) << 14 | (vdp->control_port_first_word & 0x3fffu);
    vdp->data_port_transfer_code = (uint8_t)((v & 0xf0) >> 2 | vdp->control_port_first_word >> 14);
    vdp->data_port_transfer_code_valid = 1;
    vdp->control_port_awaiting_second_word = 0;
    vdp->control_port_first_word = 0;
  } else if ((a & 0x1c) || vdp->control_port_awaiting_second_word || !vdp->data_port_transfer_code_valid ||
             vdp->data_port_transfer_code == 1 || vdp->data_port_transfer_code == 3 || vdp->data_port_transfer_code == 5) {
    return 0;
  } else {
    vdp->addressed_pointer = (vdp->addressed_pointer + (width == 4 ? 2u : 1u) * vdp->auto_increment_value) & 0xffff;
  }
  s32x_ignore(m, a);
  return 1;
}

static int genesis(s32x_machine *m, uint32_t a, unsigned width, int write, uint32_t *v) {
  GenesisRuntimeStop stop;
  if (write && width == 4 && (a & ~3u) == 0xc00004) { // two words, each a command or half of one
    uint32_t high = *v >> 16, low = *v & 0xffff;
    return genesis(m, a, 2, 1, &high) && genesis(m, a, 2, 1, &low);
  }
  if (genesis_route_access(m->genesis, a, (GenesisAccessWidth)width, write ? GENESIS_ACCESS_WRITE : GENESIS_ACCESS_READ, v,
                           &stop) == GENESIS_ACCESS_OK)
    return 1;
  if (stop.diagnostic_category == GENESIS_DIAG_68K_Z80_AREA_WITHOUT_BUS) { // nobody listens
    s32x_ignore(m, a);
    if (!write)
      *v = 0;
    return 1;
  }
  if (write && stop.diagnostic_category == GENESIS_DIAG_UNSUPPORTED_DEVICE_REGION_VDP && (a >> 16) == 0xc0 && video_write(m, a, width, *v))
    return 1;
  if (a - 0xa1000eu < 0x12) { // the serial ports, with nothing on them
    s32x_ignore(m, a);
    if (!write)
      *v = a <= 0xa1000fu ? 0xffu : 0;
    return 1;
  }
  s32x_stop(m, stop.diagnostic_category == GENESIS_DIAG_UNMAPPED_DATA_ACCESS ? S32X_MAIN_ACCESS : S32X_MAIN_DEVICE, 0,
            m->genesis->pc, a, (uint32_t)stop.diagnostic_category);
  return 0;
}

int s32x_main_read(s32x_machine *m, uint32_t a, unsigned width, uint32_t *v) {
  a &= 0xffffffu;
  if (a >= 0xe00000u && genesis_direct_read(m->genesis, a, width, v))
    return 1;
  if ((width > 1 && (a & 1)) || saved(m, a))
    return genesis(m, a, width, 0, v);
  if (m->regs[0] & 1) {
    const uint8_t *p = window(m, a, width);
    if (p) {
      *v = s32x_be(p, width);
      return 1;
    }
    if (a < 0x400000u && !(m->regs[3] & 1)) {
      // The adapter's vectors; above them the cartridge cannot be seen from here.
      *v = 0;
      for (unsigned i = 0; i < width; ++i, ++a) {
        const unsigned n = (a & 0xff) >> 2;
        const uint32_t entry = a >= 0x100 ? UINT32_MAX : n == 28 ? m->hint_vector : n ? 0x880200u + (n - 1) * 6 : 0;
        *v = *v << 8 | ((entry >> (24 - 8 * (a & 3))) & 0xffu);
      }
      return 1;
    }
    if (a - 0x840000u < 0x40000u) {
      *v = s32x_be(m->frame[m->select ^ 1] + (a & (S32X_FRAME - 1)), width);
      return 1;
    }
  }
  if (a < 0x400000u) {
    *v = 0;
    for (unsigned i = 0; i < width; ++i)
      *v = *v << 8 | (a + i < m->rom_size ? m->rom[a + i] : 0xffu);
    return 1;
  }
  return adapter(m, a, width, 0, v) || genesis(m, a, width, 0, v);
}

int s32x_main_write(s32x_machine *m, uint32_t a, unsigned width, uint32_t v) {
  a &= 0xffffffu;
  v &= sh2_mask(width);
  if (a >= 0xe00000u || (width > 1 && (a & 1)) || saved(m, a))
    return genesis(m, a, width, 1, &v);
  if (m->regs[0] & 1) {
    if (a - 0x840000u < 0x40000u) {
      if (!(m->regs[0] & 0x8000))
        s32x_frame_write(m, a & 0x3ffff, width, v);
      return 1;
    }
    if (a < 0x100) { // one vector can be written: the horizontal interrupt's
      for (unsigned i = width; i--; v >>= 8)
        if (a + i - 0x70 < 4) {
          const unsigned shift = 24 - 8 * (a + i - 0x70);
          m->hint_vector = (m->hint_vector & ~(0xffu << shift)) | (v & 0xffu) << shift;
        }
      s32x_vectors(m);
      return 1;
    }
    if (window(m, a, width))
      return 1;
  }
  if (a < 0x400000u)
    return 1;
  return adapter(m, a, width, 1, &v) || genesis(m, a, width, 1, &v);
}

void s32x_main_stop(s32x_machine *m, s32x_end why, uint32_t pc) { s32x_stop(m, why, 0, pc, m->genesis->a[7], m->genesis->sr); }

int s32x_main_exception(s32x_machine *m, unsigned vector, uint32_t pc, uint32_t cycles) {
  GenesisRuntimeStop stop;
  uint32_t to = 0;
  GenesisRuntime *g = m->genesis;
  const int ok = vector == 5   ? genesis_raise_divide_by_zero(g, pc, cycles, &to, &stop)
                 : vector == 8 ? genesis_raise_privilege_violation(g, pc, cycles, &to, &stop)
                               : genesis_raise_software_exception(g, vector, pc, cycles, &to, &stop);
  if (!ok)
    s32x_stop(m, S32X_MAIN_FORM, 0, pc, vector, (uint32_t)stop.diagnostic_category);
  g->pc = to & 0xffffffu;
  genesis_runtime_unquiet(g);
  return ok;
}

int s32x_main_slow_retire(s32x_machine *m, uint32_t cycles) {
  const GenesisControlTransfer t = genesis_runtime_retire_m68k_instruction(m->genesis, cycles, m->genesis->pc);
  if (t.kind != GENESIS_CONTINUE_AT_PC) {
    s32x_stop(m, S32X_MAIN_DEVICE, 0, m->genesis->pc, 0, (uint32_t)t.stop.diagnostic_category);
    return 0;
  }
  m->genesis->pc = t.next_pc & 0xffffffu;
  return 1;
}

int s32x_main_return(s32x_machine *m, int exception, uint32_t *pc) {
  GenesisRuntimeStop stop;
  if (exception ? genesis_exception_return(m->genesis, pc, &stop)
                : genesis_return_restore_condition_codes(m->genesis, pc, &stop))
    return 1;
  s32x_stop(m, S32X_MAIN_FORM, 0, m->genesis->pc, m->genesis->a[7], (uint32_t)stop.diagnostic_category);
  return 0;
}

// Whether the space is what the 68000 sees at its address now.
static int visible(const s32x_machine *m, const s32x_space *s) {
  const int on = m->regs[0] & 1;
  if (s->address >= 0xe00000u)
    return 1;
  if (s->address >= 0x900000u)
    return on && s->rom >> 20 == m->regs[2];
  return s->address >= 0x880000u ? on : !on || (m->regs[3] & 1);
}

static int enter(s32x_machine *m, unsigned n) {
  const s32x_space *s = &m->program->spaces[n];
  GenesisRuntime *g = m->genesis;
  const uint32_t pc = g->pc;
  if (pc - s->address >= s->size || !visible(m, s))
    return 0;
  const s32x_page page = s->pages[(pc >> S32X_PAGE) - (s->address >> S32X_PAGE)];
  const uint64_t done = m->main_instructions;
  if (!page)
    return 0;
  page(m, g);
  m->main_space = n;
  return m->end || m->main_instructions != done || g->pc != pc;
}

// A `JMP (xxx).L` the program keeps in work RAM: the destination is whatever it holds now.
static int jump(s32x_machine *m) {
  GenesisRuntime *g = m->genesis;
  const uint32_t pc = g->pc;
  for (unsigned i = 0; i < m->program->jump_count; ++i)
    if (m->program->jumps[i] == pc) {
      const uint8_t *p = g->work_ram + (pc & 0xffff);
      if (s32x_be(p, 2) != 0x4ef9)
        return 0;
      g->pc = s32x_be(p + 2, 4) & 0xffffffu;
      (void)s32x_main_retire(m, g, 12);
      return 1;
    }
  return 0;
}

// The one routine in the adapter's 68000 ROM (X): it stores D0 at (A1) with the cartridge at its
// ordinary addresses, for the registers of a cartridge, and returns. Done here in its place.
static int store(s32x_machine *m) {
  GenesisRuntime *g = m->genesis;
  uint32_t back = 0;
  if (g->pc != 0xc0 || !(m->regs[0] & 1) || (m->regs[3] & 1))
    return 0;
  if (s32x_main_write(m, g->a[1], 1, g->d[0] & 0xff) && s32x_main_read(m, g->a[7], 4, &back)) {
    g->a[7] += 4;
    g->pc = back & 0xffffffu;
    (void)s32x_main_retire(m, g, 132);
  }
  return 1;
}

static void main_run(s32x_machine *m) {
  GenesisRuntime *g = m->genesis;
  while (!m->end && g->scheduler.master_ticks < m->until) {
    g->pc &= 0xffffffu;
    if (m->main_space < m->program->space_count && enter(m, m->main_space))
      continue;
    unsigned n = 0;
    while (n < m->program->space_count && !enter(m, n))
      ++n;
    if (n == m->program->space_count && !jump(m) && !store(m))
      s32x_main_stop(m, S32X_MAIN_MISSING, g->pc);
  }
}

// ---- Time ----
static int produce(const uint8_t vram[GENESIS_VDP_VRAM_BYTES], const GenesisRasterFrameState *raster, GenesisFrameArtifact *out) {
  // The raster state is the first member the capture holds after its producer: find the machine.
  s32x_machine *m = (s32x_machine *)(void *)((uint8_t *)(uintptr_t)raster - offsetof(GenesisRasterCapture, frame) -
                                             offsetof(s32x_machine, capture));
  const int status = genesis_vdp_produce_frame_raster_aux(vram, raster, out, &m->genesis_aux);
  m->genesis_frame_ok = status == 0;
  if (!status)
    m->genesis_frame = *out;
  return status;
}

static void line(s32x_machine *m, unsigned n) {
  const int active = n < S32X_HEIGHT;
  if (active)
    s32x_video_line(m, n);
  if (active || m->hen) {
    if (!m->hleft) {
      m->hleft = m->hcount;
      s32x_raise(m, S32X_H);
    } else
      --m->hleft;
  } else
    m->hleft = m->hcount;
  if (n == S32X_HEIGHT) {
    s32x_video_blank(m);
    s32x_raise(m, S32X_V);
  }
}

s32x_end s32x_run_frame(s32x_machine *m) {
  GenesisRuntime *g = m->genesis;
  int done = 0;
  while (!m->end && !done) {
    const uint64_t next = m->now + S32X_SLICE;
    const uint64_t edge = (m->line + 1) * GENESIS_NTSC_MASTER_TICKS_PER_LINE;
    m->until = next < edge ? next : edge;
    main_run(m);
    const uint64_t cycle = s32x_cycles(m->until);
    for (unsigned i = 0; i < 2; ++i) {
      if (m->cpu[i].running)
        s32x_cpu_run(&m->cpu[i], cycle);
      else if (s32x_time(&m->cpu[i]) < cycle)
        m->cpu[i].waited = cycle - m->cpu[i].cpu.cycles;
    }
    m->now = m->until;
    s32x_pwm_run(m, cycle);
    if (m->now == edge) {
      const unsigned n = (unsigned)(++m->line % GENESIS_NTSC_LINES_PER_FRAME);
      line(m, n);
      done = n == S32X_HEIGHT;
    }
    if (m->budget && m->main_instructions >= m->budget)
      s32x_stop(m, S32X_BUDGET, 0, g->pc, 0, 0);
  }
  if (done) {
    s32x_compose(m);
    ++m->frames;
    if (m->on_frame)
      m->on_frame(m->frame_context, m);
  }
  return m->end;
}

int s32x_init(s32x_machine *m, GenesisRuntime *g, const s32x_program *p, const uint8_t *rom, uint32_t size) {
  memset(m, 0, sizeof *m);
  memset(g, 0, sizeof *g);
  if (!p || size != p->rom_size || size < 0x1000 || size > S32X_MAX_ROM)
    return 0;
  for (unsigned i = 0; i < p->jump_count; ++i)
    if (p->jumps[i] < 0xff0000u || p->jumps[i] > 0xfffffau)
      return 0;
  m->program = p, m->rom = rom, m->rom_size = size, m->genesis = g;
  for (unsigned i = 0; i < 2; ++i)
    m->cpu[i].m = m, m->cpu[i].id = (int)i;
  m->regs[0] = 0x82; // the adapter is off, its processors wait for it
  m->hint_vector = 0;
  m->pwm_timer = 16;
  s32x_video_line(m, 0);
  m->region = (GenesisOwnedCartridgeRegion){0, size, rom, size};
  g->owned_regions = &m->region;
  g->owned_region_count = 1;
  // Battery-backed memory as the header declares it: bytes at odd or even addresses.
  const uint32_t from = s32x_be(rom + 0x1b4, 4), to = s32x_be(rom + 0x1b8, 4);
  if (rom[0x1b0] == 'R' && rom[0x1b1] == 'A' && from >= SEGARECOMP_GENESIS_CARTRIDGE_SRAM_WINDOW_BEGIN && to >= from &&
      to < SEGARECOMP_GENESIS_CARTRIDGE_SRAM_WINDOW_END && to - from < SEGARECOMP_GENESIS_CARTRIDGE_SRAM_MAX_SPAN) {
    m->save = (GenesisCartridgeSramConfig){from, to, (to - from) / 2 + 1, (uint8_t)(from & 1),
                                           ((from ^ to) & 1) == 0, size <= from, SEGARECOMP_GENESIS_CARTRIDGE_KIND_SRAM};
    genesis_cartridge_sram_install(g, &m->save, m->save_bytes);
  }
  g->a[7] = s32x_be(rom, 4);
  g->pc = s32x_be(rom + 4, 4) & 0xffffffu;
  g->sr = 0x2700;
  m->capture.producer = produce;
  m->observer.latest = &m->latest;
  g->live_raster = &m->capture;
  g->live_frame_observer = &m->observer;
  s32x_vectors(m);
  return 1;
}

unsigned s32x_audio(s32x_machine *m, int16_t *out, unsigned frames) {
  unsigned n = 0;
  if (m->audio_write - m->audio_read > S32X_AUDIO_RING)
    m->audio_read = m->audio_write - S32X_AUDIO_RING;
  for (; n < frames && m->audio_read < m->audio_write; ++n, ++m->audio_read)
    memcpy(out + 2 * n, m->audio[m->audio_read % S32X_AUDIO_RING], 4);
  return n;
}

void s32x_digest(const s32x_machine *m, uint8_t out[32]) {
  GenesisSha256 h;
  const GenesisRuntime *g = m->genesis;
  uint8_t words[64 * 4];
  unsigned n = 0;
  genesis_sha256_init(&h);
  genesis_sha256_update(&h, m->sdram, sizeof m->sdram);
  genesis_sha256_update(&h, m->frame[0], sizeof m->frame);
  genesis_sha256_update(&h, g->work_ram, sizeof g->work_ram);
  genesis_sha256_update(&h, g->devices.vdp.vram, sizeof g->devices.vdp.vram);
  genesis_sha256_update(&h, &m->picture[0][0][0], sizeof m->picture);
  for (unsigned i = 0; i < 2; ++i, n += 20) {
    const sh2_state *s = &m->cpu[i].cpu;
    for (unsigned k = 0; k < 16; ++k)
      s32x_put(words + 4 * (n + k), 4, s->r[k]);
    s32x_put(words + 4 * (n + 16), 4, s->pc);
    s32x_put(words + 4 * (n + 17), 4, s->sr);
    s32x_put(words + 4 * (n + 18), 4, s->pr);
    s32x_put(words + 4 * (n + 19), 4, (uint32_t)s32x_time(&m->cpu[i]));
  }
  for (unsigned k = 0; k < 8; ++k, n += 2)
    s32x_put(words + 4 * n, 4, g->d[k]), s32x_put(words + 4 * n + 4, 4, g->a[k]);
  s32x_put(words + 4 * n++, 4, g->pc);
  genesis_sha256_update(&h, words, 4 * n);
  genesis_sha256_final(&h, out);
}
