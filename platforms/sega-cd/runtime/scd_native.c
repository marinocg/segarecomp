/* SEG-154 (ADR 0366): the native Sega CD firmware - host C11 operating on guest-visible state, the model of the native GEMS driver (ADR 0291).
 *
 * No firmware instruction exists, is recompiled, interpreted or emulated. Guest code reaches the firmware through its documented addresses (main
 * vectors and boot-ROM library of a project-built ROM shape, the main JMP-slot page, the sub vectors and jump table); each path ends at a native
 * entry (scd_native_abi.h) whose live marker bytes the scheduler checks before it runs one NATIVE STEP here instead of the generated dispatch.
 *
 * A native step is atomic on the single scheduler: it reads and writes guest memory and device registers only through scd_read/scd_write (with the
 * entry address as the provenance PC), changes the processor's registers like an instruction would, and retires a fixed documented cycle cost
 * (BASE + ACCESS x bus accesses, or WAIT for a wait that found nothing to do). Longer work is a bounded state machine whose phase lives in the plain
 * integer ScdNativeFirmware state; waits are guest time (the PC stays on the entry and the step retires WAIT cycles, or the processor STOPs with its
 * PC on a continuation entry until an interrupt). Calls into guest code push a continuation entry as the return address and jump to the documented
 * slot, so a guest RTS (or RTE) lands on native code again. Nothing here uses a host thread, a host loop over guest time or a host clock.
 *
 * A sub step that touches 2M Word RAM the sub does not own is abandoned like an instruction (scd_machine_run restores the processor and this
 * state) and retried once main hands Word RAM over. */
#include "scd_runtime.h"

#include <stddef.h>
#include <string.h>

#include "scd_native_abi.h"
#include "scd_native_bram.h"
#include "scd_native_font.h"

/* ---- entries ------------------------------------------------------------------------------------------------------------- */

const uint32_t *scd_native_lookup(uint32_t cpu, uint32_t pc) {
  const ScdNativeRun *run = scd_native_run_at(cpu, pc, NULL);
  return run != NULL ? &run->first : NULL;
}

static uint8_t scd_native_live(const ScdMachine *m, uint32_t cpu, uint32_t address, int *ok) {
  const uint8_t *b = cpu == SCD_MAIN ? scd_main_stream_byte(m, address) : scd_code_byte(m, cpu, address);
  if (b == NULL) {
    *ok = 0;
    return 0U;
  }
  return *b;
}

int scd_native_entry_live(const ScdMachine *m, uint32_t cpu, uint32_t pc, uint32_t *service) {
  uint32_t svc = 0U;
  int ok = 1;
  uint8_t b[4];
  uint32_t i;
  pc &= UINT32_C(0x00FFFFFF);
  if (m->authentic == NULL || m->authentic->native == 0U || scd_native_run_at(cpu, pc, &svc) == NULL) return 0;
  for (i = 0; i < 4U; ++i) b[i] = scd_native_live(m, cpu, pc + i, &ok);
  if (!ok || b[0] != (uint8_t)(SCD_NATIVE_MARKER_OPCODE >> 8) || b[1] != (uint8_t)SCD_NATIVE_MARKER_OPCODE || b[2] != (uint8_t)(svc >> 8) ||
      b[3] != (uint8_t)svc)
    return 0;
  *service = svc;
  return 1;
}

static void scd_native_marker(uint8_t *at, uint32_t service) {
  at[0] = (uint8_t)(SCD_NATIVE_MARKER_OPCODE >> 8);
  at[1] = (uint8_t)SCD_NATIVE_MARKER_OPCODE;
  at[2] = (uint8_t)(service >> 8);
  at[3] = (uint8_t)service;
}

static void scd_put32(uint8_t *at, uint32_t v) {
  at[0] = (uint8_t)(v >> 24);
  at[1] = (uint8_t)(v >> 16);
  at[2] = (uint8_t)(v >> 8);
  at[3] = (uint8_t)v;
}

static void scd_markers_of(uint8_t *image, uint32_t base, uint32_t cpu) {
  uint32_t r, i;
  for (r = 0; r < (uint32_t)SCD_NATIVE_RUN_COUNT; ++r) {
    const ScdNativeRun *run = &scd_native_runs[r];
    if (run->cpu != cpu) continue;
    for (i = 0; i < run->count; ++i) scd_native_marker(image + (run->first - base) + 4U * i, run->service + i);
  }
}

/* The main ROM shape: vectors, identification, ILLEGAL fill, the boot-ROM library and the main entries, all as markers. */
static void scd_put_2digits(uint8_t *at, uint32_t v) {
  at[0] = (uint8_t)('0' + (v / 10U) % 10U);
  at[1] = (uint8_t)('0' + v % 10U);
}

uint32_t scd_native_rom_build(uint8_t *rom, const ScdNativeProfile *profile) {
  static const char id[] = "SEGARECOMP MEGA-CD FIRMWARE     (C)SEGARECOMP   NATIVE SEGA CD FIRMWARE (HOST C, ADR 0366)       "
                           "NATIVE SEGA CD FIRMWARE (HOST C, ADR 0366)       FW 00.00-ABI 00 ";
  /* bus, address, illegal, zero divide, CHK, TRAPV, privilege, trace, line A, line F: the order observed on the original (ADR 0370); bus error and trace by their neighbours */
  static const uint8_t error_slot[10] = {1U, 1U, 1U, 2U, 0U, 3U, 6U, 7U, 4U, 5U};
  const uint32_t rte = scd_native_entry_of(SCD_NSVC_M_RTE), unexpected = scd_native_entry_of(SCD_NSVC_M_UNEXPECTED);
  uint32_t v, i;
  for (i = 0; i < SCD_NATIVE_ROM_BYTES; i += 2U) {
    rom[i] = (uint8_t)(SCD_NATIVE_MARKER_OPCODE >> 8); /* ILLEGAL words: no data the firmware defines lives here */
    rom[i + 1U] = (uint8_t)SCD_NATIVE_MARKER_OPCODE;
  }
  for (v = 0; v < 64U; ++v) {
    uint32_t target = unexpected;
    if (v == 0U) target = SCD_NATIVE_MAIN_STACK_TOP;
    else if (v == 1U) target = scd_native_entry_of(SCD_NSVC_M_RESET);
    else if (v >= 2U && v <= 11U) target = SCD_NATIVE_MAIN_CHKERR_SLOT + 6U * error_slot[v - 2U];
    else if (v == 24U) target = rte;                                                           /* spurious */
    else if (v == 26U) target = SCD_NATIVE_MAIN_LEVEL2_SLOT;
    else if (v == 28U) target = UINT32_C(0xFFFFFFFF); /* level 4: the Gate Array's H-INT vector register answers (contract section 16) */
    else if (v == 30U) target = SCD_NATIVE_MAIN_LEVEL6_SLOT;
    else if (v >= 25U && v <= 31U) target = rte;                                               /* levels 1, 3, 5, 7 */
    else if (v >= 32U && v <= 47U) target = SCD_NATIVE_MAIN_TRAP00_SLOT + 6U * (v - 32U);
    scd_put32(rom + 4U * v, target);
  }
  memcpy(rom + 0x100U, id, sizeof id - 1U);
  /* the serial field ($180): the version the runtime was built with */
  scd_put_2digits(rom + 0x183U, SCD_NATIVE_VERSION_MAJOR);
  scd_put_2digits(rom + 0x186U, SCD_NATIVE_VERSION_MINOR);
  scd_put_2digits(rom + 0x18DU, SCD_NATIVE_ABI_VERSION);
  /* $1A0: the profile's name; $1F0: the region letter, as in every Mega Drive header (ADR 0371) */
  memset(rom + 0x1A0U, ' ', 16U);
  for (i = 0; i < 16U && profile->id[i] != '\0'; ++i) rom[0x1A0U + i] = (uint8_t)(profile->id[i] >= 'a' && profile->id[i] <= 'z' ? profile->id[i] - 'a' + 'A' : profile->id[i]);
  memset(rom + 0x1F0U, ' ', 16U);
  rom[0x1F0U] = (uint8_t)"JUE"[profile->region];
  scd_markers_of(rom, 0U, SCD_MAIN);
  return SCD_NATIVE_ROM_BYTES;
}

/* The sub PRG RAM page the main reset places: vectors (every one through a documented slot), identification, the marker block and the
 * documented jump table. [$0000, SCD_NATIVE_SUB_PAGE_LOW) and [$5E80, $6000) are written; the rest of the page stays zero. */
#define SCD_NATIVE_SUB_PAGE_BYTES 0x6000U
#define SCD_NATIVE_SUB_PAGE_LOW 0x0600U
static void scd_native_sub_page(uint8_t page[SCD_NATIVE_SUB_PAGE_BYTES]) {
  static const char id[] = "SEGARECOMP SCD SUB FIRMWARE     ";
  const uint32_t unexpected = scd_native_entry_of(SCD_NSVC_S_UNEXPECTED);
  uint32_t v, i;
  memset(page, 0, SCD_NATIVE_SUB_PAGE_BYTES);
  for (v = 0; v < 64U; ++v) {
    uint32_t target = unexpected;
    if (v == 0U) target = SCD_NATIVE_SUB_STACK_TOP;
    else if (v == 1U) target = scd_native_entry_of(SCD_NSVC_S_RESET);
    else if (v == 2U || v == 3U) target = SCD_NATIVE_SUB_ADRERR;                 /* bus error, address error */
    else if (v >= 4U && v <= 11U) target = SCD_NATIVE_SUB_ADRERR + 6U * (v - 3U); /* illegal .. line F */
    else if (v == 24U) target = scd_native_entry_of(SCD_NSVC_S_RTE);             /* spurious */
    else if (v >= 25U && v <= 31U) target = SCD_NATIVE_SUB_LEVEL1 + 6U * (v - 25U);
    else if (v >= 32U && v <= 47U) target = SCD_NATIVE_SUB_TRAP00 + 6U * (v - 32U);
    scd_put32(page + 4U * v, target);
  }
  memcpy(page + 0x100U, id, sizeof id - 1U);
  scd_markers_of(page, 0U, SCD_SUB);
  for (i = 0; i < SCD_NATIVE_SUB_SLOT_COUNT; ++i) { /* JMP abs.L <default target> */
    uint8_t *slot = page + SCD_NATIVE_SUB_SLOT_PAGE + 6U * i;
    slot[0] = 0x4EU;
    slot[1] = 0xF9U;
    scd_put32(slot + 2U, scd_native_entry_of(scd_native_sub_slot_default(i)));
  }
}

/* ---- one step ------------------------------------------------------------------------------------------------------------ */

typedef struct ScdNativeCtx {
  ScdMachine *m;
  uint32_t cpu;
  uint32_t pc;        /* the entry: provenance of every access and of a stop */
  uint32_t accesses;
} ScdNativeCtx;

static ScdCpu *scd_nc(ScdNativeCtx *x) { return &x->m->cpu[x->cpu]; }

static int rd(ScdNativeCtx *x, uint32_t address, uint32_t width, uint32_t *value) {
  x->accesses += width == 4U ? 2U : 1U;
  *value = 0U;
  return scd_read(x->m, x->cpu, address, width, value, x->pc);
}

static int wr(ScdNativeCtx *x, uint32_t address, uint32_t width, uint32_t value) {
  x->accesses += width == 4U ? 2U : 1U;
  return scd_write(x->m, x->cpu, address, width, value, x->pc);
}

static int push32(ScdNativeCtx *x, uint32_t value) {
  ScdCpu *c = scd_nc(x);
  if (wr(x, c->a[7] - 4U, 4U, value) != 0) return 1;
  c->a[7] -= 4U;
  return 0;
}

static int pop32(ScdNativeCtx *x, uint32_t *value) {
  ScdCpu *c = scd_nc(x);
  if (rd(x, c->a[7], 4U, value) != 0) return 1;
  c->a[7] += 4U;
  return 0;
}

/* The step's own work is done: retire its cost. */
static int done(ScdNativeCtx *x) {
  x->m->native.steps[x->cpu] += 1U;
  return scd_retire(x->m, x->cpu, SCD_NATIVE_STEP_BASE_CYCLES + SCD_NATIVE_STEP_ACCESS_CYCLES * x->accesses);
}

/* A wait that found nothing to do: the PC stays on the entry and guest time passes. */
static int wait(ScdNativeCtx *x) {
  x->m->native.steps[x->cpu] += 1U;
  return scd_retire(x->m, x->cpu, SCD_NATIVE_STEP_WAIT_CYCLES);
}

/* JSR <slot> with a native continuation as the return address. */
static int call(ScdNativeCtx *x, uint32_t slot, uint32_t continuation_service) {
  if (push32(x, scd_native_entry_of(continuation_service)) != 0) return 1;
  scd_nc(x)->pc = slot;
  return done(x);
}

static int rts(ScdNativeCtx *x) {
  uint32_t target = 0U;
  if (pop32(x, &target) != 0) return 1;
  scd_nc(x)->pc = target & UINT32_C(0x00FFFFFF);
  return done(x);
}

static int rte(ScdNativeCtx *x) {
  uint32_t restored = 0U;
  x->accesses += 3U;
  if (scd_rte(x->m, x->cpu, &restored, x->pc) != 0) return 1;
  scd_nc(x)->pc = restored & UINT32_C(0x00FFFFFF);
  return done(x);
}

/* STOP on a continuation entry (the processor sleeps until an interrupt; the RTE of that interrupt returns to the entry). */
static int sleep_on(ScdNativeCtx *x, uint32_t continuation_service) {
  scd_nc(x)->pc = scd_native_entry_of(continuation_service);
  scd_enter_stop(x->m, x->cpu);
  return wait(x);
}

/* A wait that spins on its continuation entry: the processor stays runnable, so main's bus request is granted. */
static int spin_on(ScdNativeCtx *x, uint32_t continuation_service) {
  scd_nc(x)->pc = scd_native_entry_of(continuation_service);
  return wait(x);
}

/* The kernel loop's wait for level 2: STOP, or (ADR 0371, the Japanese profiles) a spin on the same entry. */
static int kernel_sleep(ScdNativeCtx *x, uint32_t continuation_service) {
  if (x->m->native_profile->sub_waits_in_stop) return sleep_on(x, continuation_service);
  return spin_on(x, continuation_service);
}

static int fault(ScdNativeCtx *x, uint32_t cls, uint32_t entry, uint32_t selector, uint32_t detail) {
  ScdNativeFirmware *n = &x->m->native;
  n->fault_cpu = x->cpu;
  n->fault_class = cls;
  n->fault_entry = entry;
  n->fault_selector = selector;
  n->fault_detail = detail;
  return scd_fail(x->m, x->cpu, SCD_STOP_FIRMWARE_FAULT, x->pc, cls);
}

/* An exception that reached a default handler: the stacked PC (a short frame's) is the detail. */
static int unexpected(ScdNativeCtx *x, uint32_t entry) {
  uint32_t stacked = 0U;
  if (rd(x, scd_nc(x)->a[7] + 2U, 4U, &stacked) != 0) return 1;
  return fault(x, SCD_NATIVE_FAULT_UNEXPECTED_EXCEPTION, entry, 0U, stacked & UINT32_C(0x00FFFFFF));
}

static int save_regs(ScdNativeCtx *x, uint32_t data, uint32_t address) { /* MOVEM.L Dd..D0/Aa..A0,-(SP) order (A last-first, then D) */
  ScdCpu *c = scd_nc(x);
  int i;
  for (i = (int)address - 1; i >= 0; --i)
    if (push32(x, c->a[i]) != 0) return 1;
  for (i = (int)data - 1; i >= 0; --i)
    if (push32(x, c->d[i]) != 0) return 1;
  return 0;
}

static int restore_regs(ScdNativeCtx *x, uint32_t data, uint32_t address) {
  ScdCpu *c = scd_nc(x);
  uint32_t i, v = 0U;
  for (i = 0; i < data; ++i) {
    if (pop32(x, &v) != 0) return 1;
    c->d[i] = v;
  }
  for (i = 0; i < address; ++i) {
    if (pop32(x, &v) != 0) return 1;
    c->a[i] = v;
  }
  return 0;
}

/* ---- main ---------------------------------------------------------------------------------------------------------------- */

enum {
  SCD_NMB_CLEAR = 0, SCD_NMB_SLOTS, SCD_NMB_Z80_REQUEST, SCD_NMB_Z80_GRANTED, SCD_NMB_Z80_LOAD, SCD_NMB_VDP, SCD_NMB_VIDEO, SCD_NMB_SUB_HOLD, SCD_NMB_SUB_PAGE,
  SCD_NMB_SUB_RELEASE, SCD_NMB_RESULT, SCD_NMB_ACK, SCD_NMB_WORD_RAM, SCD_NMB_COPY_IP, SCD_NMB_BANK, SCD_NMB_ENTER, SCD_NMB_DONE
};

#define SCD_NATIVE_WORK_CLEAR_END 0xF700U /* work RAM below the firmware's variables and slot page */
static const uint16_t scd_native_vdp_defaults[19] = {0x8004, 0x8164, 0x8230, 0x8334, 0x8407, 0x855C, 0x8600, 0x8700, 0x8800, 0x8900,
                                                      0x8A00, 0x8B00, 0x8C81, 0x8D2F, 0x8E00, 0x8F02, 0x9011, 0x9100, 0x9200}; /* as an original firmware leaves them (ADR 0370) */

/* A cold machine's firmware variables are zero already; a restart clears all of work RAM. */
static uint32_t scd_native_clear_end(const ScdNativeFirmware *n) { return n->warm != 0U ? 0x10000U : SCD_NATIVE_WORK_CLEAR_END; }

/* The program returns to the firmware: the _reset slot, the boot-ROM entries $280 and $284, or the reset vector. The sub is held at once - nothing of the old program runs on - and the disc in
 * the drive is booted again from the beginning (ADR 0368; the firmware has no control panel of its own to return to). */
/* A default register word of this program's profile: register 3, where the window table lies, differs between the firmwares (ADR 0371). */
static uint32_t scd_native_vdp_default(const ScdNativeCtx *x, uint32_t word) {
  return (word & 0xFF00U) == 0x8300U ? 0x8300U | x->m->native_profile->vdp_register3 : word;
}

static int scd_native_main_restart(ScdNativeCtx *x) {
  ScdNativeFirmware *n = &x->m->native;
  ScdCpu *c = scd_nc(x);
  uint64_t steps[2];
  c->sr = UINT16_C(0x2700);
  c->a[7] = SCD_NATIVE_MAIN_STACK_TOP;
  if (wr(x, 0xA12001U, 1U, 0x02U) != 0 || wr(x, 0xA12006U, 2U, 0xFFFFU) != 0) return 1;
  memcpy(steps, n->steps, sizeof steps);
  memset(n, 0, sizeof *n);
  memcpy(n->steps, steps, sizeof steps);
  n->active = 1U;
  n->warm = 1U;
  c->pc = scd_native_entry_of(SCD_NSVC_M_RESET);
  return done(x);
}

static int scd_native_main_reset(ScdNativeCtx *x) {
  ScdNativeFirmware *n = &x->m->native;
  ScdCpu *c = scd_nc(x);
  uint32_t v = 0U, i;
  switch (n->main_phase) {
  case SCD_NMB_CLEAR:
    if (n->main_index == 0U) {
      c->sr = UINT16_C(0x2700);
      c->a[7] = SCD_NATIVE_MAIN_STACK_TOP;
    }
    for (i = 0; i < SCD_NATIVE_COPY_CHUNK && n->main_index < scd_native_clear_end(n); i += 4U, n->main_index += 4U)
      if (wr(x, SCD_NATIVE_MAIN_IP_BASE + n->main_index, 4U, 0U) != 0) return 1;
    if (n->main_index >= scd_native_clear_end(n)) n->main_phase = SCD_NMB_SLOTS;
    return done(x);
  case SCD_NMB_SLOTS:
    for (i = 0; i < SCD_NATIVE_MAIN_SLOT_COUNT; ++i) {
      if (wr(x, SCD_NATIVE_MAIN_SLOT_PAGE + 6U * i, 2U, 0x4EF9U) != 0) return 1;
      if (wr(x, SCD_NATIVE_MAIN_SLOT_PAGE + 6U * i + 2U, 4U, scd_native_entry_of(scd_native_main_slot_default(i))) != 0) return 1;
    }
    for (i = 0; i < 2U; ++i) /* both controller ports as the library leaves them: TH an output, high (ADR 0426) */
      if (wr(x, 0xA10003U + 2U * i, 1U, 0x40U) != 0 || wr(x, 0xA10009U + 2U * i, 1U, 0x40U) != 0) return 1;
    n->main_phase = SCD_NMB_Z80_REQUEST;
    return done(x);
  case SCD_NMB_Z80_REQUEST: /* the Z80 is left out of reset running an idle program (DI; HALT) with its bus released (ADR 0366 section 2.7) */
    if (wr(x, 0xA11100U, 2U, 0x0100U) != 0 || wr(x, 0xA11200U, 2U, 0x0100U) != 0) return 1;
    n->main_phase = SCD_NMB_Z80_GRANTED;
    return done(x);
  case SCD_NMB_Z80_GRANTED:
    if (rd(x, 0xA11100U, 2U, &v) != 0) return 1;
    if ((v & 0x0100U) != 0U) return wait(x);
    n->main_phase = SCD_NMB_Z80_LOAD;
    return done(x);
  case SCD_NMB_Z80_LOAD:
    if (wr(x, 0xA00000U, 1U, SCD_NATIVE_Z80_IDLE0) != 0 || wr(x, 0xA00001U, 1U, SCD_NATIVE_Z80_IDLE1) != 0 || wr(x, 0xA11200U, 2U, 0x0000U) != 0 ||
        wr(x, 0xA11200U, 2U, 0x0100U) != 0 || wr(x, 0xA11100U, 2U, 0x0000U) != 0)
      return 1;
    n->main_phase = SCD_NMB_VDP;
    return done(x);
  case SCD_NMB_VDP:
    for (i = 0; i < 19U; ++i) {
      const uint32_t word = i == 1U && n->warm != 0U ? 0x8124U : scd_native_vdp_default(x, scd_native_vdp_defaults[i]); /* a restart clears video memory with the display off */
      if (wr(x, 0xC00004U, 2U, word) != 0 || wr(x, SCD_NATIVE_MAIN_VDP_CACHE + 2U * ((word >> 8) & 0x1FU), 2U, word) != 0) return 1;
    }
    if (wr(x, SCD_NATIVE_MAIN_PLANE_WIDTH, 2U, 0x0080U) != 0) return 1;
    n->main_phase = n->warm != 0U ? SCD_NMB_VIDEO : SCD_NMB_SUB_HOLD;
    n->main_index = 0U;
    return done(x);
  case SCD_NMB_VIDEO: /* a restart: video memory, colours and the PSG as after power-on */
    if (n->main_index == 0U) {
      static const uint8_t silence[4] = {0x9FU, 0xBFU, 0xDFU, 0xFFU};
      for (i = 0; i < 4U; ++i)
        if (wr(x, 0xC00011U, 1U, silence[i]) != 0) return 1;
      if (wr(x, 0xC00004U, 4U, UINT32_C(0xC0000000)) != 0) return 1;
      for (i = 0; i < 64U; ++i)
        if (wr(x, 0xC00000U, 2U, 0U) != 0) return 1;
      if (wr(x, 0xC00004U, 4U, UINT32_C(0x40000010)) != 0) return 1;
      for (i = 0; i < 40U; ++i)
        if (wr(x, 0xC00000U, 2U, 0U) != 0) return 1;
    }
    if (wr(x, 0xC00004U, 4U, (((n->main_index & 0x3FFFU) | 0x4000U) << 16) | (n->main_index >> 14)) != 0) return 1;
    for (i = 0; i < SCD_NATIVE_COPY_CHUNK; i += 2U)
      if (wr(x, 0xC00000U, 2U, 0U) != 0) return 1;
    n->main_index += SCD_NATIVE_COPY_CHUNK;
    if (n->main_index >= 0x10000U) {
      if (wr(x, 0xC00004U, 2U, scd_native_vdp_defaults[1]) != 0 || wr(x, SCD_NATIVE_MAIN_VDP_CACHE + 2U, 2U, scd_native_vdp_defaults[1]) != 0) return 1;
      n->main_phase = SCD_NMB_SUB_HOLD;
    }
    return done(x);
  case SCD_NMB_SUB_HOLD: /* the sub held in reset with its bus requested; PRG RAM bank 0 in the window; no write protection */
    if (wr(x, 0xA12001U, 1U, 0x02U) != 0 || wr(x, 0xA12002U, 1U, 0x00U) != 0 || wr(x, 0xA12003U, 1U, 0x00U) != 0) return 1;
    n->main_phase = SCD_NMB_SUB_PAGE;
    n->main_index = 0U;
    return done(x);
  case SCD_NMB_SUB_PAGE: {
    uint8_t page[SCD_NATIVE_SUB_PAGE_BYTES]; /* rebuilt per step from constants: no state shared between machines */
    scd_native_sub_page(page);
    for (i = 0; i < SCD_NATIVE_COPY_CHUNK; i += 2U) {
      if (n->main_index == SCD_NATIVE_SUB_PAGE_LOW) n->main_index = SCD_NATIVE_SUB_CDSTAT;
      if (n->main_index >= SCD_NATIVE_SUB_PAGE_BYTES) break;
      if (wr(x, 0x020000U + n->main_index, 2U, ((uint32_t)page[n->main_index] << 8) | page[n->main_index + 1U]) != 0) return 1;
      n->main_index += 2U;
    }
    if (n->main_index >= SCD_NATIVE_SUB_PAGE_BYTES) n->main_phase = SCD_NMB_SUB_RELEASE;
    return done(x);
  }
  case SCD_NMB_SUB_RELEASE: /* clear the communication words, give 2M Word RAM to the sub (DMNA), release it (SRES = 1, SBRQ = 0) */
    for (i = 0; i < 8U; ++i)
      if (wr(x, 0xA12010U + 2U * i, 2U, 0U) != 0) return 1;
    if (wr(x, 0xA1200EU, 1U, 0x80U) != 0 || wr(x, 0xA12003U, 1U, 0x02U) != 0) return 1; /* main's flag byte reads $80 from the SP's init on, as observed (ADR 0370 section 7) */
    /* the write protection of the originals: the sub's vectors, the firmware's marker block and everything below $5400 (ADR 0370 section 7). Main's window writes, which placed the page, are not covered
     * by it; nothing the sub firmware writes lies below $5E80 */
    if (wr(x, 0xA12002U, 1U, SCD_NATIVE_PRG_WRITE_PROTECT) != 0) return 1;
    n->main_phase = SCD_NMB_RESULT; /* before the release: the sub epoch check may stop the machine inside this write */
    if (wr(x, 0xA12001U, 1U, 0x01U) != 0) return 1;
    return done(x);
  case SCD_NMB_RESULT: /* the sub's boot result (COMSTAT0), acknowledged on COMCMD0 */
    if (rd(x, 0xA12020U, 2U, &v) != 0) return 1;
    if (v == 0U) return wait(x);
    n->main_result = v;
    if (wr(x, 0xA12010U, 2U, 0xA5A5U) != 0) return 1;
    n->main_phase = SCD_NMB_ACK;
    return done(x);
  case SCD_NMB_ACK:
    if (rd(x, 0xA12020U, 2U, &v) != 0) return 1;
    if (v != 0U) return wait(x);
    if (n->main_result != SCD_NATIVE_BOOT_OK) return fault(x, SCD_NATIVE_FAULT_BOOT, 0U, 0U, n->main_result);
    n->main_phase = SCD_NMB_WORD_RAM;
    return done(x);
  case SCD_NMB_WORD_RAM: /* RET: the sub returned 2M Word RAM (the IP area is there) */
    if (rd(x, 0xA12003U, 1U, &v) != 0) return 1;
    if ((v & 0x01U) == 0U) return wait(x);
    n->main_phase = SCD_NMB_COPY_IP;
    n->main_index = 0U;
    return done(x);
  case SCD_NMB_COPY_IP: { /* as observed on an original firmware (ADR 0370): the first $600 bytes always come from disc offset $200; unless the IP descriptor is exactly {$200, $600}, $7A00 bytes
                           * follow from the sector of its address, whatever its size says */
    uint32_t address = 0U, size = 0U, from;
    if (rd(x, 0x200030U, 4U, &address) != 0 || rd(x, 0x200034U, 4U, &size) != 0) return 1;
    for (i = 0; i < SCD_NATIVE_COPY_CHUNK && n->main_index < 0x8000U; i += 4U, n->main_index += 4U) {
      if (n->main_index == 0x600U && address == 0x200U && size == 0x600U) {
        n->main_index = 0x8000U;
        break;
      }
      from = n->main_index < 0x600U ? 0x200U + n->main_index : (address & ~UINT32_C(0x7FF)) + n->main_index - 0x600U;
      if (rd(x, 0x200000U + from, 4U, &v) != 0 || wr(x, SCD_NATIVE_MAIN_IP_BASE + n->main_index, 4U, v) != 0) return 1;
    }
    if (n->main_index >= 0x8000U) { /* the IP is out of 2M Word RAM: the sub may now switch to 1M */
      if (wr(x, 0xA12010U, 2U, SCD_NATIVE_BOOT_IP_COPIED) != 0) return 1;
      n->main_phase = SCD_NMB_BANK;
      n->main_index = 0U;
    }
    return done(x);
  }
  case SCD_NMB_BANK: /* as observed on the originals (ADR 0370 section 1): the program starts in 1M mode with RET = 1, main's bank holding the IP image at $200000 */
    if (rd(x, 0xA12003U, 1U, &v) != 0) return 1;
    if ((v & 0x04U) == 0U) return wait(x);
    for (i = 0; i < SCD_NATIVE_COPY_CHUNK && n->main_index < 0x8000U; i += 4U, n->main_index += 4U)
      if (rd(x, SCD_NATIVE_MAIN_IP_BASE + n->main_index, 4U, &v) != 0 || wr(x, 0x200000U + n->main_index, 4U, v) != 0) return 1;
    if (n->main_index >= 0x8000U) {
      if (wr(x, 0xA12010U, 2U, 0U) != 0) return 1;
      n->main_phase = SCD_NMB_ENTER;
    }
    return done(x);
  case SCD_NMB_ENTER: /* enter the IP with V-INT unmasked (ADR 0366 section 2.7) */
    c->a[7] = SCD_NATIVE_MAIN_IP_STACK; /* entered like a subroutine; an IP that returns restarts the firmware */
    if (wr(x, c->a[7], 4U, SCD_NATIVE_MAIN_LIBRARY + 4U) != 0 || wr(x, 0xA1200EU, 1U, 0x80U) != 0) return 1;
    c->d[0] = 0U;
    c->d[1] = 0U;
    c->sr = UINT16_C(0x2000);
    c->pc = SCD_NATIVE_MAIN_IP_BASE;
    n->main_phase = SCD_NMB_DONE;
    return done(x);
  default: return scd_native_main_restart(x); /* re-entered after the boot */
  }
}

/* ---- main boot-ROM library (slice 3, ADR 0366 section 2.11) ---------------------------------------------------------------- */

/* Entry addresses ($280 + 4n) of the implemented library entries; every other documented entry is the class-1 fault. */
enum {
  LIB_ENTRY = 0x280, LIB_RESET = 0x284, LIB_SET_HBLANK = 0x294, LIB_READ_JOYPAD = 0x298, LIB_DETECT_CONTROLLER = 0x29C, LIB_CLEAR_VRAM = 0x2A0, LIB_CLEAR_TABLES = 0x2A4,
  LIB_CLEAR_VSRAM = 0x2A8, LIB_LOAD_DEFAULT_VDP_REGS = 0x2AC, LIB_LOAD_VDP_REGS = 0x2B0, LIB_VDP_FILL = 0x2B4, LIB_VDP_FILL_CLEAR = 0x2B8,
  LIB_DMA_FILL_CLEAR = 0x2BC, LIB_LOAD_MAP = 0x2C4, LIB_LOAD_MAP_TEMPLATE = 0x2C8, LIB_PLANE_FILL = 0x2CC, LIB_DMA_XFER = 0x2D0,
  LIB_DMA_XFER_WORD_RAM = 0x2D4, LIB_DISP_ENABLE = 0x2D8, LIB_DISP_DISABLE = 0x2DC, LIB_LOAD_PAL = 0x2E0, LIB_LOAD_PAL_UPDATE = 0x2E4,
  LIB_COPY_PAL = 0x2E8, LIB_CLEAR_RAM = 0x2F8, LIB_VBLANK_WAIT = 0x304, LIB_VBLANK_WAIT_DEFAULT = 0x308, LIB_COPY_SPRLIST = 0x30C,
  LIB_SET_HBLANK_WORK_RAM = 0x314, LIB_DISABLE_HBLANK = 0x318, LIB_PRINT = 0x31C, LIB_LOAD_1BPP_TILES = 0x320, LIB_LOAD_STAMP_MAP = 0x334,
  LIB_PRNG_MOD = 0x338, LIB_PRNG = 0x33C, LIB_CLEAR_COMM = 0x340, LIB_TRIGGER_IFL2 = 0x360, LIB_SET_VBLANK = 0x368, LIB_LOAD_MAP_HORIZ = 0x36C,
  LIB_VBLANK_HANDLER = 0x290, LIB_DMA_FILL = 0x2C0, LIB_GFX_DECOMP = 0x2EC, LIB_GFX_DECOMP_RAM = 0x2F0, LIB_LOAD_FONT = 0x324, LIB_LOAD_FONT_DEFAULTS = 0x328,
  LIB_INPUT_REPEAT = 0x32C, LIB_MAP_DECOMP = 0x330, LIB_COMM_SYNC = 0x344, LIB_COMM_WAIT_BIT6 = 0x34C, LIB_DMA_COPY = 0x374, LIB_PAL_FADEOUT = 0x388, LIB_PAL_FADEIN = 0x38C,
  LIB_PROCESS_ENTITIES = 0x2F4, LIB_DISP_SPROBJ = 0x300, LIB_SET_COMCMD0 = 0x350, LIB_SET_COMCMD4 = 0x354, LIB_SET_COMCMD6 = 0x358, LIB_SET_COMCMD2 = 0x35C,
  LIB_LOAD_MAP_PARTIAL = 0x370, LIB_SET_FADEIN_PAL = 0x390, LIB_DMA_QUEUE = 0x394, LIB_TO_BCD_BYTE = 0x37C, LIB_TO_BCD = 0x380, LIB_BLANK_DISPLAY = 0x384,
  LIB_ADD_TIME_VALUES = 0x39C
};

#define LIB_VDP_DATA 0xC00000U
#define LIB_VDP_CTRL 0xC00004U
#define LIB_JOY_HOLD 0xFFFE20U           /* hold1, hit1, hold2, hit2 */
#define LIB_VINT_FLAGS 0xFFFE26U
#define LIB_UPDATE_FLAGS 0xFFFE29U       /* bit 0: copy the palette cache to CRAM */
#define LIB_PRNG_STATE 0xFFFE2AU
#define LIB_FONT_BASE 0xFFFE2CU
#define LIB_PLANE_WIDTH SCD_NATIVE_MAIN_PLANE_WIDTH /* nametable row stride in bytes */
#define LIB_PALETTE_CACHE 0xFFFB80U      /* 64 colour words */
#define LIB_SPRITE_CACHE 0xFFF900U       /* 80 sprite entries ($280 bytes) */
#define LIB_COMM_CACHE 0xFFFDDEU         /* main / sub COMFLAGS caches, then COMCMD0-7 */
#define LIB_MLEVEL6_TARGET 0xFFFD08U
#define LIB_MLEVEL4_TARGET 0xFFFD0EU
#define LIB_FRAME_TAG 0x4E4CU            /* second word of a progress frame */
#define LIB_STEP_WORDS 64U               /* VDP words (or longs / characters / list words, see each entry) one step writes: about seven lines while the display is on */

enum { LIB_MORE = 0, LIB_FINISHED = 1, LIB_SLEEP = 2, LIB_WAIT = 3 };
#define LIB_PROGRESS 7U                  /* progress longs of a call (a short frame keeps the first two) */
#define LIB_DECOMP_WORK 0xFFF700U        /* the documented $200-byte decompression work area: the Nemesis code table, 256 x {code length, run << 4 | nibble} */
#define LIB_JOY_REPEAT 0xFFFE24U         /* INPUT_REPEAT_DELAY counters of pads 1 and 2 */
#define LIB_JOY_FIRST_DELAY 20U          /* calls a held direction is passed over before it repeats, and between repeats */
#define LIB_JOY_NEXT_DELAY 5U
#define LIB_FADE_INDEX 0xFFFE46U         /* fade-in: CRAM byte offset, colours - 1, distance from the target, target colours */
#define LIB_FADE_DISTANCE 0x0EU          /* a 9-bit colour component has eight levels, two apart */
#define LIB_ENTITY_ROUTINES 0xFFFE34U    /* long pointer to the table of entity routines */
#define LIB_ENTITY_LIST 0xFFFE30U        /* where the next sprite goes, and at $FFFE39 its link */
#define LIB_ENTITY_LINK 0xFFFE39U
#define LIB_FAST_FLAG 0xFFFE28U          /* VBLANK_HANDLER skips the copies when it is not 0 */

static const uint16_t lib_default_vdp[15] = {0x8004, 0x8124, 0x9011, 0x8B00, 0x8C81, 0x8334, 0x8230, 0x8407, 0x855C, 0x8D2F, 0x8700, 0x8A00,
                                             0x8F02, 0x9100, 0x9200};

/* A malformed call (class 3) / a documented entry without an implementation (class 1): the typed stop; -1 for lib_work. */
static int lib_invalid(ScdNativeCtx *x, uint32_t entry, uint32_t detail) {
  (void)fault(x, SCD_NATIVE_FAULT_INVALID_REQUEST, entry, 0U, detail);
  return -1;
}

static int lib_unimplemented(ScdNativeCtx *x, uint32_t entry) {
  (void)fault(x, SCD_NATIVE_FAULT_UNIMPLEMENTED, entry, 0U, 0U);
  return -1;
}

static int lib_cache(ScdNativeCtx *x, uint32_t reg, uint32_t *value) { return rd(x, SCD_NATIVE_MAIN_VDP_CACHE + 2U * reg, 2U, value); }

/* $8rvv to the VDP control port and, for registers 0-18, to the register cache. */
static int lib_vdp_set(ScdNativeCtx *x, uint32_t word) {
  const uint32_t reg = (word >> 8) & 0x7FU;
  if (wr(x, LIB_VDP_CTRL, 2U, word) != 0) return 1;
  return reg <= 18U ? wr(x, SCD_NATIVE_MAIN_VDP_CACHE + 2U * reg, 2U, word) : 0;
}

/* Register `reg`'s cached value with `set` bits set and `clear` bits cleared, written to the VDP and the cache. */
static int lib_vdp_modify(ScdNativeCtx *x, uint32_t reg, uint32_t set, uint32_t clear) {
  uint32_t v = 0U;
  if (lib_cache(x, reg, &v) != 0) return 1;
  return lib_vdp_set(x, 0x8000U | (reg << 8) | (((v & 0xFFU) | set) & ~clear & 0xFFU));
}

/* A VDP access command (two words: CD1 CD0 A13-A0 / CD5-CD2 A15 A14) with its address moved by `offset` bytes (the address wraps at 64 KiB). */
static uint32_t lib_cmd_at(uint32_t cmd, uint32_t offset) {
  const uint32_t address = ((((cmd >> 16) & 0x3FFFU) | ((cmd & 3U) << 14)) + offset) & 0xFFFFU;
  return (cmd & UINT32_C(0xC000FFFC)) | ((address & 0x3FFFU) << 16) | (address >> 14);
}

static uint32_t lib_vram_write(uint32_t address) { return lib_cmd_at(UINT32_C(0x40000000), address); }

/* The auto-increment a sequence of data-port words advances by: the cached register 15, also written to the VDP, so the address a step computes and the one the
 * VDP advances to agree even when the program wrote register 15 without the cache (which the library's contract does not allow). */
static int lib_increment(ScdNativeCtx *x, uint32_t *inc) {
  uint32_t v = 0U;
  if (lib_cache(x, 15U, &v) != 0) return 1;
  *inc = v & 0xFFU;
  return wr(x, LIB_VDP_CTRL, 2U, 0x8F00U | *inc);
}

/* VRAM fills and copies leave register 15 at 2 whatever the caller had; the Word RAM transfers work at 2 and restore the cached value; everything else uses the caller's (observed, ADR 0370). */
static int lib_word_steps(ScdNativeCtx *x) { return wr(x, LIB_VDP_CTRL, 2U, 0x8F02U); }

static int lib_vram_byte(ScdNativeCtx *x, uint32_t address, uint32_t value) { /* one byte through the word-wide data port */
  uint32_t v = 0U;
  const uint32_t at = address & 0xFFFEU;
  if (wr(x, LIB_VDP_CTRL, 4U, lib_cmd_at(0U, at)) != 0 || rd(x, LIB_VDP_DATA, 2U, &v) != 0) return 1;
  v = (address & 1U) != 0U ? (v & 0xFF00U) | value : (v & 0x00FFU) | (value << 8);
  return wr(x, LIB_VDP_CTRL, 4U, lib_vram_write(at)) != 0 || wr(x, LIB_VDP_DATA, 2U, v) != 0;
}

/* A VRAM fill by the VDP: `bytes` at auto-increment 1 after the word at the command's address. The first call starts it (p = 0), the following ones wait for its end. The VDP stores byte A of a fill
 * at A ^ 1; our device stores it at A, which differs only for the last byte of an even length - that one is written here. */
static int lib_vram_fill(ScdNativeCtx *x, uint32_t *p, uint32_t cmd, uint32_t bytes, uint32_t value) {
  uint32_t r1 = 0U, v = 0U;
  const int tail = bytes != 0U && (bytes & 1U) == 0U;
  if (tail) bytes -= 1U;
  if (*p == 0U) {
    if (lib_cache(x, 1U, &r1) != 0 || wr(x, LIB_VDP_CTRL, 2U, 0x8100U | ((r1 | 0x10U) & 0xFFU)) != 0 || wr(x, LIB_VDP_CTRL, 2U, 0x8F01U) != 0 || wr(x, LIB_VDP_CTRL, 2U, 0x9300U | (bytes & 0xFFU)) != 0 ||
        wr(x, LIB_VDP_CTRL, 2U, 0x9400U | ((bytes >> 8) & 0xFFU)) != 0 || wr(x, LIB_VDP_CTRL, 2U, 0x9780U) != 0 || wr(x, LIB_VDP_CTRL, 4U, cmd | 0x80U) != 0 ||
        wr(x, LIB_VDP_DATA, 2U, (value & 0xFFU) * 0x0101U) != 0)
      return -1;
    *p = 1U;
    return LIB_WAIT;
  }
  if (rd(x, LIB_VDP_CTRL, 2U, &v) != 0) return -1;
  if ((v & 0x0002U) != 0U) return LIB_WAIT;
  *p = 0U;
  if (lib_word_steps(x) != 0 || lib_cache(x, 1U, &r1) != 0 || wr(x, LIB_VDP_CTRL, 2U, 0x8100U | (r1 & 0xFFU)) != 0) return -1;
  if (tail && lib_vram_byte(x, ((((cmd >> 16) & 0x3FFFU) | ((cmd & 3U) << 14)) + bytes + 2U) & 0xFFFFU, value & 0xFFU) != 0) return -1;
  return LIB_FINISHED;
}

/* DMA_COPY: D2.w bytes (0: 65536) from VRAM D1.w to the command's address, as the VDP's copy does it: byte by byte upwards, byte A of either side at A ^ 1. Done through the data port (our device
 * has no VRAM copy); p = bytes done. */
static int lib_vram_copy(ScdNativeCtx *x, uint32_t *p) {
  const ScdCpu *c = scd_nc(x);
  const uint32_t total = ((c->d[2] - 1U) & 0xFFFFU) + 1U, to = ((c->d[0] >> 16) & 0x3FFFU) | ((c->d[0] & 3U) << 14);
  uint32_t v = 0U, n;
  if (lib_word_steps(x) != 0) return -1;
  for (n = 0; n < 128U && *p < total; ++n) {
    const uint32_t s = (c->d[1] + *p) & 0xFFFFU, d = (to + *p) & 0xFFFFU;
    if (wr(x, LIB_VDP_CTRL, 4U, lib_cmd_at(0U, s & 0xFFFEU)) != 0 || rd(x, LIB_VDP_DATA, 2U, &v) != 0) return -1;
    if (((s | d) & 1U) == 0U && total - *p >= 2U) { /* both bytes of a word */
      if (wr(x, LIB_VDP_CTRL, 4U, lib_vram_write(d)) != 0 || wr(x, LIB_VDP_DATA, 2U, v) != 0) return -1;
      *p += 2U;
    } else {
      if (lib_vram_byte(x, d ^ 1U, ((s ^ 1U) & 1U) != 0U ? v & 0xFFU : v >> 8) != 0) return -1;
      *p += 1U;
    }
  }
  return *p >= total ? LIB_FINISHED : LIB_MORE;
}

/* 68000 -> VDP DMA of `words` words from `source` to the destination of `cmd` (CD5 added): register 1's DMA enable from the cache for the
 * transfer (restored afterwards: the cache is left as it was), length and source registers 19-23. The processor waits for the transfer like
 * the instruction that starts it (the device's DMA timing, ADR 0366 2.3). */
static int lib_dma(ScdNativeCtx *x, uint32_t cmd, uint32_t source, uint32_t words) {
  uint32_t r1 = 0U;
  if (words == 0U) return 0;
  if (lib_cache(x, 1U, &r1) != 0) return 1;
  if (lib_vdp_set(x, 0x8100U | ((r1 | 0x10U) & 0xFFU)) != 0 || lib_vdp_set(x, 0x9300U | (words & 0xFFU)) != 0 ||
      lib_vdp_set(x, 0x9400U | ((words >> 8) & 0xFFU)) != 0 || lib_vdp_set(x, 0x9500U | ((source >> 1) & 0xFFU)) != 0 ||
      lib_vdp_set(x, 0x9600U | ((source >> 9) & 0xFFU)) != 0 || lib_vdp_set(x, 0x9700U | ((source >> 17) & 0x7FU)) != 0)
    return 1;
  if (wr(x, LIB_VDP_CTRL, 4U, cmd | 0x80U) != 0) return 1;
  return lib_vdp_set(x, 0x8100U | (r1 & 0xFFU));
}

/* DMA_XFER_WORD_RAM and every DMA_QUEUE entry: a Word RAM source arrives one word late, so the transfer starts at source + 2 and the first two words then go through the data port. */
static int lib_dma_word_ram(ScdNativeCtx *x, uint32_t cmd, uint32_t source, uint32_t words) {
  uint32_t v = 0U;
  if (words == 0U) return 0;
  return lib_word_steps(x) != 0 || (words > 1U && lib_dma(x, cmd, source + 2U, words) != 0) || rd(x, source, 4U, &v) != 0 || wr(x, LIB_VDP_CTRL, 4U, cmd) != 0 || wr(x, LIB_VDP_DATA, 4U, v) != 0 ||
         lib_increment(x, &v) != 0;
}

/* One data-port word sequence: words first..first+count-1 of a run that starts at `cmd`, addressed afresh (an interrupt handler between two
 * steps may have used the VDP). */
static int lib_fill_run(ScdNativeCtx *x, uint32_t cmd, uint32_t inc, uint32_t first, uint32_t count, uint32_t value) {
  uint32_t i;
  if (count == 0U) return 0;
  if (wr(x, LIB_VDP_CTRL, 4U, lib_cmd_at(cmd, first * inc)) != 0) return 1;
  for (i = 0; i < count; ++i)
    if (wr(x, LIB_VDP_DATA, 2U, value) != 0) return 1;
  return 0;
}

/* The tilemap word of cell (row, col) of the rectangle entries (k = row-major cell index). */
static int lib_cell(ScdNativeCtx *x, uint32_t entry, uint32_t k, uint32_t row, uint32_t col, uint32_t *value) {
  const ScdCpu *c = scd_nc(x);
  uint32_t v = 0U;
  switch (entry) {
  case LIB_LOAD_MAP: if (rd(x, c->a[1] + 2U * k, 2U, &v) != 0) return 1; *value = v; return 0;
  case LIB_LOAD_MAP_PARTIAL: /* the source rows are D3.w bytes apart */
    if (rd(x, c->a[1] + row * (c->d[3] & 0xFFFFU) + 2U * col, 2U, &v) != 0) return 1;
    *value = v;
    return 0;
  case LIB_LOAD_MAP_TEMPLATE: if (rd(x, c->a[1] + k, 1U, &v) != 0) return 1; *value = (c->d[3] & 0xFF00U) | v; return 0;
  case LIB_PLANE_FILL: *value = c->d[3] & 0xFFFFU; return 0;
  case LIB_LOAD_MAP_HORIZ: *value = (c->d[3] + k) & 0xFFFFU; return 0;
  default: /* LIB_LOAD_STAMP_MAP: indices increase down each column */
    *value = (c->d[3] + col * ((c->d[2] & 0xFFFFU) + 1U) + row) & 0xFFFFU;
    return 0;
  }
}

/* The rectangle entries: cells in row-major order from progress cell *p, at most LIB_STEP_WORDS per step; each row starts at the top-left
 * command's address plus row x the plane width cache (bytes), cells within a row follow at the auto-increment. */
static int lib_rect(ScdNativeCtx *x, uint32_t entry, uint32_t *p) {
  ScdCpu *c = scd_nc(x);
  const uint32_t width = (c->d[1] & 0xFFFFU) + 1U, height = (c->d[2] & 0xFFFFU) + 1U; /* both are counts less one */
  const uint64_t cells = (uint64_t)width * height;
  const uint32_t total = (uint32_t)cells;
  uint32_t pitch = 0U, inc = 0U, n = 0U;
  if (cells > 0xFFFFFFFFU) return lib_invalid(x, entry, c->d[1] & 0xFFFFU);
  if (rd(x, LIB_PLANE_WIDTH, 2U, &pitch) != 0 || lib_increment(x, &inc) != 0) return -1;
  while (*p < total && n < LIB_STEP_WORDS) {
    const uint32_t row = *p / width, col = *p % width;
    uint32_t value = 0U;
    if (col == 0U || n == 0U)
      if (wr(x, LIB_VDP_CTRL, 4U, lib_cmd_at(c->d[0], row * pitch + col * inc)) != 0) return -1;
    if (lib_cell(x, entry, *p, row, col, &value) != 0 || wr(x, LIB_VDP_DATA, 2U, value) != 0) return -1;
    *p += 1U;
    n += 1U;
  }
  if (*p < total) return LIB_MORE;
  /* What the loop leaves: the command of the row after the last, the counter run out, A1 behind the data. */
  if (entry == LIB_LOAD_MAP) c->a[1] += 2U * total;
  if (entry == LIB_LOAD_MAP_TEMPLATE) c->a[1] += total;
  if (entry == LIB_LOAD_MAP_PARTIAL) c->a[1] += height * (c->d[3] & 0xFFFFU);
  c->d[0] = lib_cmd_at(c->d[0], height * pitch);
  c->d[2] |= 0xFFFFU;
  return LIB_FINISHED;
}

/* One controller port by the TH protocol (TH an output, read with TH high then low, left high): TH falls once. The latch is written before the direction, so making TH an output is no fall of its own. */
static int lib_port(ScdNativeCtx *x, uint32_t data, uint32_t *th1, uint32_t *th0) {
  if (wr(x, data, 1U, 0x40U) != 0 || wr(x, data + 6U, 1U, 0x40U) != 0 || rd(x, data, 1U, th1) != 0 || wr(x, data, 1U, 0x00U) != 0 ||
      rd(x, data, 1U, th0) != 0 || wr(x, data, 1U, 0x40U) != 0)
    return 1;
  return 0;
}

static uint32_t lib_sign16(uint32_t v) { return (v & 0x8000U) != 0U ? v | UINT32_C(0xFFFF0000) : v & 0xFFFFU; }

/* The generator over $FFFE2A, as observed (ADR 0370): s x $3619 + $5D35 modulo 2^16. `*next` is the long the original returns: the signed product with the sum in its low word. */
static int lib_prng(ScdNativeCtx *x, uint32_t *next) {
  uint32_t v = 0U, product;
  if (rd(x, LIB_PRNG_STATE, 2U, &v) != 0) return 1;
  product = lib_sign16(v) * 0x3619U;
  *next = (product & UINT32_C(0xFFFF0000)) | ((product + 0x5D35U) & 0xFFFFU);
  return wr(x, LIB_PRNG_STATE, 2U, *next & 0xFFFFU);
}

/* Two digits as the original's division makes them: tens above 15 lose their high bits. */
static uint32_t lib_bcd(uint32_t v) { return (((v / 10U) << 4) & 0xF0U) | (v % 10U); }
static int lib_bcd_word(uint32_t v) { return (v & 0xFU) < 10U && (v & 0xF0U) < 0xA0U && (v & 0xF00U) < 0xA00U && (v & 0xF000U) < 0xA000U; }
static uint32_t lib_from_bcd(uint32_t v) { return ((v >> 4) & 0xFU) * 10U + (v & 0xFU); }

/* `count` (1-16) bits at bit position `at` of the stream that starts at `base`, first bit highest. */
static int lib_bits(ScdNativeCtx *x, uint32_t base, uint32_t at, uint32_t count, uint32_t *value) {
  uint32_t v = 0U, b = 0U, i;
  for (i = 0; i < 3U; ++i) {
    if (i == 0U || (at & 7U) + count > 8U * i) {
      if (rd(x, base + at / 8U + i, 1U, &b) != 0) return 1;
    } else {
      b = 0U;
    }
    v = (v << 8) | b;
  }
  *value = (v >> (24U - (at & 7U) - count)) & ((1U << count) - 1U);
  return 0;
}

/* GFX_DECOMP / GFX_DECOMP_RAM (ADR 0369): the community-documented Nemesis format. The first step reads the header and spreads the code table over the documented work area; every
 * later step writes at most LIB_STEP_WORDS / 2 rows of eight pixels to the data port (the caller has addressed the VDP) or to A2. p: 0 bit position, 1 rows written, 2 the row being gathered, 3 its nibbles, 4 the row
 * before (XOR mode), 5 pixels left of the current run << 4 | their value, 6 offset of the bit stream. */
static int lib_nemesis(ScdNativeCtx *x, uint32_t entry, uint32_t p[LIB_PROGRESS]) {
  const uint32_t data = scd_nc(x)->a[1], out = scd_nc(x)->a[2];
  uint32_t header = 0U, v = 0U, i, rows, written = 0U;
  if (rd(x, data, 1U, &header) != 0 || rd(x, data + 1U, 1U, &v) != 0) return -1;
  header = (header << 8) | v;
  rows = (header & 0x7FFFU) * 8U;
  if (p[6] == 0U) {
    uint8_t table[512];
    uint32_t at = 2U, nibble = 0U;
    memset(table, 0, sizeof table);
    for (;;) {
      uint32_t code = 0U, length;
      if (at > 0x400U) return lib_invalid(x, entry, at); /* longer than any code table: no end mark */
      if (rd(x, data + at, 1U, &v) != 0) return -1;
      at += 1U;
      if (v == 0xFFU) break;
      if ((v & 0x80U) != 0U) {
        nibble = v & 0x0FU;
        continue;
      }
      if (rd(x, data + at, 1U, &code) != 0) return -1;
      at += 1U;
      length = v & 0x0FU;
      if (length == 0U || length > 8U || code >= (1U << length) || at > 0x400U) return lib_invalid(x, entry, at);
      for (i = code << (8U - length); i < (code + 1U) << (8U - length); ++i) {
        table[2U * i] = (uint8_t)length;
        table[2U * i + 1U] = (uint8_t)((v & 0x70U) | nibble);
      }
    }
    for (i = 0; i < sizeof table; i += 2U)
      if (wr(x, LIB_DECOMP_WORK + i, 2U, ((uint32_t)table[i] << 8) | table[i + 1U]) != 0) return -1;
    p[6] = at;
    return rows == 0U ? LIB_FINISHED : LIB_MORE;
  }
  while (p[1] < rows && written < LIB_STEP_WORDS / 2U) {
    uint32_t run = p[5] >> 4, value = p[5] & 0x0FU;
    if (run == 0U) {
      uint32_t peek = 0U, e = 0U;
      if (lib_bits(x, data + p[6], p[0], 8U, &peek) != 0) return -1;
      if (peek >= 0xFCU) { /* 111111: seven literal bits follow, run and value */
        if (lib_bits(x, data + p[6], p[0] + 6U, 7U, &v) != 0) return -1;
        p[0] += 13U;
        run = (v >> 4) + 1U;
        value = v & 0x0FU;
      } else {
        if (rd(x, LIB_DECOMP_WORK + 2U * peek, 2U, &e) != 0) return -1;
        if ((e >> 8) == 0U) return lib_invalid(x, entry, p[0]); /* no code starts like this */
        p[0] += e >> 8;
        run = ((e >> 4) & 7U) + 1U;
        value = e & 0x0FU;
      }
    }
    p[2] = (p[2] << 4) | value;
    p[3] += 1U;
    run -= 1U;
    p[5] = (run << 4) | value;
    if (p[3] == 8U) {
      const uint32_t row = (header & 0x8000U) != 0U ? p[2] ^ p[4] : p[2];
      if (entry == LIB_GFX_DECOMP ? wr(x, LIB_VDP_DATA, 4U, row) != 0 : wr(x, out + 4U * p[1], 4U, row) != 0) return -1;
      p[4] = row;
      p[2] = p[3] = 0U;
      p[1] += 1U;
      written += 1U;
    }
  }
  return p[1] >= rows ? LIB_FINISHED : LIB_MORE;
}

/* MAP_DECOMP (ADR 0369): the community-documented Enigma format, words to A2, D0.W added to every word as the public decoders do. p: 0 bit position, 1 words written, 2 the incrementing value,
 * 3 copies left << 8 | their kind, 4 the inline value. */
static int lib_enigma(ScdNativeCtx *x, uint32_t entry, uint32_t p[LIB_PROGRESS]) {
  enum { INCREMENT = 0, COMMON, SAME, UP, DOWN, EACH };
  const uint32_t data = scd_nc(x)->a[1], out = scd_nc(x)->a[2], base = scd_nc(x)->d[0] & 0xFFFFU;
  uint32_t width = 0U, mask = 0U, common = 0U, v = 0U, i, written = 0U;
  if (rd(x, data, 1U, &width) != 0 || rd(x, data + 1U, 1U, &mask) != 0 || rd(x, data + 4U, 1U, &common) != 0 || rd(x, data + 5U, 1U, &v) != 0) return -1;
  common = (common << 8) | v;
  if (width == 0U || width > 15U) return lib_invalid(x, entry, (width << 8) | mask);
  if (p[0] == 0U) {
    uint32_t hi = 0U;
    if (rd(x, data + 2U, 1U, &hi) != 0 || rd(x, data + 3U, 1U, &v) != 0) return -1;
    p[2] = (hi << 8) | v;
  }
  while (written < LIB_STEP_WORDS) {
    uint32_t left = p[3] >> 8, kind = p[3] & 0xFFU, word;
    if (left == 0U) {
      uint32_t first = 0U, n = 0U;
      if (lib_bits(x, data + 6U, p[0], 2U, &first) != 0) return -1;
      if (first < 2U) {
        if (lib_bits(x, data + 6U, p[0] + 2U, 4U, &n) != 0) return -1;
        p[0] += 6U;
        kind = first == 0U ? INCREMENT : COMMON;
      } else {
        if (lib_bits(x, data + 6U, p[0], 3U, &first) != 0 || lib_bits(x, data + 6U, p[0] + 3U, 4U, &n) != 0) return -1;
        p[0] += 7U;
        kind = SAME + (first - 4U);
        if (kind == EACH && n == 0x0FU) { /* the end: A1 behind the data (even), A2 behind the map */
          scd_nc(x)->a[1] = data + 6U + 2U * ((p[0] + 15U) / 16U);
          scd_nc(x)->a[2] = out + 2U * p[1];
          return LIB_FINISHED;
        }
      }
      left = n + 1U;
    }
    if (kind == EACH || ((kind == SAME || kind == UP || kind == DOWN) && (p[3] >> 8) == 0U)) { /* an inline value: a vertical-flip bit if mask bit 1 is set, a horizontal-flip bit if bit 0 is, then the tile number; the flags are set in the base value D0.W and the number is added */
      uint32_t flags = 0U;
      for (i = 2U; i-- > 0U;)
        if ((mask & (1U << i)) != 0U) {
          if (lib_bits(x, data + 6U, p[0], 1U, &v) != 0) return -1;
          p[0] += 1U;
          flags += v << (11U + i);
        }
      if (lib_bits(x, data + 6U, p[0], width, &v) != 0) return -1;
      p[0] += width;
      p[4] = ((base | flags) + v - base) & 0xFFFFU;
    }
    word = kind == INCREMENT ? p[2] : kind == COMMON ? common : p[4];
    if (kind == INCREMENT) p[2] = (p[2] + 1U) & 0xFFFFU;
    if (kind == UP) p[4] = (p[4] + 1U) & 0xFFFFU;
    if (kind == DOWN) p[4] = (p[4] - 1U) & 0xFFFFU;
    if (p[1] >= 0x8000U) return lib_invalid(x, entry, p[1]); /* 64 KiB without an end mark */
    if (wr(x, out + 2U * p[1], 2U, (word + base) & 0xFFFFU) != 0) return -1;
    p[1] += 1U;
    written += 1U;
    left -= 1U;
    p[3] = (left << 8) | kind;
  }
  return LIB_MORE;
}

/* One 1-bit-per-pixel row as eight 4-bit pixels: byte v of the colour map (from the left) is the two pixels of a bit pair of value v. */
static uint32_t lib_expand_row(uint32_t map, uint32_t bits) {
  uint32_t row = 0U, k;
  for (k = 0; k < 4U; ++k) row = (row << 8) | ((map >> (24U - 8U * ((bits >> (6U - 2U * k)) & 3U))) & 0xFFU);
  return row;
}

/* Each component of a colour (bits 11-9, 7-5, 3-1) less `distance` (two per level), not below 0. */
static uint32_t lib_darker(uint32_t colour, uint32_t distance) {
  uint32_t shift, out = 0U;
  for (shift = 0U; shift <= 8U; shift += 4U) {
    const uint32_t v = (colour >> shift) & 0x0EU;
    out |= (v > distance ? v - distance : 0U) << shift;
  }
  return out;
}

/* DISP_SPROBJ for the entity at A0: the next sprite goes to *list with link *link; both advance per sprite. An entity: word state, byte flags (bit 7 mirrored, bit 1 hidden), byte user, long layout,
 * long x, y, speed x, speed y (16.16), byte attribute bits, byte result. A layout: byte sprites - 1, byte result, then {byte y, byte size, word attribute, byte x, byte mirrored x}. (ADR 0370) */
static int lib_sprites(ScdNativeCtx *x, uint32_t entity, uint32_t *list, uint32_t *link) {
  uint32_t flags = 0U, layout = 0U, px = 0U, py = 0U, count = 0U, v = 0U, add = 0U, i;
  if (rd(x, entity + 2U, 1U, &flags) != 0) return 1;
  if ((flags & 2U) != 0U) return 0;
  if (rd(x, entity + 4U, 4U, &layout) != 0 || rd(x, entity + 8U, 2U, &px) != 0 || rd(x, entity + 12U, 2U, &py) != 0 || rd(x, entity + 24U, 1U, &add) != 0 || rd(x, layout, 1U, &count) != 0 ||
      rd(x, layout + 1U, 1U, &v) != 0 || wr(x, entity + 25U, 1U, (v + ((flags & 0x80U) != 0U ? 1U : 0U)) & 0xFFU) != 0)
    return 1;
  for (i = 0; i <= count; ++i) {
    const uint32_t at = layout + 2U + 6U * i;
    uint32_t dy = 0U, size = 0U, attribute = 0U, dx = 0U, sy, sx;
    if (rd(x, at, 1U, &dy) != 0 || rd(x, at + 1U, 1U, &size) != 0 || rd(x, at + 2U, 2U, &attribute) != 0 || rd(x, at + ((flags & 0x80U) != 0U ? 5U : 4U), 1U, &dx) != 0) return 1;
    sy = (py + dy + ((dy & 0x80U) != 0U ? 0xFF00U : 0U)) & 0xFFFFU;
    sx = (px + dx + ((dx & 0x80U) != 0U ? 0xFF00U : 0U)) & 0xFFFFU;
    if (sy > 0x180U) continue; /* off the screen: no entry */
    attribute |= add << 8;
    if ((flags & 0x80U) != 0U) attribute ^= 0x0800U;
    if (wr(x, *list, 2U, sy) != 0 || wr(x, *list + 2U, 1U, size) != 0 || wr(x, *list + 3U, 1U, *link & 0xFFU) != 0 || wr(x, *list + 4U, 2U, attribute) != 0) return 1;
    if (sx < 0x41U || sx > 0x1BFU) continue; /* the same, found after the first three words were written: the next sprite overwrites them */
    if (wr(x, *list + 6U, 2U, sx) != 0) return 1;
    *list += 8U;
    *link += 1U;
  }
  return 0;
}

/* One step of a library entry from progress (p0, p1); LIB_MORE / LIB_FINISHED / LIB_SLEEP, -1 after a stop. The first step has p0 = p1 = 0.
 * Inputs stay in their registers for the whole call (an interrupt handler preserves them); outputs are written by the finishing step. */
static int lib_work(ScdNativeCtx *x, uint32_t entry, uint32_t p[LIB_PROGRESS]) {
  uint32_t *const p0 = p, *const p1 = p + 1;
  ScdCpu *c = scd_nc(x);
  uint32_t v = 0U, w = 0U, i, inc = 0U;
  switch (entry) {
  case LIB_SET_HBLANK: /* A1 -> the _mlevel4 slot's target, the GA H-INT vector names that slot, H-interrupts enabled (register 0 bit 4) */
    if (wr(x, LIB_MLEVEL4_TARGET, 4U, c->a[1]) != 0 || wr(x, 0xA12006U, 2U, SCD_NATIVE_MAIN_LEVEL4_SLOT & 0xFFFFU) != 0) return -1;
    return lib_vdp_modify(x, 0U, 0x10U, 0U) != 0 ? -1 : LIB_FINISHED;
  case LIB_SET_HBLANK_WORK_RAM: /* the handler itself is the H-INT vector ($FF:low word), so it must be in work RAM */
    if ((c->a[1] & UINT32_C(0x00FF0000)) != UINT32_C(0x00FF0000) || (c->a[1] & 1U) != 0U) return lib_invalid(x, entry, c->a[1]);
    if (wr(x, LIB_MLEVEL4_TARGET, 4U, c->a[1]) != 0 || wr(x, 0xA12006U, 2U, c->a[1] & 0xFFFFU) != 0) return -1;
    return lib_vdp_modify(x, 0U, 0x10U, 0U) != 0 ? -1 : LIB_FINISHED;
  case LIB_DISABLE_HBLANK: return lib_vdp_modify(x, 0U, 0U, 0x10U) != 0 ? -1 : LIB_FINISHED;
  case LIB_READ_JOYPAD: /* both ports: hold = SACBRLDU (1 = pressed), hit = pressed now and not at the previous call */
    for (i = 0; i < 2U; ++i) {
      uint32_t th1 = 0U, th0 = 0U, old = 0U, hold;
      if (lib_port(x, 0xA10003U + 2U * i, &th1, &th0) != 0 || rd(x, LIB_JOY_HOLD + 2U * i, 1U, &old) != 0) return -1;
      hold = ~((th1 & 0x3FU) | ((th0 & 0x30U) << 2)) & 0xFFU;
      /* ADR 0426: right after other reads a six-button pad is late in its sequence. D3-D0 are then all 1 with TH low, which a three-button pad never answers, and with TH high they were not
       * the directions: those stay as last read. B, C, A and START are in their place in every state. */
      if ((th0 & 0x0FU) == 0x0FU) hold = (hold & 0xF0U) | (old & 0x0FU);
      if (wr(x, LIB_JOY_HOLD + 2U * i, 1U, hold) != 0 || wr(x, LIB_JOY_HOLD + 2U * i + 1U, 1U, hold & ~old & 0xFFU) != 0) return -1;
    }
    return LIB_FINISHED;
  case LIB_DETECT_CONTROLLER: { /* A6 = data port; D7 = the 4-bit peripheral ID (TH high: R|L, D|U; TH low: R|L, D|U) */
    uint32_t th1 = 0U, th0 = 0U;
    if (lib_port(x, c->a[6], &th1, &th0) != 0) return -1;
    if ((th0 & 0x0FU) == 0x0FU || (th0 & 0x0FU) == 0U) { c->d[7] = 0x0DU; return LIB_FINISHED; } /* ADR 0426: a six-button pad late in its sequence; it is the same kind of pad as at its start */
    c->d[7] = ((th1 & 0x0CU) ? 8U : 0U) | ((th1 & 0x03U) ? 4U : 0U) | ((th0 & 0x0CU) ? 2U : 0U) | ((th0 & 0x03U) ? 1U : 0U);
    return LIB_FINISHED;
  }
  case LIB_CLEAR_VRAM: /* colour 0 and the 40 VSRAM words, then all of VRAM by a fill */
    if (*p0 == 0U && (lib_fill_run(x, UINT32_C(0xC0000000), 2U, 0U, 1U, 0U) != 0 || lib_fill_run(x, UINT32_C(0x40000010), 2U, 0U, 40U, 0U) != 0)) return -1;
    return lib_vram_fill(x, p0, UINT32_C(0x40000000), 0xFFFFU, 0U);
  case LIB_CLEAR_VSRAM: /* at the caller's auto-increment */ return lib_fill_run(x, UINT32_C(0x40000010), 2U, 0U, 40U, 0U) != 0 ? -1 : LIB_FINISHED;
  case LIB_CLEAR_TABLES: /* the first sprite entry's first two words, then planes A and B with what lies between them, $C000-$FFFF */
    if (*p0 == 0U && *p1 == 0U && lib_fill_run(x, lib_vram_write(0xB800U), 2U, 0U, 2U, 0U) != 0) return -1;
    if (x->m->native_profile->clears_window_table && *p1 == 0U) { /* a profile with the window table at $A000 clears its 64 x 28 cells, too ($A000-$ADFF, observed; ADR 0371); p1 = done */
      const int r = lib_vram_fill(x, p0, lib_vram_write(0xA000U), 0x0DFFU, 0U);
      if (r != LIB_FINISHED) return r;
      *p1 = 1U;
      return LIB_MORE;
    }
    return lib_vram_fill(x, p0, lib_vram_write(0xC000U), 0x3FFFU, 0U);
  case LIB_LOAD_DEFAULT_VDP_REGS:
    for (i = 0; i < 15U; ++i)
      if (lib_vdp_set(x, scd_native_vdp_default(x, lib_default_vdp[i])) != 0) return -1;
    return wr(x, LIB_PLANE_WIDTH, 2U, 128U) != 0 ? -1 : LIB_FINISHED;
  case LIB_LOAD_VDP_REGS: /* A1 -> $8rvv words up to a 0 word; A1 is left at it; p0 = words consumed */
    for (i = 0; i < 64U; ++i) {
      if (rd(x, c->a[1] + 2U * *p0, 2U, &v) != 0) return -1;
      if (v == 0U) {
        c->a[1] += 2U * *p0;
        return LIB_FINISHED;
      }
      *p0 += 1U;
      if (lib_vdp_set(x, v) != 0) return -1;
    }
    return LIB_MORE;
  case LIB_VDP_FILL:
  case LIB_VDP_FILL_CLEAR: { /* D0.l = command, D1.w = words - 1, D2.w = value (0 for the clear), at the caller's auto-increment */
    const uint32_t total = (c->d[1] & 0xFFFFU) + 1U, n = total - *p0 < LIB_STEP_WORDS ? total - *p0 : LIB_STEP_WORDS;
    if (lib_increment(x, &inc) != 0 || lib_fill_run(x, c->d[0], inc, *p0, n, entry == LIB_VDP_FILL ? c->d[2] & 0xFFFFU : 0U) != 0) return -1;
    *p0 += n;
    if (*p0 < total) return LIB_MORE;
    c->d[1] |= 0xFFFFU;
    return LIB_FINISHED;
  }
  case LIB_DMA_FILL: /* D0.l = command, D1.w = fill length, D2.b = the byte (0 for the clear) */
  case LIB_DMA_FILL_CLEAR: return lib_vram_fill(x, p0, c->d[0], c->d[1] & 0xFFFFU, entry == LIB_DMA_FILL ? c->d[2] : 0U);
  case LIB_DMA_COPY: /* D0.l = destination command, D1.w = source address, D2.w = bytes */ return lib_vram_copy(x, p0);
  case LIB_LOAD_MAP:
  case LIB_LOAD_MAP_PARTIAL:
  case LIB_LOAD_MAP_TEMPLATE:
  case LIB_PLANE_FILL:
  case LIB_LOAD_MAP_HORIZ:
  case LIB_LOAD_STAMP_MAP: return lib_rect(x, entry, p0);
  case LIB_DMA_XFER: /* D0.l = destination command, D1.l = source, D2.w = words */
    return lib_dma(x, c->d[0], c->d[1], c->d[2] & 0xFFFFU) != 0 ? -1 : LIB_FINISHED;
  case LIB_DMA_XFER_WORD_RAM: return lib_dma_word_ram(x, c->d[0], c->d[1], c->d[2] & 0xFFFFU) != 0 ? -1 : LIB_FINISHED;
  case LIB_DISP_ENABLE: return lib_vdp_modify(x, 1U, 0x40U, 0U) != 0 ? -1 : LIB_FINISHED;
  case LIB_DISP_DISABLE: return lib_vdp_modify(x, 1U, 0U, 0x40U) != 0 ? -1 : LIB_FINISHED;
  case LIB_BLANK_DISPLAY: /* colour 0 black in CRAM (its cache keeps the colour), display off */
    if (wr(x, LIB_VDP_CTRL, 4U, UINT32_C(0xC0000000)) != 0 || wr(x, LIB_VDP_DATA, 2U, 0U) != 0) return -1;
    return lib_vdp_modify(x, 1U, 0U, 0x40U) != 0 ? -1 : LIB_FINISHED;
  case LIB_LOAD_PAL:
  case LIB_LOAD_PAL_UPDATE: { /* A1 -> {CRAM byte offset, colours - 1, colour words} into the palette cache */
    uint32_t offset = 0U, count = 0U;
    if (rd(x, c->a[1], 1U, &offset) != 0 || rd(x, c->a[1] + 1U, 1U, &count) != 0) return -1;
    count += 1U;
    if ((offset & 1U) != 0U || offset + 2U * count > 0x80U) return lib_invalid(x, entry, (offset << 8) | (count - 1U));
    for (i = 0; i < count; ++i)
      if (rd(x, c->a[1] + 2U + 2U * i, 2U, &v) != 0 || wr(x, LIB_PALETTE_CACHE + offset + 2U * i, 2U, v) != 0) return -1;
    if (entry == LIB_LOAD_PAL_UPDATE && (rd(x, LIB_UPDATE_FLAGS, 1U, &v) != 0 || wr(x, LIB_UPDATE_FLAGS, 1U, v | 0x01U) != 0)) return -1;
    c->a[1] += 2U + 2U * count;
    return LIB_FINISHED;
  }
  case LIB_COPY_PAL: /* the palette cache to CRAM (DMA) when the update flag is set; the flag is cleared */
    if (rd(x, LIB_UPDATE_FLAGS, 1U, &v) != 0) return -1;
    if ((v & 0x01U) == 0U) return LIB_FINISHED;
    if (lib_dma(x, UINT32_C(0xC0000000), LIB_PALETTE_CACHE, 64U) != 0 || wr(x, LIB_UPDATE_FLAGS, 1U, v & 0xFEU) != 0) return -1;
    return LIB_FINISHED;
  case LIB_COPY_SPRLIST: /* the sprite cache to the VRAM sprite table $B800 (DMA) when V-INT flag bit 0 is set */
    if (rd(x, LIB_VINT_FLAGS, 1U, &v) != 0) return -1;
    if ((v & 0x01U) != 0U && lib_dma(x, lib_vram_write(0xB800U), LIB_SPRITE_CACHE, 0x140U) != 0) return -1;
    return LIB_FINISHED;
  case LIB_CLEAR_RAM: { /* A0 = start, D7.w = longs - 1; p0 = longs done */
    const uint32_t total = (c->d[7] & 0xFFFFU) + 1U;
    if ((c->a[0] & 1U) != 0U) return lib_invalid(x, entry, c->a[0]);
    for (i = 0; i < LIB_STEP_WORDS / 2U && *p0 < total; ++i, *p0 += 1U)
      if (wr(x, c->a[0] + 4U * *p0, 4U, 0U) != 0) return -1;
    return *p0 >= total ? LIB_FINISHED : LIB_MORE;
  }
  case LIB_VBLANK_WAIT_DEFAULT:
  case LIB_VBLANK_WAIT: /* first step: the flags (D0.b, or 3) to $FFFE26, interrupts on; then sleep until a V-INT handler cleared them */
    if (*p1 == 0U) {
      if (wr(x, LIB_VINT_FLAGS, 1U, entry == LIB_VBLANK_WAIT_DEFAULT ? 3U : c->d[0] & 0xFFU) != 0) return -1;
      c->sr = UINT16_C(0x2000);
      *p1 = 1U;
    }
    if (lib_prng(x, &c->d[0]) != 0 || rd(x, LIB_VINT_FLAGS, 1U, &v) != 0) return -1; /* D0: the generator's last value, as the original leaves it */
    return v == 0U ? LIB_FINISHED : LIB_SLEEP;
  case LIB_PRINT: { /* A1 -> characters ($FF end, $00 next row at the start column), D0.l = start cell; p0 = bytes read, p1 = row:column */
    uint32_t pitch = 0U, base = 0U;
    if (rd(x, LIB_PLANE_WIDTH, 2U, &pitch) != 0 || rd(x, LIB_FONT_BASE, 2U, &base) != 0 || lib_increment(x, &inc) != 0) return -1;
    for (i = 0; i < 128U; ++i) {
      const uint32_t row = *p1 >> 16, col = *p1 & 0xFFFFU;
      if (rd(x, c->a[1] + *p0, 1U, &v) != 0) return -1;
      *p0 += 1U;
      if (v == 0xFFU) {
        c->a[1] += *p0;
        return LIB_FINISHED;
      }
      if (v == 0U) {
        *p1 = ((row + 1U) & 0xFFFFU) << 16;
        continue;
      }
      if (wr(x, LIB_VDP_CTRL, 4U, lib_cmd_at(c->d[0], row * pitch + col * inc)) != 0 || wr(x, LIB_VDP_DATA, 2U, (v + base) & 0xFFFFU) != 0) return -1;
      *p1 = (row << 16) | ((col + 1U) & 0xFFFFU);
    }
    return LIB_MORE;
  }
  case LIB_LOAD_1BPP_TILES: { /* A1 -> 8 bytes per tile, D0.l = command, D1.l = colour map (byte v for a pixel pair of value v), D2.w = tiles */
    const uint32_t total = (((c->d[2] - 1U) & 0xFFFFU) + 1U) * 8U; /* source bytes (rows) */
    uint32_t n = 0U;
    if (lib_increment(x, &inc) != 0 || wr(x, LIB_VDP_CTRL, 4U, lib_cmd_at(c->d[0], *p0 * 2U * inc)) != 0) return -1;
    for (; *p0 < total && n < LIB_STEP_WORDS / 2U; *p0 += 1U, ++n) {
      uint32_t row;
      if (rd(x, c->a[1] + *p0, 1U, &v) != 0) return -1;
      row = lib_expand_row(c->d[1], v);
      if (wr(x, LIB_VDP_DATA, 2U, row >> 16) != 0 || wr(x, LIB_VDP_DATA, 2U, row & 0xFFFFU) != 0) return -1;
    }
    if (*p0 < total) return LIB_MORE;
    c->a[1] += total;
    c->d[2] |= 0xFFFFU;
    return LIB_FINISHED;
  }
  case LIB_PRNG: return lib_prng(x, &c->d[0]) != 0 ? -1 : LIB_FINISHED; /* D0.l: the generator's value */
  case LIB_PRNG_MOD: { /* D0.w = n (signed) -> D1.l = v x n for the next value v (signed), D0.l = (v + $8000) x n / $10000: 0 to n - 1 */
    const uint32_t n = lib_sign16(c->d[0]);
    uint32_t sum;
    if (lib_prng(x, &w) != 0) return -1;
    c->d[1] = lib_sign16(w) * n;
    sum = c->d[1] + (n << 15);
    c->d[0] = (sum >> 16) | ((sum & UINT32_C(0x80000000)) != 0U ? UINT32_C(0xFFFF0000) : 0U);
    return LIB_FINISHED;
  }
  case LIB_CLEAR_COMM: /* main's COMFLAGS byte, COMCMD0-7 and their caches ($FFFDDE / $FFFDDF, $FFFDE0-$FFFDEF) */
    if (wr(x, 0xA1200EU, 1U, 0U) != 0) return -1;
    for (i = 0; i < 8U; ++i)
      if (wr(x, 0xA12010U + 2U * i, 2U, 0U) != 0) return -1;
    if (wr(x, LIB_COMM_CACHE, 2U, 0U) != 0) return -1;
    for (i = 0; i < 4U; ++i)
      if (wr(x, LIB_COMM_CACHE + 2U + 4U * i, 4U, 0U) != 0) return -1;
    return LIB_FINISHED;
  case LIB_TRIGGER_IFL2:
    if (rd(x, 0xA12000U, 1U, &v) != 0 || wr(x, 0xA12000U, 1U, v | 0x01U) != 0) return -1;
    return LIB_FINISHED;
  case LIB_SET_VBLANK: return wr(x, LIB_MLEVEL6_TARGET, 4U, c->a[1]) != 0 ? -1 : LIB_FINISHED;
  case LIB_ADD_TIME_VALUES: { /* as observed on the originals (ADR 0370 section 7): minutes:seconds in two BCD bytes; the word at (A1) takes the word below A2 and the X flag, A2 moves down; X and C say
                              * that the minutes ran over */
    uint32_t seconds, minutes, over;
    if (rd(x, (c->a[2] - 2U) & UINT32_C(0x00FFFFFF), 2U, &v) != 0 || rd(x, c->a[1] & UINT32_C(0x00FFFFFF), 2U, &w) != 0) return -1;
    if (!lib_bcd_word(v) || !lib_bcd_word(w)) return lib_invalid(x, entry, (v << 16) | w);
    seconds = lib_from_bcd(v & 0xFFU) + lib_from_bcd(w & 0xFFU) + ((c->sr >> 4) & 1U);
    if (seconds >= 160U) return lib_invalid(x, entry, (v << 16) | w); /* two operands that are no time: the original's decimal adjust goes wrong there, and that is not imitated */
    over = seconds >= 60U ? 1U : 0U;
    if (over != 0U) seconds -= 60U;
    minutes = lib_from_bcd(v >> 8) + lib_from_bcd(w >> 8) + over;
    over = minutes >= 100U ? 1U : 0U;
    if (wr(x, c->a[1] & UINT32_C(0x00FFFFFF), 2U, (lib_bcd(minutes % 100U) << 8) | lib_bcd(seconds % 100U)) != 0) return -1;
    c->a[2] -= 2U;
    c->sr = (uint16_t)((c->sr & ~0x11U) | (over != 0U ? 0x11U : 0U));
    return LIB_FINISHED;
  }
  case LIB_TO_BCD_BYTE: /* D1.b -> two digits in the low word, the tens once more in the high word */
    v = c->d[1] & 0xFFU;
    c->d[1] = ((v / 10U) << 16) | lib_bcd(v);
    return LIB_FINISHED;
  case LIB_TO_BCD: /* D1.w -> four digits */
    v = c->d[1] & 0xFFFFU;
    c->d[1] = (((v % 100U) / 10U) << 16) | (lib_bcd(v / 100U) << 8) | lib_bcd(v % 100U);
    return LIB_FINISHED;
  case LIB_GFX_DECOMP:
  case LIB_GFX_DECOMP_RAM: return lib_nemesis(x, entry, p);
  case LIB_MAP_DECOMP: return lib_enigma(x, entry, p);
  case LIB_LOAD_FONT:
  case LIB_LOAD_FONT_DEFAULTS: { /* the firmware's own font, 96 characters from $20: D0.l = command, D1.l = colour map; the defaults are tile $20, colour 1 and font base 0 */
    const uint32_t cmd = entry == LIB_LOAD_FONT ? c->d[0] : lib_vram_write(0x0400U), map = entry == LIB_LOAD_FONT ? c->d[1] : UINT32_C(0x00011011);
    if (*p0 == 0U && entry == LIB_LOAD_FONT_DEFAULTS && wr(x, LIB_FONT_BASE, 2U, 0U) != 0) return -1;
    if (lib_increment(x, &inc) != 0 || wr(x, LIB_VDP_CTRL, 4U, lib_cmd_at(cmd, *p0 * 2U * inc)) != 0) return -1;
    for (i = 0; i < LIB_STEP_WORDS / 2U && *p0 < 96U * 8U; ++i, *p0 += 1U)
      if (wr(x, LIB_VDP_DATA, 4U, lib_expand_row(map, scd_native_font[*p0 / 8U][*p0 % 8U])) != 0) return -1;
    return *p0 >= 96U * 8U ? LIB_FINISHED : LIB_MORE;
  }
  case LIB_INPUT_REPEAT: { /* D0.w = pad (0 / not 0), A1 -> byte: the directions at their first press, then again while they are held */
    const uint32_t pad = (c->d[0] & 0xFFFFU) != 0U ? 1U : 0U;
    uint32_t held = 0U, hit = 0U, count = 0U, value = 0U;
    if (rd(x, LIB_JOY_HOLD + 2U * pad, 1U, &held) != 0 || rd(x, LIB_JOY_HOLD + 2U * pad + 1U, 1U, &hit) != 0 || rd(x, LIB_JOY_REPEAT + pad, 1U, &count) != 0) return -1;
    if ((held & 0x0FU) == 0U) return wr(x, c->a[1], 1U, 0U) != 0 ? -1 : LIB_FINISHED; /* the counter stays */
    if ((hit & 0x0FU) != 0U) {
      value = hit & 0x0FU;
      count = LIB_JOY_FIRST_DELAY;
    } else if (count == 0U) {
      value = held & 0x0FU;
      count = LIB_JOY_NEXT_DELAY;
    } else {
      count -= 1U;
    }
    return wr(x, LIB_JOY_REPEAT + pad, 1U, count) != 0 || wr(x, c->a[1], 1U, value) != 0 ? -1 : LIB_FINISHED;
  }
  case LIB_COMM_SYNC: /* Main's flag bit 0, then IFL2. If the sub's flag bit 0 asks for it, the exchange: wait until the sub's bit 1 equals the phase (bit 0 of main's flag cache, which every exchange
                       * turns over), send and clear the command cache, fetch the status words. Main's flag bit 1 at the end. (ADR 0370) */
    if (*p0 == 0U) {
      if (rd(x, 0xA1200EU, 1U, &v) != 0 || wr(x, 0xA1200EU, 1U, v | 0x01U) != 0) return -1;
      *p0 = 1U;
      return LIB_MORE;
    }
    if (*p0 == 1U) { /* about the time the original leaves the sub to answer: 4 to 9 microseconds (observed) */
      *p0 = 2U;
      return LIB_WAIT;
    }
    if (*p0 == 2U && (rd(x, 0xA12000U, 1U, &v) != 0 || wr(x, 0xA12000U, 1U, v | 0x01U) != 0)) return -1;
    if (rd(x, 0xA1200FU, 1U, &w) != 0 || rd(x, LIB_COMM_CACHE, 1U, &v) != 0) return -1;
    if (*p0 == 2U) {
      if ((w & 1U) == 0U) {
        if (wr(x, LIB_COMM_CACHE, 1U, v & 0xFDU) != 0) return -1;
      } else {
        if (wr(x, LIB_COMM_CACHE, 1U, (v | 2U) ^ 1U) != 0) return -1;
        *p0 = 3U;
        return LIB_MORE;
      }
    } else {
      if ((((w >> 1) ^ v) & 1U) != 0U) return LIB_WAIT;
      if (wr(x, LIB_COMM_CACHE + 1U, 1U, w) != 0) return -1;
      for (i = 0; i < 8U; ++i)
        if (rd(x, LIB_COMM_CACHE + 2U + 2U * i, 2U, &v) != 0 || wr(x, 0xA12010U + 2U * i, 2U, v) != 0 || wr(x, LIB_COMM_CACHE + 2U + 2U * i, 2U, 0U) != 0 || rd(x, 0xA12020U + 2U * i, 2U, &v) != 0 ||
            wr(x, LIB_COMM_CACHE + 18U + 2U * i, 2U, v) != 0)
          return -1;
    }
    return rd(x, 0xA1200EU, 1U, &v) != 0 || wr(x, 0xA1200EU, 1U, v | 0x02U) != 0 ? -1 : LIB_FINISHED;
  case LIB_SET_COMCMD0: /* D0.w, D1.w -> two words of the command cache */
  case LIB_SET_COMCMD2:
  case LIB_SET_COMCMD4:
  case LIB_SET_COMCMD6: {
    const uint32_t at = LIB_COMM_CACHE + 2U + (entry == LIB_SET_COMCMD0 ? 0U : entry == LIB_SET_COMCMD2 ? 4U : entry == LIB_SET_COMCMD4 ? 8U : 12U);
    return wr(x, at, 2U, c->d[0] & 0xFFFFU) != 0 || wr(x, at + 2U, 2U, c->d[1] & 0xFFFFU) != 0 ? -1 : LIB_FINISHED;
  }
  case LIB_COMM_WAIT_BIT6: /* until the sub's flag bit 6 is set, then main's bit 2 cleared */
    if (rd(x, 0xA1200FU, 1U, &v) != 0) return -1;
    if ((v & 0x40U) == 0U) return LIB_WAIT;
    return rd(x, 0xA1200EU, 1U, &v) != 0 || wr(x, 0xA1200EU, 1U, v & 0xFBU) != 0 ? -1 : LIB_FINISHED;
  case LIB_DMA_QUEUE: { /* A1 -> {words.w, command.l, source.l} up to a length of 0; one transfer per step; A1 is left behind the end mark */
    uint32_t words = 0U, cmd = 0U, source = 0U;
    const uint32_t at = c->a[1] + 10U * *p0;
    if (rd(x, at, 2U, &words) != 0) return -1;
    if (words == 0U) {
      c->a[1] = at + 2U;
      return LIB_FINISHED;
    }
    if (rd(x, at + 2U, 4U, &cmd) != 0 || rd(x, at + 6U, 4U, &source) != 0) return -1;
    if (lib_dma_word_ram(x, cmd, source, words) != 0) return -1; /* every entry as a Word RAM source: the queue is not for work RAM */
    *p0 += 1U;
    return LIB_MORE;
  }
  case LIB_PAL_FADEOUT: { /* D0.w = byte offset, D1.w = colours - 1: one level darker; Z set when all are black */
    const uint32_t offset = c->d[0] & 0xFFFFU, count = (c->d[1] & 0xFFFFU) + 1U;
    uint32_t any = 0U;
    if ((offset & 1U) != 0U || count > 64U || offset + 2U * count > 0x80U) return lib_invalid(x, entry, (offset << 16) | count);
    for (i = 0; i < count; ++i) {
      if (rd(x, LIB_PALETTE_CACHE + offset + 2U * i, 2U, &v) != 0) return -1;
      v = lib_darker(v, 2U);
      any |= v;
      if (wr(x, LIB_PALETTE_CACHE + offset + 2U * i, 2U, v) != 0) return -1;
    }
    if (rd(x, LIB_UPDATE_FLAGS, 1U, &v) != 0 || wr(x, LIB_UPDATE_FLAGS, 1U, v | 1U) != 0) return -1;
    c->sr = (uint16_t)((c->sr & 0xFFE0U) | (c->sr & 0x10U) | (any == 0U ? 0x04U : 0U));
    return LIB_FINISHED;
  }
  case LIB_SET_FADEIN_PAL: { /* A1 -> a palette record: what FADEIN fades to */
    uint32_t offset = 0U, count = 0U;
    if (rd(x, c->a[1], 1U, &offset) != 0 || rd(x, c->a[1] + 1U, 1U, &count) != 0) return -1;
    if ((offset & 1U) != 0U || offset + 2U * (count + 1U) > 0x80U) return lib_invalid(x, entry, (offset << 8) | count);
    return wr(x, LIB_FADE_INDEX, 2U, (offset << 8) | count) != 0 || wr(x, LIB_FADE_INDEX + 2U, 2U, LIB_FADE_DISTANCE) != 0 || wr(x, LIB_FADE_INDEX + 4U, 4U, c->a[1] += 2U) != 0 ? -1 : LIB_FINISHED;
  }
  case LIB_PAL_FADEIN: { /* the target colours less the distance, which shrinks by one level per call; at 0 the target stays */
    uint32_t range = 0U, distance = 0U, target = 0U;
    if (rd(x, LIB_FADE_INDEX, 2U, &range) != 0 || rd(x, LIB_FADE_INDEX + 2U, 2U, &distance) != 0 || rd(x, LIB_FADE_INDEX + 4U, 4U, &target) != 0) return -1;
    if (((range >> 8) & 1U) != 0U || (range >> 8) + 2U * ((range & 0xFFU) + 1U) > 0x80U) return lib_invalid(x, entry, range);
    for (i = 0; i <= (range & 0xFFU); ++i)
      if (rd(x, target + 2U * i, 2U, &v) != 0 || wr(x, LIB_PALETTE_CACHE + (range >> 8) + 2U * i, 2U, lib_darker(v, distance)) != 0) return -1;
    if (rd(x, LIB_UPDATE_FLAGS, 1U, &v) != 0 || wr(x, LIB_UPDATE_FLAGS, 1U, v | 1U) != 0) return -1;
    return distance >= 2U && wr(x, LIB_FADE_INDEX + 2U, 2U, distance - 2U) != 0 ? -1 : LIB_FINISHED;
  }
  case LIB_DISP_SPROBJ: /* A0 -> entity, A2 -> where its sprites go, D6.b = the first link */
    v = c->d[6] & 0xFFU;
    if (lib_sprites(x, c->a[0], &c->a[2], &v) != 0) return -1;
    c->d[6] = (c->d[6] & UINT32_C(0xFFFFFF00)) | (v & 0xFFU);
    return LIB_FINISHED;
  default: /* documented, no well-specified contract or not in this slice: the typed class-1 fault, never a silent success */
    return lib_unimplemented(x, entry);
  }
}

/* A library entry's first step; work left over continues on the SCD_NSVC_M_LIB_STEP continuation with a progress frame on the guest stack
 * (entry.w, tag.w, p0.l, p1.l; the CDCTRN precedent): re-entrant, and no firmware state. */
/* VBLANK_HANDLER ($290): a vertical interrupt handler (it returns with RTE). The COMM exchange; then, unless the fast flag is set, the palette copy and - when flag bit 1 asks for it - the user's hook and
 * the frame count; the pads; the flags cleared. The sprite list is the hook's business. All registers survive. */
static int scd_native_vblank(ScdNativeCtx *x) {
  if (save_regs(x, 8U, 7U) != 0 || push32(x, 0U) != 0) return 1; /* the exchange's progress */
  scd_nc(x)->pc = scd_native_entry_of(SCD_NSVC_M_VBLANK_COMM);
  return done(x);
}

static int scd_native_vblank_comm(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  uint32_t p[LIB_PROGRESS] = {0U};
  int r;
  if (rd(x, c->a[7], 4U, &p[0]) != 0) return 1;
  r = lib_work(x, LIB_COMM_SYNC, p);
  if (r < 0) return 1;
  if (r != LIB_FINISHED) return wr(x, c->a[7], 4U, p[0]) != 0 ? 1 : r == LIB_WAIT ? wait(x) : done(x);
  c->a[7] += 4U;
  c->pc = scd_native_entry_of(SCD_NSVC_M_VBLANK_WORK);
  return done(x);
}

static int scd_native_vblank_work(ScdNativeCtx *x) {
  uint32_t fast = 0U, flags = 0U, p[LIB_PROGRESS] = {0U};
  if (rd(x, LIB_FAST_FLAG, 1U, &fast) != 0 || rd(x, LIB_VINT_FLAGS, 1U, &flags) != 0) return 1;
  if (fast == 0U && lib_work(x, LIB_COPY_PAL, p) < 0) return 1;
  if (fast == 0U && (flags & 2U) != 0U) {
    if (rd(x, SCD_NATIVE_MAIN_VINT_COUNT, 1U, &flags) != 0 || wr(x, SCD_NATIVE_MAIN_VINT_COUNT, 1U, (flags + 1U) & 0xFFU) != 0) return 1;
    return call(x, SCD_NATIVE_MAIN_VINT_EX_SLOT, SCD_NSVC_M_VBLANK_RET);
  }
  scd_nc(x)->pc = scd_native_entry_of(SCD_NSVC_M_VBLANK_RET);
  return done(x);
}

static int scd_native_vblank_ret(ScdNativeCtx *x) {
  uint32_t p[LIB_PROGRESS] = {0U};
  if (lib_work(x, LIB_READ_JOYPAD, p) < 0 || wr(x, LIB_VINT_FLAGS, 1U, 0U) != 0 || restore_regs(x, 8U, 7U) != 0) return 1;
  return rte(x);
}

/* PROCESS_ENTITIES ($2F4): A0 -> the entities, A1 -> the sprite list, D0.w = entities - 1, D1.w = bytes from one to the next. For each whose state word is not 0: JSR of its routine (the state's low 15
 * bits are a byte offset into the table of longs at $FFFE34) with A0 = the entity and A1 = the routine, its speed added to its position, then - if the state still is not 0 - its sprites. The
 * last sprite's link is cleared; without any, the list's first long. Frame on the stack: state.w of the loop, {D0.w, D1.w, A0.l}. */
static int scd_native_entities(ScdNativeCtx *x, int after_routine) {
  ScdCpu *c = scd_nc(x);
  uint32_t v = 0U, list = 0U, link = 0U, i;
  if (after_routine == 0) {
    c->d[0] &= 0xFFFFU;
    if (wr(x, LIB_ENTITY_LIST, 4U, c->a[1]) != 0 || wr(x, LIB_ENTITY_LINK, 1U, 1U) != 0) return 1;
  } else {
    if (rd(x, c->a[7], 2U, &c->d[0]) != 0 || rd(x, c->a[7] + 2U, 2U, &v) != 0 || rd(x, c->a[7] + 4U, 4U, &c->a[0]) != 0) return 1;
    c->d[1] = (c->d[1] & UINT32_C(0xFFFF0000)) | v;
    c->a[7] += 8U;
    for (i = 0; i < 2U; ++i) {
      uint32_t position = 0U, speed = 0U;
      if (rd(x, c->a[0] + 8U + 4U * i, 4U, &position) != 0 || rd(x, c->a[0] + 16U + 4U * i, 4U, &speed) != 0 || wr(x, c->a[0] + 8U + 4U * i, 4U, position + speed) != 0) return 1;
    }
    if (rd(x, c->a[0], 2U, &v) != 0 || rd(x, LIB_ENTITY_LIST, 4U, &list) != 0 || rd(x, LIB_ENTITY_LINK, 1U, &link) != 0) return 1;
    if (v != 0U && (lib_sprites(x, c->a[0], &list, &link) != 0 || wr(x, LIB_ENTITY_LIST, 4U, list) != 0 || wr(x, LIB_ENTITY_LINK, 1U, link & 0xFFU) != 0)) return 1;
    c->a[0] += lib_sign16(c->d[1]);
    c->d[0] = (c->d[0] - 1U) & 0xFFFFU;
  }
  for (i = 0; i < 64U && c->d[0] != 0xFFFFU; ++i) {
    if (rd(x, c->a[0], 2U, &v) != 0) return 1;
    if (v != 0U) {
      uint32_t table = 0U, routine = 0U;
      if (rd(x, LIB_ENTITY_ROUTINES, 4U, &table) != 0 || rd(x, table + (v & 0x7FFFU), 4U, &routine) != 0) return 1;
      c->a[7] -= 8U;
      if (wr(x, c->a[7], 2U, c->d[0]) != 0 || wr(x, c->a[7] + 2U, 2U, c->d[1] & 0xFFFFU) != 0 || wr(x, c->a[7] + 4U, 4U, c->a[0]) != 0) return 1;
      c->a[1] = routine;
      return call(x, routine, SCD_NSVC_M_ENTITY_RET);
    }
    c->a[0] += lib_sign16(c->d[1]);
    c->d[0] = (c->d[0] - 1U) & 0xFFFFU;
  }
  if (c->d[0] != 0xFFFFU) { /* a long run of empty entities goes on in the next step */
    c->pc = scd_native_entry_of(SCD_NSVC_M_ENTITY_MORE);
    return done(x);
  }
  if (rd(x, LIB_ENTITY_LIST, 4U, &list) != 0 || rd(x, LIB_ENTITY_LINK, 1U, &link) != 0) return 1;
  if ((link == 1U ? wr(x, list, 4U, 0U) : wr(x, list - 5U, 1U, 0U)) != 0) return 1;
  c->a[2] = list;
  return rts(x);
}

static uint32_t lib_frame_bytes(uint32_t entry) {
  return entry == LIB_GFX_DECOMP || entry == LIB_GFX_DECOMP_RAM || entry == LIB_MAP_DECOMP ? SCD_NATIVE_MAIN_LIBRARY_LONG_FRAME : SCD_NATIVE_MAIN_LIBRARY_FRAME;
}

static int lib_frame_write(ScdNativeCtx *x, uint32_t sp, uint32_t entry, const uint32_t p[LIB_PROGRESS]) {
  const uint32_t longs = lib_frame_bytes(entry) / 4U - 1U;
  uint32_t i;
  if (wr(x, sp, 4U, (entry << 16) | LIB_FRAME_TAG) != 0) return 1;
  for (i = 0; i < longs; ++i)
    if (wr(x, sp + 4U + 4U * i, 4U, p[i]) != 0) return 1;
  return 0;
}

static int lib_next(ScdNativeCtx *x, int r) {
  ScdCpu *c = scd_nc(x);
  if (r == LIB_SLEEP) return sleep_on(x, SCD_NSVC_M_LIB_STEP);
  c->pc = scd_native_entry_of(SCD_NSVC_M_LIB_STEP);
  return r == LIB_WAIT ? wait(x) : done(x);
}

static int scd_native_library(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  uint32_t p[LIB_PROGRESS] = {0U};
  /* The startup presentation entry: every disc's security block calls it during boot. The native firmware's presentation shows no Sega
   * material and takes no frames (ADR 0366 2.7); it returns with the registers untouched. A project-authored presentation is SEG-154-T012. */
  int r;
  if (x->pc == SCD_NATIVE_MAIN_SEGA_LOGO) return rts(x);
  if (x->pc == LIB_ENTRY || x->pc == LIB_RESET) return scd_native_main_restart(x);
  if (x->pc == LIB_VBLANK_HANDLER) return scd_native_vblank(x);
  if (x->pc == LIB_PROCESS_ENTITIES) return scd_native_entities(x, 0);
  r = lib_work(x, x->pc, p);
  if (r == LIB_FINISHED) return rts(x);
  if (r < 0) return 1;
  if (lib_frame_write(x, c->a[7] - lib_frame_bytes(x->pc), x->pc, p) != 0) return 1;
  c->a[7] -= lib_frame_bytes(x->pc);
  return lib_next(x, r);
}

static int scd_native_library_step(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  uint32_t head = 0U, p[LIB_PROGRESS] = {0U}, entry, frame, i;
  int r;
  if (rd(x, c->a[7], 4U, &head) != 0) return 1;
  entry = head >> 16;
  if ((head & 0xFFFFU) != LIB_FRAME_TAG || entry < SCD_NATIVE_MAIN_LIBRARY || entry >= SCD_NATIVE_MAIN_LIBRARY + 4U * SCD_NATIVE_MAIN_LIBRARY_COUNT)
    return fault(x, SCD_NATIVE_FAULT_INVALID_REQUEST, x->pc, 0U, head); /* the continuation reached outside a library call (a damaged stack) */
  frame = lib_frame_bytes(entry);
  for (i = 0; i < frame / 4U - 1U; ++i)
    if (rd(x, c->a[7] + 4U + 4U * i, 4U, &p[i]) != 0) return 1;
  r = lib_work(x, entry, p);
  if (r < 0) return 1;
  if (r == LIB_FINISHED) {
    if (entry == LIB_CLEAR_RAM) { /* the part of this frame that lies inside the region is cleared memory, too */
      const uint32_t first = c->a[0] & UINT32_C(0x00FFFFFF), bytes = 4U * ((c->d[7] & 0xFFFFU) + 1U);
      for (i = 0; i < frame; i += 2U)
        if ((((c->a[7] + i) & UINT32_C(0x00FFFFFF)) - first) < bytes && wr(x, c->a[7] + i, 2U, 0U) != 0) return 1;
    }
    c->a[7] += frame;
    return rts(x);
  }
  /* The whole frame again: a CLEAR_RAM whose region ends below the return address has just cleared it. */
  if (lib_frame_write(x, c->a[7], entry, p) != 0) return 1;
  return lib_next(x, r);
}

static int scd_native_buram(ScdNativeCtx *x);
static int scd_native_buram_step(ScdNativeCtx *x);

static int scd_native_main_step(ScdNativeCtx *x, uint32_t service) {
  uint32_t v = 0U;
  switch (service) {
  case SCD_NSVC_M_RESET: return scd_native_main_reset(x);
  case SCD_NSVC_M_VINT: /* until a program installs its own: IFL2 to the sub, nothing else; a Japanese firmware does not even that (ADR 0371) */
    if (!x->m->native_profile->vint_raises_ifl2) return rte(x);
    if (rd(x, 0xA12000U, 1U, &v) != 0 || wr(x, 0xA12000U, 1U, v | 0x01U) != 0) return 1;
    return rte(x);
  case SCD_NSVC_M_RTS: return rts(x);
  case SCD_NSVC_M_RTE: return rte(x);
  case SCD_NSVC_M_UNEXPECTED: return unexpected(x, 0U);
  case SCD_NSVC_M_LIB_STEP: return scd_native_library_step(x);
  case SCD_NSVC_M_VBLANK_COMM: return scd_native_vblank_comm(x);
  case SCD_NSVC_M_VBLANK_WORK: return scd_native_vblank_work(x);
  case SCD_NSVC_M_VBLANK_RET: return scd_native_vblank_ret(x);
  case SCD_NSVC_M_ENTITY_RET: return scd_native_entities(x, 1);
  case SCD_NSVC_M_ENTITY_MORE: return scd_native_entities(x, 2);
  case SCD_NSVC_M_BURAM: return scd_native_buram(x);
  case SCD_NSVC_M_BURAM_STEP: return scd_native_buram_step(x);
  default: break;
  }
  if (service >= SCD_NSVC_M_SLOT_FAULT0 && service < SCD_NSVC_M_SLOT_FAULT0 + SCD_NATIVE_MAIN_SLOT_COUNT)
    return unexpected(x, SCD_NATIVE_MAIN_SLOT_PAGE + 6U * (service - SCD_NSVC_M_SLOT_FAULT0));
  if (service >= SCD_NSVC_M_LIB0 && service < SCD_NSVC_M_LIB_END) return scd_native_library(x);
  return scd_fail(x->m, x->cpu, SCD_STOP_INTERNAL, x->pc, service);
}

/* ---- sub ----------------------------------------------------------------------------------------------------------------- */

enum {
  SCD_NSB_START = 0, SCD_NSB_READ0, SCD_NSB_HEADER, SCD_NSB_READ_REST, SCD_NSB_COPY_SP, SCD_NSB_CHECK_SP, SCD_NSB_REPORT, SCD_NSB_ACK,
  SCD_NSB_ACK_CLEAR, SCD_NSB_BANK, SCD_NSB_INSTALL, SCD_NSB_DONE
};
enum { SCD_NRD_INIT = 0, SCD_NRD_POLL, SCD_NRD_DMA, SCD_NRD_DONE };

#define SCD_NATIVE_WORD_RAM_SUB 0x080000U
#define SCD_NATIVE_IP_AREA_END 0x8200U
#define SCD_NATIVE_READ_TIMEOUT_TICKS 600U /* drive ticks of guest time for one block, seek latency included (8 s) */
#define SCD_NATIVE_SP_MAX (SCD_PRG_RAM_BYTES - SCD_NATIVE_SUB_SP_BASE)

static int cdc_read(ScdNativeCtx *x, uint32_t reg, uint32_t *value) {
  if (wr(x, 0xFF8005U, 1U, reg) != 0) return 1;
  return rd(x, 0xFF8007U, 1U, value);
}

static int cdc_write(ScdNativeCtx *x, uint32_t reg, uint32_t value) {
  if (wr(x, 0xFF8005U, 1U, reg) != 0) return 1;
  return wr(x, 0xFF8007U, 1U, value);
}

/* The six BCD digits (MM:SS:FF, one digit per byte) of `lba` (+150 frames of lead-in) as the CDD command bytes TX2..TX7 carry them. */
static void scd_msf_digits(uint32_t lba, uint8_t d[6]) {
  const uint32_t msf = lba + 150U, mm = msf / 4500U, ss = (msf / 75U) % 60U, ff = msf % 75U;
  d[0] = (uint8_t)(mm / 10U);
  d[1] = (uint8_t)(mm % 10U);
  d[2] = (uint8_t)(ss / 10U);
  d[3] = (uint8_t)(ss % 10U);
  d[4] = (uint8_t)(ff / 10U);
  d[5] = (uint8_t)(ff % 10U);
}

/* TX0..TX9 to the CDD command registers (TX9 = the checksum of TX0..TX8); the word write to $4A sends the command. */
static int cdd_tx(ScdNativeCtx *x, uint8_t tx[10]) {
  uint32_t i, sum = 0U;
  for (i = 0; i < 9U; ++i) sum += tx[i];
  tx[9] = (uint8_t)(~sum & 0x0FU);
  for (i = 0; i < 8U; ++i)
    if (wr(x, 0xFF8042U + i, 1U, tx[i]) != 0) return 1;
  return wr(x, 0xFF804AU, 2U, ((uint32_t)tx[8] << 8) | tx[9]);
}

static int cdd_command(ScdNativeCtx *x, uint32_t command, uint32_t lba, int with_position) {
  uint8_t tx[10] = {0};
  tx[0] = (uint8_t)command;
  if (with_position) scd_msf_digits(lba, tx + 2);
  return cdd_tx(x, tx);
}

static uint32_t scd_bcd(uint32_t v) { return ((v / 10U) << 4) | (v % 10U); }

/* One step of the boot read: `count` Mode-1 user blocks from `lba` into sub-owned 2M Word RAM at `offset`, through the CDD (play) and the CDC
 * (decode, header match, DMA to Word RAM). Returns 0 with n->read_phase == DONE when complete, 0 with *result set on failure, 1 on a stop. */
static int scd_native_read_step(ScdNativeCtx *x, uint32_t *result, int *waited) {
  ScdNativeFirmware *n = &x->m->native;
  uint32_t v = 0U, h[4], pt = 0U, lo = 0U, hi = 0U, i;
  const uint64_t timeout = (uint64_t)SCD_NATIVE_READ_TIMEOUT_TICKS * (scd_tv(x->m)->ticks_per_second / 75U);
  *waited = 0;
  switch (n->read_phase) {
  case SCD_NRD_INIT:
    if (cdc_write(x, 15U, 0U) != 0 || cdc_write(x, 1U, 0x02U) != 0 || cdc_write(x, 10U, 0x84U) != 0 || cdc_write(x, 11U, 0U) != 0) return 1;
    if (cdd_command(x, 3U, n->read_lba, 1) != 0) return 1; /* play from the first block */
    n->read_since = x->m->now;
    n->read_last_pt = 0xFFFFFFFFU;
    n->read_phase = SCD_NRD_POLL;
    return 0;
  case SCD_NRD_POLL: {
    const uint32_t msf = n->read_lba + n->read_done + 150U;
    if (x->m->now - n->read_since > timeout) {
      *result = SCD_NATIVE_BOOT_READ_TIMEOUT;
      return 0;
    }
    if (cdc_read(x, 1U, &v) != 0) return 1; /* IFSTAT: DECI is active low */
    if ((v & 0x20U) != 0U) {
      *waited = 1;
      return 0;
    }
    if (cdc_read(x, 8U, &lo) != 0 || cdc_read(x, 9U, &hi) != 0) return 1;
    pt = lo | (hi << 8);
    if (pt == n->read_last_pt) {
      *waited = 1;
      return 0;
    }
    n->read_last_pt = pt;
    for (i = 0; i < 4U; ++i)
      if (cdc_read(x, 4U + i, &h[i]) != 0) return 1;
    if (cdc_read(x, 15U, &v) != 0) return 1; /* STAT3: releases DECI */
    if (h[0] != scd_bcd(msf / 4500U) || h[1] != scd_bcd((msf / 75U) % 60U) || h[2] != scd_bcd(msf % 75U) || h[3] != 0x01U) return 0;
    /* the block's 2048 user bytes (after its 4 header bytes) by DMA to Word RAM */
    if (wr(x, 0xFF8004U, 1U, 7U) != 0 || wr(x, 0xFF800AU, 2U, ((n->read_offset + n->read_done * 2048U) >> 3) & 0xFFFFU) != 0) return 1;
    if (cdc_write(x, 2U, 0xFFU) != 0 || cdc_write(x, 3U, 0x07U) != 0 || cdc_write(x, 4U, (pt + 4U) & 0xFFU) != 0 ||
        cdc_write(x, 5U, ((pt + 4U) >> 8) & 0x3FU) != 0 || cdc_write(x, 6U, 0U) != 0)
      return 1;
    n->read_phase = SCD_NRD_DMA;
    return 0;
  }
  case SCD_NRD_DMA:
    if (x->m->now - n->read_since > timeout) {
      *result = SCD_NATIVE_BOOT_READ_TIMEOUT;
      return 0;
    }
    if (rd(x, 0xFF8004U, 1U, &v) != 0) return 1; /* EDT */
    if ((v & 0x80U) == 0U) {
      *waited = 1;
      return 0;
    }
    if (cdc_write(x, 7U, 0U) != 0) return 1; /* DTACK */
    n->read_done += 1U;
    n->read_since = x->m->now;
    if (n->read_done < n->read_count) {
      n->read_phase = SCD_NRD_POLL;
      return 0;
    }
    if (cdd_command(x, 6U, 0U, 0) != 0) return 1; /* pause the drive where it is */
    n->read_phase = SCD_NRD_DONE;
    return 0;
  default: return 0;
  }
}

static void scd_native_read_begin(ScdNativeFirmware *n, uint32_t lba, uint32_t count, uint32_t offset) {
  n->read_lba = lba;
  n->read_count = count;
  n->read_offset = offset;
  n->read_done = 0U;
  n->read_phase = SCD_NRD_INIT;
}

/* _SETJMPTBL: A0 = the module's jump-offset table (words relative to A0, zero-terminated); up to four usercalls, an absent entry keeps its
 * slot. Leaves A2 after the last slot written (documented: breaks A2). */
static int scd_native_setjmptbl(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  const uint32_t base = c->a[0];
  uint32_t slot = SCD_NATIVE_SUB_USERCALL0 + 2U, i, off = 0U;
  for (i = 0; i < 4U; ++i) {
    if (rd(x, base + 2U * i, 2U, &off) != 0) return 1;
    if (off == 0U) break;
    if (wr(x, slot, 4U, base + ((off & 0x8000U) != 0U ? (off | UINT32_C(0xFFFF0000)) : off)) != 0) return 1; /* the offset word is signed */
    slot += 6U;
  }
  c->a[2] = slot;
  return 0;
}

/* ---- the sub kernel's CD layer (slice 2) --------------------------------------------------------------------------------- */
/* The _CDBIOS dispatcher, the level-4 drive process (one step per CDD 75 Hz interrupt) and the level-5 CDC process (one step per CDC
 * interrupt). Independently authored from the inventory's selector contracts (queued DRIVE / CD-ROM requests executed by the drive process,
 * immediate CDB / CDC calls, the result in the carry) and the machine contract (CDD section 8, CDC section 7). The devices are reached only
 * through their registers (rd/wr): ScdNativeCd is bookkeeping of what was asked, never a model of the drive. */

#define SCD_NATIVE_CD_TRANSFER 2048U       /* bytes CDCREAD prepares and CDCTRN moves after the 4-byte header: a Mode 1 block's user data ($800; A0
                                            * advances by as much). The manual's 2336-byte figure is the buffer the caller must provide; its load
                                            * sample keeps the returned A0 as the next load pointer, so a file loads contiguously. */
#define SCD_NATIVE_CD_HOLD_AT 3U           /* blocks held before the drive pauses: with the 2-block pre-seek and the block in flight at most six
                                              blocks reach the CDC's 16 KiB buffer between two drains, so no undelivered block is overwritten */
#define SCD_NATIVE_CD_INTERNAL_TOC 0xFFFFU /* the kernel's own TOC read at start-up */
#define SCD_NATIVE_CD_OPEN_END 0xFFFFFFFFU
#define SCD_NATIVE_CD_MSF_SECTORS 449850U /* sectors an MSF address can name: 99:59:74 is LBA 449849 (LBA + 150 never wraps below this) */
#define SCD_NATIVE_CDCTRN_FRAME 10U       /* CDCTRN's guest-stack progress frame: {words left.w, ring generation.l, A0 at the call.l} */
#define SCD_NATIVE_CD_STATUS 0xFF8038U     /* CDD RS0..RS9 */
#define SCD_NATIVE_GA_FADER 0xFF8034U      /* CD fader: volume in bits 14-4 */
#define SCD_NATIVE_CDD_END 0x0CU           /* CDD status (RS0): past the last track */
enum { SCD_NATIVE_MSC_CONTINUOUS = 0, SCD_NATIVE_MSC_ONCE, SCD_NATIVE_MSC_REPEAT }; /* music play modes (MSCPLAY / MSCPLAY1 MSCSEEK1 / MSCPLAYR) */
#define SCD_NATIVE_GA_IMASK 0xFF8033U
#define SCD_NATIVE_GA_CDC_MODE 0xFF8004U   /* EDT 7, DSR 6, DD 2-0 */
#define SCD_NATIVE_CDC_DEST_SUB 3U
enum { /* LC8951 register numbers (reads / writes share some) */
  SCD_NCDC_IFSTAT = 1, SCD_NCDC_IFCTRL = 1, SCD_NCDC_DBCL = 2, SCD_NCDC_DBCH = 3, SCD_NCDC_DACL = 4, SCD_NCDC_DACH = 5, SCD_NCDC_DTRG = 6,
  SCD_NCDC_DTACK = 7, SCD_NCDC_HEAD0 = 4, SCD_NCDC_PTL = 8, SCD_NCDC_PTH = 9, SCD_NCDC_CTRL0 = 10, SCD_NCDC_CTRL1 = 11, SCD_NCDC_STAT3 = 15
};

/* Where the last request must lead before _CDSTAT shows a settled state again. */
enum { SCD_NCE_NOTHING = 0, SCD_NCE_PLAY, SCD_NCE_SEEK, SCD_NCE_PAUSE, SCD_NCE_STOP, SCD_NCE_RESUME, SCD_NCE_SCAN, SCD_NCE_OPEN };
#define SCD_NATIVE_CD_EXPECT_TICKS 12U     /* ... and how long it may take: a drive that does not move (a pause with nothing playing) is settled, too */

static uint32_t scd_from_bcd(uint32_t v) { return ((v >> 4) & 0x0FU) * 10U + (v & 0x0FU); }

static uint32_t scd_header_of(uint32_t lba) {
  const uint32_t msf = lba + 150U;
  return (scd_bcd(msf / 4500U) << 24) | (scd_bcd((msf / 75U) % 60U) << 16) | (scd_bcd(msf % 75U) << 8) | 0x01U;
}

static int cdd_rx(ScdNativeCtx *x, uint32_t index, uint32_t *value) { return rd(x, SCD_NATIVE_CD_STATUS + index, 1U, value); }

static int cdd_rx_range(ScdNativeCtx *x, uint32_t first, uint32_t last, uint32_t *rx) {
  uint32_t i;
  for (i = first; i <= last; ++i)
    if (cdd_rx(x, i, &rx[i]) != 0) return 1;
  return 0;
}

/* A drive command; a TOC request code (TX3) takes precedence over the digit field it shares (applied after the digits). */
static int cd_send(ScdNativeCtx *x, uint32_t command, uint32_t tx3, const uint8_t *digits) {
  uint8_t tx[10] = {0};
  uint32_t i;
  tx[0] = (uint8_t)command;
  if (digits != NULL)
    for (i = 0; i < 6U; ++i) tx[2U + i] = digits[i];
  if (tx3 != 0U) tx[3] = (uint8_t)tx3;
  x->m->native.cd.sent = command;
  x->m->native.cd.sent_code = tx3;
  if (command != 0U && command != 2U) x->m->native.cd.hold_paused = 0U; /* any drive command but a status request replaces the kernel's hold pause */
  return cdd_tx(x, tx);
}

static int cd_play_at(ScdNativeCtx *x, uint32_t command, uint32_t lba) {
  uint8_t d[6];
  scd_msf_digits(lba, d);
  return cd_send(x, command, 0U, d);
}

static int cd_imask(ScdNativeCtx *x, uint32_t set, uint32_t clear) {
  uint32_t v = 0U;
  if (rd(x, SCD_NATIVE_GA_IMASK, 1U, &v) != 0) return 1;
  return wr(x, SCD_NATIVE_GA_IMASK, 1U, (v | set) & ~clear & 0xFFU);
}

static int cdc_decode(ScdNativeCtx *x, int on) {
  if (cdc_write(x, SCD_NCDC_IFCTRL, on ? 0x22U : 0x02U) != 0 || /* DOUTEN, and DECIEN while reading */
      cdc_write(x, SCD_NCDC_CTRL0, on ? 0x84U : 0x00U) != 0 ||  /* DECEN | WRRQ */
      cdc_write(x, SCD_NCDC_CTRL1, 0x00U) != 0)
    return 1;
  return on ? cd_imask(x, 0x20U, 0U) : cd_imask(x, 0U, 0x20U); /* IEN5: the CDC process */
}

static void cd_ring_clear(ScdNativeCd *cd) {
  cd->ring_head = 0U;
  cd->ring_count = 0U;
  cd->reading = 0U;
  cd->ring_gen += 1U; /* an interrupted CDCTRN of a discarded block must not complete */
}

/* A CD-ROM request's sectors - ROMREAD / ROMSEEK {sector}, ROMREADN {sector, count}, ROMREADE {first, last} - must be ones an MSF time can name. A range past the lead-out is a request like any
 * other: it ends at the disc's end. 0 when out of range; *detail names the offending value. */
static int cd_range_ok(uint32_t fn, uint32_t a, uint32_t b, uint32_t *detail) {
  const uint32_t limit = SCD_NATIVE_CD_MSF_SECTORS;
  *detail = fn == 0x0020U || fn == 0x0021U ? b : a;
  if (a >= limit) {
    *detail = a;
    return 0;
  }
  return fn == 0x0020U ? b <= limit - a : fn != 0x0021U || b < limit + 150U;
}

static uint32_t cd_preseek(uint32_t lba) { return lba >= 2U ? lba - 2U : 0U; }

/* A data read from `lba` up to `end` (exclusive; OPEN_END = until stopped); the drive pre-seeks two blocks earlier, earlier blocks are not kept. */
static int cd_rom_start(ScdNativeCtx *x, uint32_t lba, uint32_t end) {
  ScdNativeCd *cd = &x->m->native.cd;
  cd_ring_clear(cd);
  cd->msc_active = 0U; /* a data read replaces any music position */
  cd->msc_mode = SCD_NATIVE_MSC_CONTINUOUS;
  cd->rom_active = 1U;
  cd->rom_any = 0U;
  cd->rom_held = 0U;
  cd->rom_next = lba;
  cd->rom_end = end;
  cd->resume_lba = lba;
  cd->resume_rest = 0U;
  if (cdc_decode(x, 1) != 0) return 1;
  return cd_play_at(x, 3U, cd_preseek(lba));
}

static int cd_rom_stop(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  cd->rom_active = 0U;
  cd->rom_held = 0U;
  return cdc_decode(x, 0);
}

/* A request waits in one slot until the next drive tick; a newer one takes its place, as with the original (ADR 0370). Only the kernel's own TOC read at the start is never replaced. */
static void cd_queue_push(ScdNativeCd *cd, uint32_t fn, uint32_t a, uint32_t b) {
  const uint32_t keep = cd->queue_count != 0U && cd->queue[cd->queue_head].fn == SCD_NATIVE_CD_INTERNAL_TOC ? 1U : 0U;
  ScdNativeCdRequest *r = &cd->queue[(cd->queue_head + keep) % SCD_NATIVE_CD_QUEUE];
  r->fn = fn;
  r->a = a;
  r->b = b;
  cd->queue_count = keep + 1U;
}

static void cd_music_clear(ScdNativeCd *cd) {
  cd->msc_active = 0U;
  cd->msc_mode = SCD_NATIVE_MSC_CONTINUOUS;
  cd->msc_armed = 0U;
}

/* TOC acquisition: request 4 (first/last track), 3 (lead-out), then 5 for every track; one request per drive tick, its answer read on the next
 * (RS1 = the request code answered). */
static int cd_toc_step(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  uint32_t rx[10] = {0}, t;
  for (;;) {
    switch (cd->toc_phase) {
    case 1:
      cd->toc_phase = 2U;
      return cd_send(x, 2U, 4U, NULL);
    case 2:
      if (cd->rs1 != 4U) return cd_send(x, 2U, 4U, NULL);
      if (cdd_rx_range(x, 2U, 5U, rx) != 0) return 1;
      cd->first_track = rx[2] * 10U + rx[3];
      cd->last_track = rx[4] * 10U + rx[5];
      if (cd->first_track == 0U || cd->last_track < cd->first_track || cd->last_track > SCD_NATIVE_CD_MAX_TRACKS) {
        cd->toc_valid = 0U;
        cd->toc_phase = 0U;
        cd->busy = 0U;
        return 0;
      }
      cd->toc_phase = 3U;
      return cd_send(x, 2U, 3U, NULL);
    case 3:
      if (cd->rs1 != 3U) return cd_send(x, 2U, 3U, NULL);
      if (cdd_rx_range(x, 2U, 7U, rx) != 0) return 1;
      t = (rx[2] * 10U + rx[3]) * 4500U + (rx[4] * 10U + rx[5]) * 75U + rx[6] * 10U + rx[7];
      cd->leadout = t >= 150U ? t - 150U : 0U;
      cd->toc_track = cd->first_track;
      cd->toc_phase = 4U;
      continue; /* ask for the first track at once */
    case 4: {
      const uint8_t d[6] = {0U, 0U, (uint8_t)(cd->toc_track / 10U), (uint8_t)(cd->toc_track % 10U), 0U, 0U}; /* TX4/TX5 = the track's digits */
      cd->toc_phase = 5U;
      return cd_send(x, 2U, 5U, d);
    }
    case 5:
      if (cd->rs1 != 5U) {
        cd->toc_phase = 4U;
        return 0;
      }
      if (cdd_rx_range(x, 2U, 7U, rx) != 0) return 1;
      t = (rx[2] * 10U + rx[3]) * 4500U + (rx[4] * 10U + rx[5]) * 75U + (rx[6] & 0x07U) * 10U + rx[7];
      cd->track_start[cd->toc_track] = t >= 150U ? t - 150U : 0U;
      cd->track_data[cd->toc_track] = (uint8_t)((rx[6] & 0x08U) != 0U);
      if (cd->toc_track >= cd->last_track || (cd->toc_end != 0xFFU && cd->toc_track >= cd->toc_end)) {
        cd->toc_valid = 1U;
        if (cd->toc_read_last < cd->toc_track) cd->toc_read_last = cd->toc_track; /* what an earlier read of this disc found beyond DRVINIT's endTNO stays known */
        if (cd->toc_read_last == cd->toc_track) cd->toc_written = 0U; /* every entry is the disc's own again; after a shorter read the written ones beyond it stay */
        cd->toc_phase = 0U;
        cd->busy = 0U;
        if (cd->last_fn != 0x0010U) return 0; /* the kernel's own read at the start leaves the drive alone */
        cd_music_clear(cd);
        cd->expect_since = cd->ticks;
        if (cd->autoplay != 0U) { /* DRVINIT with auto-play: the drive goes on from where it stands, whatever startTNO names (observed) */
          cd->autoplay = 0U;
          cd->msc_active = 1U;
          cd->expect = SCD_NCE_PLAY;
          return cd_send(x, 7U, 0U, NULL);
        }
        cd->resume_lba = 0U; /* without it: whatever played ends, the drive rests at the start of the disc (observed; the original rests 5 sectors before it) */
        cd->resume_rest = 0U;
        cd->expect = SCD_NCE_SEEK;
        return cd_play_at(x, 4U, 0U);
      }
      cd->toc_track += 1U;
      cd->toc_phase = 4U;
      continue;
    default: return 0;
    }
  }
}

/* ---- CD-DA (music) and the fader ---- */

static int cd_music_track_fn(uint32_t fn) { return fn == 0x0011U || fn == 0x0012U || fn == 0x0013U || fn == 0x0015U || fn == 0x0019U; }
static int cd_music_time_fn(uint32_t fn) { return fn == 0x0014U || fn == 0x0016U; }

/* MSCPLAYT / MSCSEEKT time: BCD mm:ss:ff:00 (the low byte is padding). 0 when a digit is not BCD, ss >= 60, ff >= 75 or the time lies in the
 * lead-in (before 00:02:00). */
static int cd_time_lba(uint32_t t, uint32_t *lba) {
  const uint32_t mm = t >> 24, ss = (t >> 16) & 0xFFU, ff = (t >> 8) & 0xFFU;
  uint32_t msf;
  if ((mm & 0x0FU) > 9U || (mm >> 4) > 9U || (ss & 0x0FU) > 9U || (ss >> 4) > 9U || (ff & 0x0FU) > 9U || (ff >> 4) > 9U) return 0;
  if (scd_from_bcd(ss) >= 60U || scd_from_bcd(ff) >= 75U) return 0;
  msf = scd_from_bcd(mm) * 4500U + scd_from_bcd(ss) * 75U + scd_from_bcd(ff);
  if (msf < 150U) return 0;
  *lba = msf - 150U;
  return 1;
}

/* A music request's target, as the original finds it (ADR 0370): a track the TOC does not have, and track 0, is the disc's start; a data track is played like any other, without sound; a time may lie
 * anywhere. 0 only for a track number above 99 or a time that is not one. */
static int cd_music_ok(const ScdNativeCd *cd, uint32_t fn, uint32_t a, uint32_t *lba) {
  *lba = 0U;
  if (cd_music_track_fn(fn)) {
    if (a > SCD_NATIVE_CD_MAX_TRACKS) return 0;
    if (cd->toc_valid != 0U && a >= cd->first_track && a <= cd->toc_read_last) *lba = cd->track_start[a];
    return 1;
  }
  return cd_music_time_fn(fn) ? cd_time_lba(a, lba) : 0;
}

/* What the fader puts out: the volume scaled by the master volume ($400 = full). The register takes bits 14-4 of it; full scale is written as $3FF. */
static uint32_t cd_fader_level(const ScdNativeCd *cd) { return (cd->volume * cd->master_volume / 0x400U) & 0x0FFFU; }

static int cd_fader_write(ScdNativeCtx *x) {
  const uint32_t level = cd_fader_level(&x->m->native.cd);
  return wr(x, SCD_NATIVE_GA_FADER, 2U, ((level > 0x3FFU ? 0x3FFU : level) << 4) & 0xFFFFU);
}

/* ---- the LEDs and the state _CDSTAT shows (ADR 0370) ---- */


/* bit 1 = the green LED, bit 0 = the red one: steady, or the first for 20 and the second for 10 level-2 ticks; on a 50 Hz machine the first for 17 and the second for 8, the same half second (observed
 * on the European originals, ADR 0371). */
static const uint8_t cd_led_pattern[8][2] = {{3, 2}, {2, 2}, {3, 3}, {2, 0}, {3, 0}, {3, 1}, {1, 0}, {1, 1}};

static uint32_t cd_led_period(const ScdMachine *m) { return m->pal ? 25U : 30U; }
static uint8_t cd_led_lit(const ScdMachine *m, const ScdNativeCd *cd) { return cd_led_pattern[cd->led_mode & 7U][cd->led_ticks < (m->pal ? 17U : 20U) ? 0U : 1U]; }

static int cd_led_show(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  cd->led_lit = cd_led_lit(x->m, cd);
  return wr(x, 0xFF8000U, 1U, cd->led_lit);
}

static int cd_led_set(ScdNativeCtx *x, uint32_t mode) {
  ScdNativeCd *cd = &x->m->native.cd;
  cd->led_mode = mode;
  cd->led_ticks = 0U;
  return cd_led_show(x);
}

static int cd_led_tick(ScdNativeCtx *x) { /* level 2 */
  ScdNativeCd *cd = &x->m->native.cd;
  const uint32_t lit = cd->led_lit;
  cd->led_ticks = (cd->led_ticks + 1U) % cd_led_period(x->m);
  return cd_led_lit(x->m, cd) != lit ? cd_led_show(x) : 0;
}

static uint32_t cd_state_of(uint32_t rs0) {
  switch (rs0) {
  case 0x01U: return 0x01U;                                      /* playing */
  case 0x02U: return 0x08U;                                      /* seeking */
  case 0x03U: return 0x03U;                                      /* scanning */
  case 0x04U: case SCD_NATIVE_CDD_END: return 0x05U;             /* paused, or at the end of the disc */
  case 0x05U: return 0x40U;                                      /* tray open */
  case 0x0BU: return 0x10U;                                      /* no disc */
  default: return 0x00U;                                         /* stopped (and the drive's TOC / standby states) */
  }
}

/* Once per drive tick: the request in effect settles when the drive reports where it leads; the LEDs follow the drive until a program sets them. */
static int cd_state_step(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  const uint32_t now = cd->toc_phase != 0U ? 0x20U : cd->rom_held == 2U ? 0x01U : cd_state_of(cd->rs0); /* the kernel's own hold of a read is not a pause to the program */
  uint32_t mode;
  int settled;
  switch (cd->expect) {
  case SCD_NCE_PLAY: settled = cd->rs0 == 1U || cd->rs0 == 2U; break;
  case SCD_NCE_SEEK: settled = cd->rs0 == 2U || cd->rs0 == 4U; break;
  case SCD_NCE_PAUSE: settled = cd->rs0 == 4U; break;
  case SCD_NCE_STOP: settled = cd->rs0 == 0U || cd->rs0 == 9U; break;
  case SCD_NCE_RESUME: settled = cd->rs0 == 1U; break;
  case SCD_NCE_SCAN: settled = cd->rs0 == 3U; break;
  case SCD_NCE_OPEN: settled = cd->rs0 == 5U; break;
  default: settled = 1; break;
  }
  if (settled || cd->ticks - cd->expect_since > SCD_NATIVE_CD_EXPECT_TICKS || cd->toc_phase != 0U || cd->rs0 == SCD_NATIVE_CDD_END || cd->rs0 == 0x0BU || cd->rs0 == 0x05U) {
    cd->expect = SCD_NCE_NOTHING;
    cd->state = now;
  }
  if (cd->led_manual != 0U || cd->last_fn == 0x0015U || cd->last_fn == 0x0016U || cd->last_fn == 0x0019U) return 0; /* a music seek leaves the LEDs as they are */
  if (cd->expect != SCD_NCE_NOTHING) mode = cd->expect == SCD_NCE_RESUME || cd->expect == SCD_NCE_SCAN ? 2U : 1U;
  else mode = cd->state == 0x20U || cd->state == 0x10U || cd->state == 0x40U ? 0U : cd->state == 0x01U || cd->state == 0x03U ? 2U : 1U;
  return mode != cd->led_mode ? cd_led_set(x, mode) : 0;
}

/* FDRCHG's ramp: one step per drive tick (13.3 ms) toward the target. The rate counts units of what the fader puts out, so a lower master volume makes the steps of the volume larger. */
static int cd_fade_step(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  const uint32_t step = cd->master_volume == 0U ? 0xFFFFU : (cd->fade_rate * 0x400U + cd->master_volume - 1U) / cd->master_volume;
  if (cd->volume < cd->fade_target) cd->volume = cd->fade_target - cd->volume > step ? cd->volume + step : cd->fade_target;
  else cd->volume = cd->volume - cd->fade_target > step ? cd->volume - step : cd->fade_target;
  if (cd->volume == cd->fade_target) cd->fade_rate = 0U;
  return cd_fader_write(x);
}

static void cd_toc_clear(ScdNativeCd *cd) {
  cd->toc_valid = 0U;
  cd->toc_read_last = 0U;
  cd->toc_written = 0U;
  cd->resume_lba = 0U; /* another disc may come */
  cd->resume_rest = 0U;
  memset(cd->track_start, 0, sizeof cd->track_start);
  memset(cd->track_data, 0, sizeof cd->track_data);
}

static int cd_start_request(ScdNativeCtx *x, const ScdNativeCdRequest *r) {
  ScdNativeCd *cd = &x->m->native.cd;
  uint32_t lba = 0U;
  if (cd_music_track_fn(r->fn) || cd_music_time_fn(r->fn)) (void)cd_music_ok(cd, r->fn, r->a, &lba); /* by the TOC of now */
  cd->busy = 1U;
  cd->last_fn = r->fn;
  if (r->fn != 0x0003U && r->fn != 0x0004U) cd->standby = 0U; /* any other request gives up the position stand-by kept */
  cd->pause_ticks = 0U;
  cd->last_header = 0U;
  cd->expect_since = cd->ticks;
  switch (r->fn) {
  case 0x0002U: cd->expect = SCD_NCE_STOP; break;
  case 0x0003U: case 0x0008U: cd->expect = cd->standby == 0U ? SCD_NCE_PAUSE : SCD_NCE_NOTHING; break;
  case 0x0004U: cd->expect = SCD_NCE_RESUME; break;
  case 0x0005U: case 0x0006U: cd->expect = SCD_NCE_SCAN; break;
  case 0x0007U: cd->expect = cd->scan_paused != 0U ? SCD_NCE_PAUSE : SCD_NCE_RESUME; break;
  case 0x000AU: cd->expect = SCD_NCE_OPEN; break;
  case 0x0009U: cd->expect = cd->rom_active != 0U && cd->ring_count == 0U ? SCD_NCE_PLAY : SCD_NCE_NOTHING; break;
  case 0x0015U: case 0x0016U: case 0x0018U: case 0x0019U: cd->expect = SCD_NCE_SEEK; break;
  case 0x0010U: case SCD_NATIVE_CD_INTERNAL_TOC: cd->expect = SCD_NCE_NOTHING; break;
  default: cd->expect = SCD_NCE_PLAY; break;
  }
  switch (r->fn) {
  case SCD_NATIVE_CD_INTERNAL_TOC:
  case 0x0010U: /* DRVINIT {startTNO (bit 7: auto-play), endTNO ($FF: all)} */
    if (cd_rom_stop(x) != 0) return 1;
    cd->msc_mode = SCD_NATIVE_MSC_CONTINUOUS; /* music goes on until the TOC is read; the previous TOC answers CDBTOCREAD until the new one replaces it */
    cd->toc_end = r->b & 0xFFU;
    cd->autoplay = r->fn == 0x0010U && (r->a & 0x80U) != 0U ? 1U : 0U;
    if (r->fn == 0x0010U) cd->busy = 0U; /* CDBCHK says no more than that the request was taken; _CDSTAT shows the TOC being read */
    cd->toc_phase = 1U;
    return cd_toc_step(x);
  case 0x0002U: /* MSCSTOP */
    cd_music_clear(cd);
    if (cd_rom_stop(x) != 0 || cd_send(x, 1U, 0U, NULL) != 0) return 1;
    break;
  case 0x0011U: case 0x0012U: case 0x0013U: case 0x0014U: /* MSCPLAY (on through later tracks), MSCPLAY1 (once), MSCPLAYR (repeat), MSCPLAYT */
  case 0x0015U: case 0x0016U: case 0x0019U:               /* MSCSEEK, MSCSEEKT (seek and pause), MSCSEEK1 (seek, pause; plays once when resumed) */
    if (cd_rom_stop(x) != 0) return 1;
    cd->msc_active = 1U;
    cd->msc_mode = r->fn == 0x0012U || r->fn == 0x0019U ? SCD_NATIVE_MSC_ONCE : r->fn == 0x0013U ? SCD_NATIVE_MSC_REPEAT : SCD_NATIVE_MSC_CONTINUOUS;
    cd->msc_track = cd_music_track_fn(r->fn) ? r->a : 0U;
    cd->msc_armed = 0U; /* the end of the track counts only after the drive reported the track itself */
    cd->resume_lba = lba;
    cd->resume_rest = cd->msc_mode == SCD_NATIVE_MSC_ONCE ? 1U : 0U;
    if (cd_play_at(x, r->fn >= 0x0015U ? 4U : 3U, lba) != 0) return 1;
    break;
  case 0x0003U: /* MSCPAUSEON */
    cd->resume_plain = 1U;
    if (cd->standby == 0U && cd_send(x, 6U, 0U, NULL) != 0) return 1; /* in stand-by the drive already rests at its pause */
    break;
  case 0x0004U: /* MSCPAUSEOFF: the drive resumes where it stands, music position or not */
    if (cd->standby != 0U) { /* out of stand-by: seek the pause position and play */
      cd->standby = 0U;
      if (cd_play_at(x, 3U, cd->standby_lba) != 0) return 1;
      break;
    }
    if (cd->resume_plain == 0U) { /* the first one, and no pause before it: the last request's place again, as music; a one-track play that was stopped only rests there (observed). The original loops on a
                                     * stopped repeat play; here it plays on */
      const uint32_t rest = cd->resume_rest != 0U && cd->msc_active == 0U ? 1U : 0U;
      cd->resume_plain = 1U;
      if (cd_rom_stop(x) != 0) return 1;
      cd->msc_active = 1U;
      cd->msc_armed = 0U;
      if (cd_play_at(x, rest != 0U ? 4U : 3U, cd->resume_lba) != 0) return 1;
      if (rest != 0U) cd->expect = SCD_NCE_SEEK;
      break;
    }
    if (cd_send(x, 7U, 0U, NULL) != 0) return 1;
    break;
  case 0x0005U: case 0x0006U: /* MSCSCANFF, MSCSCANFR: a data read ends; a scan that started from a pause goes back to it */
    cd->resume_plain = 1U;
    if (cd->rom_active != 0U && cd_rom_stop(x) != 0) return 1;
    if (cd->rs0 != 0x03U) cd->scan_paused = cd->rs0 == 0x04U ? 1U : 0U;
    if (cd_send(x, r->fn == 0x0005U ? 8U : 9U, 0U, NULL) != 0) return 1;
    break;
  case 0x0007U: /* MSCSCANOFF */
    cd->resume_plain = 1U;
    if (cd_send(x, cd->scan_paused != 0U ? 6U : 7U, 0U, NULL) != 0) return 1;
    cd->scan_paused = 0U;
    break;
  case 0x000AU: /* DRVOPEN: nothing known about the disc holds once the tray has been open */
    if (cd_rom_stop(x) != 0) return 1;
    cd_ring_clear(cd);
    cd_music_clear(cd);
    cd_toc_clear(cd);
    if (cd_send(x, 0x0DU, 0U, NULL) != 0) return 1;
    break;
  case 0x0008U: /* ROMPAUSEON */
    if (cd->rom_active != 0U) cd->rom_held = 1U;
    if (cd_send(x, 6U, 0U, NULL) != 0 || cdc_write(x, SCD_NCDC_CTRL0, 0x00U) != 0) return 1;
    break;
  case 0x0009U: /* ROMPAUSEOFF */
    if (cd->rom_active != 0U && cd->ring_count != 0U) {
      cd->rom_held = 2U; /* undelivered blocks are held: the drive process resumes once they are drained, never over them */
    } else if (cd->rom_active != 0U) {
      cd->rom_held = 0U;
      if (cdc_write(x, SCD_NCDC_CTRL0, 0x84U) != 0 || cd_play_at(x, 3U, cd_preseek(cd->rom_next)) != 0) return 1;
    }
    break;
  case 0x0017U: /* ROMREAD */
    if (cd_rom_start(x, r->a, SCD_NATIVE_CD_OPEN_END) != 0) return 1;
    break;
  case 0x0020U: /* ROMREADN {sector, count}; a count of 0 is one block (observed) */
    if (cd_rom_start(x, r->a, r->a + (r->b != 0U ? r->b : 1U)) != 0) return 1;
    break;
  case 0x0021U: /* ROMREADE {first, last}: the original compares the second long with the absolute frame number - sector + 150 - of each block it delivered, so at least one comes (observed) */
    if (cd_rom_start(x, r->a, r->b > r->a + 150U ? r->b - 149U : r->a + 1U) != 0) return 1;
    break;
  case 0x0018U: /* ROMSEEK */
    cd_music_clear(cd);
    cd->resume_lba = r->a;
    cd->resume_rest = 0U;
    if (cd_rom_stop(x) != 0 || cd_play_at(x, 4U, r->a) != 0) return 1;
    break;
  default: break;
  }
  cd->busy = 0U;
  return 0;
}

/* Level 4 (CDD, once per drive tick): the drive process. */
static int cd_level4(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  uint32_t rx[10] = {0}, v;
  int track_report = 0;
  if (cdd_rx(x, 0U, &cd->rs0) != 0 || cdd_rx(x, 1U, &cd->rs1) != 0) return 1;
  if (cd->toc_phase == 0U && cd->rs1 <= 2U) { /* the report asked for a tick ago: absolute time, time in the track, track number */
    if (cdd_rx_range(x, 2U, 8U, rx) != 0) return 1;
    v = ((rx[2] * 16U + rx[3]) << 24) | ((rx[4] * 16U + rx[5]) << 16) | ((rx[6] * 16U + rx[7]) << 8) | rx[8];
    if (cd->rs1 == 0U) cd->abs_msf = v;
    if (cd->rs1 == 1U) cd->rel_msf = v;
    if (cd->rs1 == 2U) {
      cd->drive_track = rx[2] < 10U && rx[3] < 10U ? rx[2] * 10U + rx[3] : 0U; /* $A digits: past the end */
      cd->song = cd->drive_track != 0U ? cd->drive_track : cd->last_track;
      track_report = 1;
    }
  } else if (cd->rs1 == 0x0FU) { /* the drive has no position (it seeks, or stands still) */
    cd->abs_msf = UINT32_C(0xFFFFFFFF);
    cd->rel_msf = UINT32_C(0xFFFFFFFF);
    cd->song = 0xFFFFU;
  }
  if (cd_state_step(x) != 0) return 1;
  cd->ticks += 1U;
  if (cd->fade_rate != 0U && cd_fade_step(x) != 0) return 1; /* FDRCHG: every tick, whatever else the drive process does */
  if (cd->toc_phase != 0U) return cd_toc_step(x);
  if (cd->rom_active != 0U && cd->rom_held == 2U && cd->ring_count == 0U) { /* every held block was delivered: resume where the read stopped */
    cd->rom_held = 0U;
    if (cdc_write(x, SCD_NCDC_CTRL0, 0x84U) != 0) return 1;
    return cd_play_at(x, 3U, cd_preseek(cd->rom_next));
  }
  if (cd->rom_active != 0U && cd->rs0 == SCD_NATIVE_CDD_END && cd->queue_count == 0U) /* a read past the disc's last sector: nothing more will come (the original tries a few times) */
    return cd_rom_stop(x);
  if (track_report && cd->msc_active != 0U && cd->msc_mode != SCD_NATIVE_MSC_CONTINUOUS) { /* MSCPLAY1 / MSCSEEK1 / MSCPLAYR: the end of the track */
    if (cd->msc_armed == 0U) {
      if (cd->drive_track == cd->msc_track) cd->msc_armed = 1U;
    } else if (cd->rs0 == SCD_NATIVE_CDD_END || (cd->rs0 == 0x01U && cd->drive_track != cd->msc_track)) { /* playing, the drive left the track (next track's pregap), or the end */
      if (cd->msc_mode == SCD_NATIVE_MSC_REPEAT) {
        cd->msc_armed = 0U;
        return cd_play_at(x, 3U, cd->track_start[cd->msc_track]);
      }
      cd->resume_plain = 1U; /* once: pause there. The mode stays, so MSCPAUSEOFF resumes and pauses again at once (observed, ADR 0370) */
      return cd_send(x, 6U, 0U, NULL);
    }
  }
  if (cd->msc_active != 0U && cd->rs0 == 0x04U && cd->standby_after != 0U && cd->standby == 0U && cd->queue_count == 0U) { /* CDBPAUSE: a music pause becomes stand-by */
    cd->pause_ticks += 1U;
    if (cd->pause_ticks >= cd->standby_after) {
      uint32_t lba = 0U;
      if (cd_time_lba(cd->abs_msf & UINT32_C(0xFFFFFF00), &lba)) {
        cd->standby = 1U;
        cd->standby_lba = lba;
        cd->pause_ticks = 0U;
        return cd_send(x, 1U, 0U, NULL); /* the drive stops turning */
      }
    }
  } else if (cd->rs0 != 0x04U) {
    cd->pause_ticks = 0U;
  }
  if (cd->queue_count != 0U) {
    const ScdNativeCdRequest r = cd->queue[cd->queue_head];
    cd->queue_head = (cd->queue_head + 1U) % SCD_NATIVE_CD_QUEUE;
    cd->queue_count -= 1U;
    return cd_start_request(x, &r);
  }
  if (cd->rs1 == 0x0FU || cd->rs0 == 0U || cd->rs0 == 9U) return cd_send(x, 0U, 0U, NULL); /* it seeks or stands still: the status alone, until the drive has a position to report */
  cd->report = (cd->report + 1U) % 3U; /* nothing else to do: the next of the three reports */
  return cd_send(x, 2U, cd->report, NULL);
}

/* Level 5 (CDC): a transfer ended (release it) and/or a block was decoded (keep it in the ring when it is the one the read wants). */
static int cd_level5(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  uint32_t ifstat = 0U, lo = 0U, hi = 0U, h[4] = {0U, 0U, 0U, 0U}, v = 0U, header, i;
  if (cdc_read(x, SCD_NCDC_IFSTAT, &ifstat) != 0) return 1;
  if ((ifstat & 0x40U) == 0U && cdc_write(x, SCD_NCDC_DTACK, 0U) != 0) return 1; /* DTEI is active low */
  if ((ifstat & 0x20U) != 0U) return 0;                                             /* DECI is active low */
  if (cdc_read(x, SCD_NCDC_PTL, &lo) != 0 || cdc_read(x, SCD_NCDC_PTH, &hi) != 0) return 1;
  for (i = 0; i < 4U; ++i)
    if (cdc_read(x, SCD_NCDC_HEAD0 + i, &h[i]) != 0) return 1;
  if (cdc_read(x, SCD_NCDC_STAT3, &v) != 0) return 1; /* releases DECI */
  header = (h[0] << 24) | (h[1] << 16) | (h[2] << 8) | h[3];
  cd->last_header = header;
  if (cd->rom_active == 0U || cd->rom_held != 0U || cd->ring_count >= SCD_NATIVE_CD_RING) return 0;
  if (cd->rom_any != 0U ? (header & 0xFFU) == 0U : header != scd_header_of(cd->rom_next)) return 0;
  if (cd->rom_any != 0U) {
    const uint32_t msf = scd_from_bcd(h[0]) * 4500U + scd_from_bcd(h[1]) * 75U + scd_from_bcd(h[2]);
    cd->rom_next = msf >= 150U ? msf - 150U : 0U;
  }
  {
    const uint32_t slot = (cd->ring_head + cd->ring_count) % SCD_NATIVE_CD_RING;
    cd->ring_pt[slot] = (lo | (hi << 8)) & 0xFFFFU;
    cd->ring_header[slot] = header;
    cd->ring_count += 1U;
  }
  cd->rom_next += 1U;
  if (cd->rom_end != SCD_NATIVE_CD_OPEN_END && cd->rom_next >= cd->rom_end) { /* ROMREADN / ROMREADE end by themselves: pause, stop the CDC */
    cd->rom_active = 0U;
    cd->last_header = 0U;
    cd->expect = SCD_NCE_PAUSE;
    cd->expect_since = cd->ticks;
    if (cd_send(x, 6U, 0U, NULL) != 0) return 1;
    return cdc_write(x, SCD_NCDC_CTRL0, 0x00U);
  }
  if (cd->ring_count >= SCD_NATIVE_CD_HOLD_AT) { /* hold: pause the drive and stop writing so no undelivered block is overwritten */
    cd->rom_held = 2U;
    if (cd_send(x, 6U, 0U, NULL) != 0) return 1;
    cd->hold_paused = 1U; /* the kernel, not the caller, paused the drive: CDCSTART may resume it */
    return cdc_write(x, SCD_NCDC_CTRL0, 0x00U);
  }
  return 0;
}

/* The kernel's CD layer start (before _USERCALL0): HOCK, the initial TOC read (queued), IEN4 (the drive process runs from here on). */
static int cd_init(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  memset(cd, 0, sizeof *cd);
  cd->volume = 0x400U;
  cd->master_volume = 0x400U;
  cd->abs_msf = UINT32_C(0xFFFFFFFF);
  cd->rel_msf = UINT32_C(0xFFFFFFFF);
  cd->song = 0xFFFFU;
  cd_queue_push(cd, SCD_NATIVE_CD_INTERNAL_TOC, 1U, 0xFFU);
  if (wr(x, 0xFF8037U, 1U, 0x04U) != 0 || cd_led_set(x, 0U) != 0) return 1;
  return cd_imask(x, 0x10U, 0U);
}

/* _CDBIOS returns: the result in the carry (the other condition codes clear), D0-D1/A0-A1 as the selector left them. */
static int cdbios_return(ScdNativeCtx *x, uint32_t carry) {
  ScdCpu *c = scd_nc(x);
  c->sr = (uint16_t)((c->sr & 0xFF00U) | (carry & 1U));
  return rts(x);
}

static int cdbios_invalid(ScdNativeCtx *x, uint32_t selector, uint32_t detail) {
  return fault(x, SCD_NATIVE_FAULT_INVALID_REQUEST, SCD_NATIVE_SUB_CDBIOS, selector, detail);
}

static int cdbios_queued(ScdNativeCtx *x, uint32_t selector, uint32_t a, uint32_t b) {
  cd_queue_push(&x->m->native.cd, selector, a, b);
  return cdbios_return(x, 0U);
}

/* A guarded (2M Word RAM) destination is touched before any side effect of the step: a sub step that must wait for Word RAM is abandoned and
 * retried whole, and a host-data word once read cannot be read again. One byte read decides for the whole range (ownership is mode-wide). */
static int cd_probe(ScdNativeCtx *x, uint32_t address, uint32_t length) {
  uint32_t lo = address & UINT32_C(0x00FFFFFF), hi, v = 0U;
  if (length == 0U || x->cpu != SCD_SUB) return 0; /* main never waits */
  hi = lo + length - 1U;
  if (hi < SCD_NATIVE_WORD_RAM_SUB || lo >= 0x0C0000U) return 0;
  return rd(x, lo < SCD_NATIVE_WORD_RAM_SUB ? SCD_NATIVE_WORD_RAM_SUB : lo, 1U, &v);
}

/* CDBTOCWRITE (A0 -> entries of four BCD bytes: minute, second, frame with bit 7 = data track, track number): tracks the last TOC read did not cover (DRVINIT's endTNO) or
 * other starts for those it did. The end mark's value is not documented; the table ends at the first entry that is none: a track number that is not 1-99 in BCD or a time that is no time. The table is
 * checked whole before anything is written: every entry must name a track of the disc, the starts must ascend below the lead-out, and no gap may be left. */
static int cdbios_toc_write(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  ScdNativeCd *cd = &x->m->native.cd;
  uint32_t start[SCD_NATIVE_CD_MAX_TRACKS + 1U], i, t, last;
  uint8_t data[SCD_NATIVE_CD_MAX_TRACKS + 1U];
  if (cd->toc_valid == 0U) return cdbios_invalid(x, 0x0082U, 0U); /* not without a TOC */
  memcpy(start, cd->track_start, sizeof start);
  memcpy(data, cd->track_data, sizeof data);
  last = cd->toc_read_last;
  for (i = 0; i < SCD_NATIVE_CD_MAX_TRACKS; ++i) {
    uint32_t e = 0U, lba = 0U, track;
    if (rd(x, c->a[0] + 4U * i, 4U, &e) != 0) return 1;
    track = scd_from_bcd(e & 0xFFU);
    if ((e & 0x0FU) > 9U || (e & 0xF0U) > 0x90U || track == 0U || !cd_time_lba(e & UINT32_C(0xFFFF7F00), &lba)) break;
    if (track < cd->first_track || track > cd->last_track || lba >= cd->leadout) return cdbios_invalid(x, 0x0082U, e);
    start[track] = lba;
    data[track] = (uint8_t)((e >> 15) & 1U);
    if (track > last) last = track;
  }
  for (t = cd->first_track + 1U; t <= last; ++t)
    if (start[t] <= start[t - 1U]) return cdbios_invalid(x, 0x0082U, t); /* a track left out, or starts that do not ascend */
  memcpy(cd->track_start, start, sizeof start);
  memcpy(cd->track_data, data, sizeof data);
  cd->toc_read_last = last;
  if (cd->toc_phase == 0U) cd->toc_track = last; /* a read that is still running keeps its cursor: its replies belong to the track it asked for */
  cd->toc_written = 1U;
  return cdbios_return(x, 0U);
}

static void cd_subcode_clear(ScdNativeCd *cd) {
  cd->scd_mode = cd->scd_head = cd->scd_count = cd->scd_have_last = cd->scd_crc_errors = cd->scd_lost = 0U;
  memset(cd->scd_q, 0, sizeof cd->scd_q);
  memset(cd->scd_last, 0, sizeof cd->scd_last);
}

/* Level 6 (ADR 0368): a sector's subcode is in the Gate Array's buffer. The Q code is gathered from bit 6 of its 96 symbols and checked; SCDPQ's 12 bytes are Q's first six, the P flag, the
 * absolute time and the CRC result (0 = good). */
static int cd_level6(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  uint8_t q[12] = {0}, out[12];
  uint32_t at = 0U, i, v = 0U, p = 0U;
  uint16_t crc;
  if (rd(x, 0xFF8069U, 1U, &at) != 0) return 1;
  for (i = 0; i < 96U; i += 2U) {
    if (rd(x, 0xFF8100U + ((at + i) & 0x7EU), 2U, &v) != 0) return 1;
    p += (v >> 15) & 1U;
    q[i / 8U] = (uint8_t)(q[i / 8U] | (((v >> 14) & 1U) << (7U - i % 8U)) | (((v >> 6) & 1U) << (6U - i % 8U)));
  }
  if ((cd->scd_mode & 2U) == 0U) return 0;
  crc = (uint16_t)(scd_subcode_crc(q, 10U) ^ (((uint32_t)q[10] << 8) | q[11]));
  memcpy(out, q, 12U);
  out[6] = p > 24U ? 1U : 0U; /* the flag is the same in every symbol of a sector */
  out[10] = (uint8_t)(crc >> 8);
  out[11] = (uint8_t)crc;
  if (crc != 0U) cd->scd_crc_errors += 1U;
  memcpy(cd->scd_last, out, 12U);
  cd->scd_have_last = 1U;
  if (cd->scd_count >= SCD_NATIVE_SUBCODE_QUEUE) { /* the oldest gives way */
    cd->scd_head = (cd->scd_head + 1U) % SCD_NATIVE_SUBCODE_QUEUE;
    cd->scd_count -= 1U;
    cd->scd_lost += 1U;
  }
  memcpy(cd->scd_q[(cd->scd_head + cd->scd_count) % SCD_NATIVE_SUBCODE_QUEUE], out, 12U);
  cd->scd_count += 1U;
  return 0;
}

/* CDCREAD's preparation of the oldest decoded block for a host transfer. */
static int cd_prepare_block(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  const uint32_t pt = cd->ring_pt[cd->ring_head];
  if (cdc_write(x, SCD_NCDC_DBCL, (SCD_NATIVE_CD_TRANSFER - 1U) & 0xFFU) != 0 || cdc_write(x, SCD_NCDC_DBCH, (SCD_NATIVE_CD_TRANSFER - 1U) >> 8) != 0 ||
      cdc_write(x, SCD_NCDC_DACL, (pt + 4U) & 0xFFU) != 0 || cdc_write(x, SCD_NCDC_DACH, ((pt + 4U) >> 8) & 0x3FU) != 0 || cdc_write(x, SCD_NCDC_DTRG, 0U) != 0)
    return 1;
  cd->reading = 1U;
  cd->ring_gen += 1U; /* the data stream now carries this block */
  cd->cur_header = cd->ring_header[cd->ring_head];
  cd->ring_head = (cd->ring_head + 1U) % SCD_NATIVE_CD_RING;
  cd->ring_count -= 1U;
  return 0;
}

/* ---- _CDBOOT (ADR 0368): which disc is in the drive, and can it be booted ----
 *
 * CBTOPENDISC and CBTCHKDISC make a request, CBTINT - which the caller runs on every vertical interrupt - works on it one step per call through the same drive and decoder services a
 * program uses, CBTOPENSTAT and CBTCHKSTAT ask for the outcome. The check waits while the tray is open, reads the TOC when none is known, and, when the disc has a data track at its start,
 * reads block 0 into the caller's $800-byte buffer and looks at its identifier. */
enum { SCD_NBT_IDLE = 0, SCD_NBT_OPEN, SCD_NBT_CHECK, SCD_NBT_TOC, SCD_NBT_READ, SCD_NBT_BLOCK, SCD_NBT_COPY };
enum { SCD_NBT_TYPE_NONE = 0, SCD_NBT_TYPE_MUSIC, SCD_NBT_TYPE_ROM, SCD_NBT_TYPE_MIXED, SCD_NBT_TYPE_SYSTEM, SCD_NBT_TYPE_DATA, SCD_NBT_TYPE_BOOT, SCD_NBT_TYPE_GAME, SCD_NBT_TYPE_NOT_READY = 0xFFFF };

static void cbt_finish(ScdNativeCd *cd, uint32_t type) {
  cd->cbt_phase = SCD_NBT_IDLE;
  cd->cbt_type = type;
}

static int cbt_int(ScdNativeCtx *x) {
  ScdNativeCd *cd = &x->m->native.cd;
  uint32_t i, v = 0U, status = 0U, audio = 0U, data = 0U;
  if (cd->cbt_phase == SCD_NBT_IDLE) return 0;
  if (cdd_rx(x, 0U, &status) != 0) return 1;
  if (cd->cbt_phase == SCD_NBT_OPEN) {
    if (status == 0x05U) cbt_finish(cd, SCD_NBT_TYPE_NOT_READY);
    return 0;
  }
  if (status == 0x05U) { /* open: the disc is not known until the tray closes */
    cd->cbt_phase = SCD_NBT_CHECK;
    return 0;
  }
  if (status == 0x0BU) {
    cbt_finish(cd, SCD_NBT_TYPE_NONE);
    return 0;
  }
  switch (cd->cbt_phase) {
  case SCD_NBT_CHECK:
    if (cd->queue_count != 0U || cd->toc_phase != 0U) return 0; /* requests made before come first */
    if (cd->toc_valid == 0U) cd_queue_push(cd, SCD_NATIVE_CD_INTERNAL_TOC, 1U, 0xFFU);
    cd->cbt_phase = SCD_NBT_TOC;
    return 0;
  case SCD_NBT_TOC:
    if (cd->queue_count != 0U || cd->toc_phase != 0U) return 0;
    if (cd->toc_valid == 0U) { /* the drive has no TOC to give */
      cbt_finish(cd, SCD_NBT_TYPE_NONE);
      return 0;
    }
    if (cd->track_data[cd->first_track] == 0U) {
      cbt_finish(cd, SCD_NBT_TYPE_MUSIC);
      return 0;
    }
    cd_queue_push(cd, 0x0020U, cd->track_start[cd->first_track], 1U);
    cd->cbt_phase = SCD_NBT_READ;
    return 0;
  case SCD_NBT_READ:
    if (cd->queue_count == 0U && cd->toc_phase == 0U) cd->cbt_phase = SCD_NBT_BLOCK;
    return 0;
  case SCD_NBT_BLOCK:
    if (cd->ring_count == 0U) {
      if (cd->rom_active == 0U) cbt_finish(cd, SCD_NBT_TYPE_NOT_READY); /* another request took the drive */
      return 0;
    }
    if (wr(x, SCD_NATIVE_GA_CDC_MODE, 1U, SCD_NATIVE_CDC_DEST_SUB) != 0 || cd_prepare_block(x) != 0) return 1;
    cd->cbt_done = 0U;
    cd->cbt_phase = SCD_NBT_COPY;
    return 0;
  default: /* COPY */
    if (cd->reading == 0U) {
      cbt_finish(cd, SCD_NBT_TYPE_NOT_READY);
      return 0;
    }
    if (cd_probe(x, cd->cbt_buffer + cd->cbt_done, SCD_NATIVE_COPY_CHUNK) != 0) return 1;
    for (i = 0; i < SCD_NATIVE_COPY_CHUNK; i += 2U) {
      if (rd(x, SCD_NATIVE_GA_CDC_MODE, 1U, &v) != 0) return 1;
      if ((v & 0x40U) == 0U) {
        cd->reading = 0U;
        cbt_finish(cd, SCD_NBT_TYPE_NOT_READY);
        return 0;
      }
      if (rd(x, 0xFF8008U, 2U, &v) != 0 || wr(x, cd->cbt_buffer + cd->cbt_done + i, 2U, v) != 0) return 1;
    }
    cd->cbt_done += SCD_NATIVE_COPY_CHUNK;
    if (cd->cbt_done < SCD_NATIVE_CD_TRANSFER) return 0;
    cd->ring_gen += 1U;
    cd->reading = 0U;
    {
      static const struct { const char *id; uint32_t length, type; } ids[4] = {
          {"SEGADISCSYSTEM", 14U, SCD_NBT_TYPE_SYSTEM}, {"SEGADATADISC", 12U, SCD_NBT_TYPE_DATA}, {"SEGABOOTDISC", 12U, SCD_NBT_TYPE_BOOT}, {"SEGADISC ", 9U, SCD_NBT_TYPE_GAME}};
      uint8_t name[14];
      for (i = 0; i < sizeof name; ++i) {
        if (rd(x, cd->cbt_buffer + i, 1U, &v) != 0) return 1;
        name[i] = (uint8_t)v;
      }
      for (i = 0; i < 4U; ++i)
        if (memcmp(name, ids[i].id, ids[i].length) == 0) {
          cbt_finish(cd, ids[i].type);
          return 0;
        }
    }
    for (i = cd->first_track; i <= cd->toc_read_last; ++i) {
      if (cd->track_data[i] != 0U) ++data;
      else ++audio;
    }
    cbt_finish(cd, audio != 0U && data != 0U ? SCD_NBT_TYPE_MIXED : SCD_NBT_TYPE_ROM);
    return 0;
  }
}

static int scd_native_cdboot(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  ScdNativeCd *cd = &x->m->native.cd;
  const uint32_t fn = c->d[0] & 0xFFFFU;
  switch (fn) {
  case 0x0000U: /* CBTINIT: forget any request; a block being read for one is dropped */
    if (cd->cbt_phase >= SCD_NBT_READ && cd_rom_stop(x) != 0) return 1;
    if (cd->cbt_phase >= SCD_NBT_READ) cd_ring_clear(cd);
    cd->cbt_buffer = cd->cbt_done = 0U;
    cbt_finish(cd, SCD_NBT_TYPE_NOT_READY);
    return cdbios_return(x, 0U);
  case 0x0001U: /* CBTINT */
    if (cbt_int(x) != 0) return 1;
    return cdbios_return(x, 0U);
  case 0x0002U: /* CBTOPENDISC: busy while CBTINT still works on a request */
    if (cd->cbt_phase != SCD_NBT_IDLE) return cdbios_return(x, 1U);
    cd_queue_push(cd, 0x000AU, 0U, 0U);
    cd->cbt_phase = SCD_NBT_OPEN;
    return cdbios_return(x, 0U);
  case 0x0003U: /* CBTOPENSTAT */
    return cdbios_return(x, cd->cbt_phase == SCD_NBT_OPEN ? 1U : 0U);
  case 0x0004U: /* CBTCHKDISC: A0 -> $800 bytes; a check already running starts again (observed, ADR 0370) */
    if (cd->cbt_phase == SCD_NBT_OPEN) return cdbios_return(x, 1U);
    if (cd->cbt_phase >= SCD_NBT_READ) {
      if (cd_rom_stop(x) != 0) return 1;
      cd_ring_clear(cd);
    }
    if ((c->a[0] & 1U) != 0U) return fault(x, SCD_NATIVE_FAULT_INVALID_REQUEST, SCD_NATIVE_SUB_CDBOOT, fn, c->a[0]);
    cd->cbt_buffer = c->a[0] & UINT32_C(0x00FFFFFF);
    cd->cbt_type = SCD_NBT_TYPE_NOT_READY;
    cd->cbt_done = 0U;
    cd->cbt_phase = SCD_NBT_CHECK;
    return cdbios_return(x, 0U);
  case 0x0005U: /* CBTCHKSTAT: D0.W the disc type, -1 while none is known */
    c->d[0] = (c->d[0] & UINT32_C(0xFFFF0000)) | (cd->cbt_phase != SCD_NBT_IDLE ? SCD_NBT_TYPE_NOT_READY : cd->cbt_type);
    return cdbios_return(x, cd->cbt_phase != SCD_NBT_IDLE ? 1U : 0U);
  default: return fault(x, SCD_NATIVE_FAULT_UNKNOWN_SELECTOR, SCD_NATIVE_SUB_CDBOOT, fn, 0U); /* $06-$09: no public contract */
  }
}

/* _CDBOOT's sibling: the CD-BIOS. D0.W selects; the implemented selectors are the CD-ROM / CDC / status subset (slice 2) and the CD-DA
 * play / seek / pause selectors with FDRCHG (ADR 0366 section 2.9). */
static int scd_native_cdbios(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  ScdNativeCd *cd = &x->m->native.cd;
  const uint32_t fn = c->d[0] & 0xFFFFU;
  uint32_t a = 0U, b = 0U, v = 0U;
  switch (fn) {
  case 0x0002U: case 0x0008U: case 0x0009U: /* MSCSTOP, ROMPAUSEON, ROMPAUSEOFF */
  case 0x0003U: case 0x0004U:                /* MSCPAUSEON, MSCPAUSEOFF: always the drive's pause / resume */
  case 0x0005U: case 0x0006U: case 0x0007U: case 0x000AU: /* MSCSCANFF, MSCSCANFR, MSCSCANOFF, DRVOPEN (ADR 0368) */
    return cdbios_queued(x, fn, 0U, 0U);
  case 0x0011U: case 0x0012U: case 0x0013U: case 0x0015U: case 0x0019U: /* MSCPLAY, MSCPLAY1, MSCPLAYR, MSCSEEK, MSCSEEK1: A0 -> TNO.w */
  case 0x0014U: case 0x0016U:                                         /* MSCPLAYT, MSCSEEKT: A0 -> time.l BCD mm:ss:ff:00 */
    if (rd(x, c->a[0], cd_music_time_fn(fn) ? 4U : 2U, &a) != 0) return 1;
    if (!cd_music_ok(cd, fn, a, &v)) return cdbios_invalid(x, fn, a); /* no track number / no time */
    return cdbios_queued(x, fn, a, 0U);
  case 0x0010U: /* DRVINIT: A0 -> {startTNO.b, endTNO.b} */
    if (rd(x, c->a[0], 1U, &a) != 0 || rd(x, c->a[0] + 1U, 1U, &b) != 0) return 1;
    if ((a & 0x7FU) == 0U || (a & 0x7FU) > SCD_NATIVE_CD_MAX_TRACKS || (b != 0xFFU && (b == 0U || b > SCD_NATIVE_CD_MAX_TRACKS)))
      return cdbios_invalid(x, fn, (a << 8) | b);
    return cdbios_queued(x, fn, a, b);
  case 0x0017U: case 0x0018U: /* ROMREAD, ROMSEEK: A0 -> sector.l */
  case 0x0020U: case 0x0021U: /* ROMREADN {sector, count}, ROMREADE {first, last} */
    if (rd(x, c->a[0], 4U, &a) != 0 || ((fn == 0x0020U || fn == 0x0021U) && rd(x, c->a[0] + 4U, 4U, &b) != 0)) return 1;
    if (!cd_range_ok(fn, a, b, &v)) return cdbios_invalid(x, fn, v); /* outside what a time can name */
    return cdbios_queued(x, fn, a, b);
  case 0x0080U: /* CDBCHK: carry set while a request is queued or running */
    return cdbios_return(x, cd->queue_count != 0U || cd->busy != 0U);
  case 0x0081U: { /* CDBSTAT: rebuild _CDSTAT (inventory sub.cdstat) and _BOOTSTAT behind it, and return the address in A0 */
    uint8_t s[40];
    uint32_t hi, lo, i;
    hi = cd->expect != SCD_NCE_NOTHING ? cd->state | 0x80U : cd->state; /* bit 7: the last request has not taken effect yet */
    if (cd->last_fn == 0x0018U) lo = cd->state == 0x05U && cd->expect == SCD_NCE_NOTHING ? 0x05U : 0x08U; /* ROMSEEK: on the way, there */
    else if (cd->rom_active == 0U || cd->expect != SCD_NCE_NOTHING) lo = 0x00U; /* read complete (or not begun) */
    else if (cd->rom_held == 1U) lo = 0x05U;                             /* read paused */
    else lo = cd->state == 0x08U ? 0x08U : 0x01U;                        /* seek for read / reading */
    memset(s, 0, sizeof s);
    s[2] = (uint8_t)cd->led_lit;
    s[3] = (uint8_t)cd->led_mode;
    s[4] = (uint8_t)cd->rs0;
    s[5] = (uint8_t)cd->rs1;
    s[6] = (uint8_t)(cd->song >> 8);
    s[7] = (uint8_t)cd->song;
    scd_put32(s + 8, cd->abs_msf);
    scd_put32(s + 12, cd->rel_msf);
    if (cd->toc_valid != 0U) {
      const uint32_t lead = cd->leadout + 150U;
      s[16] = (uint8_t)cd->first_track;
      s[17] = (uint8_t)cd->last_track;
      s[20] = (uint8_t)scd_bcd(lead / 4500U);
      s[21] = (uint8_t)scd_bcd((lead / 75U) % 60U);
      s[22] = (uint8_t)scd_bcd(lead % 75U);
    }
    s[24] = (uint8_t)(cd->master_volume >> 8);
    s[25] = (uint8_t)cd->master_volume;
    s[26] = (uint8_t)(cd_fader_level(cd) >> 4);
    s[27] = (uint8_t)(cd_fader_level(cd) << 4);
    scd_put32(s + 28, cd->last_header);
    s[33] = 0x04U; /* _BOOTSTAT: the disc was started */
    s[0] = (uint8_t)hi;
    s[1] = (uint8_t)lo;
    for (i = 0U; i < 36U; i += 4U)
      if (wr(x, SCD_NATIVE_SUB_CDSTAT + i, 4U, ((uint32_t)s[i] << 24) | ((uint32_t)s[i + 1U] << 16) | ((uint32_t)s[i + 2U] << 8) | s[i + 3U]) != 0) return 1;
    c->a[0] = SCD_NATIVE_SUB_CDSTAT;
    return cdbios_return(x, 0U);
  }
  case 0x0083U: { /* CDBTOCREAD: D1.W track -> D0.L BCD mm:ss:ff:tno, D1.B 0 audio / $FF data; carry set and D0 = 0 for a track not read */
    const uint32_t track = c->d[1] & 0xFFFFU;
    if (cd->toc_valid == 0U) { /* no TOC yet */
      c->d[0] = 0U;
      return cdbios_return(x, 1U);
    }
    if (track < cd->first_track || track > cd->toc_read_last) { /* as the original answers: the disc's start with track number 0, no carry */
      c->d[0] = UINT32_C(0x00020000);
      c->d[1] = (c->d[1] & UINT32_C(0xFFFFFF00)) | (track == 0U ? 0xFFU : 0U);
      return cdbios_return(x, 0U);
    }
    {
      const uint32_t msf = cd->track_start[track] + 150U;
      c->d[0] = (scd_bcd(msf / 4500U) << 24) | (scd_bcd((msf / 75U) % 60U) << 16) | (scd_bcd(msf % 75U) << 8) | scd_bcd(track);
      c->d[1] = (c->d[1] & UINT32_C(0xFFFFFF00)) | (cd->track_data[track] != 0U ? 0xFFU : 0x00U);
    }
    return cdbios_return(x, 0U);
  }
  case 0x0085U: /* FDRSET: D1.W volume $0000-$0400 (bit 15: the master volume) */
    if ((c->d[1] & 0x8000U) != 0U) {
      cd->master_volume = c->d[1] & 0x7FFFU;
    } else {
      cd->volume = c->d[1] & 0xFFFFU;
    }
    cd->fade_rate = 0U; /* either ends an FDRCHG ramp where it stands */
    if (cd_fader_write(x) != 0) return 1;
    return cdbios_return(x, 0U);
  case 0x0086U: { /* FDRCHG: D1.L = target volume.w ($0-$400) : rate.w ($1 slow - $200 fast per drive tick, $400 at once) */
    const uint32_t target = c->d[1] >> 16, rate = c->d[1] & 0xFFFFU;
    cd->fade_target = target;
    cd->fade_rate = rate;
    return cdbios_return(x, 0U); /* the first step, at rate $400 the whole way, comes with the next drive tick */
  }
  case 0x0087U: /* CDCSTART: decode every data block from wherever the drive is (the caller checks headers) */
    cd_ring_clear(cd);
    cd->rom_active = 1U;
    cd->rom_any = 1U;
    /* the kernel's own ring hold paused the drive: the drive process resumes it at its next tick (the ring is empty now); a drive the caller
     * paused or stopped stays so, and CDCSTAT keeps answering "no block" */
    cd->rom_held = cd->hold_paused != 0U ? 2U : 0U;
    cd->rom_end = SCD_NATIVE_CD_OPEN_END;
    if (cdc_decode(x, 1) != 0) return 1;
    return cdbios_return(x, 0U);
  case 0x0089U: /* CDCSTOP */
    if (cd_rom_stop(x) != 0) return 1;
    cd_ring_clear(cd);
    return cdbios_return(x, 0U);
  case 0x008AU: /* CDCSTAT: carry clear when a block is ready */
    return cdbios_return(x, cd->ring_count != 0U ? 0U : 1U);
  case 0x008BU: { /* CDCREAD: take the oldest block out of the buffer and prepare it for the selected destination; D0 = its header. The manual's
                   * own load sample retries CDCREAD after a header mismatch without CDCACK, so CDCREAD (not CDCACK) consumes the block; an
                   * un-acknowledged block is simply replaced by the next CDCREAD. */
    if (cd->ring_count == 0U) return cdbios_return(x, 1U);
    if (cd_prepare_block(x) != 0) return 1;
    c->d[0] = cd->cur_header;
    return cdbios_return(x, 0U);
  }
  case 0x008CU: /* CDCTRN: the sub reads the prepared block (A0 data, A1 header); the copy continues on a continuation entry */
    if (cd->reading == 0U) return cdbios_return(x, 1U);
    if (rd(x, SCD_NATIVE_GA_CDC_MODE, 1U, &v) != 0) return 1;
    if ((v & 0x07U) != SCD_NATIVE_CDC_DEST_SUB) return cdbios_return(x, 1U);
    if (((c->a[0] | c->a[1]) & 1U) != 0U) return cdbios_invalid(x, fn, c->a[0]);
    /* The transfer's progress lives on the guest stack, not in firmware state: {words left.w, ring generation.l, A0 at the call.l}. The data
     * stream is one per machine: whatever changes it between two copy steps (a CDCREAD / CDCACK / CDCTRN / CDCSTART / CDCSTOP from an interrupt,
     * a queued read starting at a drive tick) bumps the generation, and this transfer then ends with the carry set (A0 as at the call) instead of
     * completing with another block's data or header. */
    cd->ring_gen += 1U;
    if (push32(x, c->a[0]) != 0 || push32(x, cd->ring_gen) != 0 || wr(x, c->a[7] - 2U, 2U, SCD_NATIVE_CD_TRANSFER / 2U) != 0) return 1;
    c->a[7] -= 2U;
    c->pc = scd_native_entry_of(SCD_NSVC_S_CDCTRN_COPY);
    return done(x);
  case 0x008DU: /* CDCACK: the transfer of the block CDCREAD took is finished */
    cd->ring_gen += 1U;
    cd->reading = 0U;
    return cdbios_return(x, 0U);
  case 0x0095U: /* LEDSET: D1.W mode; the LEDs are the program's from then on. $FFFF changes nothing (observed) */
    if ((c->d[1] & 0xFFFFU) != 0xFFFFU) {
      if (cd_led_set(x, c->d[1] & 0xFFU) != 0) return 1;
      cd->led_manual = 1U;
    }
    return cdbios_return(x, 0U);
  case 0x0096U: /* CDCSETMODE: D1.W bit 0 Mode 2, bit 1 CD-DA, bit 2 deliver error blocks, bit 3 re-read */
    /* Mode 1 only; the drive model delivers no erroneous block, so bits 2-3 change nothing observable and are recorded. Mode 2 / CD-DA
     * decoding is not implemented: a typed invalid request, never a silent Mode-1 read. */
    if ((c->d[1] & 0xFFF3U) != 0U) return cdbios_invalid(x, fn, c->d[1] & 0xFFFFU);
    cd->cdc_mode = c->d[1] & 0xFFFFU;
    return cdbios_return(x, 0U);
  case 0x0082U: return cdbios_toc_write(x);
  case 0x0084U: /* CDBPAUSE: D1.W = drive ticks of music pause until stand-by, $1194-$FFFE; $FFFF never */
    if ((c->d[1] & 0xFFFFU) < 0x1194U) return cdbios_invalid(x, fn, c->d[1] & 0xFFFFU);
    cd->standby_after = (c->d[1] & 0xFFFFU) == 0xFFFFU ? 0U : c->d[1] & 0xFFFFU;
    cd->pause_ticks = 0U;
    return cdbios_return(x, 0U);
  case 0x008EU: /* SCDINIT: A0 -> scratch RAM the native firmware does not need and does not touch */
    if (cd_imask(x, 0U, 0x40U) != 0) return 1;
    cd_subcode_clear(cd);
    return cdbios_return(x, 0U);
  case 0x008FU: /* SCDSTART: D1.W = 0 nothing, 1 R-W, 2 P and Q, 3 all */
    if ((c->d[1] & 0xFFFFU) > 3U) return cdbios_invalid(x, fn, c->d[1] & 0xFFFFU);
    cd->scd_mode = c->d[1] & 0xFFFFU;
    if (cd_imask(x, cd->scd_mode != 0U ? 0x40U : 0U, cd->scd_mode != 0U ? 0U : 0x40U) != 0) return 1;
    return cdbios_return(x, 0U);
  case 0x0090U: /* SCDSTOP */
    if (cd_imask(x, 0U, 0x40U) != 0) return 1;
    cd->scd_mode = 0U;
    return cdbios_return(x, 0U);
  case 0x0091U: /* SCDSTAT: D0 = Q CRC errors, pack errors, running, 0; D1 = 0, 0, Q codes lost to a full queue, 0 (each a byte, saturating) */
    c->d[0] = ((cd->scd_crc_errors > 0xFFU ? 0xFFU : cd->scd_crc_errors) << 24) | ((cd->scd_mode != 0U ? 1U : 0U) << 8);
    c->d[1] = (cd->scd_lost > 0xFFU ? 0xFFU : cd->scd_lost) << 8;
    return cdbios_return(x, 0U);
  case 0x0092U: /* SCDREAD: no disc image this machine reads carries R-W data, so there is never a pack to deliver */
    return cdbios_return(x, 1U);
  case 0x0093U: /* SCDPQ: the oldest Q code not yet taken */
  case 0x0094U: /* SCDPQL: the last one received */
    if (fn == 0x0093U ? cd->scd_count == 0U : cd->scd_have_last == 0U) return cdbios_return(x, 1U);
    {
      const uint8_t *q = fn == 0x0093U ? cd->scd_q[cd->scd_head] : cd->scd_last;
      uint32_t i;
      if (cd_probe(x, c->a[0], 12U) != 0) return 1;
      for (i = 0; i < 12U; ++i)
        if (wr(x, c->a[0] + i, 1U, q[i]) != 0) return 1;
      if (fn == 0x0093U) {
        cd->scd_head = (cd->scd_head + 1U) % SCD_NATIVE_SUBCODE_QUEUE;
        cd->scd_count -= 1U;
      }
      c->a[0] += 12U;
    }
    return cdbios_return(x, 0U);
  default: /* the undocumented entries: typed */
    return fault(x, scd_native_selector_documented(SCD_NSVC_S_CDBIOS, fn) ? SCD_NATIVE_FAULT_UNIMPLEMENTED : SCD_NATIVE_FAULT_UNKNOWN_SELECTOR,
                 SCD_NATIVE_SUB_CDBIOS, fn, 0U);
  }
}

/* CDCTRN continuation: at most COPY_CHUNK bytes of host data per step (each word only while DSR is set), then the header and the return. */
static int scd_native_cdctrn_copy(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  ScdNativeCd *cd = &x->m->native.cd;
  uint32_t left = 0U, gen = 0U, start = 0U, v = 0U, i, n;
  if (rd(x, c->a[7], 2U, &left) != 0 || rd(x, c->a[7] + 2U, 4U, &gen) != 0 || rd(x, c->a[7] + 6U, 4U, &start) != 0) return 1;
  if (gen != cd->ring_gen || cd->reading == 0U) { /* the block or the data stream changed underneath: aborted - A0 as at the call, carry set */
    c->a[0] = start;
    c->a[7] += SCD_NATIVE_CDCTRN_FRAME;
    return cdbios_return(x, 1U);
  }
  n = left < SCD_NATIVE_COPY_CHUNK / 2U ? left : SCD_NATIVE_COPY_CHUNK / 2U;
  if (cd_probe(x, c->a[0], 2U * n) != 0 || (n == left && cd_probe(x, c->a[1], 4U) != 0)) return 1;
  for (i = 0; i < n; ++i) {
    if (rd(x, SCD_NATIVE_GA_CDC_MODE, 1U, &v) != 0) return 1;
    if ((v & 0x40U) == 0U) { /* DSR fell: no data - A0 as at the call, carry set */
      c->a[0] = start;
      c->a[7] += SCD_NATIVE_CDCTRN_FRAME;
      return cdbios_return(x, 1U);
    }
    if (rd(x, 0xFF8008U, 2U, &v) != 0 || wr(x, c->a[0], 2U, v) != 0) return 1;
    c->a[0] += 2U;
  }
  left -= n;
  if (left != 0U) {
    if (wr(x, c->a[7], 2U, left) != 0) return 1;
    return done(x);
  }
  {
    const uint32_t h = cd->cur_header;
    if (wr(x, c->a[1], 2U, h >> 16) != 0 || wr(x, c->a[1] + 2U, 2U, h & 0xFFFFU) != 0) return 1;
  }
  c->a[0] = start + SCD_NATIVE_CD_TRANSFER;
  c->a[1] += 4U;
  c->a[7] += SCD_NATIVE_CDCTRN_FRAME;
  return cdbios_return(x, 0U);
}

/* ---- _BURAM and _mburam: the backup RAM services (ADR 0366 section 2.10, ADR 0372) ------------------------------------------------
 *
 * One service, two media: the sub's _BURAM serves the internal backup RAM, main's _mburam the cartridge in its slot. The on-media format is scd_native_bram.c (pure functions). A call runs as
 * continuation steps, its progress in ScdNativeBramCall: ARGS (the name / parameter table from guest memory; _mburam: the cartridge's identification), LOAD (blocks of the medium through the bus
 * into the call's image, at most 8 blocks = $200 bytes per step: bram_ranges), WORK (the format operation on the image), then COPY_IN / COMMIT (BRMWRITE: the caller's data into the image, then the
 * directory entry), COMPARE (BRMVERIFY), COPY_OUT (BRMREAD data, BRMDIR records), FLUSH (the changed blocks back through the bus, ascending: data, directory, footer; at most 8 blocks per step;
 * the cartridge's memory is write-enabled only inside such a step) and RETURN (output registers, the result in the carry, other condition codes clear, RTS). Guest buffers are touched only through
 * the bus; a Word RAM destination of the sub is probed before the first write of a step, and every step is idempotent under the Word RAM retry. Without the backup RAM machine input the first
 * access of _BURAM is the typed stop backup_ram_unsupported: the firmware never pretends a medium exists. An empty cartridge slot is an ordinary answer (no cartridge). */
#define SCD_NATIVE_BRAM_MEDIA 0xFE0001U              /* media byte i at sub $FE0001 + 2i (odd bytes) */
#define SCD_NATIVE_CART_MEDIA 0x600001U              /* ... and at main $600001 + 2i of a cartridge */
#define SCD_NATIVE_CART_ID 0x400001U                 /* bit 7: nothing there; bits 2-0: n, 8 KiB << n */
#define SCD_NATIVE_CART_WRITE 0x7FFFFFU              /* 1: writes reach the memory */
#define SCD_NATIVE_BRAM_CHUNK_BLOCKS (SCD_NATIVE_COPY_CHUNK / SCD_BRAM_BLOCK)
#define SCD_NATIVE_BRAM_UNIT_BLOCKS 64U              /* BRMINIT D0.W: the medium's size in $1000-byte units */
#define SCD_NATIVE_BRAM_NESTED 0x0100U               /* class-3 details */
#define SCD_NATIVE_BRAM_NOT_INITIALIZED 0x0200U
#define SCD_NATIVE_BRAM_BAD_FLAG 0x0300U             /* | the flag byte */
#define SCD_NATIVE_BRAM_ZERO_SIZE 0x0400U
#define SCD_NATIVE_BRAM_STRAY 0x0500U                /* the continuation reached outside its call */
#define SCD_NATIVE_BRAM_OUT_D0 1U
#define SCD_NATIVE_BRAM_OUT_D1B 2U
#define SCD_NATIVE_BRAM_OUT_D1W 4U
#define SCD_NATIVE_BRAM_OUT_A0 8U
enum { SCD_NBR_ARGS = 0, SCD_NBR_LOAD, SCD_NBR_WORK, SCD_NBR_COPY_IN, SCD_NBR_COMMIT, SCD_NBR_COMPARE, SCD_NBR_COPY_OUT, SCD_NBR_FLUSH, SCD_NBR_RETURN };
enum { SCD_BRM_INIT = 0, SCD_BRM_STAT, SCD_BRM_SERCH, SCD_BRM_READ, SCD_BRM_WRITE, SCD_BRM_DEL, SCD_BRM_FORMAT, SCD_BRM_DIR, SCD_BRM_VERIFY };

/* The medium of one processor's service and the image its call works on (image: no blocks without a medium). */
typedef struct ScdBramMedium {
  ScdNativeBramCall *call;
  uint8_t *loaded;
  ScdBramImage image;
  uint32_t media;                                    /* guest address of byte 0 */
  uint32_t slot, service, step_service;
} ScdBramMedium;

static ScdBramMedium bram_medium(ScdMachine *m, uint32_t cpu) {
  ScdBramMedium d;
  if (cpu == SCD_MAIN) {
    ScdRamCart *cart = m->ram_cart;
    d.call = &m->native.mburam;
    d.loaded = cart != NULL ? cart->loaded : NULL;
    d.image.bytes = cart != NULL ? cart->image : NULL;
    d.image.dirty = cart != NULL ? cart->dirty : NULL;
    d.image.blocks = cart != NULL ? cart->size / SCD_BRAM_BLOCK : 0U;
    d.media = SCD_NATIVE_CART_MEDIA;
    d.slot = SCD_NATIVE_MAIN_BURAM_SLOT;
    d.service = SCD_NSVC_M_BURAM;
    d.step_service = SCD_NSVC_M_BURAM_STEP;
  } else {
    d.call = &m->native.bram.call;
    d.loaded = m->native.bram.loaded;
    d.image.bytes = m->native.bram.media;
    d.image.dirty = m->native.bram.dirty;
    d.image.blocks = SCD_NATIVE_BRAM_BLOCKS;
    d.media = SCD_NATIVE_BRAM_MEDIA;
    d.slot = SCD_NATIVE_SUB_BURAM;
    d.service = SCD_NSVC_S_BURAM;
    d.step_service = SCD_NSVC_S_BURAM_STEP;
  }
  return d;
}

static const uint8_t *bram_footer(const ScdBramMedium *d) { return d->image.bytes + SCD_BRAM_BLOCK * (d->image.blocks - 1U); }

static int bram_fault(ScdNativeCtx *x, uint32_t cls, uint32_t selector, uint32_t detail) {
  return fault(x, cls, x->cpu == SCD_MAIN ? SCD_NATIVE_MAIN_BURAM_SLOT : SCD_NATIVE_SUB_BURAM, selector, detail);
}

/* The entry of either service: selector and preconditions, the call's arguments; the work continues on the continuation entry. */
static int scd_native_buram(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  const ScdBramMedium d = bram_medium(x->m, x->cpu);
  ScdNativeBramCall *b = d.call;
  const uint32_t fn = c->d[0] & 0xFFFFU;
  if (fn > SCD_BRM_VERIFY) /* 9 and 10 have no public contract; nothing above 10 is documented */
    return bram_fault(x, scd_native_selector_documented(d.service, fn) ? SCD_NATIVE_FAULT_UNIMPLEMENTED : SCD_NATIVE_FAULT_UNKNOWN_SELECTOR, fn, 0U);
  if (b->busy != 0U) return bram_fault(x, SCD_NATIVE_FAULT_INVALID_REQUEST, fn, SCD_NATIVE_BRAM_NESTED); /* e.g. from an interrupt during a call */
  if (fn != SCD_BRM_INIT && b->initialized == 0U) return bram_fault(x, SCD_NATIVE_FAULT_INVALID_REQUEST, fn, SCD_NATIVE_BRAM_NOT_INITIALIZED);
  b->busy = fn + 1U;
  b->phase = SCD_NBR_ARGS;
  b->blocks = x->cpu == SCD_MAIN ? 0U : d.image.blocks; /* _mburam: the identification is read in ARGS */
  b->index = 0U;
  b->carry = 0U;
  b->out_mask = 0U;
  b->sp = c->a[7];
  b->a0 = c->a[0] & UINT32_C(0x00FFFFFF);
  b->a1 = c->a[1] & UINT32_C(0x00FFFFFF);
  b->d1 = c->d[1];
  if (d.image.blocks != 0U) {
    memset(d.loaded, 0, d.image.blocks);
    memset(d.image.dirty, 0, d.image.blocks);
  }
  c->pc = scd_native_entry_of(d.step_service);
  return done(x);
}

static void bram_finish(ScdNativeBramCall *b, uint32_t carry) {
  b->carry = carry;
  b->phase = SCD_NBR_RETURN;
}

static void bram_out(ScdNativeBramCall *b, uint32_t mask, uint32_t d0, uint32_t d1, uint32_t a0) {
  b->out_mask |= mask;
  if ((mask & SCD_NATIVE_BRAM_OUT_D0) != 0U) b->out_d0 = d0 & 0xFFFFU;
  if ((mask & (SCD_NATIVE_BRAM_OUT_D1B | SCD_NATIVE_BRAM_OUT_D1W)) != 0U) b->out_d1 = d1 & 0xFFFFU;
  if ((mask & SCD_NATIVE_BRAM_OUT_A0) != 0U) b->out_a0 = a0;
}

/* Bytes of caller data per block of a file of `mode`. */
static uint32_t bram_unit(uint32_t mode) { return mode == SCD_BRAM_MODE_PLAIN ? SCD_BRAM_BLOCK : SCD_BRAM_PROTECTED_PAYLOAD; }

/* The display string BRMINIT and BRMSTAT leave at A1, 12 bytes (observed, ADR 0372): the format's name, or what is there instead. */
static const uint8_t bram_text_format[] = "SEGA_CD_ROM", bram_text_unformatted[] = "UNFORMAT___", bram_text_absent[] = "NOT_EXIST__";
static int bram_string(ScdNativeCtx *x, const ScdNativeBramCall *b, const uint8_t *text) {
  uint32_t i;
  if (cd_probe(x, b->a1, SCD_BRAM_NAME + 1U) != 0) return 1;
  for (i = 0; i <= SCD_BRAM_NAME; ++i)
    if (wr(x, b->a1 + i, 1U, text[i]) != 0) return 1;
  return 0;
}

/* BRMDIR pattern: '*' matches any remainder; otherwise all 11 bytes compare. */
static int bram_match(const uint8_t pattern[SCD_BRAM_NAME], const uint8_t name[SCD_BRAM_NAME]) {
  uint32_t i;
  for (i = 0; i < SCD_BRAM_NAME; ++i) {
    if (pattern[i] == '*') return 1;
    if (pattern[i] != name[i]) return 0;
  }
  return 1;
}

/* The blocks a call needs before its work, in the order they are loaded: nothing for BRMFORMAT, the footer for BRMINIT and BRMSTAT. The other selectors of _BURAM load the whole 8 KiB. A cartridge
 * can be 64 times as large: there it is the footer, the directory the footer describes, and the data the work reads (the file, or the later files a delete moves down); each range is known when the
 * one before it is loaded, and a medium that fails a check needs no more. Returns the number of ranges known. */
typedef struct ScdBramRange {
  uint32_t first, end;
} ScdBramRange;
static uint32_t bram_missing(const ScdBramMedium *d, ScdBramRange r) {
  while (r.first < r.end && d->loaded[r.first] != 0U) ++r.first;
  return r.first;
}
static uint32_t bram_ranges(const ScdBramMedium *d, uint32_t fn, ScdBramRange ranges[3]) {
  const ScdNativeBramCall *b = d->call;
  ScdBramEntry e;
  uint32_t first = 0U, count = 0U, k = 0U;
  int32_t replace = -1;
  if (fn == SCD_BRM_FORMAT || b->blocks == 0U) return 0U;
  ranges[0].first = b->blocks - 1U;
  ranges[0].end = b->blocks;
  if (fn == SCD_BRM_INIT || fn == SCD_BRM_STAT) return 1U;
  if (b->blocks == SCD_NATIVE_BRAM_BLOCKS) { /* the internal memory (no cartridge is that small) */
    ranges[0].first = 0U;
    return 1U;
  }
  if (bram_missing(d, ranges[0]) != ranges[0].end || scd_bram_directory(&d->image, &first, &count) != SCD_BRAM_OK) return 1U;
  ranges[1].first = first;
  ranges[1].end = first + count;
  if (bram_missing(d, ranges[1]) != ranges[1].end || fn == SCD_BRM_SERCH || fn == SCD_BRM_DIR) return 2U;
  if (fn == SCD_BRM_WRITE && (scd_bram_admit(&d->image, b->name, b->size, &replace) != SCD_BRAM_OK || replace < 0)) return 2U;
  if (scd_bram_find(&d->image, b->name, &k, &e) != SCD_BRAM_OK) return 2U;
  ranges[2].first = fn == SCD_BRM_READ || fn == SCD_BRM_VERIFY ? e.start : e.start + e.size;
  ranges[2].end = fn == SCD_BRM_READ || fn == SCD_BRM_VERIFY ? e.start + e.size : scd_bram_append_start(&d->image);
  return 3U;
}

static int bram_load(ScdNativeCtx *x, const ScdBramMedium *d, uint32_t fn, int *more) {
  ScdBramRange ranges[3];
  const uint32_t known = bram_ranges(d, fn, ranges);
  uint32_t r, blk, i, v = 0U, loaded = 0U;
  for (r = 0; r < known && loaded == 0U; ++r)
    for (blk = bram_missing(d, ranges[r]); blk < ranges[r].end && loaded < SCD_NATIVE_BRAM_CHUNK_BLOCKS; ++blk, ++loaded) {
      for (i = 0; i < SCD_BRAM_BLOCK; ++i) {
        if (rd(x, d->media + 2U * (SCD_BRAM_BLOCK * blk + i), 1U, &v) != 0) return 1;
        d->image.bytes[SCD_BRAM_BLOCK * blk + i] = (uint8_t)v;
      }
      d->loaded[blk] = 1U;
    }
  *more = loaded != 0U; /* this step read: the work runs in the next one, when nothing is missing */
  return 0;
}

/* Every selector with an empty cartridge slot (observed, ADR 0372). */
static int bram_absent(ScdNativeCtx *x, ScdNativeBramCall *b, uint32_t fn) {
  if (fn == SCD_BRM_INIT || fn == SCD_BRM_STAT) {
    if (bram_string(x, b, fn == SCD_BRM_INIT ? bram_text_absent : bram_text_format) != 0) return 1;
    bram_out(b, SCD_NATIVE_BRAM_OUT_D0 | SCD_NATIVE_BRAM_OUT_D1W, 0U, 0U, 0U);
    if (fn == SCD_BRM_INIT) b->initialized = 1U;
  }
  if (fn == SCD_BRM_VERIFY) bram_out(b, SCD_NATIVE_BRAM_OUT_D0, 0U, 0U, 0U);
  bram_finish(b, fn == SCD_BRM_STAT || fn == SCD_BRM_DIR ? 0U : 1U);
  return 0;
}

static int bram_work(ScdNativeCtx *x, ScdBramMedium *d, uint32_t fn) {
  ScdNativeBramCall *b = d->call;
  ScdBramImage *img = &d->image;
  ScdBramEntry e;
  uint32_t k = 0U, fr = 0U, fi = 0U, i;
  int r;
  if (b->blocks == 0U) return bram_absent(x, b, fn);
  switch (fn) {
  case SCD_BRM_INIT: { /* CC: Sega format, D0.W = size; CS: D1.W 0 no RAM (bram_absent) / 1 unformatted / 2 other format, whose name is shown */
    const uint32_t units = b->blocks / SCD_NATIVE_BRAM_UNIT_BLOCKS;
    const int cls = scd_bram_classify(bram_footer(d));
    if (bram_string(x, b, cls == SCD_BRAM_UNFORMATTED ? bram_text_unformatted : bram_footer(d) + SCD_BRAM_FORMAT_NAME) != 0) return 1;
    if (x->cpu == SCD_MAIN && wr(x, SCD_NATIVE_CART_WRITE, 1U, 0U) != 0) return 1; /* the cartridge is protected from here on */
    b->initialized = 1U;
    if (cls != SCD_BRAM_FORMATTED) bram_out(b, SCD_NATIVE_BRAM_OUT_D0 | SCD_NATIVE_BRAM_OUT_D1W, units, (uint32_t)cls, 0U);
    else bram_out(b, SCD_NATIVE_BRAM_OUT_D0, units, 0U, 0U);
    bram_finish(b, cls != SCD_BRAM_FORMATTED ? 1U : 0U);
    return 0;
  }
  case SCD_BRM_STAT: /* D0.W free blocks, D1.W files, from the footer whatever its format name says; CS, both -1 and no string when a counter has no majority */
    r = scd_bram_stat(bram_footer(d), &fr, &fi);
    if (r == SCD_BRAM_OK && bram_string(x, b, bram_text_format) != 0) return 1;
    bram_out(b, SCD_NATIVE_BRAM_OUT_D0 | SCD_NATIVE_BRAM_OUT_D1W, r == SCD_BRAM_OK ? fr : 0xFFFFU, r == SCD_BRAM_OK ? fi : 0xFFFFU, 0U);
    bram_finish(b, r == SCD_BRAM_OK ? 0U : 1U);
    return 0;
  case SCD_BRM_SERCH: /* CC: D0.W blocks, D1.B mode, A0.L = address of the file's first data byte (the even one, as the original answers) */
    if (scd_bram_find(img, b->name, &k, &e) != SCD_BRAM_OK) {
      bram_finish(b, 1U);
      return 0;
    }
    bram_out(b, SCD_NATIVE_BRAM_OUT_D0 | SCD_NATIVE_BRAM_OUT_D1B | SCD_NATIVE_BRAM_OUT_A0, e.size, e.mode, (d->media & ~UINT32_C(1)) + 2U * SCD_BRAM_BLOCK * e.start);
    bram_finish(b, 0U);
    return 0;
  case SCD_BRM_READ: /* every protected block must decode before the first byte reaches the caller */
    if (scd_bram_find(img, b->name, &k, &e) != SCD_BRAM_OK) {
      bram_finish(b, 1U);
      return 0;
    }
    for (i = 0; i < e.size; ++i) {
      uint8_t payload[SCD_BRAM_BLOCK];
      if (scd_bram_payload(img, e.start + i, e.mode, payload) < 0) {
        bram_finish(b, 1U);
        return 0;
      }
    }
    b->mode = e.mode;
    b->found_start = e.start;
    b->found_size = e.size;
    bram_out(b, SCD_NATIVE_BRAM_OUT_D0 | SCD_NATIVE_BRAM_OUT_D1B, e.size, e.mode, 0U);
    b->index = 0U;
    b->phase = SCD_NBR_COPY_OUT;
    return 0;
  case SCD_BRM_WRITE: {
    int32_t replace = -1;
    if (scd_bram_admit(img, b->name, b->size, &replace) != SCD_BRAM_OK || (replace >= 0 && scd_bram_delete(img, (uint32_t)replace) != SCD_BRAM_OK)) {
      bram_finish(b, 1U);
      return 0;
    }
    b->start = scd_bram_append_start(img);
    b->index = 0U;
    b->phase = SCD_NBR_COPY_IN;
    return 0;
  }
  case SCD_BRM_DEL:
    if (scd_bram_find(img, b->name, &k, &e) != SCD_BRAM_OK || scd_bram_delete(img, k) != SCD_BRAM_OK) {
      bram_finish(b, 1U);
      return 0;
    }
    b->carry = 0U;
    b->phase = SCD_NBR_FLUSH;
    return 0;
  case SCD_BRM_FORMAT: /* the footer only; directory and data blocks are left as they are (the counters make them unused) */
    scd_bram_format_footer(img->bytes + SCD_BRAM_BLOCK * (b->blocks - 1U), b->blocks);
    img->dirty[b->blocks - 1U] = 1U;
    b->carry = 0U;
    b->phase = SCD_NBR_FLUSH;
    return 0;
  case SCD_BRM_DIR: /* a medium without a usable footer has no files; CS for a directory that cannot be read */
    if (scd_bram_counters(img, &fr, &fi) != SCD_BRAM_OK || scd_bram_check(img) != SCD_BRAM_OK) {
      bram_finish(b, scd_bram_counters(img, &fr, &fi) != SCD_BRAM_OK ? 0U : 1U);
      return 0;
    }
    b->index = 0U;
    b->phase = SCD_NBR_COPY_OUT;
    return 0;
  case SCD_BRM_VERIFY: /* CS: D0.W 0 not found, -1 mismatch (mode, size or data) */
    r = scd_bram_find(img, b->name, &k, &e);
    if (r != SCD_BRAM_OK || e.mode != b->mode || e.size != b->size) {
      bram_out(b, SCD_NATIVE_BRAM_OUT_D0, r != SCD_BRAM_OK ? 0U : 0xFFFFU, 0U, 0U);
      bram_finish(b, 1U);
      return 0;
    }
    b->found_start = e.start;
    b->index = 0U;
    b->phase = SCD_NBR_COMPARE;
    return 0;
  default:
    return scd_fail(x->m, x->cpu, SCD_STOP_INTERNAL, x->pc, fn);
  }
}

/* BRMDIR: the records (16 bytes: name[11], mode, start_block.w, size_blocks.w) of the matching entries after the `skip` first ones, in directory
 * order, at most COPY_CHUNK bytes per step; CS when more entries match than the buffer's capacity (D1.W, in entries). */
static int bram_dir_step(ScdNativeCtx *x, const ScdBramMedium *d) {
  ScdNativeBramCall *b = d->call;
  ScdBramEntry entries[SCD_BRAM_MAX_FILES];
  const uint32_t skip = b->d1 >> 16, capacity = b->d1 & 0xFFFFU;
  int32_t fr = 0;
  uint32_t fi = 0U, k, m = 0U, total = 0U, avail, want, n, i;
  if (scd_bram_list(&d->image, entries, &fr, &fi) != SCD_BRAM_OK) return scd_fail(x->m, x->cpu, SCD_STOP_INTERNAL, x->pc, SCD_BRM_DIR); /* checked in WORK */
  for (k = 0; k < fi; ++k) total += (uint32_t)bram_match(b->name, entries[k].name);
  avail = total > skip ? total - skip : 0U;
  want = avail < capacity ? avail : capacity;
  n = want - b->index < SCD_NATIVE_COPY_CHUNK / SCD_BRAM_ENTRY ? want - b->index : SCD_NATIVE_COPY_CHUNK / SCD_BRAM_ENTRY;
  if (cd_probe(x, b->a1 + SCD_BRAM_ENTRY * b->index, SCD_BRAM_ENTRY * n) != 0) return 1;
  for (k = 0; k < fi && n != 0U; ++k) {
    const ScdBramEntry *e = &entries[k];
    if (!bram_match(b->name, e->name)) continue;
    if (m >= skip + b->index) {
      uint8_t rec[SCD_BRAM_ENTRY];
      const uint32_t at = b->a1 + SCD_BRAM_ENTRY * b->index;
      memcpy(rec, e->name, SCD_BRAM_NAME);
      rec[11] = e->mode; /* $00 plain, $FF protected, as the original answers (the manual says 0) */
      rec[12] = (uint8_t)(e->start >> 8);
      rec[13] = (uint8_t)e->start;
      rec[14] = (uint8_t)(e->size >> 8);
      rec[15] = (uint8_t)e->size;
      for (i = 0; i < SCD_BRAM_ENTRY; ++i)
        if (wr(x, at + i, 1U, rec[i]) != 0) return 1;
      b->index += 1U;
      n -= 1U;
    }
    ++m;
  }
  if (b->index >= want) bram_finish(b, avail > capacity ? 1U : 0U);
  return done(x);
}

/* _mburam: what the identification byte says about the slot. */
static int bram_identify(ScdNativeCtx *x, const ScdBramMedium *d) {
  uint32_t id = 0U;
  if (rd(x, SCD_NATIVE_CART_ID, 1U, &id) != 0) return 1;
  d->call->blocks = (id & 0x80U) != 0U ? 0U : SCD_NATIVE_BRAM_BLOCKS << (id & 7U);
  if (d->call->blocks != d->image.blocks) return scd_fail(x->m, x->cpu, SCD_STOP_INTERNAL, x->pc, id); /* the device never says so */
  return 0;
}

static int scd_native_buram_step(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  ScdBramMedium d = bram_medium(x->m, x->cpu);
  ScdNativeBramCall *b = d.call;
  ScdBramImage *img = &d.image;
  uint32_t fn, v = 0U, i, n, blk;
  int more = 0;
  if (b->busy == 0U || c->a[7] != b->sp) return bram_fault(x, SCD_NATIVE_FAULT_INVALID_REQUEST, b->busy != 0U ? b->busy - 1U : 0U, SCD_NATIVE_BRAM_STRAY);
  fn = b->busy - 1U;
  switch (b->phase) {
  case SCD_NBR_ARGS: /* _mburam: is there a cartridge; the name (11 bytes) or the 14-byte table {name[11], flag.b, blocks.w} */
    if (x->cpu == SCD_MAIN && bram_identify(x, &d) != 0) return 1;
    if (fn == SCD_BRM_SERCH || fn == SCD_BRM_READ || fn == SCD_BRM_WRITE || fn == SCD_BRM_DEL || fn == SCD_BRM_DIR || fn == SCD_BRM_VERIFY) {
      for (i = 0; i < SCD_BRAM_NAME; ++i) {
        if (rd(x, b->a0 + i, 1U, &v) != 0) return 1;
        b->name[i] = (uint8_t)v;
      }
      b->name[SCD_BRAM_NAME] = 0U;
    }
    if (fn == SCD_BRM_WRITE || fn == SCD_BRM_VERIFY) {
      uint32_t hi = 0U, lo = 0U;
      if (rd(x, b->a0 + 11U, 1U, &v) != 0 || rd(x, b->a0 + 12U, 1U, &hi) != 0 || rd(x, b->a0 + 13U, 1U, &lo) != 0) return 1;
      if (v != SCD_BRAM_MODE_PLAIN && v != SCD_BRAM_MODE_PROTECTED) return bram_fault(x, SCD_NATIVE_FAULT_INVALID_REQUEST, fn, SCD_NATIVE_BRAM_BAD_FLAG | v);
      b->mode = v;
      b->size = (hi << 8) | lo; /* a block count (the disputed word: ADR 0366 2.10) */
      if (b->size == 0U) return bram_fault(x, SCD_NATIVE_FAULT_INVALID_REQUEST, fn, SCD_NATIVE_BRAM_ZERO_SIZE);
    }
    b->phase = SCD_NBR_LOAD;
    return done(x);
  case SCD_NBR_LOAD:
    if (bram_load(x, &d, fn, &more) != 0) return 1;
    if (more) return done(x);
    b->phase = SCD_NBR_WORK;
    return done(x);
  case SCD_NBR_WORK:
    if (bram_work(x, &d, fn) != 0) return 1;
    return done(x);
  case SCD_NBR_COPY_IN: { /* BRMWRITE: the caller's data into the image, at most COPY_CHUNK bytes per step */
    const uint32_t unit = bram_unit(b->mode);
    for (n = 0; n < SCD_NATIVE_COPY_CHUNK / unit && b->index < b->size; ++n, ++b->index) {
      uint8_t payload[SCD_BRAM_BLOCK];
      for (i = 0; i < unit; ++i) {
        if (rd(x, b->a1 + unit * b->index + i, 1U, &v) != 0) return 1;
        payload[i] = (uint8_t)v;
      }
      scd_bram_store(img, b->start + b->index, b->mode, payload);
    }
    if (b->index >= b->size) b->phase = SCD_NBR_COMMIT;
    return done(x);
  }
  case SCD_NBR_COMMIT:
    if (scd_bram_append(img, b->name, b->mode, b->size) != SCD_BRAM_OK) return scd_fail(x->m, x->cpu, SCD_STOP_INTERNAL, x->pc, fn); /* admitted in WORK */
    b->carry = 0U;
    b->phase = SCD_NBR_FLUSH;
    return done(x);
  case SCD_NBR_COMPARE: { /* BRMVERIFY: the caller's data against the file, at most COPY_CHUNK bytes per step */
    const uint32_t unit = bram_unit(b->mode);
    for (n = 0; n < SCD_NATIVE_COPY_CHUNK / unit && b->index < b->size; ++n, ++b->index) {
      uint8_t payload[SCD_BRAM_BLOCK];
      if (scd_bram_payload(img, b->found_start + b->index, b->mode, payload) < 0) {
        bram_out(b, SCD_NATIVE_BRAM_OUT_D0, 0xFFFFU, 0U, 0U);
        bram_finish(b, 1U);
        return done(x);
      }
      for (i = 0; i < unit; ++i) {
        if (rd(x, b->a1 + unit * b->index + i, 1U, &v) != 0) return 1;
        if ((uint8_t)v != payload[i]) {
          bram_out(b, SCD_NATIVE_BRAM_OUT_D0, 0xFFFFU, 0U, 0U);
          bram_finish(b, 1U);
          return done(x);
        }
      }
    }
    if (b->index >= b->size) bram_finish(b, 0U);
    return done(x);
  }
  case SCD_NBR_COPY_OUT:
    if (fn == SCD_BRM_DIR) return bram_dir_step(x, &d);
    { /* BRMREAD: size x $40 (plain) or size x $20 (protected, decoded) bytes to A1, at most COPY_CHUNK bytes per step */
      const uint32_t unit = bram_unit(b->mode);
      const uint32_t blocks = b->found_size - b->index < SCD_NATIVE_COPY_CHUNK / unit ? b->found_size - b->index : SCD_NATIVE_COPY_CHUNK / unit;
      if (cd_probe(x, b->a1 + unit * b->index, unit * blocks) != 0) return 1;
      for (n = 0; n < blocks; ++n, ++b->index) {
        uint8_t payload[SCD_BRAM_BLOCK];
        if (scd_bram_payload(img, b->found_start + b->index, b->mode, payload) < 0) return scd_fail(x->m, x->cpu, SCD_STOP_INTERNAL, x->pc, fn); /* checked */
        for (i = 0; i < unit; ++i)
          if (wr(x, b->a1 + unit * b->index + i, 1U, payload[i]) != 0) return 1;
      }
      if (b->index >= b->found_size) bram_finish(b, 0U);
      return done(x);
    }
  case SCD_NBR_FLUSH: /* changed blocks back to the medium, ascending (data, directory, footer), at most COPY_CHUNK bytes per step */
    if (x->cpu == SCD_MAIN && wr(x, SCD_NATIVE_CART_WRITE, 1U, 1U) != 0) return 1;
    for (blk = 0, n = 0; blk < b->blocks && n < SCD_NATIVE_BRAM_CHUNK_BLOCKS; ++blk) {
      if (img->dirty[blk] == 0U) continue;
      for (i = 0; i < SCD_BRAM_BLOCK; ++i)
        if (wr(x, d.media + 2U * (SCD_BRAM_BLOCK * blk + i), 1U, img->bytes[SCD_BRAM_BLOCK * blk + i]) != 0) return 1;
      img->dirty[blk] = 0U;
      d.loaded[blk] = 1U; /* a block the call made (a new directory block) stays part of the call's state until it ends */
      ++n;
    }
    if (x->cpu == SCD_MAIN && wr(x, SCD_NATIVE_CART_WRITE, 1U, 0U) != 0) return 1;
    for (; blk < b->blocks; ++blk)
      if (img->dirty[blk] != 0U) return done(x);
    b->phase = SCD_NBR_RETURN;
    return done(x);
  case SCD_NBR_RETURN:
    if ((b->out_mask & SCD_NATIVE_BRAM_OUT_D0) != 0U) c->d[0] = (c->d[0] & UINT32_C(0xFFFF0000)) | b->out_d0;
    if ((b->out_mask & SCD_NATIVE_BRAM_OUT_D1W) != 0U) c->d[1] = (c->d[1] & UINT32_C(0xFFFF0000)) | b->out_d1;
    else if ((b->out_mask & SCD_NATIVE_BRAM_OUT_D1B) != 0U) c->d[1] = (c->d[1] & UINT32_C(0xFFFFFF00)) | (b->out_d1 & 0xFFU);
    if ((b->out_mask & SCD_NATIVE_BRAM_OUT_A0) != 0U) c->a[0] = b->out_a0;
    b->busy = 0U;
    c->sr = (uint16_t)((c->sr & 0xFF00U) | (b->carry & 1U));
    return rts(x);
  default:
    return scd_fail(x->m, x->cpu, SCD_STOP_INTERNAL, x->pc, b->phase);
  }
}

static int scd_native_sub_fail_boot(ScdNativeCtx *x, uint32_t result) { return fault(x, SCD_NATIVE_FAULT_BOOT, 0U, 0U, result); }

/* The sub reset by main after the boot, its program still at $6000: the jump table's slots and the status area are the firmware's again, interrupts and the decoder are off, the status words and the
 * sub's flag byte are zero and Word RAM is 2M and main's (as the originals leave them, ADR 0370 section 7), and the kernel installs the program's usercalls and calls its initialization once more. A program whose header no longer names a jump table inside it cannot be started: the typed boot fault. */
static int scd_native_sub_restart(ScdNativeCtx *x) {
  ScdNativeFirmware *n = &x->m->native;
  ScdCpu *c = scd_nc(x);
  uint8_t page[SCD_NATIVE_SUB_PAGE_BYTES];
  uint32_t v = 0U, i;
  c->sr = UINT16_C(0x2700);
  c->a[7] = SCD_NATIVE_SUB_STACK_TOP;
  if (wr(x, SCD_NATIVE_GA_IMASK, 1U, 0U) != 0 || cdc_write(x, SCD_NCDC_IFCTRL, 0U) != 0 || cdc_write(x, SCD_NCDC_CTRL0, 0U) != 0) return 1;
  for (i = 0U; i < 16U; i += 2U)
    if (wr(x, 0xFF8020U + i, 2U, 0U) != 0) return 1;
  if (wr(x, 0xFF800FU, 1U, 0U) != 0 || wr(x, 0xFF8003U, 1U, 0x01U) != 0) return 1;
  scd_native_sub_page(page);
  for (i = SCD_NATIVE_SUB_CDSTAT; i < SCD_NATIVE_SUB_PAGE_BYTES; i += 2U)
    if (wr(x, i, 2U, ((uint32_t)page[i] << 8) | page[i + 1U]) != 0) return 1;
  if (rd(x, SCD_NATIVE_SUB_SP_BASE + 0x18U, 4U, &v) != 0) return 1;
  if (v < 0x20U || v > n->sp_size - 2U || (v & 1U) != 0U) return scd_native_sub_fail_boot(x, SCD_NATIVE_BOOT_SP_INVALID);
  n->sp_start = v;
  n->sub_phase = SCD_NSB_INSTALL;
  memset(&n->cd, 0, sizeof n->cd);
  memset(&n->bram, 0, sizeof n->bram);
  return done(x);
}

static int scd_native_sub_reset(ScdNativeCtx *x) {
  ScdNativeFirmware *n = &x->m->native;
  ScdCpu *c = scd_nc(x);
  uint32_t v = 0U, i, result = 0U;
  int waited = 0;
  switch (n->sub_phase) {
  case SCD_NSB_START:
    c->sr = UINT16_C(0x2700);
    c->a[7] = SCD_NATIVE_SUB_STACK_TOP;
    if (n->warm != 0U) { /* what the old program left running: interrupts, the decoder, the sound chip's channels, 1M Word RAM */
      if (wr(x, SCD_NATIVE_GA_IMASK, 1U, 0U) != 0 || cdc_write(x, SCD_NCDC_IFCTRL, 0U) != 0 || cdc_write(x, SCD_NCDC_CTRL0, 0U) != 0 || wr(x, 0xFF0011U, 1U, 0xFFU) != 0 ||
          wr(x, 0xFF8003U, 1U, 0U) != 0)
        return 1;
    }
    if (wr(x, 0xFF8037U, 1U, 0x04U) != 0) return 1; /* HOCK: talk to the drive */
    scd_native_read_begin(n, 0U, 1U, 0U);
    n->sub_phase = SCD_NSB_READ0;
    return done(x);
  case SCD_NSB_READ0:
  case SCD_NSB_READ_REST:
    if (scd_native_read_step(x, &result, &waited) != 0) return 1;
    if (result != 0U) return scd_native_sub_fail_boot(x, result);
    if (n->read_phase == SCD_NRD_DONE) n->sub_phase = n->sub_phase == SCD_NSB_READ0 ? SCD_NSB_HEADER : SCD_NSB_COPY_SP;
    return waited ? wait(x) : done(x);
  case SCD_NSB_HEADER: {
    static const char a[] = "SEGADISCSYSTEM", b[] = "SEGABOOTDISC";
    uint8_t id[14];
    uint32_t end;
    for (i = 0; i < 14U; ++i) {
      if (rd(x, SCD_NATIVE_WORD_RAM_SUB + i, 1U, &v) != 0) return 1;
      id[i] = (uint8_t)v;
    }
    if (memcmp(id, a, 14U) != 0 && memcmp(id, b, 12U) != 0) return scd_native_sub_fail_boot(x, SCD_NATIVE_BOOT_NOT_BOOTABLE);
    if (rd(x, SCD_NATIVE_WORD_RAM_SUB + 0x40U, 4U, &n->sp_address) != 0 || rd(x, SCD_NATIVE_WORD_RAM_SUB + 0x44U, 4U, &n->sp_size) != 0) return 1;
    if (n->sp_size < 0x24U || n->sp_size > SCD_NATIVE_SP_MAX || n->sp_address > UINT32_C(0x00FFFFFF) || n->sp_address + n->sp_size < n->sp_address)
      return scd_native_sub_fail_boot(x, SCD_NATIVE_BOOT_BAD_HEADER);
    if (rd(x, SCD_NATIVE_WORD_RAM_SUB + 0x30U, 4U, &v) != 0) return 1;
    if (v >= SCD_NATIVE_IP_AREA_END) return scd_native_sub_fail_boot(x, SCD_NATIVE_BOOT_BAD_HEADER); /* an IP that begins outside the boot area */
    end = n->sp_address + n->sp_size;
    if (end < SCD_NATIVE_IP_AREA_END) end = SCD_NATIVE_IP_AREA_END;
    n->boot_blocks = (end + 2047U) / 2048U;
    if (n->boot_blocks * 2048U > SCD_WORD_RAM_BYTES) return scd_native_sub_fail_boot(x, SCD_NATIVE_BOOT_BAD_HEADER);
    scd_native_read_begin(n, 1U, n->boot_blocks - 1U, 2048U);
    n->sub_phase = n->boot_blocks > 1U ? SCD_NSB_READ_REST : SCD_NSB_COPY_SP;
    n->sub_index = 0U;
    return done(x);
  }
  case SCD_NSB_COPY_SP: /* the SP descriptor's extent to PRG RAM $6000 */
    for (i = 0; i < SCD_NATIVE_COPY_CHUNK && n->sub_index < n->sp_size; ++i, ++n->sub_index)
      if (rd(x, SCD_NATIVE_WORD_RAM_SUB + n->sp_address + n->sub_index, 1U, &v) != 0 || wr(x, SCD_NATIVE_SUB_SP_BASE + n->sub_index, 1U, v) != 0)
        return 1;
    if (n->sub_index >= n->sp_size) n->sub_phase = SCD_NSB_CHECK_SP;
    return done(x);
  case SCD_NSB_CHECK_SP: /* the SP header's jump-offset table must lie inside the module */
    if (rd(x, SCD_NATIVE_SUB_SP_BASE + 0x18U, 4U, &v) != 0) return 1;
    if (v < 0x20U || v > n->sp_size - 2U || (v & 1U) != 0U) /* no wrap: sp_size >= 0x24 is checked earlier */ return scd_native_sub_fail_boot(x, SCD_NATIVE_BOOT_SP_INVALID);
    n->sp_start = v;
    n->sub_phase = SCD_NSB_REPORT;
    return done(x);
  case SCD_NSB_REPORT: /* Word RAM back to main (RET), boot result to main (COMSTAT0) */
    if (wr(x, 0xFF8003U, 1U, 0x01U) != 0 || wr(x, 0xFF8020U, 2U, SCD_NATIVE_BOOT_OK) != 0) return 1;
    n->sub_phase = SCD_NSB_ACK;
    return done(x);
  case SCD_NSB_ACK:
    if (rd(x, 0xFF8010U, 2U, &v) != 0) return 1;
    if (v != 0xA5A5U) return wait(x);
    if (wr(x, 0xFF8020U, 2U, 0U) != 0) return 1;
    n->sub_phase = SCD_NSB_ACK_CLEAR;
    return done(x);
  case SCD_NSB_ACK_CLEAR: /* main has its copy of the IP: 1M Word RAM, RET = 1, before the SP's init runs (as the originals do) */
    if (rd(x, 0xFF8010U, 2U, &v) != 0) return 1;
    if (v != SCD_NATIVE_BOOT_IP_COPIED) return wait(x);
    if (wr(x, 0xFF8003U, 1U, 0x05U) != 0) return 1;
    n->sub_phase = SCD_NSB_BANK;
    return done(x);
  case SCD_NSB_BANK: /* main has filled its bank: the communication words are clear again */
    if (rd(x, 0xFF8010U, 2U, &v) != 0) return 1;
    if (v != 0U) return wait(x);
    if (wr(x, 0xFF800FU, 1U, x->m->native_profile->sub_flag_at_start) != 0) return 1;
    n->sub_phase = SCD_NSB_INSTALL;
    return done(x);
  case SCD_NSB_INSTALL: /* the SP's usercalls, then _USERCALL0 (user init) before level-2 processing is enabled */
    c->a[1] = SCD_NATIVE_SUB_SP_BASE;
    c->a[0] = SCD_NATIVE_SUB_SP_BASE + n->sp_start;
    memset(&n->bram, 0, sizeof n->bram); /* a (re)booted sub program starts without a _BURAM call in progress and must BRMINIT again */
    if (scd_native_setjmptbl(x) != 0 || cd_init(x) != 0) return 1; /* the CD layer (HOCK, initial TOC read, IEN4) before the user's init */
    c->sr = UINT16_C(0x2000);
    n->sub_phase = SCD_NSB_DONE;
    return call(x, SCD_NATIVE_SUB_USERCALL0, SCD_NSVC_S_KERNEL_INIT_RET);
  default: /* main reset the sub alone: the program is still in PRG RAM and its kernel starts again (ADR 0368) */
    return scd_native_sub_restart(x);
  }
}

/* The kernel calls _USERCALL1 (D0.W = _USERMODE) once per level-2 processing. */
static int scd_native_kernel_call_main(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  uint32_t mode = 0U;
  x->m->native.int2_count = 0U;
  if (rd(x, SCD_NATIVE_SUB_USERMODE, 2U, &mode) != 0) return 1;
  c->d[0] = (c->d[0] & UINT32_C(0xFFFF0000)) | mode;
  return call(x, SCD_NATIVE_SUB_USERCALL1, SCD_NSVC_S_KERNEL_LOOP);
}

static int scd_native_sub_step(ScdNativeCtx *x, uint32_t service) {
  ScdCpu *c = scd_nc(x);
  uint32_t v = 0U, w = 0U;
  switch (service) {
  case SCD_NSVC_S_RESET: return scd_native_sub_reset(x);
  case SCD_NSVC_S_KERNEL_INIT_RET:
    if (rd(x, 0xFF8033U, 1U, &v) != 0 || wr(x, 0xFF8033U, 1U, v | 0x04U) != 0) return 1; /* IEN2 */
    c->sr = UINT16_C(0x2000);
    return scd_native_kernel_call_main(x);
  case SCD_NSVC_S_KERNEL_LOOP: /* wait for the next level-2 processing, then the next _USERCALL1 */
    if (x->m->native.int2_count == 0U) {
      c->sr = UINT16_C(0x2000);
      return kernel_sleep(x, SCD_NSVC_S_KERNEL_LOOP);
    }
    return scd_native_kernel_call_main(x);
  case SCD_NSVC_S_SETJMPTBL:
    if (scd_native_setjmptbl(x) != 0) return 1;
    return rts(x);
  case SCD_NSVC_S_WAITVSYNC: /* the level-2 count at the call, kept on the guest stack while waiting */
    if (wr(x, c->a[7] - 2U, 2U, x->m->native.int2_count) != 0) return 1;
    c->a[7] -= 2U;
    c->pc = scd_native_entry_of(SCD_NSVC_S_WAITVSYNC_WAIT);
    return done(x);
  case SCD_NSVC_S_WAITVSYNC_WAIT:
    if (rd(x, c->a[7], 2U, &w) != 0) return 1;
    if (x->m->native.int2_count == w) return spin_on(x, SCD_NSVC_S_WAITVSYNC_WAIT); /* _WAITVSYNC never STOPs, ADR 0371 */
    c->a[7] += 2U;
    return rts(x);
  case SCD_NSVC_S_CDBIOS: return scd_native_cdbios(x);
  case SCD_NSVC_S_CDCTRN_COPY: return scd_native_cdctrn_copy(x);
  case SCD_NSVC_S_BURAM: return scd_native_buram(x);
  case SCD_NSVC_S_BURAM_STEP: return scd_native_buram_step(x);
  case SCD_NSVC_S_CDBOOT: return scd_native_cdboot(x);
  case SCD_NSVC_S_USERCALL_DEFAULT: return rts(x);
  case SCD_NSVC_S_USERCALL3_ABSENT: return fault(x, SCD_NATIVE_FAULT_UNIMPLEMENTED, SCD_NATIVE_SUB_USERCALL3, 0U, 0U);
  case SCD_NSVC_S_LEVEL2: /* system processing (the tick _WAITVSYNC waits for, the LEDs), then the user's level-2 routine; D0-D7/A0-A6 preserved around it */
    if (save_regs(x, 8U, 7U) != 0) return 1;
    x->m->native.int2_count = (x->m->native.int2_count + 1U) & 0xFFFFU;
    if (cd_led_tick(x) != 0) return 1;
    return call(x, SCD_NATIVE_SUB_USERCALL2, SCD_NSVC_S_LEVEL2_RET);
  case SCD_NSVC_S_LEVEL2_RET:
    if (restore_regs(x, 8U, 7U) != 0) return 1;
    return rte(x);
  case SCD_NSVC_S_LEVEL4: /* the drive process (no register of the interrupted code is touched: nothing to save) */
    if (cd_level4(x) != 0) return 1;
    return rte(x);
  case SCD_NSVC_S_LEVEL5: /* the CDC process */
    if (cd_level5(x) != 0) return 1;
    return rte(x);
  case SCD_NSVC_S_LEVEL6: /* the subcode process */
    if (cd_level6(x) != 0) return 1;
    return rte(x);
  case SCD_NSVC_S_RTE: return rte(x);
  case SCD_NSVC_S_UNEXPECTED: return unexpected(x, 0U);
  default: break;
  }
  if (service >= SCD_NSVC_S_EXC0 && service < SCD_NSVC_S_TRAP0) return unexpected(x, SCD_NATIVE_SUB_ADRERR + 6U * (service - SCD_NSVC_S_EXC0));
  if (service >= SCD_NSVC_S_TRAP0 && service < SCD_NSVC_S_FIXED_END) return unexpected(x, SCD_NATIVE_SUB_TRAP00 + 6U * (service - SCD_NSVC_S_TRAP0));
  return scd_fail(x->m, x->cpu, SCD_STOP_INTERNAL, x->pc, service);
}

int scd_native_step(ScdMachine *m, uint32_t cpu, uint32_t service) {
  ScdNativeCtx x;
  int result;
  x.m = m;
  x.cpu = cpu;
  x.pc = m->cpu[cpu].pc & UINT32_C(0x00FFFFFF);
  x.accesses = 0U;
  m->cpu[cpu].prefetch = x.pc + SCD_NATIVE_MARKER_BYTES;
  if (cpu == SCD_MAIN) return scd_native_main_step(&x, service);
  {
    /* A sub step that met a Word RAM wait is abandoned like an instruction: the scheduler restores the processor, this restores the firmware
     * state, and the step is retried whole once main hands Word RAM over (ADR 0366 section 2.3). */
    const ScdNativeFirmware before = m->native;
    result = scd_native_sub_step(&x, service);
    if (result != 0 && m->stop.stop_class == SCD_STOP_NONE && m->sub_wait_request) m->native = before;
  }
  return result;
}

/* The sub's first runnable transition after its reset (ADR 0142 decision 3), for a native program: the reset exception from the vectors the
 * native main placed, whose PC must be a live native entry; nothing else is verified because nothing else is executable there. */
int scd_native_sub_epoch(ScdMachine *m, uint32_t pc) {
  ScdCpu *sub = &m->cpu[SCD_SUB];
  uint32_t k, ssp = 0U, entry = 0U, service = 0U;
  m->sub_pristine = 0U;
  for (k = 0; k < 4U; ++k) {
    ssp = (ssp << 8U) | m->prg_ram[k];
    entry = (entry << 8U) | m->prg_ram[4U + k];
  }
  entry &= UINT32_C(0x00FFFFFF);
  if (!scd_native_entry_live(m, SCD_SUB, entry, &service) || service != SCD_NSVC_S_RESET) {
    m->epoch_image = -1;
    return scd_fail(m, SCD_SUB, SCD_STOP_MATERIALIZED_IMAGE_UNVERIFIED, pc, entry);
  }
  m->epochs += 1U;
  m->epoch_image = -1;
  m->epoch_tick = m->now;
  sub->a[7] = ssp;
  sub->pc = entry;
  sub->sr = UINT16_C(0x2700);
  sub->irq.stopped = 0U;
  sub->irq.sampled_level = 0U;
  sub->irq.level7_edge_pending = 0U;
  if (sub->next < m->now) sub->next = m->now;
  sub->next += UINT64_C(40) * sub->cycle_ticks;
  scd_log(m, 0x71U, ssp, entry);
  return 0;
}

/* ---- snapshots (ADR 0366 section 2.12) ------------------------------------------------------------------------------------- */

/* Every execution-affecting field of ScdNativeFirmware, in a fixed order: the snapshot section's layout. Not state: `active` (the program's), the fault
 * record (a stopped machine is never saved) and the step counters (a report figure). */
static void bram_call_visit(ScdNativeBramCall *b, const ScdNativeStateVisitor *v) {
  uint32_t *const call[] = {&b->blocks, &b->initialized, &b->busy, &b->phase, &b->index, &b->carry, &b->sp, &b->a0, &b->a1, &b->d1, &b->mode, &b->size, &b->start, &b->found_start,
                            &b->found_size, &b->out_mask, &b->out_d0, &b->out_d1, &b->out_a0};
  uint32_t i;
#if UINTPTR_MAX > 0xFFFFFFFFU
  _Static_assert(sizeof(ScdNativeBramCall) == sizeof call / sizeof call[0] * 4U + sizeof b->name, "ScdNativeBramCall: a field is missing from the snapshot");
#endif
  for (i = 0; i < sizeof call / sizeof call[0]; ++i) v->u32(v->context, call[i]);
  v->bytes(v->context, b->name, sizeof b->name);
}

void scd_native_state_visit(ScdMachine *m, const ScdNativeStateVisitor *v) {
  ScdNativeFirmware *n = &m->native;
  ScdNativeCd *cd = &n->cd;
  ScdNativeBram *b = &n->bram;
  uint32_t i;
  uint32_t *const boot[] = {&n->main_phase, &n->main_index, &n->main_result, &n->warm, &n->sub_phase, &n->sub_index, &n->int2_count, &n->read_phase, &n->read_lba, &n->read_count, &n->read_done,
                            &n->read_offset, &n->read_last_pt, &n->sp_address, &n->sp_size, &n->sp_start, &n->boot_blocks};
  uint32_t *const drive[] = {&cd->queue_head, &cd->queue_count, &cd->busy, &cd->sent, &cd->last_fn, &cd->ticks, &cd->rs0, &cd->rs1, &cd->abs_msf, &cd->rel_msf, &cd->song, &cd->report, &cd->state, &cd->expect, &cd->expect_since, &cd->led_mode, &cd->led_manual, &cd->led_ticks, &cd->led_lit, &cd->toc_phase,
                             &cd->toc_valid, &cd->toc_track, &cd->first_track, &cd->last_track, &cd->toc_end, &cd->leadout, &cd->toc_read_last, &cd->toc_written, &cd->rom_active,
                             &cd->rom_any, &cd->rom_held, &cd->reading, &cd->rom_next, &cd->rom_end, &cd->ring_head, &cd->ring_count, &cd->last_header, &cd->cur_header,
                             &cd->ring_gen, &cd->hold_paused, &cd->volume, &cd->master_volume, &cd->cdc_mode, &cd->autoplay, &cd->resume_lba, &cd->resume_rest, &cd->resume_plain,
                             &cd->sent_code, &cd->msc_active, &cd->msc_mode, &cd->msc_track, &cd->msc_armed, &cd->drive_track, &cd->fade_target, &cd->fade_rate,
                             &cd->scan_paused, &cd->standby_after, &cd->pause_ticks, &cd->standby, &cd->standby_lba, &cd->scd_mode, &cd->scd_head, &cd->scd_count, &cd->scd_have_last,
                             &cd->scd_crc_errors, &cd->scd_lost, &cd->cbt_phase, &cd->cbt_type, &cd->cbt_buffer, &cd->cbt_done};
#if UINTPTR_MAX > 0xFFFFFFFFU
  /* A new field changes one of these sizes: add it above (or, when it is no state, here). */
  _Static_assert(sizeof(ScdNativeCd) == sizeof drive / sizeof drive[0] * 4U + sizeof cd->queue + sizeof cd->track_start + sizeof cd->track_data + sizeof cd->ring_pt + sizeof cd->ring_header + sizeof cd->scd_q + sizeof cd->scd_last,
                 "ScdNativeCd: a field is missing from the snapshot");
  _Static_assert(sizeof(ScdNativeBram) == sizeof b->call + sizeof b->loaded + sizeof b->dirty + sizeof b->media,
                 "ScdNativeBram: a field is missing from the snapshot");
  _Static_assert(offsetof(ScdNativeFirmware, cd) == 120U && offsetof(ScdNativeFirmware, bram) == 120U + sizeof(ScdNativeCd) &&
                     offsetof(ScdNativeFirmware, mburam) == 120U + sizeof(ScdNativeCd) + sizeof(ScdNativeBram) && sizeof boot / sizeof boot[0] == 17U,
                 "ScdNativeFirmware: a field is missing from the snapshot (active, the fault record and steps are not state)");
#endif
  for (i = 0; i < sizeof boot / sizeof boot[0]; ++i) v->u32(v->context, boot[i]);
  v->u64(v->context, &n->read_since);
  for (i = 0; i < SCD_NATIVE_CD_QUEUE; ++i) {
    v->u32(v->context, &cd->queue[i].fn);
    v->u32(v->context, &cd->queue[i].a);
    v->u32(v->context, &cd->queue[i].b);
  }
  for (i = 0; i < sizeof drive / sizeof drive[0]; ++i) v->u32(v->context, drive[i]);
  for (i = 0; i <= SCD_NATIVE_CD_MAX_TRACKS; ++i) v->u32(v->context, &cd->track_start[i]);
  v->bytes(v->context, cd->track_data, sizeof cd->track_data);
  for (i = 0; i < SCD_NATIVE_CD_RING; ++i) {
    v->u32(v->context, &cd->ring_pt[i]);
    v->u32(v->context, &cd->ring_header[i]);
  }
  for (i = 0; i < SCD_NATIVE_SUBCODE_QUEUE; ++i) v->bytes(v->context, cd->scd_q[i], 12U);
  v->bytes(v->context, cd->scd_last, 12U);
  bram_call_visit(&b->call, v);
  v->bytes(v->context, b->loaded, sizeof b->loaded);
  v->bytes(v->context, b->dirty, sizeof b->dirty);
  v->bytes(v->context, b->media, sizeof b->media);
  bram_call_visit(&n->mburam, v);
  if (n->mburam.busy != 0U && m->ram_cart != NULL) { /* the image of a running _mburam call: the blocks it holds */
    ScdRamCart *cart = m->ram_cart;
    const uint32_t blocks = cart->size / SCD_BRAM_BLOCK;
    v->bytes(v->context, cart->loaded, blocks);
    v->bytes(v->context, cart->dirty, blocks);
    for (i = 0; i < blocks; ++i)
      if (cart->loaded[i] != 0U || cart->dirty[i] != 0U) v->bytes(v->context, cart->image + SCD_BRAM_BLOCK * i, SCD_BRAM_BLOCK);
  }
}

/* ---- what a restored state may hold ---- */

static int all_zero(const void *data, size_t n) {
  const uint8_t *p = (const uint8_t *)data;
  size_t i;
  for (i = 0; i < n; ++i)
    if (p[i] != 0U) return 0;
  return 1;
}

static int msf_header_ok(uint32_t h) { /* BCD mm:ss:ff and mode 1 */
  uint32_t lba = 0U;
  return (h & 0xFFU) == 1U && cd_time_lba(h & UINT32_C(0xFFFFFF00), &lba);
}

/* The two bootstraps: the index ranges of each phase, the disc read each phase performs, and the handshake that orders the processors. */
static int boot_state_ok(const ScdMachine *m) {
  const ScdNativeFirmware *n = &m->native;
  const uint32_t mp = n->main_phase, sp = n->sub_phase;
  uint32_t end;
  if (mp > SCD_NMB_DONE || sp > SCD_NSB_DONE || n->read_phase > SCD_NRD_DONE || n->warm > 1U) return 0;
  /* a bootstrap runs with its processor on the reset entry; nothing else can run before it ends */
  if (mp < SCD_NMB_DONE && (m->cpu[SCD_MAIN].pc & UINT32_C(0x00FFFFFF)) != scd_native_entry_of(SCD_NSVC_M_RESET)) return 0;
  if (sp > SCD_NSB_START && sp < SCD_NSB_DONE && (m->cpu[SCD_SUB].pc & UINT32_C(0x00FFFFFF)) != scd_native_entry_of(SCD_NSVC_S_RESET)) return 0;
  switch (mp) {
  case SCD_NMB_CLEAR: if ((n->main_index & 3U) != 0U || n->main_index >= scd_native_clear_end(n)) return 0; break;
  case SCD_NMB_VIDEO: if (n->main_index % SCD_NATIVE_COPY_CHUNK != 0U || n->main_index >= 0x10000U || n->warm == 0U) return 0; break;
  case SCD_NMB_SUB_PAGE: if ((n->main_index & 1U) != 0U || n->main_index >= SCD_NATIVE_SUB_PAGE_BYTES) return 0; break;
  case SCD_NMB_COPY_IP: if ((n->main_index & 3U) != 0U || n->main_index >= 0x8000U) return 0; break;
  case SCD_NMB_BANK: if (n->main_index % SCD_NATIVE_COPY_CHUNK != 0U || n->main_index >= 0x8000U) return 0; break;
  case SCD_NMB_ENTER: case SCD_NMB_DONE: if (n->main_index != 0x8000U) return 0; break;
  default: if (n->main_index > 0x10000U) return 0; break;
  }
  /* the sub runs only after main released it; main passes each half of the result handshake only after the sub made it */
  if (mp <= SCD_NMB_SUB_RELEASE && sp != SCD_NSB_START) return 0;
  if (mp <= SCD_NMB_RESULT ? n->main_result != 0U : n->main_result == 0U) return 0;
  if (mp > SCD_NMB_ACK && n->main_result != SCD_NATIVE_BOOT_OK) return 0;
  if (mp > SCD_NMB_RESULT && sp < SCD_NSB_ACK) return 0;
  if (mp > SCD_NMB_ACK && sp < SCD_NSB_ACK_CLEAR) return 0;
  if (sp > SCD_NSB_ACK && mp < SCD_NMB_ACK) return 0;
  if (sp > SCD_NSB_ACK_CLEAR && mp < SCD_NMB_BANK) return 0; /* the sub switches Word RAM to 1M only after main's IP copy */
  if (sp > SCD_NSB_BANK && mp < SCD_NMB_ENTER) return 0;
  if (mp > SCD_NMB_BANK && sp < SCD_NSB_BANK) return 0;
  /* the SP descriptor: known from the header phase on, and then always one the header check accepts */
  if (sp <= SCD_NSB_HEADER) {
    if (n->sp_address != 0U || n->sp_size != 0U || n->boot_blocks != 0U || n->sp_start != 0U || n->sub_index != 0U) return 0;
  } else {
    if (n->sp_size < 0x24U || n->sp_size > SCD_NATIVE_SP_MAX || n->sp_address > UINT32_C(0x00FFFFFF)) return 0;
    end = n->sp_address + n->sp_size;
    if (end < SCD_NATIVE_IP_AREA_END) end = SCD_NATIVE_IP_AREA_END;
    if (n->boot_blocks != (end + 2047U) / 2048U || n->boot_blocks * 2048U > SCD_WORD_RAM_BYTES) return 0;
    if (sp == SCD_NSB_READ_REST ? n->sub_index != 0U : sp == SCD_NSB_COPY_SP ? n->sub_index >= n->sp_size : n->sub_index != n->sp_size) return 0;
    if (sp <= SCD_NSB_CHECK_SP ? n->sp_start != 0U : n->sp_start < 0x20U || n->sp_start > n->sp_size - 2U || (n->sp_start & 1U) != 0U) return 0;
  }
  /* the boot read */
  if (n->read_since > m->now) return 0;
  if (sp == SCD_NSB_START) return n->read_phase == SCD_NRD_INIT && n->read_lba == 0U && n->read_count == 0U && n->read_done == 0U && n->read_offset == 0U && n->read_since == 0U;
  if (sp <= SCD_NSB_HEADER) {
    if (n->read_lba != 0U || n->read_count != 1U || n->read_offset != 0U) return 0;
  } else if (n->read_lba != 1U || n->read_count != n->boot_blocks - 1U || n->read_offset != 2048U) {
    return 0;
  }
  if (sp == SCD_NSB_READ0 || sp == SCD_NSB_READ_REST) return n->read_phase != SCD_NRD_DONE && n->read_done < n->read_count;
  return n->read_phase == SCD_NRD_DONE && n->read_done == n->read_count;
}

static int cd_request_ok(const ScdNativeCdRequest *r) { /* what the dispatcher can have queued (before any TOC was known) */
  static const ScdNativeCd no_toc;
  uint32_t v = 0U;
  switch (r->fn) {
  case SCD_NATIVE_CD_INTERNAL_TOC: return r->a == 1U && r->b == 0xFFU;
  case 0x0002U: case 0x0003U: case 0x0004U: case 0x0005U: case 0x0006U: case 0x0007U: case 0x0008U: case 0x0009U: case 0x000AU: return r->a == 0U && r->b == 0U;
  case 0x0010U: return (r->a & 0x7FU) != 0U && (r->a & 0x7FU) <= SCD_NATIVE_CD_MAX_TRACKS && r->a <= 0xFFU && (r->b == 0xFFU || (r->b != 0U && r->b <= SCD_NATIVE_CD_MAX_TRACKS));
  case 0x0011U: case 0x0012U: case 0x0013U: case 0x0014U: case 0x0015U: case 0x0016U: case 0x0019U: return r->b == 0U && cd_music_ok(&no_toc, r->fn, r->a, &v);
  case 0x0017U: case 0x0018U: return r->b == 0U && cd_range_ok(r->fn, r->a, 0U, &v);
  case 0x0020U: case 0x0021U: return cd_range_ok(r->fn, r->a, r->b, &v);
  default: return 0;
  }
}

/* The CD layer: the relations between its request, TOC, read, music and fader state that every step keeps. */
static int cd_state_ok(const ScdMachine *m, const ScdNativeCd *cd) {
  uint32_t i;
  if (cd->queue_head >= SCD_NATIVE_CD_QUEUE || cd->queue_count > SCD_NATIVE_CD_QUEUE || cd->ring_head >= SCD_NATIVE_CD_RING || cd->ring_count > SCD_NATIVE_CD_HOLD_AT) return 0;
  for (i = 0; i < cd->queue_count; ++i)
    if (!cd_request_ok(&cd->queue[(cd->queue_head + i) % SCD_NATIVE_CD_QUEUE])) return 0;
  if (cd->toc_valid > 1U || cd->rom_active > 1U || cd->rom_any > 1U || cd->reading > 1U || cd->hold_paused > 1U || cd->autoplay > 1U || cd->msc_active > 1U ||
      cd->msc_armed > 1U || cd->led_manual > 1U || cd->led_mode > 0xFFU || cd->led_ticks >= cd_led_period(m) || cd->led_lit != cd_led_lit(m, cd) ||
      cd->report > 2U || cd->expect > SCD_NCE_OPEN || (cd->song > SCD_NATIVE_CD_MAX_TRACKS && cd->song != 0xFFFFU) || cd->rs0 > 0x0FU || cd->rs1 > 0x0FU || cd->drive_track > SCD_NATIVE_CD_MAX_TRACKS)
    return 0;
  /* the last drive command is one this layer sends; only a report request carries a code */
  if ((cd->sent > 9U && cd->sent != 13U) || cd->sent == 5U || cd->sent_code > 5U || (cd->sent != 2U && cd->sent_code != 0U)) return 0;
  if (cd->last_fn != 0U && cd->last_fn != SCD_NATIVE_CD_INTERNAL_TOC && !((cd->last_fn >= 2U && cd->last_fn <= 10U) ||
      (cd->last_fn >= 0x10U && cd->last_fn <= 0x19U) || cd->last_fn == 0x20U || cd->last_fn == 0x21U))
    return 0;
  /* busy is exactly "the kernel reads the first TOC"; the state is one _CDSTAT can show, the TOC state exactly while one is read */
  if (cd->toc_phase > 5U || cd->toc_phase == 1U || cd->busy != (cd->toc_phase != 0U && cd->last_fn == SCD_NATIVE_CD_INTERNAL_TOC ? 1U : 0U)) return 0;
  if (cd->state != 0U && cd->state != 1U && cd->state != 3U && cd->state != 5U && cd->state != 8U && cd->state != 0x10U && cd->state != 0x20U && cd->state != 0x40U) return 0;
  if (cd->toc_end > 0xFFU || cd->resume_lba >= SCD_NATIVE_CD_MSF_SECTORS || cd->resume_rest > 1U || cd->resume_plain > 1U) return 0;
  if (cd->first_track > SCD_NATIVE_CD_MAX_TRACKS || cd->toc_track > SCD_NATIVE_CD_MAX_TRACKS || cd->toc_read_last > SCD_NATIVE_CD_MAX_TRACKS || cd->leadout >= SCD_NATIVE_CD_MSF_SECTORS) return 0;
  if ((cd->toc_phase >= 3U || cd->toc_valid != 0U) && (cd->first_track == 0U || cd->last_track < cd->first_track || cd->last_track > SCD_NATIVE_CD_MAX_TRACKS)) return 0;
  if (cd->toc_phase >= 4U && (cd->toc_track < cd->first_track || cd->toc_track > cd->last_track)) return 0;
  for (i = 0; i <= SCD_NATIVE_CD_MAX_TRACKS; ++i) {
    const int known = cd->toc_valid != 0U ? i >= cd->first_track && i <= cd->toc_read_last : cd->toc_phase >= 4U && i >= cd->first_track && i < cd->toc_track;
    if (cd->track_data[i] > 1U || cd->track_start[i] >= SCD_NATIVE_CD_MSF_SECTORS || (!known && (cd->track_start[i] != 0U || cd->track_data[i] != 0U))) return 0;
    if (known && (cd->track_start[i] >= cd->leadout || (i > cd->first_track && cd->toc_written == 0U && cd->track_start[i] <= cd->track_start[i - 1U]))) return 0;
  }
  if (cd->toc_valid != 0U && (cd->toc_read_last < cd->first_track || cd->toc_read_last > cd->last_track || cd->toc_track > cd->last_track)) return 0;
  if (cd->toc_valid == 0U && cd->toc_read_last != 0U) return 0;
  if (cd->toc_written > 1U || (cd->toc_written != 0U && cd->toc_valid == 0U)) return 0;
  /* the data read: a hold belongs to a running read, the ring holds complete Mode 1 blocks of the CDC buffer, a bounded read has not passed its end */
  if (cd->rom_held > 2U || (cd->rom_held != 0U && cd->rom_active == 0U)) return 0;
  if (cd->rom_next > SCD_NATIVE_CD_MSF_SECTORS || (cd->rom_end != SCD_NATIVE_CD_OPEN_END && cd->rom_end > SCD_NATIVE_CD_MSF_SECTORS)) return 0;
  if (cd->rom_active != 0U && cd->rom_any == 0U && cd->rom_end != SCD_NATIVE_CD_OPEN_END && cd->rom_next >= cd->rom_end) return 0;
  for (i = 0; i < SCD_NATIVE_CD_RING; ++i)
    if (cd->ring_pt[i] > 0xFFFFU) return 0;
  for (i = 0; i < cd->ring_count; ++i)
    if (!msf_header_ok(cd->ring_header[(cd->ring_head + i) % SCD_NATIVE_CD_RING])) return 0;
  if (cd->reading != 0U && !msf_header_ok(cd->cur_header)) return 0;
  if (cd->cdc_mode > 0x0CU || (cd->cdc_mode & 3U) != 0U) return 0;
  /* music needs a TOC; a one-track mode is a position on one of its audio tracks */
  if (cd->msc_mode > SCD_NATIVE_MSC_REPEAT || cd->msc_track > SCD_NATIVE_CD_MAX_TRACKS) return 0;
  if (cd->msc_mode != SCD_NATIVE_MSC_CONTINUOUS && (cd->msc_active == 0U || cd->msc_track > SCD_NATIVE_CD_MAX_TRACKS)) return 0;
  if (cd->scan_paused > 1U || cd->standby > 1U || cd->standby_after > 0xFFFEU || (cd->standby_after != 0U && cd->standby_after < 0x1194U) || (cd->standby_after != 0U && cd->pause_ticks > cd->standby_after) ||
      (cd->standby_after == 0U && cd->pause_ticks != 0U) || (cd->standby != 0U && (cd->msc_active == 0U || cd->standby_lba >= SCD_NATIVE_CD_MSF_SECTORS)))
    return 0;
  /* the subcode queue */
  if (cd->scd_mode > 3U || cd->scd_head >= SCD_NATIVE_SUBCODE_QUEUE || cd->scd_count > SCD_NATIVE_SUBCODE_QUEUE || cd->scd_have_last > 1U || (cd->scd_count != 0U && cd->scd_have_last == 0U)) return 0;
  /* _CDBOOT: a read belongs to a known TOC, the copied bytes to the copy */
  if (cd->cbt_phase > SCD_NBT_COPY || (cd->cbt_type > SCD_NBT_TYPE_GAME && cd->cbt_type != SCD_NBT_TYPE_NOT_READY) || (cd->cbt_buffer & 1U) != 0U || cd->cbt_buffer > UINT32_C(0x00FFFFFF) ||
      cd->cbt_done > SCD_NATIVE_CD_TRANSFER || cd->cbt_done % SCD_NATIVE_COPY_CHUNK != 0U || (cd->cbt_phase == SCD_NBT_COPY && cd->cbt_done == SCD_NATIVE_CD_TRANSFER))
    return 0;
  return cd->volume <= 0xFFFFU && cd->master_volume <= 0x7FFFU && cd->fade_target <= 0xFFFFU && cd->fade_rate <= 0xFFFFU;
}

/* A backup RAM call: the phases each selector has, and what the call's image must be by then. */
static int bram_present(const ScdBramMedium *d, uint32_t first, uint32_t count) {
  for (; count != 0U; ++first, --count)
    if (d->loaded[first] == 0U && d->image.dirty[first] == 0U) return 0;
  return 1;
}

static int bram_state_ok(const ScdMachine *m, uint32_t cpu) {
  static const uint16_t phases[9] = { /* bit SCD_NBR_x */
      0x107U, 0x107U, 0x107U,                                        /* INIT, STAT, SERCH: ARGS LOAD WORK RETURN */
      0x147U, 0x19FU, 0x187U, 0x187U, 0x147U, 0x127U};               /* READ +COPY_OUT; WRITE +COPY_IN COMMIT FLUSH; DEL, FORMAT +FLUSH; DIR +COPY_OUT; VERIFY +COMPARE */
  const ScdBramMedium d = bram_medium((ScdMachine *)(uintptr_t)m, cpu); /* only read here */
  const ScdNativeBramCall *b = d.call;
  const ScdBramImage *img = &d.image;
  ScdBramRange ranges[3];
  ScdBramEntry e;
  uint32_t fn, i, r, k = 0U, fr = 0U, fi = 0U, loaded = 0U, dirty = 0U, known, first = 0U, count = 0U;
  if (b->initialized > 1U || b->busy > SCD_BRM_VERIFY + 1U || b->phase > SCD_NBR_RETURN || b->carry > 1U || b->out_mask > 15U || b->name[SCD_BRAM_NAME] != 0U) return 0;
  if (cpu == SCD_SUB || b->busy != 0U) /* the cartridge's arrays are state only during a call */
    for (i = 0; i < img->blocks; ++i) {
      if (d.loaded[i] > 1U || img->dirty[i] > 1U) return 0;
      loaded += d.loaded[i];
      dirty += img->dirty[i];
    }
  if (b->busy == 0U) return 1; /* no call: what the last one left is never read again */
  fn = b->busy - 1U;
  if (b->blocks != (cpu == SCD_MAIN && b->phase == SCD_NBR_ARGS ? 0U : img->blocks)) return 0;
  if ((phases[fn] & (1U << b->phase)) == 0U || (fn != SCD_BRM_INIT && b->initialized == 0U)) return 0;
  if (b->phase <= SCD_NBR_WORK && (dirty != 0U || b->index != 0U || b->carry != 0U || b->out_mask != 0U)) return 0;
  if (b->phase == SCD_NBR_ARGS && loaded != 0U) return 0;
  if (dirty != 0U && b->phase != SCD_NBR_COPY_IN && b->phase != SCD_NBR_COMMIT && b->phase != SCD_NBR_FLUSH) return 0;
  if (dirty != 0U && img->dirty[0] != 0U) return 0; /* the reserved block is never written */
  if (b->phase != SCD_NBR_ARGS && (fn == SCD_BRM_WRITE || fn == SCD_BRM_VERIFY) && ((b->mode != SCD_BRAM_MODE_PLAIN && b->mode != SCD_BRAM_MODE_PROTECTED) || b->size == 0U || b->size > 0xFFFFU)) return 0;
  if (b->phase == SCD_NBR_ARGS) return 1;
  if (b->blocks == 0U) return b->phase <= SCD_NBR_WORK || b->phase == SCD_NBR_RETURN; /* an empty slot: an answer, and nothing else */
  if (b->phase <= SCD_NBR_WORK) { /* blocks are loaded in order, and only those the selector reads; the work starts when none is missing */
    known = bram_ranges(&d, fn, ranges);
    for (r = 0; r < known; ++r) {
      const uint32_t missing = bram_missing(&d, ranges[r]);
      if (missing != ranges[r].end && b->phase == SCD_NBR_WORK) return 0;
      loaded -= missing - ranges[r].first;
    }
    return loaded == 0U;
  }
  if (fn == SCD_BRM_FORMAT ? loaded != 0U : d.loaded[b->blocks - 1U] == 0U) return 0;
  if (cpu == SCD_SUB && loaded != (fn == SCD_BRM_FORMAT ? 0U : fn == SCD_BRM_INIT || fn == SCD_BRM_STAT ? 1U : b->blocks)) return 0;
  if (b->phase == SCD_NBR_RETURN) return 1;
  if (b->carry != 0U) return 0; /* a call that has already failed only returns */
  if (fn == SCD_BRM_FORMAT) return dirty == 1U && img->dirty[b->blocks - 1U] != 0U; /* FLUSH: the footer */
  if (scd_bram_directory(img, &first, &count) != SCD_BRAM_OK || !bram_present(&d, first, count)) return 0;
  switch (b->phase) {
  case SCD_NBR_COPY_IN:
  case SCD_NBR_COMMIT: { /* the file was admitted: it goes right after the last one and fits */
    int32_t replace = 0;
    if (b->phase == SCD_NBR_COPY_IN ? b->index >= b->size : b->index != b->size) return 0;
    if (b->start != scd_bram_append_start(img) || scd_bram_admit(img, b->name, b->size, &replace) != SCD_BRAM_OK) return 0;
    return replace < 0 && bram_present(&d, b->start, b->index); /* an old file of the name is already deleted */
  }
  case SCD_NBR_FLUSH: /* the finished image, with at least one block still to write back */
    if (dirty == 0U || scd_bram_reconcile(img) != SCD_BRAM_OK) return 0;
    return (scd_bram_find(img, b->name, &k, &e) == SCD_BRAM_OK) == (fn == SCD_BRM_WRITE);
  case SCD_NBR_COMPARE:
    if (scd_bram_find(img, b->name, &k, &e) != SCD_BRAM_OK || !bram_present(&d, e.start, e.size)) return 0;
    return e.mode == b->mode && e.size == b->size && e.start == b->found_start && b->index < b->size;
  default: /* COPY_OUT */
    if (fn == SCD_BRM_DIR) return scd_bram_check(img) == SCD_BRAM_OK && scd_bram_counters(img, &fr, &fi) == SCD_BRAM_OK && (b->index < fi || b->index == 0U);
    if (scd_bram_find(img, b->name, &k, &e) != SCD_BRAM_OK || !bram_present(&d, e.start, e.size)) return 0;
    for (i = 0; i < e.size; ++i) {
      uint8_t payload[SCD_BRAM_BLOCK];
      if (scd_bram_payload(img, e.start + i, e.mode, payload) < 0) return 0;
    }
    return e.mode == b->mode && e.start == b->found_start && e.size == b->found_size && b->index < e.size;
  }
}

/* A restored machine: judged by what the firmware's own steps can produce, per phase, per selector and across the parts (ADR 0366 2.12). Guest addresses are
 * only ever used through the bus and carry no condition. `m` is the staged machine: its processors are already decoded. */
int scd_native_state_valid(const ScdMachine *m) {
  const ScdNativeFirmware *n = &m->native;
  if (!boot_state_ok(m)) return 0;
  /* the CD layer and the backup RAM service start with the sub program */
  if (n->main_phase != SCD_NMB_DONE ? !all_zero(&n->mburam, sizeof n->mburam) : !bram_state_ok(m, SCD_MAIN)) return 0; /* _mburam with main's */
  if (n->sub_phase != SCD_NSB_DONE) return all_zero(&n->cd, sizeof n->cd) && all_zero(&n->bram, sizeof n->bram);
  return cd_state_ok(m, &n->cd) && bram_state_ok(m, SCD_SUB);
}
