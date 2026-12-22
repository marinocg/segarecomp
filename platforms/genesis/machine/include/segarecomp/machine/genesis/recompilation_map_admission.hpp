#pragma once

// ADR 0383: Genesis M68K admission from a cartridge recompilation map.
//
// A map names code roots, nothing else. This owner turns them into an ordinary ADR 0080 hybrid plan: every root must be an identity of the broad universe `U` of this
// very emission, `K` is the least structurally closed superset of the roots (`close_genesis_region_admission`: machine roots, ADR 0049 materialized identities, fixed
// successors and call continuations are added), and the unchanged fail-closed validator accepts the plan before anything is filtered. `K` is a subset of `U`, so a map
// can only leave code out; code it leaves out stops with the typed `unresolved_indirect_target`, it is never guessed.
//
// Unlike a plan file, a map names no alias set and no universe digest: the closure is computed for each emission, so one map serves every alias-preparation round.

#include "segarecomp/machine/genesis/hybrid_admission.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace segarecomp {

inline constexpr std::string_view genesis_recompilation_map_producer = "recompilation_map";

struct GenesisMapAdmissionOutcome {
  std::string failure;      // stable code; empty when `entries` was replaced by the validator-accepted subset
  std::size_t roots{}, extra{}, open_ends{}, universe{}, k0{}, k{}, added{}, rounds{};
  std::string k_sha256;     // digest of the admitted execution addresses
};

// `roots`: the map's code roots (ascending). `extra`: addresses the build itself needs compiled (function-hook sites); one that is not an identity of `U` is ignored here,
// its own owner reports it. `open_ends`: where the code the build emits without asking the map (the walk from reset and the interrupt vectors) leaves off; it runs on into
// the admitted code there, so those addresses are always kept, named by the map or not. `entries` is untouched on failure.
[[nodiscard]] GenesisMapAdmissionOutcome genesis_recompilation_map_admission(const FrontendProgram &program, std::string_view rom_sha256, std::span<const std::uint32_t> roots,
                                                                             std::span<const std::uint32_t> extra, std::span<const std::uint32_t> open_ends,
                                                                             std::vector<FrontendAnalysis::ImmutableRomAotEntry> &entries);

// The sanitized report line (`segarecomp: m68k admission: requested=optimized producer=recompilation_map ...`): counts and digests only.
[[nodiscard]] std::string genesis_recompilation_map_report_line(const GenesisMapAdmissionOutcome &outcome, std::string_view map_sha256);

}  // namespace segarecomp
