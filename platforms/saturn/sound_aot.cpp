#include "segarecomp/codegen/c11/m68k.hpp"
#include "segarecomp/cpu/m68k/control_successors.hpp"
#include "segarecomp/cpu/m68k/decode.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string_view>

namespace {
using namespace segarecomp;
using Context = const M68kMemoryEmissionContext &;
using Text = std::string_view;
using Width = M68kMemoryAccessWidth;

// Platform access seam for the existing static MC68000 backend.
struct SoundEmitter final : M68kRuntimeCEmitter {
  std::string instruction_source(const M68kIrOperation &) const override { return "0"; }
  Text default_provenance_helper() const override { return ""; }
  std::string routed_read(Context, Text addr, Text value, Text, Width size) const override {
    return "uint32_t " + std::string(value) + "; if (!sat_audio_read(m," + std::string(addr) + "," +
           std::to_string(unsigned(size)) + ",&" + std::string(value) + ")) return SH2_BUS_ERROR;\n";
  }
  std::string routed_write(Context, Text addr, Text, Width size, Text value) const override {
    return "if (!sat_audio_write(m," + std::string(addr) + "," + std::to_string(unsigned(size)) +
           "," + std::string(value) + ")) return SH2_BUS_ERROR;\n";
  }
  std::string return_pop_guard(Context, Text) const override {
    return "{ uint32_t m68k_observed_return; if (!sat_audio_read(m,a[7],4,&m68k_observed_return))"
           " return SH2_BUS_ERROR; ";
  }
  std::string call_push_guard(Context c, Text, bool) const override {
    return "{{ uint32_t m68k_new_a7=a[7]-4u; if (!sat_audio_write(m,m68k_new_a7,4," +
           std::to_string(c.continuation) + "u)) return SH2_BUS_ERROR; ";
  }
  std::string unresolved_indirect_stop(Context) const override { return "{ return SH2_MISSING; }\n"; }
  std::string divide_by_zero(Context, uint32_t, uint32_t) const override { return "return SH2_BAD_INPUT; }"; }
  std::string exception_return(Context) const override {
    return "{ uint32_t m68k_rte_pc; if (!sat_audio_return(m,1,&m68k_rte_pc)) return SH2_BUS_ERROR; ";
  }
  std::string privilege_violation(Context, uint32_t, uint32_t) const override { return "return SH2_BAD_INPUT;"; }
  std::string trace_deferred_stop(Context) const override { return "return SH2_BAD_INPUT;"; }
  std::string software_exception(Context, uint32_t, uint32_t, uint32_t) const override { return "return SH2_BAD_INPUT;"; }
  std::string condition_code_return(Context) const override {
    return "{ uint32_t m68k_rtr_pc; if (!sat_audio_return(m,0,&m68k_rtr_pc)) return SH2_BUS_ERROR; ";
  }
  std::string stopped_state(Context) const override { return "s->stopped=1;"; }
};
} // namespace

int main(int argc, char **argv) {
  if (argc < 2 || argc > 1026)
    return 2;
  std::ifstream file(argv[1], std::ios::binary);
  std::vector<uint8_t> data(524288);
  if (!file.read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(data.size())) || file.peek() != EOF)
    return 2;
  unsigned entry = 0;
  for (unsigned i = 4; i < 8; ++i)
    entry = entry * 256 + data[i];
  if (entry < 8 || entry >= data.size() || (entry & 1))
    return 2;
  // Explicit, reviewed roots for computed transfers. No live target discovery.
  std::vector<uint32_t> targets;
  for (int i = 2; i < argc; ++i) {
    std::string_view text = argv[i];
    uint32_t target = 0;
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, target, 16);
    if (result.ec != std::errc{} || result.ptr != end || target < 8 ||
        target >= data.size() || (target & 1))
      return 2;
    targets.push_back(target);
  }
  std::sort(targets.begin(), targets.end());
  if (std::adjacent_find(targets.begin(), targets.end()) != targets.end())
    return 2;
  SoundEmitter emitter;
  std::set<unsigned> seen, pending{entry};
  pending.insert(targets.begin(), targets.end());
  std::ostringstream output;
  output << R"(#include "sound.h"
#include "segarecomp/cpu/m68k/timing_core.h"
#include <string.h>
sh2_stop sat_audio_step(sat_machine *m, unsigned *cycles) {
  sat_audio *s=&m->audio;
  uint32_t *a=s->a, *d=s->d;
  uint8_t m68k_dbcc_took_branch=0,m68k_scc_true=0;
  uint16_t m68k_timing_mul_source=0,m68k_timing_div_divisor=0;
  uint32_t m68k_timing_div_dividend=0;
  (void)a; (void)d; (void)m68k_scc_true; (void)m68k_dbcc_took_branch;
  (void)m68k_timing_div_dividend; (void)m68k_timing_mul_source; (void)m68k_timing_div_divisor;
  uint32_t pc=s->pc;
  switch (pc) {
)";
  while (!pending.empty()) {
    unsigned pc = *pending.begin();
    pending.erase(pending.begin());
    if (pc >= data.size() || (pc & 1) || !seen.insert(pc).second)
      continue;
    auto decoded = decode_m68k_instruction(data, {CpuVariant::mc68000, {TargetAddressSpace::m68k_program, pc}, {pc}},
                                           M68kDecodeProfile::general_startup);
    auto ins = std::get_if<M68kDecodedInstruction>(&decoded);
    if (!ins) {
      if (pc == entry || std::binary_search(targets.begin(), targets.end(), pc))
        return 2;
      continue;
    }
    auto op = lift_m68k_instruction(*ins);
    auto edges = m68k_control_successors(op);
    M68kMemoryEmissionContext c;
    c.continuation = pc + ins->provenance.length.value;
    c.address_registers = "a";
    c.user_stack_pointer = "s->usp";
    c.program_counter = "pc";
    c.ram_array = "m->sound_ram";
    c.linear_memory_end = static_cast<uint32_t>(data.size());
    c.indirect_candidate_targets = targets;
    c.runtime_emitter = &emitter;
    c.runtime_routing = true;
    c.runtime_object = "m";
    c.test_operand_access = M68kOperandAccess::runtime_routed;
    c.movem_transfer_access.resize(static_cast<size_t>(std::popcount(op.movem_register_mask)), M68kOperandAccess::runtime_routed);
    c.timing_mul_source = "m68k_timing_mul_source";
    c.timing_div_dividend = "m68k_timing_div_dividend";
    c.timing_div_divisor = "m68k_timing_div_divisor";
    c.timing_dbcc_taken = "m68k_dbcc_took_branch";
    c.timing_scc_true = "m68k_scc_true";
    auto body = emit_m68k_operation_c(op, "d", "s->sr", "", &c);
    auto timing = m68k_timing_c_expression(op);
    if (body.empty() || !timing) {
      if (pc == entry || std::binary_search(targets.begin(), targets.end(), pc))
        return 2;
      continue;
    }
    output << "case " << pc << ": { if(memcmp(m->sound_ram+" << pc << ",(const uint8_t[]){";
    for (unsigned j = pc; j < c.continuation; ++j)
      output << unsigned(data.at(j)) << ",";
    output << "}," << c.continuation-pc << ")) return SH2_CHANGED;\n" << body
              << "\n*cycles=" << *timing << "; s->pc=pc; return SH2_OK; }\n";
    for (auto edge : edges.successors)
      pending.insert(edge.target);
    if (edges.stacked == M68kStackedContinuationKind::call_continuation)
      pending.insert(edges.stacked_address);
  }
  output << "default: return SH2_MISSING; } }\n";
  std::cout << output.str();
  return std::cout.good() ? 0 : 1;
}
