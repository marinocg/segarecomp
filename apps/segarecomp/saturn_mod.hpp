#pragma once
// ADR 0403: the mod of a Saturn build. A verified, approved package becomes a generated constant file, the units that serve it (the package's own C11, or the Luau VM with the package's compiled
// scripts) and the images it brings; the one scheduler in platforms/saturn/mod runs it.
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace segarecomp_cli {

struct SaturnModOptions {
  std::filesystem::path package, output, runtime_dir;   // `output`: a private folder of this build
  std::string identity, disc, firmware;                 // the approved package identity; SHA-256 of the data track and of the BIOS
};
struct SaturnModUnit {
  std::filesystem::path source;
  std::vector<std::string> flags;   // beside the build's own optimization level
  bool host_flags = false;          // the package's own source: exactly the flags `mod build` checks it with
};
struct SaturnModBuild {
  bool ok = false;
  std::string cls, message;
  std::vector<SaturnModUnit> units;
  std::string status_json;
  std::filesystem::path images;     // "" or the file that goes beside the program as disc.images
};
[[nodiscard]] SaturnModBuild prepare_saturn_mod(const SaturnModOptions &options);

}  // namespace segarecomp_cli
