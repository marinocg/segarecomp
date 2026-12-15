/* SEG-154 (ADR 0365): sub kernel internals shared by its C units. */
#ifndef FW_SUB_H
#define FW_SUB_H

#include <stdint.h>

/* Guest time: the stopwatch counts 384-sub-cycle units (30.72 us); one drive tick (1/75 s) is about 434 units. */
#define FW_UNITS_PER_TICK 434U

typedef struct {
  uint16_t last;
  uint32_t total;
} FwClock;

void fw_clock_start(FwClock *c);
uint32_t fw_clock_units(FwClock *c);

uint8_t fw_cdc_read(uint8_t reg);
void fw_cdc_write(uint8_t reg, uint8_t value);
void fw_cdd_command(const uint8_t tx[10]);
void fw_cdd_play_lba(uint8_t command, uint32_t lba);

/* Reads `count` Mode-1 user blocks from `lba` into 2M Word RAM at `word_ram_offset` (sub must own Word RAM) by CDC DMA. 0 = ok, else a FW_BOOT_* code. */
uint16_t fw_cd_read_to_word_ram(uint32_t lba, uint32_t count, uint32_t word_ram_offset);

uint16_t fw_sub_boot(void);
void fw_sub_fault(uint16_t cls, uint32_t entry, uint16_t selector, uint32_t detail);

/* Fault record (sub system work area). */
typedef struct {
  uint16_t magic;     /* 'FW' */
  uint16_t cls;
  uint32_t entry;
  uint16_t selector;
  uint16_t pad;
  uint32_t detail;
} FwFaultRecord;

extern volatile FwFaultRecord fw_sub_fault_record;

#endif
