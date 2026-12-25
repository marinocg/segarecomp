#include "segarecomp/chd.hpp"
#include "segarecomp/disc.hpp"
#include "segarecomp/sha256.hpp"

#include <iostream>

// Prints the digest of a CHD's data track, or the refusal. With a cache folder, unpacks the CHD there and prints the
// identity the strict CUE loader gives the result.
int main(int argc, char **argv) {
  if (argc == 3) {
    const auto unpacked = segarecomp::unpack_chd(argv[1], argv[2]);
    if (!unpacked.error.empty()) {
      std::cerr << unpacked.error << '\n';
      return 1;
    }
    const auto loaded = segarecomp::load_cue_disc(unpacked.cue);
    if (!loaded.disc) {
      std::cerr << segarecomp::disc_error_name(loaded.error) << ' ' << loaded.detail << '\n';
      return 1;
    }
    std::cout << unpacked.cue.string() << '\n' << loaded.disc->identity() << '\n';
    return 0;
  }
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
