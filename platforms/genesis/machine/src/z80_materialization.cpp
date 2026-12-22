#include "segarecomp/machine/genesis/z80_materialization.hpp"

#include <algorithm>

namespace segarecomp::machine::genesis::z80 {
namespace {

[[nodiscard]] bool is_candidate(PassOutcome outcome) noexcept {
  return outcome == PassOutcome::window_complete || outcome == PassOutcome::guest_stop || outcome == PassOutcome::guest_complete;
}

[[nodiscard]] Failure terminal_failure(PassOutcome outcome) noexcept {
  switch (outcome) {
    case PassOutcome::budget_exhausted:
    case PassOutcome::wall_timeout:
      return Failure::materialization_budget_exhausted;
    case PassOutcome::z80_code_mismatch:
      return Failure::z80_code_mismatch;
    case PassOutcome::z80_stop:
      return Failure::z80_execution_unsupported;
    default:
      return Failure::materialization_pass_failed;
  }
}

[[nodiscard]] bool starts_with(const std::vector<PassEpoch>& longer, const std::vector<PassEpoch>& prefix) {
  if (prefix.size() > longer.size()) return false;
  for (std::size_t i = 0; i < prefix.size(); ++i)
    if (!(longer[i] == prefix[i])) return false;
  return true;
}

}  // namespace

const char* pass_outcome_name(PassOutcome outcome) noexcept {
  switch (outcome) {
    case PassOutcome::window_complete: return "window_complete";
    case PassOutcome::guest_stop: return "guest_stop";
    case PassOutcome::guest_complete: return "guest_complete";
    case PassOutcome::unknown_image: return "unknown_image";
    case PassOutcome::budget_exhausted: return "budget_exhausted";
    case PassOutcome::wall_timeout: return "wall_timeout";
    case PassOutcome::z80_code_mismatch: return "z80_code_mismatch";
    case PassOutcome::z80_stop: return "z80_stop";
    case PassOutcome::failed: return "failed";
  }
  return "failed";
}

const char* failure_name(Failure failure) noexcept {
  switch (failure) {
    case Failure::none: return "none";
    case Failure::z80_image_bound_exceeded: return "z80_image_bound_exceeded";
    case Failure::materialization_budget_exhausted: return "materialization_budget_exhausted";
    case Failure::materialization_nondeterministic: return "materialization_nondeterministic";
    case Failure::z80_image_compile_failed: return "z80_image_compile_failed";
    case Failure::materialization_no_convergence: return "materialization_no_convergence";
    case Failure::z80_code_mismatch: return "z80_code_mismatch";
    case Failure::z80_execution_unsupported: return "z80_execution_unsupported";
    case Failure::materialization_pass_failed: return "materialization_pass_failed";
  }
  return "materialization_pass_failed";
}

MaterializationSummary materialize(Registry& registry, PassRunner& runner) {
  MaterializationSummary summary;
  const auto fail = [&](Failure failure) {
    summary.failure = failure;
    summary.images = registry.images().size();
    return summary;
  };
  std::vector<PassEpoch> previous;  // the epoch list of the previous (unknown-image) run
  bool candidate_found = false;
  bool kept_isolated = false;
  PassObservation candidate;
  for (std::size_t run = 0; run < kMaxDiscoveryRuns + (kept_isolated ? 1U : 0U) && !candidate_found; ++run) {
    if (!runner.prepare(registry)) {
      summary.prepare_failure = runner.prepare_failure();
      return fail(Failure::z80_image_compile_failed);
    }
    PassObservation observed = runner.run();
    ++summary.discovery_runs;
    ++summary.total_runs;
    // Determinism of the prefix: the previous run's epochs (its last one is the image just registered) recur identically.
    if (!starts_with(observed.epochs, previous)) return fail(Failure::materialization_nondeterministic);
    if (is_candidate(observed.outcome)) {
      candidate = std::move(observed);
      candidate_found = true;
      break;
    }
    if (observed.outcome != PassOutcome::unknown_image) return fail(terminal_failure(observed.outcome));
    if (!observed.unknown || observed.epochs.empty()) return fail(Failure::materialization_pass_failed);
    std::uint32_t bound = 0;
    const AddOutcome added = registry.add(*observed.unknown, bound);
    if (added == AddOutcome::bound_exceeded) {
      // ADR 0376: the bound is a failure for a sound CPU that needs the image. One that is already isolated does not: it stays isolated (degraded).
      if (!observed.sound_fault || !runner.keep_isolated()) return fail(Failure::z80_image_bound_exceeded);
      previous = std::move(observed.epochs);
      kept_isolated = true;
      continue;
    }
    // The image must be new and its C++-derived signature must equal the one the generated program computed.
    if (added != AddOutcome::added || registry.images().back().signature != observed.epochs.back().signature)
      return fail(Failure::materialization_pass_failed);
    previous = std::move(observed.epochs);
  }
  if (!candidate_found) return fail(Failure::materialization_no_convergence);

  // The confirming run: the same program, run again, must reproduce the outcome class and the ordered epoch identities.
  const PassObservation confirmed = runner.run();
  ++summary.total_runs;
  if (!is_candidate(confirmed.outcome)) {
    return fail(confirmed.outcome == PassOutcome::unknown_image || confirmed.outcome == PassOutcome::budget_exhausted ||
                        confirmed.outcome == PassOutcome::wall_timeout
                    ? Failure::materialization_nondeterministic
                    : terminal_failure(confirmed.outcome));
  }
  if (confirmed.outcome != candidate.outcome || confirmed.epochs != candidate.epochs || confirmed.frames != candidate.frames ||
      confirmed.sound_fault != candidate.sound_fault || confirmed.recovered_fault != candidate.recovered_fault || confirmed.guest_stop.has_value() != candidate.guest_stop.has_value() ||
      (confirmed.guest_stop && (confirmed.guest_stop->pc != candidate.guest_stop->pc ||
                                confirmed.guest_stop->stop_class != candidate.guest_stop->stop_class)))
    return fail(Failure::materialization_nondeterministic);
  summary.images = registry.images().size();
  summary.epochs = confirmed.epochs.size();
  // Registry::add semantics: a plain restart (empty hold window) of an already bound image creates and re-binds nothing.
  for (std::size_t i = 0; i < confirmed.epochs.size(); ++i) {
    const PassEpoch& epoch = confirmed.epochs[i];
    if (epoch.extents == 0 && !summary.activation_order.empty()) continue;
    if (std::find(summary.activation_order.begin(), summary.activation_order.end(), epoch.signature) == summary.activation_order.end()) {
      summary.activation_order.push_back(epoch.signature);
      summary.activation_epoch.push_back(static_cast<std::uint32_t>(i + 1));
    }
  }
  summary.frames = confirmed.frames;
  summary.end = confirmed.outcome;
  summary.sound_fault = confirmed.sound_fault;
  const auto image_of = [&](const std::optional<SoundFault>& fault) -> std::optional<Digest> {
    if (!fault || fault->epochs < 1 || fault->epochs > confirmed.epochs.size()) return std::nullopt;
    for (std::size_t i = fault->epochs; i-- > 0;)   // the latest epoch at or before the fault that uploaded code binds the image
      if (confirmed.epochs[i].extents != 0 || i == 0) return confirmed.epochs[i].signature;
    return std::nullopt;
  };
  summary.sound_fault_image = image_of(confirmed.sound_fault);
  summary.recovered_fault = confirmed.recovered_fault;
  summary.recovered_fault_image = image_of(confirmed.recovered_fault);
  summary.guest_stop = confirmed.guest_stop;
  return summary;
}

}  // namespace segarecomp::machine::genesis::z80
