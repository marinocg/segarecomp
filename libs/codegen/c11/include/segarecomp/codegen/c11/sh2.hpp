#pragma once
#include "segarecomp/recompiler/executable_image.hpp"
#include <ostream>
namespace segarecomp::sh2 {
// Mappings are producer-certified executable ranges. Output may be a TranslationUnitSharder stream
// (family "sh2").
struct Emission {
  std::string error;
  size_t candidates = 0, entries = 0;
};
Emission emit(std::ostream &out, const ExecutableImageSet &images);
} // namespace segarecomp::sh2
