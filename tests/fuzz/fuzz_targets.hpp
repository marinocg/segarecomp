#pragma once

// SEG-144-T002: the fuzz targets of every parser that reads an untrusted mod input, and of the inputs that reach a compiler. One table serves both runners: the bounded deterministic mutation
// driver (fuzz_driver.cpp, every host, in CTest) and the libFuzzer binaries (fuzz_libfuzzer.cpp, Clang + ASan/UBSan, CI job `hardening`). Seeds are SYNTHETIC by construction: they are built
// in code or from the project's own fabricated SDK example projects; no binary corpus file exists in the repository and no commercial input is ever used.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace segarecomp::fuzz {

using Bytes = std::vector<std::uint8_t>;
// A target consumes one input. It returns normally for every input, accepted or refused. A broken parser invariant calls fail_invariant (abort); memory errors are the sanitizers' job.
using TargetFn = void (*)(std::span<const std::uint8_t>);
struct Target {
  const char *name;
  TargetFn run;
  // Synthetic seeds. `repo_root` locates the SDK example projects; every target must return at least one seed.
  std::vector<Bytes> (*seeds)(const std::filesystem::path &repo_root);
  std::size_t max_input;   // the mutator and libFuzzer keep inputs at or below this
};
[[nodiscard]] std::span<const Target> targets();
// Where the SDK example projects are; targets that need sample packages read them from here. Call once before running a target.
void set_repo_root(const std::filesystem::path &repo_root);
[[nodiscard]] const Target *find_target(std::string_view name);
// What the last run of a target did: true when the parser ACCEPTED the input. The driver uses it to prove that every target's seeds reach past the first rejection.
[[nodiscard]] bool last_accepted();

}  // namespace segarecomp::fuzz
