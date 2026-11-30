// SEG-144-T002: the bounded, DETERMINISTIC mutation runner of the fuzz targets (every host, no Clang needed). It is not a coverage-guided fuzzer: it replays each target's synthetic seeds and a
// fixed number of seeded mutations of them, so a CTest run is reproducible and a failure names the target, seed and iteration. The coverage-guided run is fuzz_libfuzzer.cpp (CI job `hardening`).
//
//   segarecomp_fuzz <repo-root> smoke [--iterations N] [--seed S] [--target NAME]   seeds must be accepted somewhere in each target; then N mutations per target
//   segarecomp_fuzz <repo-root> corpus <dir>                                        write the synthetic seed corpus, one directory per target (input of the libFuzzer runs)
//   segarecomp_fuzz <repo-root> replay <target> <file>...                           run recorded inputs (crash reproduction)
//
// The input being run is written to $SEGARECOMP_FUZZ_LAST (if set) before it runs, so a crash leaves its reproducer behind.
#include "fuzz_targets.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

using namespace segarecomp::fuzz;

namespace {

struct Rng {   // xorshift64*: the same sequence on every host
  std::uint64_t state;
  std::uint64_t next() { state ^= state >> 12U; state ^= state << 25U; state ^= state >> 27U; return state * 0x2545F4914F6CDD1DULL; }
  std::size_t below(std::size_t n) { return n == 0 ? 0 : static_cast<std::size_t>(next() % n); }
};

constexpr std::uint32_t kInteresting[] = {0, 1, 2, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0xFFFFFF, 0x1000000, 0x7FFFFFFF, 0x80000000U, 0xFFFFFFFFU};
constexpr const char *kTokens[] = {"\"", "\\", "{", "}", "[", "]", "[[", "]]", ",", ":", "=", "#", "\n", "\r\n", "..", "../", "/", "0x", "4294967296", "99999999999999999999", "null", "true",
                                   "#include ", "<stdio.h>", "?" "?=", "%:", "while true do end", "string.rep(\"x\", 1e9)", "free ", "org ", "@", "+", "-", "*", "\0\0"};

Bytes mutate(Rng &rng, const std::vector<Bytes> &seeds, std::size_t max_input) {
  Bytes data = seeds[rng.below(seeds.size())];
  const std::size_t steps = 1 + rng.below(6);
  for (std::size_t s = 0; s < steps; ++s) {
    const std::size_t at = rng.below(data.size() + 1);
    switch (rng.below(8)) {
      case 0: if (!data.empty()) data[rng.below(data.size())] ^= static_cast<std::uint8_t>(1U << rng.below(8)); break;
      case 1: if (!data.empty()) data[rng.below(data.size())] = static_cast<std::uint8_t>(rng.next()); break;
      case 2: {   // an interesting little-endian value of 1, 2 or 4 bytes
        const std::size_t width = std::size_t{1} << rng.below(3);
        std::uint32_t v = kInteresting[rng.below(std::size(kInteresting))];
        for (std::size_t i = 0; i < width && at + i < data.size(); ++i, v >>= 8U) data[at + i] = static_cast<std::uint8_t>(v);
        break;
      }
      case 3: {   // delete a run
        const std::size_t n = std::min(data.size() - at, 1 + rng.below(1 + data.size() / 4));
        data.erase(data.begin() + static_cast<std::ptrdiff_t>(at), data.begin() + static_cast<std::ptrdiff_t>(at + n));
        break;
      }
      case 4: {   // repeat a run
        if (data.empty()) break;
        const std::size_t from = rng.below(data.size()), n = std::min(data.size() - from, 1 + rng.below(64));
        const Bytes run(data.begin() + static_cast<std::ptrdiff_t>(from), data.begin() + static_cast<std::ptrdiff_t>(from + n));
        const std::size_t times = 1 + rng.below(rng.below(16) == 0 ? 64 : 3);
        for (std::size_t i = 0; i < times && data.size() < max_input; ++i) data.insert(data.begin() + static_cast<std::ptrdiff_t>(std::min(at, data.size())), run.begin(), run.end());
        break;
      }
      case 5: {   // insert a token
        const char *token = kTokens[rng.below(std::size(kTokens))];
        data.insert(data.begin() + static_cast<std::ptrdiff_t>(at), token, token + std::strlen(token));
        break;
      }
      case 6: data.resize(at); break;
      default: {   // splice with another seed
        const Bytes &other = seeds[rng.below(seeds.size())];
        const std::size_t from = rng.below(other.size() + 1);
        data.resize(at);
        data.insert(data.end(), other.begin() + static_cast<std::ptrdiff_t>(from), other.end());
        break;
      }
    }
  }
  if (data.size() > max_input) data.resize(max_input);
  return data;
}

void record(const Bytes &data) {
  const char *path = std::getenv("SEGARECOMP_FUZZ_LAST");
  if (path == nullptr || *path == '\0') return;
  std::ofstream(path, std::ios::binary | std::ios::trunc).write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
}

int usage() {
  std::fprintf(stderr, "usage: segarecomp_fuzz <repo-root> smoke [--iterations N] [--seed S] [--target NAME] | corpus <dir> | replay <target> <file>...\n");
  return 2;
}

}  // namespace

int main(int argc, char **argv) {
  if (argc < 3) return usage();
  const std::filesystem::path root = argv[1];
  const std::string command = argv[2];
  set_repo_root(root);
  if (command == "replay") {
    if (argc < 5) return usage();
    const Target *t = find_target(argv[3]);
    if (t == nullptr) return usage();
    (void)t->seeds(root);
    for (int i = 4; i < argc; ++i) {
      std::ifstream in(argv[i], std::ios::binary);
      if (!in) { std::fprintf(stderr, "cannot read %s\n", argv[i]); return 1; }
      const Bytes data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      t->run(data);
      std::printf("%s: %s (%s)\n", t->name, argv[i], last_accepted() ? "accepted" : "refused");
    }
    return 0;
  }
  if (command == "corpus") {
    if (argc != 4) return usage();
    for (const Target &t : targets()) {
      const std::filesystem::path dir = std::filesystem::path(argv[3]) / t.name;
      std::filesystem::create_directories(dir);
      std::size_t index = 0;
      for (const Bytes &seed : t.seeds(root))
        std::ofstream(dir / ("seed-" + std::to_string(index++)), std::ios::binary).write(reinterpret_cast<const char *>(seed.data()), static_cast<std::streamsize>(seed.size()));
      std::printf("%s: %zu synthetic seeds\n", t.name, index);
    }
    return 0;
  }
  if (command != "smoke") return usage();
  std::uint64_t iterations = 300, seed = 1;
  std::string only;
  for (int i = 3; i + 1 < argc; i += 2) {
    const std::string flag = argv[i];
    if (flag == "--iterations") iterations = std::strtoull(argv[i + 1], nullptr, 10);
    else if (flag == "--seed") seed = std::strtoull(argv[i + 1], nullptr, 10);
    else if (flag == "--target") only = argv[i + 1];
    else return usage();
  }
  if (!only.empty() && find_target(only) == nullptr) return usage();
  int failures = 0;
  for (const Target &t : targets()) {
    if (!only.empty() && only != t.name) continue;
    const std::vector<Bytes> seeds = t.seeds(root);
    if (seeds.empty()) { std::fprintf(stderr, "%s: no seeds\n", t.name); ++failures; continue; }
    std::size_t accepted_seeds = 0;
    for (const Bytes &s : seeds) {
      record(s);
      t.run(s);
      accepted_seeds += last_accepted() ? 1U : 0U;
      if (s.size() > t.max_input) { std::fprintf(stderr, "%s: a seed is larger than the target's input bound\n", t.name); ++failures; }
    }
    // A target whose seeds are all refused only exercises the first rejection: its seeds have drifted from the format.
    if (accepted_seeds == 0) { std::fprintf(stderr, "%s: no synthetic seed is accepted\n", t.name); ++failures; }
    Rng rng{(seed * 0x9E3779B97F4A7C15ULL) ^ 0xD1B54A32D192ED03ULL};   // then folded with the target name: each target has its own stream
    for (const char *c = t.name; *c != '\0'; ++c) rng.state = (rng.state ^ static_cast<std::uint8_t>(*c)) * 0x100000001B3ULL;
    std::uint64_t accepted = 0;
    for (std::uint64_t i = 0; i < iterations; ++i) {
      const Bytes data = mutate(rng, seeds, t.max_input);
      record(data);
      t.run(data);
      accepted += last_accepted() ? 1U : 0U;
    }
    std::printf("%s: %zu seeds (%zu accepted), %llu mutations (%llu accepted), seed %llu\n", t.name, seeds.size(), accepted_seeds, static_cast<unsigned long long>(iterations),
                static_cast<unsigned long long>(accepted), static_cast<unsigned long long>(seed));
    std::fflush(stdout);
  }
  return failures == 0 ? 0 : 1;
}
