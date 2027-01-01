#include "machine.h"
#include <stdlib.h>
#include <time.h>

// Registers: SH7750 Hardware Manual; Dreamcast/Dev.Box System Architecture (system bus, interrupts, SPG).

sh4_cpu dc_cpu;
uint8_t sh4_ram[SH4_RAM_BYTES];
uint8_t dc_vram[DC_VRAM_BYTES];
uint8_t arm7_ram[ARM7_RAM_BYTES];
uint32_t dc_pvr[0x800];
dc_counts dc_statistics;
uint32_t *dc_profile;
void (*dc_between)(void);
dc_pad dc_pads[4] = {{0, 128, 128, 0, 0, 1}, {0, 128, 128, 0, 0, 0}, {0, 128, 128, 0, 0, 0}, {0, 128, 128, 0, 0, 0}};

static struct { sh4_function run; unsigned label; } dispatch[SH4_RAM_BYTES / 2];
static uint8_t *pristine;
static jmp_buf stopped;
static dc_stop stop;
static uint32_t trail[16], trail_at;

static uint32_t system_bus[0x800];          // 0x5f6800..0x5f87ff but the PVR
static uint32_t queue[16];                  // the two store queues
static uint8_t onchip_ram[0x2000];
static uint32_t ccn[32], bsc[32], dmac[20], intc[4], cpg[8];
static struct { uint32_t constant, count, control; uint64_t since; } timer[3];
static uint32_t timer_start;
static uint64_t slice_end, due[DC_CAUSES];  // due: when a cause will be raised, or 0
static unsigned line;

#define SB(address) system_bus[((address) - 0x5f6800u) >> 2]
#define PVR(offset) dc_pvr[(offset) >> 2]

double dc_seconds(void) {
  struct timespec t;
  timespec_get(&t, TIME_UTC);
  return (double)t.tv_sec + (double)t.tv_nsec * 1e-9;
}

_Noreturn void sh4_fail(sh4_stop why, uint32_t detail) {
  stop.why = why;
  stop.detail = detail;
  longjmp(stopped, 1);
}

uint64_t dc_now(void) { return slice_end - (uint64_t)(int64_t)dc_cpu.left; }
void dc_raise_later(unsigned cause, uint32_t cycles) { due[cause] = dc_now() + cycles; }

// --- Timers ------------------------------------------------------------------------------------------------------------------

static unsigned timer_shift(unsigned n) {  // CPU cycles a count, as a power of two
  static const unsigned shift[8] = {4, 6, 8, 10, 12, 12, 12, 12};
  return shift[timer[n].control & 7u];
}
static void timer_update(unsigned n) {
  const uint64_t now = dc_now();
  if (!(timer_start >> n & 1u)) { timer[n].since = now; return; }
  const unsigned shift = timer_shift(n);
  uint64_t ticks = now > timer[n].since ? (now - timer[n].since) >> shift : 0;
  timer[n].since += ticks << shift;
  if (ticks <= timer[n].count) { timer[n].count -= (uint32_t)ticks; return; }
  ticks -= (uint64_t)timer[n].count + 1;
  timer[n].control |= 0x100u;  // underflow
  timer[n].count = timer[n].constant - (uint32_t)(ticks % ((uint64_t)timer[n].constant + 1));
}

// --- Interrupts --------------------------------------------------------------------------------------------------------------

static void interrupt(uint32_t event) {
  sh4_cpu *c = &dc_cpu;
  ccn[10] = event;  // INTEVT
  c->ssr = c->sr;
  c->spc = c->pc;
  c->sgr = c->r[15];
  sh4_set_sr(c, c->sr | 0x70000000u);
  c->pc = c->vbr + 0x600u;
  c->sleeping = 0;
}

static void deliver(void) {
  const sh4_cpu *c = &dc_cpu;
  if (c->sr & 0x10000000u) return;  // blocked
  const unsigned mask = c->sr >> 4 & 15u;
  unsigned best = 0;
  uint32_t event = 0;
  static const struct { unsigned level; uint32_t event, mask; } lines[3] = {{6, 0x320, 0x5f6930}, {4, 0x360, 0x5f6920}, {2, 0x3a0, 0x5f6910}};
  for (unsigned k = 0; k < 3; ++k)
    if ((SB(0x5f6900u) & SB(lines[k].mask)) | (SB(0x5f6904u) & SB(lines[k].mask + 4)) | (SB(0x5f6908u) & SB(lines[k].mask + 8))) {
      best = lines[k].level, event = lines[k].event;
      break;
    }
  for (unsigned n = 0; n < 3; ++n) {
    const unsigned level = intc[1] >> (12 - 4 * n) & 15u;
    if ((timer[n].control & 0x120u) == 0x120u && level > best) best = level, event = 0x400 + 0x20 * n;
  }
  const unsigned dma_level = intc[3] >> 8 & 15u;
  for (unsigned n = 0; n < 4; ++n)
    if ((dmac[4 * n + 3] & 6u) == 6u && dma_level > best) best = dma_level, event = 0x640 + 0x20 * n;
  if (best > mask) interrupt(event);
}

// --- DMA ---------------------------------------------------------------------------------------------------------------------

static uint8_t *memory(uint32_t a, uint32_t bytes) {  // plain memory, or null
  a &= 0x1fffffffu;
  if ((a & 0x1c000000u) == 0x0c000000u && (a & 0xffffffu) + bytes <= SH4_RAM_BYTES) return sh4_ram + (a & 0xffffffu);
  if ((a & 0x1d000000u) == 0x04000000u && (a & 0x7fffffu) + bytes <= DC_VRAM_BYTES) return dc_vram + (a & 0x7fffffu);
  if (a >= 0x800000u && a < 0x1000000u && (a & 0x1fffffu) + bytes <= DC_SOUND_RAM_BYTES) return dc_sound_ram + (a & 0x1fffffu);
  return NULL;
}
void dc_copy_in(uint32_t to, const void *from, uint32_t bytes) {
  uint8_t *p = memory(to, bytes);
  if (p && bytes) {
    if (p >= dc_vram && p < dc_vram + DC_VRAM_BYTES) dc_video_touched((uint32_t)(p - dc_vram), bytes);
    memcpy(p, from, bytes);
    if (p >= dc_sound_ram && p < dc_sound_ram + DC_SOUND_RAM_BYTES) dc_sound_touched((uint32_t)(p - dc_sound_ram), bytes);
    return;
  }
  for (uint32_t k = 0; k + 4 <= bytes; k += 4) {
    uint32_t v;
    memcpy(&v, (const uint8_t *)from + k, 4);
    sh4_bus_write((to + k) & 0x1fffffffu, v, 4);
  }
}
void dc_read_out(uint32_t from, void *to, uint32_t bytes) {
  const uint8_t *p = memory(from, bytes);
  if (p && bytes) {
    if (p >= dc_vram && p < dc_vram + DC_VRAM_BYTES) dc_video_needed((uint32_t)(p - dc_vram), bytes);
    memcpy(to, p, bytes);
    return;
  }
  for (uint32_t k = 0; k + 4 <= bytes; k += 4) {
    const uint32_t v = sh4_bus_read((from + k) & 0x1fffffffu, 4);
    memcpy((uint8_t *)to + k, &v, 4);
  }
}

// To the area the tile accelerator serves: lists, YUV, or textures.
static void accelerator(uint32_t to, const uint8_t *data, uint32_t bytes) {
  to &= 0x1ffffffu;
  if (to & 0x1000000u) {  // textures; SB_LMMODE0 chooses the path
    const int path32 = SB(0x5f6884u) & 1u;
    for (uint32_t k = 0; k < bytes; k += 4) {
      const uint32_t a = (to + k) & 0x7ffffcu, at = path32 ? dc_vram32(a) : a;
      if (path32 || !k) dc_video_touched(at, path32 ? 4 : bytes);
      memcpy(dc_vram + at, data + k, 4);
    }
  } else if (to & 0x800000u) dc_yuv_write(data, bytes);
  else dc_ta_write(data, bytes);
}

static void channel2(void) {
  uint32_t from = dmac[8], bytes = SB(0x5f6804u) & 0xffffe0u, to = SB(0x5f6800u);
  if (!bytes) bytes = 0x1000000u;
  const uint32_t total = bytes;
  uint8_t part[4096];
  while (bytes) {
    const uint32_t n = bytes < sizeof part ? bytes : (uint32_t)sizeof part;
    dc_read_out(from, part, n);
    accelerator(to, part, n);
    from += n, bytes -= n;
    if (to & 0x1000000u) to += n;
  }
  dmac[8] = from;
  dmac[10] = 0;
  dmac[11] |= 2u;  // transfer end
  SB(0x5f6804u) = 0;
  SB(0x5f6808u) = 0;
  dc_raise_later(DC_CH2_DMA, total / 4 + 200);
}

static void move(uint32_t from, uint32_t to, uint32_t bytes) {
  uint8_t part[4096];
  while (bytes) {
    const uint32_t n = bytes < sizeof part ? bytes : (uint32_t)sizeof part;
    dc_read_out(from, part, n);
    dc_copy_in(to, part, n);
    from += n, to += n, bytes -= n;
  }
}

static void general_dma(unsigned n) {  // auto request, memory to memory
  uint32_t *d = dmac + 4 * n;
  static const unsigned sizes[8] = {8, 1, 2, 4, 32, 0, 0, 0};
  const unsigned size = sizes[d[3] >> 4 & 7u];
  if (!(d[3] & 1u) || (d[3] & 2u) || !(dmac[16] & 1u) || (d[3] >> 8 & 15u) != 4u || !size) return;
  const uint32_t bytes = (d[2] ? d[2] : 0x1000000u) * size;
  if ((d[3] >> 12 & 15u) != 5u) sh4_fail(SH4_DEVICE, 0xffa0000cu + 16 * n);
  move(d[0], d[1], bytes);
  d[0] += bytes, d[1] += bytes, d[2] = 0, d[3] |= 2u;
}

// --- Registers ---------------------------------------------------------------------------------------------------------------

// Address translation, for the store queues only: programs use it to aim them. Anything else mapped stops when the table is written.
static struct { uint32_t address, data; } translation[64];

static uint32_t translation_read(uint32_t a) {
  const unsigned n = a >> 8 & 63u;
  if (a >> 24 == 0xf6u) return translation[n].address | (translation[n].data & 0x100u) | (translation[n].data << 7 & 0x200u);
  return a >> 24 == 0xf7u && !(a & 0x800000u) ? translation[n].data : 0;
}
static void translation_write(uint32_t a, uint32_t v) {
  const unsigned n = a >> 8 & 63u;
  if (a >> 24 == 0xf6u) {
    if (a & 0x80u) sh4_fail(SH4_DEVICE, a);  // a search by address
    translation[n].address = v & 0xfffffcffu;
    translation[n].data = (translation[n].data & ~0x104u) | (v & 0x100u) | (v >> 7 & 4u);
  } else if (a >> 24 == 0xf7u && !(a & 0x800000u)) translation[n].data = v & 0x1fffffffu;
  else return;
  if ((translation[n].data & 0x100u) && translation[n].address >> 26 != 0x38u && (ccn[4] & 1u) && a >> 24 == 0xf7u) sh4_fail(SH4_DEVICE, translation[n].address);
}

static uint32_t onchip_read(uint32_t a) {
  const uint32_t group = a >> 16 & 0xffu, offset = a & 0xffffu;
  switch (group) {
    case 0x00: return offset < 0x80 ? ccn[offset >> 2] : 0;
    case 0x20: return 0;  // break controller
    case 0x80:
      if (offset == 0x28) return 17;  // RFCR, polled for a delay
      if (offset == 0x30) {           // PDTRA: the video cable on bits 8 and 9. Both 0: VGA
        const uint32_t control = bsc[11] & 15u, data = bsc[12] & 15u;
        return control == 8u || (control == 11u && data != 2u) || (control == 12u && data == 2u) ? 3u : 0u;
      }
      return offset < 0x80 ? bsc[offset >> 2] : 0;
    case 0xa0: return offset < 0x44 ? dmac[offset >> 2] : 0;
    case 0xc0: return offset < 0x20 ? cpg[offset >> 2] : 0;
    case 0xc8: return 0;  // the CPU's own clock, unused on this machine
    case 0xd0: return offset < 0x10 ? intc[offset >> 2] : 0;
    case 0xd8: {
      if (offset == 4) return timer_start;
      if (offset < 8 || offset >= 0x2c) return 0;
      const unsigned n = (offset - 8) / 12, part = (offset - 8) % 12 / 4;
      timer_update(n);
      return part == 0 ? timer[n].constant : part == 1 ? timer[n].count : timer[n].control;
    }
    case 0xe8: return offset == 0x10 ? 0x60u : 0;  // serial port: always done sending
    default: return 0;
  }
}

static void onchip_write(uint32_t a, uint32_t v) {
  const uint32_t group = a >> 16 & 0xffu, offset = a & 0xffffu;
  switch (group) {
    case 0x00: if (offset < 0x80) ccn[offset >> 2] = v; return;
    case 0x80: if (offset < 0x80) bsc[offset >> 2] = v; return;
    case 0xa0:
      if (offset < 0x44) {
        if ((offset & 15u) == 12u && offset < 0x40) v &= ~2u | dmac[offset >> 2];  // the end flag can only be cleared
        dmac[offset >> 2] = v;
        for (unsigned n = 0; n < 4; ++n) general_dma(n);
      }
      return;
    case 0xc0: if (offset < 0x20) cpg[offset >> 2] = v; return;
    case 0xd0: if (offset < 0x10) intc[offset >> 2] = v; return;
    case 0xd8: {
      for (unsigned n = 0; n < 3; ++n) timer_update(n);
      if (offset == 4) { timer_start = v & 7u; return; }
      if (offset < 8 || offset >= 0x2c) return;
      const unsigned n = (offset - 8) / 12, part = (offset - 8) % 12 / 4;
      if (part == 0) timer[n].constant = v;
      else if (part == 1) timer[n].count = v;
      else timer[n].control = (v & 0xffu) | (v & timer[n].control & 0x100u);
      return;
    }
    default: return;
  }
}

static uint32_t device_read(uint32_t a) {
  if (a >= 0x5f8000u) {
    const uint32_t offset = a & 0x1ffcu;
    if (offset == 0x10c) {
      const unsigned in = PVR(0xcc) & 0x3ffu, out = PVR(0xcc) >> 16 & 0x3ffu;
      const int blank = in <= out ? line >= in && line < out : line >= in || line < out;
      return line | (blank ? 0x2800u : 0u);  // SPG_STATUS: line, blank, vsync
    }
    return PVR(offset);
  }
  switch (a) {
    case 0x5f6900u: return SB(a) | (SB(0x5f6904u) ? 0x40000000u : 0u) | (SB(0x5f6908u) ? 0x80000000u : 0u);
    case 0x5f688cu: case 0x5f6c18u: case 0x5f6808u: return 0;
    case 0x5f6880u: return 8;      // room in the accelerator's queue
    case 0x5f689cu: return 0x0b;   // revision
    case 0x5f7018u: case 0x5f709cu: return 0x50;  // drive ready
    case 0x5f74b0u: return 0;
    default: return a >= 0x5f6800u ? SB(a) : 0;
  }
}

static void device_write(uint32_t a, uint32_t v) {
  if (a >= 0x5f8000u) {
    const uint32_t offset = a & 0x1ffcu;
    if (offset == 0x00 || offset == 0x04 || offset == 0x10c) return;
    PVR(offset) = v;
    if (offset >= 0x1000) dc_colours_touched((offset - 0x1000) / 4);
    if (offset == 0x08 && (v & 1u)) dc_ta_reset();
    else if (offset == 0x14) {
      const double start = dc_seconds();
      dc_render();
      dc_statistics.render_seconds += dc_seconds() - start;
      ++dc_statistics.renders;
      dc_raise_later(DC_RENDER_VIDEO, 600000);
      dc_raise_later(DC_RENDER_ISP, 600000);
      dc_raise_later(DC_RENDER_TSP, 600000);
    } else if (offset == 0x144 && (v >> 31)) dc_ta_init();
    else if (offset == 0x148) dc_yuv_reset();
    return;
  }
  if (a < 0x5f6800u) return;
  switch (a) {
    case 0x5f6900u: case 0x5f6908u: SB(a) &= ~v; return;
    case 0x5f6904u: return;
    default: break;
  }
  SB(a) = v;
  switch (a) {
    case 0x5f6808u: if (v & 1u) channel2(); return;
    case 0x5f6c18u:
      if ((v & 1u) && (SB(0x5f6c14u) & 1u)) dc_raise_later(DC_MAPLE_DMA, 2000 + 200 * dc_maple(SB(0x5f6c04u)));
      SB(a) = 0;
      return;
    case 0x5f7818u: case 0x5f7838u: case 0x5f7858u: case 0x5f7878u: {  // the four channels of the sound side's bus
      const uint32_t base = a - 0x18u;
      if (!(v & 1u) || !(SB(base + 0x14u) & 1u)) { SB(a) = 0; return; }
      const uint32_t bytes = SB(base + 8u) & 0x1ffffe0u, there = SB(base), here = SB(base + 4u);
      if (SB(base + 0xcu) & 1u) move(there, here, bytes);
      else move(here, there, bytes);
      SB(a) = 0;
      if (SB(base + 8u) >> 31) SB(base + 0x14u) = 0;
      dc_raise_later(DC_SOUND_DMA + (a - 0x5f7818u) / 0x20u, bytes * 8 + 500);
      return;
    }
    case 0x5f7c18u: {
      if (!(v & 1u) || !(SB(0x5f7c14u) & 1u)) { SB(a) = 0; return; }
      const uint32_t bytes = SB(0x5f7c08u) & 0xffffe0u;
      if (SB(0x5f7c0cu) & 1u) move(SB(0x5f7c00u), SB(0x5f7c04u), bytes);
      else move(SB(0x5f7c04u), SB(0x5f7c00u), bytes);
      SB(a) = 0;
      dc_raise_later(DC_PVR_DMA, bytes + 500);
      return;
    }
    case 0x5f6820u: if (v & 1u) sh4_fail(SH4_DEVICE, a); return;  // sort DMA
    default: return;
  }
}

uint32_t sh4_bus_read(uint32_t a, unsigned width) {
  if (a & (width - 1)) sh4_fail(SH4_BUS, a);
  uint32_t v = 0;
  if (a >= 0xe0000000u) {
    if (a < 0xe4000000u) return queue[a >> 2 & 15u];
    return a >= 0xff000000u ? onchip_read(a) : translation_read(a);
  }
  if ((a & 0xfc000000u) == 0x7c000000u) { memcpy(&v, onchip_ram + (((a >> 13 & 0x1000u) | (a & 0xfffu))), width); return v; }
  const uint32_t p = a & 0x1fffffffu;
  if (p >= 0x1f000000u) return onchip_read(p | 0xe0000000u);
  if ((p & 0x1c000000u) == 0x0c000000u) { memcpy(&v, sh4_ram + (p & 0xffffffu), width); return v; }
  if ((p & 0x1c000000u) == 0x04000000u) {
    const uint32_t at = p & 0x1000000u ? dc_vram32(p & 0x7fffffu) : p & 0x7fffffu;
    dc_video_needed(at, width);
    memcpy(&v, dc_vram + at, width);
    return v;
  }
  if (p < 0x240000u) return 0;  // the firmware and its settings, which we do not have
  if (p >= 0x5f6000u && p < 0x5fa000u) v = device_read(p & ~3u);
  else if (p >= 0x700000u && p < 0x708000u) return dc_sound_read(p & 0x7fffu, width);
  else if (p == 0x710000u || p == 0x710004u) {  // the clock: 1 January 2000 and what was played since
    const uint32_t now = 1577836800u + (uint32_t)(dc_now() / DC_CLOCK);
    return p & 4u ? now & 0xffffu : now >> 16;
  } else if (p >= 0x800000u && p < 0x1000000u) { memcpy(&v, dc_sound_ram + (p & 0x1fffffu), width); return v; }
  else if (p >= 0x600000u && p < 0x700000u) return 0xffffffffu;  // no modem
  else if (p >= 0x1000000u && p < 0x3000000u) return 0xffffffffu;
  else sh4_fail(SH4_BUS, a);
  return width == 4 ? v : v >> (p & 3u) * 8;
}

void sh4_bus_write(uint32_t a, uint32_t v, unsigned width) {
  if (a & (width - 1)) sh4_fail(SH4_BUS, a);
  if (a >= 0xe0000000u) {
    if (a < 0xe4000000u) memcpy((uint8_t *)queue + (a & 63u), &v, width);
    else if (a >= 0xff000000u) onchip_write(a, v);
    else translation_write(a, v);
    return;  // the cache's arrays: nothing to do
  }
  if ((a & 0xfc000000u) == 0x7c000000u) { memcpy(onchip_ram + (((a >> 13 & 0x1000u) | (a & 0xfffu))), &v, width); return; }
  const uint32_t p = a & 0x1fffffffu;
  if (p >= 0x1f000000u) { onchip_write(p | 0xe0000000u, v); return; }
  if ((p & 0x1c000000u) == 0x0c000000u) memcpy(sh4_ram + (p & 0xffffffu), &v, width);
  else if ((p & 0x1c000000u) == 0x04000000u) {
    const uint32_t at = p & 0x1000000u ? dc_vram32(p & 0x7fffffu) : p & 0x7fffffu;
    dc_video_touched(at, width);
    memcpy(dc_vram + at, &v, width);
  }
  else if (p >= 0x10000000u && p < 0x14000000u && width == 4) accelerator(p, (const uint8_t *)&v, 4);
  else if (p >= 0x5f6000u && p < 0x5fa000u) device_write(p & ~3u, v);
  else if (p >= 0x700000u && p < 0x708000u) dc_sound_write(p & 0x7fffu, v, width), SB(0x5f6904u) = (SB(0x5f6904u) & ~2u) | (dc_sound_interrupt() ? 2u : 0);
  else if (p >= 0x710000u && p < 0x710010u) return;
  else if (p >= 0x800000u && p < 0x1000000u) memcpy(dc_sound_ram + (p & 0x1fffffu), &v, width), dc_sound_touched(p & 0x1fffffu, width);
  else if (p >= 0x600000u && p < 0x700000u) return;
  else if (p >= 0x1000000u && p < 0x3000000u) return;
  else sh4_fail(SH4_BUS, a);
}

void sh4_prefetch(uint32_t a) {  // a store queue goes out
  const unsigned half = a >> 5 & 1u;
  uint32_t to = (ccn[14 + half] & 0x1cu) << 24 | (a & 0x3ffffe0u);
  if (ccn[4] & 1u) {
    unsigned n = 0;
    uint32_t mask = 0;
    for (; n < 64; ++n) {
      const uint32_t data = translation[n].data, size = (data >> 6 & 2u) | (data >> 4 & 1u);
      mask = size == 0 ? 0x3ffu : size == 1 ? 0xfffu : size == 2 ? 0xffffu : 0xfffffu;
      if ((data & 0x100u) && !((translation[n].address ^ a) & ~mask & 0xfffffc00u)) break;
    }
    if (n == 64) sh4_fail(SH4_BUS, a);
    to = (translation[n].data & 0x1ffffc00u & ~mask) | (a & mask & ~31u);
  }
  const uint8_t *data = (const uint8_t *)(queue + 8 * half);
  if (to >= 0x10000000u && to < 0x14000000u) accelerator(to, data, 32);
  else dc_copy_in(to, data, 32);
}

// --- Running -----------------------------------------------------------------------------------------------------------------

int dc_start(const uint8_t *image, size_t size, const uint8_t *header, const uint8_t *driver, const dc_disc *disc) {
  const uint32_t base = sh4_image.base & 0xffffffu;
  if (size != sh4_image.size || base + size > SH4_RAM_BYTES || !dc_sound_start(driver)) return 0;
  dc_video_start();
  memset(sh4_ram, 0, sizeof sh4_ram), memset(dc_vram, 0, sizeof dc_vram), memset(dc_pvr, 0, sizeof dc_pvr);
  memset(system_bus, 0, sizeof system_bus), memset(queue, 0, sizeof queue), memset(onchip_ram, 0, sizeof onchip_ram);
  memset(ccn, 0, sizeof ccn), memset(bsc, 0, sizeof bsc), memset(dmac, 0, sizeof dmac), memset(intc, 0, sizeof intc), memset(cpg, 0, sizeof cpg);
  memset(timer, 0, sizeof timer), memset(due, 0, sizeof due), timer_start = 0;
  memcpy(sh4_ram + 0x8000, header, 0x8000);
  memcpy(sh4_ram + base, image, size);
  free(pristine);
  if (!(pristine = malloc(size))) return 0;
  memcpy(pristine, image, size);
  for (size_t k = 0; k < sh4_image.entry_count; ++k) {
    const sh4_entry *e = sh4_image.entries + k;
    const uint32_t at = (e->pc & 0xffffffu) >> 1;
    dispatch[at].run = sh4_image.functions[e->function];
    dispatch[at].label = e->label;
  }
  memset(&dc_cpu, 0, sizeof dc_cpu);
  memset(translation, 0, sizeof translation);
  // As the second stage of the disc's boot code leaves it.
  dc_cpu.pc = sh4_image.base;
  dc_cpu.sr = 0x700000f0u;
  dc_cpu.r[15] = 0x8c00f400u;
  dc_cpu.vbr = 0x8c00f400u;
  dc_cpu.fpscr = 0x40001u;
  PVR(0x00) = 0x17fd11dbu;
  PVR(0x04) = 0x11u;
  PVR(0xcc) = 0x00150208u;
  PVR(0xd0) = 0x100u;
  PVR(0xd8) = 0x020c0359u;
  for (unsigned n = 0; n < 3; ++n) timer[n].constant = timer[n].count = 0xffffffffu;
  line = 0;
  slice_end = DC_LINE_CYCLES;
  dc_cpu.left = DC_LINE_CYCLES;
  dc_firmware_start(disc);
  return 1;
}

// The program must still be what was compiled: all of it at every field, and a copy whenever it is entered.
static void check_code(const sh4_copy *copy) {
  const uint32_t from = copy ? copy->base : sh4_image.base, bytes = copy ? copy->size : sh4_image.size;
  for (size_t k = 0; k < sh4_image.range_count; ++k) {
    const sh4_range r = sh4_image.ranges[k];
    if (r.start < from || r.start - from >= bytes) continue;
    const uint32_t offset = r.start - from + (copy ? copy->source - sh4_image.base : 0);
    if (memcmp(sh4_ram + (r.start & 0xffffffu), pristine + offset, r.end - r.start)) {
      uint32_t at = 0;
      while (sh4_ram[(r.start + at) & 0xffffffu] == pristine[offset + at]) ++at;
      sh4_fail(SH4_CHANGED, r.start + at);
    }
  }
}

dc_stop dc_run_field(void) {
  sh4_cpu *const c = &dc_cpu;
  memset(&stop, 0, sizeof stop);
  const double start = dc_seconds(), rendering = dc_statistics.render_seconds;
  sh4_host_rounding(c->fpscr);
  volatile int field = 0;
  if (!setjmp(stopped)) {
#if defined(_WIN64)
    ((_JUMP_BUFFER *)stopped)->Frame = 0;  // Windows would unwind every frame between, which fails on some; without one it only restores the registers
#endif
    while (!field) {
      if (c->left <= 0 || c->sleeping) {  // the next line
        if (c->left > 0) c->left = 0;
        line = (line + 1) % DC_LINES;
        slice_end += DC_LINE_CYCLES;
        c->left += (int32_t)DC_LINE_CYCLES;
        dc_sound_run(slice_end / (DC_CLOCK / 100) * (DC_SAMPLE_RATE / 100) + slice_end % (DC_CLOCK / 100) * (DC_SAMPLE_RATE / 100) / (DC_CLOCK / 100));
        SB(0x5f6904u) = (SB(0x5f6904u) & ~2u) | (dc_sound_interrupt() ? 2u : 0);
        if (line == (PVR(0xcc) & 0x3ffu)) SB(0x5f6900u) |= 1u << DC_VBLANK_IN, field = 1;
        if (line == (PVR(0xcc) >> 16 & 0x3ffu)) SB(0x5f6900u) |= 1u << DC_VBLANK_OUT;
        if ((PVR(0xc8) >> 12 & 3u) == 0 ? line == (PVR(0xc8) & 0x3ffu) : 0) SB(0x5f6900u) |= 1u << DC_HBLANK;
        for (unsigned n = 0; n < 3; ++n) timer_update(n);
        const uint64_t now = dc_now();
        for (unsigned k = 0; k < DC_CAUSES; ++k)
          if (due[k] && due[k] <= now) SB(0x5f6900u) |= 1u << k, due[k] = 0;
        if (field) {
          ++dc_statistics.fields;
          // Controllers are read by hardware at this moment if the program asked for that.
          if ((SB(0x5f6c10u) & 1u) && (SB(0x5f6c14u) & 1u)) dc_raise_later(DC_MAPLE_DMA, 2000 + 200 * dc_maple(SB(0x5f6c04u)));
          check_code(NULL);
        }
        deliver();
        if (dc_between && !(line & 31u)) {
          sh4_host_rounding(0);
          dc_between();
          sh4_host_rounding(c->fpscr);
        }
        continue;
      }
      deliver();
      const uint32_t at = (c->pc & 0xffffffu) >> 1;
      trail[trail_at++ & 15u] = c->pc;
      ++dc_statistics.dispatches;
      if (dc_profile) ++dc_profile[at];
      if ((c->pc & 0x1c000001u) != 0x0c000000u || !dispatch[at].run) {
        const uint32_t p = c->pc & 0x1fffffffu;
        if (p >= 0x0c001000u && p < 0x0c001100u) {
          c->pc = c->pr;
          dc_call((p & 0xffu) >> 4);  // may go on to a function of the program
          c->left -= 200;
          continue;
        }
        sh4_fail(SH4_MISSING, c->pc);
      }
      if (2 * at - (sh4_image.base & 0xffffffu) >= sh4_image.size)
        for (size_t k = 0; k < sh4_image.copy_count; ++k)
          if (c->pc - sh4_image.copies[k].base < sh4_image.copies[k].size) check_code(sh4_image.copies + k);
      dispatch[at].run(c, dispatch[at].label);
    }
  }
  sh4_host_rounding(0);
  dc_statistics.cycles = dc_now();
  dc_statistics.cpu_seconds += dc_seconds() - start - (dc_statistics.render_seconds - rendering);
  stop.pc = c->pc;
  uint32_t sound_pc = 0;
  if ((stop.sound = dc_sound_stopped(&sound_pc)) != 0) stop.pc = sound_pc;
  stop.pr = c->pr;
  for (unsigned k = 0; k < 16; ++k) stop.trail[k] = trail[(trail_at + k) & 15u];
  return stop;
}
