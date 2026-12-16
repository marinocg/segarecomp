#pragma once

// SEG-148-T005/T006 (ADR 0329): `sega-cd build --mod-package`: everything between a verified package and the compile units of the mod layer. The fixed-point build passes never see any of it (they describe
// the guest alone); only the final headless and viewer programs link the result.

#include "segarecomp/mod.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace segarecomp_cli {

struct ScdModUnit {
  std::filesystem::path source;
  std::vector<std::string> command;   // driver and flags, without `-c <source> -o <object>`
  std::string sha256;                 // non-empty: a staged package file, re-hashed immediately before the compile
  bool viewer_foundation = false;     // already part of the SDL3 viewer foundation: not added again to that link
};

struct ScdModOptions {
  std::filesystem::path package, output, runtime_dir;
  std::filesystem::path cue, bios;   // the disc and BIOS being built: checked against the package's declarations
  bool native_firmware = false;         // SEG-154 (ADR 0373): no BIOS image; `firmware_profile` as given to the build
  std::string firmware_profile;
  std::string identity, cc, cxx, optimize;
  std::vector<std::string> cc_args, cxx_args;
};

struct ScdModBuild {
  bool ok = false;
  std::string cls, message;              // a refusal
  bool luau = false;                     // the program links the Luau VM
  bool cxx = false;                      // the program links C++ units (the Luau VM, or SEG-148-T015 the presentation adapter): C++ driver, no freestanding C++ runtime shim
  std::vector<ScdModUnit> units;         // artifact, provider (native units or the VM and its adapter)
  std::vector<std::string> c_flags;      // for the runtime's own C units of a mod program (scd_main.c, the mod layer, the save-state codec)
  std::vector<std::filesystem::path> c_sources;       // the mod layer units compiled with c_flags
  std::vector<std::filesystem::path> codec_sources;   // the save-state codec, also compiled with c_flags; the viewer already links it
  std::vector<std::pair<std::filesystem::path, std::string>> staged;   // every staged native file and its verified digest
  std::string status_json;               // the status.json `mod` object
  std::string geometry_declaration;      // SEG-139-T004 (ADR 0302): the verified package's geometry claim, compiled into the SDL3 viewer; "" = none declared
};

[[nodiscard]] ScdModBuild prepare_scd_mod(const ScdModOptions &options);

// SEG-145-T013: the C constants of the declared audio interface of a Master System or Sega CD artifact (`<prefix>_audio_count`, `_audio_names`, `_audio_rows`: kind 1 command / 2 event, space, offset,
// width, value): only the servable mappings of the granted audio capabilities. `space` is the platform's SDK id of its writable work RAM.
[[nodiscard]] std::string scheduled_audio_rows(const segarecomp::mod::Manifest &manifest, const std::vector<std::string> &granted, const std::string &prefix, unsigned space);

}  // namespace segarecomp_cli
