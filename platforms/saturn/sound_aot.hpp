#pragma once
// Generates the C program of the sound processor from sound RAM images.
#include "found_file.hpp"
#include "map_files.hpp"
#include "segarecomp/codegen/c11/m68k.hpp"
#include "segarecomp/cpu/m68k/control_successors.hpp"
#include "segarecomp/cpu/m68k/decode.hpp"
#include <algorithm>
#include <bit>
#include <charconv>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string_view>

namespace segarecomp::saturn::sound {
using Context = const M68kMemoryEmissionContext &;
using Text = std::string_view;
using Width = M68kMemoryAccessWidth;

// Platform access seam for the existing static MC68000 backend.
struct SoundEmitter final : M68kRuntimeCEmitter {
  std::string instruction_source(const M68kIrOperation &) const override { return "0"; }
  Text default_provenance_helper() const override { return ""; }
  std::string routed_read(Context, Text addr, Text value, Text, Width size) const override {
    return "uint32_t " + std::string(value) + "; if (!sat_audio_read(m," + std::string(addr) + "," +
           std::to_string(unsigned(size)) + ",&" + std::string(value) +
           ")) return SH2_BUS_ERROR;\n";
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
  std::string unresolved_indirect_stop(Context) const override {
    return "{ return SH2_MISSING; }\n";
  }
  std::string divide_by_zero(Context, uint32_t, uint32_t) const override {
    return "return SH2_BAD_INPUT; }";
  }
  std::string exception_return(Context) const override {
    return "{ uint32_t m68k_rte_pc; if (!sat_audio_return(m,1,&m68k_rte_pc)) return "
           "SH2_BUS_ERROR; ";
  }
  std::string privilege_violation(Context, uint32_t, uint32_t) const override {
    return "return SH2_BAD_INPUT;";
  }
  std::string trace_deferred_stop(Context) const override { return "return SH2_BAD_INPUT;"; }
  std::string software_exception(Context, uint32_t, uint32_t, uint32_t) const override {
    return "return SH2_BAD_INPUT;";
  }
  std::string condition_code_return(Context) const override {
    return "{ uint32_t m68k_rtr_pc; if (!sat_audio_return(m,0,&m68k_rtr_pc)) return "
           "SH2_BUS_ERROR; ";
  }
  std::string stopped_state(Context) const override { return "s->stopped=1;"; }
};
// One 512 KiB sound RAM image with its explicit computed-transfer roots.
struct SoundImage {
  std::vector<uint8_t> data;
  unsigned entry = 0;
  std::vector<uint32_t> targets;
  // Operand words the program rewrites in its own code (ADR 0387).
  std::vector<recomp_map::OperandVariant> variants;
  // When not 0, every instruction below it is compiled, whatever leads there, and any of them may
  // have been replaced with no operation (ADR 0424): a driver nobody has read.
  unsigned everything = 0;
};

// The step a driver keeps in its own code: MOVE.W #step,Dn / ADDI.W / ANDI.W / MOVE.W Dn,step. Its
// values repeat, so all of them can be compiled.
inline void own_steps(SoundImage &image) {
  const auto word = [&](unsigned at) { return unsigned(image.data[at] << 8 | image.data[at + 1]); };
  for (unsigned at = 0; at + 18 <= image.everything && image.variants.size() < 16; at += 2) {
    const unsigned n = word(at) >> 9 & 7;
    if (word(at) != (0x303c | n << 9) || word(at + 4) != (0x0640 | n) ||
        word(at + 8) != (0x0240 | n) || word(at + 12) != (0x33c0 | n) || word(at + 14) ||
        word(at + 16) != at + 2)
      continue;
    std::vector<uint32_t> values;
    unsigned value = word(at + 2);
    for (int k = 0; k < 256; ++k) {
      value = (value + word(at + 6)) & word(at + 10);
      if (std::find(values.begin(), values.end(), value) != values.end())
        break;
      values.push_back(value);
    }
    std::sort(values.begin(), values.end());
    image.variants.push_back({at + 2, std::move(values)});
  }
}

inline bool reset_entry(SoundImage &image) {
  image.entry = 0;
  for (unsigned i = 4; i < 8; ++i)
    image.entry = image.entry * 256 + image.data[i];
  return image.entry >= 8 && image.entry < image.data.size() && !(image.entry & 1);
}

inline bool load(int first, int last, char **argv, SoundImage &image) {
  if (first >= last)
    return false;
  std::ifstream file(argv[first], std::ios::binary);
  image.data.assign(524288, 0);
  if (!file.read(reinterpret_cast<char *>(image.data.data()),
                 static_cast<std::streamsize>(image.data.size())) ||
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
    if (result.ec != std::errc{} || result.ptr != end || target < 8 ||
        target >= image.data.size() || (target & 1))
      return false;
    image.targets.push_back(target);
  }
  std::sort(image.targets.begin(), image.targets.end());
  return std::adjacent_find(image.targets.begin(), image.targets.end()) == image.targets.end();
}

// The units may stand in one file.
inline constexpr const char *kSoundHead = R"(#include "sound.h"
#include "segarecomp/cpu/m68k/timing_core.h"
#include <string.h>
#ifndef SAT_AUDIO_WHOLE
#define SAT_AUDIO_WHOLE
static inline const void *sat_audio_even(uint32_t a){return a<524288u&&!(a&1u)?"":NULL;}
static inline int sat_audio_nop(const sat_machine *m,uint32_t a){return m->sound_ram[a]==0x4e&&m->sound_ram[a+1]==0x71;}
#endif
)";

// Every offset from which straight flow reaches a transfer without meeting a word that is no
// MC68000 instruction. A word of zeros is one, but nobody's: it is data.
inline std::set<unsigned> plausible(const SoundImage &image) {
  std::set<unsigned> out;
  for (unsigned pc = image.everything & ~1u; pc > 8;) {
    pc -= 2;
    if (!image.data[pc] && !image.data[pc + 1])
      continue;
    auto decoded = decode_m68k_instruction(
        image.data, {CpuVariant::mc68000, {TargetAddressSpace::m68k_program, pc}, {pc}},
        M68kDecodeProfile::general_startup);
    const auto *i = std::get_if<M68kDecodedInstruction>(&decoded);
    if (!i)
      continue;
    const auto edges = m68k_control_successors(lift_m68k_instruction(*i));
    if (edges.always_raises_exception)
      continue;
    const unsigned next = pc + i->provenance.length.value;
    const bool goes_on = edges.stacked == M68kStackedContinuationKind::call_continuation ||
                         std::any_of(edges.successors.begin(), edges.successors.end(),
                                     [&](const auto &edge) { return edge.target == next; });
    if (!goes_on || out.count(next))
      out.insert(pc);
  }
  return out;
}

// Emits one switch over the image's reachable instructions. A multi-image
// program marks an unmatched or uncompiled PC through *other instead of
// stopping, so the dispatcher can offer the PC to the next image. Every case
// compares its instruction bytes before any side effect.
inline bool emit(const SoundImage &image, bool multi, std::ostringstream &output,
                 std::ostream &before, size_t number, std::vector<std::string> &units) {
  auto data = image.data; // a variant is decoded in place, then restored
  const auto &targets = image.targets;
  const unsigned entry = image.entry;
  const bool all = image.everything != 0;
  // One function of thousands of instructions takes a compiler minutes and gigabytes.
  const bool paged = all || targets.size() > 256;
  const std::string targeted = all ? "sat_audio_even" : "sat_audio_target" + std::to_string(number);
  std::string head = kSoundHead;
  if (paged && !all) {
    const std::string guard = "SAT_AUDIO_TARGET" + std::to_string(number);
    head += "#ifndef " + guard + "\n#define " + guard + "\nstatic inline const void *" + targeted +
            "(uint32_t a){ switch(a) {\n";
    for (size_t i = 0; i < targets.size(); ++i)
      head += "case " + std::to_string(targets[i]) + (i % 12 == 11 ? ":\n" : ": ");
    head += "return \"\"; default: return NULL; } }\n#endif\n";
  }
  // A driver blanks out its own calls as it goes. Whatever stood there, this is what it does now.
  const char *mismatch = multi
                             ? "{ if(sat_audio_nop(m,pc)){ *cycles=4; s->pc=pc+2; return SH2_OK; } "
                               "*other=1; return SH2_CHANGED; }"
                             : "{ if(sat_audio_nop(m,pc)){ *cycles=4; s->pc=pc+2; return SH2_OK; } "
                               "return SH2_CHANGED; }";
  SoundEmitter emitter;
  std::set<unsigned> seen, pending{entry};
  pending.insert(targets.begin(), targets.end());
  if (all)
    pending.merge(plausible(image));
  std::map<unsigned, std::string> pages;
  const char *prologue = R"(  sat_audio *s=&m->audio;
  uint32_t *a=s->a, *d=s->d;
  uint8_t m68k_dbcc_took_branch=0,m68k_scc_true=0;
  uint16_t m68k_timing_mul_source=0,m68k_timing_div_divisor=0;
  uint32_t m68k_timing_div_dividend=0;
  (void)a; (void)d; (void)m68k_scc_true; (void)m68k_dbcc_took_branch;
  (void)m68k_timing_div_dividend; (void)m68k_timing_mul_source; (void)m68k_timing_div_divisor;
  uint32_t pc=s->pc;
  switch (pc) {
)";
  if (!paged)
    output << prologue;
  while (!pending.empty()) {
    unsigned pc = *pending.begin();
    pending.erase(pending.begin());
    if (pc >= (all ? image.everything : data.size()) || (pc & 1) || !seen.insert(pc).second)
      continue;
    unsigned length = 0;
    std::ostringstream forms, one;
    std::ostringstream &to = paged ? one : output;
    // One compiled form of the instruction at `pc` as `data` now holds it.
    auto form = [&](bool alone) {
      auto decoded = decode_m68k_instruction(
          data, {CpuVariant::mc68000, {TargetAddressSpace::m68k_program, pc}, {pc}},
          M68kDecodeProfile::general_startup);
      auto ins = std::get_if<M68kDecodedInstruction>(&decoded);
      if (!ins) {
        if (pc == entry || std::binary_search(targets.begin(), targets.end(), pc)) {
          std::cerr << "saturn-sound-aot: root 0x" << std::hex << pc << " is not compilable code\n";
          return -1;
        }
        return 0;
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
      if (paged)
        c.compiled_entry_lookup_symbol = targeted;
      else
        c.indirect_candidate_targets = targets;
      c.runtime_emitter = &emitter;
      c.runtime_routing = true;
      c.runtime_object = "m";
      c.test_operand_access = M68kOperandAccess::runtime_routed;
      c.movem_transfer_access.resize(static_cast<size_t>(std::popcount(op.movem_register_mask)),
                                     M68kOperandAccess::runtime_routed);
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
          return -1;
        }
        return 0;
      }
      length = c.continuation - pc;
      forms << (alone ? "" : "if(!") << "memcmp(m->sound_ram+" << pc << ",(const uint8_t[]){";
      for (unsigned j = pc; j < c.continuation; ++j)
        forms << unsigned(data.at(j)) << ",";
      forms << "}," << length << ")";
      if (alone)
        forms << ") " << mismatch << "\n"
              << body << "\n*cycles=" << *timing << "; s->pc=pc; return SH2_OK; }\n";
      else
        forms << ") {\n" << body << "\n*cycles=" << *timing << "; s->pc=pc; return SH2_OK; }\n";
      for (auto edge : edges.successors)
        pending.insert(edge.target);
      if (edges.stacked == M68kStackedContinuationKind::call_continuation)
        pending.insert(edges.stacked_address);
      return 1;
    };
    // The placed form alone keeps its single guard. A rewritten operand adds
    // a guarded form for each declared value.
    const recomp_map::OperandVariant *rewritten = nullptr;
    int made = form(true);
    if (made < 0)
      return false;
    if (!made)
      continue;
    for (const auto &v : image.variants)
      if (v.address >= pc + 2 && v.address < pc + length)
        rewritten = &v;
    if (!rewritten) {
      to << "case " << pc << ": { if(" << forms.str();
      pages[pc >> 9] += one.str();
      continue;
    }
    forms.str("");
    (void)form(false);
    const uint8_t high = data.at(rewritten->address), low = data.at(rewritten->address + 1);
    for (auto value : rewritten->values) {
      data[rewritten->address] = static_cast<uint8_t>(value >> 8);
      data[rewritten->address + 1] = static_cast<uint8_t>(value);
      if (data[rewritten->address] != high || data[rewritten->address + 1] != low)
        (void)form(false);
    }
    data[rewritten->address] = high;
    data[rewritten->address + 1] = low;
    to << "case " << pc << ": {\n" << forms.str() << mismatch << " }\n";
    pages[pc >> 9] += one.str();
  }
  if (paged) {
    const std::string name = "sat_audio_page" + std::to_string(number) + "_";
    bool fresh = units.empty() || !all; // it needs its own targets
    for (const auto &[page, text] : pages) {
      const std::string page_head = "sh2_stop " + name + std::to_string(page) +
                                    "(sat_machine *m, unsigned *cycles, int *other)";
      before << page_head << ";\n";
      if (fresh || units.back().size() > (size_t{1} << 20))
        units.push_back(head);
      fresh = false;
      units.back() += page_head + ";\n" + page_head + " {\n  (void)other;\n" + prologue + text +
                      "default: break; }\n" +
                      // A driver blanks out whole instructions: inside one, too.
                      "if(sat_audio_nop(m,pc)){ *cycles=4; s->pc=pc+2; return SH2_OK; }\n" +
                      (multi ? "*other=2; " : "") + "return SH2_MISSING; }\n";
    }
    output << "  const uint32_t pc=m->audio.pc;\n"
           << (multi ? "" : "  int unused = 0, *other = &unused;\n") << "  switch (pc>>9) {\n";
    for (const auto &[page, text] : pages)
      output << "case " << page << ": return " << name << page << "(m,cycles,other);\n";
    output << "default: break; }\n"
           << (multi ? "  *other=2;\n" : "") << "  return SH2_MISSING;\n}\n";
    return true;
  }
  output << (multi ? "default: *other=2; return SH2_MISSING; } }\n"
                   : "default: return SH2_MISSING; } }\n");
  return true;
}

// The pages of an image compiled whole go to `units`, each a C file of its own; without it they
// precede the rest.
inline bool program(const std::vector<SoundImage> &images, std::ostream &out,
                    std::vector<std::string> *apart = nullptr) {
  std::ostringstream output;
  std::vector<std::string> units;
  output << kSoundHead;
  if (images.size() == 1) {
    std::ostringstream body, before;
    body << "sh2_stop sat_audio_step(sat_machine *m, unsigned *cycles) {\n";
    if (!emit(images[0], false, body, before, 0, units))
      return false;
    output << before.str() << body.str();
  } else {
    for (size_t k = 0; k < images.size(); ++k) {
      std::ostringstream body, before;
      body << "static sh2_stop sat_audio_image" << k
           << "(sat_machine *m, unsigned *cycles, int *other) {\n";
      if (!emit(images[k], true, body, before, k, units))
        return false;
      output << before.str() << body.str();
    }
    output << "sh2_stop sat_audio_step(sat_machine *m, unsigned *cycles) {\n"
              "  int changed = 0;\n";
    for (size_t k = 0; k < images.size(); ++k)
      output << "  { int other = 0; sh2_stop r = sat_audio_image" << k
             << "(m, cycles, &other); if (!other) return r; changed |= other == 1; }\n";
    output << "  return changed ? SH2_CHANGED : SH2_MISSING;\n}\n";
  }
  if (apart)
    *apart = std::move(units);
  else
    for (const auto &unit : units)
      out << unit;
  out << output.str();
  return out.good();
}

// The programs a recompilation map names by source (ADR 0387).
inline bool mapped_program(LoadedMap &loaded, std::ostream &out, std::ostream &error,
                           bool everything = false, std::vector<std::string> *apart = nullptr,
                           std::span<const FoundSound> found = {}) {
  std::vector<SoundImage> images;
  for (size_t k = 0; k < loaded.map.sound.size(); ++k) {
    SoundImage image;
    image.data = loaded.resolved.sound[k];
    image.targets = loaded.map.sound[k].roots;
    image.variants = loaded.map.sound[k].variants;
    if (image.data.empty() || !reset_entry(image)) {
      error << "saturn-sound-aot: sound program " << k
            << (image.data.empty() ? " needs a derivation output\n"
                                   : " has no usable reset vector\n");
      return false;
    }
    if (everything && image.targets.empty()) { // nobody has read this one
      const auto &last = loaded.map.sound[k].segments.back();
      // A driver is small; what follows one in its file is data.
      image.everything = std::min(last.address + last.length, 0x10000u);
      own_steps(image);
    }
    images.push_back(std::move(image));
  }
  for (const auto &driver : found) {
    SoundImage image;
    image.data = driver.bytes;
    if (!reset_entry(image))
      continue;
    image.everything = std::min((driver.reach + 0x1000u) & ~0xfffu, 0x40000u);
    own_steps(image);
    images.push_back(std::move(image));
  }
  return !images.empty() && program(images, out, apart);
}
} // namespace segarecomp::saturn::sound
