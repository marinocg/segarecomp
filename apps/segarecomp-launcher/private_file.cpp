#include "private_file.hpp"

#if defined(_WIN32)
#include <io.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace launcher {

std::FILE *open_private_file(const std::filesystem::path &path, FileMode mode) {
#if defined(_WIN32)
  // "N" = _O_NOINHERIT: the CRT creates the handle non-inheritable.
  return _wfopen(path.c_str(), mode == FileMode::read ? L"rbN" : L"wbN");
#else
  const int flags = mode == FileMode::read ? (O_RDONLY | O_CLOEXEC) : (O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC);
  const int fd = ::open(path.c_str(), flags, 0644);
  if (fd < 0) return nullptr;
  std::FILE *file = ::fdopen(fd, mode == FileMode::read ? "rb" : "wb");
  if (file == nullptr) ::close(fd);
  return file;
#endif
}

bool file_inheritable(std::FILE *file) {
  if (file == nullptr) return false;
#if defined(_WIN32)
  const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file)));
  DWORD flags = 0;
  return handle != INVALID_HANDLE_VALUE && GetHandleInformation(handle, &flags) != 0 && (flags & HANDLE_FLAG_INHERIT) != 0;
#else
  const int fd_flags = ::fcntl(::fileno(file), F_GETFD);
  return fd_flags >= 0 && (fd_flags & FD_CLOEXEC) == 0;
#endif
}

}  // namespace launcher
