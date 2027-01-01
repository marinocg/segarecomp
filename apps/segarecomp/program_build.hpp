#pragma once

// What every map-driven self-service build shares (`segarecomp 32x build`, `segarecomp dreamcast build`): the options, the compile with its object cache, the link,
// and the progress and status files. A console supplies its runtime's sources and the C of the title.

#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace segarecomp_cli {

struct BuildFailure {
  std::string stage, message;
};
using BuildResult = std::optional<BuildFailure>;

[[nodiscard]] std::string read_text(const std::filesystem::path &path);
[[nodiscard]] std::span<const std::uint8_t> bytes_of(const std::string &text);
[[nodiscard]] std::string sha_of(const std::string &text);
[[nodiscard]] std::string json_escape(const std::string &text);

struct BuildOptions {
  std::filesystem::path input, map, output, runtime_dir, cache_dir, sdl3_include, sdl3_lib;
  std::string cc, cxx, optimize = "2";
  std::vector<std::string> cc_args, cxx_args, link_args;
  bool viewer = false;
  unsigned jobs = 0;
};
// Reads `--key value` pairs from argv[first]; `input_key` names the option for the title. False for anything unknown or missing.
[[nodiscard]] bool parse_build_options(int argc, char **argv, int first, std::string_view input_key, BuildOptions &options);

struct RuntimeSpec {
  const char *name;           // of the console, as the command names it
  const char *cache_version;
  std::span<const char *const> units, includes, headers;  // relative to the runtime folder. headers: folders whose headers every object depends on
  const char *display;        // the define that gives the runner a window, or null where there is none
  std::span<const char *const> c_flags;                    // for every C unit
};

class ProgramBuilder {
 public:
  ProgramBuilder(const RuntimeSpec &spec, BuildOptions options);
  virtual ~ProgramBuilder() = default;
  int run();  // the exit status

 protected:
  virtual BuildResult analyze() = 0;                                     // checks the title and the map
  virtual BuildResult generate(const std::filesystem::path &folder) = 0;  // writes the title's .c and .h files
  [[nodiscard]] virtual std::string status_members() const = 0;           // of status.json after a build: `,"name":value`...
  [[nodiscard]] virtual std::vector<std::string> unit_flags(const std::filesystem::path &) const { return {}; }  // by file name
  BuildOptions o_;

 private:
  BuildResult build();
  BuildResult key_base();
  BuildResult compile(const std::vector<std::filesystem::path> &units, std::vector<std::filesystem::path> &objects);
  BuildResult link(const std::vector<std::filesystem::path> &objects, const std::filesystem::path &exe);
  const RuntimeSpec &spec_;
  std::ofstream log_;
  std::string key_base_, viewer_key_;
};

// Runs a builder; a failure inside it is the exit status 3, as a refused title is.
int run_build(ProgramBuilder &builder);

}  // namespace segarecomp_cli
