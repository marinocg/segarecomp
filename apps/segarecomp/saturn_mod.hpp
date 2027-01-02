#pragma once
// ADR 0403: the mod of a Saturn build. A verified, approved package becomes a generated constant file, the units that serve it (the package's own C11, or the Luau VM with the package's compiled
// scripts) and the images it brings; the one scheduler in platforms/saturn/mod runs it.
#include "segarecomp/mod.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace segarecomp_cli {

// ADR 0435: the mods of one build, in set order. Every package is verified, approved and made for this disc and BIOS, and together they fulfil the rules of a mod set. Any number may edit the disc;
// at most one runs while the game does.
struct SaturnModFile {
  std::filesystem::path package;
  std::string identity;   // the approved one
};
struct SaturnModSet {
  std::string cls, message;   // empty: every member may be built
  std::vector<segarecomp::mod::Package> members;
  std::optional<std::size_t> runtime;
};
[[nodiscard]] SaturnModSet open_saturn_mods(const std::vector<SaturnModFile> &files, const std::string &disc, const std::string &firmware);

struct SaturnModOptions {
  std::filesystem::path package, output, runtime_dir;   // `output`: a private folder of this build
  std::string identity, disc;                           // the package is a member open_saturn_mods admitted; SHA-256 of the data track
};
struct SaturnModUnit {
  std::filesystem::path source;
  std::vector<std::string> flags;   // beside the build's own optimization level
  bool host_flags = false;          // the package's own source: exactly the flags `mod build` checks it with
};
// The part of one member that runs, compiled with the program.
struct SaturnModBuild {
  bool ok = false;
  std::string cls, message;
  std::vector<SaturnModUnit> units;
  std::string status_json;
  std::filesystem::path images;     // "" or the file that goes beside the program as disc.images
};
[[nodiscard]] SaturnModBuild prepare_saturn_mod(const SaturnModOptions &options);

}  // namespace segarecomp_cli
