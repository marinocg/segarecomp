#pragma once
#include "segarecomp/recompiler/executable_image.hpp"
#include <ostream>
#include <span>
namespace segarecomp::sh2 {
// Mappings are producer-certified executable ranges. Output may be a TranslationUnitSharder stream
// (family "sh2").
struct Emission {
  std::string error;
  size_t candidates = 0, entries = 0;
  size_t blocks = 0;        // distinct runs compiled as one function (ADR 0396)
  size_t shared_bodies = 0; // distinct instruction words behind every dynamic image
};
// A position-independent image: source bytes bound to a guest base only at run time. `offsets`
// are the producer-admitted instruction offsets (sorted, even, inside `bytes`); nothing else of
// the image can execute. Bodies are shared by instruction word: an SH-2 instruction is one word
// and its generated body depends only on that word and the runtime PC (ADR 0385).
struct DynamicImage {
  uint32_t id = 0; // after every static image id
  std::vector<uint8_t> bytes;
  std::vector<uint32_t> offsets;
  // Admitted offsets whose word the program rewrites, with each other value it takes.
  std::vector<std::pair<uint32_t, uint16_t>> variants;
  // Admitted uses of the edge of the screen (ADR 0401), in comparisons and multiplications: the
  // register reads, for this one instruction, as its value plus `scale` times the host's
  // `sh2_side`, which is 0 but for a wider picture. Sorted by offset. Additions, masks and
  // extensions (ADR 0404) are the only ones that write a general register, and the result moves
  // with what they read. With `per`, the host's side counts in started steps of so many dots.
  struct Wide {
    uint32_t offset;
    uint8_t reg;
    int32_t scale;
    uint32_t per = 1;
  };
  std::vector<Wide> wide;
  // When not empty, the only admitted offsets worth a block (ADR 0424): a producer that admits
  // whatever could be code compiles as blocks what it found to be code.
  std::vector<uint32_t> found;
  const std::vector<uint32_t> &block_offsets() const { return found.empty() ? offsets : found; }
};
Emission emit(std::ostream &out, const ExecutableImageSet &images,
              std::span<const DynamicImage> dynamic = {});
} // namespace segarecomp::sh2
