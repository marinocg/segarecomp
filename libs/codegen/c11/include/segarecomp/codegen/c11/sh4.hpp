#pragma once

// C11 from the SH-4 code of one loaded image. Code is found by following it from the given roots, through switch tables and
// constant calls, and from every aligned word of the image that is the address of something which reads as code. What the
// program reaches beyond that stops it with SH4_MISSING.

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace segarecomp::sh4 {

// Bytes of the image that the program itself puts somewhere else before it runs them, as interrupt entries are.
struct Copy {
  std::uint32_t base{}, source{}, size{};  // `source` is the address in the image
};

struct Image {
  std::span<const std::uint8_t> bytes;
  std::uint32_t base{};  // where it is loaded, as its own code names it
  std::string sha256;
  std::vector<Copy> copies;
};

struct Output {
  std::vector<std::string> files;  // translation units; the last holds the tables
  std::size_t functions{}, blocks{}, instructions{}, candidates{}, rejected{};
};

// `guess` also follows the image's own pointers. `units` is the number of files the code is spread over.
[[nodiscard]] Output emit(const Image &image, std::span<const std::uint32_t> roots, bool guess, unsigned units);

}  // namespace segarecomp::sh4
