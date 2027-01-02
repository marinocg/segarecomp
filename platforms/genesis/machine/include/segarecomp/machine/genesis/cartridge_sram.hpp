#ifndef SEGARECOMP_MACHINE_GENESIS_CARTRIDGE_SRAM_HPP
#define SEGARECOMP_MACHINE_GENESIS_CARTRIDGE_SRAM_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include "segarecomp/machine/genesis/address_space_contract.h"

namespace segarecomp {

// ADR 0098: the header-declared cartridge SRAM of a Genesis ROM.  Derived only from the immutable ROM header
// ("RA", type byte, $20, start, end at $1B0; plutiedev "ROM header reference"); no title or checksum is consulted.
// `supported` is false for a declared-but-unsupported form (16-bit SRAM); the extent is then still recorded so the
// runtime fails closed with a typed diagnostic on any access to it instead of treating it as ROM.
enum class GenesisCartridgeExtraMemoryKind {
  sram,                   // ADR 0098: byte-lane SRAM
  serial_eeprom_x24c01,   // ADR 0136: header-declared serial EEPROM, Sega-board X24C01 profile (project compatibility assumption)
};

struct GenesisCartridgeSramDescriptor {
  GenesisCartridgeExtraMemoryKind kind{GenesisCartridgeExtraMemoryKind::sram};
  std::uint32_t start{};         // inclusive, on the lane's parity
  std::uint32_t end{};           // inclusive, on the lane's parity
  bool odd_lane{true};           // 8-bit SRAM on odd (true) or even (false) addresses
  bool battery_backed{false};    // informational: the type byte's backup bit; persistence is a later feature
  bool supported{true};
  // The loaded ROM ends at or below `start`: nothing lies beneath the SRAM, so it is visible regardless of $A130F1.
  bool always_mapped{false};
  // Dense storage size: one byte per lane address of the extent.
  [[nodiscard]] std::uint32_t storage_bytes() const noexcept {
    return kind == GenesisCartridgeExtraMemoryKind::serial_eeprom_x24c01 ? SEGARECOMP_GENESIS_CARTRIDGE_EEPROM_X24C01_BYTES
                                                                         : (end - start) / 2U + 1U;
  }
};

enum class GenesisCartridgeSramHeaderStatus {
  absent,            // no "RA" marker: the cartridge declares no extra memory
  declared,          // a descriptor is present (check `supported`)
  unsupported_type,  // extra memory that is neither SRAM nor the supported EEPROM form (e.g. EEPROM with another type byte): no device
  malformed,         // "RA" present but the type byte or range is not a valid SRAM description: no device
};

struct GenesisCartridgeSramHeader {
  GenesisCartridgeSramHeaderStatus status{GenesisCartridgeSramHeaderStatus::absent};
  std::optional<GenesisCartridgeSramDescriptor> descriptor;
};

// Parses the extra-memory descriptor of a whole cartridge image (header at $1B0).
[[nodiscard]] GenesisCartridgeSramHeader parse_genesis_cartridge_sram_header(std::span<const std::uint8_t> image) noexcept;

// ADR 0433: a cartridge whose ROM does not lie in one piece. Its header declares a ROM range that ends past the image ($1A0) and, in the
// reserved words at $1E0, the range of addresses between the two pieces; the image holds the pieces one after the other. Both must agree
// with the image's size to the byte, in 64 KiB steps, with pieces of the same power-of-two size. Any other image has no gap.
struct GenesisRomGap {
  std::uint32_t begin{};  // the first address after the first piece, and that piece's size
  std::uint32_t end{};    // the address the second piece begins at
};
[[nodiscard]] std::optional<GenesisRomGap> genesis_header_rom_gap(std::span<const std::uint8_t> image) noexcept;
// The image as the 68000 sees it from address 0: the two pieces at their addresses, and the first one's mirrors in the gap. An image without a gap is returned as it is.
[[nodiscard]] std::vector<std::uint8_t> genesis_linear_cartridge(std::span<const std::uint8_t> image);

// ADR 0268: the extra memory of a declared lock-on composite (`--mapper lock_on`): a 2 MiB base cartridge at $000000 and,
// for a 4 MiB image, the attached cartridge's 2 MiB image at $200000 (the pass-through slot). The base header's declaration
// applies when it declares anything; otherwise, for a 4 MiB composite, the attached cartridge's own header (at $2001B0)
// declares the extra memory, with its bus addresses unchanged. `always_mapped` is decided against the whole composite: the
// attached ROM lies beneath an extent inside $200000-$3FFFFF, so $A130F1 selects SRAM or ROM there. Any other image size
// declares nothing (the build rejects such a lock-on declaration before analysis).
inline constexpr std::size_t genesis_lock_on_slot_bytes = 0x200000U;
[[nodiscard]] GenesisCartridgeSramHeader parse_genesis_lock_on_extra_memory_header(std::span<const std::uint8_t> image) noexcept;

// True when the access touches the descriptor's extent at all (the cartridge SRAM owner, not the ROM, then answers it).
[[nodiscard]] bool genesis_cartridge_sram_touches(const GenesisCartridgeSramDescriptor &descriptor, std::uint32_t address,
                                                   std::uint32_t width_bytes) noexcept;
// True when it is exactly the BYTE access on a lane address the model supports.
[[nodiscard]] bool genesis_cartridge_sram_access_supported(const GenesisCartridgeSramDescriptor &descriptor,
                                                            std::uint32_t address, std::uint32_t width_bytes) noexcept;

}  // namespace segarecomp

#endif
