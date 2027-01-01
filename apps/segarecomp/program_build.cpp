#include "program_build.hpp"

#include <algorithm>
#include <atomic>
#include <iostream>
#include <mutex>
#include <sstream>
#include <thread>

#include "process_run.hpp"
#include "sdl3_link.hpp"
#include "segarecomp/sha256.hpp"

namespace fs = std::filesystem;

namespace segarecomp_cli {
namespace {

constexpr const char *kViewerFoundation[] = {"sv_settings.c", "sv_layout.c", "sv_menu.c", "sv_rewind.c", "sv_state_store.c", "sv_state_service.c", "sv_input_state.c", "sv_input_diag.c", "sv_font.c", "sv_font_data.c", "sv_ui.c", "sv_host.c", "sv_pages.c", "sv_draw.c", "sv_canvas.c", "sv_canvas_view.c"};

// The C++ driver that goes with a C driver: `<zig> cc` -> `<zig> c++`, cc/gcc/clang -> c++/g++/clang++.
void resolve_cxx(BuildOptions &o) {
  if (!o.cxx.empty()) return;
  o.cxx_args = o.cc_args;
  o.cxx = o.cc;
  if (!o.cc_args.empty() && o.cc_args.front() == "cc") {
    o.cxx_args.front() = "c++";
    return;
  }
  const fs::path cc(o.cc);
  std::string name = cc.filename().string();
  for (const auto &[from, to] : {std::pair{"clang", "clang++"}, std::pair{"gcc", "g++"}, std::pair{"cc", "c++"}})
    if (const auto at = name.find(from); at != std::string::npos) {
      name.replace(at, std::string_view(from).size(), to);
      o.cxx = cc.has_parent_path() ? (cc.parent_path() / name).string() : name;
      return;
    }
}

#if defined(_WIN32)
constexpr const char *kExe = ".exe";
#else
constexpr const char *kExe = "";
#endif

}  // namespace

std::string read_text(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

std::span<const std::uint8_t> bytes_of(const std::string &text) { return {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()}; }
std::string sha_of(const std::string &text) { return segarecomp::sha256_hex(bytes_of(text)); }

std::string json_escape(const std::string &text) {
  std::string out;
  for (const char c : text) {
    const auto u = static_cast<unsigned char>(c);
    if (c == '"' || c == '\\') (out += '\\') += c;
    else out += u < 0x20 || u > 0x7e ? '?' : c;
  }
  return out;
}

bool parse_build_options(int argc, char **argv, int first, std::string_view input_key, BuildOptions &o) {
  if ((argc - first) % 2 != 0) return false;
  for (int i = first; i + 1 < argc; i += 2) {
    const std::string_view key = argv[i];
    const std::string value = argv[i + 1];
    if (key == input_key) o.input = value;
    else if (key == "--map") o.map = value;
    else if (key == "--output") o.output = fs::absolute(value);
    else if (key == "--runtime-dir") o.runtime_dir = value;
    else if (key == "--cache-dir") o.cache_dir = value;
    else if (key == "--cc") o.cc = value;
    else if (key == "--cc-arg") o.cc_args.push_back(value);
    else if (key == "--cxx") o.cxx = value;
    else if (key == "--cxx-arg") o.cxx_args.push_back(value);
    else if (key == "--link-arg") o.link_args.push_back(value);
    else if (key == "--sdl3-include") o.sdl3_include = value;
    else if (key == "--sdl3-lib") o.sdl3_lib = value;
    else if (key == "--viewer" && (value == "0" || value == "1")) o.viewer = value == "1";
    else if (key == "--jobs") o.jobs = static_cast<unsigned>(std::clamp(std::atoi(value.c_str()), 0, 256));
    else if (key == "--optimize" && value.size() == 1 && value[0] >= '0' && value[0] <= '3') o.optimize = value;
    else return false;
  }
  if (o.input.empty() || o.map.empty() || o.output.empty() || o.runtime_dir.empty() || o.cc.empty()) return false;
  return true;
}

ProgramBuilder::ProgramBuilder(const RuntimeSpec &spec, BuildOptions options) : o_(std::move(options)), spec_(spec) {
  if (o_.jobs == 0) o_.jobs = std::max(1U, std::thread::hardware_concurrency());
  resolve_cxx(o_);
}

int ProgramBuilder::run() {
  // Nothing the build writes may be one of its inputs.
  std::error_code ec;
  for (const fs::path &input : {o_.input, o_.map})
    for (const char *name : {"status.json", "build.log"})
      if (fs::equivalent(input, o_.output / name, ec)) {
        std::cout << "@result failed stage=setup message=an input file lies among the build's outputs" << std::endl;
        return 3;
      }
  fs::create_directories(o_.output, ec);
  if (o_.cache_dir.empty()) o_.cache_dir = o_.output / "objects";
  fs::create_directories(o_.cache_dir, ec);
  log_.open(o_.output / "build.log", std::ios::trunc);
  fs::remove(o_.output / "status.json", ec);
  const BuildResult failure = ec || !log_ ? BuildFailure{"setup", "cannot write to the output folder"} : build();
  std::ofstream status(o_.output / "status.json", std::ios::trunc);
  status << "{\"schema\":\"segarecomp." << spec_.name << ".build.v1\",\"status\":\"" << (failure ? "failed" : "ok") << "\"";
  if (failure) status << ",\"stage\":\"" << failure->stage << "\",\"message\":\"" << json_escape(failure->message) << "\"";
  else status << ",\"map\":\"" << sha_of(read_text(o_.map)) << "\",\"viewer\":" << (o_.viewer ? "true" : "false") << status_members();
  status << "}\n";
  if (failure) {
    log_ << failure->stage << ": " << failure->message << std::endl;
    std::cout << "@result failed stage=" << failure->stage << " message=" << failure->message << std::endl;
    return 3;
  }
  std::cout << "@result ok" << std::endl;
  return 0;
}

static void stage(const char *name, const char *state) { std::cout << "@stage " << name << ' ' << state << std::endl; }

BuildResult ProgramBuilder::build() {
  std::error_code ec;
  stage("analyze", "start");
  if (o_.viewer && spec_.display == nullptr) return BuildFailure{"setup", "this console has no window yet"};
  if (auto f = analyze()) return f;
  if (auto f = key_base()) return f;
  stage("analyze", "done");

  stage("generate", "start");
  const fs::path src = o_.output / "src";
  fs::remove_all(src, ec);
  fs::create_directories(src, ec);
  if (auto f = generate(src)) return f;
  std::vector<fs::path> units;
  for (const auto &entry : fs::directory_iterator(src))
    if (entry.path().extension() == ".c") units.push_back(entry.path());
  stage("generate", "done");

  stage("compile", "start");
  for (const char *name : spec_.units) units.push_back(o_.runtime_dir / name);
  if (o_.viewer)
    for (const char *name : kViewerFoundation) units.push_back(o_.runtime_dir / "libs/viewer/src" / name);
  std::sort(units.begin(), units.end());
  std::vector<fs::path> objects;
  if (auto f = compile(units, objects)) return f;
  stage("compile", "done");

  stage("link", "start");
  if (auto f = link(objects, o_.output / (std::string("program") + (o_.viewer ? "-viewer" : "") + kExe))) return f;
  stage("link", "done");
  fs::remove_all(src, ec);
  return std::nullopt;
}

// Compiler identity, flags and every runtime header: what an object depends on besides its own bytes.
BuildResult ProgramBuilder::key_base() {
  std::string material = std::string(spec_.cache_version) + "\n" + o_.cc + "\n" + o_.cxx + "\n" + o_.optimize + "\n";
  std::vector<std::string> version{o_.cc};
  if (!o_.cc_args.empty() && o_.cc_args.front() == "cc") version.push_back("cc");
  version.push_back("--version");
  if (run_process(version, o_.output / "cc-version.txt", {}, 60) != 0) return BuildFailure{"setup", "the C compiler cannot be run"};
  material += read_text(o_.output / "cc-version.txt");
  for (const char *a : spec_.c_flags) material += std::string("cflag ") + a + "\n";
  for (const auto &a : o_.cc_args) material += "arg " + a + "\n";
  for (const auto &a : o_.cxx_args) material += "cxxarg " + a + "\n";
  const auto digests = [&](std::span<const char *const> dirs) {
    std::vector<fs::path> headers;
    for (const char *dir : dirs) {
      std::error_code ec;
      for (fs::recursive_directory_iterator it(o_.runtime_dir / dir, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file() && (it->path().extension() == ".h" || it->path().extension() == ".hpp")) headers.push_back(it->path());
    }
    std::sort(headers.begin(), headers.end());
    std::string text;
    for (const auto &h : headers) text += fs::relative(h, o_.runtime_dir).generic_string() + " " + sha_of(read_text(h)) + "\n";
    return text;
  };
  for (const char *name : spec_.units)
    if (!fs::exists(o_.runtime_dir / name)) return BuildFailure{"setup", std::string("the ") + spec_.name + " runtime sources were not found under the runtime folder"};
  material += digests(spec_.headers);
  constexpr const char *kViewer[] = {"libs/viewer/include", "libs/viewer/src"};
  viewer_key_ = digests(kViewer);   // only the runner and the viewer's own units depend on these
  key_base_ = sha_of(material);
  return std::nullopt;
}

BuildResult ProgramBuilder::compile(const std::vector<fs::path> &units, std::vector<fs::path> &objects) {
  objects.assign(units.size(), {});
  std::string shared;   // the generated headers every generated unit may include
  for (const auto &entry : fs::directory_iterator(o_.output / "src"))
    if (entry.path().extension() == ".h") shared += sha_of(read_text(entry.path())) + "\n";
  const std::string builder = sha_of(o_.output.string()).substr(0, 12) + "-";   // builds at the same time may share a cache
  const std::string display = spec_.display != nullptr ? std::string("-D") + spec_.display : "";
  std::atomic<std::size_t> next{0};
  std::mutex mutex;
  BuildResult failure;
  const auto worker = [&] {
    for (std::size_t i; (i = next.fetch_add(1)) < units.size();) {
      const fs::path &unit = units[i];
      const bool cxx = unit.extension() == ".cpp", generated = unit.parent_path() == o_.output / "src";
      const bool host = o_.viewer && (unit.filename() == "runner.cpp" || unit.parent_path() == o_.runtime_dir / "libs/viewer/src");
      std::string material = key_base_ + "\n" + unit.filename().string() + "\n" + sha_of(read_text(unit)) + "\n" + (generated ? shared : "");
      std::vector<std::string> command{cxx ? o_.cxx : o_.cc};
      const auto &driver = cxx ? o_.cxx_args : o_.cc_args;
      command.insert(command.end(), driver.begin(), driver.end());
      command.insert(command.end(), {cxx ? "-std=c++20" : "-std=c11", "-w", "-O" + o_.optimize});
      if (!cxx) {
          command.insert(command.end(), {"-fno-stack-protector", "-fno-asynchronous-unwind-tables"});
          command.insert(command.end(), spec_.c_flags.begin(), spec_.c_flags.end());
        }
      for (const char *dir : spec_.includes) command.push_back("-I" + (o_.runtime_dir / dir).string());
      for (const std::string &flag : unit_flags(unit.filename())) command.push_back(flag);
      if (host) {
        material += "\n" + viewer_key_ + (cxx ? display : "");
        for (const char *dir : {"libs/viewer/include", "libs/viewer/src"}) command.push_back("-I" + (o_.runtime_dir / dir).string());
        if (!o_.sdl3_include.empty()) command.push_back("-I" + o_.sdl3_include.string());
        if (cxx) command.push_back(display);
      }
      objects[i] = o_.cache_dir / (sha_of(material) + ".o");
      std::error_code ec;
      if (fs::exists(objects[i], ec)) continue;
      const fs::path partial = objects[i].string() + ".part" + builder + std::to_string(i), log = partial.string() + ".log";
      command.insert(command.end(), {"-c", unit.string(), "-o", partial.string()});
      const int code = run_process(command, log, {}, 1800);
      if (code == 0) fs::rename(partial, objects[i], ec);
      const std::string text = code == 0 ? std::string() : read_text(log);
      std::error_code ignored;
      fs::remove(log, ignored);
      if (code != 0 || ec) {
        std::lock_guard<std::mutex> lock(mutex);
        log_ << text << std::endl;
        if (!failure) failure = BuildFailure{"compile", "compiling " + unit.filename().string() + (code == kProcessTimedOut ? " timed out" : " failed")};
        next.store(units.size());
      }
    }
  };
  std::vector<std::thread> pool;
  for (unsigned n = 1; n < o_.jobs; ++n) pool.emplace_back(worker);
  worker();
  for (auto &t : pool) t.join();
  return failure;
}

BuildResult ProgramBuilder::link(const std::vector<fs::path> &objects, const fs::path &exe) {
  std::vector<std::string> command{o_.cxx};
  command.insert(command.end(), o_.cxx_args.begin(), o_.cxx_args.end());
  const fs::path list = exe.string() + ".rsp";   // a response file: a Windows command line is limited to 32,767 characters
  {
    std::ofstream out(list, std::ios::trunc);
    for (const auto &object : objects) out << '"' << object.generic_string() << "\"\n";
  }
  command.insert(command.end(), {"@" + list.generic_string(), "-o", exe.string()});
  if (o_.viewer) {
#if defined(_WIN32)
    if (!o_.sdl3_lib.empty()) command.push_back("-L" + o_.sdl3_lib.string());
    command.push_back("-lSDL3");
#else
    if (o_.sdl3_lib.empty()) command.push_back("-lSDL3");
    else
      for (auto &arg : segarecomp_cli::sdl3_link_arguments(o_.sdl3_lib, o_.output)) command.push_back(arg);
#endif
    command.insert(command.end(), o_.link_args.begin(), o_.link_args.end());
  }
#if !defined(_WIN32)
  command.push_back("-lm");
#endif
  const int code = run_process(command, o_.output / "link.log", {}, 900);
  std::error_code ec;
  fs::remove(list, ec);
  if (code != 0) {
    log_ << read_text(o_.output / "link.log") << std::endl;
    return BuildFailure{"link", "linking the program failed"};
  }
  fs::remove(o_.output / "link.log", ec);
  return std::nullopt;
}

int run_build(ProgramBuilder &builder) {
  try {
    return builder.run();
  } catch (const std::exception &e) {
    std::cout << "@result failed stage=build message=internal_error" << std::endl;
    std::cerr << "internal error: " << e.what() << '\n';
    return 3;
  }
}

}  // namespace segarecomp_cli
