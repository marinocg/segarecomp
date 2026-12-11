#include "output_guard.hpp"

#include <system_error>

namespace segarecomp_cli {

namespace fs = std::filesystem;

bool lies_inside(const fs::path &path, const fs::path &folder) {
  std::error_code ec;
  const fs::path absolute = fs::absolute(path, ec);
  if (ec) return true;
  const fs::path parent = fs::weakly_canonical(absolute.parent_path(), ec);   // where the entry itself is created, removed or renamed over
  if (ec) return true;
  const fs::path resolved = fs::weakly_canonical(absolute, ec);               // where a final link points
  if (ec) return true;
  for (const fs::path &entry : {parent / absolute.filename(), resolved})
    for (fs::path at = entry.parent_path(); !at.empty(); at = at.parent_path()) {
      std::error_code same;
      if (fs::equivalent(at, folder, same) && !same) return true;
      if (at == at.parent_path()) break;
    }
  return false;
}

std::vector<fs::path> build_output_files(const fs::path &output) {
  return {output / "input" / "effective.rom", output / "build.log", output / "status.json", output / "set-build.log", output / "generated.c", output / "compiler-version.tmp", output / "game", output / "game.exe"};
}

std::optional<std::string> build_output_conflict(const fs::path &output, const std::vector<fs::path> &inputs, const std::vector<fs::path> &extra_files) {
  std::vector<fs::path> files = build_output_files(output);
  files.insert(files.end(), extra_files.begin(), extra_files.end());
  for (const fs::path &input : inputs) {
    std::error_code ec;
    if (input.empty() || !fs::exists(input, ec)) continue;
    for (const fs::path &file : files) {
      std::error_code exists_error, same_error;
      if (fs::exists(file, exists_error) && fs::equivalent(file, input, same_error) && !same_error)
        return "the build output " + file.lexically_relative(output).generic_string() + " is the same file as an input; refusing to overwrite or remove it";
    }
    for (const char *tree : {"obj", "generated", "generated-z80", "set-mod", "sms-mod", "native-mod", "native", "luau", "hooks", "mod-assets"}) {
      std::error_code tree_error;
      if (fs::exists(output / tree, tree_error) && lies_inside(input, output / tree))
        return std::string("an input lies inside the build folder ") + tree + ", which the build replaces; use another output folder or move the input";
    }
  }
  return std::nullopt;
}

std::optional<std::string> layout_output_conflict(const fs::path &output, const std::vector<fs::path> &inputs, const std::vector<std::string> &files, const std::vector<std::string> &trees) {
  std::error_code ec;
  const fs::path absolute = fs::absolute(output, ec);
  const fs::path root = ec ? fs::path() : fs::weakly_canonical(absolute, ec);
  if (ec || root.empty()) return std::string("the output folder path cannot be resolved");
  const auto same_file = [](const fs::path &a, const fs::path &b) {
    std::error_code exists_error, same_error;
    return fs::exists(a, exists_error) && fs::equivalent(a, b, same_error) && !same_error;
  };
  std::vector<fs::path> present;
  for (const fs::path &input : inputs) {
    std::error_code missing;
    if (!input.empty() && fs::exists(input, missing)) present.push_back(input);
  }
  for (const fs::path &input : present)
    for (const std::string &name : files)
      if (same_file(root / name, input)) return "the build output " + name + " is the same file as an input; refusing to overwrite or remove it";
  for (const std::string &name : trees) {
    const fs::path tree = root / name;
    std::error_code absent;
    if (!fs::exists(tree, absent)) continue;
    const std::string inside = "an input lies inside, or is reached through, the build folder " + name + ", which the build replaces or writes into; use another output folder or move the input";
    for (const fs::path &input : present)
      if (lies_inside(input, tree)) return inside;
    std::error_code walk;
    for (fs::recursive_directory_iterator it(tree, walk), end; !walk && it != end; it.increment(walk)) {   // folder links are listed, never followed
      std::error_code kind;
      const bool folder = it->is_directory(kind), link = it->is_symlink(kind);
      for (const fs::path &input : present)
        if (folder ? link && lies_inside(input, it->path()) : same_file(it->path(), input)) return inside;
    }
    if (walk) return "the build folder " + name + " cannot be inspected";
  }
  return std::nullopt;
}

}  // namespace segarecomp_cli
