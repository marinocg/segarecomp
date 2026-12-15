| SEG-154-T007 (ADR 0365): the native main boot-ROM library, first batch. Independently written from interface contracts only (register inputs,
| outputs and work-RAM effects; inventory `rom_routine` items and the research role's contract file); no BIOS code was consulted.
| Each routine preserves every register its contract does not list as an output or clobber.
#include "fw_abi.h"

        .equ    VDP_DATA, 0xC00000
        .equ    VDP_CTRL, 0xC00004
        .equ    VDP_CACHE, 0xFFFDB4          | one word per register 0-18: the full $8rvv command last written
        .equ    JOY1_HOLD, 0xFFFE20          | +1 hit, +2/+3 pad 2
        .equ    VINT_FLAGS, 0xFFFE26
        .equ    PRNG, 0xFFFE2A
        .equ    PLANE_WIDTH, 0xFFFE2E
        .equ    MLEVEL6_TARGET, 0xFFFD08
        .equ    GA_MAIN, 0xA12000

        .section .text.library,"ax"

| d0.w = $8rvv: write it to the VDP and to the cache when r <= 18. Uses d1.
fw_vdp_set:
        move.w  d0,VDP_CTRL
        move.w  d0,d1
        lsr.w   #8,d1
        andi.w  #0x7F,d1
        cmpi.w  #18,d1
        bhi     1f
        add.w   d1,d1
        movea.l #VDP_CACHE,a2
        move.w  d0,0(a2,d1.w)
1:      rts

| $29C DETECT_CONTROLLER: A6 = data port. D7.b = the standard 4-bit peripheral ID (TH high: R|L, D|U; TH low: R|L, D|U), e.g. $0D pad, $03 mouse,
| $07 multitap, $0F nothing. TH is driven as an output and left high.
        .globl  fw_lib_impl_7
fw_lib_impl_7:
        movem.l d0-d1,-(sp)
        move.b  #0x40,6(a6)                  | control port: TH is an output
        move.b  #0x40,(a6)
        nop
        nop
        move.b  (a6),d0                      | TH = 1
        move.b  #0x00,(a6)
        nop
        nop
        move.b  (a6),d1                      | TH = 0
        move.b  #0x40,(a6)
        moveq   #0,d7
        bsr     2f                           | id bits 3-2 from the TH=1 read
        move.b  d1,d0
        bsr     2f                           | id bits 1-0 from the TH=0 read
        movem.l (sp)+,d0-d1
        rts
2:      add.b   d7,d7
        add.b   d7,d7
        btst    #3,d0
        bne     3f
        btst    #2,d0
        beq     4f
3:      bset    #1,d7
4:      btst    #1,d0
        bne     5f
        btst    #0,d0
        beq     6f
5:      bset    #0,d7
6:      rts

| $298 READ_JOYPAD: both 3-button pads into hold/hit bytes (SACBRLDU, 1 = pressed; hit = pressed now and not at the previous call).
| Clobbers d6-d7/a5-a6.
        .globl  fw_lib_impl_6
fw_lib_impl_6:
        movea.l #0xA10003,a6
        movea.l #JOY1_HOLD,a5
        bsr     7f
        movea.l #0xA10005,a6
        addq.l  #2,a5
7:      move.b  #0x40,6(a6)
        move.b  #0x40,(a6)
        nop
        nop
        move.b  (a6),d7                      | TH = 1: ..CBRLDU
        andi.b  #0x3F,d7
        move.b  #0x00,(a6)
        nop
        nop
        move.b  (a6),d6                      | TH = 0: ..SA00DU
        move.b  #0x40,(a6)
        andi.b  #0x30,d6
        add.b   d6,d6
        add.b   d6,d6
        or.b    d6,d7
        not.b   d7                           | active high
        move.b  (a5),d6
        not.b   d6
        and.b   d7,d6                        | newly pressed
        move.b  d7,(a5)
        move.b  d6,1(a5)
        rts

| $2AC LOAD_DEFAULT_VDP_REGS. Clobbers d0-d1/a1-a2.
        .globl  fw_lib_impl_11
fw_lib_impl_11:
        lea     fw_default_vdp(pc),a1
        bsr     fw_lib_impl_12
        move.w  #128,PLANE_WIDTH
        rts
fw_default_vdp:
        .word   0x8004,0x8124,0x9011,0x8B00,0x8C81,0x8328,0x8230,0x8407,0x855C,0x8D2F,0x8700,0x8A00,0x8F02,0x9100,0x9200,0

| $2B0 LOAD_VDP_REGS: A1 -> $8rvv words ending with 0; A1 is left after the terminator. Clobbers d0-d1/a2.
        .globl  fw_lib_impl_12
fw_lib_impl_12:
8:      move.w  (a1)+,d0
        beq     9f
        bsr     fw_vdp_set
        bra     8b
9:      rts

| $2A0 CLEAR_VRAM (then VSRAM). Leaves auto-increment 2. Clobbers d0-d3/a6.
        .globl  fw_lib_impl_8
fw_lib_impl_8:
        movem.l d1/a2,-(sp)
        move.w  #0x8F02,d0
        bsr     fw_vdp_set
        movem.l (sp)+,d1/a2
        movea.l #VDP_DATA,a6
        move.l  #0x40000000,4(a6)            | VRAM write at 0
        moveq   #0,d0
        move.w  #0x7FFF,d3
10:     move.w  d0,(a6)
        dbra    d3,10b
        bra     fw_lib_impl_10

| $2A8 CLEAR_VSRAM: the 40 VSRAM words. Clobbers d0-d2.
        .globl  fw_lib_impl_10
fw_lib_impl_10:
        move.l  #0x40000010,VDP_CTRL
        moveq   #0,d0
        moveq   #39,d2
11:     move.w  d0,VDP_DATA
        dbra    d2,11b
        rts

| $2A4 CLEAR_TABLES: plane A $C000 and B $E000 (8 KiB each: 64x64), window $A000 (4 KiB) and the first sprite entry $B800. Clobbers d0-d3/a6.
        .globl  fw_lib_impl_9
fw_lib_impl_9:
        movea.l #VDP_DATA,a6
        moveq   #0,d0
        move.l  #0x40000003,4(a6)            | $C000
        move.w  #0x1FFF,d3                   | A and B are contiguous: $C000-$FFFF
12:     move.w  d0,(a6)
        dbra    d3,12b
        move.l  #0x60000002,4(a6)            | $A000
        move.w  #0x07FF,d3
13:     move.w  d0,(a6)
        dbra    d3,13b
        move.l  #0x78000002,4(a6)            | $B800
        moveq   #3,d3
14:     move.w  d0,(a6)
        dbra    d3,14b
        rts

| $2D8 / $2DC VDP_DISP_ENABLE / DISABLE: register 1 bit 6 from the cache. All registers preserved.
        .globl  fw_lib_impl_22
fw_lib_impl_22:
        movem.l d0-d1/a2,-(sp)
        move.w  VDP_CACHE+2,d0
        ori.w   #0x0040,d0
        bra     15f
        .globl  fw_lib_impl_23
fw_lib_impl_23:
        movem.l d0-d1/a2,-(sp)
        move.w  VDP_CACHE+2,d0
        andi.w  #0xFFBF,d0
15:     andi.w  #0x00FF,d0
        ori.w   #0x8100,d0
        bsr     fw_vdp_set
        movem.l (sp)+,d0-d1/a2
        rts

| $304 VBLANK_WAIT: D0.b -> flags, interrupts on, wait until the V-INT handler clears them (the PRNG advances while waiting). Clobbers d0.
| $308 VBLANK_WAIT_DEFAULT: the same with flags 3.
        .globl  fw_lib_impl_34
fw_lib_impl_34:
        moveq   #3,d0
        .globl  fw_lib_impl_33
fw_lib_impl_33:
        move.b  d0,VINT_FLAGS
        move.w  #0x2000,sr
16:     move.w  PRNG,d0                      | independent generator (the original sequence is undocumented): x ^= x<<7, x ^= x>>9, x ^= x<<8
        bne     17f
        moveq   #1,d0
17:     move.w  d0,-(sp)
        lsl.w   #7,d0
        eor.w   d0,(sp)
        move.w  (sp),d0
        lsr.w   #8,d0
        lsr.w   #1,d0
        eor.w   d0,(sp)
        move.w  (sp),d0
        lsl.w   #8,d0
        eor.w   d0,(sp)
        move.w  (sp)+,PRNG
        tst.b   VINT_FLAGS
        bne     16b
        rts

| $340 CLEAR_COMM: main COMFLAGS byte, COMCMD0-7 and their caches. Clobbers d0/a6.
        .globl  fw_lib_impl_48
fw_lib_impl_48:
        movea.l #GA_MAIN+0x0E,a6
        clr.b   (a6)
        moveq   #7,d0
18:     clr.w   2(a6)
        addq.l  #2,a6
        dbra    d0,18b
        movea.l #0xFFFDDE,a6
        clr.w   (a6)+
        moveq   #3,d0
19:     clr.l   (a6)+
        dbra    d0,19b
        rts

| $360 TRIGGER_IFL2. Clobbers a5.
        .globl  fw_lib_impl_56
fw_lib_impl_56:
        movea.l #GA_MAIN,a5
        bset    #0,(a5)
        rts

| $368 SET_VBLANK: A1 = handler -> the _mlevel6 slot's target.
        .globl  fw_lib_impl_58
fw_lib_impl_58:
        move.l  a1,MLEVEL6_TARGET
        rts
