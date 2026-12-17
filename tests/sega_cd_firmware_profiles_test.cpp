// SEG-154 (ADR 0366 section 2.13): the one regional eligibility rule of the native firmware, and the judgement of a program's firmware statement.
#include <algorithm>
#include <cstdio>
#include <string>

#include "scd_native_abi.h"
#include "segarecomp/machine/sega_cd/firmware_profiles.hpp"

namespace scd = segarecomp::machine::sega_cd;

static int failures = 0;
static void check(bool ok, const std::string &label) {
  std::printf("%-5s %s\n", ok ? "ok" : "FAIL", label.c_str());
  if (!ok) ++failures;
}

int main() {
  using R = scd::FirmwareEligibility;
  // the region field: what it names, and what it does not
  struct Case { const char *field; bool recognized, japan, usa, europe; };
  for (const Case &c : {Case{"", false, false, false, false}, {"U", true, false, true, false}, {"J", true, true, false, false}, {"E", true, false, false, true}, {"JUE", true, true, true, true},
                        {"ju", true, true, true, false}, {"UU", true, false, true, false}, {"4", true, false, true, false}, {"1", true, true, false, false}, {"2", true, true, false, false},
                        {"8", true, false, false, true}, {"C", true, false, true, true}, {"F", true, true, true, true}, {"f", true, true, true, true}, {"A", true, true, false, true}, {"0", false, false, false, false},
                        {"X", false, false, false, false}, {"UX", false, false, false, false}, {"44", false, false, false, false}, {"K", false, false, false, false}, {"U4", false, false, false, false}}) {
    const auto r = scd::parse_disc_regions(c.field);
    check(r.recognized == c.recognized && r.japan == c.japan && r.usa == c.usa && r.europe == c.europe, std::string("region field \"") + c.field + "\" names " + r.text());
  }
  // the choice without a request: only a supported profile of a region the disc names
  for (const char *field : {"U", "JUE", "4", "F", "ju"}) {
    const auto s = scd::select_firmware_profile(field);
    check(s.result == R::eligible && s.profile != nullptr && s.profile->supported && s.message.empty() && s.regions.has(s.profile->region), std::string("eligible: ") + field);
  }
  for (const char *field : {"", "X", "0", "UX", "44"}) {
    const auto s = scd::select_firmware_profile(field);
    check(s.result == R::region_unrecognized && s.profile == nullptr && !s.message.empty(), std::string("unrecognized, never assumed: \"") + field + "\"");
  }
  // ADR 0371: the six profiles; the first entry of a region the disc names is its Model 1, and a disc of several regions is American, then Japanese, then European. Model 2 is chosen by name only.
  struct Choice { const char *field, *profile; };
  for (const Choice &c : {Choice{"U", "us-model1"}, {"J", "jp-model1"}, {"E", "eu-model1"}, {"JUE", "us-model1"}, {"EU", "us-model1"}, {"JE", "jp-model1"}, {"4", "us-model1"}, {"1", "jp-model1"}, {"8", "eu-model1"}, {"C", "us-model1"}, {"A", "jp-model1"}}) {
    const auto s = scd::select_firmware_profile(c.field);
    check(s.result == R::eligible && s.profile != nullptr && std::string(s.profile->id) == c.profile, std::string("region field \"") + c.field + "\" chooses " + c.profile);
  }
  struct Row { const char *id; scd::FirmwareRegion region; const char *model, *timing; };
  using G = scd::FirmwareRegion;
  const Row rows[] = {{"us-model1", G::usa, "model1", "ntsc"}, {"us-model2", G::usa, "model2", "ntsc"}, {"jp-model1", G::japan, "model1", "ntsc"},
                      {"jp-model2", G::japan, "model2", "ntsc"}, {"eu-model1", G::europe, "model1", "pal"}, {"eu-model2", G::europe, "model2", "pal"}};
  check(scd::firmware_profiles().size() == sizeof rows / sizeof rows[0], "six profiles");
  for (const Row &row : rows) {
    const auto *p = scd::find_firmware_profile(row.id);
    check(p != nullptr && p->supported && p->region == row.region && std::string(p->hardware_model) == row.model && std::string(p->timing) == row.timing, std::string(row.id) + ": supported, its region, model and timing");
    const auto asked = scd::select_firmware_profile("JUE", row.id);
    check(asked.result == R::eligible && asked.profile == p && scd::current_native_firmware(row.id).identity.size() == 64U, std::string(row.id) + " by name on a disc for every region");
    for (const Row &other : rows)
      check((scd::current_native_firmware(row.id).identity == scd::current_native_firmware(other.id).identity) == (&row == &other), std::string(row.id) + " / " + other.id + ": one identity per profile");
  }
  // the capability statement: one row per profile, no area both validated and not comparable, and nothing is claimed for a profile that was not checked
  for (const auto &p : scd::firmware_profiles()) {
    const auto *c = scd::firmware_capability(p.id);
    bool disjoint = true;
    if (c != nullptr)
      for (const char *a : c->reference_validated)
        for (const char *b : c->not_comparable) disjoint = disjoint && std::string(a) != b;
    check(c != nullptr && c->implemented && c->synthetic_validated && disjoint, std::string(p.id) + ": a capability row");
    check(c != nullptr && (c->commercially_qualified_titles != 0U) == (std::string(p.id) == "us-model1"), std::string(p.id) + ": only us-model1 has qualified titles");
    check(c != nullptr && (p.region != scd::FirmwareRegion::japan || std::find_if(c->not_comparable.begin(), c->not_comparable.end(), [](const char *a) { return std::string(a) == "cd_services"; }) != c->not_comparable.end()),
          std::string(p.id) + ": Japanese sub services are not claimed");
  }
  check(scd::firmware_capability("us-model9") == nullptr, "no capability for a profile that does not exist");

  // every profile of the table, on its own region and on another: the code follows from the table alone
  for (const auto &p : scd::firmware_profiles()) {
    const char *own = p.region == scd::FirmwareRegion::japan ? "J" : p.region == scd::FirmwareRegion::usa ? "U" : "E", *other = p.region == scd::FirmwareRegion::japan ? "U" : "J";
    check(scd::select_firmware_profile(own, p.id).result == (p.supported ? R::eligible : R::profile_unsupported), std::string(p.id) + " on its own region");
    check(scd::select_firmware_profile(other, p.id).result == (p.supported ? R::profile_region_mismatch : R::profile_unsupported), std::string(p.id) + " on another region");
    bool any = false;
    for (const auto &q : scd::firmware_profiles()) any = any || (q.supported && q.region == p.region);
    check((scd::select_firmware_profile(own).result == R::eligible) == any && (any || scd::select_firmware_profile(own).result == R::region_unsupported), std::string("a disc of the region of ") + p.id + " without a request");
  }
  check(scd::select_firmware_profile("U", "us-model9").result == R::profile_unknown && scd::select_firmware_profile("", "us-model1").result == R::region_unrecognized, "an unknown profile, and a request that does not make an unrecognized disc eligible");

  // a program's statement
  using S = scd::NativeFirmwareStanding;
  const auto now = scd::current_native_firmware("us-model1");
  check(now.implementation_version == SCD_NATIVE_IMPLEMENTATION_VERSION && now.abi_version == SCD_NATIVE_ABI_VERSION && now.identity.size() == 64U, "the current firmware states the runtime's own constants");
  check(scd::judge_native_firmware(now, "us-model1") == S::current, "the current firmware");
  auto s = now;
  s.implementation_version = "0.0.1";
  check(scd::judge_native_firmware(s, "us-model1") == S::invalid, "another version under this version's identity is no genuine statement");
  s.identity = scd::native_firmware_identity_of(s.abi_version, s.implementation_version, s.profile);
  check(scd::judge_native_firmware(s, "us-model1") == S::other_version, "a genuine statement of another version");
  s = now;
  s.abi_version += 1U;
  s.identity = scd::native_firmware_identity_of(s.abi_version, s.implementation_version, s.profile);
  check(scd::judge_native_firmware(s, "us-model1") == S::other_abi, "another ABI");
  s = now;
  s.profile = "jp-model1";
  s.identity = scd::native_firmware_identity_of(s.abi_version, s.implementation_version, s.profile);
  check(scd::judge_native_firmware(s, "us-model1") == S::other_profile, "another profile than the game's");
  for (const char *version : {"", "1", "1.2", "1.2.3.4", "a.b.c", "1..2", "01.2.3", "1.2.3 ", "12345.1.1", ".1.2", "1.2."}) {
    s = now;
    s.implementation_version = version;
    s.identity = scd::native_firmware_identity_of(s.abi_version, s.implementation_version, s.profile);
    check(scd::judge_native_firmware(s, "us-model1") == S::invalid, std::string("malformed version \"") + version + "\"");
  }
  s = now;
  s.profile = "xx";
  s.identity = scd::native_firmware_identity_of(s.abi_version, s.implementation_version, s.profile);
  check(scd::judge_native_firmware(s, "xx") == S::invalid, "an unknown profile");
  std::printf("%d failure(s)\n", failures);
  return failures == 0 ? 0 : 1;
}
