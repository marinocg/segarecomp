#include "segarecomp/machine/genesis/cartridge_sram.hpp"

namespace segarecomp {

namespace {
constexpr std::size_t header_offset = 0x1B0U;
constexpr std::size_t header_size = 12U;

std::uint32_t be32(std::span<const std::uint8_t> image, std::size_t offset) noexcept {
  return (static_cast<std::uint32_t>(image[offset]) << 24U) | (static_cast<std::uint32_t>(image[offset + 1U]) << 16U) |
         (static_cast<std::uint32_t>(image[offset + 2U]) << 8U) | static_cast<std::uint32_t>(image[offset + 3U]);
}
}  // namespace

GenesisCartridgeSramHeader parse_genesis_cartridge_sram_header(std::span<const std::uint8_t> image) noexcept {
  GenesisCartridgeSramHeader result;
  if (image.size() < header_offset + header_size || image[header_offset] != UINT8_C('R') ||
      image[header_offset + 1U] != UINT8_C('A'))
    return result;
  const std::uint8_t type = image[header_offset + 2U];
  const std::uint8_t kind = image[header_offset + 3U];
  const auto malformed = [&result]() {
    result.status = GenesisCartridgeSramHeaderStatus::malformed;
    return result;
  };
  // The second byte is $20 for SRAM/FRAM; $40 marks EEPROM.  Anything else is not a form this model knows.
  if (kind == UINT8_C(0x40)) {
    // ADR 0136: the documented EEPROM header form is `'RA',$E8,$40` with one odd byte location (plutiedev "ROM header
    // reference"). Anything else (other type byte, a span, an even or out-of-window location) creates no device.
    const std::uint32_t eeprom_start = be32(image, header_offset + 4U);
    const std::uint32_t eeprom_end = be32(image, header_offset + 8U);
    if (type != 0xE8U || eeprom_start != eeprom_end || (eeprom_start & 1U) == 0U ||
        eeprom_start < SEGARECOMP_GENESIS_CARTRIDGE_SRAM_WINDOW_BEGIN || eeprom_end >= SEGARECOMP_GENESIS_CARTRIDGE_SRAM_WINDOW_END) {
      result.status = GenesisCartridgeSramHeaderStatus::unsupported_type;
      return result;
    }
    GenesisCartridgeSramDescriptor eeprom;
    eeprom.kind = GenesisCartridgeExtraMemoryKind::serial_eeprom_x24c01;
    eeprom.start = eeprom_start;
    eeprom.end = eeprom_end;
    eeprom.odd_lane = true;
    eeprom.battery_backed = true;
    // The device sits over the cartridge window: with a ROM that extends to or into the location the overlay between ROM
    // and device is not established, so the layout is declared but unsupported (typed fail-closed on any access).
    eeprom.always_mapped = image.size() <= eeprom_start;
    eeprom.supported = eeprom.always_mapped;
    result.status = GenesisCartridgeSramHeaderStatus::declared;
    result.descriptor = eeprom;
    return result;
  }
  if (kind != UINT8_C(0x20)) return malformed();
  // Documented type bytes: $A0/$E0 16-bit, $B0/$F0 8-bit even, $B8/$F8 8-bit odd; the $40 bit is "saves on power-off".
  if (type != 0xA0U && type != 0xB0U && type != 0xB8U && type != 0xE0U && type != 0xF0U && type != 0xF8U) return malformed();
  const std::uint32_t start = be32(image, header_offset + 4U);
  const std::uint32_t end = be32(image, header_offset + 8U);
  if (start > end || start < SEGARECOMP_GENESIS_CARTRIDGE_SRAM_WINDOW_BEGIN ||
      end >= SEGARECOMP_GENESIS_CARTRIDGE_SRAM_WINDOW_END || end - start >= SEGARECOMP_GENESIS_CARTRIDGE_SRAM_MAX_SPAN)
    return malformed();
  GenesisCartridgeSramDescriptor descriptor;
  descriptor.start = start;
  descriptor.end = end;
  descriptor.battery_backed = (type & 0x40U) != 0U;
  descriptor.always_mapped = image.size() <= start;
  const bool sixteen_bit = (type & 0x10U) == 0U;
  descriptor.odd_lane = (type & 0x08U) != 0U;
  if (sixteen_bit) {
    // 16-bit SRAM spans whole words: the range is declared as an even start and an odd end.  Recorded, not supported.
    if ((start & 1U) != 0U || (end & 1U) == 0U) return malformed();
    descriptor.supported = false;
    descriptor.odd_lane = false;
  } else {
    // An 8-bit lane SRAM begins and ends on its own lane's addresses.
    const std::uint32_t parity = descriptor.odd_lane ? 1U : 0U;
    if ((start & 1U) != parity || (end & 1U) != parity) return malformed();
  }
  result.status = GenesisCartridgeSramHeaderStatus::declared;
  result.descriptor = descriptor;
  return result;
}

std::optional<GenesisRomGap> genesis_header_rom_gap(std::span<const std::uint8_t> image) noexcept {
  constexpr std::uint32_t step = 0x10000U, window = 0x400000U;
  if (image.size() < 2U * step || image.size() >= window || image[0x100U] != UINT8_C('S') || image[0x101U] != UINT8_C('E') ||
      image[0x102U] != UINT8_C('G') || image[0x103U] != UINT8_C('A'))
    return std::nullopt;
  const std::uint32_t rom_begin = be32(image, 0x1A0U), rom_last = be32(image, 0x1A4U), gap_begin = be32(image, 0x1E0U), gap_last = be32(image, 0x1E4U);
  const auto size = static_cast<std::uint32_t>(image.size());
  if (rom_begin != 0U || rom_last >= window || gap_last >= rom_last || gap_begin == 0U || gap_begin > gap_last) return std::nullopt;
  const std::uint32_t gap_end = gap_last + 1U;
  if (gap_begin % step != 0U || gap_end % step != 0U || size != 2U * gap_begin || (gap_begin & (gap_begin - 1U)) != 0U ||
      gap_end % gap_begin != 0U || rom_last + 1U != gap_end + gap_begin)
    return std::nullopt;
  return GenesisRomGap{gap_begin, gap_end};
}

std::vector<std::uint8_t> genesis_linear_cartridge(std::span<const std::uint8_t> image) {
  const auto gap = genesis_header_rom_gap(image);
  if (!gap) return {image.begin(), image.end()};
  std::vector<std::uint8_t> out;
  out.reserve(gap->end + gap->begin);
  while (out.size() < gap->end) out.insert(out.end(), image.begin(), image.begin() + gap->begin);
  out.insert(out.end(), image.begin() + gap->begin, image.end());
  return out;
}

bool genesis_cartridge_sram_touches(const GenesisCartridgeSramDescriptor &descriptor, std::uint32_t address,
                                     std::uint32_t width_bytes) noexcept {
  return segarecomp_genesis_cartridge_sram_classify(descriptor.start, descriptor.end, descriptor.odd_lane ? 1U : 0U, address,
                                                     width_bytes) != SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_OUTSIDE;
}

bool genesis_cartridge_sram_access_supported(const GenesisCartridgeSramDescriptor &descriptor, std::uint32_t address,
                                              std::uint32_t width_bytes) noexcept {
  return descriptor.supported &&
         segarecomp_genesis_cartridge_sram_classify(descriptor.start, descriptor.end, descriptor.odd_lane ? 1U : 0U, address,
                                                     width_bytes) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_BYTE;
}

GenesisCartridgeSramHeader parse_genesis_lock_on_extra_memory_header(std::span<const std::uint8_t> image) noexcept {
  if (image.size() != genesis_lock_on_slot_bytes && image.size() != 2U * genesis_lock_on_slot_bytes) return {};
  GenesisCartridgeSramHeader base = parse_genesis_cartridge_sram_header(image);
  if (base.status != GenesisCartridgeSramHeaderStatus::absent || image.size() != 2U * genesis_lock_on_slot_bytes) return base;
  GenesisCartridgeSramHeader attached = parse_genesis_cartridge_sram_header(image.subspan(genesis_lock_on_slot_bytes));
  if (attached.descriptor) {
    attached.descriptor->always_mapped = image.size() <= attached.descriptor->start;
    // ADR 0136's EEPROM is supported only with nothing beneath it; the attached ROM always lies beneath here.
    if (attached.descriptor->kind == GenesisCartridgeExtraMemoryKind::serial_eeprom_x24c01) attached.descriptor->supported = false;
  }
  return attached;
}

}  // namespace segarecomp
