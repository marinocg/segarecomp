#pragma once
// Files the launcher opens through this helper are never inherited by a process it starts (SEG-153-T071). The launcher's own downloads and
// its write-then-rename files (library, settings, data location, installed patches and mod sets, imported ROMs, build metadata,
// Sega CD saves, catalog check copy, cover listing cache) use it.
//
// SDL3 starts Windows child processes with bInheritHandles = TRUE, and the C runtime opens files with inheritable handles by default. A file
// that is open while ANY child starts (a build, a cover or package download, a tool) is then also held open by that child, and Windows
// refuses to rename or delete it until the child exits. A verified catalog download could therefore not be moved into place while the
// Add game flow was fetching the new game's cover. POSIX gets the matching close-on-exec flag, so no descriptor leaks into a child either.
#include <cstddef>
#include <cstdio>
#include <filesystem>

namespace launcher {

enum class FileMode { read, write_truncate };

// Opens `path` in binary mode with a handle/descriptor no child process inherits. nullptr when it cannot be opened.
std::FILE *open_private_file(const std::filesystem::path &path, FileMode mode);

// Creates or truncates `path` and writes `size` bytes through open_private_file; true only when every byte was written, flushed and closed.
bool write_private_file(const std::filesystem::path &path, const void *data, std::size_t size);

// Whether a process started now would inherit this open file (tests).
bool file_inheritable(std::FILE *file);

}  // namespace launcher
