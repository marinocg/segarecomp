| SEG-154-T002 (ADR 0365): the native main firmware: vectors, identification header, the boot-ROM library entry table ($280-$3A0, 4-byte entries,
| inventory `rom_routine` items), reset entry, default handlers and the fault halt. Independently authored.
#include "fw_abi.h"

        .section .vectors,"ax"
        .long   MAIN_STACK_TOP, fw_main_reset
        .long   MAIN_ONKERR_SLOT, MAIN_ONKERR_SLOT+6                       | bus error, address error
        .long   MAIN_ONKERR_SLOT+12, MAIN_ONKERR_SLOT+18                   | illegal, zero divide
        .long   MAIN_ONKERR_SLOT+24, MAIN_ONKERR_SLOT+24                   | CHK, TRAPV
        .long   MAIN_ONKERR_SLOT+42, MAIN_ONKERR_SLOT+48                   | privilege, trace
        .long   MAIN_ONKERR_SLOT+30, MAIN_ONKERR_SLOT+36                   | line A, line F
        .rept   12
        .long   fw_main_unexpected
        .endr
        .long   fw_main_rte                                                | 24 spurious
        .long   fw_main_rte, MAIN_LEVEL2_SLOT, fw_main_rte, 0xFFFFFFFF      | levels 1-4 (level 4: the Gate Array's H-INT vector register answers)
        .long   fw_main_rte, MAIN_LEVEL6_SLOT, fw_main_rte                 | levels 5-7
        .long   MAIN_TRAP00_SLOT, MAIN_TRAP00_SLOT+6, MAIN_TRAP00_SLOT+12, MAIN_TRAP00_SLOT+18
        .long   MAIN_TRAP00_SLOT+24, MAIN_TRAP00_SLOT+30, MAIN_TRAP00_SLOT+36, MAIN_TRAP00_SLOT+42
        .long   MAIN_TRAP00_SLOT+48, MAIN_TRAP00_SLOT+54, MAIN_TRAP00_SLOT+60, MAIN_TRAP00_SLOT+66
        .long   MAIN_TRAP00_SLOT+72, MAIN_TRAP00_SLOT+78, MAIN_TRAP00_SLOT+84, MAIN_TRAP00_SLOT+90
        .rept   16
        .long   fw_main_unexpected
        .endr

        .section .header,"a"
        .ascii  "SEGARECOMP MEGA-CD FIRMWARE     "                         | $100 identification: project-owned, never a Sega identity
        .ascii  "(C)SEGARECOMP   "
        .ascii  "NATIVE SEGA CD FIRMWARE (INDEPENDENTLY AUTHORED)"
        .ascii  "NATIVE SEGA CD FIRMWARE (INDEPENDENTLY AUTHORED)"
        .ascii  "FW 00.01-ABI 01 "
        .space  0x100-0xA0,0x20

| $200-$27F: undocumented; ILLEGAL words (a stray call is the typed illegal-instruction fault).
        .section .lowgap,"ax"
        .rept   0x40
        .word   0x4AFC
        .endr

| Implemented library entries (main/library.S, SEG-154-T007).
        .equ    HAVE_LIB_6, 1
        .equ    HAVE_LIB_7, 1
        .equ    HAVE_LIB_8, 1
        .equ    HAVE_LIB_9, 1
        .equ    HAVE_LIB_10, 1
        .equ    HAVE_LIB_11, 1
        .equ    HAVE_LIB_12, 1
        .equ    HAVE_LIB_22, 1
        .equ    HAVE_LIB_23, 1
        .equ    HAVE_LIB_33, 1
        .equ    HAVE_LIB_34, 1
        .equ    HAVE_LIB_48, 1
        .equ    HAVE_LIB_56, 1
        .equ    HAVE_LIB_58, 1
| $280: the boot-ROM library table. Implemented entries branch to their routine; every other entry is a typed fault naming the entry.
        .section .text.entry,"ax"
        .irp    n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72
        .if     (MAIN_ROM_LIBRARY + 4*\n) == MAIN_ROM_SEGA_LOGO
        bra   fw_main_logo
        .else
        .ifdef  HAVE_LIB_\n
        bra.w   fw_lib_impl_\n
        .else
        bra   fw_lib_\n
        .endif
        .endif
        .endr
        .irp    n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47,48,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,72
fw_lib_\n:
        move.l  #(MAIN_ROM_LIBRARY + 4*\n),d1
        bra   fw_main_entry_fault
        .endr

        .globl  fw_main_reset
fw_main_reset:
        move.w  #0x2700,sr
        lea     MAIN_STACK_TOP,sp
        jsr     fw_main_boot                                               | returns the IP entry in d0 (never returns on failure)
        movea.l d0,a0
        lea     MAIN_STACK_TOP,sp
        moveq   #0,d0
        moveq   #0,d1
        move.w  #0x2000,sr                                                 | V-INT unmasked: the default handler drives the sub's level 2 (IFL2)
        jmp     (a0)                                                       | every frame; discs rely on it during startup (ADR 0365 section 10)

| The disc's own security block calls this entry; the native firmware shows no Sega material and returns (an original presentation is SEG-154-T012).
fw_main_logo:
        rts

| Default V-INT: request the sub's level 2 (IFL2), count the frame, run the user extension slot.
        .globl  fw_main_vint
fw_main_vint:
        movem.l d0-d1/a0-a1,-(sp)
        bset    #0,0xA12000
        addq.b  #1,0xFFFE27
        jsr     MAIN_VINT_EX_SLOT
        movem.l (sp)+,d0-d1/a0-a1
        rte

        .globl  fw_main_rts
fw_main_rts:
        rts
        .globl  fw_main_rte
fw_main_rte:
        rte

fw_main_entry_fault:
        clr.l   -(sp)
        clr.l   -(sp)
        move.l  d1,-(sp)
        move.l  #FW_FAULT_UNIMPLEMENTED_ENTRY,-(sp)
        jsr     fw_main_fault
fw_main_unexpected:
        move.l  2(sp),-(sp)
        clr.l   -(sp)
        clr.l   -(sp)
        move.l  #FW_FAULT_UNEXPECTED_EXCEPTION,-(sp)
        jsr     fw_main_fault
        .globl  fw_main_slot_fault
        .irp    n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        .globl  fw_main_slot_\n
fw_main_slot_\n:
        move.l  #(MAIN_RESET_SLOT + 6*\n),d1
        bra   fw_main_slot_fault
        .endr
fw_main_slot_fault:
        move.l  2(sp),-(sp)
        clr.l   -(sp)
        move.l  d1,-(sp)
        move.l  #FW_FAULT_UNEXPECTED_EXCEPTION,-(sp)
        jsr     fw_main_fault

        .globl  fw_main_fault_halt
fw_main_fault_halt:
        stop    #0x2700
        bra   fw_main_fault_halt

        .section .payload,"a"
        .incbin "sub_kernel.payload"
