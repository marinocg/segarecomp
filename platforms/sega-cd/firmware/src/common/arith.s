| SEG-154 (ADR 0365): project-written 32-bit multiply / divide helpers for MC68000 (the C compiler calls them; no libgcc is linked).
| Calling convention of the compiler's helpers: both operands on the stack (4(sp), 8(sp)), result in d0; d0-d1/a0-a1 may be clobbered.
        .text
        .globl  __mulsi3
        .globl  __udivsi3
        .globl  __umodsi3
        .globl  __divsi3
        .globl  __modsi3

| d0 = a * b (low 32 bits): a = ah:al, b = bh:bl -> al*bl + ((ah*bl + al*bh) << 16)
__mulsi3:
        move.w  4(sp),d0          | ah
        mulu.w  10(sp),d0         | ah * bl
        move.w  8(sp),d1          | bh
        mulu.w  6(sp),d1          | bh * al
        add.w   d1,d0
        swap    d0
        clr.w   d0
        move.w  6(sp),d1          | al
        mulu.w  10(sp),d1         | al * bl
        add.l   d1,d0
        rts

| Unsigned 32/32 division by shift-and-subtract: d0 = quotient, d1 = remainder of 4(sp) / 8(sp). Division by zero yields quotient $FFFFFFFF
| and remainder = dividend (deterministic; the firmware never divides by zero on purpose).
udivmod:
        move.l  d2,-(sp)
        move.l  d3,-(sp)
        move.l  12(sp),d0         | dividend; 16(sp) divisor (after d3, d2 and the return address)
        move.l  16(sp),d2         | divisor
        moveq   #0,d1             | remainder
        moveq   #31,d3
1:      add.l   d0,d0
        addx.l  d1,d1
        cmp.l   d2,d1
        bcs.s   2f
        sub.l   d2,d1
        addq.l  #1,d0
2:      dbra    d3,1b
        move.l  (sp)+,d3
        move.l  (sp)+,d2
        rts

__udivsi3:
        move.l  8(sp),-(sp)
        move.l  8(sp),-(sp)
        bsr.w   udivmod
        addq.l  #8,sp
        rts

__umodsi3:
        move.l  8(sp),-(sp)
        move.l  8(sp),-(sp)
        bsr.w   udivmod
        addq.l  #8,sp
        move.l  d1,d0
        rts

| Signed: divide magnitudes, quotient negative when the signs differ, remainder takes the dividend's sign (C semantics).
__divsi3:
        move.l  d2,-(sp)
        move.l  8(sp),d0
        move.l  12(sp),d1
        move.l  d0,d2
        eor.l   d1,d2             | sign of the quotient in bit 31
        tst.l   d0
        bpl.s   1f
        neg.l   d0
1:      tst.l   d1
        bpl.s   2f
        neg.l   d1
2:      move.l  d1,-(sp)
        move.l  d0,-(sp)
        bsr.w   udivmod
        addq.l  #8,sp
        tst.l   d2
        bpl.s   3f
        neg.l   d0
3:      move.l  (sp)+,d2
        rts

__modsi3:
        move.l  d2,-(sp)
        move.l  8(sp),d0
        move.l  12(sp),d1
        move.l  d0,d2             | sign of the remainder = sign of the dividend
        bpl.s   1f
        neg.l   d0
1:      tst.l   d1
        bpl.s   2f
        neg.l   d1
2:      move.l  d1,-(sp)
        move.l  d0,-(sp)
        bsr.w   udivmod
        addq.l  #8,sp
        move.l  d1,d0
        tst.l   d2
        bpl.s   3f
        neg.l   d0
3:      move.l  (sp)+,d2
        rts
