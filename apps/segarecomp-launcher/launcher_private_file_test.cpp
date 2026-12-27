// SEG-153-T071: a file the launcher opens is never inherited by a process it starts.
//
// The defect: SDL3 starts Windows children with bInheritHandles = TRUE and the C runtime's files are inheritable by default, so a child
// started while the catalog download's partial file was open (the Add game flow fetches the new game's cover meanwhile) kept that file open,
// and Windows refused the rename of the verified download ("The verified download cannot be stored"). This test starts a long-lived child of
// its own through the same SDL process API while a file is open, closes the file in the parent and renames it while the child is alive.
//
//   launcher_private_file_test            run the checks (exit 0 = pass)
//   launcher_private_file_test --hold N   child mode: sleep N seconds and exit
#include "private_file.hpp"
#include "process_tree.hpp"

#include <SDL3/SDL.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
namespace {

int failures = 0;
void check(bool ok, const std::string &what) {
  std::printf("%s: %s\n", ok ? "ok" : "FAIL", what.c_str());
  if (!ok) ++failures;
}

// Starts `self --hold 4` the way the launcher starts every child (SDL_CreateProcessWithProperties, stdin null, stdout captured).
SDL_Process *start_holder(const std::string &self) {
  std::vector<const char *> argv = {self.c_str(), "--hold", "4", nullptr};
  SDL_PropertiesID props = SDL_CreateProperties();
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void *>(argv.data()));
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_Process *process = SDL_CreateProcessWithProperties(props);
  SDL_DestroyProperties(props);
  return process;
}

void stop_holder(SDL_Process *process) {
  if (process == nullptr) return;
  SDL_KillProcess(process, true);
  int code = 0;
  SDL_WaitProcess(process, true, &code);
  SDL_DestroyProcess(process);
}

// Writes `name` through `open_file`, starts a child while it is open, closes it, then moves it into place while the child still runs.
bool rename_while_child_runs(const fs::path &dir, const std::string &self, const std::string &name, std::FILE *(*open_file)(const fs::path &)) {
  const fs::path partial = dir / (name + ".partial"), final_path = dir / name;
  std::error_code ec;
  fs::remove(final_path, ec);
  std::FILE *file = open_file(partial);
  if (file == nullptr) return false;
  const char payload[] = "verified package bytes";
  std::fwrite(payload, 1, sizeof payload, file);
  SDL_Process *child = start_holder(self);   // e.g. the cover download the Add game flow starts while the package is downloading
  std::fclose(file);
  fs::rename(partial, final_path, ec);
  const bool renamed = !ec;
  stop_holder(child);
  fs::remove(partial, ec);
  fs::remove(final_path, ec);
  return child != nullptr && renamed;
}

std::FILE *open_private_write(const fs::path &path) { return launcher::open_private_file(path, launcher::FileMode::write_truncate); }

#if defined(_WIN32)
// The defect's own way of opening a file: an ordinary (inheritable) C runtime handle.
std::FILE *open_inheritable_write(const fs::path &path) { return _wfopen(path.c_str(), L"wb"); }
#endif

int starts = 0;
SDL_Process *refused_twice(SDL_PropertiesID props) {
  if (++starts > 2) return SDL_CreateProcessWithProperties(props);
  SDL_SetError("posix_spawn() failed: %s", "Bad file descriptor");
  return nullptr;
}
SDL_Process *always_refused(SDL_PropertiesID) { ++starts; SDL_SetError("posix_spawn() failed: %s", "Bad file descriptor"); return nullptr; }
SDL_Process *no_such_program(SDL_PropertiesID) { ++starts; SDL_SetError("posix_spawn() failed: %s", "No such file or directory"); return nullptr; }

// Starts `self --hold 0` and waits for it.
bool start_and_wait(const std::string &self, SDL_Process *(*create)(SDL_PropertiesID)) {
  std::vector<const char *> argv = {self.c_str(), "--hold", "0", nullptr};
  SDL_PropertiesID props = SDL_CreateProperties();
  SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, static_cast<void *>(argv.data()));
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_NULL);
  SDL_Process *process = launcher::start_process(props, create);
  SDL_DestroyProperties(props);
  if (process == nullptr) return false;
  int code = -1;
  const bool ok = SDL_WaitProcess(process, true, &code) && code == 0;
  SDL_DestroyProcess(process);
  return ok;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc == 3 && std::strcmp(argv[1], "--hold") == 0) {
    SDL_Delay(static_cast<Uint32>(std::atoi(argv[2])) * 1000U);
    return 0;
  }
  const std::string self = argv[0];
  const fs::path dir = fs::temp_directory_path() / ("segarecomp-private-file-test-" + std::to_string(static_cast<unsigned long long>(SDL_GetTicksNS())));
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) { std::printf("FAIL: cannot create %s\n", dir.string().c_str()); return 1; }

  // 0. A program still starts when another thread closes a file at that moment (macOS refuses the start then); other failures are reported at once.
  check(start_and_wait(self, refused_twice) && starts == 3, "a start refused for a closed file is tried again");
  starts = 0;
  check(!start_and_wait(self, always_refused) && starts == 20, "but not for ever");
  starts = 0;
  check(!start_and_wait(self, no_such_program) && starts == 1, "another failure is not tried again");
  {
    std::atomic<bool> stop{false};
    std::thread reader([&] {
      while (!stop.load()) {
        { const std::ifstream file(self, std::ios::binary); SDL_Delay(1); }   // an ordinary file, as a background read opens it
        SDL_Delay(2);
      }
    });
    int started = 0;
    for (int i = 0; i < 40; ++i) started += start_and_wait(self, nullptr) ? 1 : 0;
    stop.store(true);
    reader.join();
    check(started == 40, "programs start while another thread opens and closes files: " + std::to_string(started) + " of 40");
  }

  // 1. The handle/descriptor itself is never inheritable, for writing and for reading.
  std::FILE *w = launcher::open_private_file(dir / "a.bin", launcher::FileMode::write_truncate);
  check(w != nullptr, "open_private_file opens a file for writing");
  check(w != nullptr && !launcher::file_inheritable(w), "a written file is not inheritable by a child process");
  if (w != nullptr) { std::fputs("abc", w); std::fclose(w); }
  std::FILE *r = launcher::open_private_file(dir / "a.bin", launcher::FileMode::read);
  check(r != nullptr, "open_private_file opens a file for reading");
  char got[4] = {};
  check(r != nullptr && std::fread(got, 1, 3, r) == 3 && std::string(got, 3) == "abc", "the bytes written are read back");
  check(r != nullptr && !launcher::file_inheritable(r), "a read file is not inheritable by a child process");
  if (r != nullptr) std::fclose(r);
  check(launcher::open_private_file(dir / "missing.bin", launcher::FileMode::read) == nullptr, "a missing file is not opened");

  // 1b. write_private_file: exact bytes, an empty write creates an empty file, an unopenable path is refused.
  const std::string text = "library text\n";
  check(launcher::write_private_file(dir / "w.txt", text.data(), text.size()), "write_private_file writes a file");
  std::FILE *back = launcher::open_private_file(dir / "w.txt", launcher::FileMode::read);
  std::string read_back(text.size() + 1, '\0');
  const std::size_t n = back != nullptr ? std::fread(read_back.data(), 1, read_back.size(), back) : 0;
  if (back != nullptr) std::fclose(back);
  check(n == text.size() && read_back.compare(0, n, text) == 0, "write_private_file writes exactly the bytes given");
  check(launcher::write_private_file(dir / "empty.txt", nullptr, 0) && fs::is_regular_file(dir / "empty.txt") && fs::file_size(dir / "empty.txt") == 0,
        "an empty write creates an empty file");
  check(!launcher::write_private_file(dir / "no-such-dir" / "x.txt", text.data(), text.size()), "a file in a missing folder is refused");

  // 2. The reported flow: the verified download is moved into place while a child the launcher started meanwhile is still running.
  check(rename_while_child_runs(dir, self, "private.segapatch", open_private_write), "a private file is renamed while a child started during its write is running");

#if defined(_WIN32)
  // 3. Control: the same flow with an ordinary inheritable handle fails on Windows, so check 2 does detect the defect.
  check(!rename_while_child_runs(dir, self, "inheritable.segapatch", open_inheritable_write), "control: an inheritable file cannot be renamed while the child holds it (Windows)");
#endif

  fs::remove_all(dir, ec);
  std::printf("%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL", failures, failures == 1 ? "" : "s");
  return failures == 0 ? 0 : 1;
}
