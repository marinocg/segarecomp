#pragma once

// Genesis scenario composition: mapping-claim-backed instruction sources,
// Genesis memory routing, retained C4 facts, partial-frontier promotion, and
// legacy report compatibility. MC68000 discovery consumes this policy only
// through M68kStaticDiscoveryEnvironment; it never includes this header.

#include "segarecomp/recompiler/executable_image.hpp"
#include "segarecomp/cpu/m68k/static_program.hpp"
#include "segarecomp/device/sega/genesis/controller_io.hpp"
#include "segarecomp/machine/genesis/address_types.hpp"
#include "segarecomp/machine/genesis/cartridge_sram.hpp"
#include "segarecomp/cpu/m68k/c4.hpp"
#include "segarecomp/cpu/m68k/timing.hpp"
#include "segarecomp/recompiler/frontend.hpp"

#include <span>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace segarecomp {

struct GenesisResetImageReport;

enum class M68kFrontendProfile { direct_flow, genesis_rom_startup, general_startup };

// SEG-007-T164 / ADR-0023: one parsed, ROM-hash-verified record from an
// explicitly opted-in external hints interchange file
// (`kind = "logical_table_descriptor"`). This is trusted input from outside
// the pipeline's own generation-time proofs: every structural consequence
// (mapping, bounds, alignment, decode legality, target admission, the
// 256-member cap) is still independently re-derived, unchanged, by the
// existing ADR-0022/ADR-0009 machinery -- this record supplies only an
// alternate finite selector-position domain claim, never a bypass. See
// `docs/decisions/0023-*.md` for the full soundness contract and trust
// boundary.
struct GenesisLogicalTableDescriptorHint {
  std::uint32_t base_address{};
  std::uint32_t entry_width_bytes{};
  std::uint32_t stride_bytes{};
  std::uint32_t entry_count{};
  std::string provenance_tool;
  std::string provenance_tool_version;
  std::string provenance_timestamp;
  bool provenance_human_reviewed{false};
};

// SEG-007-T174 / ADR-0024: one parsed, ROM-hash-verified record from the same
// explicitly opted-in external hints interchange file
// (`kind = "code_entry_candidate"`). This is a PROPOSAL only, never authority:
// a candidate address becomes part of the seed set `discover_m68k_general_
// startup` walks (see `FrontendProgram::external_code_entry_candidates`
// below), but it still goes through the exact same independent
// decode/mapping/static-safety walk every other seed does, and only a
// candidate that survives that walk and is admitted into the accepted static
// prefix ever becomes a member of the generation-time `EmittedCodeAddressSet`
// Tier 2 dispatch checks against. See `docs/decisions/0024-*.md` for the full
// authority-boundary contract.
struct GenesisCodeEntryCandidateHint {
  std::uint32_t address{};
  std::string provenance_tool;
  std::string provenance_tool_version;
  std::string provenance_timestamp;
  bool provenance_human_reviewed{false};
};

// SEG-007-T203: an explicitly human-reviewed assertion that one ROM-bound,
// immutable-cartridge interval is a contiguous table of 4-byte absolute code
// pointers. The extent/type is trusted; the pointed-to values are not. They
// become ordinary ADR-0025 proposals and acquire authority only after the
// existing independent candidate walk admits them.
struct GenesisCodePointerTableDescriptorHint {
  std::uint32_t base_address{};
  std::uint32_t entry_count{};
  std::string provenance_tool;
  std::string provenance_tool_version;
  std::string provenance_timestamp;
  bool provenance_human_reviewed{false};
};

inline constexpr std::uint32_t genesis_code_pointer_table_max_entries = 256U;

// A hard bound on one explicitly requested immutable-ROM AOT interval.  It is
// local to this opt-in source and does not alter any static-discovery ceiling.
inline constexpr std::uint32_t genesis_test_immutable_rom_aot_range_max_candidates = 8192U;

[[nodiscard]] std::vector<GenesisCodePointerTableDescriptorHint>
parse_genesis_external_code_pointer_table_descriptors(
    std::string_view json_text, std::string_view expected_rom_sha256);

// SEG-007-T204 / ADR-0033 (re-homed by the 2026-09-11 operator correction):
// one parsed, ROM-hash-verified record of raw, explicitly NON-AUTHORITATIVE
// material read back from Ghidra's own "Create Address Tables" analyzer (see
// `ExportAddressTableCandidates.java`). This is NEVER an ADR-0023
// `logical_table_descriptor`, promoted or otherwise: `apply_genesis_
// address_table_corroboration` may promote it only into ordinary ADR-0025
// `code_entry_candidate` proposals (the same trust class ADR-0032's manual
// `code_pointer_table_descriptor` already uses), and only when it exactly
// agrees with a second, differently-sourced boundary signal (the existing
// unweakened ADR-0025 per-entry candidate validation walk, applied as a
// self-terminating prefix scan). A candidate that does not corroborate
// contributes nothing -- fail closed, never a guessed proposal set.
struct GenesisAddressTableCandidateHint {
  std::uint32_t base_address{};
  std::uint32_t entry_width_bytes{};
  std::uint32_t stride_bytes{};
  std::uint32_t entry_count{};
  std::string provenance_tool;
  std::string provenance_tool_version;
  std::string provenance_timestamp;
  bool provenance_human_reviewed{false};
};

// Parses `json_text` for `kind = "address_table_candidate"` records (same
// interchange file/schema as the other structured record parsers; may freely
// coexist with any other recognized kind in one file). Keeps only records
// whose `rom_sha256` exactly equals `expected_rom_sha256` and whose
// `base_address`/`entry_width_bytes` (must be 4)/`stride_bytes` (must be 4)/
// `entry_count` (1..`genesis_code_pointer_table_max_entries`, non-overflowing
// span)/`provenance` fields are all present and well-formed; a malformed or
// mismatched record is silently dropped, never a hard parse failure. Records
// sharing a `base_address` but disagreeing on `entry_count` conflict and are
// all dropped for that identity (mirrors
// `parse_genesis_external_code_pointer_table_descriptors`'s own conflict
// rule); the result is deterministically sorted by `base_address`.
[[nodiscard]] std::vector<GenesisAddressTableCandidateHint>
parse_genesis_external_address_table_candidates(
    std::string_view json_text, std::string_view expected_rom_sha256);

// SEG-007-T206: one MECHANICALLY DETECTED, explicitly NON-AUTHORITATIVE
// record noting that a recognized `(d8,PC,Xn)` word-Dn-indexed control
// instruction (JMP/JSR; the same EA shape ADR-0009/ADR-0024's
// `M68kUnprovenIndirectControlEaSet` already records when its finite
// index-value proof fails) has a table base with no matching ADR-0023
// `logical_table_descriptor` (manual, Ghidra-corroborated-4-byte, or a
// previously promoted 2-byte assertion). This kind deliberately carries NO
// `entry_count` field at all -- it never guesses the table's logical
// extent, only that one is missing -- and is never itself consumed by
// `M68kGeneralStartupEnvironment::logical_table_descriptor_hint` or any
// other trust path (see `detect_genesis_pc_relative_offset_table_extent_
// proposals` below and docs/decisions/0023-*.md). Promotion into an
// ordinary `logical_table_descriptor` happens only via the separate,
// bounded, one-time, development-time semantic-analysis judgment this
// task's own Scope Phase 3 describes -- never automatically from this
// record alone.
struct GenesisPcRelativeOffsetTableExtentProposalHint {
  std::uint32_t base_address{};
  std::uint32_t entry_width_bytes{2U};
  std::uint32_t stride_bytes{2U};
  std::string provenance_tool;
  std::string provenance_tool_version;
  std::string provenance_timestamp;
  bool provenance_human_reviewed{false};
};

// Mechanically derives one proposal per distinct recognized-but-index-
// value-unproven `(d8,PC,Xn)` word-Dn-indexed control site's table base
// (`control_ea.pc_base_address + control_ea.displacement`, the exact same
// formula `m68k_fold_immutable_offset_table` and `compute_indirect_target_
// set` already use) found in `unproven_indirect_control_ea_sets`, EXCEPT
// for a base that already has a matching entry (the identical
// `(base_address, entry_width_bytes == 2)` identity `logical_table_
// descriptor_hint` itself looks up) in `existing_descriptors`. A base
// whose computed table-base arithmetic underflows/overflows the 24-bit
// program address space, or whose control EA is An-indexed or long-sized
// (never this recognized word-Dn-indexed shape), is silently skipped --
// never a malformed proposal. Deterministically sorted and deduplicated by
// base address; every proposal shares the same supplied provenance triple
// and an honest `human_reviewed = false`. Never mutates either input
// vector; never itself trusted -- see the struct's own doc comment.
[[nodiscard]] std::vector<GenesisPcRelativeOffsetTableExtentProposalHint>
detect_genesis_pc_relative_offset_table_extent_proposals(
    const std::vector<M68kUnprovenIndirectControlEaSet> &unproven_indirect_control_ea_sets,
    const std::vector<GenesisLogicalTableDescriptorHint> &existing_descriptors,
    std::string provenance_tool, std::string provenance_tool_version, std::string provenance_timestamp);

// Serializes `proposals` as a JSON array of `kind =
// "pc_relative_offset_table_extent_proposal"` records (same interchange-
// file shape family as every other exported hint kind: `rom_sha256`,
// `base_address`, `entry_width_bytes`, `stride_bytes`, `provenance`), one
// object per proposal, in the exact order given. Never includes an
// `entry_count` field.
[[nodiscard]] std::string serialize_genesis_pc_relative_offset_table_extent_proposals(
    const std::vector<GenesisPcRelativeOffsetTableExtentProposalHint> &proposals,
    std::string_view rom_sha256);

// Parses `json_text` for `kind = "code_entry_candidate"` records (same
// interchange file/schema as `parse_genesis_external_hints`'s logical-table-
// descriptor records; the two kinds may freely coexist in one file, each
// parsed by its own reader). Keeps only records whose `rom_sha256` field
// exactly equals `expected_rom_sha256` and whose `address`/`provenance`
// fields are present and well-formed, exactly mirroring
// `parse_genesis_external_hints`'s fail-closed rules (a ROM-hash mismatch, a
// malformed/missing field, or a missing/malformed `provenance` object drops
// the record; a top-level JSON syntax error yields an empty list). The
// result is deterministically sorted by address and deduplicated (two
// records for the same address, agreeing or not, collapse to one entry --
// this candidate list carries no semantic content beyond "this address is
// worth an independent walk", so a duplicate is never a conflict).
[[nodiscard]] std::vector<GenesisCodeEntryCandidateHint> parse_genesis_external_code_entry_candidates(
    std::string_view json_text, std::string_view expected_rom_sha256);

// Parses `json_text` as the external hints interchange file (a single
// `kind = "logical_table_descriptor"` JSON object, or a JSON array of such
// objects), keeping only the records whose `rom_sha256` field exactly equals
// `expected_rom_sha256` and whose required fields (`base_address`,
// `entry_width_bytes`, `stride_bytes`, `entry_count`, both non-zero) are all
// present and well-formed. Any top-level JSON syntax error, any record with
// a mismatched `rom_sha256`, an unrecognized/missing `kind`, or a
// missing/malformed/zero required field is silently dropped -- never a hard
// parse failure -- so the caller always receives a (possibly empty) usable
// hint list and proceeds with the unmodified existing frontier for any site
// no surviving hint covers. This is a narrow, schema-scoped reader (object/
// array/string/number/bool/null only, no `\uXXXX` escapes); it is not a
// general-purpose JSON library and must not be reused outside this one
// interchange format.
[[nodiscard]] std::vector<GenesisLogicalTableDescriptorHint> parse_genesis_external_hints(
    std::string_view json_text, std::string_view expected_rom_sha256);
struct FrontendImage { std::string source_id; std::vector<std::uint8_t> bytes; std::uint64_t byte_length{}; };
struct M68kStartupIngress { M68kProgramAddress entry{}; std::uint32_t initial_ssp{}; };
struct FrontendProgram {
  FrontendProgram() = default;
  FrontendProgram(CpuVariant cpu, FrontendImage frontend_image, std::vector<MappingClaim> claims,
                  std::vector<M68kProgramAddress> entries)
      : cpu_variant(cpu), image(std::move(frontend_image)), mapping_claims(std::move(claims)),
        analysis_entries(std::move(entries)) {}
  CpuVariant cpu_variant{CpuVariant::mc68000};
  FrontendImage image{};
  std::vector<MappingClaim> mapping_claims{};
  std::vector<M68kProgramAddress> analysis_entries{};
  M68kFrontendProfile profile{M68kFrontendProfile::direct_flow};
  std::optional<M68kStartupIngress> startup_ingress;
  // ADR-0013 Decision §7 Phase B / §7c: additional ordered, build-time seeds
  // for discover_m68k_general_startup's per-seed independent walk
  // (ADR-0011 §4.1), beyond startup_ingress->entry (always round 1's own
  // fixed seed). Every entry here must already be either statically proven
  // or `runtime_confirmed` by an actual generated-native run (ADR-0011 §5) --
  // never `static_only` -- and this field carries no other seed-transport
  // meaning. Per ADR-0013 §7c the persisted confirmed-root set this vector
  // carries is a monotonically growing, checkpoint/resumable, TOTAL
  // cardinality with no fixed ceiling; only the Python driver's own
  // newly-promoted-root COUNT per invocation is bounded, by
  // m68k_discovery_max_seed_entries, entirely at the driver layer
  // (tools/genesis_startup_bridge.py's run_expansion_loop). This flat list
  // carries no distinction between roots persisted from an earlier
  // invocation and roots newly promoted this invocation, so
  // discover_m68k_general_startup does not and must not attempt to
  // re-enforce that per-invocation count as a total-size bound on this
  // vector; every seed here still receives its own fully independent,
  // per-root-bounded walk regardless of how many seeds there are.
  std::vector<M68kProgramAddress> runtime_confirmed_seeds{};
  struct CompletionContract { M68kProgramAddress terminal_rts_address{}; M68kProgramAddress sentinel_return_pc{}; };
  std::optional<CompletionContract> synthetic_completion;
  // Production-inert ADR-0038 negative-path controls. Honored only for the
  // project-authored `synthetic/` source-id namespace; ordinary/commercial
  // programs cannot populate these through any parser or hints format.
  struct Adr0038SyntheticTestControl {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> additional_exact_erased_unsafe_relations{};
    std::vector<std::uint32_t> additionally_unreachable_retained_entries{};
    std::optional<std::uint32_t> closure_round_ceiling{};
  };
  std::optional<Adr0038SyntheticTestControl> adr0038_synthetic_test_control{};
  // SEG-007-T164 / ADR-0023: zero or more explicitly opted-in, ROM-hash-
  // verified logical-table-descriptor annotations (see
  // `parse_genesis_external_hints`). Empty by default -- ordinary raw-ROM
  // recompilation that never opts into `--external-hints` never populates
  // this field, so `M68kGeneralStartupEnvironment::logical_table_descriptor_hint`
  // always returns `std::nullopt` and every existing proof path is
  // completely unaffected.
  std::vector<GenesisLogicalTableDescriptorHint> external_logical_table_descriptor_hints{};
  // SEG-007-T174 / ADR-0024: zero or more explicitly opted-in, ROM-hash-
  // verified Ghidra-or-equivalent whole-ROM code-entry candidates (see
  // `parse_genesis_external_code_entry_candidates`), sorted and deduplicated
  // by address. Empty by default -- ordinary raw-ROM recompilation that never
  // opts into `--external-hints` never populates this field, so
  // `discover_m68k_general_startup`'s seed set is exactly
  // `{reset entry} ∪ runtime_confirmed_seeds`, byte-for-byte unaffected by
  // this task. Every candidate here is folded into the seed set ahead of
  // `runtime_confirmed_seeds` (ADR-0024 Decision §4's demotion of Phase B to
  // fallback discovery) and receives the exact same independent per-root walk
  // as any other seed -- this field carries no authority of its own.
  std::vector<GenesisCodeEntryCandidateHint> external_code_entry_candidates{};
  // Empty by default. `apply_genesis_code_pointer_table_descriptors` reads
  // each accepted descriptor's complete immutable-cartridge interval at
  // generation time and adds its values only as ordinary candidate proposals.
  std::vector<GenesisCodePointerTableDescriptorHint> external_code_pointer_table_descriptors{};
  // SEG-007-T204 / ADR-0033 (re-homed by the 2026-09-11 operator correction):
  // zero or more explicitly opted-in, ROM-hash-verified, raw NON-
  // AUTHORITATIVE Ghidra "Create Address Tables" candidates (see
  // `parse_genesis_external_address_table_candidates`). Empty by default.
  // `apply_genesis_address_table_corroboration` reads this field at
  // generation time and, only when independent structural corroboration
  // succeeds, reads the candidate's immutable 4-byte pointer entries and
  // appends them to `external_code_entry_candidates` as ordinary ADR-0025
  // proposals (NEVER into `external_logical_table_descriptor_hints` --
  // ADR-0023's own consumer only ever looks up a 2-byte PC-relative
  // offset-word table shape, which this 4-byte mechanism cannot produce). A
  // candidate that does not corroborate contributes nothing (fail closed).
  std::vector<GenesisAddressTableCandidateHint> external_address_table_candidates{};
  // Explicit generic opt-in for independent, PC-keyed AOT representation.
  // These intervals are not discovery seeds and never create graph facts.
  struct ImmutableRomAotRange { std::uint32_t begin_address{}; std::uint32_t end_address{}; };
  std::vector<ImmutableRomAotRange> immutable_rom_aot_ranges{};
  bool immutable_rom_aot_enabled{false};
  // ADR 0268: explicit build declaration (`--mapper lock_on`, never inferred) that the image is a lock-on pass-through
  // cartridge: a 2 MiB base cartridge alone (empty slot) or followed by the attached cartridge's 2 MiB image.
  bool genesis_lock_on{false};
  // SEG-021-T041 / ADR 0049: generated-data proposals that a work-RAM span is (or may become) a verbatim copy of
  // an immutable cartridge span. Each proposal is only a request to compile the SAME immutable source bytes a
  // second time for the alternate execution base; the runtime byte-identity guard emitted with every such body
  // is the sole authority, so a wrong proposal can never execute wrong code. Empty by default.
  struct ImmutableCopyAlias { std::uint32_t execution_base{}; std::uint32_t source_base{}; std::uint32_t length{}; };
  std::vector<ImmutableCopyAlias> immutable_copy_aliases{};
  // Narrow M68K RAM-thunk descriptors: one work-RAM `JMP (xxx).W/.L` instruction whose exact bytes a bounded build-time
  // preparation run observed. Like an ADR 0049 alias the descriptor is only a request to compile one more guarded entry; the
  // runtime byte-identity guard emitted with the entry is the authority. Empty by default.
  struct MaterializedRamThunk { std::uint32_t execution_base{}; std::vector<std::uint8_t> bytes{}; };
  std::vector<MaterializedRamThunk> materialized_ram_thunks{};
  // Test-only synthetic seam for exercising block partitioning independently
  // from admission. Production input parsing never populates this vector; it
  // is honored only for project-authored `synthetic/` images.
  std::vector<M68kProgramAddress> synthetic_semantic_partition_boundaries_for_test{};
};

// Applies descriptors atomically per interval. A zero/overflowing/oversized,
// partially mapped, ambiguously mapped, non-cartridge, or out-of-image extent
// contributes no proposal. Individual values are deliberately not filtered
// here: odd/unmapped/undecodable proposals must traverse and be rejected by
// the exact existing ADR-0025 validation/admission walk.
void apply_genesis_code_pointer_table_descriptors(FrontendProgram &program);

// Records one independently validated immutable-ROM enumeration interval.
// Analysis later decodes each aligned start directly into the separate AOT
// collection below; this deliberately never touches external candidates,
// roots, blocks, edges, frames, targets, or any other CFG authority.
[[nodiscard]] bool apply_genesis_immutable_rom_aot_range(
    FrontendProgram &program, std::uint32_t begin_address, std::uint32_t end_address);

// Production opt-in. Derives the complete finite source exclusively from all
// uniquely mapped, structurally valid immutable raw-cartridge claims. No
// caller-selected address or extent enters this operation.
[[nodiscard]] bool apply_genesis_immutable_rom_aot(FrontendProgram &program);

// SEG-021-T041 / ADR 0049: records one immutable-copy alias proposal. Fails closed (returns false, changes
// nothing) for a zero/odd/oversized length, an odd base, a span that is not wholly inside the 64 KiB work-RAM
// window without wrapping, a source span that is not wholly inside exactly one structurally valid
// `raw_cartridge_rom` claim and image, or an execution span that overlaps an already-recorded alias other than
// as an exact duplicate.
[[nodiscard]] bool apply_genesis_immutable_copy_alias(FrontendProgram &program, std::uint32_t execution_base,
                                                      std::uint32_t source_base, std::uint32_t length);

// Narrow build-time RAM-thunk producer (ADR 0097 amendment). `genesis_ram_jump_thunk_bytes` asks the CPU-owned MC68000 decoder
// whether `window` (the live work-RAM bytes at `execution_base`) begins with exactly one `JMP (xxx).W` / `JMP (xxx).L`; it returns
// that instruction's bytes (length from the decoder) or nullopt. `apply_genesis_materialized_ram_thunk` records the descriptor
// (fails closed, changing nothing, for an odd/out-of-work-RAM base, a window that is not such a JMP, or an execution span that
// overlaps an alias or a different thunk; an exact duplicate is accepted). No runtime component decodes instructions.
[[nodiscard]] std::optional<std::vector<std::uint8_t>> genesis_ram_jump_thunk_bytes(std::uint32_t execution_base,
                                                                                    std::span<const std::uint8_t> window);
[[nodiscard]] bool apply_genesis_materialized_ram_thunk(FrontendProgram &program, std::uint32_t execution_base,
                                                        std::span<const std::uint8_t> window);

// SEG-028-T004 (ADR 0077): the Genesis M68K executable-image producer. One `immutable_input` image (producer `genesis.cartridge`,
// verification `none`) per structurally valid `raw_cartridge_rom` claim, in claim order, owning the claim's bytes and mapped at the
// claim's program base; then one `static_proof` image (producer `genesis.copy_alias`, verification `byte_identity`) per ADR 0049
// descriptor, in descriptor order, whose bytes are a source reference into the owning cartridge image (producer evidence: a verbatim
// source-image copy) and whose single mapping is the work-RAM execution base. `claim_index[i]` is the index in `program.mapping_claims`
// of image i's cartridge claim (an alias image: its source claim). Returns nullopt when a descriptor is not owned by exactly one
// structurally valid raw cartridge claim inside the image, leaves the work-RAM window, or the set does not validate -- the same
// fail-closed conditions the alias identities have always enforced. Work-RAM selection, cartridge mirroring and the guard stay here and
// in the emitter; nothing Genesis-specific enters the generic artifact.
struct GenesisM68kExecutableImages {
  ExecutableImageSet set;
  std::vector<std::size_t> claim_index;
};
[[nodiscard]] std::optional<GenesisM68kExecutableImages> genesis_m68k_executable_images(const FrontendProgram &program);

// ADR 0098 / ADR 0268: the program's extra-memory descriptor, the ONE rule shared by the translation-time memory gate, the analysis and the
// emitter: the lock-on rule (the attached cartridge's header may declare it) for a declared lock-on program, the image's own header otherwise.
[[nodiscard]] std::optional<GenesisCartridgeSramDescriptor> genesis_program_extra_memory(const FrontendProgram &program);

// SEG-007-T204 / ADR-0033 (re-homed by the 2026-09-11 operator correction):
// promotes zero or more `external_address_table_candidates` into ordinary
// `external_code_entry_candidates` PROPOSALS -- exactly the same trust class
// ADR-0032's `apply_genesis_code_pointer_table_descriptors` already uses,
// and reusing its exact entry-extraction/candidate-emission logic -- but
// ONLY when independent structural corroboration succeeds; see ADR-0033 for
// the full two-signal agreement rule. This function never reads or writes
// `external_logical_table_descriptor_hints`: ADR-0023's own consumer only
// ever looks up a 2-byte PC-relative offset-word table shape, which this
// 4-byte absolute-code-pointer mechanism structurally cannot produce, so
// promoting into that vector would never be reachable by that lookup.
// Fails closed (no proposals appended) for any candidate that does not
// corroborate. Every appended proposal still must independently survive the
// complete, unweakened ADR-0025 admission walk before it can affect
// generated output -- exact two-signal agreement is corroboration, not a
// universal proof of table identity (see ADR-0033 "Trust boundary").
// Idempotent: calling this more than once with an unchanged
// `external_address_table_candidates` does not duplicate entries (the
// self-terminating walk is deterministic and the shared sort+dedup pass
// collapses re-derived duplicates by address).
void apply_genesis_address_table_corroboration(FrontendProgram &program);
struct StaticEmissionUnit { std::uint32_t ordinal{}; std::string id; std::vector<BlockId> members; BlockId entry_block{}; std::vector<InstructionProvenance> provenance; };
enum class M68kStaticMemoryFactRole { source_read, destination_read, destination_write };
struct M68kStaticMemoryFact { InstructionProvenance operation{}; M68kStaticMemoryFactRole role{M68kStaticMemoryFactRole::source_read}; M68kProgramAddress address{}; M68kMemoryAccessWidth width{M68kMemoryAccessWidth::long_word}; M68kMemoryAccessDirection direction{M68kMemoryAccessDirection::read}; InstructionProvenance source_provenance{}; M68kAbsoluteOperandRegion region{}; std::uint32_t immutable_value{}; };
struct M68kMovemAdjacentLeaFact { InstructionProvenance producer{}; InstructionProvenance consumer{}; std::uint8_t address_register{}; std::uint32_t resolved_base{}; std::vector<std::uint32_t> transfer_values; };
struct M68kOwnedCartridgeRegionFact { MappingClaim claim{}; std::vector<std::uint8_t> resolved_bytes; };
// ADR 0433: a static store whose whole width lies in exactly one cartridge mapping. It has no effect on the immutable image: the runtime's own
// store route discards it (ADR 0354), so its retained fact is a routed operand without a value.
[[nodiscard]] inline bool genesis_static_store_in_cartridge(const std::vector<MappingClaim> &mapping_claims, std::uint32_t address, std::uint32_t width) {
  const MappingClaim *owner = nullptr;
  for (const auto &claim : mapping_claims) {
    if (address < claim.target_begin.value || address >= claim.target_end.value) continue;
    if (owner != nullptr) return false;
    owner = &claim;
  }
  return owner != nullptr && static_cast<std::uint64_t>(address) + width <= owner->target_end.value;
}
struct FrontendAnalysis { M68kFrontendProfile profile{M68kFrontendProfile::direct_flow}; std::vector<M68kDecodedInstruction> decoded; std::vector<M68kIrOperation> ir; DirectFlowAnalysis direct_flow; std::vector<MappingClaim> mapping_claims; std::vector<StaticEmissionUnit> units; std::vector<M68kStaticBlock> static_blocks; std::vector<M68kStaticEdge> static_edges; std::vector<M68kStaticFrame> static_frames; std::vector<M68kStaticMemoryFact> static_memory_facts; std::vector<M68kMovemAdjacentLeaFact> movem_adjacent_lea_facts; std::vector<M68kOwnedCartridgeRegionFact> owned_cartridge_region_facts; std::vector<M68kIndirectTargetEaSet> indirect_target_ea_sets;
  struct ImmutableRomAotEntry {
    M68kDecodedInstruction decoded;
    M68kIrOperation operation;
    MappingClaim source_mapping;
    // SEG-021-T041 / ADR 0049: an alias identity is the same immutable source bytes decoded a second time (by the
    // one existing decoder) at an alternate work-RAM execution base. `decoded`/`operation` provenance carries
    // the EXECUTION address (so relative branches, PC-relative EAs, fallthrough and continuations are
    // execution-relative and absolute targets stay absolute); `alias_source_address` is the immutable source
    // address of the same instruction. `decoded.raw_bytes` are the bytes the runtime guard must find in RAM.
    bool execution_alias{false};
    std::uint32_t alias_source_address{};
    // A materialized work-RAM JMP thunk (guarded like an alias identity, but its bytes have no cartridge source).
    bool materialized_ram_thunk{false};
    // ADR 0271: a statically established work-RAM `JMP (xxx).L` thunk. Its structural identity is the opcode word and the
    // instruction form; the 32-bit destination is a live operand read from RAM at entry, so `decoded`/`operation` carry a
    // representative (zero) operand that is never a fixed successor, never a guard byte and never an exact-PC obligation.
    // Such an entry is also `execution_alias` (a RAM-keyed identity, mandatory for admission) but is not `materialized_ram_thunk`.
    bool ram_jmp_live_operand{false};
    // ADR 0435: one instruction of a routine that a closed, counted loop of the cartridge writes into work RAM from constants (an unrolled
    // copy routine). `decoded.raw_bytes` are the constructed bytes the run-time guard must find, except that the displacement word of a
    // `d16(An)` source (`live_displacement`) is read live. Also `execution_alias`, without a cartridge source of its own.
    bool constructed_ram_routine{false};
    bool live_displacement{false};
    // SEG-153-T044 (ADR 0339/0340): the finite set of ALTERNATE exact encodings of THIS one instruction word of an immutable-copy alias,
    // proven syntactically by constant `MOVE.W #imm,(xxx)` stores executed by code inside the same alias to this address. Each alternate
    // is the same instruction span (same length, same extension words) decoded and lifted by the one existing decoder/lifter; `decoded`
    // and `operation` above are the primary (copied) encoding. The run-time guard admits exactly the primary and these alternates and
    // refuses every other live value; nothing in RAM is decoded at run time. Empty for every non-variant entry (all existing output unchanged).
    struct Variant { M68kDecodedInstruction decoded; M68kIrOperation operation; };
    std::vector<Variant> variants{};
  };
  // Independent executable identities. Provenance lives in `decoded` and
  // `operation`; `source_mapping` preserves the unique immutable byte owner.
  // Membership conveys no root/block/edge/frame/target fact.
  std::vector<ImmutableRomAotEntry> immutable_rom_aot_entries;
  // SEG-007-T174 / ADR-0024: the weaker Tier-2-eligible sibling of
  // `indirect_target_ea_sets` above -- see `M68kUnprovenIndirectControlEaSet`.
  std::vector<M68kUnprovenIndirectControlEaSet> unproven_indirect_control_ea_sets;
  std::optional<M68kStartupIngress> startup_ingress; struct CompletionRecord { InstructionProvenance terminal_rts; M68kProgramAddress sentinel_return_pc; }; std::optional<CompletionRecord> completion;
  // SEG-007-T047 / ADR-0020 §6: the build-time-resolved MC68000 level-6
  // interrupt autovector handler entry (the long word at mapped cartridge
  // image vector-table offset 0x78). Present only when general-startup
  // discovery resolved it and admitted the handler block into the emitted
  // dispatch set; it is a bounded static hardware discovery root entirely
  // outside ADR-0013 §7's seed set S.
  std::optional<M68kProgramAddress> irq6_handler_entry;
  // Compat repair: the IRQ6 vector slot resolves into work RAM (RAM jump-table convention). No handler is rooted;
  // the emitted program stops fail-closed when it would have to deliver a VBlank interrupt.
  bool irq6_vector_in_work_ram{false};
  // ADR 0098: the cartridge's header-declared SRAM (derived from the immutable image). Absolute operands touching its extent are
  // routed to the runtime SRAM owner instead of being folded as immutable ROM.
  std::optional<GenesisCartridgeSramDescriptor> cartridge_sram;
  // ADR 0268: a declared lock-on composite (FrontendProgram::genesis_lock_on). The base image is never mirrored into the
  // pass-through slot ($200000-$3FFFFF); with a 2 MiB image the slot is empty (reads answer the documented empty-slot value).
  bool genesis_lock_on{false};
  bool cartridge_empty_upper_slot{false};
  std::uint32_t irq6_vector_ram_entry{0};  // the work-RAM address the slot points at (valid iff the flag is set)
  // SEG-055: the same RAM jump-table convention for the H-interrupt (vector 28, offset 0x70): no handler is rooted, the
  // work-RAM stub address is retained so a materialized byte-guarded JMP thunk can become the compiled handler entry.
  bool hint_vector_in_work_ram{false};
  std::uint32_t hint_vector_ram_entry{0};
  // SEG-007-T222 / ADR-0037: the build-time-resolved MC68000 vector-5
  // (Zero Divide) handler entry (the long word at mapped cartridge image
  // vector-table offset 0x14), mirroring `irq6_handler_entry`'s own
  // resolution/ownership rule exactly -- present only when general-startup
  // discovery resolved it and admitted the handler block into the emitted
  // dispatch set; a bounded static hardware discovery root entirely outside
  // ADR-0013 §7's seed set S.
  std::optional<M68kProgramAddress> divide_by_zero_handler_entry;
  // SEG-021-T018 / ADR 0043 §3: the build-time-resolved vector-8 (privilege
  // violation) handler entry (vector-table offset 0x20), resolved, rooted and
  // retained by exactly the same rule as `divide_by_zero_handler_entry`.
  std::optional<M68kProgramAddress> privilege_violation_handler_entry;
  // SEG-021-T019 / ADR 0043 §3, §7: the build-time-resolved handler entries of the software-exception vectors
  // (4 illegal instruction, 6 CHK, 7 TRAPV, 10 line 1010, 11 line 1111, 32-47 TRAP #0-#15), keyed by vector
  // number; each is resolved from the immutable vector table, rooted and retained by exactly the vector-5/8 rule
  // (a zero slot installs nothing; a raise of an uninstalled vector stops fail-closed at runtime).
  std::map<std::uint8_t, M68kProgramAddress> software_exception_handler_entries;
  // SEG-007-T174 / ADR-0024: every `FrontendProgram::external_code_entry_
  // candidate` address that discovery actually admitted as a block entry
  // (i.e. every candidate that survived its own independent walk), in the
  // hints file's own sorted/deduplicated order. Like `irq6_handler_entry`,
  // each of these is a legitimate but entry-DISCONNECTED retained root (no
  // static edge from the reset-entry-reachable graph reaches it, by
  // construction -- a validated Ghidra candidate earns emission by surviving
  // its own walk, never by being reachable from the reset entry). Every
  // reachability walk that already seeds itself from `irq6_handler_entry`
  // (`runtime_frontier_eligible` here, and the C4 emission reachability walk
  // in libs/codegen/c11/src/frontend.cpp) also seeds itself from every entry in
  // this list, so a validated candidate's own block is retained/emitted
  // rather than silently pruned as unreachable. Empty by default -- ordinary
  // raw-ROM recompilation never populates it.
  std::vector<M68kProgramAddress> validated_code_entry_candidate_roots;
  // SEG-007-T183 / ADR-0028 §8 (semantic partition boundary vs. bounded
  // diagnostic frontier reporting): every validated destination the
  // aggregated multi-unit static graph can legitimately target independent
  // of the bounded diagnostic `UnresolvedFrontier` report -- the union of
  // admitted offline-unit entries, synthesized resolved-control-target unit
  // entries, synthesized fallthrough-continuation unit entries, validated
  // `validated_code_entry_candidate_roots`, `irq6_handler_entry` (when
  // present), and every Tier-1 finite indirect-target candidate already
  // proven in `indirect_target_ea_sets`. Carries only addresses -- no
  // instructions, edges, or blocks of its own -- and is derived entirely
  // from this same `FrontendAnalysis`'s own already-validated facts; it is
  // NOT a second parallel static program. A stitched edge whose target is a
  // member is a legitimate partition-boundary edge even when that address is
  // not itself represented in the bounded diagnostic frontier report. Empty
  // for a build with no `external_code_entry_candidates` (byte-identical to
  // the pre-T183 route).
  std::set<std::uint32_t> semantic_partition_boundary_addresses;
  // SEG-007-T180 / ADR-0026: normalized instrumentation proving that a broad
  // offline code-entry inventory was validated as bounded independent local
  // units STITCHED into one aggregated static program, rather than the
  // reset-entry walk recursively rediscovering downstream inventory code.
  // Numbers only -- never a raw address. Zeroed for a build with no
  // `external_code_entry_candidates` (byte-identical to the pre-T180 route).
  struct OfflineInventoryStitchMetrics {
    std::uint32_t offline_candidate_count{};
    std::uint32_t admitted_unit_count{};
    std::uint32_t rejected_fatal_probe_failure{};
    std::uint32_t rejected_walk_truncated_budget_cut{};
    std::uint32_t rejected_entry_undecodable{};
    std::uint32_t rejected_other{};
    std::uint32_t stitched_direct_edge_count{};
    std::uint32_t overlapping_unit_agreement_count{};
    std::uint32_t overlapping_unit_conflict_count{};
    std::uint32_t max_local_discovery_instructions{};
    std::uint32_t max_local_discovery_blocks{};
    std::uint32_t aggregate_local_discovery_instructions{};
    std::uint32_t aggregate_local_discovery_blocks{};
    // SEG-007-T180 / ADR-0026 §5, wired by SEG-007-T181 / ADR-0027 §6: the
    // final validated emitted block count and emitted code-address count,
    // populated from the C4 emission stage (libs/codegen/c11/src/frontend.cpp) via
    // the normalized `offline inventory emission` stderr line and merged back
    // by tools/genesis_startup_bridge.py. Zero when the inventory is empty.
    std::uint32_t emitted_block_count{};
    std::uint32_t emitted_code_address_count{};
    // SEG-007-T181 / ADR-0027: fallthrough-continuation partition
    // instrumentation. `stitched_fallthrough_continuation_edge_count` is the
    // aggregate of every Phase-2 pass's `stitched_fallthrough_continuation_edges`
    // (distinct from `stitched_direct_edge_count`).
    // `fallthrough_continuation_unit_count` is the number of continuation roots
    // synthesized to fixpoint; `continuation_synthesis_rounds` is the number of
    // pre-pass fixpoint rounds performed; `ceiling_trips_not_continuation_eligible`
    // counts reset/IRQ6 prefix-boundary-shaped `discovery_budget_exhausted`
    // issues whose address is NOT a continuation root -- the genuine open
    // control-edge frontier diagnostic, unchanged downstream. Numbers only.
    std::uint32_t stitched_fallthrough_continuation_edge_count{};
    std::uint32_t fallthrough_continuation_unit_count{};
    std::uint32_t continuation_synthesis_rounds{};
    std::uint32_t ceiling_trips_not_continuation_eligible{};
    // SEG-007-T182 / ADR-0028: count of units synthesized from
    // statically-resolved+validated direct control-transfer destinations reached
    // at a per-root instruction ceiling. Discovered by the same fixpoint
    // pre-pass as the continuation units, sharing its COUNT ceiling; routed
    // through the existing 4th-arg independent-unit boundary seam. Numbers only.
    // Zero for the empty-inventory / raw route.
    std::uint32_t synthesized_resolved_control_target_unit_count{};
    // SEG-007-T183 / ADR-0028 §8: semantic-partition-boundary-retention vs.
    // bounded-diagnostic-frontier-reporting instrumentation. Numbers only.
    // `semantic_partition_boundary_count` is
    // `semantic_partition_boundary_addresses.size()`.
    // `unresolved_semantic_frontier_count_before_bounding` is the complete,
    // untruncated deduplicated frontier-obligation count computed by
    // `recompiler_sort_dedup_and_project_frontiers`;
    // `diagnostic_frontier_count_after_bounding` is that projection's bounded
    // subset size; `residual_frontier_obligation_count` is its residual
    // count (the two always sum to
    // `unresolved_semantic_frontier_count_before_bounding`).
    // `retained_block_count_before_pruning`/`retained_block_count_after_
    // pruning` are `build_analysis`'s completed-blocks-only prefix's own
    // block count immediately before and after its iterative erase pass.
    // `ingress_retained` records whether the reset/startup entry block
    // survived that same erase pass. All zero/false for a build with no
    // `external_code_entry_candidates`.
    std::uint32_t semantic_partition_boundary_count{};
    std::uint32_t unresolved_semantic_frontier_count_before_bounding{};
    std::uint32_t diagnostic_frontier_count_after_bounding{};
    std::uint32_t residual_frontier_obligation_count{};
    std::uint32_t retained_block_count_before_pruning{};
    std::uint32_t retained_block_count_after_pruning{};
    bool ingress_retained{};
    // SEG-007-T190 / ADR-0031: bounded monotone fixed point over
    // {post-stitch Tier-1 finite-An proof -> late target representation (Stage
    // A) -> acceptance gate -> Tier-1-aware reachable-return resynthesis (Stage
    // B) -> retention}. `late_indirect_closure_rounds` is the number of rounds
    // executed (a converged closure always runs one final no-change round);
    // `late_indirect_target_unit_count` is the number of distinct late Tier-1
    // target candidate addresses admitted and merged as ordinary units by Stage
    // A across every round; `late_indirect_closure_converged` is false only when
    // the explicit round ceiling was reached with a still-changing round (the
    // build then fails closed with `discovery_budget_exhausted`, never silently
    // dropping a sound candidate/target/edge). All zero/false for a route that
    // never proves a late Tier-1 computed-JMP target.
    std::uint32_t late_indirect_closure_rounds{};
    std::uint32_t late_indirect_target_unit_count{};
    bool late_indirect_closure_converged{};
    // SEG-007-T213 / ADR-0026 §7: fixed-point Phase-1 admission instrumentation.
    // `admission_fixed_point_rounds` is the number of validation-pass rounds run
    // over the currently-scheduled/surviving candidate set until convergence:
    // exactly 0 when the initial candidate set is empty (zero-round no-op), and
    // >= 1 whenever it is non-empty (round 0's own pass always counts).
    // `admission_revalidation_count` is the number of per-candidate re-probes
    // performed across all rounds after round 0.
    // `admission_dependency_edge_count` is the size of the recorded
    // candidate-to-boundary dependency relation (0 if the whole-set fallback is
    // used instead of dependency tracking).
    // `rejected_after_dependency_removal_count` is the number of candidates that
    // were admitted in round 0 but rejected in a later round. Numbers only, no
    // raw address.
    std::uint32_t admission_fixed_point_rounds{};
    std::uint32_t admission_revalidation_count{};
    std::uint32_t admission_dependency_edge_count{};
    std::uint32_t rejected_after_dependency_removal_count{};
    // SEG-007-T214 / ADR-0028 §9: authoritative exact direct-control target
    // closure instrumentation. `authoritative_exact_target_count` is the size
    // of the closure obligation set (§9.1) extracted from the initial
    // completed-prefix erase-pass fixpoint. `authoritative_exact_targets_
    // already_represented` counts an obligated target that was already a
    // retained block entry before closure needed to act.
    // `authoritative_exact_targets_materialized` counts a target resolved via
    // §9.2 promotion (already decoded, non-entry) or via a fresh
    // `M68kStaticGraphWalker` unit walk, that ends the single rebuild-and
    // -reprune cycle as a retained block entry.
    // `authoritative_exact_targets_frontier_represented` counts a target that
    // received an actual emitted typed frontier-stop representation (the
    // materialize-then-reprune case, or an immediate validation-failure
    // fallback). `authoritative_exact_targets_rejected` counts a target that
    // could be neither materialized/promoted nor given a valid typed
    // frontier (the §9.1/§9.4 fail-closed case; nonzero here always
    // accompanies a `authoritative_exact_target_closure_exhausted`
    // rejection). `authoritative_exact_closure_rounds` is diagnostic-only
    // (§9.3 -- never itself a cap): 0 when the obligation set was empty or
    // fully already-satisfied without needing the rebuild-and-reprune cycle,
    // 1 once that single cycle ran. `authoritative_exact_targets_
    // unrepresented` must be 0 on every successfully generated program (a
    // nonzero value here without a fail-closed rejection is itself a
    // defect). Numbers only, no raw address.
    std::uint32_t authoritative_exact_target_count{};
    std::uint32_t authoritative_exact_targets_already_represented{};
    std::uint32_t authoritative_exact_targets_materialized{};
    std::uint32_t authoritative_exact_targets_frontier_represented{};
    std::uint32_t authoritative_exact_targets_rejected{};
    std::uint32_t authoritative_exact_closure_rounds{};
    std::uint32_t authoritative_exact_targets_unrepresented{};
    // ADR-0038: rooted representation-then-retention closure over the
    // authoritative erased-entry graph (SEG-007-T233/T234). `adr0038_graph_
    // node_count`/`adr0038_graph_edge_count` are the finite induced graph's
    // own size (0 when the completed-prefix transaction erased no candidate
    // entry -- the ordinary, unaffected case). Roots have zero in-degree,
    // leaves have zero out-degree, and maximum depth is the longest root-to-
    // node relation count. `adr0038_cyclic` is 1 only when
    // the acyclicity proof (closure step 1) failed, in which case every other
    // field below is 0 and the pre-ADR-0038 prefix/frontier is exactly
    // preserved. `adr0038_closure_rounds` counts fixed-point rebuilds (step
    // 6); `adr0038_peeled_component_count` and the deterministic sorted
    // `adr0038_peeled_component_sizes` record the actual whole unreachable
    // retained components atomically forbidden across those rebuilds (step
    // 5); component-only proposals removed with their owners are not retained
    // component nodes. `adr0038_peeled_node_count` is the deduplicated retained
    // component-node total.
    // `adr0038_retained_block_delta` is the signed total prefix block change
    // from the exact pre-ADR-0038 prefix (closure may grow or shrink it).
    // `adr0038_ordinary_retained_
    // graph_node_count` is the distinct graph-state count; with typed and
    // unresolved nodes it sums to graph_node_count. `adr0038_typed_frontier_count` is the number
    // that ended as a validated destination-global `known_but_unemitted_
    // target` proposal; `adr0038_unresolved_node_count` is the remainder with
    // no truthful representation. `adr0038_ceiling_exhausted` is 1 only when
    // the architecture-owned round ceiling (`m68k_transitive_pruned_direct_
    // control_closure_round_ceiling`) was exhausted, which always accompanies
    // a full rollback to the pre-ADR-0038 prefix and frontier. Numbers only,
    // no raw address.
    std::uint32_t adr0038_graph_node_count{};
    std::uint32_t adr0038_graph_edge_count{};
    std::uint32_t adr0038_graph_root_count{};
    std::uint32_t adr0038_graph_leaf_count{};
    std::uint32_t adr0038_graph_max_depth{};
    std::uint32_t adr0038_cyclic{};
    std::uint32_t adr0038_closure_rounds{};
    std::uint32_t adr0038_peeled_component_count{};
    std::vector<std::uint32_t> adr0038_peeled_component_sizes{};
    std::uint32_t adr0038_peeled_node_count{};
    std::int64_t adr0038_retained_block_delta{};
    std::uint32_t adr0038_ordinary_retained_graph_node_count{};
    std::uint32_t adr0038_typed_frontier_count{};
    std::uint32_t adr0038_unresolved_node_count{};
    std::uint32_t adr0038_ceiling_exhausted{};
  };
  OfflineInventoryStitchMetrics offline_inventory_stitch_metrics{}; };
// SEG-007-T185 / ADR-0028 §8 (boundary-retention-vs-representation batch): the
// single shared predicate for "this address is a validated semantic partition
// boundary the aggregated multi-unit static graph may legitimately terminate a
// straight-line run at and target with a representable edge of an existing edge
// kind". Consulted identically by build_analysis's straight-line block
// termination, its completed-prefix erase pass edge-safety check, and C4's own
// per-terminal straight-line-fallthrough edge-target acceptance
// (libs/codegen/c11/src/frontend.cpp), so all four decision paths agree on exactly
// the same set. Never used to admit a NEW address -- membership is derived
// entirely from this FrontendAnalysis's own already-validated facts.
inline bool is_semantic_partition_boundary_address(const FrontendAnalysis &analysis,
                                                   std::uint32_t address) {
  return analysis.semantic_partition_boundary_addresses.contains(address);
}

// Shared analysis/codegen boundary for one independently executable AOT
// operation. Most admitted forms need no CFG edge, call frame, return
// target, static memory fact, or fabricated target fact. `return_from_
// subroutine` is the sole exception (SEG-007-T246): ADR-0011 Decision §1
// already defines generated RTS semantics as a routed stack read validated
// against a deterministic, context-insensitive, whole-program continuation
// authority -- the exact same shared set every ordinary CFG-rooted RTS in
// the program already uses, never a per-RTS/per-callee/per-subroutine set.
// An isolated AOT candidate has no CFG/call/frame context of its OWN, but
// ADR-0011's own membership check needs none: it is a runtime safety net
// against the literal popped stack value, not a per-site reachability
// claim. `runtime_return_target_authority_available` tells this predicate
// whether the caller can actually supply that already-computed whole-
// program authority for the program currently being analyzed/emitted; when
// it cannot (no proven calls exist at all), RTS stays excluded exactly as
// before. Every other call/return/jump/exception-control form remains
// excluded until its own existing semantic owner can establish the same
// fact-free (or, for RTS, existing-whole-program-authority) contract.
// SEG-021-T027: the smallest explicit admission-context signal for the
// runtime-owned brief PC-indexed indirect JMP/JSR (`(d8,PC,Xn)`, word index
// only -- never address-register-indexed, never long-indexed). This exact
// EA shape is the one `jump_general`/`call_general` source form
// `m68k_operation_effect` genuinely never folds to a static
// `M68kPcEffectKind::direct_target` (ADR-0009; the target is only ever
// known at runtime), yet it already has a complete, existing generated-
// native emission owner: the shared dynamic-indirect branch in
// `emit_m68k_operation_c` (libs/codegen/c11/src/m68k.cpp) that computes the
// same runtime EA and checks it against the caller-supplied
// `indirect_candidate_targets` membership set via
// `m68k_indirect_target_member`, exactly as the ordinary C4 route already
// does for this shape. Isolated here (rather than folded into
// `m68k_operation_is_immutable_rom_aot_safe` below) so the AOT admission
// call site can use it to bypass ONLY the generic `has_complete_c_emission`
// probe's `pc != M68kPcEffectKind::none` requirement for this one narrow
// shape, never weakening that requirement for any other kind.
// SEG-021-T033: the pure register-indirect control EA (`JMP (An)`/`JSR (An)`,
// mode 2, no displacement/extension) is the second shape that same shared
// dynamic-indirect branch already lowers (runtime EA = architectural `An`,
// same membership check, same fail-closed stop). Every address register is
// admitted: the SEG-007-T178 A7 exclusion belongs to the Tier-1 finite-value
// domain, which this runtime-membership owner never consults, and the shared
// branch reads the EA before a JSR's continuation push (MC68000 order).
// SEG-021-T034 closes the family: `d16(An)`, `(d8,An,Xn)` and the
// long/address-register index variants of `(d8,PC,Xn)` now lower in that
// shared branch via the existing `m68k_emit_runtime_ea_address` helper.
inline bool m68k_operation_is_runtime_owned_indirect_jump(const M68kIrOperation &operation) {
  if (operation.kind != M68kIrKind::jump_general && operation.kind != M68kIrKind::call_general) return false;
  const auto &ea = operation.source_ea;
  if (ea.mode == M68kEaMode::address_indirect)
    return ea.displacement == 0 && ea.extension_words == 0U;
  // SEG-021-T034: exactly the shapes the shared branch now also lowers
  // through `m68k_emit_runtime_ea_address`: d16(An), (d8,An,Xn) and every
  // (d8,PC,Xn) index bank/size. Remaining control EAs are statically
  // foldable (abs.W/abs.L/d16(PC)), so the whole legal JMP/JSR control-EA
  // family is admitted.
  return ea.mode == M68kEaMode::pc_index8 || ea.mode == M68kEaMode::address_disp16 ||
         ea.mode == M68kEaMode::address_index8;
}

inline bool m68k_operation_is_immutable_rom_aot_safe(const M68kIrOperation &operation,
                                                      bool runtime_return_target_authority_available) {
  switch (operation.kind) {
  case M68kIrKind::subtract_quick_long_d0:
  case M68kIrKind::branch_ne_short:
  case M68kIrKind::branch_always_short:
    // These compatibility-only direct-flow records do not have independent
    // general-startup bodies.  Keep all three outside immutable-ROM AOT: the
    // modern general-startup decoder/lifter owns equivalent operations.
    return false;
  case M68kIrKind::write_moveq:
  case M68kIrKind::general_branch:
  case M68kIrKind::dbcc_loop:
  case M68kIrKind::no_operation:
  case M68kIrKind::write_user_stack_pointer:
  case M68kIrKind::write_swap:
  case M68kIrKind::sign_extend_word:
  case M68kIrKind::sign_extend_long:
  case M68kIrKind::shift_rotate_register:
    return true;
  case M68kIrKind::load_effective_address:
    return operation.destination_ea.mode == M68kEaMode::address_register;
  case M68kIrKind::write_clr:
  case M68kIrKind::logical_not:
  case M68kIrKind::test_operand:
  case M68kIrKind::write_move:
  case M68kIrKind::write_movea:
    // SEG-021-T005: MOVE/MOVEA/CLR/NOT/TST family-level admission. Every
    // legal EA mode of these five mnemonics lowers through the shared C4
    // routed read/write primitives with no CFG edge, call frame, return
    // target or static memory fact: `emit_immutable_rom_aot_body` selects
    // runtime-routed access for absolute and d16(PC) reads, so no resolver
    // fact is required. Auto-updating operands use the operation-local
    // deferred address-register commit (c4-add-family-auto-update-commit-
    // contract.md), which returns from a failed routed access before any
    // architectural state changes; the emitter itself fails closed on any
    // shape it cannot lower (the C4 route-admission gate is unchanged).
    // Legality of the operand modes is owned by decode, not by this
    // predicate.
    return true;
  case M68kIrKind::negate_word:
  case M68kIrKind::negate_extended:
  case M68kIrKind::add_extended:
  case M68kIrKind::subtract_extended:
  case M68kIrKind::compare_memory:
  case M68kIrKind::add_decimal:
  case M68kIrKind::subtract_decimal:
  case M68kIrKind::negate_decimal:
  case M68kIrKind::exchange_registers:
  case M68kIrKind::movep_transfer:
  case M68kIrKind::set_conditional:
  case M68kIrKind::test_and_set:
    // SEG-021-T016: EXG (register-only), MOVEP (d16(An) byte transfers), Scc and TAS (every data-alterable operand)
    // are admitted family-level on the same terms; Scc's Dn timing is the dynamic retirement expression.
    // SEG-021-T014: NEG/NEGX (every data-alterable operand), ADDX/SUBX (Dy,Dx and -(Ay),-(Ax)) and CMPM
    // ((Ay)+,(Ax)+) family-level admission (supersedes the prior NEG.W Dn/d16(An)-only carve-out). Every
    // legal form lowers through the shared C4 routed read/write primitives with no CFG edge, call frame,
    // return target or static memory fact; auto-updating operands use the operation-local deferred
    // address-register commit (c4-add-family-auto-update-commit-contract.md), which returns from a failed
    // routed access before any architectural write. The emitter fails closed on any shape it cannot lower
    // and operand-mode legality is owned by decode.
    return true;
  case M68kIrKind::link_frame:
  case M68kIrKind::unlink_frame:
  case M68kIrKind::movem_transfer:
    // SEG-021-T016: LINK/UNLK and MOVEM (both directions, every legal EA mode) lower through the shared
    // C4 routed read/write primitives with no CFG edge, call frame, return target or static memory
    // fact. LINK pushes onto an A7 local, UNLK reads before any register write, and MOVEM uses one
    // working-EA local with a single final An commit, so a routed stop returns before any An/A7/PC
    // commit (MOVEM memory->register loads already retired into Dn/An before a later stopping slot are
    // the existing c4 MOVEM contract). Operand legality is owned by decode; DIV remains excluded.
    return true;
  case M68kIrKind::read_status_register:
  case M68kIrKind::write_status_register:
  case M68kIrKind::write_condition_codes:
  case M68kIrKind::read_user_stack_pointer:
  case M68kIrKind::logical_immediate_to_ccr:
  case M68kIrKind::logical_immediate_to_sr:
    // SEG-021-T018: the status-register/USP transfer family, family-level admission (supersedes the prior
    // Dn/#imm-only carve-out). Every legal operand mode lowers through the shared routed read/write
    // primitives with no CFG edge, call frame, return target or static memory fact; auto-updating operands
    // use the operation-local deferred address-register commit, and a privileged form in user mode raises
    // vector 8 through the platform before any part of the instruction executes. Operand legality is owned
    // by decode.
    return true;
  case M68kIrKind::multiply_signed_word:
  case M68kIrKind::multiply_unsigned_word:
    // SEG-021-T010: family-level admission, widened from the prior storage-free-only source
    // restriction. Every legal source EA lowers through the shared C4 routed read primitives with
    // no CFG edge, call frame, return target or static memory fact -- the same MOVE-family
    // precedent above (`m68k_emit_materialized_ea_read`/`m68k_emit_runtime_ea_address` handle
    // absolute/PC-relative/indexed reads identically for every family that uses them). Auto-updating
    // sources use the operation-local deferred address-register commit
    // (`m68k_emit_routed_muldiv_auto_update`), which returns from a failed routed access before any
    // architectural write, exactly like the MOVE/logical/bit families. The dynamic retirement
    // expression (`m68k_retirement_cycle_expression`) already accounts for every EA mode via
    // `m68k_effective_address_cycles`, so no timing gap is introduced. Legality of the source EA
    // itself is owned by decode (`m68k_ea_mul_div_source`), not by this predicate.
    return true;
  case M68kIrKind::compare:
  case M68kIrKind::compare_immediate:
  case M68kIrKind::compare_address:
  case M68kIrKind::add:
  case M68kIrKind::add_address:
  case M68kIrKind::add_immediate:
  case M68kIrKind::add_quick:
  case M68kIrKind::subtract:
  case M68kIrKind::subtract_address:
  case M68kIrKind::subtract_immediate:
  case M68kIrKind::subtract_quick:
    // SEG-021-T006: ADD/ADDA/ADDI/ADDQ, SUB/SUBA/SUBI/SUBQ and CMP/CMPA/CMPI family-level
    // admission (supersedes the per-EA-mode carve-outs of SEG-007-T248/T249). Every legal
    // EA mode of these mnemonics lowers through the shared C4 routed read/write primitives
    // with no CFG edge, call frame, return target or static memory fact: a failed routed
    // access returns before any architectural write; auto-updating operands use the
    // operation-local deferred address-register commit (c4-add-family-auto-update-commit-
    // contract.md); compare never writes back. The emitter itself fails closed on any
    // shape it cannot lower (the C4 route-admission gate is unchanged), and legality of the
    // operand modes is owned by decode, not by this predicate.
    return true;
  case M68kIrKind::logical_and:
  case M68kIrKind::logical_and_immediate:
  case M68kIrKind::logical_or:
  case M68kIrKind::logical_or_immediate:
  case M68kIrKind::exclusive_or:
  case M68kIrKind::exclusive_or_immediate:
    // SEG-021-T007: AND/OR/EOR and ANDI/ORI/EORI family-level admission (supersedes the per-EA-mode
    // carve-outs of SEG-007-T249). Every legal EA mode of these mnemonics lowers through the shared C4
    // routed read/write primitives with no CFG edge, call frame, return target or static memory fact;
    // a failed routed access returns before any architectural write; auto-updating operands use the
    // operation-local deferred address-register commit (c4-add-family-auto-update-commit-contract.md).
    // The emitter fails closed on any shape it cannot lower and operand-mode legality is owned by decode.
    return true;
  case M68kIrKind::bit_test:
  case M68kIrKind::bit_change:
  case M68kIrKind::bit_clear:
  case M68kIrKind::bit_set:
    // SEG-021-T008: BTST/BCHG/BCLR/BSET family-level admission (supersedes the per-EA-mode carve-outs of
    // SEG-007-T245/T246). Every legal destination mode lowers through the shared C4 routed read/write
    // primitives with no CFG edge, call frame, return target or static memory fact; a failed routed access
    // returns before any architectural write; auto-updating destinations use the operation-local deferred
    // address-register commit (c4-add-family-auto-update-commit-contract.md); BTST never writes back. The
    // emitter fails closed on any shape it cannot lower and operand-mode legality is owned by decode.
    // The one shared retirement-timing seam must also account for the operation: a candidate with no
    // published static timing row is declined here, at analysis time, exactly like every other codegen-side
    // requirement, so the analysis and codegen boundaries agree and one unaccounted candidate can never
    // invalidate the whole immutable-ROM AOT program (SEG-021-T022 gave `BTST Dn,#<data>` its Table 8-8 row).
    return m68k_instruction_cycles(operation).has_value();
  case M68kIrKind::return_from_subroutine:
    // SEG-007-T246: existing-authority integration, not a new architecture.
    // When the whole-program `runtime_return_target_set` (ADR-0011 Decision
    // §1) is available for this program, admitting RTS reuses its existing
    // semantic owner verbatim -- `emit_m68k_operation_c`'s unchanged
    // `return_from_subroutine` case, gated on `memory->runtime_routing`
    // exactly like every other carve-out in this family, performing the
    // same routed stack read, the same membership check against the same
    // shared set, the same fail-closed non-member path, and the same
    // dispatch-through-`genesis_dispatch` on membership. No new
    // `M68kStaticCall`, frame, `return_to_continuation` edge, caller/callee
    // relation, synthetic continuation, or second return mechanism is
    // introduced; the AOT candidate remains ownerless exactly as ADR-0039
    // already proved is sound for a CFG-frame-free RTS.
    return runtime_return_target_authority_available;
  case M68kIrKind::return_from_exception:
    // SEG-021-T018 / ADR 0043 §5: RTE lowers through the platform's exception-return routine (the M68K-owned
    // exception core bound by the machine: validated routed frame reads, atomic {SR, PC, SSP, inactive SP}
    // commit, deferred-trace refusal) behind the privilege check. Exactly like the C4 route, the restored PC is
    // a generated-runtime fact popped from the frame and continues through the ordinary dispatcher; it needs no
    // graph, frame, return-target set or memory fact.
    return true;
  case M68kIrKind::jump_general:
    // SEG-007-T246 (eighth iteration, same bounded family, same
    // architectural seam): an unconditional JMP whose source EA is one of
    // the three compile-time-constant control-addressing forms (absolute.w,
    // absolute.l, d16(PC) -- exactly `m68k_is_statically_foldable_control_
    // ea`, the same predicate `m68k_operation_effect` itself already
    // consults to set `M68kPcEffectKind::direct_target`) needs no runtime
    // authority, memory access, or register mutation whatsoever:
    // `emit_m68k_operation_c`'s shared `jump_general`/`call_general` case
    // lowers a foldable JMP to nothing but `pc = UINT32_C(<constant>);`
    // (libs/codegen/c11/src/m68k.cpp) -- structurally identical in safety shape
    // to `general_branch`'s own unconditional admission above, and strictly
    // simpler than every memory-EA carve-out elsewhere in this family
    // (there is no EA to read, no address register to protect, no runtime
    // value to validate). The two runtime-only register-relative source
    // forms ((An), d16(An)) never set `direct_target` and stay excluded:
    // they need the same proven-candidate-membership machinery JSR's own
    // indirect forms already require (ADR-0009), an independent question
    // this task does not attempt for JMP.
    // SEG-021-T027: the brief PC-indexed indirect form (word index only)
    // now reuses that exact existing ADR-0009 membership machinery via
    // `m68k_operation_is_runtime_owned_indirect_jump` above -- see that
    // predicate's own doc comment. SEG-021-T033: pure `(An)` now reuses the
    // same owner through that predicate; SEG-021-T034 adds d16(An)/(d8,An,Xn).
    return m68k_is_statically_foldable_control_ea(operation.source_ea) ||
           m68k_operation_is_runtime_owned_indirect_jump(operation);
  case M68kIrKind::call_general:
    // SEG-007-T246 (ninth iteration, same bounded family, same
    // architectural seam): a foldable-target JSR needs no whole-program
    // authority at all -- unlike RTS's return-address validation, the
    // continuation address a CALL pushes is always this exact candidate's
    // own already-known provenance (source address + instruction length),
    // trivially computable per-candidate with no external fact and no
    // dependency on any other proven call/frame/edge.
    // `emit_immutable_rom_aot_body` sets `memory.continuation` from exactly
    // that provenance for every candidate, so the existing, unchanged
    // `call_general`/`bsr_call` lowering (libs/codegen/c11/src/m68k.cpp) pushes
    // the correct value through the same routed-write/alignment/range
    // checks its ordinary CFG-rooted form already uses, then assigns the
    // folded constant callee target -- structurally the JMP carve-out above
    // plus one self-contained, per-candidate routed stack write, never a
    // second call/return mechanism. The two runtime-only register-relative
    // source forms stay excluded, matching JMP's own scope; the callee
    // itself is validated independently at dispatch time, exactly like
    // every other represented-or-not target in this AOT model.
    // SEG-021-T027: the brief PC-indexed indirect form (word index only)
    // reuses the identical existing target-computation/membership owner
    // JSR's own ADR-0009 form already established -- `emit_immutable_rom_
    // aot_body` already sets `memory.continuation` generically for every
    // admitted call_general candidate above, so no new stack/call-frame/
    // return-target architecture is introduced.
    // SEG-021-T033: the same holds for pure `JSR (An)`: the shared
    // branch computes the EA from `An` before the routed continuation push.
    return m68k_is_statically_foldable_control_ea(operation.source_ea) ||
           m68k_operation_is_runtime_owned_indirect_jump(operation);
  case M68kIrKind::bsr_call:
    // BSR's target is always foldable (a relative displacement, never a
    // runtime-only EA) -- the exact same reasoning as call_general above.
    return true;
  case M68kIrKind::shift_rotate_memory:
    // SEG-021-T009: memory-word shift/rotate family-level admission. Every legal destination mode lowers
    // through the shared C4 routed read/write primitives with no CFG edge, call frame, return target or
    // static memory fact; a failed routed access returns before any architectural write; auto-updating
    // destinations use the operation-local deferred address-register commit. Like every other family the
    // one shared retirement-timing seam must account for the operation.
    return m68k_instruction_cycles(operation).has_value();
  case M68kIrKind::push_effective_address:
    // SEG-021-T011: PEA family-level admission, the same reasoning as the
    // MOVE/CLR/NOT/TST family and shift_rotate_memory above. PEA's
    // `source_ea` computes an address only (never reads through it, exactly
    // like LEA), so -- unlike every read/write family above -- it needs no
    // resolver fact at all for any legal EA mode, foldable or not
    // (classify_m68k_c4_gap_shapes never emits a check_fact row for it; see
    // its own comment). Its -(A7) push is lowered through the atomic
    // local-A7-snapshot/deferred-commit technique in emit_m68k_operation_c's
    // push_effective_address case: a failed routed write returns before any
    // architectural write (no partial A7 decrement, matching the write_move
    // Q1-Q5 contract this technique generalizes), so no CFG edge, call
    // frame, or return target is needed either. Unlike DIVS/DIVU below,
    // PEA's C emission is gated only on `memory != nullptr` -- never on
    // `memory->runtime_routing` -- so it passes the shared non-routed
    // `m68k_operation_has_complete_c_emission` probe
    // (libs/codegen/c11/src/m68k.cpp) through its own non-routed fallback
    // branch (the direct-emission path pre-existing direct-emission callers
    // already use), exactly like the MOVE/CLR family above. `pea_cycles`
    // (libs/cpu/m68k/src/timing.cpp) covers every one of PEA's seven legal
    // control-EA classes via the shared `ea()` timing table -- including
    // both brief-format indexed forms this task widened PEA to admit -- so
    // gating on `m68k_instruction_cycles` here (the same defensive pattern
    // BTST/shift_rotate_memory already use) never declines a legal form.
    return m68k_instruction_cycles(operation).has_value();
  case M68kIrKind::divide_signed_word:
  case M68kIrKind::divide_unsigned_word:
    // SEG-021-T035: admitted. `emit_immutable_rom_aot_body` configures the same runtime-routed
    // context (`runtime_routing`, `runtime_object`, the Genesis runtime emitter) as an ordinary routed
    // C4 block, so the existing DIVS.W/DIVU.W lowering -- including the ADR-0037 vector-5 raise and the
    // SEG-021-T010 deferred auto-update commit -- is used verbatim. Completeness is proven by the
    // routed-only probe `validated_immutable_rom_aot_entries` applies to exactly these two kinds
    // (libs/codegen/c11/src/frontend.cpp), leaving the shared non-routed
    // `m68k_operation_has_complete_c_emission` probe unchanged for every other kind. SEG-021-T022: timing is
    // the CPU-owned exact data-dependent DIV rule (no static scalar exists), plus its vector-5 entry time.
    return m68k_instruction_timing(operation).has_value();
  case M68kIrKind::trap_exception:
  case M68kIrKind::trap_on_overflow:
  case M68kIrKind::check_bounds:
  case M68kIrKind::instruction_exception:
    // SEG-021-T019 / ADR 0043 §3, §5: TRAP #n, TRAPV, CHK.W and the instruction-word exceptions lower through the
    // platform's synchronous-exception raise (the M68K-owned entry core bound by the machine: validated six-byte
    // frame on the SSP, build-time-resolved handler, fail-closed when no handler is installed) exactly like the
    // vector-5/vector-8 raises; CHK's bound is read through the shared routed read primitives with the
    // operation-local deferred commit for (An)+/-(An). No CFG edge, frame, return-target set or memory fact is
    // needed: the handler is a build-time dispatch root and the stacked continuation is an ordinary PC. The
    // retiring (not-taken) paths have published static rows.
    return m68k_instruction_cycles(operation).has_value();
  case M68kIrKind::stop_until_interrupt:
    // SEG-021-T020 / ADR 0043 §7: STOP #imm is ANDI-to-SR-shaped (privilege guard, immediate SR write, PC advance)
    // plus the platform's stopped-state mark; the halt/wake is the retirement boundary's scheduler (ADR 0041). It
    // needs no CFG edge, frame, return-target set or memory fact, and retires with the published Table 8-11 row.
    return m68k_instruction_cycles(operation).has_value();
  case M68kIrKind::return_restore_condition_codes:
    // SEG-021-T019 / ADR 0043 §5: RTR pops its CCR/PC frame through the same validated atomic frame-return core as
    // RTE (no privilege check); the restored PC continues through the ordinary dispatcher exactly like RTE's.
    return true;
  }
  return false;
}
enum class StartupBusKind { instruction_read, data_read, data_write, stack_read, stack_write };
struct StartupBusRecord { std::uint64_t ordinal{}; StartupBusKind kind{StartupBusKind::instruction_read}; M68kProgramAddress address{}; std::vector<std::uint8_t> bytes; std::string region; InstructionProvenance instruction{}; };
struct FrontendRejected { M68kFrontendProfile profile{M68kFrontendProfile::direct_flow}; DirectFlowDiagnostic category{}; std::optional<std::string> image_source_id; std::optional<std::string> supplied_image_source_id; std::optional<std::uint64_t> declared_image_byte_length; std::optional<std::uint64_t> actual_image_byte_length; std::optional<M68kProgramAddress> source_address; std::optional<MoveqImageOffset> image_offset; std::optional<InstructionProvenance> provenance; std::optional<std::uint64_t> available_bytes; std::optional<std::uint32_t> requested_length; std::optional<std::uint32_t> instruction_length; std::optional<std::vector<MappingClaim>> mapping_claims; RejectedDirectFlow direct{}; std::vector<StartupBusRecord> accesses; std::optional<ControllerIoAccessShape> controller_io_access_shape; };
// ADR 0013 Decision §6: discovery_prefix_boundary is appended last so no
// existing ordinal moves.
enum class GenesisFrontierClass { unsupported_cpu_form, unsupported_device_access, unsupported_memory_region, unresolved_indirect_target, known_but_unemitted_target, unsupported_interrupt_or_scheduling_event, discovery_prefix_boundary };
struct UnresolvedFrontier { GenesisFrontierClass class_{GenesisFrontierClass::unsupported_cpu_form}; FrontendRejected diagnostic; std::optional<M68kMemoryAccessRequest> access; };
// SEG-007-T064 introduced this as the smallest value that provably covered
// that task's own synthetic Checkpoint 4 multi-exit fixtures. ADR-0014
// Decision §3 raises it 4U -> 64U and re-characterizes it: unlike the
// discovery-resource ceilings just below (m68k_discovery_max_instructions/
// max_blocks), this is NOT a discovery-resource ceiling, is not sized by
// their doubling-search-with-headroom method, and never appears in any
// discovery_budget_exhausted signature (SEG-007-T087 confirmed this by code
// reading). It bounds only the count of `UnresolvedFrontier` records a
// promoted `FrontendPartialProgram` may carry -- i.e. the number of
// `genesis_frontier_stop_<addr>` functions and `runtime->pc` comparison arms
// the generated stop dispatcher contains -- a fixed partial-program
// representation-safety bound, not a completeness parameter. `64U` is
// justified structurally (roughly one third of `m68k_discovery_max_blocks` =
// 192U, rounded to a power of two -- a deliberate fraction, not a tight
// bound) and empirically (about 3.5x the SEG-007-T139 feasibility-spike-
// measured entry-connected frontier of 18 distinct exits on the authorized
// pinned route, a deliberate margin, not a fit). ADR-0014 fixes this value
// and forbids retuning it by route signature or doubling search; see
// docs/decisions/0014-entry-rooted-discovery-prefix-boundary-for-a-fragmented-ancestor.md
// Decision §3 for the full justification.
//
// SEG-007-T183 / ADR-0028 §8 re-characterizes this constant a second time:
// it is now a DIAGNOSTIC-REPORTING bound only, never a whole-program
// semantic-obligation capacity bound. A large validated multi-unit static
// graph may carry more than `m68k_discovery_max_frontier_exits` distinct
// semantic frontier obligations; `recompiler_sort_dedup_and_project_
// frontiers` represents every one of them in its `complete` set (what
// downstream C4 emission actually iterates) and exposes only the first
// `m68k_discovery_max_frontier_exits` deterministically-sorted entries plus a
// normalized residual count in the bounded diagnostic projection
// (`FrontendAnalysis::offline_inventory_stitch_metrics`'s
// `diagnostic_frontier_count_after_bounding` / `residual_frontier_
// obligation_count`). Exceeding it therefore no longer fails the whole
// translation by itself; only `recompiler_sort_dedup_and_bound_frontiers`
// (retained unchanged for any other caller) still rejects on overflow.
inline constexpr std::uint32_t m68k_discovery_max_frontier_exits = 64U;
using FrontendPartialProgram = RecompilerPartialProgram<FrontendAnalysis, UnresolvedFrontier>;
using FrontendResult = std::variant<FrontendAnalysis, FrontendPartialProgram, FrontendRejected>;
using StaticCallReturnResult = std::variant<StaticCallReturnDiscovery, FrontendRejected>;

// Bounded internal static-discovery engineering budgets (NOT Genesis hardware,
// timing, or console-behavior facts). Each is sized by the deterministic
// doubling-search-with-headroom method established by SEG-007-T054/T057 and
// batched by SEG-007-T087: double until the pinned Sonic route's current
// discovery_budget_exhausted signature stops recurring, continue at least one
// further doubled candidate for headroom, then adopt the larger confirmed value
// (or, when no further candidate fits the per-constant 32x-of-original ceiling,
// the largest ceiling-bounded candidate actually tested).
// m68k_discovery_max_instructions: original 8U (SEG-007-T054), ceiling 256U;
//   SEG-007-T087 -> 128U; SEG-007-T117 -> 256U (ceiling; SEG-007-T116's
//   MOVE-from-SR support re-exposed the T041 instruction-budget signature at a
//   larger reachable prefix, 128U still recurred it, 256U clears it, and no
//   further doubled candidate exists within the established ceiling).
inline constexpr std::uint32_t m68k_discovery_max_instructions = 256U;
// m68k_discovery_max_blocks: original 6U (SEG-007-T057), ceiling 32x6 = 192U;
//   SEG-007-T087 -> 48U; unchanged by SEG-007-T117. SEG-007-T118's MOVE <ea>,CCR
//   support re-exposed SEG-007-T055/T056's block-budget discovery_budget_exhausted
//   signature at a larger reachable prefix; SEG-007-T119 re-confirmed it from
//   scratch (deterministic, two byte-identical runs), ran the deterministic
//   doubling search (48U still recurred it; 96U clears it; 192U -- the established
//   32x-of-original ceiling, so no further headroom candidate is reachable -- also
//   clears it deterministically), and adopted the ceiling value 192U. At 192U the
//   pinned route advances to a qualitatively different pipeline boundary: a shared
//   MC68000 decode/lift/IR/C11 unsupported-instruction frontier (a MOVE-family
//   operation word with an indexed addressing mode), handed off to a CPU
//   decode/lift/IR/C11 successor, not another budget widen.
inline constexpr std::uint32_t m68k_discovery_max_blocks = 192U;
// SEG-007-T181 / ADR-0027 §4: the maximum number of synthesized
// fallthrough-continuation units one general-startup discovery may create
// across all fixpoint pre-pass rounds. This is a COUNT ceiling on partitioned
// linear-stretch work, NOT an instruction-budget raise: each continuation unit
// is still independently walked under the unchanged
// m68k_discovery_max_instructions per-root ceiling. A region that would need
// more continuation units than this fails the build closed with a normalized
// discovery_budget_exhausted diagnostic (no loop, no cap raise). Original
// value: one third of m68k_discovery_max_blocks = 192U, rounded to a power of
// two (64U), matching the m68k_discovery_max_frontier_exits sizing method;
// ADR-0027 forbids retuning it by route signature (i.e. no per-ROM/per-route
// special-cased value).
// SEG-007-T219: 64U -> 128U (doubling, the same generic, image-independent
// technique m68k_discovery_max_instructions/m68k_discovery_max_blocks
// themselves use for their own established-ceiling history above -- not a
// route-signature retune). SEG-007-T218's corrected, committed-data-
// conflict-free 197-record platforms/genesis/compat/ inventory resolves genuinely more
// real indirect jumps, making previously-unreachable straight-line code
// reachable; the fixpoint pre-pass needs 114 fallthrough-continuation + 14
// resolved-control-target units (128 total) to legitimately partition it,
// exceeding the original 64U count ceiling while the untouched per-root
// m68k_discovery_max_instructions ceiling is never approached (observed
// max_local_instr=249 < 256 at convergence, confirmed under both a decisive
// ephemeral unlimited-count sanity check and the adopted 128U value,
// deterministic and byte-identical across repeated runs). At 128U the
// existing ADR-0026/0027/0028 partitioning machinery converges the fixpoint
// pre-pass in 4 rounds with zero non-eligible ceiling trips
// (ceiling_trips_not_continuation_eligible=0) and the opted-in canonical
// one-shot route advances past static discovery entirely to a new,
// qualitatively different pipeline boundary: a CPU decode/lift/IR/C11
// unsupported-instruction frontier, handed off to that successor, not
// another budget widen.
// SEG-007-T223: 128U -> 256U by the same bounded generic doubling precedent.
// This remains one shared count ceiling for synthesized partition units, not a
// per-root instruction/block/seed/round budget. The focused synthetic boundary
// fixture exercises a partition requiring more than 128 units, deterministic
// convergence below this value, and a separate over-ceiling fail-closed case.
inline constexpr std::uint32_t m68k_fallthrough_continuation_unit_ceiling = 256U;
// ADR-0038 / SEG-007-T234: the architecture-owned closure-round ceiling for
// the rooted representation-then-retention closure over the authoritative
// erased-entry graph. Every productive round strictly grows the forbidden
// (peeled) node set (step 6 of the deterministic rooted transaction), so the
// number of rounds is already bounded by the finite induced graph's own node
// count; this ceiling is a defense-in-depth backstop, not a count this
// mechanism is expected to approach in practice. Exhausting it fails the
// WHOLE ADR-0038 transaction closed (full rollback to the pre-ADR-0038
// prefix and frontier), never a partial commit. Deliberately independent of
// every other discovery/unit/frontier ceiling above: raising one must never
// be read as raising another.
inline constexpr std::uint32_t m68k_transitive_pruned_direct_control_closure_round_ceiling = 64U;
inline constexpr std::uint32_t m68k_discovery_max_call_frame_depth = 2U;
// ADR-0013 Decision §7 Phase B / §7c: two fixed, production-owned,
// unsearched, image-independent build-time driver constants -- neither
// derived from any ROM and neither a retuning of
// m68k_discovery_max_instructions, which stays the sole per-seed-walk
// resource ceiling (ADR 0011 §4.1).
// m68k_discovery_max_seed_entries: per ADR-0013 §7c, this bounds ONLY the
// Phase B driver's own count of newly promoted runtime-confirmed roots in
// ONE driver invocation (enforced in tools/genesis_startup_bridge.py's
// run_expansion_loop). It is NOT, and must never become, a total-cardinality
// ceiling on the persisted confirmed-root set discover_m68k_general_startup
// receives across the lifetime of a discovery session -- that lifetime total
// is unbounded and monotonically growing by design (§7c). The numeric value
// is chosen to match m68k_discovery_max_frontier_exits's order of magnitude
// (see that constant's own doc comment; this ADR does not claim the two
// bounds interact beyond staying in the same order of magnitude).
// SEG-007-T167 (ADR-0013 Decision §7 amendment): raised 4U -> 5U together
// with m68k_expansion_max_rounds and the tools/genesis_startup_bridge.py
// driver mirrors, from re-confirmed executed evidence -- the authorized
// assisted pinned Phase-B route runs round 5 cleanly with no
// aggregation_conflict and reaches a new deterministic (byte-identical
// generated C across two runs) c4_lowering_gap terminal; a cap of 6
// reproduces the identical round-5 terminal, so 5 is the smallest cap that
// exposes the next real frontier.
// SEG-007-T170 (ADR-0013 Decision §7b amendment): raised 5U -> 8U together
// with m68k_expansion_max_rounds and the driver mirrors, from evidence that
// 5U saturated a second consecutive time on the identical resource-ceiling
// stop class after two real capability fixes; 6U reproduces the identical
// ceiling deterministically, 8U reaches a new deterministic
// c4_lowering_gap terminal at round 7, and 12U reaches the identical
// round-7 terminal. This is a headroom choice among the three evaluated
// candidates (6U/8U/12U), not a proof that 8 is the provably minimal
// sufficient cap -- intermediate values (e.g. 7) were never evaluated. See
// ADR-0013 Decision §7b for the full rationale. Kept synchronized with the
// driver.
// SEG-007-T172 (ADR-0013 Decision §7c amendment): this constant's numeric
// value is UNCHANGED (8U), but its meaning is corrected from a lifetime
// ceiling on the total confirmed-root set to a per-invocation
// newly-promoted-root batch budget; the total confirmed-root set persists
// and grows monotonically across driver invocations via
// tools/genesis_startup_bridge.py's `--checkpoint` mechanism. See ADR-0013
// §7c for the full corrected model.
inline constexpr std::uint32_t m68k_discovery_max_seed_entries = 8U;
// m68k_expansion_max_rounds: per ADR-0013 §7c, the maximum number of
// build/execute/expand rounds ONE Phase B driver invocation may perform
// before yielding a resumable `phase_b_batch_complete` outcome -- an
// independent outer bound that forces one invocation's own termination
// regardless of seed-set state, not a lifetime ceiling on how many rounds a
// discovery session may perform across resumed invocations.
// SEG-007-T167: raised 4U -> 5U with m68k_discovery_max_seed_entries (same
// re-confirmed executed evidence; see that constant's note above).
// SEG-007-T170: raised 5U -> 8U with m68k_discovery_max_seed_entries (same
// re-confirmed executed evidence; see that constant's note above).
// SEG-007-T172: meaning corrected to a per-invocation batch bound (§7c);
// numeric value unchanged.
inline constexpr std::uint32_t m68k_expansion_max_rounds = 8U;

struct FrontendOracleVector { std::string vector_id; std::string fixture_id; std::string image_sha256; CpuVariant cpu_variant{CpuVariant::mc68000}; M68kProgramAddress execution_entry{}; DirectFlowState initial{}; std::vector<std::uint64_t> block_instruction_counts; };
struct FrontendVectorAccepted { BlockProvenance block; MappingClaim mapping_claim; StaticEmissionUnit unit; DirectFlowExecution execution; };
struct FrontendVectorRejected { DirectFlowDiagnostic category{}; std::string vector_id; std::string fixture_id; std::string image_sha256; CpuVariant cpu_variant{CpuVariant::mc68000}; M68kProgramAddress execution_entry{}; std::string expected_fixture_id; std::string expected_image_sha256; CpuVariant expected_cpu_variant{CpuVariant::mc68000}; std::optional<BlockId> block; std::optional<InstructionProvenance> provenance; std::optional<std::vector<MappingClaim>> mapping_claims; };
using FrontendVectorResult = std::variant<FrontendVectorAccepted, FrontendVectorRejected>;

enum class StartupInstructionKind { moveq_d0, move_l_d0_absolute_long, move_l_absolute_long_d1, jsr_absolute_long, rts };
struct StartupInstruction { InstructionProvenance provenance{}; std::vector<std::uint8_t> raw_bytes; StartupInstructionKind kind{StartupInstructionKind::moveq_d0}; std::uint32_t operand{}; M68kDecodedInstruction decoded{}; M68kIrOperation operation{}; };
struct StartupState { std::array<std::uint32_t, 8> d{}; std::array<std::uint32_t, 8> a{}; std::uint16_t sr{}; M68kProgramAddress pc{}; };
struct StartupBoundary { std::uint64_t ordinal{}; StartupState state{}; std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> ram_bytes; std::optional<std::uint64_t> bus_through_ordinal; std::string stop_reason{"continue"}; };
struct StartupReturn { InstructionProvenance source{}; M68kProgramAddress target{}; M68kStaticCall call{}; };
struct StartupExecution { StartupState initial_state{}; std::vector<StartupInstruction> instructions; std::vector<StartupBusRecord> accesses; std::vector<StartupBoundary> boundaries; std::vector<M68kStaticCall> calls; std::vector<StartupReturn> returns; StartupState final_state{}; std::string stop_reason; };
struct StartupFailure { std::uint64_t ordinal{}; std::string category; M68kProgramAddress attempted_source{}; std::optional<MoveqImageOffset> image_offset; std::optional<InstructionProvenance> complete_instruction; std::optional<std::vector<std::uint8_t>> complete_instruction_raw_bytes; std::optional<InstructionProvenance> primary_provenance; std::uint64_t retained_boundary_ordinal{}; std::optional<std::uint64_t> bus_through_ordinal; std::uint64_t available_bytes{}; std::uint32_t requested_length{}; std::optional<std::uint32_t> effective_address; std::optional<std::pair<std::uint32_t, std::uint32_t>> attempted_range; std::optional<std::string> region; std::optional<std::uint32_t> a7; std::optional<M68kStaticCall> call; std::optional<std::uint32_t> expected_continuation; std::optional<std::uint32_t> observed_return_target; std::vector<StartupBusRecord> accesses; std::vector<StartupBoundary> boundaries; };
struct StartupExecutionTestContext { std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> ram_bytes; std::vector<M68kStaticCall> static_call_frames; };
using StartupResult = std::variant<StartupExecution, StartupFailure>;

[[nodiscard]] FrontendResult analyze_m68k_frontend(const FrontendProgram &program);
[[nodiscard]] StaticCallReturnResult discover_m68k_static_call_return(const FrontendProgram &program, const M68kDecodedInstruction &call_decoded, const M68kDecodedInstruction &return_decoded);
[[nodiscard]] FrontendResult discover_m68k_general_startup(const FrontendProgram &program);

// SEG-068-T002 / ADR 0025 section 5a: cross-root aggregation of two proven Tier-1 target sets for one source address.
enum class M68kTier1MergeOutcome { unchanged, unioned, conflict };
[[nodiscard]] bool m68k_tier1_target_set_coherent(const M68kIndirectTargetEaSet &set);
[[nodiscard]] M68kTier1MergeOutcome merge_m68k_tier1_target_sets(M68kIndirectTargetEaSet &into,
                                                                 const M68kIndirectTargetEaSet &from);
[[nodiscard]] std::string format_m68k_general_startup_result(const FrontendAnalysis &analysis);
[[nodiscard]] std::string format_m68k_frontend_result(const FrontendResult &result);
[[nodiscard]] FrontendVectorResult validate_and_execute_m68k_frontend_vector(const FrontendAnalysis &analysis, const FrontendOracleVector &vector, std::string_view expected_fixture_id, std::string_view expected_image_sha256);
[[nodiscard]] StartupResult execute_m68k_frontend_startup(const FrontendAnalysis &analysis, StartupState initial, const StartupExecutionTestContext &test_context = {});
[[nodiscard]] std::string format_genesis_rom_startup_result(const StartupResult &result);

// Genesis command workflows supply validated image/reset inputs; these helpers
// own the literal scenario composition rather than the CLI.
[[nodiscard]] StartupState make_genesis_reset_startup_state(const GenesisResetImageReport &reset);
[[nodiscard]] FrontendProgram make_genesis_reset_startup_program(std::vector<std::uint8_t> bytes,
                                                                   const StartupState &initial,
                                                                   bool general_startup);
[[nodiscard]] std::optional<FrontendProgram> make_genesis_bridge_startup_program(
    std::vector<std::uint8_t> bytes, std::uint32_t mapping_base, std::uint32_t entry,
    std::optional<std::pair<std::uint32_t, std::uint32_t>> synthetic_completion);
// The canonical bridge preparation owns the Genesis reset handoff: it maps
// the complete input at cartridge base zero and uses the validated reset PC
// and SSP as the execution ingress.  Explicit synthetic preparations use the
// overload above so their mapping and entry remain independently stated.
[[nodiscard]] std::optional<FrontendProgram> make_genesis_reset_bridge_startup_program(
    std::vector<std::uint8_t> bytes, const GenesisResetImageReport &reset,
    std::optional<std::pair<std::uint32_t, std::uint32_t>> synthetic_completion);

} // namespace segarecomp
