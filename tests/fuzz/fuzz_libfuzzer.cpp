// SEG-144-T002: the libFuzzer entry of ONE target (SEGARECOMP_FUZZ_TARGET), built with Clang and -fsanitize=fuzzer,address,undefined when SEGARECOMP_FUZZ=ON (CI job `hardening`). The repository
// root comes from $SEGARECOMP_FUZZ_ROOT. The corpus directory given on the command line is filled by `segarecomp_fuzz <root> corpus <dir>` (synthetic seeds only).
#include "fuzz_targets.hpp"

#include <cstdio>
#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
  static const segarecomp::fuzz::Target *target = [] {
    const char *root = std::getenv("SEGARECOMP_FUZZ_ROOT");
    const segarecomp::fuzz::Target *t = segarecomp::fuzz::find_target(SEGARECOMP_FUZZ_TARGET);
    if (root == nullptr || t == nullptr) {
      std::fprintf(stderr, "set SEGARECOMP_FUZZ_ROOT to the repository root\n");
      std::abort();
    }
    segarecomp::fuzz::set_repo_root(root);
    (void)t->seeds(root);
    return t;
  }();
  if (size <= target->max_input) target->run({data, size});
  return 0;
}
