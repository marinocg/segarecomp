/* SEG-062-T004: Word RAM ownership and views (contract section 6). Where the references disagree this follows Genesis Plus GX
 * (core/cd_hw/scd.c memory-mode handlers, core/mem68k.c $A12003), consulted only.
 *
 * Storage is always the 256 KiB 2M layout. In 1M mode bank b's byte offset o (0..$1FFFF) is the 2M byte offset 4 * (o / 2) +
 * 2 * b + (o & 1): the banks are the word interleave of the 2M space (V2: GPGX word_ram_switch, MAME segacd_1meg_mode_word_read),
 * so switching modes needs no copy. Ownership: in 2M mode RET = 1 maps Word RAM to main, RET = 0 to the sub; in 1M mode main sees
 * bank RET and the sub the other bank.
 *
 * The memory-mode register: DMNA and RET as the processors read them, plus GPGX's internal request latch `dmna_int` (scd.dmna):
 *   main, 2M, DMNA = 1   Word RAM goes to the sub at once (RET = 0, DMNA = 1, request latched); a sub waiting for it resumes and a
 *                        CDC DMA halted on main ownership continues
 *   main, 1M, DMNA = 1   only latches the request (a later 1M -> 2M switch hands 2M Word RAM to the sub)
 *   main, 1M, DMNA = 0   sets the DMNA bit (swap pending) until the sub next changes RET or MODE
 *   sub, RET/MODE change 1M: RET selects the banks, DMNA clears, RET = 1 drops the request; 1M -> 2M: RET is forced to 1 unless a
 *                        request is latched (then the sub keeps 2M Word RAM with DMNA = 1); 2M RET = 1: Word RAM returns to main
 *                        (a CDC DMA into 2M Word RAM halts), the request drops
 *   sub, no RET/MODE change   only PM1/PM0 are stored (they act on graphics and dot-image writes, which are not modelled) */
#include "scd_runtime.h"

static uint32_t scd_bank_offset(uint32_t bank, uint32_t offset) { return (offset >> 1) * 4U + bank * 2U + (offset & 1U); }
static uint32_t scd_main_bank(const ScdMachine *m) { return (m->ga.mode & SCD_MODE_RET) ? 1U : 0U; }

uint32_t scd_word_ram_main_bank_physical(const ScdMachine *m, uint32_t offset) { return scd_bank_offset(scd_main_bank(m), offset); }

static int scd_word_ram_main_mode_apply(ScdMachine *m, uint32_t value);
static int scd_word_ram_sub_mode_apply(ScdMachine *m, uint32_t value);

static void scd_word_ram_resume_sub(ScdMachine *m) {
  if (m->ga.sub_wait) {
    ScdCpu *sub = &m->cpu[SCD_SUB];
    m->ga.sub_wait = 0U;
    if (sub->next < m->now) sub->next = m->now;
    scd_log(m, 0x15U, sub->pc, 0U);
  }
}

int scd_word_ram_main_mode_write(ScdMachine *m, uint32_t value, uint32_t pc) {
  const uint8_t mode_before = m->ga.mode, bank_before = m->ga.prg_bank;
  int status;
  (void)pc;
  if (scd_cd_observe(m) != 0) return 1;
  m->ga.prg_bank = (uint8_t)((value >> 6) & 3U);
  status = scd_word_ram_main_mode_apply(m, value);
  /* SEG-063: which bytes a processor sees at an executable address changed (PRG bank, Word RAM owner): revalidate overlays. */
  if (m->ga.prg_bank != bank_before || ((m->ga.mode ^ mode_before) & (SCD_MODE_1M | SCD_MODE_RET))) scd_overlay_note_view_change(m);
  return status;
}

static int scd_word_ram_main_mode_apply(ScdMachine *m, uint32_t value) {
  if (m->ga.mode & SCD_MODE_1M) {
    if (value & 0x02U) m->ga.dmna_int = 1U; /* 1M: DMNA = 1 only latches the request */
    else m->ga.mode = (uint8_t)(m->ga.mode | SCD_MODE_DMNA); /* 1M: DMNA = 0 sets the DMNA bit */
    scd_log(m, 0x74U, value, m->ga.mode);
    return 0;
  }
  if (value & 0x02U) { /* 2M, DMNA = 1: Word RAM to the sub */
    m->ga.dmna_int = 1U;
    m->ga.mode = (uint8_t)((m->ga.mode & ~SCD_MODE_RET) | SCD_MODE_DMNA);
    scd_log(m, 0x70U, value, m->ga.mode);
    scd_word_ram_resume_sub(m);
    scd_cdc_dma_resume_2m(m);
  }
  return 0; /* 2M, DMNA = 0: no effect */
}

int scd_word_ram_sub_mode_write(ScdMachine *m, uint32_t value, uint32_t pc) {
  const uint8_t mode_before = m->ga.mode;
  int status;
  (void)pc;
  if (scd_cd_observe(m) != 0) return 1;
  status = scd_word_ram_sub_mode_apply(m, value);
  if ((m->ga.mode ^ mode_before) & (SCD_MODE_1M | SCD_MODE_RET)) {
    scd_overlay_note_view_change(m);
    if (m->main_dma_bank_until > m->now) { /* SEG-103: the bank the waiting transfer read changed owner while it waited (counted, not modelled) */
      ++m->wordram_mode_changes_in_dma;
      if (m->event_log != NULL) scd_event(m, "wordram_mode_in_dma", m->ga.mode);
    }
  }
  return status;
}

static int scd_word_ram_sub_mode_apply(ScdMachine *m, uint32_t value) {
  const uint32_t current = m->ga.mode;
  value &= 0x1FU;
  if ((value ^ current) & (SCD_MODE_1M | SCD_MODE_RET)) {
    if (value & SCD_MODE_1M) { /* 1M mode (from 2M, or a RET change in 1M): RET selects the banks, the swap completes at once */
      if (value & SCD_MODE_RET) m->ga.dmna_int = 0U;
      m->ga.mode = (uint8_t)(value & 0x1DU);
      scd_log(m, 0x71U, value, m->ga.mode);
      return 0;
    }
    if (current & SCD_MODE_1M) { /* 1M -> 2M */
      value |= ~(uint32_t)m->ga.dmna_int & 1U;
      if (!(value & SCD_MODE_RET)) { /* a latched request: the sub keeps 2M Word RAM */
        m->ga.mode = (uint8_t)((value | SCD_MODE_DMNA) & 0x1FU);
        scd_log(m, 0x72U, value, m->ga.mode);
        return 0;
      }
    }
    if (value & SCD_MODE_RET) { /* 2M, RET = 1: Word RAM returns to main */
      scd_cdc_dma_halt_2m(m);
      m->ga.dmna_int = 0U;
      m->ga.mode = (uint8_t)(value & 0x1DU);
      scd_log(m, 0x73U, value, m->ga.mode);
      return 0;
    }
  }
  m->ga.mode = (uint8_t)((m->ga.mode & ~0x1CU) | (value & 0x1CU)); /* PM1, PM0 (and an unchanged MODE) */
  return 0;
}

/* SEG-155-T001: the 1M-mode image views (contract section 6). Both are views of one 128 KiB bank; the offsets below are byte
 * offsets inside that bank, which scd_bank_offset maps into the 2M-layout storage. Source: Genesis Plus GX core/cd_hw/gfx.c
 * (cell_ram_*, dot_ram_*, gfx_init lut_offset / lut_prio), tag G: no second independent source has been consulted.
 *
 * Cell image (main, $220000-$23FFFF, the bank main owns): a 256 KiB window over the same bank. The index i = (address >> 2) & $7FFF
 * is split by region into a cell vertical line (bits 2-0, times $100), a cell column (times 4) and a cell row (times $800);
 * the regions are 64x32, 64x16, 64x8 and (twice) 64x4 cells of the bank. The low two address bits and bit 16 pass through. */
static uint32_t scd_cell_image_bank_byte(uint32_t address) {
  const uint32_t i = (address >> 2) & 0x7FFFU;
  uint32_t offset = (i & 7U) << 8;
  if (i < 0x4000U) offset |= (((i >> 8) & 0x3FU) << 2) | (((i >> 3) & 0x1FU) << 11);
  else if (i < 0x6000U) offset |= (((i >> 7) & 0x3FU) << 2) | (((i >> 3) & 0x0FU) << 11);
  else if (i < 0x7000U) offset |= ((((i >> 6) & 0x3FU) << 2) | (((i >> 3) & 0x07U) << 11)) | 0x8000U;
  else if (i < 0x7800U) offset |= ((((i >> 5) & 0x3FU) << 2) | (((i >> 3) & 0x03U) << 11)) | 0xC000U;
  else offset |= ((((i >> 5) & 0x3FU) << 2) | (((i >> 3) & 0x03U) << 11)) | 0xE000U;
  return offset | (address & 0x10003U);
}

/* Dot image priority (PM1 PM0 of the memory-mode register, applied per 4-bit pixel): 0 normal, 1 underwrite (a non-zero
 * stored pixel is kept), 2 overwrite (a zero new pixel keeps the stored one), 3 invalid (the stored byte is kept). */
static uint8_t scd_dot_priority(uint32_t pm, uint8_t prev, uint8_t next) {
  switch (pm & 3U) {
    case 1U: return (uint8_t)((((prev & 0x0FU) != 0U) ? (prev & 0x0FU) : (next & 0x0FU)) | (((prev & 0xF0U) != 0U) ? (prev & 0xF0U) : (next & 0xF0U)));
    case 2U: return (uint8_t)((((next & 0x0FU) != 0U) ? (next & 0x0FU) : (prev & 0x0FU)) | (((next & 0xF0U) != 0U) ? (next & 0xF0U) : (prev & 0xF0U)));
    case 3U: return prev;
    default: return next;
  }
}

/* `address` is the main view folded to $200000-$23FFFF or the sub view folded to $080000-$0DFFFF. */
int scd_word_ram_access(ScdMachine *m, uint32_t cpu, uint32_t address, uint32_t width, int is_write, uint32_t *value, uint32_t pc) {
  uint32_t offset;
  if (scd_cd_observe(m) != 0) return 1; /* an in-flight CDC DMA is brought up to this instruction first */
  if (cpu == SCD_MAIN) {
    if (!(m->ga.mode & SCD_MODE_1M)) {
      if (!(m->ga.mode & SCD_MODE_RET)) { /* 2M owned by the sub: unmapped for main (GPGX m68k_read_bus / m68k_unused_w) */
        if (!is_write) return scd_fail(m, cpu, SCD_STOP_OPEN_BUS_READ, pc, address);
        ++m->ignored_writes;
        scd_log(m, 0x51U, address, *value);
        return 0;
      }
      offset = address - UINT32_C(0x00200000);
    } else {
      if (address >= UINT32_C(0x00220000)) { /* the cell image of the bank main owns (SEG-155-T001) */
        offset = scd_bank_offset(scd_main_bank(m), scd_cell_image_bank_byte(address - UINT32_C(0x00220000)));
        if (width != 1U) offset &= ~UINT32_C(1);
      } else {
        offset = scd_bank_offset(scd_main_bank(m), address - UINT32_C(0x00200000));
      }
    }
  } else if (address < UINT32_C(0x000C0000)) {
    if (m->ga.mode & SCD_MODE_1M) { /* the dot image of the bank the sub owns (SEG-155-T001): one byte of the bank holds two pixels */
      const uint32_t index = (address - UINT32_C(0x00080000)) >> 1;
      const uint32_t phys = scd_bank_offset(scd_main_bank(m) ^ 1U, index & 0x1FFFFU);
      if (!is_write) {
        const uint32_t byte = m->word_ram[phys];
        *value = width == 1U ? ((address & 1U) ? (byte & 0x0FU) : (byte >> 4)) : ((byte & 0x0FU) | ((byte << 4) & 0xF00U));
      } else {
        const uint8_t prev = m->word_ram[phys];
        uint8_t next;
        if (width == 1U) next = (address & 1U) ? (uint8_t)((prev & 0xF0U) | (*value & 0x0FU)) : (uint8_t)((prev & 0x0FU) | ((*value & 0x0FU) << 4));
        else next = (uint8_t)((*value & 0x0FU) | ((*value >> 4) & 0xF0U));
        m->word_ram[phys] = scd_dot_priority((m->ga.mode >> 3) & 3U, prev, next);
        SCD_OVERLAY_NOTE_WRITE(m, SCD_MEMORY_WORD, phys, 1U);
      }
      return 0;
    }
    if (m->ga.mode & SCD_MODE_RET) { /* 2M owned by main: DTACK is withheld, the sub waits (scheduler) */
      m->sub_wait_request = 1U;
      scd_log(m, 0x52U, address, (uint32_t)is_write);
      return 1;
    }
    offset = address - UINT32_C(0x00080000);
  } else {
    if (!(m->ga.mode & SCD_MODE_1M)) { /* $0C0000-$0DFFFF is unused in 2M mode */
      if (!is_write) return scd_fail(m, cpu, SCD_STOP_OPEN_BUS_READ, pc, address);
      ++m->ignored_writes;
      scd_log(m, 0x51U, address, *value);
      return 0;
    }
    offset = scd_bank_offset(scd_main_bank(m) ^ 1U, address - UINT32_C(0x000C0000));
  }
  if (is_write) {
    if (width == 1U) {
      m->word_ram[offset] = (uint8_t)*value;
    } else {
      m->word_ram[offset] = (uint8_t)(*value >> 8);
      m->word_ram[offset + 1U] = (uint8_t)*value;
    }
    SCD_OVERLAY_NOTE_WRITE(m, SCD_MEMORY_WORD, offset, width);
  } else {
    *value = width == 1U ? m->word_ram[offset] : (uint32_t)((m->word_ram[offset] << 8) | m->word_ram[offset + 1U]);
  }
  return 0;
}
