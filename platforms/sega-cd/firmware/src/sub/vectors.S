| SEG-154-T002 (ADR 0365): the native sub kernel's exception vectors, documented ABI page and kernel control flow. Independently authored.
| Every vector routes through a writable 6-byte JMP slot of the documented jump table ($5F0A-$5FFF), as the BIOS manual describes; a game that
| redirects a slot redirects a guest JMP, executed under the ordinary generated-native authority checks.
#include "fw_abi.h"

        .macro  slot target
        jmp     \target
        .endm

        .section .vectors,"ax"
        .long   SUB_STACK_TOP, fw_sub_reset
        .long   SUB_ADRERR, SUB_ADRERR                                   | bus error, address error
        .long   SUB_ADRERR+6, SUB_ADRERR+12, SUB_ADRERR+18, SUB_ADRERR+24 | illegal, zero divide, CHK, TRAPV
        .long   SUB_ADRERR+30, SUB_ADRERR+36, SUB_ADRERR+42, SUB_ADRERR+48 | privilege, trace, line A, line F
        .rept   12
        .long   fw_sub_unexpected                                         | vectors 12-23 (reserved, uninitialized)
        .endr
        .long   fw_sub_spurious                                           | 24 spurious
        .long   SUB_LEVEL1, SUB_LEVEL1+6, SUB_LEVEL1+12, SUB_LEVEL1+18, SUB_LEVEL1+24, SUB_LEVEL1+30, SUB_LEVEL1+36
        .long   SUB_TRAP00, SUB_TRAP00+6, SUB_TRAP00+12, SUB_TRAP00+18, SUB_TRAP00+24, SUB_TRAP00+30, SUB_TRAP00+36, SUB_TRAP00+42
        .long   SUB_TRAP00+48, SUB_TRAP00+54, SUB_TRAP00+60, SUB_TRAP00+66, SUB_TRAP00+72, SUB_TRAP00+78, SUB_TRAP00+84, SUB_TRAP00+90
        .rept   16
        .long   fw_sub_unexpected                                         | 48-63
        .endr
        .ascii  "SEGARECOMP SCD SUB KERNEL       "                        | $100: kernel identification (project-owned, not a Sega ID)

        .section .text.entry,"ax"
        .globl  fw_sub_reset
fw_sub_reset:
        move.w  #0x2700,sr
        lea     SUB_STACK_TOP,sp
        lea     fw_sub_bss_start,a0                                       | zero the kernel variables
1:      cmpa.l  #fw_sub_bss_end,a0
        bcc   2f
        clr.w   (a0)+
        bra   1b
2:      jsr     fw_sub_boot
        andi.l  #0xFFFF,d0
        move.b  #0x01,0xFF8003                                            | RET: 2M Word RAM back to main (the IP area is there)
        move.w  d0,0xFF8020                                               | COMSTAT0 = boot result
1:      cmpi.w  #0xA5A5,0xFF8010                                          | wait for main's acknowledgement (COMCMD0)
        bne   1b
        clr.w   0xFF8020
1:      tst.w   0xFF8010
        bne   1b
        cmpi.w  #FW_BOOT_OK,d0
        beq   3f
        move.l  d0,-(sp)
        clr.l   -(sp)
        pea     0x0000.w
        move.l  #FW_FAULT_BOOT,-(sp)
        jsr     fw_sub_fault                                              | never returns
3:      lea     SUB_SP_BASE,a1                                            | install the SP's usercalls
        move.l  0x18(a1),a0
        adda.l  a1,a0
        jsr     SUB_SETJMPTBL
        jsr     fw_cd_init                                                | HOCK, IEN4, the initial TOC read (queued)
        move.w  #0x2000,sr                                                | the drive process runs from here on
        movem.l d0-d7/a0-a6,-(sp)
        jsr     SUB_USERCALL0                                             | user init, before level-2 processing is enabled
        movem.l (sp)+,d0-d7/a0-a6
        bset    #2,0xFF8033                                               | IEN2
        move.w  #0x2000,sr
fw_sub_main_loop:
        clr.w   SUB_INT2FLAG
        movem.l d0-d7/a0-a6,-(sp)
        move.w  SUB_USERMODE,d0
        jsr     SUB_USERCALL1                                             | user main
        movem.l (sp)+,d0-d7/a0-a6
1:      tst.w   SUB_INT2FLAG                                              | wait for the next level-2 processing
        beq   1b
        bra   fw_sub_main_loop

| _SETJMPTBL: A1 = module header, A0 = its jump-offset table (words relative to A0, zero-terminated). Installs up to four usercalls; an absent
| entry keeps its slot. Breaks A2 (documented).
        .text
fw_setjmptbl:
        movem.l d0-d2/a0,-(sp)
        lea     SUB_USERCALL0+2,a2
        move.l  a0,d1                                                     | the table base: every offset is relative to it
        moveq   #3,d0
1:      move.w  (a0)+,d2
        beq     2f
        ext.l   d2
        add.l   d1,d2
        move.l  d2,(a2)
        addq.l  #6,a2
        dbra    d0,1b
2:      movem.l (sp)+,d0-d2/a0
        rts

| _WAITVSYNC: waits for the next level-2 (main V-INT) processing.
fw_waitvsync:
        move.w  d0,-(sp)
        move.w  SUB_INT2FLAG,d0
1:      cmp.w   SUB_INT2FLAG,d0
        beq   1b
        move.w  (sp)+,d0
        rts

| Level 2 (main's IFL2): system processing, then the user's level-2 routine.
fw_sub_level2:
        movem.l d0-d7/a0-a6,-(sp)
        addq.w  #1,SUB_INT2FLAG
        jsr     SUB_USERCALL2
        movem.l (sp)+,d0-d7/a0-a6
        rte

fw_sub_rte:
        rte
fw_sub_spurious:
        rte
fw_usercall_default:
        rts

| _CDBIOS: D0.W selects; D0-D1/A0-A1 are the documented inputs/outputs/clobbers; every other register is preserved; the carry is the result.
fw_cdbios_entry:
        movem.l d2-d7/a2-a6,-(sp)
        movem.l d0-d1/a0-a1,-(sp)                                         | FwRegs on the stack
        move.l  sp,-(sp)
        jsr     fw_cdbios                                                 | returns the CCR (bit 0 = carry)
        addq.l  #4,sp
        move.w  d0,-(sp)
        movem.l 2(sp),d0-d1/a0-a1
        move.w  (sp)+,ccr
        lea     16(sp),sp
        movem.l (sp)+,d2-d7/a2-a6
        rts

| Levels 4 (drive) and 5 (CDC): the kernel's CD processes.
fw_sub_level4:
        movem.l d0-d1/a0-a1,-(sp)
        jsr     fw_cd_level4
        movem.l (sp)+,d0-d1/a0-a1
        rte
fw_sub_level5:
        movem.l d0-d1/a0-a1,-(sp)
        jsr     fw_cd_level5
        movem.l (sp)+,d0-d1/a0-a1
        rte

| Unimplemented services and unexpected exceptions: a fault record, then the fault halt (the runtime reports it).
fw_cdboot_entry:
        move.w  #0x5F1C,d1
        bra   fw_service_fault
fw_buram_entry:
        move.w  #0x5F16,d1
fw_service_fault:
        moveq   #0,d2
        move.w  d0,d2
        clr.l   -(sp)                                                     | detail
        move.l  d2,-(sp)                                                  | selector
        andi.l  #0xFFFF,d1
        move.l  d1,-(sp)                                                  | entry
        move.l  #FW_FAULT_UNKNOWN_SELECTOR,-(sp)
        jsr     fw_sub_fault
fw_usercall3_absent:
        move.l  #SUB_USERCALL3,d1
        clr.l   -(sp)
        clr.l   -(sp)
        move.l  d1,-(sp)
        move.l  #FW_FAULT_UNIMPLEMENTED_ENTRY,-(sp)
        jsr     fw_sub_fault
fw_sub_unexpected:
        move.l  2(sp),d1                                                  | the stacked PC
        move.l  d1,-(sp)
        clr.l   -(sp)
        clr.l   -(sp)
        move.l  #FW_FAULT_UNEXPECTED_EXCEPTION,-(sp)
        jsr     fw_sub_fault

        .irp    n,0,1,2,3,4,5,6,7,8
fw_sub_exc_\n:
        move.l  #\n,d1
        bra   fw_sub_exception
        .endr
        .irp    n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
fw_sub_trap_\n:
        move.l  #(SUB_TRAP00+6*\n),d1
        bra   fw_sub_trap
        .endr
fw_sub_exception:
        mulu.w  #6,d1
        addi.l  #SUB_ADRERR,d1
fw_sub_trap:
        move.l  2(sp),-(sp)
        clr.l   -(sp)
        move.l  d1,-(sp)
        move.l  #FW_FAULT_UNEXPECTED_EXCEPTION,-(sp)
        jsr     fw_sub_fault

        .globl  fw_sub_fault_halt
fw_sub_fault_halt:
        stop    #0x2700
        bra   fw_sub_fault_halt

| The documented ABI page: status tables at $5E80, then the jump table. Every slot is JMP abs.L (6 bytes); targets are what a game may rewrite.
        .section .abi,"awx"
        .space  0x5F0A-SUB_CDSTAT                                         | _CDSTAT, _BOOTSTAT, _INT2FLAG, _USERMODE and reserved words: zero
        slot    fw_setjmptbl                                              | $5F0A _SETJMPTBL
        slot    fw_waitvsync                                              | $5F10 _WAITVSYNC
        slot    fw_buram_entry                                            | $5F16 _BURAM
        slot    fw_cdboot_entry                                           | $5F1C _CDBOOT
        slot    fw_cdbios_entry                                           | $5F22 _CDBIOS
        slot    fw_usercall_default                                       | $5F28 _USERCALL0
        slot    fw_usercall_default                                       | $5F2E _USERCALL1
        slot    fw_usercall_default                                       | $5F34 _USERCALL2
        slot    fw_usercall3_absent                                       | $5F3A _USERCALL3
        .irp    n,0,1,2,3,4,5,6,7,8
        slot    fw_sub_exc_\n                                             | $5F40.. _ADRERR .. _NOCOD1
        .endr
        slot    fw_sub_rte                                                | $5F76 _LEVEL1 (graphics)
        slot    fw_sub_level2                                             | $5F7C _LEVEL2
        slot    fw_sub_rte                                                | $5F82 _LEVEL3 (timer)
        slot    fw_sub_level4                                             | $5F88 _LEVEL4 (CDD)
        slot    fw_sub_level5                                             | $5F8E _LEVEL5 (CDC)
        slot    fw_sub_rte                                                | $5F94 _LEVEL6 (subcode)
        slot    fw_sub_rte                                                | $5F9A _LEVEL7
        .irp    n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
        slot    fw_sub_trap_\n                                            | $5FA0.. _TRAP00 .. _TRAP15
        .endr
