// Finding a disc's code without a map (ADR 0424): authored programs only.
extern "C" {
#include "machine.h"
}
#include "automap.hpp"
#include <cstdio>
#include <cstring>

extern "C" sh2_stop sh2_run(sh2_state *, uint64_t) { return SH2_MISSING; }
extern "C" sh2_stop sh2_burst(sh2_state *, sh2_span *) { return SH2_MISSING; }

using namespace segarecomp;
using namespace segarecomp::saturn;

static int failures;
#define CHECK(cond)                                                                                \
  do {                                                                                             \
    if (!(cond)) {                                                                                 \
      std::printf("FAIL line %d: %s\n", __LINE__, #cond);                                          \
      ++failures;                                                                                  \
    }                                                                                              \
  } while (0)

using Bytes = std::vector<uint8_t>;
static void words(Bytes &out, std::initializer_list<unsigned> list) {
  for (auto w : list)
    out.push_back(static_cast<uint8_t>(w >> 8)), out.push_back(static_cast<uint8_t>(w));
}
static bool has(const std::vector<uint32_t> &v, uint32_t x) {
  return std::find(v.begin(), v.end(), x) != v.end();
}
// STS.L PR,@-R15 / five NOPs / LDS.L @R15+,PR / RTS / NOP
static void function(Bytes &out) { words(out, {0x4f22, 9, 9, 9, 9, 9, 0x4f26, 0x000b, 9}); }

static void code() {
  Bytes b;
  function(b); // 0
  words(b, {0xffff, 0xffff, 0xffff});
  function(b); // 0x18: beside data no instruction begins with
  words(b, {0, 0, 0, 0, 0});
  const auto stubs = static_cast<uint32_t>(b.size()); // behind padding: RTS/NOP and RTS/MOV #1,R0
  CHECK(!(stubs & 3));
  words(b, {0x000b, 9, 0x000b, 0xe001});
  const auto torn = static_cast<uint32_t>(b.size());
  words(b, {0x4f22, 9, 9, 9, 9, 9, 9, 0xffff}); // begins like a function and does not end like one
  CodeFinder finder(b);
  const auto found = finder.find({});
  CHECK(has(found.roots, 0) && has(found.roots, 0x18));
  CHECK(has(found.roots, stubs) && has(found.roots, stubs + 4));
  CHECK(!has(found.roots, torn) && found.functions == 2);
  CHECK(std::is_sorted(found.roots.begin(), found.roots.end()));
  CodeFinder again(b);
  CHECK(again.find({}).roots == found.roots);
  // A module's first instruction need not look like a compiler's.
  Bytes module;
  words(module, {0xe001, 0xe102, 0xe203, 0x000b, 9, 0xffff});
  function(module);
  CodeFinder entered(module);
  CHECK(has(entered.find({}).roots, 0));
}

static void place() {
  // Six functions and a table of their addresses at 0x6040000: nothing else says where it goes.
  Bytes b;
  for (int k = 0; k < 6; ++k) {
    function(b);
    for (int n = 0; n < 1 + 2 * k; ++n)
      words(b, {0xffff}); // the gaps differ, so that one base alone fits all
    if (b.size() & 2)
      words(b, {0xffff});
  }
  std::vector<uint32_t> starts;
  for (uint32_t at = 0; at + 2 <= b.size(); at += 2)
    if (b[at] == 0x4f && b[at + 1] == 0x22)
      starts.push_back(at);
  for (auto s : starts)
    words(b, {0x0604, s});
  CodeFinder finder(b);
  const auto found = finder.find({});
  CHECK(found.base && *found.base == 0x6040000);
}

static void breadth() {
  Bytes b;
  // BRA over a slot nobody else reaches: the slot comes along, and data alone does not.
  words(b, {0xa001, 0xe001, 0xffff, 0x000b, 9, 0xffff});
  std::vector<uint32_t> all;
  broaden(b, all);
  CHECK(has(all, 0) && has(all, 2) && has(all, 6) && has(all, 8));
  CHECK(!has(all, 4) && !has(all, 10));
}

static void twins() {
  // Two files with the same routine: either runs it. One that did not compile the PC is passed
  // over.
  static uint8_t low[SAT_SIZE], high[SAT_SIZE], first[128], second[128];
  for (unsigned k = 0; k < 128; ++k)
    first[k] = second[k] = static_cast<uint8_t>(k * 7 + 1);
  second[0] ^= 1; // one byte apart, so the first matches further
  std::memcpy(high + 0x4000, first, sizeof first);
  sat_dynamic images[] = {{3, 128, second}, {4, 128, first}, {5, 128, first}};
  uint32_t image = 0, base = 0;
  CHECK(sat_identify(images, 3, low, high, 0x6004040, nullptr, nullptr, 0, &image, &base) == 1);
  CHECK(image == 4 && base == 0x6004000);
  const uint32_t tried[] = {4, 5}, bases[] = {0x6004000, 0x6004000};
  CHECK(sat_identify(images, 3, low, high, 0x6004040, tried, bases, 1, &image, &base) == 1 &&
        image == 5);
  CHECK(sat_identify(images, 3, low, high, 0x6004040, tried, bases, 2, &image, &base) == 1 &&
        image == 3);
  high[0x4040] ^= 1;
  CHECK(!sat_identify(images, 3, low, high, 0x6004040, nullptr, nullptr, 0, &image, &base));
}

static void driver() {
  Bytes b(0x600);
  const auto put = [&](size_t at, uint32_t v) {
    for (int k = 0; k < 4; ++k)
      b[at + static_cast<size_t>(k)] = static_cast<uint8_t>(v >> (24 - 8 * k));
  };
  put(0, 0xa000);
  put(4, 0x100);
  for (uint32_t at = 8; at < 0x30; at += 4)
    put(at, 0x500);
  for (uint32_t at = 0x100; at < 0x400; at += 2)
    b[at] = 0x4e, b[at + 1] = 0x71; // NOP
  b[0x400] = 0x60, b[0x401] = 0xfe; // BRA to itself
  b[0x500] = 0x4e, b[0x501] = 0x73; // RTE
  CHECK(automap::sound_driver(b));
  auto other = b;
  other[0x501] = 0x75; // RTS: no handler ever returns
  CHECK(!automap::sound_driver(other));
  other = b;
  other[7] = 1; // an odd entry
  CHECK(!automap::sound_driver(other));
  CHECK(!automap::sound_driver(std::span(b).first(0x200)));
}

// A module too small for a compiler's marks: it begins where it is entered and names Work RAM.
static void small() {
  Bytes file(96);
  const uint8_t jump[] = {0xd4, 1,    0xd3, 2,    0x43, 0x2b, 0,    9,
                          0x06, 0x0b, 0x0b, 0x3c, 0x06, 0x02, 0x82, 0x14};
  std::copy(std::begin(jump), std::end(jump), file.begin());
  const auto found = CodeFinder(file).find({});
  CHECK(found.opens && found.roots == std::vector<uint32_t>{0} && found.instructions == 3);
  file[8] = 0x46, file[12] = 0x46; // names nothing: data
  CHECK(!CodeFinder(file).find({}).opens && CodeFinder(file).find({}).roots.empty());
}

// A routine reads the text behind its call and returns behind that. No guess gets past it, but a
// place execution entered is code up to there.
static void behind_a_call() {
  Bytes file;
  words(file, {0x8901, 0xe001, 0x420b, 0xe510, 0xffff, 0x4c49, 9, 9}); // BT over MOV, JSR @R2
  CHECK(!CodeFinder(file).find({}).opens && CodeFinder(file).entered(0).roots.empty());
  CHECK((runs_from(file, 0) == std::vector<uint32_t>{0, 2, 4, 6}));
  CHECK(runs_from(file, 1).empty() && runs_from(file, 8).empty() && runs_from(file, 99).empty());
  std::vector<uint32_t> offsets;
  broaden(file, offsets);
  CHECK((offsets == std::vector<uint32_t>{0, 2, 4, 6}));
}

// A program no file holds, beside one that is known and behind nothing (ADR 0424).
static void met() {
  Bytes file(0x2000);
  for (size_t k = 0; k < file.size(); ++k)
    file[k] = static_cast<uint8_t>(k * 5 + k / 256 * 3 + 1);
  KnownCode known;
  known.add(file);
  Found one{false, SAT_HIGH + 0x8010, SAT_HIGH, Bytes(SAT_SIZE)};
  std::copy(file.begin(), file.end(), one.bytes.begin() + 0x4000);
  const auto at = [&](size_t offset) {
    return one.bytes.begin() + static_cast<std::ptrdiff_t>(offset);
  };
  const uint8_t code[] = {0x4f, 0x22, 0xe0, 1,    0x60, 0x03, 0x60, 0x03,
                          0x60, 0x03, 0x4f, 0x26, 0,    0x0b, 0,    9};
  std::copy(std::begin(code), std::end(code), at(0x8010));
  std::copy_n(file.begin(), 0x80, at(0x8020)); // a library both carry
  std::copy(std::begin(code), std::end(code), at(0x80a0));
  const auto module = known.module(one);
  CHECK(module && module->base == SAT_HIGH + 0x8010 && module->bytes.size() == 0x110);
  CHECK(module && !module->roots.empty() && module->roots[0] == 0);
  one.pc = SAT_HIGH + 0x4100; // in the file
  CHECK(!known.module(one));
  one.pc = SAT_HIGH + 0x20000; // nothing
  CHECK(!known.module(one));

  const auto folder = std::filesystem::temp_directory_path() / "saturn_discover_test.found";
  std::filesystem::remove_all(folder);
  CHECK(write_found(folder, false, SAT_HIGH + 0x8010, SAT_HIGH, one.bytes));
  CHECK(write_found(folder, false, SAT_HIGH + 0x8010, SAT_HIGH, one.bytes)); // the same stop again
  CHECK(write_found(folder, false, SAT_HIGH + 0x8220, SAT_HIGH, one.bytes));
  auto kept = read_found_folder(folder);
  CHECK(kept.size() == 2 && kept[0].pc == SAT_HIGH + 0x8010 && kept[0].bytes == one.bytes);
  std::filesystem::resize_file(found_path(folder, 0), 1000); // damaged
  {
    std::fstream(found_path(folder, 1), std::ios::binary | std::ios::in | std::ios::out)
        .seekp(12)
        .put(1);
  } // an odd PC
  CHECK(read_found_folder(folder).empty());
  std::filesystem::remove_all(folder);
}

// A program that changed words of its own code: its memory is still that file.
static void patched() {
  Bytes file(0x1000);
  uint32_t x = 1;
  for (auto &v : file)
    x = x * 1103515245u + 12345u, v = static_cast<uint8_t>(x >> 16);
  Bytes memory(0x4000);
  std::copy(file.begin(), file.end(), memory.begin() + 0x2000);
  memory[0x2801] ^= 0xff, memory[0x2900] ^= 0xff;
  CHECK(automap::placed_in(file, memory, 0x2800) == 0x800u);
  CHECK(automap::placed_in(file, memory, 0x2000) == 0u &&
        automap::placed_in(file, memory, 0x2ffe) == 0xffeu);
  CHECK(!automap::placed_in(file, memory, 0) &&
        !automap::placed_in(file, memory, 0x3ffe)); // nothing there
  CHECK(!automap::placed_in(Bytes{}, memory, 0x2800) && !automap::placed_in(file, Bytes(2), 0));
  for (size_t k = 0x2700; k < 0x2a00; k += 6)
    memory[k] ^= 0xff; // another program
  CHECK(!automap::placed_in(file, memory, 0x2800));
  const auto v = automap::variants_of({{4, {9, 11}}, {8, {9}}});
  CHECK(v.size() == 2 && v[0].address == 4 && v[0].values == (std::vector<uint32_t>{9, 11}));
}

static void areas() {
  CHECK(area_fits("JTU       ", 1) && area_fits("JTU       ", 4) && !area_fits("E         ", 4));
  CHECK(!area_fits("          ", 1) && !area_fits("JTU", 0) && !area_fits("JTU", 3) &&
        !area_fits("JTU", 99));
}

int main() {
  code();
  place();
  breadth();
  twins();
  driver();
  small();
  behind_a_call();
  met();
  patched();
  areas();
  if (!failures)
    std::puts("saturn_discover_test ok");
  return failures != 0;
}
