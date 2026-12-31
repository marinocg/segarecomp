#include "sdl3_link.hpp"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <system_error>

#include "process_run.hpp"

namespace segarecomp_cli {
namespace fs = std::filesystem;

namespace {
std::vector<std::string> plain_arguments(const fs::path &lib) {
  std::vector<std::string> arguments{"-L" + lib.string(), "-lSDL3", "-lm"};
#ifdef _WIN32
  arguments.push_back("-lws2_32");   // ADR 0420: online play (sv_net.c)
#endif
  return arguments;
}

#ifndef _WIN32
bool has_shared_sdl3(const fs::path &lib) {
  std::error_code ec;
  for (fs::directory_iterator it(lib, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    if (name.rfind("libSDL3", 0) == 0 && (name.find(".so") != std::string::npos || name.find(".dylib") != std::string::npos)) return true;
  }
  return false;
}
#endif
}  // namespace

std::vector<std::string> sdl3_link_arguments(const fs::path &lib, const fs::path &scratch) {
  auto fallback = plain_arguments(lib);
#ifdef _WIN32
  (void)scratch;
  return fallback;
#else
  std::error_code ec;
  const fs::path pc_dir = lib / "pkgconfig";
  if (has_shared_sdl3(lib) || !fs::is_regular_file(lib / "libSDL3.a", ec) || !fs::is_regular_file(pc_dir / "sdl3.pc", ec)) return fallback;
  std::string search = pc_dir.string();
  if (const char *inherited = std::getenv("PKG_CONFIG_PATH"); inherited != nullptr && inherited[0] != '\0') search += std::string(":") + inherited;
  const fs::path log = scratch / "sdl3-pkg-config.log";
  if (run_process({"pkg-config", "--static", "--libs", "sdl3"}, log, {{"PKG_CONFIG_PATH", search}}, 20) != 0) return fallback;
  std::ifstream answer(log);
  std::vector<std::string> arguments{"-L" + lib.string()};   // the explicitly selected folder stays the first (primary) link-search location
  bool names_sdl3 = false;
  for (std::string token; answer >> token;) {
    if (token == "-framework") {   // a macOS static link: the framework name is the next token
      std::string name;
      if (!(answer >> name)) return fallback;
      arguments.push_back(token);
      arguments.push_back(name);
    } else if (token.rfind("-l", 0) == 0 || token.rfind("-L", 0) == 0 || token.rfind("-Wl,", 0) == 0 || token == "-pthread") {
      names_sdl3 = names_sdl3 || token == "-lSDL3";
      if (token != arguments.front()) arguments.push_back(token);
    } else {
      return fallback;   // anything unexpected (a diagnostic, a path): do not guess
    }
  }
  if (!names_sdl3) return fallback;
  // The vcpkg SDL3 links the installed fribidi statically for its text shaping; if the package's pkg-config file does not name it, add it when the
  // static library sits next to libSDL3.a (the same folder the build was told to use).
  bool has_fribidi = false;
  for (const auto &a : arguments) has_fribidi = has_fribidi || a == "-lfribidi";
  if (!has_fribidi && fs::is_regular_file(lib / "libfribidi.a", ec)) arguments.push_back("-lfribidi");
  return arguments;
#endif
}

}  // namespace segarecomp_cli
