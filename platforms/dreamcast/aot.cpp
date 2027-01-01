// dreamcast-aot: C11 of a disc's boot program.
//   dreamcast-aot DISC.chd OUTPUT-DIRECTORY [--units N] [--root ADDRESS]... [--roots FILE]
// --root names code the static search does not find; a run prints such an address when it stops. --roots reads them from a file, which
// may also hold lines `copy BASE SOURCE SIZE`: bytes of the program that it runs at another address.

#include <charconv>
#include <cstdio>
#include <fstream>

#include "disc.hpp"
#include "segarecomp/codegen/c11/sh4.hpp"

namespace {
int fail(const std::string &text) {
  std::fprintf(stderr, "dreamcast-aot: %s\n", text.c_str());
  return 1;
}
bool number(std::string_view text, std::uint32_t &value) {
  const bool hex = text.starts_with("0x");
  if (hex) text.remove_prefix(2);
  const auto r = std::from_chars(text.data(), text.data() + text.size(), value, hex ? 16 : 10);
  return r.ec == std::errc{} && r.ptr == text.data() + text.size();
}
}  // namespace

int main(int argc, char **argv) {
  if (argc < 3) return fail("usage: dreamcast-aot DISC.chd OUTPUT-DIRECTORY [--units N] [--root ADDRESS]... [--roots FILE]");
  constexpr std::uint32_t kBase = 0x8c010000;
  std::vector<std::uint32_t> roots{kBase};
  std::vector<segarecomp::sh4::Copy> copies;
  std::uint32_t units = 16;
  for (int i = 3; i + 1 < argc; i += 2) {
    const std::string_view option = argv[i];
    std::uint32_t value = 0;
    if (option == "--roots") {
      std::ifstream in(argv[i + 1]);
      if (!in) return fail("the file of roots cannot be read");
      for (std::string word; in >> word;) {
        if (word == "copy") {
          std::string base, source, size;
          segarecomp::sh4::Copy c;
          if (!(in >> base >> source >> size) || !number(base, c.base) || !number(source, c.source) || !number(size, c.size)) return fail("an invalid copy");
          copies.push_back(c);
          roots.push_back(c.base);
          continue;
        }
        if (!number(word, value)) return fail("an invalid root: " + word);
        roots.push_back(value);
      }
    } else if (!number(argv[i + 1], value)) return fail("an invalid number");
    else if (option == "--root") roots.push_back(value);
    else if (option == "--units" && value && value <= 256) units = value;
    else return fail("an unknown option");
  }
  const segarecomp::dreamcast::Disc disc(argv[1]);
  if (!disc.error.empty()) return fail(disc.error);
  const auto boot = disc.boot();
  if (!boot.error.empty()) return fail(boot.error);
  for (const auto &c : copies)
    if (c.source < kBase || c.source - kBase > boot.program.size() || c.size > boot.program.size() - (c.source - kBase) || ((c.base | c.source) & 3U)) return fail("a copy of something outside the program");
  const auto out = segarecomp::sh4::emit({boot.program, kBase, segarecomp::sha256_hex(boot.program), copies}, roots, true, units);
  const std::filesystem::path directory = argv[2];
  std::error_code ec;
  std::filesystem::create_directories(directory, ec);
  for (std::size_t k = 0; k < out.files.size(); ++k) {
    std::ofstream file(directory / ("program_" + std::to_string(k) + ".c"), std::ios::binary | std::ios::trunc);
    file << out.files[k];
    file.close();
    if (!file) return fail("the output cannot be written");
  }
  std::printf("%zu functions, %zu blocks, %zu instructions; %zu of %zu pointers were no code\n", out.functions, out.blocks, out.instructions, out.rejected, out.candidates);
  return 0;
}
