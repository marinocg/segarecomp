#pragma once
// Generates the C program of a cartridge: 68000 code by guest address, SH-2 code by content.
// What to compile comes from a recompilation map (docs/product/32x-recompilation-map.md).
#include "segarecomp/codegen/c11/m68k.hpp"
#include "segarecomp/codegen/c11/sh2.hpp"
#include "segarecomp/codegen/c11/translation_units.hpp"
#include "segarecomp/cpu/m68k/control_successors.hpp"
#include "segarecomp/cpu/m68k/decode.hpp"
#include "segarecomp/cpu/sh2/decode.hpp"
#include "segarecomp/s32x_map.hpp"
#include <algorithm>
#include <bit>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace segarecomp::s32x {
constexpr unsigned kPage = 10; // S32X_PAGE of machine.h

using s32x_map::MainSpace;
using s32x_map::Map;

// The 68000 backend's seam to the machine: every access and exception is a call into it.
struct MainEmitter final : M68kRuntimeCEmitter {
  using Context = const M68kMemoryEmissionContext &;
  using Text = std::string_view;
  using Width = M68kMemoryAccessWidth;
  static std::string raise(unsigned vector, uint32_t pc, uint32_t cycles) {
    return "{ (void)s32x_main_exception(m," + std::to_string(vector) + "u," + std::to_string(pc) + "u," +
           std::to_string(cycles) + "u); return; }";
  }
  std::string instruction_source(const M68kIrOperation &) const override { return "0"; }
  Text default_provenance_helper() const override { return ""; }
  std::string routed_read(Context, Text at, Text value, Text, Width size) const override {
    return "uint32_t " + std::string(value) + "; if (!s32x_main_read(m," + std::string(at) + "," +
           std::to_string(unsigned(size)) + ",&" + std::string(value) + ")) return;\n";
  }
  std::string routed_write(Context, Text at, Text, Width size, Text value) const override {
    return "if (!s32x_main_write(m," + std::string(at) + "," + std::to_string(unsigned(size)) + "," +
           std::string(value) + ")) return;\n";
  }
  std::string return_pop_guard(Context, Text) const override {
    return "{ uint32_t m68k_observed_return; if (!s32x_main_read(m,a[7],4,&m68k_observed_return)) return; ";
  }
  std::string call_push_guard(Context c, Text, bool) const override {
    return "{{ uint32_t m68k_new_a7=a[7]-4u; if (!s32x_main_write(m,m68k_new_a7,4," +
           std::to_string(c.continuation) + "u)) return; ";
  }
  std::string unresolved_indirect_stop(Context) const override {
    return "{ s32x_main_stop(m,S32X_MAIN_MISSING,pc); return; }\n";
  }
  std::string divide_by_zero(Context, uint32_t next, uint32_t cycles) const override {
    return raise(5, next, cycles) + " }";
  }
  std::string exception_return(Context) const override {
    return "{ uint32_t m68k_rte_pc; if (!s32x_main_return(m,1,&m68k_rte_pc)) return; ";
  }
  std::string privilege_violation(Context, uint32_t pc, uint32_t cycles) const override {
    return raise(8, pc, cycles);
  }
  std::string trace_deferred_stop(Context) const override {
    return "{ s32x_main_stop(m,S32X_MAIN_FORM,pc); return; }";
  }
  std::string software_exception(Context, uint32_t vector, uint32_t pc, uint32_t cycles) const override {
    return raise(vector, pc, cycles);
  }
  std::string condition_code_return(Context) const override {
    return "{ uint32_t m68k_rtr_pc; if (!s32x_main_return(m,0,&m68k_rtr_pc)) return; ";
  }
  std::string stopped_state(Context) const override { return "genesis_m68k_enter_stopped_state(g);"; }
};

struct MainCounts {
  size_t instructions = 0, pages = 0;
  std::vector<uint32_t> refused; // roots that are no instruction
};

// The functions of one space and its page table `s32x_s<id>`. Code is followed from the roots
// through every edge known from the instruction itself.
inline MainCounts emit_main(std::ostream &out, unsigned id, const MainSpace &space,
                            std::span<const uint8_t> rom, std::set<uint32_t> *known = nullptr) {
  MainCounts counts;
  const std::vector<uint8_t> bytes(rom.begin() + space.rom, rom.begin() + space.rom + space.size);
  const MainEmitter emitter;
  const bool copied = space.address >= 0xe00000u;
  std::map<uint32_t, std::map<uint32_t, std::string>> pages;
  std::set<uint32_t> here, pending(space.roots.begin(), space.roots.end());
  std::set<uint32_t> &seen = known ? *known : here; // what an earlier call has compiled
  const std::set<uint32_t> roots = pending;
  while (!pending.empty()) {
    const uint32_t pc = *pending.begin() & 0xffffffu;
    pending.erase(pending.begin());
    const uint32_t at = pc - space.address;
    if (at >= space.size || (pc & 1) || !seen.insert(pc).second)
      continue;
    // The decoder takes the address of the first byte; the instruction is at most ten bytes.
    const std::vector<uint8_t> window(bytes.begin() + at, bytes.begin() + std::min(static_cast<uint32_t>(bytes.size()), at + 10));
    const auto decoded = decode_m68k_instruction(
        window, {CpuVariant::mc68000, {TargetAddressSpace::m68k_program, pc}, {0}},
        M68kDecodeProfile::general_startup);
    const auto *instruction = std::get_if<M68kDecodedInstruction>(&decoded);
    std::string body;
    std::optional<std::string> timing;
    M68kMemoryEmissionContext c;
    M68kControlSuccessors edges;
    if (instruction) {
      const auto op = lift_m68k_instruction(*instruction);
      edges = m68k_control_successors(op);
      c.continuation = pc + static_cast<uint32_t>(instruction->provenance.length.value);
      c.address_registers = "a";
      c.user_stack_pointer = "g->usp";
      c.program_counter = "pc";
      c.runtime_emitter = &emitter;
      c.runtime_routing = true;
      c.runtime_object = "g";
      c.compiled_entry_lookup_symbol = "s32x_main_target";
      c.test_operand_access = M68kOperandAccess::runtime_routed;
      c.movem_transfer_access.resize(static_cast<size_t>(std::popcount(op.movem_register_mask)),
                                     M68kOperandAccess::runtime_routed);
      c.timing_mul_source = "m68k_timing_mul_source";
      c.timing_div_dividend = "m68k_timing_div_dividend";
      c.timing_div_divisor = "m68k_timing_div_divisor";
      c.timing_dbcc_taken = "m68k_dbcc_took_branch";
      c.timing_scc_true = "m68k_scc_true";
      body = emit_m68k_operation_c(op, "d", "g->sr", "", &c);
      if (const auto cycles = m68k_timing_c_expression(op))
        timing = std::string(*cycles);
    }
    if (body.empty() || !timing) {
      if (roots.contains(pc))
        counts.refused.push_back(pc);
      continue;
    }
    std::ostringstream text;
    if (copied) {
      text << "if(memcmp(g->work_ram+" << (pc & 0xffffu) << ",\"";
      static constexpr char digit[] = "0123456789abcdef";
      for (uint32_t i = at; i < at + (c.continuation - pc); ++i)
        text << "\\x" << digit[bytes[i] >> 4] << digit[bytes[i] & 15];
      text << "\"," << c.continuation - pc << "))return;\n";
    }
    text << body << "\ncycles=" << *timing << ";}break;\n";
    pages[pc >> kPage][pc] = text.str();
    ++counts.instructions;
    for (const auto &edge : edges.successors)
      pending.insert(edge.target);
    if (edges.stacked == M68kStackedContinuationKind::call_continuation)
      pending.insert(edges.stacked_address);
  }
  const auto name = [&](uint32_t page) {
    return "s32x_s" + std::to_string(id) + "_" + std::to_string(page);
  };
  for (const auto &[page, entries] : pages) {
    const std::string declaration = "void " + name(page) + "(s32x_machine *m, GenesisRuntime *g)";
    ShardUnitScope scope(out, "main", (uint64_t{id} << 24) + page, declaration);
    out << "static " << declaration
        << " {\nuint32_t *const a=g->a,*const d=g->d;(void)a;(void)d;\nfor(;;){\nuint32_t pc=g->pc,cycles;\n"
           "uint8_t m68k_dbcc_took_branch=0,m68k_scc_true=0;uint16_t m68k_timing_mul_source=0,m68k_timing_div_divisor=0;uint32_t m68k_timing_div_dividend=0;\n"
           "(void)m68k_dbcc_took_branch;(void)m68k_scc_true;(void)m68k_timing_mul_source;(void)m68k_timing_div_divisor;(void)m68k_timing_div_dividend;\nswitch(pc){\n";
    for (const auto &[pc, text] : entries)
      out << "case " << pc << "u:{" << text;
    out << "default:return;\n}\ng->pc=pc&0xffffffu;\nif(!s32x_main_retire(m,g,cycles))return;\n}}\n";
  }
  counts.pages = pages.size();
  out << "static const s32x_page s32x_s" << id << "[]={";
  if (space.size)
    for (uint32_t page = space.address >> kPage; page <= (space.address + space.size - 1) >> kPage; ++page)
      out << (pages.contains(page) ? name(page) : "0") << ",";
  out << "0};\n";
  return counts;
}

// What the SH-2 emitter needs before any other image: a loop, at an address nothing has.
inline ExecutableImageSet idle_image() {
  ExecutableImageSet set;
  set.cpu = CpuVariant::sh2;
  set.platform_selector = true;
  ExecutableImage image;
  image.id = {1};
  image.bytes = {0xaf, 0xfe, 0x00, 0x09};
  image.mappings = {{0xbffffff0u, 0, 4}};
  image.verification = ImageVerification::byte_identity;
  image.provenance = {ImageAuthority::immutable_input, "s32x.idle", {}};
  set.images.push_back(std::move(image));
  return set;
}

struct Generated {
  std::string error;
  size_t main_instructions = 0, main_pages = 0, sub_words = 0, sub_bodies = 0, sub_blocks = 0;
};

// The whole program but its sound images. `rom` is the cartridge the map is for.
inline Generated generate(std::ostream &out, const Map &selection, std::span<const uint8_t> rom,
                          std::string_view sha256) {
  Generated result;
  shard_begin_header(out);
  out << "#include \"machine.h\"\n#include \"segarecomp/cpu/m68k/timing_core.h\"\n#include <string.h>\n";
  shard_end_header(out);
  std::vector<sh2::DynamicImage> dynamic;
  for (const auto &code : selection.sub) {
    sh2::DynamicImage image;
    image.id = static_cast<uint32_t>(dynamic.size() + 2);
    image.bytes.assign(rom.begin() + code.rom, rom.begin() + code.rom + code.size);
    for (const auto &[offset, length] : code.ranges)
      for (uint32_t at = offset; at < offset + length; at += 2)
        image.offsets.push_back(at);
    std::erase_if(image.offsets, [&](uint32_t at) {
      return sh2::decode(static_cast<uint16_t>(image.bytes[at] << 8 | image.bytes[at + 1])).effect ==
             sh2::Effect::reject;
    });
    if (image.offsets.empty()) {
      result.error = "an SH-2 code entry holds no instruction";
      return result;
    }
    // Any value the program may put into an immediate byte is compiled beside the cartridge's.
    for (const uint32_t at : code.patched)
      for (unsigned low = 0; low < 256; ++low) {
        const auto word = static_cast<uint16_t>(unsigned{image.bytes[at]} << 8 | low);
        if (low != image.bytes[at + 1] && sh2::decode(word).effect != sh2::Effect::reject &&
            std::binary_search(image.offsets.begin(), image.offsets.end(), at))
          image.variants.push_back({at, word});
      }
    result.sub_words += image.offsets.size();
    dynamic.push_back(std::move(image));
  }
  const auto emitted = sh2::emit(out, idle_image(), dynamic);
  if (!emitted.error.empty()) {
    result.error = emitted.error;
    return result;
  }
  result.sub_bodies = emitted.shared_bodies, result.sub_blocks = emitted.blocks;
  for (size_t i = 0; i < selection.main.size(); ++i) {
    const auto counts = emit_main(out, static_cast<unsigned>(i), selection.main[i], rom);
    if (!counts.refused.empty()) {
      std::ostringstream why;
      why << "68000 root 0x" << std::hex << counts.refused.front() << " is not compilable code";
      result.error = why.str();
      return result;
    }
    result.main_instructions += counts.instructions, result.main_pages += counts.pages;
  }
  out << "static const s32x_code s32x_codes[]={\n";
  for (size_t i = 0; i < dynamic.size(); ++i)
    out << "{" << dynamic[i].id << "," << dynamic[i].offsets.back() + 2 << ",sh2_d" << dynamic[i].id << "_w,sh2_d"
        << dynamic[i].id << "_a," << selection.sub[i].rom << "},\n";
  out << "{0}};\nstatic const s32x_space s32x_spaces[]={\n";
  for (size_t i = 0; i < selection.main.size(); ++i)
    out << "{" << selection.main[i].address << "," << selection.main[i].rom << "," << selection.main[i].size
        << ",s32x_s" << i << "},\n";
  out << "{0}};\nstatic const uint32_t s32x_jumps[]={";
  for (const auto at : selection.jumps)
    out << at << ",";
  out << "0};\nconst s32x_program s32x_compiled={\"" << sha256 << "\"," << rom.size() << ",s32x_codes,"
      << selection.sub.size() << ",s32x_spaces," << selection.main.size() << ",s32x_jumps,"
      << selection.jumps.size() << "};\n";
  return result;
}
} // namespace segarecomp::s32x
