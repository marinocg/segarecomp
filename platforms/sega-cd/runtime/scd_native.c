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

#include <string.h>

#include "scd_native_abi.h"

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
uint32_t scd_native_rom_build(uint8_t *rom) {
  static const char id[] = "SEGARECOMP MEGA-CD FIRMWARE     (C)SEGARECOMP   NATIVE SEGA CD FIRMWARE (HOST C, ADR 0366)       "
                           "NATIVE SEGA CD FIRMWARE (HOST C, ADR 0366)       FW 00.02-ABI 01 ";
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
    else if (v >= 2U && v <= 5U) target = SCD_NATIVE_MAIN_ONKERR_SLOT + 6U * (v - 2U);         /* bus, address, illegal, zero divide */
    else if (v == 6U || v == 7U) target = SCD_NATIVE_MAIN_ONKERR_SLOT + 24U;                   /* CHK, TRAPV */
    else if (v == 8U) target = SCD_NATIVE_MAIN_ONKERR_SLOT + 42U;                              /* privilege */
    else if (v == 9U) target = SCD_NATIVE_MAIN_ONKERR_SLOT + 48U;                              /* trace */
    else if (v == 10U || v == 11U) target = SCD_NATIVE_MAIN_ONKERR_SLOT + 30U + 6U * (v - 10U); /* line A, line F */
    else if (v == 24U) target = rte;                                                           /* spurious */
    else if (v == 26U) target = SCD_NATIVE_MAIN_LEVEL2_SLOT;
    else if (v == 28U) target = UINT32_C(0xFFFFFFFF); /* level 4: the Gate Array's H-INT vector register answers (contract section 16) */
    else if (v == 30U) target = SCD_NATIVE_MAIN_LEVEL6_SLOT;
    else if (v >= 25U && v <= 31U) target = rte;                                               /* levels 1, 3, 5, 7 */
    else if (v >= 32U && v <= 47U) target = SCD_NATIVE_MAIN_TRAP00_SLOT + 6U * (v - 32U);
    scd_put32(rom + 4U * v, target);
  }
  memcpy(rom + 0x100U, id, sizeof id - 1U);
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
  SCD_NMB_CLEAR = 0, SCD_NMB_SLOTS, SCD_NMB_Z80_REQUEST, SCD_NMB_Z80_GRANTED, SCD_NMB_Z80_LOAD, SCD_NMB_VDP, SCD_NMB_SUB_HOLD, SCD_NMB_SUB_PAGE,
  SCD_NMB_SUB_RELEASE, SCD_NMB_RESULT, SCD_NMB_ACK, SCD_NMB_WORD_RAM, SCD_NMB_COPY_IP, SCD_NMB_ENTER, SCD_NMB_DONE
};

#define SCD_NATIVE_WORK_CLEAR_END 0xF700U /* work RAM below the firmware's variables and slot page */
static const uint16_t scd_native_vdp_defaults[19] = {0x8004, 0x8124, 0x8230, 0x833C, 0x8407, 0x8560, 0x8600, 0x8700, 0x8800, 0x8900,
                                                      0x8A00, 0x8B00, 0x8C81, 0x8D3C, 0x8E00, 0x8F02, 0x9001, 0x9100, 0x9200};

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
    for (i = 0; i < SCD_NATIVE_COPY_CHUNK && n->main_index < SCD_NATIVE_WORK_CLEAR_END; i += 4U, n->main_index += 4U)
      if (wr(x, SCD_NATIVE_MAIN_IP_BASE + n->main_index, 4U, 0U) != 0) return 1;
    if (n->main_index >= SCD_NATIVE_WORK_CLEAR_END) n->main_phase = SCD_NMB_SLOTS;
    return done(x);
  case SCD_NMB_SLOTS:
    for (i = 0; i < SCD_NATIVE_MAIN_SLOT_COUNT; ++i) {
      if (wr(x, SCD_NATIVE_MAIN_SLOT_PAGE + 6U * i, 2U, 0x4EF9U) != 0) return 1;
      if (wr(x, SCD_NATIVE_MAIN_SLOT_PAGE + 6U * i + 2U, 4U, scd_native_entry_of(scd_native_main_slot_default(i))) != 0) return 1;
    }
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
    if (wr(x, 0xA00000U, 1U, 0xF3U) != 0 || wr(x, 0xA00001U, 1U, 0x76U) != 0 || wr(x, 0xA11200U, 2U, 0x0000U) != 0 ||
        wr(x, 0xA11200U, 2U, 0x0100U) != 0 || wr(x, 0xA11100U, 2U, 0x0000U) != 0)
      return 1;
    n->main_phase = SCD_NMB_VDP;
    return done(x);
  case SCD_NMB_VDP:
    for (i = 0; i < 19U; ++i) {
      const uint32_t word = scd_native_vdp_defaults[i];
      if (wr(x, 0xC00004U, 2U, word) != 0 || wr(x, SCD_NATIVE_MAIN_VDP_CACHE + 2U * ((word >> 8) & 0x1FU), 2U, word) != 0) return 1;
    }
    n->main_phase = SCD_NMB_SUB_HOLD;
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
    if (wr(x, 0xA1200EU, 1U, 0U) != 0 || wr(x, 0xA12003U, 1U, 0x02U) != 0) return 1;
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
    if (wr(x, 0xA12010U, 2U, 0U) != 0) return 1;
    if (n->main_result != SCD_NATIVE_BOOT_OK) return fault(x, SCD_NATIVE_FAULT_BOOT, 0U, 0U, n->main_result);
    n->main_phase = SCD_NMB_WORD_RAM;
    return done(x);
  case SCD_NMB_WORD_RAM: /* RET: the sub returned 2M Word RAM (the IP area is there) */
    if (rd(x, 0xA12003U, 1U, &v) != 0) return 1;
    if ((v & 0x01U) == 0U) return wait(x);
    n->main_phase = SCD_NMB_COPY_IP;
    n->main_index = 0U;
    return done(x);
  case SCD_NMB_COPY_IP: /* $8000 bytes from Word RAM offset $200 to $FF0000 */
    for (i = 0; i < SCD_NATIVE_COPY_CHUNK && n->main_index < 0x8000U; i += 4U, n->main_index += 4U)
      if (rd(x, 0x200200U + n->main_index, 4U, &v) != 0 || wr(x, SCD_NATIVE_MAIN_IP_BASE + n->main_index, 4U, v) != 0) return 1;
    if (n->main_index >= 0x8000U) n->main_phase = SCD_NMB_ENTER;
    return done(x);
  case SCD_NMB_ENTER: /* enter the IP with V-INT unmasked (ADR 0366 section 2.7) */
    c->a[7] = SCD_NATIVE_MAIN_STACK_TOP;
    c->d[0] = 0U;
    c->d[1] = 0U;
    c->sr = UINT16_C(0x2000);
    c->pc = SCD_NATIVE_MAIN_IP_BASE;
    n->main_phase = SCD_NMB_DONE;
    return done(x);
  default: /* the reset slot re-entered after boot: a warm restart is not implemented */
    return fault(x, SCD_NATIVE_FAULT_UNIMPLEMENTED, SCD_NATIVE_MAIN_SLOT_PAGE, 0U, 0U);
  }
}

static int scd_native_main_step(ScdNativeCtx *x, uint32_t service) {
  uint32_t v = 0U;
  switch (service) {
  case SCD_NSVC_M_RESET: return scd_native_main_reset(x);
  case SCD_NSVC_M_VINT: /* IFL2 to the sub, count the frame, JSR _vint_ex (D0-D1/A0-A1 preserved around it) */
    if (save_regs(x, 2U, 2U) != 0) return 1;
    if (rd(x, 0xA12000U, 1U, &v) != 0 || wr(x, 0xA12000U, 1U, v | 0x01U) != 0) return 1;
    if (rd(x, SCD_NATIVE_MAIN_VINT_COUNT, 1U, &v) != 0 || wr(x, SCD_NATIVE_MAIN_VINT_COUNT, 1U, (v + 1U) & 0xFFU) != 0) return 1;
    return call(x, SCD_NATIVE_MAIN_VINT_EX_SLOT, SCD_NSVC_M_VINT_RET);
  case SCD_NSVC_M_VINT_RET:
    if (restore_regs(x, 2U, 2U) != 0) return 1;
    return rte(x);
  case SCD_NSVC_M_RTS: return rts(x);
  case SCD_NSVC_M_RTE: return rte(x);
  case SCD_NSVC_M_UNEXPECTED: return unexpected(x, 0U);
  default: break;
  }
  if (service >= SCD_NSVC_M_SLOT_FAULT0 && service < SCD_NSVC_M_FIXED_END)
    return unexpected(x, SCD_NATIVE_MAIN_SLOT_PAGE + 6U * (service - SCD_NSVC_M_SLOT_FAULT0));
  if (service >= SCD_NSVC_M_LIB0 && service < SCD_NSVC_M_LIB_END) {
    if (x->pc == SCD_NATIVE_MAIN_SEGA_LOGO) return rts(x); /* the disc's security block: no Sega material is shown (unsupported, returns) */
    return fault(x, SCD_NATIVE_FAULT_UNIMPLEMENTED, x->pc, 0U, 0U);
  }
  return scd_fail(x->m, x->cpu, SCD_STOP_INTERNAL, x->pc, service);
}

/* ---- sub ----------------------------------------------------------------------------------------------------------------- */

enum {
  SCD_NSB_START = 0, SCD_NSB_READ0, SCD_NSB_HEADER, SCD_NSB_READ_REST, SCD_NSB_COPY_SP, SCD_NSB_CHECK_SP, SCD_NSB_REPORT, SCD_NSB_ACK,
  SCD_NSB_ACK_CLEAR, SCD_NSB_INSTALL, SCD_NSB_DONE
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

static int cdd_command(ScdNativeCtx *x, uint32_t command, uint32_t lba, int with_position) {
  uint8_t tx[10] = {0};
  uint32_t i, sum = 0U;
  tx[0] = (uint8_t)command;
  if (with_position) {
    const uint32_t msf = lba + 150U, mm = msf / 4500U, ss = (msf / 75U) % 60U, ff = msf % 75U;
    tx[2] = (uint8_t)(mm / 10U);
    tx[3] = (uint8_t)(mm % 10U);
    tx[4] = (uint8_t)(ss / 10U);
    tx[5] = (uint8_t)(ss % 10U);
    tx[6] = (uint8_t)(ff / 10U);
    tx[7] = (uint8_t)(ff % 10U);
  }
  for (i = 0; i < 9U; ++i) sum += tx[i];
  tx[9] = (uint8_t)(~sum & 0x0FU);
  for (i = 0; i < 8U; ++i)
    if (wr(x, 0xFF8042U + i, 1U, tx[i]) != 0) return 1;
  return wr(x, 0xFF804AU, 2U, ((uint32_t)tx[8] << 8) | tx[9]); /* the word write to $4A sends the command */
}

static uint32_t scd_bcd(uint32_t v) { return ((v / 10U) << 4) | (v % 10U); }

/* One step of the boot read: `count` Mode-1 user blocks from `lba` into sub-owned 2M Word RAM at `offset`, through the CDD (play) and the CDC
 * (decode, header match, DMA to Word RAM). Returns 0 with n->read_phase == DONE when complete, 0 with *result set on failure, 1 on a stop. */
static int scd_native_read_step(ScdNativeCtx *x, uint32_t *result, int *waited) {
  ScdNativeFirmware *n = &x->m->native;
  uint32_t v = 0U, h[4], pt = 0U, lo = 0U, hi = 0U, i;
  const uint64_t timeout = (uint64_t)SCD_NATIVE_READ_TIMEOUT_TICKS * SCD_CDD_TICK_TICKS;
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

static int scd_native_sub_fail_boot(ScdNativeCtx *x, uint32_t result) { return fault(x, SCD_NATIVE_FAULT_BOOT, 0U, 0U, result); }

static int scd_native_sub_reset(ScdNativeCtx *x) {
  ScdNativeFirmware *n = &x->m->native;
  ScdCpu *c = scd_nc(x);
  uint32_t v = 0U, i, result = 0U;
  int waited = 0;
  switch (n->sub_phase) {
  case SCD_NSB_START:
    c->sr = UINT16_C(0x2700);
    c->a[7] = SCD_NATIVE_SUB_STACK_TOP;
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
    if (v < 0x20U || v + 2U > n->sp_size || (v & 1U) != 0U) return scd_native_sub_fail_boot(x, SCD_NATIVE_BOOT_SP_INVALID);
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
  case SCD_NSB_ACK_CLEAR:
    if (rd(x, 0xFF8010U, 2U, &v) != 0) return 1;
    if (v != 0U) return wait(x);
    n->sub_phase = SCD_NSB_INSTALL;
    return done(x);
  case SCD_NSB_INSTALL: /* the SP's usercalls, then _USERCALL0 (user init) before level-2 processing is enabled */
    c->a[1] = SCD_NATIVE_SUB_SP_BASE;
    c->a[0] = SCD_NATIVE_SUB_SP_BASE + n->sp_start;
    if (scd_native_setjmptbl(x) != 0) return 1;
    c->sr = UINT16_C(0x2000);
    n->sub_phase = SCD_NSB_DONE;
    return call(x, SCD_NATIVE_SUB_USERCALL0, SCD_NSVC_S_KERNEL_INIT_RET);
  default:
    return fault(x, SCD_NATIVE_FAULT_UNIMPLEMENTED, x->pc, 0U, 0U);
  }
}

/* The kernel calls _USERCALL1 (D0.W = _USERMODE) once per level-2 processing. */
static int scd_native_kernel_call_main(ScdNativeCtx *x) {
  ScdCpu *c = scd_nc(x);
  uint32_t mode = 0U;
  if (wr(x, SCD_NATIVE_SUB_INT2FLAG, 2U, 0U) != 0 || rd(x, SCD_NATIVE_SUB_USERMODE, 2U, &mode) != 0) return 1;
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
    if (rd(x, SCD_NATIVE_SUB_INT2FLAG, 2U, &v) != 0) return 1;
    if (v == 0U) {
      c->sr = UINT16_C(0x2000);
      return sleep_on(x, SCD_NSVC_S_KERNEL_LOOP);
    }
    return scd_native_kernel_call_main(x);
  case SCD_NSVC_S_SETJMPTBL:
    if (scd_native_setjmptbl(x) != 0) return 1;
    return rts(x);
  case SCD_NSVC_S_WAITVSYNC: /* the level-2 count at the call, kept on the guest stack while waiting */
    if (rd(x, SCD_NATIVE_SUB_INT2FLAG, 2U, &v) != 0 || wr(x, c->a[7] - 2U, 2U, v) != 0) return 1;
    c->a[7] -= 2U;
    c->pc = scd_native_entry_of(SCD_NSVC_S_WAITVSYNC_WAIT);
    return done(x);
  case SCD_NSVC_S_WAITVSYNC_WAIT:
    if (rd(x, c->a[7], 2U, &w) != 0 || rd(x, SCD_NATIVE_SUB_INT2FLAG, 2U, &v) != 0) return 1;
    if (v == w) return sleep_on(x, SCD_NSVC_S_WAITVSYNC_WAIT);
    c->a[7] += 2U;
    return rts(x);
  case SCD_NSVC_S_CDBIOS:
  case SCD_NSVC_S_CDBOOT:
  case SCD_NSVC_S_BURAM: { /* slice 1: no selector is implemented - every call is the typed firmware fault, never a silent success */
    const uint32_t selector = c->d[0] & 0xFFFFU;
    const uint32_t entry = service == SCD_NSVC_S_CDBIOS ? SCD_NATIVE_SUB_CDBIOS : service == SCD_NSVC_S_CDBOOT ? SCD_NATIVE_SUB_CDBOOT : SCD_NATIVE_SUB_BURAM;
    return fault(x, scd_native_selector_documented(service, selector) ? SCD_NATIVE_FAULT_UNIMPLEMENTED : SCD_NATIVE_FAULT_UNKNOWN_SELECTOR, entry, selector, 0U);
  }
  case SCD_NSVC_S_USERCALL_DEFAULT: return rts(x);
  case SCD_NSVC_S_USERCALL3_ABSENT: return fault(x, SCD_NATIVE_FAULT_UNIMPLEMENTED, SCD_NATIVE_SUB_USERCALL3, 0U, 0U);
  case SCD_NSVC_S_LEVEL2: /* system processing (_INT2FLAG), then the user's level-2 routine; D0-D7/A0-A6 preserved around it */
    if (save_regs(x, 8U, 7U) != 0) return 1;
    if (rd(x, SCD_NATIVE_SUB_INT2FLAG, 2U, &v) != 0 || wr(x, SCD_NATIVE_SUB_INT2FLAG, 2U, (v + 1U) & 0xFFFFU) != 0) return 1;
    return call(x, SCD_NATIVE_SUB_USERCALL2, SCD_NSVC_S_LEVEL2_RET);
  case SCD_NSVC_S_LEVEL2_RET:
    if (restore_regs(x, 8U, 7U) != 0) return 1;
    return rte(x);
  case SCD_NSVC_S_LEVEL4: /* slice 1: the drive process is not run (IEN4 stays off); a level 4 that reaches here returns */
  case SCD_NSVC_S_LEVEL5: /* slice 1: likewise the CDC process (IEN5 stays off) */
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
  x.m = m;
  x.cpu = cpu;
  x.pc = m->cpu[cpu].pc & UINT32_C(0x00FFFFFF);
  x.accesses = 0U;
  m->cpu[cpu].prefetch = x.pc + SCD_NATIVE_MARKER_BYTES;
  return cpu == SCD_MAIN ? scd_native_main_step(&x, service) : scd_native_sub_step(&x, service);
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
  m->native.sub_phase = SCD_NSB_START;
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
