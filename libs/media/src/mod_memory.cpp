// Declared guest-memory ranges (SEG-138-T009, ADR 0300): the per-revision authority a scheduled mod's memory services run under. Pure declaration processing, no image bytes, no clock.
// The scheduler (platforms/genesis/runtime/mod_scheduler.c) denies every access outside a declared range, so a capability alone never authorizes an offset.
#include "segarecomp/mod.hpp"

#include <algorithm>

namespace segarecomp::mod {

namespace {
constexpr std::uint64_t kGenesisWorkRamBytes = 65536;
constexpr std::uint64_t kRomBudgetBytes = 32768;  // ADR 0321 (raised, see its amendment): sum of one revision's m68k.rom read ranges
constexpr std::uint64_t kSmsWorkRamBytes = 8192, kSmsCartRamBytes = 32768;
constexpr std::uint64_t kSmsRomBudgetBytes = 32768;   // ADR 0357: sum of one revision's z80.rom read ranges (a generic bound: two 16 KiB banks)
// ADR 0329: the Sega CD spaces a mod may declare (mod-platform-adapters.md section 3.3); only main work RAM is writable.
struct ScdSpace { std::string_view name; std::uint64_t bytes; };
constexpr std::uint64_t kSaturnRamBytes = 1048576;   // ADR 0403: each of the two Work RAMs
constexpr ScdSpace kScdSpaces[] = {{"main.work_ram", 65536}, {"main.word_ram", 262144}, {"sub.prg_ram", 524288}, {"gate.comm", 34}, {"sub.word_ram", 262144}};

bool has_cap(const Manifest &m, const std::string &name) {
  return std::find(m.capabilities.begin(), m.capabilities.end(), name) != m.capabilities.end() || std::find(m.capabilities_optional.begin(), m.capabilities_optional.end(), name) != m.capabilities_optional.end();
}
}  // namespace

std::optional<Rejection> check_memory(const Manifest &m) {
  if (m.memory.empty()) return std::nullopt;
  if (m.memory.size() > kMaxMemoryRanges) return Rejection{"E_MEMORY_COUNT", "a package declares at most 16 memory ranges"};
  for (std::size_t i = 0; i < m.memory.size(); ++i) {
    const MemoryRange &r = m.memory[i];
    const bool scd = m.platform == "sega-cd", saturn = m.platform == "saturn";
    if (!scd && !saturn && m.platform != "genesis" && m.platform != "master-system") return Rejection{"E_MEMORY_SPACE", "memory ranges are implemented for the Genesis, Master System, Sega CD and Saturn adapters only"};
    const bool sms = m.platform == "master-system";
    const bool rom = (!sms && !scd && !saturn && r.space == "m68k.rom") || (sms && r.space == "z80.rom");   // ADR 0321 / 0357
    const ScdSpace *scd_space = nullptr;
    for (const ScdSpace &s : kScdSpaces)
      if (scd && r.space == s.name) scd_space = &s;
    if (scd && scd_space == nullptr) return Rejection{"E_MEMORY_SPACE", "the memory space \"" + r.space + "\" is not accessible to a mod on this platform (only main.work_ram, main.word_ram, sub.prg_ram, sub.word_ram and gate.comm)"};
    const bool cart = sms && r.space == "z80.cart_ram";
    if (sms && r.space != "z80.work_ram" && !cart && !rom) return Rejection{"E_MEMORY_SPACE", "the memory space \"" + r.space + "\" is not accessible to a mod on this platform (only z80.work_ram, z80.cart_ram and z80.rom)"};
    if (saturn && r.space != "sh2.high_ram" && r.space != "sh2.low_ram") return Rejection{"E_MEMORY_SPACE", "the memory space \"" + r.space + "\" is not accessible to a mod on this platform (only sh2.high_ram and sh2.low_ram)"};
    if (!sms && !scd && !saturn && r.space != "m68k.work_ram" && !rom) return Rejection{"E_MEMORY_SPACE", "the memory space \"" + r.space + "\" is not accessible to a mod on this platform (only m68k.work_ram and m68k.rom)"};
    if (std::none_of(std::begin(kMemoryAccess), std::end(kMemoryAccess), [&](std::string_view a) { return a == r.access; })) return Rejection{"E_MEMORY_ACCESS", "memory access must be read, write or read-write"};
    if (saturn) {
      if (r.length == 0 || static_cast<std::uint64_t>(r.offset) + r.length > kSaturnRamBytes) return Rejection{"E_MEMORY_RANGE", "a memory range must be non-empty and lie inside " + r.space + " (1 MiB)"};
    } else if (scd) {
      if (r.access != "read" && r.space != "main.work_ram" && r.space != "sub.prg_ram") return Rejection{"E_MEMORY_ACCESS", "a " + r.space + " range is read-only (access = read); main.work_ram and sub.prg_ram are the mod-writable spaces"};
      if (r.length == 0 || static_cast<std::uint64_t>(r.offset) + r.length > scd_space->bytes) return Rejection{"E_MEMORY_RANGE", "a memory range must be non-empty and lie inside " + r.space};
    } else if (rom) {   // ADR 0321 / 0357: offsets are byte offsets into the revision's effective image, read-only
      if (r.access != "read") return Rejection{"E_MEMORY_ACCESS", "an " + r.space + " range is read-only (access = read)"};
      if (r.revision.empty()) return Rejection{"E_MEMORY_REVISION", "an " + r.space + " range names its revision (offsets are revision-specific)"};
      if (r.length == 0) return Rejection{"E_MEMORY_RANGE", "an " + r.space + " range must be non-empty"};
    } else if (cart) {   // ADR 0325: mapper-aware and read-only: only the Sega mapper has cartridge RAM, and writing it would alter the game's saves
      if (r.access != "read") return Rejection{"E_MEMORY_ACCESS", "a z80.cart_ram range is read-only (access = read)"};
      if (r.length == 0 || static_cast<std::uint64_t>(r.offset) + r.length > kSmsCartRamBytes) return Rejection{"E_MEMORY_RANGE", "a memory range must be non-empty and lie inside z80.cart_ram (32 KiB)"};
      for (const Revision &v : m.revisions)
        if ((r.revision.empty() || r.revision == v.label) && v.mapper != "sega") return Rejection{"E_MEMORY_SPACE", "z80.cart_ram exists only with the sega mapper; revision \"" + v.label + "\" declares another one"};
    } else if (sms) {
      if (r.length == 0 || static_cast<std::uint64_t>(r.offset) + r.length > kSmsWorkRamBytes) return Rejection{"E_MEMORY_RANGE", "a memory range must be non-empty and lie inside z80.work_ram (8 KiB)"};
    } else if (r.length == 0 || static_cast<std::uint64_t>(r.offset) + r.length > kGenesisWorkRamBytes) return Rejection{"E_MEMORY_RANGE", "a memory range must be non-empty and lie inside m68k.work_ram (64 KiB)"};
    if (!r.revision.empty() && std::none_of(m.revisions.begin(), m.revisions.end(), [&](const Revision &v) { return v.label == r.revision; })) return Rejection{"E_MEMORY_REVISION", "a memory range names the undeclared revision \"" + r.revision + "\""};
    const bool read = r.access != "write", write = r.access != "read";
    if (scd && r.space == "sub.word_ram") {   // ADR 0405: only the frame copy reads it
      if (!has_cap(m, "frame.sub_ram")) return Rejection{"E_CAPABILITY_INCONSISTENT", "a sub.word_ram range needs the frame.sub_ram capability"};
    } else if (read && !has_cap(m, "memory.read." + r.space)) return Rejection{"E_CAPABILITY_INCONSISTENT", "a readable memory range needs the memory.read." + r.space + " capability"};
    if (write && !has_cap(m, "memory.write." + r.space)) return Rejection{"E_CAPABILITY_INCONSISTENT", "a writable memory range needs the memory.write." + r.space + " capability"};
    if (rom) {
      std::uint64_t total = 0;
      const std::uint64_t budget = sms ? kSmsRomBudgetBytes : kRomBudgetBytes;
      for (std::size_t j = 0; j < m.memory.size(); ++j)   // the revision's whole declared total, so the diagnostic states the actual figure
        if (m.memory[j].space == r.space && m.memory[j].revision == r.revision) total += m.memory[j].length;
      if (total > budget) return Rejection{"E_MEMORY_ROM_BUDGET", "the " + r.space + " ranges of revision \"" + r.revision + "\" declare " + std::to_string(total) + " bytes in total; the limit is " + std::to_string(budget) + " bytes"};
    }
    for (std::size_t j = 0; j < i; ++j)
      if (m.memory[j] == r) return Rejection{"E_MEMORY_DUPLICATE", "a memory range is declared twice"};
    if (i != 0 && !(std::tie(m.memory[i - 1].revision, m.memory[i - 1].space, m.memory[i - 1].offset, m.memory[i - 1].length, m.memory[i - 1].access) <
                    std::tie(r.revision, r.space, r.offset, r.length, r.access)))
      return Rejection{"E_FIELD_VALUE", "memory ranges must be in canonical order"};
  }
  return std::nullopt;
}

std::vector<MemoryRange> memory_for_revision(const Manifest &m, std::string_view revision) {
  std::vector<MemoryRange> out;
  for (const MemoryRange &r : m.memory)
    if (r.revision.empty() || r.revision == revision) out.push_back(r);
  return out;
}

}  // namespace segarecomp::mod
