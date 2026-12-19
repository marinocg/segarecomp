! SPDX-License-Identifier: MPL-2.0
! Big-endian post-firmware diagnostic. Poll a digital pad once per field.
.section .text
.global _start
.global code_end
_start:
    mov.l   tv,r1
    mov.l   display,r0
    mov.w   r0,@r1
    mov.l   layers,r1
    mov     #1,r0
    mov.w   r0,@r1
    mov.l   priority,r1
    mov.w   r0,@r1
    mov.l   bitmap,r1
    mov.l   pattern,r0
    mov.l   r0,@r1
    mov.l   mosaic,r1
    mov.l   grouping,r0
    mov.w   r0,@r1
    mov.l   ireg0,r1
    mov     #0,r0
    mov.b   r0,@r1
    mov.l   ireg1,r1
    mov     #8,r0
    mov.b   r0,@r1
    mov.l   command,r2
    mov.l   busy,r3
    mov.l   oreg0,r4
    mov.l   oreg2,r5
    mov.l   palette,r6
    mov.l   status,r7
poll:
    mov     #16,r0
    mov.b   r0,@r2
wait_packet:
    mov.b   @r3,r0
    tst     r0,r0
    bf      wait_packet
    mov.b   @r4,r0
    cmp/eq  #-15,r0
    bf      absent
    mov.b   @r5,r0
    tst     #4,r0
    bt      pressed
    mov     #31,r0
    bra     paint
    nop
pressed:
    mov.l   green,r0
    bra     paint
    nop
absent:
    mov.l   blue,r0
paint:
    mov.w   r0,@r6
wait_field:
    mov.l   @r7,r0
    tst     #1,r0
    bt      wait_field
    mov.l   clear,r0
    bra     poll
    mov.l   r0,@r7
code_end:
.balign 4
tv:       .long 0x25f80000
display:  .long 0x8001
layers:   .long 0x25f80020
priority: .long 0x25f800f8
bitmap:   .long 0x25e00000
pattern:  .long 0x01010101
mosaic:   .long 0x25f80022
grouping: .long 0xff01
ireg0:    .long 0x20100001
ireg1:    .long 0x20100003
command:  .long 0x2010001f
busy:     .long 0x20100063
oreg0:    .long 0x20100021
oreg2:    .long 0x20100025
palette:  .long 0x25f00002
status:   .long 0x25fe00a4
green:    .long 992
blue:     .long 31744
clear:    .long 0xffffff7e
