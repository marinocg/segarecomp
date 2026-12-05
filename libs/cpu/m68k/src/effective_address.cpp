#include "segarecomp/cpu/m68k/effective_address.hpp"

namespace segarecomp {

bool m68k_is_statically_foldable_control_ea(const M68kEffectiveAddress &ea) noexcept {
  return ea.mode == M68kEaMode::absolute_word || ea.mode == M68kEaMode::absolute_long ||
         ea.mode == M68kEaMode::pc_disp16;
}

bool m68k_is_supported_computed_control_ea(const M68kEffectiveAddress &ea) noexcept {
  // SEG-021-T011: the brief address-register-indexed form `(d8,An,Xn)`
  // joins `pc_index8` and pure `(An)` as a recognized computed control-EA
  // shape -- it is Tier-2-only (see `process_indirect_control_index8` in
  // static_discovery.cpp), never Tier-1-proven, but a genuine, supported
  // computed control-transfer target for this predicate's purpose (multi-
  // root aggregation supersession correctness).
  if (ea.mode == M68kEaMode::pc_index8 || ea.mode == M68kEaMode::address_index8) return true;
  // SEG-153-T036 (ADR 0341): `d16(An)` joins the supported computed control-EA shapes (finite-An Tier-1 proof, else the Tier-2 fact).
  if (ea.mode == M68kEaMode::address_disp16) return true;
  return ea.mode == M68kEaMode::address_indirect && ea.displacement == 0 && ea.extension_words == 0U;
}

std::optional<DirectFlowDiagnostic> m68k_startup_absolute_operand_alignment(std::uint32_t address,
                                                                             M68kMemoryAccessWidth width) noexcept {
  if ((address & UINT32_C(0xFF000000)) != 0U) return DirectFlowDiagnostic::effective_address_not_24bit;
  // SEG-007-T023 bugfix: a byte-size access carries no alignment restriction
  // at all on the base MC68000 (only word/long-word operands and
  // instruction fetches require an even address; see the batch contract's
  // "Addressing-mode mechanics").
  if (width != M68kMemoryAccessWidth::byte && (address & 1U) != 0U) return DirectFlowDiagnostic::odd_effective_address;
  return std::nullopt;
}

std::uint32_t m68k_canonical_ea_address(const M68kEffectiveAddress &ea) noexcept {
  if (ea.mode == M68kEaMode::absolute_word) return ea.absolute_address & UINT32_C(0x00FFFFFF);
  return ea.absolute_address;
}

namespace {
// The one predicate behind the DATA and the CONTROL bus address: an absolute-long operand whose high byte is $FF with bit 23 set is
// the sign-extended spelling of a top-half address (what abs.W already yields); the 68000 drives only A1..A23, so it names the same
// 24-bit location. Any other nonzero high byte is returned unchanged and rejected downstream (effective_address_not_24bit).
std::uint32_t sign_extended_top_half_bus_address(const M68kEffectiveAddress &ea) noexcept {
  if (ea.mode == M68kEaMode::absolute_long && (ea.absolute_address & UINT32_C(0xFF800000)) == UINT32_C(0xFF800000))
    return ea.absolute_address & UINT32_C(0x00FFFFFF);
  return m68k_canonical_ea_address(ea);
}
}  // namespace

std::uint32_t m68k_control_target_address(const M68kEffectiveAddress &ea) noexcept {
  return sign_extended_top_half_bus_address(ea);  // ADR 0334 (amends the control-target clause of ADR 0121)
}

std::uint32_t m68k_data_access_ea_address(const M68kEffectiveAddress &ea) noexcept {
  // The decoded absolute-long operand stays the raw 32-bit value (LEA/PEA use it architecturally).
  return sign_extended_top_half_bus_address(ea);
}

} // namespace segarecomp
