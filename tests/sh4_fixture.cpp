// Writes the C11 of the authored SH-4 program of tools/sh4_oracle.py.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "segarecomp/codegen/c11/sh4.hpp"

static constexpr std::uint32_t words[] = {
#include "sh4_oracle_program.inc"
};

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  std::vector<std::uint8_t> bytes;
  for (const std::uint32_t w : words)
    for (unsigned k = 0; k < 4; ++k) bytes.push_back(static_cast<std::uint8_t>(w >> 8 * k));
  const std::uint32_t root = 0x0c010000;
  const auto out = segarecomp::sh4::emit({bytes, root, "authored", {}}, std::span(&root, 1), true, 1);
  std::FILE *file = std::fopen(argv[1], "wb");
  if (file == nullptr) return 1;
  for (const auto &text : out.files) std::fwrite(text.data(), 1, text.size(), file);
  return std::fclose(file) ? 1 : 0;
}
