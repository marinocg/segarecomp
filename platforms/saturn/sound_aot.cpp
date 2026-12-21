#include "map_files.hpp"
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

namespace {
// One 512 KiB sound RAM image with its explicit computed-transfer roots.
struct SoundImage {
  std::vector<uint8_t> data;
  unsigned entry = 0;
  std::vector<uint32_t> targets;
};

bool reset_entry(SoundImage &image) {
  image.entry = 0;
  for (unsigned i = 4; i < 8; ++i)
    image.entry = image.entry * 256 + image.data[i];
  return image.entry >= 8 && image.entry < image.data.size() && !(image.entry & 1);
}

bool load(int first, int last, char **argv, SoundImage &image) {
  if (first >= last)
    return false;
  std::ifstream file(argv[first], std::ios::binary);
  image.data.assign(524288, 0);
  if (!file.read(reinterpret_cast<char *>(image.data.data()), static_cast<std::streamsize>(image.data.size())) ||
      file.peek() != EOF)
    return false;
  if (!reset_entry(image))
    return false;
  // Explicit, reviewed roots for computed transfers. No live target discovery.
  for (int i = first + 1; i < last; ++i) {
    std::string_view text = argv[i];
    uint32_t target = 0;
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data(), end, target, 16);
    if (result.ec != std::errc{} || result.ptr != end || target < 8 || target >= image.data.size() ||
        (target & 1))
      return false;
    image.targets.push_back(target);
  }
  std::sort(image.targets.begin(), image.targets.end());
  return std::adjacent_find(image.targets.begin(), image.targets.end()) == image.targets.end();
}

// Emits one switch over the image's reachable instructions. A multi-image
// program marks an unmatched or uncompiled PC through *other instead of
// stopping, so the dispatcher can offer the PC to the next image. Every case
// compares its instruction bytes before any side effect.
bool emit(const SoundImage &image, bool multi, std::ostringstream &output) {
  const auto &data = image.data;
  const auto &targets = image.targets;
  const unsigned entry = image.entry;
  const char *mismatch = multi ? "{ *other=1; return SH2_CHANGED; }" : "return SH2_CHANGED;";
  SoundEmitter emitter;
  std::set<unsigned> seen, pending{entry};
  pending.insert(targets.begin(), targets.end());
  output << R"(  sat_audio *s=&m->audio;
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
      if (pc == entry || std::binary_search(targets.begin(), targets.end(), pc)) {
        std::cerr << "saturn-sound-aot: root 0x" << std::hex << pc << " is not compilable code\n";
        return false;
      }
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
      if (pc == entry || std::binary_search(targets.begin(), targets.end(), pc)) {
        std::cerr << "saturn-sound-aot: root 0x" << std::hex << pc << " is not compilable code\n";
        return false;
      }
      continue;
    }
    output << "case " << pc << ": { if(memcmp(m->sound_ram+" << pc << ",(const uint8_t[]){";
    for (unsigned j = pc; j < c.continuation; ++j)
      output << unsigned(data.at(j)) << ",";
    output << "}," << c.continuation-pc << ")) " << mismatch << "\n" << body
              << "\n*cycles=" << *timing << "; s->pc=pc; return SH2_OK; }\n";
    for (auto edge : edges.successors)
      pending.insert(edge.target);
    if (edges.stacked == M68kStackedContinuationKind::call_continuation)
      pending.insert(edges.stacked_address);
  }
  output << (multi ? "default: *other=2; return SH2_MISSING; } }\n" : "default: return SH2_MISSING; } }\n");
  return true;
}
} // namespace

int main(int argc, char **argv) {
  if (argc < 2 || argc > 1026)
    return 2;
  // Images are separated by "--". A later image is a program the guest
  // uploads over an earlier one, for example a title replacing the
  // firmware sound driver; each keeps its own reset entry and roots.
  std::vector<SoundImage> images;
  // `--map MAP FIRMWARE TRACK [DERIVED]`: the programs a recompilation map
  // names by source, instead of sound RAM images (ADR 0379).
  const bool mapped = argc >= 5 && std::string_view(argv[1]) == "--map";
  if (mapped) {
    saturn::LoadedMap loaded;
    if (!saturn::load_map(argv[2], argv[3], argv[4], {argv + 5, static_cast<size_t>(argc - 5)}, loaded,
                          std::cerr))
      return 2;
    for (size_t k = 0; k < loaded.map.sound.size(); ++k) {
      SoundImage image;
      image.data = std::move(loaded.resolved.sound[k]);
      image.targets = loaded.map.sound[k].roots;
      if (image.data.empty() || !reset_entry(image)) {
        std::cerr << "saturn-sound-aot: sound program " << k
                  << (image.data.empty() ? " needs a derivation output\n" : " has no usable reset vector\n");
        return 2;
      }
      images.push_back(std::move(image));
    }
    if (images.empty())
      return 2;
  }
  for (int first = 1; !mapped && first < argc;) {
    int last = first;
    while (last < argc && std::string_view(argv[last]) != "--")
      ++last;
    SoundImage image;
    if (!load(first, last, argv, image) || images.size() == 8)
      return 2;
    images.push_back(std::move(image));
    first = last + 1;
    if (last + 1 == argc)
      return 2;
  }
  std::ostringstream output;
  output << R"(#include "sound.h"
#include "segarecomp/cpu/m68k/timing_core.h"
#include <string.h>
)";
  if (images.size() == 1) {
    output << "sh2_stop sat_audio_step(sat_machine *m, unsigned *cycles) {\n";
    if (!emit(images[0], false, output))
      return 2;
  } else {
    for (size_t k = 0; k < images.size(); ++k) {
      output << "static sh2_stop sat_audio_image" << k
             << "(sat_machine *m, unsigned *cycles, int *other) {\n";
      if (!emit(images[k], true, output))
        return 2;
    }
    output << "sh2_stop sat_audio_step(sat_machine *m, unsigned *cycles) {\n"
              "  int changed = 0;\n";
    for (size_t k = 0; k < images.size(); ++k)
      output << "  { int other = 0; sh2_stop r = sat_audio_image" << k
             << "(m, cycles, &other); if (!other) return r; changed |= other == 1; }\n";
    output << "  return changed ? SH2_CHANGED : SH2_MISSING;\n}\n";
  }
  std::cout << output.str();
  return std::cout.good() ? 0 : 1;
}
