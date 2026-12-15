/* SEG-154 (ADR 0365): guest-visible firmware ABI addresses, from platforms/sega-cd/firmware/abi/inventory.json (public documentation). Usable
 * from C and from preprocessed assembler (.S). */
#ifndef FW_ABI_H
#define FW_ABI_H

/* Sub CPU (PRG RAM). */
#define SUB_CDSTAT 0x5E80        /* 32-byte CD status table (CDBSTAT returns its address) */
#define SUB_BOOTSTAT 0x5EA0
#define SUB_INT2FLAG 0x5EA4
#define SUB_USERMODE 0x5EA6
#define SUB_SETJMPTBL 0x5F0A
#define SUB_WAITVSYNC 0x5F10
#define SUB_BURAM 0x5F16
#define SUB_CDBOOT 0x5F1C
#define SUB_CDBIOS 0x5F22
#define SUB_USERCALL0 0x5F28
#define SUB_USERCALL1 0x5F2E
#define SUB_USERCALL2 0x5F34
#define SUB_USERCALL3 0x5F3A
#define SUB_ADRERR 0x5F40        /* then _CODERR, _DEVERR, _CHKERR, _TRPERR, _SPVERR, _TRACE, _NOCOD0, _NOCOD1 every 6 bytes */
#define SUB_LEVEL1 0x5F76        /* _LEVEL1.._LEVEL7 every 6 bytes */
#define SUB_TRAP00 0x5FA0        /* _TRAP00.._TRAP15 every 6 bytes */
#define SUB_SP_BASE 0x6000
#define SUB_STACK_TOP 0x5E80

/* Main CPU (work RAM jump table, Technical Bulletins chain: every slot 6 bytes from $FFFD00). */
#define MAIN_RESET_SLOT 0xFFFD00
#define MAIN_LEVEL6_SLOT 0xFFFD06
#define MAIN_LEVEL4_SLOT 0xFFFD0C
#define MAIN_LEVEL2_SLOT 0xFFFD12
#define MAIN_TRAP00_SLOT 0xFFFD18
#define MAIN_ONKERR_SLOT 0xFFFD78 /* then _madrerr, _mcoderr, _mdiverr, _mtrperr, _mnocod0, _mnocod1, _mspverr, _mtrace, _vint_ex */
#define MAIN_VINT_EX_SLOT 0xFFFDAE
#define MAIN_SLOT_END 0xFFFDB4
#define MAIN_STACK_TOP 0xFFFD00
#define MAIN_IP_BASE 0xFF0000
#define MAIN_VDP_CACHE 0xFFFDB4UL /* one word per VDP register 0-18 (the last $8rvv written) */
#define MAIN_ROM_LIBRARY 0x000280 /* the boot-ROM library: 4-byte entries $280-$3A0 */
#define MAIN_ROM_LIBRARY_END 0x0003A4
#define MAIN_ROM_SEGA_LOGO 0x000364 /* called by the disc's own security block */

/* Firmware-private communication protocol between the native main bootstrap and the native sub kernel (not a guest ABI). */
#define FW_BOOT_OK 0x0001
#define FW_BOOT_NO_DISC 0x8001
#define FW_BOOT_READ_TIMEOUT 0x8002
#define FW_BOOT_NOT_BOOTABLE 0x8003
#define FW_BOOT_BAD_HEADER 0x8004
#define FW_BOOT_SP_INVALID 0x8005

/* Firmware fault classes (written to the fault record before the fault halt). */
#define FW_FAULT_UNIMPLEMENTED_ENTRY 1
#define FW_FAULT_UNKNOWN_SELECTOR 2
#define FW_FAULT_INVALID_REQUEST 3
#define FW_FAULT_UNEXPECTED_EXCEPTION 4
#define FW_FAULT_BOOT 5

#endif
