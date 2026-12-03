#pragma once

// SEG-153: the link arguments of the SDL3 viewer program for the SDL3 library folder given by `--sdl3-lib`.
//
// A shared SDL3 (or a Windows/macOS install) needs only `-L<lib> -lSDL3 -lm`. A STATIC libSDL3.a (a vcpkg Linux triplet, the CI image) leaves its
// private dependencies (for example fribidi) to the final link: a plain `-lSDL3` then fails with undefined references. When only a static library
// is present and the folder has its own `pkgconfig/sdl3.pc`, ask `pkg-config --static --libs sdl3` for the complete list; any problem
// (no pkg-config, no .pc, an unusable answer) falls back to the plain arguments, so behavior elsewhere is unchanged.

#include <filesystem>
#include <string>
#include <vector>

namespace segarecomp_cli {

// `scratch` is an existing folder the pkg-config answer may be written to (a log file); nothing else is touched.
std::vector<std::string> sdl3_link_arguments(const std::filesystem::path &lib, const std::filesystem::path &scratch);

}  // namespace segarecomp_cli
