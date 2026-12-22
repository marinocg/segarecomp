#include "segarecomp/machine/genesis/recompilation_map_admission.hpp"

#include <algorithm>

namespace segarecomp {

GenesisMapAdmissionOutcome genesis_recompilation_map_admission(const FrontendProgram &program, std::string_view rom_sha256, std::span<const std::uint32_t> roots,
                                                               std::span<const std::uint32_t> extra, std::span<const std::uint32_t> open_ends,
                                                               std::vector<FrontendAnalysis::ImmutableRomAotEntry> &entries, std::span<const std::uint32_t> changed) {
  GenesisMapAdmissionOutcome out;
  out.roots = roots.size();
  std::vector<std::uint32_t> universe;
  universe.reserve(entries.size());
  for (const auto &entry : entries) universe.push_back(static_cast<std::uint32_t>(entry.decoded.provenance.source.address.value) & UINT32_C(0x00FFFFFF));
  std::sort(universe.begin(), universe.end());
  universe.erase(std::unique(universe.begin(), universe.end()), universe.end());
  const auto known = [&](std::uint32_t address) { return std::binary_search(universe.begin(), universe.end(), address); };
  std::vector<std::uint32_t> wanted;
  for (const std::uint32_t root : roots) {
    if (!known(root)) {
      out.failure = "root_not_an_instruction";
      return out;
    }
    wanted.push_back(root);
  }
  for (const std::uint32_t address : extra)
    if (known(address)) {
      wanted.push_back(address);
      ++out.extra;
    }
  for (const std::uint32_t address : open_ends)
    if (known(address)) {
      wanted.push_back(address);
      ++out.open_ends;
    }
  for (const std::uint32_t address : changed)
    if (known(address)) {
      wanted.push_back(address);
      ++out.changed;
    }
  std::sort(wanted.begin(), wanted.end());
  wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
  GenesisExecutableRegionProposal proposal{std::string(rom_sha256), {}};
  for (const std::uint32_t address : wanted) {   // one instruction start each; touching ranges are one range
    if (!proposal.ranges.empty() && proposal.ranges.back().end_address == address) proposal.ranges.back().end_address = address + 2U;
    else proposal.ranges.push_back({address, address + 2U});
  }
  GenesisRegionPruneResult closed;
  GenesisRegionCloseCounts counts;
  const auto plan = plan_genesis_region_admission(program, rom_sha256, entries, proposal, closed, genesis_region_prune_default_max_rounds, GenesisRegionAdmissionClosure::close, &counts);
  out.universe = closed.universe_count;
  out.k0 = closed.k0_count;
  out.rounds = closed.rounds;
  if (!plan) {
    out.failure = closed.failure.value_or("closure_failed");
    return out;
  }
  if (const auto refused = apply_genesis_hybrid_admission(program, rom_sha256, *plan, entries)) {
    out.failure = *refused;
    return out;
  }
  out.k = closed.admitted.size();
  out.added = counts.added_count;
  out.k_sha256 = genesis_hybrid_admission_universe_digest(closed.admitted);
  return out;
}

GenesisMapRebase genesis_recompilation_map_rebase(std::span<const std::uint32_t> roots, std::span<const std::uint8_t> original, std::span<const std::uint8_t> built) {
  constexpr std::size_t longest = 10U;   // bytes of the longest MC68000 instruction
  GenesisMapRebase out;
  std::vector<std::size_t> before(built.size() + 1U);   // changed bytes before each offset
  for (std::size_t i = 0; i < built.size(); ++i) before[i + 1U] = before[i] + (i >= original.size() || original[i] != built[i] ? 1U : 0U);
  out.changed_bytes = before.back() + (original.size() > built.size() ? original.size() - built.size() : 0U);
  const auto touched = [&](std::size_t at, std::size_t length) { return before[std::min(at + length, built.size())] != before[std::min(at, built.size())]; };
  for (const std::uint32_t root : roots) {
    if (std::size_t{root} + longest <= std::min(original.size(), built.size()) && !touched(root, longest)) out.kept.push_back(root);
    else out.candidates.push_back(root);
  }
  for (std::size_t at = 0; at + 1U < built.size(); at += 2U) {
    if (!touched(at, longest)) continue;
    out.candidates.push_back(static_cast<std::uint32_t>(at));
    if (at + 4U > built.size() || !touched(at, 4U)) continue;
    const std::uint32_t named = (std::uint32_t{built[at]} << 24U | std::uint32_t{built[at + 1U]} << 16U | std::uint32_t{built[at + 2U]} << 8U | std::uint32_t{built[at + 3U]}) & UINT32_C(0x00FFFFFF);
    if ((named & 1U) == 0U && named < built.size()) out.candidates.push_back(named);
  }
  std::sort(out.candidates.begin(), out.candidates.end());
  out.candidates.erase(std::unique(out.candidates.begin(), out.candidates.end()), out.candidates.end());
  return out;
}

std::string genesis_recompilation_map_report_line(const GenesisMapAdmissionOutcome &o, std::string_view map_sha256) {
  return "segarecomp: m68k admission: requested=optimized producer=" + std::string(genesis_recompilation_map_producer) + " fallback=0 reason=none map=" + std::string(map_sha256) +
         " roots=" + std::to_string(o.roots) + " hook_roots=" + std::to_string(o.extra) + " open_ends=" + std::to_string(o.open_ends) + " changed_roots=" + std::to_string(o.changed) + " universe=" + std::to_string(o.universe) + " k0=" + std::to_string(o.k0) + " k=" + std::to_string(o.k) +
         " added=" + std::to_string(o.added) + " rounds=" + std::to_string(o.rounds) + " k_sha256=" + o.k_sha256 + " validator=accepted\n";
}

}  // namespace segarecomp
