/* SEG-154 (ADR 0365): the main firmware image, linked at main $000000 (at most 128 KiB). Vectors, the identification header at $100, code and
 * read-only data, then the sub-kernel payload. Main firmware variables live in work RAM below the main ABI page. */
OUTPUT_FORMAT("elf32-m68k")
OUTPUT_ARCH(m68k)
ENTRY(fw_main_reset)
SECTIONS
{
  .vectors 0x000000 : { KEEP(*(.vectors)) }
  .header 0x000100 : { KEEP(*(.header)) }
  /* $200-$27F: nothing is documented there; ILLEGAL words, so a stray call is the illegal-instruction fault, never code. */
  .lowgap 0x000200 : { KEEP(*(.lowgap)) }
  ASSERT(SIZEOF(.lowgap) == 0x80, "the $200-$27F guard must be 0x80 bytes")
  /* The boot-ROM library table must start exactly at $280 (MAIN_ROM_LIBRARY); fw_main_library is its first entry. */
  .text 0x000280 : { fw_main_library = .; KEEP(*(.text.entry)) *(.text .text.*) *(.rodata .rodata.*) . = ALIGN(2); }
  ASSERT(fw_main_library == 0x280, "boot-ROM library table is not at $280")
  .payload : { fw_sub_payload = .; KEEP(*(.payload)) fw_sub_payload_end = .; . = ALIGN(2); }
  fw_main_image_end = .;
  ASSERT(fw_main_image_end <= 0x20000, "main firmware image exceeds 128 KiB")
  .data : { *(.data .data.*) }
  ASSERT(SIZEOF(.data) == 0, "the main firmware has no initialized RAM data (ROM image)")
  .bss 0xFFF700 (NOLOAD) : { fw_main_bss_start = .; *(.bss .bss.*) *(COMMON) . = ALIGN(2); fw_main_bss_end = .; }
  ASSERT(fw_main_bss_end <= 0xFFFB00, "main firmware variables overlap the main stack")
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.debug*) }
}
