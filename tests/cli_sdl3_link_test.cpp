// SEG-153: the SDL3 link arguments of the CLI for a static libSDL3 (a vcpkg Linux triplet) whose private dependencies a plain -lSDL3 misses.
// Synthetic library folders only (an empty libSDL3.a and a hand-written sdl3.pc); no SDL3 installation is needed, only the host's pkg-config.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "sdl3_link.hpp"

#ifndef _WIN32
#include <unistd.h>
#endif

namespace fs = std::filesystem;
namespace {
int failures = 0;
void expect(bool ok, const char *message) {
  if (!ok) { std::cerr << "FAIL: " << message << '\n'; ++failures; }
}
bool contains(const std::vector<std::string> &v, const std::string &x) {
  for (const auto &item : v) if (item == x) return true;
  return false;
}
void write(const fs::path &p, const std::string &text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p) << text;
}
}  // namespace

int main() {
#ifdef _WIN32
  std::cout << "SKIP: the static-library rule applies to POSIX hosts\n";
  return 77;
#else
  if (std::system("pkg-config --version > /dev/null 2>&1") != 0) {
    std::cout << "SKIP: pkg-config is not installed\n";
    return 77;
  }
  const fs::path root = fs::temp_directory_path() / ("segarecomp-sdl3-link-" + std::to_string(::getpid()));
  fs::remove_all(root);
  const auto pc = [](const fs::path &lib, const std::string &libs_private) {
    return "prefix=" + lib.parent_path().string() + "\nlibdir=" + lib.string() + "\nName: sdl3\nDescription: synthetic\nVersion: 3.0.0\nLibs: -L${libdir} -lSDL3\nLibs.private: " + libs_private + "\n";
  };
  // 1. a static-only folder with a pkg-config file: the private dependencies are appended.
  const fs::path stat = root / "static" / "lib";
  write(stat / "libSDL3.a", "");
  write(stat / "pkgconfig" / "sdl3.pc", pc(stat, "-lm -lfribidi -pthread"));
  const auto with_private = segarecomp_cli::sdl3_link_arguments(stat, root);
  expect(contains(with_private, "-lSDL3") && contains(with_private, "-lfribidi") && contains(with_private, "-lm"), "a static SDL3 link names its private dependencies");
  expect(!with_private.empty() && with_private.front() == "-L" + stat.string(), "the selected library folder is the first link-search location");
  // 2. a shared library next to the static one: the plain arguments (the dynamic library carries its own dependencies).
  const fs::path shared = root / "shared" / "lib";
  write(shared / "libSDL3.a", "");
  write(shared / "libSDL3.so.0", "");
  write(shared / "pkgconfig" / "sdl3.pc", pc(shared, "-lfribidi"));
  const auto plain_shared = segarecomp_cli::sdl3_link_arguments(shared, root);
  expect(!contains(plain_shared, "-lfribidi") && contains(plain_shared, "-lSDL3") && contains(plain_shared, "-lm"), "a shared SDL3 keeps the plain arguments");
  // 3. no pkg-config file: the plain arguments.
  const fs::path nopc = root / "nopc" / "lib";
  write(nopc / "libSDL3.a", "");
  const auto plain_nopc = segarecomp_cli::sdl3_link_arguments(nopc, root);
  expect(plain_nopc.size() == 3 && plain_nopc[1] == "-lSDL3", "no pkg-config file keeps the plain arguments");
  // 4. an unusable answer (the file does not name SDL3, or pkg-config fails): the plain arguments, never a guess.
  const fs::path broken = root / "broken" / "lib";
  write(broken / "libSDL3.a", "");
  write(broken / "pkgconfig" / "sdl3.pc", "this is not a pkg-config file\n");
  const auto plain_broken = segarecomp_cli::sdl3_link_arguments(broken, root);
  expect(plain_broken.size() == 3 && plain_broken[1] == "-lSDL3", "an unusable pkg-config answer keeps the plain arguments");
  // 5. a static SDL3 whose pkg-config file does not name fribidi, with libfribidi.a installed beside it: fribidi is added once.
  const fs::path fri = root / "fribidi" / "lib";
  write(fri / "libSDL3.a", "");
  write(fri / "libfribidi.a", "");
  write(fri / "pkgconfig" / "sdl3.pc", pc(fri, "-lm"));
  const auto with_fribidi = segarecomp_cli::sdl3_link_arguments(fri, root);
  int fribidi_count = 0;
  for (const auto &a : with_fribidi) fribidi_count += a == "-lfribidi" ? 1 : 0;
  expect(fribidi_count == 1 && contains(with_fribidi, "-lSDL3"), "a sibling static fribidi is linked exactly once");
  const auto already = segarecomp_cli::sdl3_link_arguments(stat, root);
  fribidi_count = 0;
  for (const auto &a : already) fribidi_count += a == "-lfribidi" ? 1 : 0;
  expect(fribidi_count == 1, "a dependency the pkg-config file already names is not duplicated");
  fs::remove_all(root);
  if (failures == 0) std::cout << "cli_sdl3_link_test: OK\n";
  return failures == 0 ? 0 : 1;
#endif
}
