// SEG-148-T003 (ADR 0328): the code-eligibility rules over hand-written evidence, for the cases a synthetic build does not produce (a contradicted boot contract, sub and main extents sharing disc
// bytes, one disc range admitted at two addresses). The end-to-end route over real build evidence is tests/mod_disc_code_test.py.
#include "segarecomp/mod_disc.hpp"
#include "segarecomp/sha256.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
using namespace segarecomp::mod;
int failures = 0;

void expect(const DiscSpan &span, const DiscEvidence &evidence, const std::string &want, const char *label) {
  DiscPlan plan;
  plan.ok = true;
  plan.spans = {span};
  const auto r = check_disc_eligibility(plan, segarecomp::DiscImage{}, evidence);
  const std::string got = r ? r->code : std::string("ok");
  if (got != want) {
    std::printf("FAIL %s: want %s, got %s\n", label, want.c_str(), got.c_str());
    ++failures;
  }
}
// A project-authored cooked disc: an ISO9660 volume with one file, "STAGE.BIN;1" (4096 bytes at sector 20).
segarecomp::DiscLoadResult stage_disc(const std::filesystem::path &dir) {
  std::vector<std::uint8_t> track(40U * 2048U, 0U);
  const auto both = [&](std::size_t at, std::uint32_t v, unsigned n) {
    for (unsigned i = 0; i < n; ++i) { track[at + i] = static_cast<std::uint8_t>(v >> (8U * i)); track[at + n + i] = static_cast<std::uint8_t>(v >> (8U * (n - 1U - i))); }
  };
  const auto record = [&](std::size_t at, std::uint32_t lba, std::uint32_t size, unsigned flags, const std::string &name) {
    const std::size_t length = 33U + name.size() + ((name.size() & 1U) == 0U ? 1U : 0U);
    track[at] = static_cast<std::uint8_t>(length);
    both(at + 2U, lba, 4U); both(at + 10U, size, 4U); track[at + 25U] = static_cast<std::uint8_t>(flags); both(at + 28U, 1U, 2U);
    track[at + 32U] = static_cast<std::uint8_t>(name.size());
    for (std::size_t i = 0; i < name.size(); ++i) track[at + 33U + i] = static_cast<std::uint8_t>(name[i]);
    return at + length;
  };
  const std::size_t pvd = 16U * 2048U;
  track[pvd] = 1U;
  for (unsigned i = 0; i < 5U; ++i) track[pvd + 1U + i] = static_cast<std::uint8_t>("CD001"[i]);
  track[pvd + 6U] = 1U;
  both(pvd + 80U, 40U, 4U); both(pvd + 120U, 1U, 2U); both(pvd + 124U, 1U, 2U); both(pvd + 128U, 2048U, 2U);
  record(pvd + 156U, 18U, 2048U, 2U, std::string(1, '\0'));
  track[pvd + 881U] = 1U;
  track[17U * 2048U] = 255U;
  for (unsigned i = 0; i < 5U; ++i) track[17U * 2048U + 1U + i] = static_cast<std::uint8_t>("CD001"[i]);
  track[17U * 2048U + 6U] = 1U;
  std::size_t at = record(18U * 2048U, 18U, 2048U, 2U, std::string(1, '\0'));
  at = record(at, 18U, 2048U, 2U, std::string(1, '\1'));
  record(at, 20U, 4096U, 0U, "STAGE.BIN;1");
  std::filesystem::create_directories(dir);
  std::ofstream(dir / "track01.bin", std::ios::binary).write(reinterpret_cast<const char *>(track.data()), static_cast<std::streamsize>(track.size()));
  std::ofstream(dir / "disc.cue", std::ios::binary) << "FILE \"track01.bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n";
  return segarecomp::load_cue_disc(dir / "disc.cue");
}

// ADR 0361 over a real named file: what the file-first route adds, and the static and dynamic evidence that overrules it.
void named_file_cases() {
  const auto dir = std::filesystem::temp_directory_path() / "segarecomp-eligibility-stage";
  const auto loaded = stage_disc(dir);
  if (!loaded.disc) {
    std::printf("FAIL the synthetic disc loads\n");
    ++failures;
    return;
  }
  const segarecomp::DiscImage &disc = *loaded.disc;
  const std::uint64_t first = 20U * 2048U;
  DiscSpan s{first + 2U, 2U, 0x200002U, true, "patch"};
  s.iso_file = "/STAGE.BIN;1";
  const std::vector<std::uint8_t> stage(4096U, 0U);
  const DiscFileImage compiled{first, 4096U, segarecomp::sha256_hex(stage), 8U};
  const auto run = [&](const DiscEvidence &evidence, const std::string &want, std::size_t bound, const char *label) {
    DiscPlan plan;
    plan.ok = true;
    plan.spans = {s};
    std::vector<DiscFileBind> binds;
    const auto r = check_disc_eligibility(plan, disc, evidence, &binds);
    const std::string got = r ? r->code : std::string("ok");
    if (got != want || (!r && (binds.size() != bound || (bound != 0U && binds[0].base != 0x200000U)))) {
      std::printf("FAIL %s: want %s with %zu binding(s), got %s with %zu (%s)\n", label, want.c_str(), bound, got.c_str(), binds.size(), r ? r->message.c_str() : "");
      ++failures;
    }
  };
  run({{}, {}, {compiled}}, "ok", 1U, "a compiled file is eligible, bound at the declared base");
  run({{}, {}, {}}, "unsupported_code_class:not_disc_proven", 0U, "a file nothing compiled");
  run({{}, {}, {{first, 4096U, compiled.sha256, 0U}}}, "unsupported_code_class:not_disc_proven", 0U, "an image with no body");
  run({{}, {}, {{first, 4096U, std::string(64U, '0'), 8U}}}, "unsupported_code_class:not_disc_proven", 0U, "an image of other bytes");
  run({{{"main", "resolved", first, 4096U, 0x200000U}}, {}, {compiled}}, "ok", 0U, "an extent that proves the declared address needs no binding");
  run({{{"main", "resolved", first, 4096U, 0x210000U}}, {}, {compiled}}, "unsupported_code_class:not_disc_proven", 0U, "static evidence of another address overrules the file image");
  run({{{"sub", "resolved", first, 4096U, 0x80000U}}, {}, {compiled}}, "unsupported_code_class:sub_m68k", 0U, "static sub evidence overrules the file image");
  run({{}, {{"main", "produced", 0x200000U, 4096U}}, {}}, "unsupported_code_class:dynamic", 0U, "only produced code at the address: dynamic");
  run({{}, {{"main", "produced", 0x200000U, 4096U}}, {compiled}}, "ok", 1U, "a RAM range that also held produced code does not hide the file: the binding still verifies live bytes at run time");
  std::error_code ec;
  std::filesystem::remove_all(dir, ec);
}
}  // namespace

int main() {
  named_file_cases();
  const DiscSpan code{0x400, 4, 0xFF0200, true, "patch"}, data{0x400, 4, 0, false, "edit"};
  const DiscProof boot{"main", "boot", 0x200, 0x1000, 0xFF0000}, contradicted{"main", "boot_contradicted", 0x200, 0x1000, 0xFF0000};
  const DiscProof sub{"sub", "static", 0x402, 2, 0x6000}, mirror{"main", "resolved", 0x400, 0x100, 0x200000};
  expect(code, {{boot}, {}}, "ok", "a proven main extent");
  expect(code, {{contradicted}, {}}, "unsupported_code_class:not_disc_proven", "a contradicted boot contract authorizes nothing");
  expect(data, {{contradicted}, {}}, "unsupported_code_class:undeclared_code", "a contradicted boot image still refuses an undeclared write");
  expect(code, {{contradicted, mirror}, {}}, "unsupported_code_class:not_disc_proven", "another mapping of the bytes does not prove this address");
  expect(DiscSpan{0x400, 4, 0x200000, true, "patch"}, {{boot, mirror}, {}}, "ok", "one disc range admitted at two addresses: the declared one is proven");
  expect(code, {{boot, sub}, {}}, "unsupported_code_class:sub_m68k", "a partial overlap with sub code wins over a main proof");
  expect(data, {{sub}, {}}, "unsupported_code_class:sub_m68k", "a data write over sub code");
  expect(data, {{}, {}}, "ok", "a data write over nothing proven");
  expect(DiscSpan{0x400, 4, 0xFFA000, true, "patch"}, {{boot}, {{"main", "produced", 0xFFA000, 64}}}, "unsupported_code_class:dynamic", "an address only a produced image reaches");
  expect(DiscSpan{0x400, 4, 0xFFA000, true, "patch"}, {{boot}, {{"sub", "produced", 0xFFA000, 64}}}, "unsupported_code_class:not_disc_proven", "a sub dynamic image says nothing about main");
  expect(DiscSpan{0x11FE, 4, 0xFF0FFE, true, "patch"}, {{boot}, {}}, "unsupported_code_class:not_disc_proven", "a patch that leaves the proven extent");
  // ADR 0410: a sub-processor patch is judged by the same rules against the sub processor's evidence
  expect(DiscSpan{0x400, 4, 0x6000, true, "patch", "", true}, {{{"sub", "static", 0x400, 4, 0x6000}}, {}}, "ok", "a proven sub extent");
  expect(DiscSpan{0x400, 4, 0x6000, true, "patch", "", true}, {{{"main", "resolved", 0x400, 4, 0xFF0000}}, {}}, "unsupported_code_class:not_disc_proven", "a sub patch over main-CPU code is refused");
  expect(DiscSpan{0x400, 4, 0x6000, true, "patch", "", true}, {{}, {}}, "unsupported_code_class:not_disc_proven", "a sub patch nothing proves");
  // ADR 0361, on a span that names no file: the file-first route does not exist, with or without a `binds` output (the route over real files is tests/mod_disc_code_test.py)
  {
    DiscPlan plan;
    plan.ok = true;
    plan.spans = {code};
    std::vector<DiscFileBind> binds;
    const auto r = check_disc_eligibility(plan, segarecomp::DiscImage{}, DiscEvidence{{}, {}, {{0x0, 0x1000, "00", 8}}}, &binds);
    if (!r || r->code != "unsupported_code_class:not_disc_proven" || !binds.empty()) {
      std::printf("FAIL a file image is not evidence for a span that names no file\n");
      ++failures;
    }
  }
  std::printf("%d failures\n", failures);
  return failures == 0 ? 0 : 1;
}
