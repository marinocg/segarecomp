/* SEG-154 (ADR 0365): the sub kernel, linked at sub PRG RAM $000000. Code and initialized data below the ABI page; the ABI page ($5E00-$5FFF:
 * status/work areas and jump-table slots at the documented addresses) is fixed; uninitialized kernel variables follow the code. The user
 * program (SP) starts at $6000. Everything the kernel owns lies below $6000. */
OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)
ENTRY(fw_sub_reset)
SECTIONS
{
  . = 0x000000;
  fw_sub_base = .;
  .vectors 0x000000 : { KEEP(*(.vectors)) }
  .text 0x000200 : { KEEP(*(.text.entry)) *(.text .text.*) *(.rodata .rodata.*) *(.data .data.*) . = ALIGN(2); }
  fw_sub_text_end = .;
  .bss 0x005400 (NOLOAD) : { fw_sub_bss_start = .; *(.bss .bss.*) *(COMMON) . = ALIGN(2); fw_sub_bss_end = .; }
  ASSERT(fw_sub_text_end <= 0x5400, "sub kernel code overruns the system work area")
  ASSERT(fw_sub_bss_end <= 0x5C00, "sub kernel variables overlap the stack area")
  .abi 0x005E80 : { KEEP(*(.abi)) }
  ASSERT(. <= 0x6000, "sub ABI page overruns the user program area")
  fw_sub_end = .;
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.debug*) }
}
