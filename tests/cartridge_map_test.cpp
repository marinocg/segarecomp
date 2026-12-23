// ADR 0383: the strict cartridge recompilation map reader (libs/media cartridge_map.hpp) and the Genesis admission it feeds (recompilation_map_admission.hpp).
// Project-authored synthetic MC68000 bytes only.

#include "segarecomp/cartridge_map.hpp"
#include "segarecomp/machine/genesis/recompilation_map_admission.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace segarecomp;

int failures = 0;
void expect(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
  }
}

const std::string sha(64U, 'a');

std::string document(const std::string &roots = R"("0x300","0x400")", const std::string &platform = "genesis", const std::string &extra = {}, const std::string &source_sha = sha,
                     const std::string &size = "0x800", const std::string &evidence = "static-proven") {
  return R"({"format":"segarecomp-recompilation-map","schema":1,"platform":")" + platform + R"(","identity":{"cartridge":")" + sha +
         R"("},"provenance":{"tool":"test","tool_version":"1","human_reviewed":false,"evidence":")" + evidence + R"("},"sources":[{"id":"rom","kind":"cartridge","size":")" + size +
         R"(","sha256":")" + source_sha + R"("}],"code":[{"source":"rom","roots":[)" + roots + "]}]" + extra + "}";
}

void reader() {
  const auto good = cartridge_map::parse(document());
  expect(good.map && good.map->cartridge == sha && good.map->size == 0x800U && good.map->roots == std::vector<std::uint32_t>{0x300U, 0x400U} && good.map->evidence == "static-proven" &&
             !good.map->human_reviewed,
         "a well-formed map is read: " + good.error);
  const auto refused = [](const std::string &text, const std::string &why, const std::string &what) {
    const auto r = cartridge_map::parse(text);
    expect(!r.map && r.error.find(why) != std::string::npos, what + ": " + (r.map ? "accepted" : r.error));
  };
  refused(document(R"("0x400","0x300")"), "not sorted", "unsorted roots");
  refused(document(R"("0x300","0x300")"), "not sorted", "repeated roots");
  refused(document(R"("0x301")"), "odd", "an odd root");
  refused(document(R"("0x800")"), "outside", "a root past the end");
  refused(document(R"("0x0300")"), "canonical", "a leading zero");
  refused(document(R"("0x3AE")"), "canonical", "uppercase digits");
  refused(document(R"(768)"), "not a hexadecimal string", "a number instead of a string");
  refused(document(""), "one to", "no roots");
  refused(document(R"("0x300")", "saturn"), "not a map of a Genesis", "another console");
  refused(document(R"("0x300")", "genesis", R"(,"bytes":"00")"), "unknown member", "an unknown member (a map never carries bytes)");
  refused(document(R"("0x300")", "genesis", {}, std::string(64U, 'b')), "not the cartridge", "a source of another image");
  refused(document(R"("0x300")", "genesis", {}, sha, "0x801"), "unsupported size", "an odd size");
  refused(document(R"("0x300")", "genesis", {}, sha, "0x1000000"), "unsupported size", "a size no cartridge has");
  refused(document(R"("0x300")", "genesis", {}, sha, "0x800", "guessed"), "evidence", "an unknown evidence class");
  refused("{}", "format", "another document");
  refused("not json", "", "no JSON");
  refused(document() + " x", "", "trailing text");
}

std::vector<std::uint8_t> image_bytes() {
  std::vector<std::uint8_t> bytes(0x800U, 0U);
  const auto words = [&](std::uint32_t at, std::initializer_list<std::uint16_t> values) {
    for (const auto value : values) {
      bytes[at] = static_cast<std::uint8_t>(value >> 8U);
      bytes[at + 1U] = static_cast<std::uint8_t>(value);
      at += 2U;
    }
  };
  words(0x0U, {0x00FFU, 0xFE00U, 0x0000U, 0x0200U});  // SSP, reset PC
  words(0x78U, {0x0000U, 0x0300U});                  // IRQ6 -> $300
  words(0x200U, {0x4EB9U, 0x0000U, 0x0400U});        // JSR $400 (continuation $206)
  words(0x206U, {0x60FEU});                          // BRA.S *
  words(0x300U, {0x4E71U, 0x60FEU});                 // handler: NOP; BRA.S *
  words(0x400U, {0x4E71U, 0x4E75U});                 // callee: NOP; RTS
  words(0x600U, {0x4E71U, 0x4E71U, 0x4EF8U, 0x0700U});   // reached only through a computed jump: NOP; NOP; JMP $700.W
  words(0x700U, {0x4E71U, 0x4E75U});                 // its target
  return bytes;
}

struct Program {
  FrontendProgram program;
  std::vector<FrontendAnalysis::ImmutableRomAotEntry> entries;
};

Program program_with(bool alias, const std::vector<std::uint8_t> &image = image_bytes()) {
  auto program = make_genesis_bridge_startup_program(image, 0U, 0x200U, std::nullopt);
  Program out{*program, {}};
  (void)apply_genesis_immutable_rom_aot(out.program);
  if (alias) (void)apply_genesis_immutable_copy_alias(out.program, 0xFF0000U, 0x700U, 4U);
  const auto analysis = analyze_m68k_frontend(out.program);
  if (const auto *accepted = std::get_if<FrontendAnalysis>(&analysis)) out.entries = accepted->immutable_rom_aot_entries;
  else if (const auto *partial = std::get_if<FrontendPartialProgram>(&analysis)) out.entries = partial->accepted_prefix.immutable_rom_aot_entries;
  return out;
}

std::vector<std::uint32_t> addresses(const std::vector<FrontendAnalysis::ImmutableRomAotEntry> &entries) {
  std::vector<std::uint32_t> out;
  for (const auto &entry : entries) out.push_back(static_cast<std::uint32_t>(entry.decoded.provenance.source.address.value) & 0xFFFFFFU);
  std::sort(out.begin(), out.end());
  return out;
}

void admission() {
  const auto has = [](const std::vector<std::uint32_t> &set, std::uint32_t address) { return std::binary_search(set.begin(), set.end(), address); };
  auto program = program_with(false);
  const auto all = addresses(program.entries);
  const auto outcome = genesis_recompilation_map_admission(program.program, sha, std::vector<std::uint32_t>{0x600U}, {}, {}, program.entries);
  const auto kept = addresses(program.entries);
  expect(outcome.failure.empty() && outcome.universe == all.size() && outcome.k == kept.size() && kept.size() < all.size() && outcome.k_sha256.size() == 64U, "a root is admitted: " + outcome.failure);
  expect(has(kept, 0x200U) && has(kept, 0x206U) && has(kept, 0x300U) && has(kept, 0x400U), "reset, call continuation, interrupt vector and callee are kept without being named");
  expect(has(kept, 0x600U) && has(kept, 0x602U) && has(kept, 0x604U) && has(kept, 0x700U) && has(kept, 0x702U), "the root brings its whole fixed control flow");
  expect(!has(kept, 0x500U), "data nobody reaches is left out");
  expect(std::includes(all.begin(), all.end(), kept.begin(), kept.end()), "a map only ever leaves code out");
  const std::string line = genesis_recompilation_map_report_line(outcome, sha);
  expect(line.find("segarecomp: m68k admission: requested=optimized producer=recompilation_map fallback=0 reason=none map=" + sha + " roots=1 ") == 0U, "report line: " + line);

  // code the build emits without asking the map runs on at its open ends: kept although no root leads there
  auto open = program_with(false);
  const auto opened = genesis_recompilation_map_admission(open.program, sha, std::vector<std::uint32_t>{0x300U}, {}, std::vector<std::uint32_t>{0x600U}, open.entries);
  const auto with_open = addresses(open.entries);
  expect(opened.failure.empty() && opened.open_ends == 1U && opened.extra == 0U && has(with_open, 0x604U) && has(with_open, 0x702U), "an open end brings its fixed control flow");

  auto adjacent = program_with(false);
  expect(genesis_recompilation_map_admission(adjacent.program, sha, std::vector<std::uint32_t>{0x600U, 0x602U, 0x604U}, {}, {}, adjacent.entries).failure.empty() && addresses(adjacent.entries) == kept,
         "neighbouring roots are one range and change nothing");

  auto wrong = program_with(false);
  const auto before = addresses(wrong.entries);
  std::uint32_t hole = 0;
  for (std::uint32_t a = 0x200U; a < 0x800U; a += 2U) if (!has(before, a)) { hole = a; break; }
  if (hole != 0U) {
    const auto refused = genesis_recompilation_map_admission(wrong.program, sha, std::vector<std::uint32_t>{hole}, {}, {}, wrong.entries);
    expect(refused.failure == "root_not_an_instruction" && addresses(wrong.entries) == before, "a root that is no instruction start is refused and nothing is filtered: " + refused.failure);
  } else expect(false, "the fixture has an address that is no instruction start");

  auto hooked = program_with(false);
  const auto with_hook = genesis_recompilation_map_admission(hooked.program, sha, std::vector<std::uint32_t>{0x300U}, std::vector<std::uint32_t>{0x700U}, {}, hooked.entries);
  expect(with_hook.failure.empty() && with_hook.extra == 1U && has(addresses(hooked.entries), 0x700U), "a hook site is compiled although the map does not name it");

  // a mod changed the cartridge: the map of the original still names what the mod left alone, and what it wrote is compiled too
  const auto original = image_bytes();
  auto built = original;
  const auto put = [&](std::uint32_t at, std::initializer_list<std::uint8_t> bytes) { std::copy(bytes.begin(), bytes.end(), built.begin() + at); };
  put(0x606U, {0x05U, 0x00U});                          // JMP $700.W now jumps to the mod's own code
  put(0x500U, {0x4EU, 0x71U, 0x4EU, 0xF9U, 0x00U, 0x00U, 0x07U, 0x02U});   // NOP; JMP $702
  const std::vector<std::uint32_t> roots{0x300U, 0x600U, 0x700U};
  const auto rebased = genesis_recompilation_map_rebase(roots, original, built);
  expect(rebased.kept == std::vector<std::uint32_t>{0x300U, 0x700U} && rebased.changed_bytes == 7U, "roots away from the change stay required");
  for (const std::uint32_t candidate : {0x4F8U, 0x500U, 0x502U, 0x504U, 0x600U, 0x604U, 0x702U}) expect(has(rebased.candidates, candidate), "candidate " + std::to_string(candidate));
  expect(!has(rebased.candidates, 0x4F6U) && !has(rebased.candidates, 0x508U) && !has(rebased.candidates, 0x300U), "nothing else is a candidate");
  auto modded = program_with(false, built);
  const auto changed = genesis_recompilation_map_admission(modded.program, sha, rebased.kept, {}, {}, modded.entries, rebased.candidates);
  const auto with_mod = addresses(modded.entries);
  expect(changed.failure.empty() && changed.changed != 0U && has(with_mod, 0x500U) && has(with_mod, 0x502U) && has(with_mod, 0x600U) && has(with_mod, 0x702U), "the mod's code and the changed code are compiled: " + changed.failure);
  auto grown = original;
  grown.resize(0x900U);
  expect(genesis_recompilation_map_rebase(roots, original, grown).changed_bytes == 0x100U && genesis_recompilation_map_rebase(roots, original, original).candidates.empty(), "added bytes are changes; the same image has none");
  auto cut = original;
  cut.resize(0x700U);
  expect(genesis_recompilation_map_rebase(roots, original, cut).kept == std::vector<std::uint32_t>{0x300U, 0x600U}, "a root beyond a shorter image is not required");

  auto aliased = program_with(true);   // the build may add a work-RAM copy: the same map serves that emission too
  const auto second = genesis_recompilation_map_admission(aliased.program, sha, std::vector<std::uint32_t>{0x600U}, {}, {}, aliased.entries);
  expect(second.failure.empty() && has(addresses(aliased.entries), 0xFF0000U), "the copied routine stays available in work RAM: " + second.failure);
}

}  // namespace

int main() {
  reader();
  admission();
  if (failures != 0) return 1;
  std::cout << "cartridge_map_test passed\n";
  return 0;
}
