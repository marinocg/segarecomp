/* SPDX-License-Identifier: MPL-2.0 */
ENTRY(_start)
SECTIONS {
  . = 0x00201000;
  .text : { *(.text) }
  /DISCARD/ : { *(.comment) *(.note*) }
}
