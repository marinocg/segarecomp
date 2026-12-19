#include "dsp.hpp"
#include "firmware.hpp"
#include "disc.hpp"
#include "segarecomp/codegen/c11/sh2.hpp"
#include "headless.h"
#include <charconv>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace segarecomp;

static void bytes(std::ostream &out, const std::vector<uint8_t> &data) {
  unsigned column = 0;
  for (auto byte : data) {
    out << unsigned(byte) << ',';
    if (++column % 32 == 0)
      out << '\n';
  }
}

int main(int argc, char **argv) {
  if (argc == 4 && std::string_view(argv[1]) == "--dsp")
    return saturn::dsp(argv[2], argv[3], std::cout) ? 0 : 2;
  if (argc >= 4 && argc <= 68 && std::string_view(argv[1]) == "--firmware")
    return saturn::firmware(argv[2], argv[3], {argv + 4, static_cast<size_t>(argc - 4)}, std::cout) ? 0 : 2;
  if (argc != 3 && (argc < 6 || argc > 132 || argc % 2)) {
    std::cerr << "usage: saturn-aot resident.bin code_bytes [disc.cue name sha256[:hex_address:code_bytes] ...]\n";
    return 2;
  }
  uint32_t code = 0;
  std::string_view length(argv[2]);
  const auto end = length.data() + length.size();
  auto number = std::from_chars(length.data(), end, code);
  std::ifstream input(argv[1], std::ios::binary | std::ios::ate);
  auto size = input.tellg();
  if (number.ec != std::errc{} || number.ptr != end || !code || code % 2 ||
      size < code || size > 65536)
    return 2;
  ExecutableImage resident;
  resident.bytes.resize(static_cast<size_t>(size));
  if (!input.seekg(0).read(reinterpret_cast<char *>(resident.bytes.data()), size))
    return 2;

  ExecutableImageSet set;
  set.cpu = CpuVariant::sh2;
  set.platform_selector = true;
  std::ostringstream data;
  data << "#include \"headless.h\"\nstatic const uint8_t resident[] = {\n";
  bytes(data, resident.bytes);
  data << "};\n";
  std::string digest;
  unsigned sectors = 0, stride = 2048;
  if (argc > 3) {
    auto media = load_cue_disc(argv[3]);
    if (!media.disc || media.disc->files().size() != 1 || media.disc->tracks().size() != 1 ||
        media.disc->tracks()[0].type == DiscTrackType::audio ||
        media.disc->tracks()[0].file_offset || media.disc->total_sectors() > SAT_MAX_SECTORS)
      return 2;
    std::vector<saturn::Claim> claims;
    stride = media.disc->tracks()[0].sector_size;
    for (int i = 4; i < argc; i += 2) {
      std::string_view spec(argv[i + 1]);
      saturn::Claim claim{argv[i], std::string(spec.substr(0, 64)), SAT_HIGH};
      if (spec.size() != 64) {
        if (spec.size() < 68 || spec[64] != ':')
          return 2;
        const char *limit = spec.data() + spec.size();
        auto addr = std::from_chars(spec.data() + 65, limit, claim.address, 16);
        if (addr.ec != std::errc{} || addr.ptr == limit || *addr.ptr != ':')
          return 2;
        auto count = std::from_chars(addr.ptr + 1, limit, claim.code_size);
        if (count.ec != std::errc{} || count.ptr != limit || !claim.code_size)
          return 2;
      }
      claims.push_back(std::move(claim));
    }
    auto boot = saturn::inspect(*media.disc, claims);
    if (!boot)
      return 2;
    digest = media.disc->files()[0].sha256;
    sectors = media.disc->total_sectors();
    data << "static const sat_module overlays[] = {\n";
    for (auto &module : boot->modules) {
      auto &image = module.image;
      data << "{" << image.id.value << "," << module.block << "," << module.claim.address
           << "," << image.bytes.size() << ",{";
      bytes(data, image.bytes);
      data << "}},\n";
      set.images.push_back(std::move(image));
    }
    data << "};\n";
  }
  data << "const sat_program sat_compiled = {resident,sizeof resident," << code << ","
       << (sectors ? "overlays" : "0") << "," << set.images.size() << "," << sectors
       << ",\"" << digest << "\"," << stride << "};\n";
  resident.id.value = static_cast<uint32_t>(set.images.size() + 1);
  resident.provenance.producer = "saturn.resident";
  resident.verification = ImageVerification::byte_identity;
  resident.mappings.push_back({SAT_ENTRY, 0, code});
  set.images.push_back(std::move(resident));
  auto emitted = sh2::emit(data, set);
  if (!emitted.error.empty() || emitted.entries != emitted.candidates)
    return 2;
  std::cout << data.str();
  return std::cout.flush() ? 0 : 1;
}
