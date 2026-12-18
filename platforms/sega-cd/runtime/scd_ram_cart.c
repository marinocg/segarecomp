/* ADR 0372: the external backup RAM cartridge in the main processor's cartridge slot ($400000-$7FFFFF), an optional machine input. Contract section 25.
 *
 * Decode (GPGX core/cd_hw/cd_cart.c): an 8-bit device on the odd byte lane. $400000-$5FFFFF: the identification byte, n for 8 KiB x 2^n. $600000-$6FFFFF: the memory, mirrored by its size.
 * $700000-$7FFFFF: the write-protect register, bit 0 = writes reach the memory; it reads back what was written and is 1 at power-on. An even byte reads $FF and its write does nothing; a word reads
 * $FF00 | byte and writes its low byte. Writes to the identification and to a protected memory have no effect. Without a cartridge none of this exists: the slot is what it was (open bus). */
#include "scd_native_bram.h"
#include "scd_runtime.h"

#include <stdlib.h>
#include <string.h>

int scd_ram_cart_supported(size_t length) { return length >= SCD_RAM_CART_MIN_BYTES && length <= SCD_RAM_CART_MAX_BYTES && (length & (length - 1U)) == 0U; }

int scd_ram_cart_blank(const ScdMachine *m) {
  uint8_t footer[SCD_BRAM_BLOCK];
  uint32_t i;
  if (m->ram_cart == NULL) return 0;
  scd_bram_format_footer(footer, m->ram_cart->size / SCD_BRAM_BLOCK);
  for (i = 0U; i < m->ram_cart->size - SCD_BRAM_BLOCK; ++i)
    if (m->ram_cart->bytes[i] != 0U) return 0;
  return memcmp(m->ram_cart->bytes + i, footer, SCD_BRAM_BLOCK) == 0;
}

int scd_ram_cart_install(ScdMachine *m, const uint8_t *bytes, size_t length) {
  ScdRamCart *cart;
  if (bytes == NULL || !scd_ram_cart_supported(length) || m->ram_cart != NULL) return -1;
  cart = (ScdRamCart *)calloc(1U, sizeof *cart);
  if (cart == NULL) return -1;
  memcpy(cart->bytes, bytes, length);
  cart->size = (uint32_t)length;
  for (cart->id = 0U; (UINT32_C(0x2000) << cart->id) < cart->size; ++cart->id) {}
  cart->protect = 1U;
  m->ram_cart = cart;
  return 0;
}

void scd_ram_cart_release(ScdMachine *m) {
  free(m->ram_cart);
  m->ram_cart = NULL;
}

void scd_ram_cart_access(ScdMachine *m, uint32_t address, uint32_t width, int is_write, uint32_t *value) {
  ScdRamCart *cart = m->ram_cart;
  const uint32_t area = (address >> 20) & 7U, cell = (address >> 1) & (cart->size - 1U); /* 4, 5 the identification; 6 the memory; 7 the write-protect register */
  const int lane = width == 2U || (address & 1U) != 0U;
  if (is_write) {
    const uint32_t byte = *value & 0xFFU;
    if (lane && area == 7U) {
      cart->protect = (uint8_t)byte;
      scd_log(m, 0xC2U, address, byte);
    } else if (lane && area == 6U && (cart->protect & 1U) != 0U) {
      cart->bytes[cell] = (uint8_t)byte;
      ++cart->writes;
      scd_log(m, 0xC1U, address, byte);
    } else {
      ++m->ignored_writes;
      scd_log(m, 0x51U, address, *value);
    }
    return;
  }
  ++cart->reads;
  if (!lane) {
    *value = 0xFFU;
    return;
  }
  *value = area == 7U ? cart->protect : area == 6U ? cart->bytes[cell] : cart->id;
  if (width == 2U) *value |= 0xFF00U;
}
