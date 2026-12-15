/* SEG-154-T002 (ADR 0365): the native sub kernel's disc bootstrap. Independently authored from the machine contract (CDD/CDC/Word RAM,
 * sections 6-8) and the documented boot-header layout (inventory `boot_header`). It drives the existing devices through their registers only.
 *
 * Placement (the native firmware's verified boot contract): the main bootstrap gives the sub 2M Word RAM; the kernel reads track-1 blocks 0..N
 * (enough for the IP area $200-$81FF and the SP descriptor's extent) into Word RAM offset 0 by CDC DMA, copies the SP to PRG RAM $6000, returns Word
 * RAM to main and reports the result in COMSTAT0. Main copies the IP area ($8000 bytes from Word RAM offset $200) to $FF0000. */
#include "fw_abi.h"
#include "fw_hw.h"
#include "fw_sub.h"

#define WORD_RAM_SUB 0x080000UL
#define IP_AREA_END 0x8200UL          /* the IP area main copies: [$200, $8200) */
#define BLOCK 2048UL
#define READ_TIMEOUT_TICKS 600U       /* 8 s of guest time for one block, seek latency included */
#define SP_MAX (0x80000UL - SUB_SP_BASE)

volatile FwFaultRecord fw_sub_fault_record;

void fw_sub_fault(uint16_t cls, uint32_t entry, uint16_t selector, uint32_t detail) {
  fw_sub_fault_record.cls = cls;
  fw_sub_fault_record.entry = entry;
  fw_sub_fault_record.selector = selector;
  fw_sub_fault_record.detail = detail;
  fw_sub_fault_record.magic = 0x4657U;
  __asm__ volatile("jmp fw_sub_fault_halt");
  for (;;) {
  }
}

void fw_clock_start(FwClock *c) {
  c->last = (uint16_t)(GA_S_STOPWATCH & 0x0FFFU);
  c->total = 0;
}

uint32_t fw_clock_units(FwClock *c) {
  const uint16_t now = (uint16_t)(GA_S_STOPWATCH & 0x0FFFU);
  c->total += (uint16_t)((now - c->last) & 0x0FFFU);
  c->last = now;
  return c->total;
}

/* The CDC register address (CDCRS0) is shared, auto-incrementing state: an address/data pair must not be split by the level-5 CDC process
 * (which leaves the address elsewhere), so every pair runs with levels up to 5 masked. Inside level 5 the mask is already 5. */
#define FW_MASK5(saved) __asm__ volatile("move.w %%sr,%0\n\tori.w #0x0500,%%sr" : "=d"(saved) : : "memory", "cc")
#define FW_RESTORE(saved) __asm__ volatile("move.w %0,%%sr" : : "d"(saved) : "memory", "cc")

uint8_t fw_cdc_read(uint8_t reg) {
  uint16_t sr;
  uint8_t v;
  FW_MASK5(sr);
  GA_S_CDCRS0 = reg;
  v = GA_S_CDCRS1;
  FW_RESTORE(sr);
  return v;
}

void fw_cdc_write(uint8_t reg, uint8_t value) {
  uint16_t sr;
  FW_MASK5(sr);
  GA_S_CDCRS0 = reg;
  GA_S_CDCRS1 = value;
  FW_RESTORE(sr);
}

void fw_cdd_command(const uint8_t tx[10]) {
  unsigned i;
  for (i = 0; i < 8U; ++i) GA_S_CDDCMD(i) = tx[i];
  GA_S_CDDCMD_SEND = (uint16_t)(((uint16_t)tx[8] << 8) | tx[9]);   /* the word write to $4A sends the command */
}

static uint8_t checksum(const uint8_t tx[10]) {
  unsigned i, s = 0;
  for (i = 0; i < 9U; ++i) s += tx[i];
  return (uint8_t)(~s & 0x0FU);
}

void fw_cdd_play_lba(uint8_t command, uint32_t lba) {
  uint8_t tx[10] = {0};
  const uint32_t msf = lba + 150U;
  const uint32_t mm = msf / (75U * 60U), ss = (msf / 75U) % 60U, ff = msf % 75U;
  tx[0] = command;
  tx[2] = (uint8_t)(mm / 10U);
  tx[3] = (uint8_t)(mm % 10U);
  tx[4] = (uint8_t)(ss / 10U);
  tx[5] = (uint8_t)(ss % 10U);
  tx[6] = (uint8_t)(ff / 10U);
  tx[7] = (uint8_t)(ff % 10U);
  tx[9] = checksum(tx);
  fw_cdd_command(tx);
}

static uint8_t bcd(uint32_t v) { return (uint8_t)(((v / 10U) << 4) | (v % 10U)); }

uint16_t fw_cd_read_to_word_ram(uint32_t lba, uint32_t count, uint32_t word_ram_offset) {
  uint32_t done = 0;
  uint16_t last_pt = 0xFFFFU;
  FwClock clock;
  fw_cdc_write(CDC_RESET, 0);
  fw_cdc_write(CDC_IFCTRL, 0x02);          /* DOUTEN; no /INT sources (the bootstrap polls) */
  fw_cdc_write(CDC_CTRL0, 0x84);           /* DECEN | WRRQ: decode every block into the buffer */
  fw_cdc_write(CDC_CTRL1, 0x00);
  fw_cdd_play_lba(3, lba);
  fw_clock_start(&clock);
  while (done < count) {
    const uint32_t want = lba + done;
    const uint32_t msf = want + 150U;
    uint8_t h0, h1, h2, h3;
    uint16_t pt;
    if (fw_clock_units(&clock) > READ_TIMEOUT_TICKS * FW_UNITS_PER_TICK) return FW_BOOT_READ_TIMEOUT;
    if ((fw_cdc_read(CDC_IFSTAT) & 0x20U) != 0U) continue;   /* DECI is active low */
    pt = (uint16_t)(fw_cdc_read(CDC_PTL) | ((uint16_t)fw_cdc_read(CDC_PTH) << 8));
    if (pt == last_pt) continue;
    last_pt = pt;
    h0 = fw_cdc_read(CDC_HEAD0);
    h1 = fw_cdc_read(CDC_HEAD0 + 1);
    h2 = fw_cdc_read(CDC_HEAD0 + 2);
    h3 = fw_cdc_read(CDC_HEAD0 + 3);
    (void)fw_cdc_read(CDC_STAT3);           /* releases DECI */
    if (h0 != bcd(msf / (75U * 60U)) || h1 != bcd((msf / 75U) % 60U) || h2 != bcd(msf % 75U) || h3 != 0x01U) continue;
    /* DMA the block's 2048 user bytes (after the 4 header bytes) to Word RAM. */
    GA_S_CDCMODE = CDC_DEST_WORD;
    GA_S_DMAADDR = (uint16_t)((word_ram_offset + done * BLOCK) >> 3);
    fw_cdc_write(CDC_DBCL, 0xFF);
    fw_cdc_write(CDC_DBCH, 0x07);
    fw_cdc_write(CDC_DACL, (uint8_t)((pt + 4U) & 0xFFU));
    fw_cdc_write(CDC_DACH, (uint8_t)(((pt + 4U) >> 8) & 0x3FU));
    fw_cdc_write(CDC_DTRG, 0);
    while ((GA_S_CDCMODE & 0x80U) == 0U) {
      if (fw_clock_units(&clock) > READ_TIMEOUT_TICKS * FW_UNITS_PER_TICK) return FW_BOOT_READ_TIMEOUT;
    }
    fw_cdc_write(CDC_DTACK, 0);
    ++done;
    fw_clock_start(&clock);
  }
  {
    uint8_t tx[10] = {6, 0, 0, 0, 0, 0, 0, 0, 0, 0};   /* pause the drive where it is */
    tx[9] = checksum(tx);
    fw_cdd_command(tx);
  }
  return 0;
}

static uint32_t be32(const volatile uint8_t *p) {
  return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static int prefix(const volatile uint8_t *p, const char *s) {
  for (; *s != 0; ++p, ++s)
    if (*p != (uint8_t)*s) return 0;
  return 1;
}

/* Returns a FW_BOOT_* code. On success the SP is at PRG RAM $6000 and Word RAM holds the read blocks from offset 0. */
uint16_t fw_sub_boot(void) {
  const volatile uint8_t *const disc = (const volatile uint8_t *)WORD_RAM_SUB;
  uint32_t sp_address, sp_size, end, blocks, i;
  uint16_t r;
  GA_S_CDDCTRL = 0x04;                          /* HOCK: talk to the drive */
  r = fw_cd_read_to_word_ram(0, 1, 0);
  if (r != 0) return r;
  if (!prefix(disc, "SEGADISCSYSTEM") && !prefix(disc, "SEGABOOTDISC")) return FW_BOOT_NOT_BOOTABLE;
  sp_address = be32(disc + 0x40);
  sp_size = be32(disc + 0x44);
  if (sp_size < 0x24U || sp_size > SP_MAX || sp_address > 0x00FFFFFFUL || sp_address + sp_size < sp_address) return FW_BOOT_BAD_HEADER;
  end = sp_address + sp_size;
  if (end < IP_AREA_END) end = IP_AREA_END;
  blocks = (end + BLOCK - 1U) / BLOCK;
  if (blocks * BLOCK > 0x40000UL) return FW_BOOT_BAD_HEADER;
  r = fw_cd_read_to_word_ram(1, blocks - 1U, BLOCK);
  if (r != 0) return r;
  for (i = 0; i < sp_size; ++i) ((volatile uint8_t *)SUB_SP_BASE)[i] = disc[sp_address + i];
  {
    const volatile uint8_t *const sp = (const volatile uint8_t *)SUB_SP_BASE;
    const uint32_t start = be32(sp + 0x18);
    if (start < 0x20U || start + 2U > sp_size || (start & 1U) != 0U) return FW_BOOT_SP_INVALID;
  }
  return FW_BOOT_OK;
}
