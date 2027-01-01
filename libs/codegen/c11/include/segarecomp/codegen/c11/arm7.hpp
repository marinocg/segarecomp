#pragma once

// C11 from a small ARM7DI program, as sound drivers are. Every word of the image is compiled as an instruction, so nothing has to say
// where its code lies: words that are data cost only space. A changed word, an illegal one and an address outside the image stop.

#include <cstdint>
#include <span>
#include <string>

namespace segarecomp::arm7 {

inline constexpr std::uint32_t kPageBytes = 1024;

struct Image {
  std::span<const std::uint8_t> bytes;  // at most 2 MiB, a multiple of 4
  std::uint32_t address{};              // a multiple of 1024
  std::uint32_t offset{};               // in the file `path`, whose digest is `sha256`
  std::string path, sha256;
};

// One translation unit that defines `arm7_image`. Without bytes: an empty one.
[[nodiscard]] std::string emit(const Image &image);

}  // namespace segarecomp::arm7
