// SEG-144-T002: the documented input limits (docs/testing/input-security.md), exercised at their boundary through the public readers. The limits already exercised by the package suites
// (archive and entry size, entry count, DEFLATE ratio, per-kind payload caps, manifest size, BPS output) are in tests/mod_package_test.py and tests/segapatch_package_test.py; these are the rest.
#include "fuzz_zip.hpp"

#include "patch_archive.hpp"
#include "segarecomp/mod.hpp"
#include "segarecomp/mod_set.hpp"
#include "segarecomp/patch.hpp"

#include <cstdio>
#include <map>
#include <string>

using namespace segarecomp;
using fuzz::RawEntry;
using Bytes = std::vector<std::uint8_t>;

namespace {

int failures = 0;
void check(bool condition, const std::string &what) {
  if (!condition) {
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
    ++failures;
  }
}

bool any_name(const std::string &name) { return !name.empty(); }

// The class of a refusal by the ZIP reader under `policy`, or "" when accepted.
std::string zip_class(const Bytes &zip, patch::detail::ZipPolicy policy, std::string *message = nullptr) {
  std::map<std::string, patch::detail::ZipEntry> entries;
  std::string error;
  const char *code = nullptr;
  policy.name_ok = any_name;
  const bool ok = patch::detail::read_zip(zip, policy, entries, error, &code);
  if (message != nullptr) *message = error;
  return ok ? "" : code;
}

Bytes bytes_of(const std::string &text) { return Bytes(text.begin(), text.end()); }

std::optional<Bytes> no_files(void *, const std::string &, std::size_t) { return bytes_of("-- x\n"); }

std::string project_class(const std::string &toml, std::string *message = nullptr) {
  const mod::Project p = mod::parse_project(toml, no_files, nullptr);
  if (message != nullptr) *message = p.rejection.message;
  return p.ok ? "" : p.rejection.code;
}

}  // namespace

int main() {
  // ---- archive: the total expansion limit is enforced from declared sizes, before the entry that would cross it is inflated ----
  {
    patch::detail::ZipPolicy policy;
    policy.manifest_limit = policy.entry_limit = 1000;
    policy.total_limit = 1500;
    const Bytes thousand(1000, 7), five_hundred(500, 7), one_more(501, 7);
    check(zip_class(fuzz::stored_zip({{"a", thousand}, {"b", five_hundred}}), policy).empty(), "an archive at the total expansion limit is accepted");
    check(zip_class(fuzz::stored_zip({{"a", thousand}, {"b", one_more}}), policy) == "E_ARCHIVE_SIZE", "one byte over the total expansion limit is refused");
    // A declared size over the limit is refused without a byte being produced, whatever the compressed data says.
    check(zip_class(fuzz::raw_zip({RawEntry{"a", {0x03, 0x00}, 8, 0xFFFFFFFEU, 0}}), policy) == "E_ARCHIVE_SIZE", "a 4 GiB declared size is refused before decompression");
    // A DEFLATE stream that would produce more than its declared size is stopped at the declared size.
    check(zip_class(fuzz::raw_zip({RawEntry{"a", {0x4B, 0x84, 0x00, 0x00}, 8, 1, 0}}), policy) == "E_ARCHIVE_SIZE", "a stream that outgrows its declared size is refused");
  }
  // ---- archive: entries may not share data (an overlapping-entry bomb) ----
  {
    patch::detail::ZipPolicy policy;
    const Bytes data = bytes_of("shared");
    Bytes zip = fuzz::stored_zip({{"a", data}, {"b", data}});
    // Point the second central-directory record at the first local header; the names then disagree, which is itself the refusal.
    std::size_t first = std::string::npos, second = std::string::npos;
    for (std::size_t i = 0; i + 4 <= zip.size(); ++i)
      if (zip[i] == 0x50 && zip[i + 1] == 0x4B && zip[i + 2] == 1 && zip[i + 3] == 2) (first == std::string::npos ? first : second) = i;
    check(second != std::string::npos, "two directory records");
    if (second != std::string::npos) {
      for (std::size_t i = 0; i < 4; ++i) zip[second + 42 + i] = zip[first + 42 + i];
      check(!zip_class(zip, policy).empty(), "two records over one local entry are refused");
    }
  }
  // ---- mod.toml: size, key count, array length, integer size ----
  {
    const std::string head = "[mod]\nid = \"x\"\n";
    std::string message;
    const std::string padding(64U << 10U, '#');
    check(project_class(head + padding, &message) == "E_MANIFEST_SYNTAX" && message.find("larger than allowed") != std::string::npos, "a mod.toml over 64 KiB is refused");
    check(project_class(std::string("#") + std::string((64U << 10U) - 1, 'x'), &message) != "E_MANIFEST_SYNTAX" || message.find("larger than allowed") == std::string::npos,
          "a mod.toml of exactly 64 KiB is not refused for its size");
    std::string keys = "[mod]\n";
    for (int i = 0; i < 1025; ++i) keys += "k" + std::to_string(i) + " = 1\n";
    check(project_class(keys, &message) == "E_MANIFEST_SYNTAX" && message.find("too many keys") != std::string::npos, "a mod.toml with 1025 keys is refused");
    std::string list = "[capabilities]\nrequired = [";
    for (int i = 0; i < 65; ++i) list += "\"a" + std::to_string(i) + "\",";
    check(project_class(list + "]\n", &message) == "E_MANIFEST_SYNTAX" && message.find("array is too long") != std::string::npos, "a mod.toml array of 65 strings is refused");
    check(project_class("[state]\nschema = 99999999999999999999\n") == "E_FIELD_VALUE", "an integer beyond the cap is refused, not wrapped");
  }
  // ---- schema 1/2 packages: the 32 MiB archive cap and the 8-entry cap ----
  {
    check(!patch::read_package(Bytes((32U << 20U) + 1, 0)).ok, "a legacy package over 32 MiB is refused");
    std::vector<std::pair<std::string, Bytes>> nine;
    for (int i = 0; i < 9; ++i) nine.push_back({"e" + std::to_string(i), bytes_of("x")});
    const patch::Package p = patch::read_package(fuzz::stored_zip(nine));
    check(!p.ok && p.error.find("unexpected number of entries") != std::string::npos, "a legacy package with 9 entries is refused");
  }
  // ---- mod-set definitions: bytes and members ----
  {
    const auto definition = [](std::size_t members) {
      std::string text = "segarecomp-modset=1\nplatform=genesis\n";
      for (std::size_t i = 0; i < members; ++i) {
        std::string id(64, 'a');
        id[0] = static_cast<char>('a' + static_cast<int>(i % 6));
        id[1] = static_cast<char>('0' + static_cast<int>(i % 10));
        id[2] = static_cast<char>('0' + static_cast<int>(i / 10));
        text += "member=" + id + "\n";
      }
      return text;
    };
    check(mod::parse_set_definition(definition(mod::kMaxSetMembers)).ok, "a set of 16 members parses");
    check(!mod::parse_set_definition(definition(mod::kMaxSetMembers + 1)).ok, "a set of 17 members is refused");
    const auto large = mod::parse_set_definition(std::string(mod::kMaxSetDefinitionBytes + 1, 'x'));
    check(!large.ok && large.rejection.code == "E_SET_SYNTAX" && large.rejection.message.find("larger than allowed") != std::string::npos, "a set definition over 4096 bytes is refused before it is parsed");
  }
  // ---- BPS: the declared target size is checked before any output is allocated ----
  {
    const Bytes source(16, 0);
    Bytes huge = bytes_of("BPS1");
    huge.push_back(0x80 | 16);   // source size 16
    for (int i = 0; i < 6; ++i) huge.push_back(0x7F);   // a target size far beyond any allocation
    huge.push_back(0xFF);
    huge.push_back(0x80);   // no metadata
    huge.resize(huge.size() + 8, 0);
    const std::uint32_t crc = patch::crc32(huge);
    for (unsigned i = 0; i < 4; ++i) huge.push_back(static_cast<std::uint8_t>(crc >> (8U * i)));
    const patch::BpsResult r = patch::apply_bps(huge, source);
    check(!r.ok && r.output.empty() && r.error.find("target size") != std::string::npos, "an enormous BPS target size is refused before allocation (" + r.error + ")");
  }
  if (failures != 0) return 1;
  std::puts("input_limits_test: ok");
  return 0;
}
