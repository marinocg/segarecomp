// ADR 0098: the header-declared cartridge SRAM descriptor and the shared access classifier.  Project-authored synthetic
// headers only; no commercial bytes.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "segarecomp/machine/genesis/cartridge_sram.hpp"

using namespace segarecomp;

namespace {

int failures = 0;

void check(bool ok, const char *label) {
  std::printf("%-5s %s\n", ok ? "ok" : "FAIL", label);
  if (!ok) ++failures;
}

std::vector<std::uint8_t> image(std::size_t size, bool ra, std::uint8_t type, std::uint8_t kind, std::uint32_t start,
                                std::uint32_t end) {
  std::vector<std::uint8_t> rom(size, 0U);
  if (!ra) return rom;
  rom[0x1B0] = 'R';
  rom[0x1B1] = 'A';
  rom[0x1B2] = type;
  rom[0x1B3] = kind;
  for (std::size_t i = 0; i < 4; ++i) {
    rom[0x1B4 + i] = static_cast<std::uint8_t>(start >> (24U - 8U * i));
    rom[0x1B8 + i] = static_cast<std::uint8_t>(end >> (24U - 8U * i));
  }
  return rom;
}

GenesisCartridgeSramHeaderStatus status_of(const std::vector<std::uint8_t> &rom) {
  return parse_genesis_cartridge_sram_header(rom).status;
}

}  // namespace

int main() {
  using Status = GenesisCartridgeSramHeaderStatus;

  // No descriptor -> no device.
  check(status_of(image(0x400, false, 0, 0, 0, 0)) == Status::absent, "no RA marker is absent");
  check(status_of(std::vector<std::uint8_t>(0x100, 0U)) == Status::absent, "an image shorter than the header is absent");

  // The standard battery-backed odd-byte SRAM: exact descriptor.
  {
    const auto parsed = parse_genesis_cartridge_sram_header(image(0x1000, true, 0xF8, 0x20, 0x200001, 0x203FFF));
    check(parsed.status == Status::declared && parsed.descriptor.has_value(), "F8 20 odd SRAM is declared");
    const auto &d = *parsed.descriptor;
    check(d.start == 0x200001U && d.end == 0x203FFFU && d.odd_lane && d.battery_backed && d.supported && d.always_mapped,
          "descriptor fields (odd lane, battery, supported, ROM below start -> always mapped)");
    check(d.storage_bytes() == 0x2000U, "dense storage is one byte per lane address");
  }
  {
    const auto parsed = parse_genesis_cartridge_sram_header(image(0x200400, true, 0xB8, 0x20, 0x200001, 0x2003FF));
    check(parsed.descriptor && !parsed.descriptor->battery_backed && !parsed.descriptor->always_mapped &&
              parsed.descriptor->storage_bytes() == 0x200U,
          "B8 (no battery) over a ROM that extends into the extent is overlaid, not always mapped");
  }
  {
    const auto parsed = parse_genesis_cartridge_sram_header(image(0x1000, true, 0xF0, 0x20, 0x200000, 0x2003FE));
    check(parsed.descriptor && !parsed.descriptor->odd_lane && parsed.descriptor->supported &&
              parsed.descriptor->storage_bytes() == 0x200U,
          "F0 even-lane SRAM is supported");
  }
  // 16-bit SRAM: recorded but not supported.
  {
    const auto parsed = parse_genesis_cartridge_sram_header(image(0x1000, true, 0xE0, 0x20, 0x200000, 0x203FFF));
    check(parsed.status == Status::declared && parsed.descriptor && !parsed.descriptor->supported,
          "E0 16-bit SRAM is declared but unsupported");
  }
  // EEPROM and other extra memory is not SRAM.
  // ADR 0136 (SEG-068-T006): the documented EEPROM header form `E8 40` with one odd byte location is the serial-EEPROM device
  // class (Sega-board X24C01 profile); every other EEPROM form creates no device.
  {
    const auto parsed = parse_genesis_cartridge_sram_header(image(0x1000, true, 0xE8, 0x40, 0x200001, 0x200001));
    check(parsed.status == Status::declared && parsed.descriptor &&
              parsed.descriptor->kind == segarecomp::GenesisCartridgeExtraMemoryKind::serial_eeprom_x24c01 &&
              parsed.descriptor->supported && parsed.descriptor->always_mapped && parsed.descriptor->odd_lane &&
              parsed.descriptor->storage_bytes() == 128U,
          "E8 40 single odd location is the supported X24C01 EEPROM class");
    check(parsed.descriptor && segarecomp::genesis_cartridge_sram_access_supported(*parsed.descriptor, 0x200001U, 1U) &&
              !segarecomp::genesis_cartridge_sram_access_supported(*parsed.descriptor, 0x200001U, 2U) &&
              !segarecomp::genesis_cartridge_sram_access_supported(*parsed.descriptor, 0x200000U, 2U) &&
              !segarecomp::genesis_cartridge_sram_access_supported(*parsed.descriptor, 0x200000U, 1U),
          "only the BYTE access at the declared location is an EEPROM access");
    const auto outside = parse_genesis_cartridge_sram_header(image(0x1000, true, 0xE8, 0x40, 0x200001, 0x200001));
    check(outside.descriptor && segarecomp::genesis_cartridge_sram_touches(*outside.descriptor, 0x200000U, 2U) &&
              !segarecomp::genesis_cartridge_sram_touches(*outside.descriptor, 0x200003U, 1U),
          "a WORD access covering the location is an EEPROM access; a neighbouring byte is not");
  }
  {
    // A ROM extending to or into the location: the ROM/device overlay is not established -> declared but unsupported.
    const auto parsed = parse_genesis_cartridge_sram_header(image(0x300000, true, 0xE8, 0x40, 0x200001, 0x200001));
    check(parsed.status == Status::declared && parsed.descriptor && !parsed.descriptor->supported &&
              !parsed.descriptor->always_mapped,
          "an EEPROM header over a ROM that reaches the location is declared but unsupported");
  }
  check(status_of(image(0x1000, true, 0xE8, 0x40, 0x200001, 0x200003)) == Status::unsupported_type, "an EEPROM span is unsupported");
  check(status_of(image(0x1000, true, 0xF8, 0x40, 0x200001, 0x200001)) == Status::unsupported_type, "EEPROM with a non-E8 type byte is unsupported");
  check(status_of(image(0x1000, true, 0xE8, 0x40, 0x200000, 0x200000)) == Status::unsupported_type, "an even EEPROM location is unsupported");
  check(status_of(image(0x1000, true, 0xE8, 0x40, 0x1FFFFF, 0x1FFFFF)) == Status::unsupported_type, "an EEPROM location outside the window is unsupported");
  check(status_of(image(0x1000, true, 0xF8, 0x21, 0x200001, 0x203FFF)) == Status::malformed, "unknown second byte is malformed");
  // Malformed descriptors.
  check(status_of(image(0x1000, true, 0xF8, 0x20, 0x203FFF, 0x200001)) == Status::malformed, "start > end");
  check(status_of(image(0x1000, true, 0xF8, 0x20, 0x1FFFFF, 0x203FFF)) == Status::malformed, "start below the cartridge window");
  check(status_of(image(0x1000, true, 0xF8, 0x20, 0x3F0001, 0x400001)) == Status::malformed, "end beyond the cartridge window");
  check(status_of(image(0x1000, true, 0xF8, 0x20, 0x200001, 0x210001)) == Status::malformed, "span above the bounded capacity");
  check(status_of(image(0x1000, true, 0xF8, 0x20, 0x200000, 0x203FFF)) == Status::malformed, "odd lane with an even start");
  check(status_of(image(0x1000, true, 0xF0, 0x20, 0x200001, 0x203FFF)) == Status::malformed, "even lane with an odd start");
  check(status_of(image(0x1000, true, 0xF8, 0x20, 0x200001, 0x203FFE)) == Status::malformed, "odd lane with an even end");
  check(status_of(image(0x1000, true, 0xC8, 0x20, 0x200001, 0x203FFF)) == Status::malformed, "undocumented type byte");
  check(status_of(image(0x1000, true, 0xE0, 0x20, 0x200001, 0x203FFF)) == Status::malformed, "16-bit SRAM must start even and end odd");

  // Access classification on the odd lane 0x200001..0x20000F.
  const auto classify = [](std::uint32_t address, std::uint32_t width) {
    return segarecomp_genesis_cartridge_sram_classify(0x200001U, 0x20000FU, 1U, address, width);
  };
  check(classify(0x200001U, 1U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_BYTE, "first lane byte");
  check(classify(0x20000FU, 1U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_BYTE, "last lane byte");
  check(classify(0x200000U, 1U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_OUTSIDE, "byte just below the extent is ROM");
  check(classify(0x200010U, 1U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_OUTSIDE, "byte just above the extent is ROM");
  check(classify(0x200002U, 1U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_REJECTED, "opposite lane inside the extent is rejected");
  check(classify(0x200000U, 2U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_REJECTED, "a word touching the extent is rejected");
  check(classify(0x200002U, 4U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_REJECTED, "a long inside the extent is rejected");
  check(classify(0x20000EU, 2U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_REJECTED, "a word straddling the last lane byte is rejected");
  check(classify(0x1FFFFEU, 2U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_OUTSIDE, "a word ending below the extent is ROM");
  check(classify(0x200010U, 2U) == SEGARECOMP_GENESIS_CARTRIDGE_SRAM_ACCESS_OUTSIDE, "a word starting above the extent is ROM");
  check(segarecomp_genesis_cartridge_sram_control_write_admitted(1U, 0U) && segarecomp_genesis_cartridge_sram_control_write_admitted(1U, 3U),
        "BYTE control values 0..3 are admitted");
  check(!segarecomp_genesis_cartridge_sram_control_write_admitted(1U, 4U) && !segarecomp_genesis_cartridge_sram_control_write_admitted(1U, 0x80U) &&
            !segarecomp_genesis_cartridge_sram_control_write_admitted(2U, 1U),
        "undefined control bits and WORD writes are rejected");
  const auto d = *parse_genesis_cartridge_sram_header(image(0x1000, true, 0xF8, 0x20, 0x200001, 0x20000F)).descriptor;
  check(genesis_cartridge_sram_touches(d, 0x200002U, 1U) && !genesis_cartridge_sram_access_supported(d, 0x200002U, 1U) &&
            genesis_cartridge_sram_access_supported(d, 0x200003U, 1U),
        "descriptor helpers agree with the shared classifier");
  // ADR 0268: a declared lock-on composite. The attached cartridge's own header (at $2001B0) declares the extra memory when
  // the base declares none; its bus addresses are unchanged and the attached ROM lies beneath it ($A130F1 selects).
  {
    std::vector<std::uint8_t> composite(0x400000U, 0U);
    const auto attached = image(0x200000U, true, 0xF8, 0x20, 0x200001, 0x2003FF);
    std::copy(attached.begin(), attached.end(), composite.begin() + 0x200000);
    const auto parsed = parse_genesis_lock_on_extra_memory_header(composite);
    check(parsed.status == Status::declared && parsed.descriptor && parsed.descriptor->start == 0x200001U &&
              parsed.descriptor->end == 0x2003FFU && parsed.descriptor->odd_lane && parsed.descriptor->supported &&
              !parsed.descriptor->always_mapped,
          "lock-on composite: the attached header declares the SRAM, ROM beneath it");
    check(parse_genesis_cartridge_sram_header(composite).status == Status::absent,
          "without the lock-on declaration the attached header is not consulted");
    const auto base = image(0x200000U, true, 0xF0, 0x20, 0x200000, 0x2003FE);
    std::copy(base.begin(), base.end(), composite.begin());
    const auto base_wins = parse_genesis_lock_on_extra_memory_header(composite);
    check(base_wins.descriptor && !base_wins.descriptor->odd_lane && base_wins.descriptor->end == 0x2003FEU,
          "lock-on composite: a base-cartridge declaration takes precedence");
    std::vector<std::uint8_t> eeprom_composite(0x400000U, 0U);
    const auto eeprom = image(0x200000U, true, 0xE8, 0x40, 0x200001, 0x200001);
    std::copy(eeprom.begin(), eeprom.end(), eeprom_composite.begin() + 0x200000);
    const auto ee = parse_genesis_lock_on_extra_memory_header(eeprom_composite);
    check(ee.descriptor && !ee.descriptor->supported, "lock-on composite: an attached EEPROM over ROM is declared unsupported");
    check(parse_genesis_lock_on_extra_memory_header(image(0x200000U, false, 0, 0, 0, 0)).status == Status::absent,
          "lock-on base alone (empty slot) without a declaration is absent");
    check(parse_genesis_lock_on_extra_memory_header(image(0x300000U, true, 0xF8, 0x20, 0x200001, 0x2003FF)).status == Status::absent,
          "lock-on declaration with another image size declares nothing");
  }

  // ADR 0433: the header-declared gap between the two pieces of a cartridge.
  {
    const auto put = [](std::vector<std::uint8_t> &rom, std::size_t at, std::uint32_t value) {
      for (std::size_t i = 0; i < 4; ++i) rom[at + i] = static_cast<std::uint8_t>(value >> (24U - 8U * i));
    };
    const auto pieces = [&](std::uint32_t piece, std::uint32_t last, std::uint32_t begin, std::uint32_t end_last) {
      std::vector<std::uint8_t> rom(2U * piece, 0x11U);
      std::fill(rom.begin() + piece, rom.end(), static_cast<std::uint8_t>(0x22U));
      const char name[] = "SEGA GENESIS";
      std::copy(name, name + sizeof name - 1U, rom.begin() + 0x100);
      put(rom, 0x1A0, 0U); put(rom, 0x1A4, last); put(rom, 0x1E0, begin); put(rom, 0x1E4, end_last);
      return rom;
    };
    const auto good = pieces(0x10000U, 0x4FFFFU, 0x10000U, 0x3FFFFU);
    const auto gap = genesis_header_rom_gap(good);
    check(gap && gap->begin == 0x10000U && gap->end == 0x40000U, "two pieces: the gap of the header");
    const auto linear = genesis_linear_cartridge(good);
    check(linear.size() == 0x50000U && std::equal(good.begin(), good.end() - 0x10000, linear.begin() + 0x30000) && linear[0x1FFFFU] == 0x11U &&
              linear[0x40000U] == 0x22U && linear[0x4FFFFU] == 0x22U,
          "two pieces: each at its address, the first one repeated between them");
    auto other = good;
    other[0x100] = 'X';
    check(!genesis_header_rom_gap(other) && genesis_linear_cartridge(other) == other, "no console name: no gap, the image as it is");
    check(!genesis_header_rom_gap(pieces(0x10000U, 0x5FFFFU, 0x10000U, 0x3FFFFU)), "a ROM end that does not fit the image is no gap");
    check(!genesis_header_rom_gap(pieces(0x10000U, 0x4FFFFU, 0x20000U, 0x3FFFFU)), "a gap that does not begin after the first piece is no gap");
    check(!genesis_header_rom_gap(pieces(0x10000U, 0x4FFFFU, 0x10000U, 0x3FFFEU)), "a gap that ends inside a step is no gap");
    check(!genesis_header_rom_gap(pieces(0x30000U, 0xBFFFFU, 0x30000U, 0x8FFFFU)), "pieces that are no power of two are no gap");
    check(!genesis_header_rom_gap(pieces(0x10000U, 0x1FFFFU, 0U, 0U)), "an ordinary header is no gap");
    check(!genesis_header_rom_gap(pieces(0x10000U, 0x4FFFFU, 0xFFFFFFFFU, 0xFFFFFFFFU)), "reserved words full of ones are no gap");
    check(!genesis_header_rom_gap(std::vector<std::uint8_t>(0x80U, 0U)), "an image shorter than the header has no gap");
  }

  std::printf("%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
