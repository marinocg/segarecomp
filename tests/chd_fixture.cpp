#include "segarecomp/chd.hpp"
#include "segarecomp/sha256.hpp"

#include <iostream>

// Prints the digest of a CHD's data track, or the refusal.
int main(int argc, char **argv) {
  if (argc != 2) return 2;
  std::vector<std::uint8_t> data;
  const auto result = segarecomp::read_chd_data_track(argv[1], [&](std::span<const std::uint8_t> block) {
    data.insert(data.end(), block.begin(), block.end());
    return true;
  });
  if (!result.error.empty()) {
    std::cerr << result.error << '\n';
    return 1;
  }
  std::cout << result.tracks.size() << ' ' << segarecomp::sha256_hex(data) << '\n';
}
