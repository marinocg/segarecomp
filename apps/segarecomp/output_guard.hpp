#pragma once

// The CLI's input-protection rules for outputs (SEG-136, SEG-141): an output must never be an input, whatever path, link or alias names it.
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace segarecomp_cli {

// True when the entry `path` would be created, removed or renamed over lies inside `folder` (links resolved; an unresolvable path counts as inside).
[[nodiscard]] bool lies_inside(const std::filesystem::path &path, const std::filesystem::path &folder);

// A build into `output` overwrites or removes fixed files and folders under it (the effective image first of all). The conflict, if any `inputs` entry (a file) is one of those files -- by the same or an
// equivalent path, a symbolic link or a hard link, in either direction -- or lies inside one of those folders. `extra_files` are further paths the build writes. Nothing is read or changed.
[[nodiscard]] std::optional<std::string> build_output_conflict(const std::filesystem::path &output, const std::vector<std::filesystem::path> &inputs, const std::vector<std::filesystem::path> &extra_files = {});

// The same rule for a build with its own layout (`sega-cd build`, ADR 0329): `files` and `trees` are the names, relative to `output`, of the files it writes or removes and of the folders it replaces or
// writes into. Beyond build_output_conflict, `output` is judged in its resolved form (what the build reaches once it has created the folders it was spelled through) and every entry already inside a
// tree is compared too: a hard link or link there would let a write that does not first remove the folder go through to an input. Nothing is read, created or changed.
[[nodiscard]] std::optional<std::string> layout_output_conflict(const std::filesystem::path &output, const std::vector<std::filesystem::path> &inputs, const std::vector<std::string> &files,
                                                               const std::vector<std::string> &trees);

// The fixed files a build writes or removes under its output folder.
[[nodiscard]] std::vector<std::filesystem::path> build_output_files(const std::filesystem::path &output);

}  // namespace segarecomp_cli
