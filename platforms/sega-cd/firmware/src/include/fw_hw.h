/* SEG-154 (ADR 0365): Sega CD hardware registers the native firmware drives. Addresses and bit meanings are those of the machine contract
 * (docs/architecture/sega-cd-machine-contract.md sections 3-8, 16, 17), i.e. public hardware documentation; nothing here comes from a BIOS. */
#ifndef FW_HW_H
#define FW_HW_H

#include <stdint.h>

#define FW_REG8(a) (*(volatile uint8_t *)(uintptr_t)(a))
#define FW_REG16(a) (*(volatile uint16_t *)(uintptr_t)(a))
#define FW_REG32(a) (*(volatile uint32_t *)(uintptr_t)(a))

/* Main side Gate Array ($A12000). */
#define GA_M_BASE 0xA12000UL
#define GA_M_IFL2 FW_REG8(0xA12000UL)        /* bit 0 raises sub level 2 (when IEN2); bit 7 reads IEN2 */
#define GA_M_RESET FW_REG8(0xA12001UL)       /* bit 1 SBRQ, bit 0 SRES */
#define GA_M_WP FW_REG8(0xA12002UL)
#define GA_M_MEMMODE FW_REG8(0xA12003UL)     /* bits 7-6 PRG bank, bit 2 MODE, bit 1 DMNA, bit 0 RET */
#define GA_M_CDCMODE FW_REG16(0xA12004UL)
#define GA_M_HINT FW_REG16(0xA12006UL)
#define GA_M_HOSTDATA FW_REG16(0xA12008UL)
#define GA_M_FLAG_MAIN FW_REG8(0xA1200EUL)
#define GA_M_FLAG_SUB FW_REG8(0xA1200FUL)
#define GA_M_COMCMD(n) FW_REG16(0xA12010UL + 2UL * (n))
#define GA_M_COMSTAT(n) FW_REG16(0xA12020UL + 2UL * (n))
#define PRG_WINDOW 0x020000UL

/* Sub side Gate Array ($FF8000). */
#define GA_S_LED FW_REG8(0xFF8000UL)
#define GA_S_RESET FW_REG8(0xFF8001UL)
#define GA_S_MEMMODE FW_REG8(0xFF8003UL)
#define GA_S_CDCMODE FW_REG8(0xFF8004UL)     /* EDT 7, DSR 6, DD 2-0 */
#define GA_S_CDCRS0 FW_REG8(0xFF8005UL)      /* CDC register address */
#define GA_S_CDCRS1 FW_REG8(0xFF8007UL)      /* CDC register data */
#define GA_S_HOSTDATA FW_REG16(0xFF8008UL)
#define GA_S_DMAADDR FW_REG16(0xFF800AUL)
#define GA_S_STOPWATCH FW_REG16(0xFF800CUL)
#define GA_S_FLAG_MAIN FW_REG8(0xFF800EUL)
#define GA_S_FLAG_SUB FW_REG8(0xFF800FUL)
#define GA_S_COMCMD(n) FW_REG16(0xFF8010UL + 2UL * (n))
#define GA_S_COMSTAT(n) FW_REG16(0xFF8020UL + 2UL * (n))
#define GA_S_TIMER FW_REG8(0xFF8031UL)
#define GA_S_IMASK FW_REG8(0xFF8033UL)       /* IEN1..IEN6 = bits 1..6 */
#define GA_S_FADER FW_REG16(0xFF8034UL)
#define GA_S_CDDCTRL FW_REG8(0xFF8037UL)     /* HOCK = bit 2 */
#define GA_S_CDDSTAT(n) FW_REG8(0xFF8038UL + (n))
#define GA_S_CDDCMD(n) FW_REG8(0xFF8042UL + (n))
#define GA_S_CDDCMD_SEND FW_REG16(0xFF804AUL)
#define BACKUP_RAM_BASE 0xFE0001UL           /* 8 KiB on the odd byte lane */

/* CDC (LC8951) register numbers. */
enum {
  CDC_IFSTAT = 1, CDC_IFCTRL = 1, CDC_DBCL = 2, CDC_DBCH = 3, CDC_DACL = 4, CDC_DACH = 5, CDC_DTRG = 6, CDC_DTACK = 7,
  CDC_HEAD0 = 4, CDC_PTL = 8, CDC_PTH = 9, CDC_WAL = 10, CDC_CTRL0 = 10, CDC_CTRL1 = 11, CDC_STAT0 = 12, CDC_STAT3 = 15, CDC_RESET = 15
};

/* CDC destinations (DD). */
enum { CDC_DEST_MAIN = 2, CDC_DEST_SUB = 3, CDC_DEST_PCM = 4, CDC_DEST_PRG = 5, CDC_DEST_WORD = 7 };

/* VDP. */
#define VDP_DATA FW_REG16(0xC00000UL)
#define VDP_CTRL FW_REG16(0xC00004UL)
#define VDP_CTRL32 FW_REG32(0xC00004UL)

#endif
