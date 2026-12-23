#include "sound_aot.hpp"

int main(int argc, char **argv) {
  using namespace segarecomp;
  using namespace segarecomp::saturn::sound;
  if (argc < 2 || argc > 1026)
    return 2;
  // Images are separated by "--". A later image is a program the guest
  // uploads over an earlier one, for example a title replacing the
  // firmware sound driver; each keeps its own reset entry and roots.
  std::vector<segarecomp::saturn::sound::SoundImage> images;
  // `--map MAP FIRMWARE TRACK [DERIVED]`: the programs a recompilation map
  // names by source, instead of sound RAM images (ADR 0387).
  if (argc >= 5 && std::string_view(argv[1]) == "--map") {
    saturn::LoadedMap loaded;
    return saturn::load_map(argv[2], argv[3], argv[4], {argv + 5, static_cast<size_t>(argc - 5)},
                            loaded, std::cerr) &&
                   mapped_program(loaded, std::cout, std::cerr)
               ? 0
               : 2;
  }
  for (int first = 1; first < argc;) {
    int last = first;
    while (last < argc && std::string_view(argv[last]) != "--")
      ++last;
    SoundImage image;
    if (!load(first, last, argv, image) || images.size() == 8)
      return 2;
    images.push_back(std::move(image));
    first = last + 1;
    if (last + 1 == argc)
      return 2;
  }
  return program(images, std::cout) ? 0 : 2;
}
