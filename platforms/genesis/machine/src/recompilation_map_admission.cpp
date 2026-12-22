#include "segarecomp/machine/genesis/recompilation_map_admission.hpp"

#include <algorithm>

namespace segarecomp {

GenesisMapAdmissionOutcome genesis_recompilation_map_admission(const FrontendProgram &program, std::string_view rom_sha256, std::span<const std::uint32_t> roots,
                                                               std::span<const std::uint32_t> extra, std::span<const std::uint32_t> open_ends,
                                                               std::vector<FrontendAnalysis::ImmutableRomAotEntry> &entries) {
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

std::string genesis_recompilation_map_report_line(const GenesisMapAdmissionOutcome &o, std::string_view map_sha256) {
  return "segarecomp: m68k admission: requested=optimized producer=" + std::string(genesis_recompilation_map_producer) + " fallback=0 reason=none map=" + std::string(map_sha256) +
         " roots=" + std::to_string(o.roots) + " hook_roots=" + std::to_string(o.extra) + " open_ends=" + std::to_string(o.open_ends) + " universe=" + std::to_string(o.universe) + " k0=" + std::to_string(o.k0) + " k=" + std::to_string(o.k) +
         " added=" + std::to_string(o.added) + " rounds=" + std::to_string(o.rounds) + " k_sha256=" + o.k_sha256 + " validator=accepted\n";
}

}  // namespace segarecomp
