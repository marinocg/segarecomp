/* SEG-154-T002 (ADR 0365): the native main bootstrap. Independently authored from the machine contract (sections 3, 5, 6) and the documented
 * main jump table (inventory: $FFFD00 slots, every slot JMP abs.L). */
#include <stdint.h>

#include "fw_abi.h"
#include "fw_hw.h"

extern const uint8_t fw_sub_payload[], fw_sub_payload_end[];
extern void fw_main_reset(void), fw_main_vint(void), fw_main_rts(void), fw_main_rte(void), fw_main_fault_halt(void);
extern void fw_main_slot_0(void);

typedef struct {
  uint16_t magic, cls;
  uint32_t entry;
  uint16_t selector, pad;
  uint32_t detail;
} FwFaultRecord;

volatile FwFaultRecord fw_main_fault_record;

void fw_main_fault(uint16_t cls, uint32_t entry, uint16_t selector, uint32_t detail) {
  fw_main_fault_record.cls = cls;
  fw_main_fault_record.entry = entry;
  fw_main_fault_record.selector = selector;
  fw_main_fault_record.detail = detail;
  fw_main_fault_record.magic = 0x4657U;
  __asm__ volatile("jmp fw_main_fault_halt");
  for (;;) {
  }
}

static void set_slot(uint32_t slot, void (*target)(void)) {
  FW_REG16(slot) = 0x4EF9U;
  FW_REG32(slot + 2U) = (uint32_t)(uintptr_t)target;
}

static void init_slots(void) {
  uint32_t i;
  /* Every slot first names itself as an unexpected exception (a distinct fault stub per slot), then the defaults are installed. */
  for (i = 0; MAIN_RESET_SLOT + 6U * i < MAIN_SLOT_END; ++i) set_slot(MAIN_RESET_SLOT + 6U * i, (void (*)(void))((uintptr_t)fw_main_slot_0 + 10U * i));
  set_slot(MAIN_RESET_SLOT, fw_main_reset);
  set_slot(MAIN_LEVEL6_SLOT, fw_main_vint);
  set_slot(MAIN_LEVEL4_SLOT, fw_main_rte);
  set_slot(MAIN_LEVEL2_SLOT, fw_main_rte);
  set_slot(MAIN_VINT_EX_SLOT, fw_main_rts);
}

static const uint16_t vdp_defaults[] = {0x8004, 0x8124, 0x8230, 0x833C, 0x8407, 0x8560, 0x8600, 0x8700, 0x8800, 0x8900,
                                        0x8A00, 0x8B00, 0x8C81, 0x8D3C, 0x8E00, 0x8F02, 0x9001, 0x9100, 0x9200};

uint32_t fw_main_boot(void) {
  uint32_t i;
  for (i = 0; i < 0xF700U; i += 4U) FW_REG32(0xFF0000UL + i) = 0;   /* work RAM below the firmware variables */
  init_slots();
  /* Z80: left out of reset, running an idle program (DI; HALT) with its bus released, as a disc expects: a bus request is granted only to a
   * Z80 that is out of reset, and startup code requests the bus before it loads its sound driver. */
  FW_REG16(0xA11100UL) = 0x0100;                                       /* bus request */
  FW_REG16(0xA11200UL) = 0x0100;                                       /* out of reset */
  while ((FW_REG16(0xA11100UL) & 0x0100U) != 0U) {
  }
  FW_REG8(0xA00000UL) = 0xF3U;                                         /* DI */
  FW_REG8(0xA00001UL) = 0x76U;                                         /* HALT */
  FW_REG16(0xA11200UL) = 0x0000;                                       /* reset pulse: start at 0 */
  FW_REG16(0xA11200UL) = 0x0100;
  FW_REG16(0xA11100UL) = 0x0000;                                       /* bus released: the Z80 runs and halts */
  for (i = 0; i < sizeof vdp_defaults / sizeof vdp_defaults[0]; ++i) {
    VDP_CTRL = vdp_defaults[i];
    if (((vdp_defaults[i] >> 8) & 0x7FU) <= 18U) FW_REG16(MAIN_VDP_CACHE + 2U * ((vdp_defaults[i] >> 8) & 0x7FU)) = vdp_defaults[i];   /* the library's cache */
  }
  /* Sub: hold it in reset with the bus requested, place the kernel through the PRG-RAM window (bank 0), give it Word RAM, release it. */
  GA_M_RESET = 0x02;
  GA_M_WP = 0x00;
  GA_M_MEMMODE = 0x00;
  for (i = 0; i < (uint32_t)(fw_sub_payload_end - fw_sub_payload); i += 2U)
    FW_REG16(PRG_WINDOW + i) = (uint16_t)(((uint16_t)fw_sub_payload[i] << 8) | fw_sub_payload[i + 1U]);
  for (i = 0; i < 8U; ++i) GA_M_COMCMD(i) = 0;
  GA_M_FLAG_MAIN = 0;
  GA_M_MEMMODE = 0x02;                                                 /* DMNA: 2M Word RAM to the sub */
  GA_M_RESET = 0x01;                                                   /* SRES = 1, SBRQ = 0 */
  while (GA_M_COMSTAT(0) == 0U) {
  }
  {
    const uint16_t result = GA_M_COMSTAT(0);
    GA_M_COMCMD(0) = 0xA5A5U;
    while (GA_M_COMSTAT(0) != 0U) {
    }
    GA_M_COMCMD(0) = 0;
    if (result != FW_BOOT_OK) fw_main_fault(FW_FAULT_BOOT, 0, 0, result);
  }
  while ((GA_M_MEMMODE & 0x01U) == 0U) {                               /* RET: Word RAM back to main */
  }
  for (i = 0; i < 0x8000U; i += 4U) FW_REG32(MAIN_IP_BASE + i) = FW_REG32(0x200200UL + i);
  return MAIN_IP_BASE;
}
