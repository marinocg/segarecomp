#include "disc.hpp"
#include "dsp.hpp"
#include "firmware.hpp"
#include "headless.h"
#include "segarecomp/codegen/c11/sh2.hpp"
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
  if (argc == 4 && std::string_view(argv[1]) == "--dsp-compat")
    return saturn::dsp(argv[2], argv[3], std::cout, true) ? 0 : 2;
  if (argc == 4 && std::string_view(argv[1]) == "--dsp")
    return saturn::dsp(argv[2], argv[3], std::cout) ? 0 : 2;
  // The SCU DSP programs a map names (ADR 0387).
  if (argc >= 5 && argc <= 69 && std::string_view(argv[1]) == "--map-dsp") {
    saturn::LoadedMap loaded;
    return saturn::load_map(argv[2], argv[3], argv[4], {argv + 5, static_cast<size_t>(argc - 5)},
                            loaded, std::cerr) &&
                   saturn::dsp_programs(loaded.map.dsp, loaded.resolved.dsp, std::cout, std::cerr)
               ? 0
               : 2;
  }
  // A recompilation map carries a whole staged title in one file (ADR 0384).
  // Optional files hold the outputs of its derivations (ADR 0386).
  if (argc >= 5 && argc <= 69 && std::string_view(argv[1]) == "--map")
    return saturn::firmware_map(argv[2], argv[3], argv[4],
                                {argv + 5, static_cast<size_t>(argc - 5)}, std::cout, std::cerr)
               ? 0
               : 2;
  // A staged title can need tens of thousands of root and image claims.
  if (argc >= 4 && argc <= 65540 && std::string_view(argv[1]) == "--firmware")
    return saturn::firmware(argv[2], argv[3], {argv + 4, static_cast<size_t>(argc - 4)}, std::cout)
               ? 0
               : 2;
  if (argc != 3 && (argc < 6 || argc > 132 || argc % 2)) {
    std::cerr << "usage: saturn-aot resident.bin code_bytes [disc.cue name "
                 "sha256[:hex_address:code_bytes] ...]\n";
    return 2;
  }
  uint32_t code = 0;
  std::string_view length(argv[2]);
  // Optional sorted IP ranges keep embedded text, tables and literals out
  // of executable mappings. Offsets are hexadecimal and lengths decimal.
  auto separator = length.find(',');
  auto ranges = separator == length.npos ? std::string_view{} : length.substr(separator);
  length = length.substr(0, separator);
  const auto end = length.data() + length.size();
  auto number = std::from_chars(length.data(), end, code);
  if (number.ec != std::errc{} || number.ptr != end || !code || code % 2)
    return 2;
  ExecutableImage resident;
  std::string_view source(argv[1]);
  uint32_t ip_offset = 0;
  bool preload = source.starts_with("--boot=");
  if (preload || source.starts_with("--ip=")) {
    source.remove_prefix(preload ? 7 : 5);
    if (argc < 6 || source.size() <= 65 || source[64] != ':')
      return 2;
    const auto *limit = source.data() + source.size();
    auto offset = std::from_chars(source.data() + 65, limit, ip_offset, 16);
    if (offset.ec != std::errc{} || offset.ptr != limit || ip_offset < 256 || ip_offset % 2)
      return 2;
  } else {
    std::ifstream input(argv[1], std::ios::binary | std::ios::ate);
    auto size = input.tellg();
    if (size < code || size > 65536)
      return 2;
    resident.bytes.resize(static_cast<size_t>(size));
    if (!input.seekg(0).read(reinterpret_cast<char *>(resident.bytes.data()), size))
      return 2;
  }
  ExecutableImageSet set;
  set.cpu = CpuVariant::sh2;
  set.platform_selector = true;
  std::ostringstream data;
  data << "#include \"headless.h\"\n";

  if (!ranges.empty() && !ip_offset)
    return 2;
  unsigned sectors = 0, stride = 2048, files = 0, leadout = 0, tracks = 0;
  if (argc > 3) {
    auto media = load_cue_disc(argv[3]);
    if (!media.disc || media.disc->files().empty() || media.disc->files().size() > 99 ||
        media.disc->tracks().empty() || media.disc->tracks()[0].type == DiscTrackType::audio ||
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
    auto boot = saturn::inspect(*media.disc, claims, preload);
    if (!boot)
      return 2;
    if (ip_offset) {
      if (ip_offset >= boot->ip_size || code > boot->ip_size - ip_offset)
        return 2;
      for (const auto &module : boot->modules)
        if (module.claim.address < SAT_IP_BASE + boot->ip_size &&
            module.claim.address + module.image.bytes.size() > SAT_IP_BASE)
          return 2;
      resident.mappings.push_back({SAT_IP_BASE, ip_offset, code});
      while (!ranges.empty()) {
        ranges.remove_prefix(1);
        auto limit = ranges.data() + ranges.size();
        uint32_t start = 0, size = 0;
        auto at = std::from_chars(ranges.data(), limit, start, 16);
        if (at.ec != std::errc{} || at.ptr == limit || *at.ptr != '+' || start % 2 ||
            start < ip_offset + code || start >= boot->ip_size)
          return 2;
        auto count = std::from_chars(at.ptr + 1, limit, size);
        if (count.ec != std::errc{} || !size || size % 2 || size > boot->ip_size - start ||
            (count.ptr != limit && *count.ptr != ','))
          return 2;
        resident.mappings.push_back({SAT_IP_BASE, start, size});
        code = start + size - ip_offset;
        ranges = std::string_view(count.ptr, limit);
      }
      auto read = iso9660_track_reader(*media.disc, 0);
      std::array<uint8_t, 2048> sector{};
      for (unsigned block = 0; resident.bytes.size() < boot->ip_size; ++block) {
        if (!read(block, sector))
          return 2;
        resident.bytes.insert(resident.bytes.end(), sector.begin(), sector.end());
      }
      resident.bytes.resize(boot->ip_size);
      if (sha256_hex(resident.bytes) != source.substr(0, 64))
        return 2;
    }
    const auto &layout = media.disc->tracks();
    sectors = layout.front().sector_count;
    files = static_cast<unsigned>(media.disc->files().size());
    std::vector<unsigned> bases;
    unsigned audio = 0;
    data << "static const sat_disc_file files[]={";
    for (const auto &file : media.disc->files()) {
      unsigned width = bases.empty() ? stride : 2352;
      unsigned frames = static_cast<unsigned>(file.size / width);
      bases.push_back(audio);
      data << "{" << frames << ",\"" << file.sha256 << "\"},";
      if (width == 2352)
        audio += frames;
    }
    data << "};\n";
    leadout = 150 + media.disc->total_sectors();
    tracks = static_cast<unsigned>(layout.size());
    data << "static const sat_track layout[]={";
    for (const auto &t : layout)
      data << "{" << 150 + t.first_lba - t.index0_sectors - t.pregap << "," << 150 + t.first_lba
           << "," << unsigned(t.type != DiscTrackType::audio) << "},";
    data << "};\nstatic const unsigned file_frames[]={";
    for (const auto &t : layout)
      data << bases.at(t.file_index) + t.file_offset / t.sector_size << ",";
    data << "};\n";
    data << "static const sat_module overlays[] = {\n";
    for (auto &module : boot->modules) {
      auto &image = module.image;
      data << "{" << image.id.value << "," << module.block << "," << module.claim.address << ","
           << image.bytes.size() << ",(const uint8_t[]){";
      bytes(data, image.bytes);
      data << "}},\n";
      set.images.push_back(std::move(image));
    }
    data << "};\n";
  }
  data << "static const uint8_t resident[] = {\n";
  bytes(data, resident.bytes);
  data << "};\n";
  data << "const sat_program sat_compiled = {resident,sizeof resident," << code << ","
       << (sectors ? "overlays" : "0") << "," << set.images.size() << "," << sectors
       << (files ? ",files," : ",0,") << files << "," << stride << "," << leadout << "," << tracks
       << (tracks ? ",layout,file_frames" : ",0,0") << "," << ip_offset << "," << unsigned(preload)
       << "};\n";
  resident.id.value = static_cast<uint32_t>(set.images.size() + 1);
  resident.provenance.producer = ip_offset ? "saturn.ip" : "saturn.resident";
  resident.verification = ImageVerification::byte_identity;
  if (!ip_offset)
    resident.mappings.push_back({SAT_ENTRY, 0, code});
  set.images.push_back(std::move(resident));
  auto emitted = sh2::emit(data, set);
  if (!emitted.error.empty() || emitted.entries != emitted.candidates)
    return 2;
  std::cout << data.str();
  return std::cout.flush() ? 0 : 1;
}
