#include "segarecomp/codegen/c11/sh2.hpp"
#include "segarecomp/codegen/c11/source_relative.hpp"
#include "segarecomp/codegen/c11/translation_units.hpp"
#include "segarecomp/cpu/sh2/decode.hpp"
#include <algorithm>
#include <array>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace segarecomp::sh2 {
namespace {
using Pages = std::map<uint32_t, std::vector<Instruction>>;
std::string reg(unsigned index) { return "s->r[" + std::to_string(index) + "]"; }
std::string special_name(SpecialRegister reg) {
  switch (reg) {
  case SpecialRegister::sr:
    return "s->sr";
  case SpecialRegister::gbr:
    return "s->gbr";
  case SpecialRegister::vbr:
    return "s->vbr";
  case SpecialRegister::mach:
    return "s->mach";
  case SpecialRegister::macl:
    return "s->macl";
  case SpecialRegister::pr:
    return "s->pr";
  }
  throw std::logic_error("invalid SH-2 register");
}
// What an instruction does, apart from its fetch, timing and the step to the next one.
void perform(std::ostream &o, const Instruction &i) {
  using E = Effect;
  const auto n = reg(i.n), m = reg(i.m), imm = std::to_string(i.immediate) + "u";
  const bool conditional = i.flow == Flow::conditional;
  const auto set_t = [&](const std::string &bit) { o << "s->sr=(s->sr&~1u)|(" << bit << ");"; };
  if (i.n == i.m) // compilers warn about a variable compared with or assigned to itself
    switch (i.effect) {
    case E::copy:
      return;
    case E::cmp_hs:
    case E::cmp_ge:
    case E::equal:
      o << "s->sr|=1u;";
      return;
    case E::cmp_hi:
    case E::cmp_gt:
      o << "s->sr&=~1u;";
      return;
    default:
      break;
    }
  switch (i.effect) {
  case E::clrmac:
    o << "s->mach=s->macl=0u;";
    break;
  case E::mul_l:
    o << "s->macl=" << n << "*" << m << ";";
    break;
  case E::mulu_w:
    o << "s->macl=(" << n << "&65535u)*(" << m << "&65535u);";
    break;
  case E::muls_w:
    o << "s->macl=(uint32_t)(sh2_signed(" << n << ",2)*sh2_signed(" << m << ",2));";
    break;
  case E::dmuls_l:
    o << "sh2_split(s,(uint64_t)(sh2_signed(" << n << ",4)*sh2_signed(" << m << ",4)));";
    break;
  case E::dmulu_l:
    o << "sh2_split(s,(uint64_t)" << n << "*" << m << ");";
    break;
  case E::accumulate:
    o << "sh2_stop status=sh2_accumulate(s,&" << n << ",&" << m << "," << i.width
      << ");\nif(status!=SH2_OK) return status;\n";
    break;
  case E::div0u:
    o << "s->sr&=~0x301u;";
    break;
  case E::div0s:
    o << "uint32_t q=" << n << ">>31, m=" << m
      << ">>31;\n"
         "s->sr=(s->sr&~0x301u)|(q<<8)|(m<<9)|(q^m);";
    break;
  case E::div1:
    // The shift is visible to the divisor read when the registers alias.
    o << "uint32_t q=s->sr>>8&1u, m=s->sr>>9&1u, sign=" << n << ">>31;\n"
      << "uint32_t shifted=(" << n << "<<1)|(s->sr&1u);\n"
      << n << "=shifted;\n"
      << "uint32_t result=q==m ? shifted-" << m << " : shifted+" << m
      << ";\n"
         "uint32_t wrap=q==m ? result>shifted : result<shifted;\n"
         "q=sign^m^wrap;\n"
      << n << "=result;\ns->sr=(s->sr&~0x101u)|(q<<8)|(q==m);";
    break;
  case E::byte_test:
    o << "uint32_t value=0;\nsh2_stop status=sh2_access(s,s->gbr+s->r[0],1,0,&value);\n"
         "if(status!=SH2_OK) return status;\n";
    set_t("(value&" + imm + ")==0u");
    break;
  case E::byte_update:
  case E::test_and_set: {
    const bool locked = i.effect == E::test_and_set;
    o << "if(!s->update_byte) return SH2_UPDATE_UNAVAILABLE;\n"
         "uint8_t old=0;\nsh2_stop status=s->update_byte(s->ctx,"
      << (locked ? n : "s->gbr+s->r[0]") << "," << i.keep << "u," << i.flip << "u,"
      << (locked ? 1 : 0)
      << ",&old);\n"
         "if(status==SH2_UPDATE_UNAVAILABLE) return status;\n"
         "if(status!=SH2_OK) return SH2_BUS_ERROR;\n";
    if (locked)
      set_t("old==0u");
    break;
  }
  case E::read_special:
  case E::write_special: {
    const bool load = i.effect == E::write_special;
    const auto special = special_name(i.special);
    const auto mask = i.special == SpecialRegister::sr ? "&" + std::to_string(sr_mask) + "u" : "";
    if (i.mode == AddressMode::indirect) {
      o << (load ? special : n) << "=" << (load ? n : special) << mask << ";";
    } else {
      o << "uint32_t value=" << (load ? "0u" : special + mask)
        << ";\n"
           "sh2_stop status=sh2_access(s,"
        << n << (load ? ",4,0" : "-4u,4,1")
        << ",&value);\n"
           "if(status!=SH2_OK) return status;\n";
      if (load)
        o << special << "=value" << mask << ";";
      o << n << (load ? "+=4u;" : "-=4u;");
    }
    break;
  }
  case E::nop:
    break;
  case E::copy:
    o << n << "=" << m << ";";
    break;
  case E::constant:
    o << n << "=" << imm << ";";
    break;
  case E::extend:
    o << n << "=sh2_extend(" << m << "," << i.width << ");";
    break;
  case E::add:
    o << n << "+=" << m << ";";
    break;
  case E::add_constant:
    o << n << "+=" << imm << ";";
    break;
  case E::subtract:
    o << n << "-=" << m << ";";
    break;
  case E::bit_and:
    o << n << "&=" << m << ";";
    break;
  case E::bit_or:
    o << n << "|=" << m << ";";
    break;
  case E::bit_xor:
    o << n << "^=" << m << ";";
    break;
  case E::equal:
    o << "s->sr=(s->sr&~1u)|(" << n << "==" << m << ");";
    break;
  case E::addc:
  case E::subc:
  case E::negc: {
    // Capture both operands and incoming T before either output changes.
    const bool add = i.effect == E::addc;
    o << "const uint64_t wide=(uint64_t)" << (i.effect == E::negc ? "0u" : n) << (add ? "+" : "-")
      << m << (add ? "+" : "-") << "(s->sr&1u);" << n << "=(uint32_t)wide;";
    set_t("wide>UINT32_MAX");
    break;
  }
  case E::addv:
  case E::subv: {
    const bool add = i.effect == E::addv;
    o << "const uint32_t a=" << n << ",b=" << m << ";" << n << "=a" << (add ? "+" : "-") << "b;";
    set_t(std::string(add ? "(~(a^b)" : "((a^b)") + "&(a^" + n + "))>>31");
    break;
  }
  case E::neg:
    o << n << "=0u-" << m << ";";
    break;
  case E::cmp_eq_imm:
    set_t(n + "==" + imm);
    break;
  case E::cmp_hs:
    set_t(n + ">=" + m);
    break;
  case E::cmp_hi:
    set_t(n + ">" + m);
    break;
  case E::cmp_ge:
  case E::cmp_gt:
    // Bias sign bits to compare signed values without converting to signed C integers.
    set_t("(" + n + "^0x80000000u)" + (i.effect == E::cmp_ge ? ">=" : ">") + "(" + m +
          "^0x80000000u)");
    break;
  case E::cmp_pl:
    set_t(n + "!=0u && " + n + "<0x80000000u");
    break;
  case E::cmp_pz:
    set_t(n + "<0x80000000u");
    break;
  case E::cmp_str:
    o << "const uint32_t diff=" << n << "^" << m << ";";
    set_t("!(diff&0xffu)||!(diff&0xff00u)||!(diff&0xff0000u)||!(diff&0xff000000u)");
    break;
  case E::dt:
    o << n << "-=1u;";
    set_t(n + "==0u");
    break;
  case E::movt:
    o << n << "=s->sr&1u;";
    break;
  case E::sett:
    o << "s->sr|=1u;";
    break;
  case E::clrt:
    o << "s->sr&=~1u;";
    break;
  case E::swap_b:
    o << n << "=(" << m << "&0xffff0000u)|((" << m << "&255u)<<8)|((" << m << ">>8)&255u);";
    break;
  case E::swap_w:
    o << n << "=(" << m << "<<16)|(" << m << ">>16);";
    break;
  case E::xtrct:
    o << n << "=(" << m << "<<16)|(" << n << ">>16);";
    break;
  case E::extu_b:
    o << n << "=" << m << "&255u;";
    break;
  case E::extu_w:
    o << n << "=" << m << "&65535u;";
    break;
  case E::bit_not:
    o << n << "=~" << m << ";";
    break;
  case E::and_imm:
    o << n << "&=" << imm << ";";
    break;
  case E::or_imm:
    o << n << "|=" << imm << ";";
    break;
  case E::xor_imm:
    o << n << "^=" << imm << ";";
    break;
  case E::tst:
  case E::tst_imm:
    set_t("(" + n + "&" + (i.effect == E::tst ? m : imm) + ")==0u");
    break;
  case E::shift_left:
    o << n << "<<=" << imm << ";";
    break;
  case E::shift_right:
    o << n << ">>=" << imm << ";";
    break;
  case E::shll:
  case E::rotl:
  case E::rotcl:
    o << "const uint32_t out=" << n << ">>31;" << n << "=(" << n << "<<1)";
    if (i.effect == E::rotl)
      o << "|out";
    if (i.effect == E::rotcl)
      o << "|(s->sr&1u)";
    o << ";";
    set_t("out");
    break;
  case E::shlr:
  case E::shar:
  case E::rotr:
  case E::rotcr:
    o << "const uint32_t out=" << n << "&1u;" << n << "=(" << n << ">>1)";
    if (i.effect == E::rotr)
      o << "|(out<<31)";
    if (i.effect == E::rotcr)
      o << "|((s->sr&1u)<<31)";
    if (i.effect == E::shar)
      o << "|(" << n << "&0x80000000u)";
    o << ";";
    set_t("out");
    break;
  case E::mova:
    o << "s->r[0]=((s->pending?s->target+2u:s->pc+4u)&~3u)+" << imm << ";";
    break;
  case E::load:
  case E::store:
  case E::literal: {
    const bool write = i.effect == E::store;
    const auto &base = write ? n : m;
    o << "sh2_stop status=sh2_access(s,";
    if (i.effect == E::literal) {
      o << "((s->pending?s->target+2u:s->pc+4u)";
      if (i.width == 4)
        o << "&~3u";
      o << ")+" << imm;
    } else {
      o << (i.mode == AddressMode::gbr ? "s->gbr" : base);
      switch (i.mode) {
      case AddressMode::indirect:
      case AddressMode::postincrement:
        break;
      case AddressMode::predecrement:
        o << "-" << i.width << "u";
        break;
      case AddressMode::indexed:
        o << "+s->r[0]";
        break;
      case AddressMode::displacement:
      case AddressMode::gbr:
        o << "+" << imm;
        break;
      }
    }
    o << "," << i.width << "," << (write ? 1 : 0) << ",&" << (write ? m : n)
      << ");\nif(status!=SH2_OK) return status;\n";
    // Commit address updates only after the access succeeds. Self-stores read the old value.
    if (i.mode == AddressMode::predecrement)
      o << base << "-=" << i.width << "u;";
    if (i.mode == AddressMode::postincrement)
      o << base << "+=" << i.width << "u;";
    break;
  }
  case E::sleep:
    o << "if(s->pending) return SH2_UNSUPPORTED_SLOT;\ns->sleeping=1;";
    break;
  case E::exception_return:
    o << "sh2_stop status=sh2_return(s);\nif(status!=SH2_OK) return status;\n";
    break;
  case E::transfer: {
    o << (i.delayed ? "s->target=" : "s->pc=");
    if (conditional)
      o << "take?" << imm << ":" << (i.pc + (i.delayed ? 4u : 2u)) << "u";
    else if (i.register_relative)
      o << "s->pc+4u+" << n;
    else if (i.flow == Flow::ret)
      o << "s->pr";
    else if (i.flow == Flow::jump || i.flow == Flow::indirect_call)
      o << n;
    else
      o << imm;
    o << ";";
    if (i.flow == Flow::call || i.flow == Flow::indirect_call)
      o << "s->pr=s->pc+4u;";
    break;
  }
  case E::trap:
  case E::reject:
    return;
  }
}
void lower(std::ostream &o, const Instruction &i, bool guarded) {
  using E = Effect;
  const auto imm = std::to_string(i.immediate) + "u";
  o << "case " << i.pc << "u: { /* +" << i.offset << " " << i.form << " */\n";
  if (guarded)
    o << "if(!s->matches || s->matches(s->ctx,s->image,s->pc," << i.word
      << "u)!=1) return SH2_CHANGED;\n";
  if (!i.slot_legal)
    o << "if(s->pending) return sh2_enter(s,6,s->target,0,SH2_ILLEGAL_SLOT,8);\n";
  if (i.effect == E::reject) {
    o << (i.encoding == Encoding::legal
              ? "return s->pending ? SH2_UNSUPPORTED_SLOT : SH2_UNSUPPORTED;"
              : "return sh2_enter(s,4,s->pc,0,SH2_ILLEGAL,8);")
      << "}\n";
    return;
  }
  if (i.effect == E::trap) {
    o << "return sh2_enter(s," << imm << ",s->pc+2u,0,SH2_FRAME_ERROR," << i.states << "u); }\n";
    return;
  }
  const bool conditional = i.flow == Flow::conditional;
  if (conditional)
    o << "const int take=(s->sr&1u)==" << i.when_t << "u;\n";
  if (!i.known_successor)
    o << "if(s->load_interlock && s->previous_load) return SH2_TIMING_UNAVAILABLE;\n";
  o << "unsigned stall=s->load_interlock && (s->previous_load & " << i.consumers << "u);\n";
  if (i.multiplier_memory)
    o << "if(s->multiplier_interlock && s->multiplier_busy) return SH2_TIMING_UNAVAILABLE;\n";
  else if (i.multiplier_access)
    o << "if(s->multiplier_interlock && s->multiplier_busy > " << i.multiplier_access - 1
      << "u) stall=s->multiplier_busy-" << i.multiplier_access - 1 << "u;\n";
  o << "uint64_t total;\nsh2_stop timing=sh2_reserve(s,";
  if (conditional)
    o << "take ? " << i.taken_states << "u : ";
  if (i.effect == E::accumulate)
    o << "s->multiplier_interlock ? 2u : ";
  o << i.states << "u,stall,&total);\nif(timing!=SH2_OK) return timing;\n";
  perform(o, i);
  o << "\ns->inhibit=" << i.inhibits_interrupt << ";";
  if (i.delayed)
    o << "s->untaken=" << (conditional ? "!take" : "0")
      << ";s->pending=1;s->pc+=2u;s->slot_image=s->image;s->slot_pc=s->pc;";
  else if (i.effect != E::transfer)
    o << "\nif(s->pending){s->pc=s->target;sh2_clear_slot(s);}else{s->pc+=2u;}";
  o << "\nsh2_commit(s,total," << i.loaded << "u," << i.multiplier_delay << "u);return "
    << (i.effect == E::sleep ? "SH2_SLEEPING" : "SH2_OK") << ";}\n";
}
// One body per instruction word, valid at every PC: the guarded lowering at three PCs with every
// PC-derived literal rewritten relative to the instruction's own runtime address (ADR 0207's
// derivation, unchanged). The case line is dropped; the comment carries no offset.
std::optional<std::string> shared_body(uint16_t word, std::string &error) {
  const std::array<uint32_t, 3> pcs{0x00100000u, 0x00200000u, 0x00300004u};
  std::array<std::string, 3> texts;
  for (size_t k = 0; k < 3; ++k) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    lower(o, decode(word, pcs[k], 0), true);
    auto text = o.str();
    auto line = text.find('\n');
    if (line == std::string::npos)
      return {};
    texts[k] = text.substr(line + 1);
  }
  auto derived = derive_source_relative_text(texts, pcs, "pc0");
  if (derived.status != SourceRelativeStatus::ok) {
    error = std::string("shared body refused: ") + source_relative_status_name(derived.status);
    return {};
  }
  return derived.text;
}

// ---- Blocks (ADR 0396) ----
// A run of instructions compiled as one function for the caller of sh2_burst. It ends at an
// unconditional transfer or before an instruction it leaves to its own body, no two overlap, and
// each can be entered at any of its instructions but a delay slot. Guest registers live in C
// variables. The function returns with the state exactly as the single bodies would have left it
// after some whole number of instructions.
constexpr size_t kBlockInstructions = 32; // with slots at most 64 words: SH2_BLOCK_BYTES

bool pc_relative(const Instruction &i) {
  return i.effect == Effect::literal || i.effect == Effect::mova;
}
bool accesses(const Instruction &i) {
  switch (i.effect) {
  case Effect::load:
  case Effect::store:
  case Effect::literal:
  case Effect::byte_test:
  case Effect::accumulate:
    return true;
  case Effect::read_special:
  case Effect::write_special:
    return i.mode != AddressMode::indirect;
  default:
    return false;
  }
}
bool simple(const Instruction &i) { // may stand in a block, transfers aside
  switch (i.effect) {
  case Effect::reject:
  case Effect::trap:
  case Effect::sleep:
  case Effect::exception_return:
  case Effect::byte_update:
  case Effect::test_and_set:
  case Effect::transfer:
    return false;
  case Effect::write_special: // an interrupt may be waiting for a lower mask
    return i.special != SpecialRegister::sr;
  default:
    return i.states != 0;
  }
}
std::string local(unsigned index) {
  return std::string("r") + (index < 10 ? "0" : "") + std::to_string(index);
}
void replace_all(std::string &text, std::string_view from, std::string_view to) {
  for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
    text.replace(at, from.size(), to);
}
std::string in_locals(std::string text) {
  for (unsigned k = 0; k < 16; ++k)
    replace_all(text, reg(k), local(k));
  replace_all(text, "sh2_split(s,", "SH2_SPLIT(");
  for (const char *name : {"sr", "gbr", "pr", "mach", "macl"})
    replace_all(text, std::string("s->") + name, name);
  return text;
}

struct Exit {
  uint32_t pc, from;
  unsigned cycles, last, loaded;
  bool inhibit, access;
};

struct Block {
  std::string body;
  std::vector<Exit> exits;
  // For the instruction at each offset: the cycles before it, and what may pass from it to the
  // issue of the last one with every wait at its longest. UINT32_MAX where nothing enters.
  std::vector<unsigned> before, waits;
  unsigned longest = 0, reads = 0;
  uint32_t end = 0;
};

std::string side_of(const DynamicImage::Wide &w) {
  const auto steps = w.per < 2 ? std::string("(uint32_t)sh2_side")
                               : "(((uint32_t)sh2_side+" + std::to_string(w.per - 1) + "u)/" +
                                     std::to_string(w.per) + "u)";
  return steps + "*" + std::to_string(static_cast<uint32_t>(w.scale)) + "u";
}
// An instruction that writes `reg` itself is not undone: its result has moved.
bool moves(const Instruction &i, unsigned reg) {
  return i.n == reg && (i.effect == Effect::add || i.effect == Effect::subtract ||
                        i.effect == Effect::add_constant || i.effect == Effect::bit_and ||
                        i.effect == Effect::extu_w);
}
// Loads `reg` with the edge itself, as the game keeps it in memory: what was loaded moves.
bool loads_edge(const Instruction &i, unsigned reg) {
  return i.n == reg && (i.effect == Effect::load || i.effect == Effect::literal) && i.width > 1;
}
// Reads `reg`, and writes no general register but the place or the count it computes from it; or
// loads it.
bool uses_edge(const Instruction &i, unsigned reg) {
  if (loads_edge(i, reg))
    return true;
  switch (i.effect) {
  case Effect::cmp_hs:
  case Effect::cmp_hi:
  case Effect::cmp_ge:
  case Effect::cmp_gt:
  case Effect::mul_l: // the edge at a distance: the product goes to MACL and MACH
  case Effect::mulu_w:
  case Effect::muls_w:
  case Effect::dmulu_l:
  case Effect::dmuls_l:
    return i.n == reg || i.m == reg;
  case Effect::cmp_pl:
  case Effect::cmp_pz:
  case Effect::add_constant:
    return i.n == reg;
  case Effect::add:
  case Effect::subtract: // the edge from a centre, before it is stored for the comparisons
  case Effect::bit_and:  // a place within a map that repeats
    return i.n != i.m && (i.n == reg || i.m == reg);
  case Effect::extu_w: // a place in 16 bits, before a comparison without sign
    return i.m == reg;
  default:
    return false;
  }
}

class BlockWriter {
  const DynamicImage &image;
  uint32_t head;
  const Block *known; // the same block, written before: where a jump inside it may land
  std::ostringstream o;
  Block block;
  uint32_t line = UINT32_MAX;
  // The instruction completed last, for an exit after it.
  uint32_t from = 0;
  unsigned cycles = 0, last = 0, loaded = 0, reads = 0;
  bool inhibit = false, access = false;

  uint16_t word(uint32_t at) const {
    return static_cast<uint16_t>(image.bytes[at] << 8 | image.bytes[at + 1]);
  }
  bool admitted(uint32_t at) const {
    const auto &from = image.block_offsets();
    return std::binary_search(from.begin(), from.end(), at) &&
           std::none_of(image.variants.begin(), image.variants.end(),
                        [&](const auto &v) { return v.first == at; });
  }
  const DynamicImage::Wide *wide(uint32_t at) const {
    for (const auto &w : image.wide)
      if (w.offset == at)
        return &w;
    return nullptr;
  }
  size_t exit(uint32_t pc) {
    block.exits.push_back({pc - head, from - head, cycles, last, loaded, inhibit, access});
    return block.exits.size() - 1;
  }
  void leave(uint32_t pc, bool slot, const char *how) {
    o << "{x=" << exit(pc) << "u;" << (slot ? "goto slot;" : how) << "}\n";
  }
  // The rest of the line is compared at once, as far as this run may use it.
  void fetch(uint32_t at, bool slot) {
    if (at / 16 == line)
      return;
    line = at / 16;
    if (at == head) // looked at on entry, wherever that is
      return;
    o << "if(!sh2_line(s,b,pc0+" << at - head << "u,code+" << at - head << "," << rest(at) << "))";
    leave(at, slot, "goto out;");
  }
  // Bytes of the block from `at` to the end of its cache line, or a mark to fill in once known.
  std::string rest(uint32_t at) const {
    return std::to_string(std::min(16 - at % 16, (known ? known->end : 4096) - (at - head))) + "u";
  }
  void enter(uint32_t at) {
    block.before.resize((at - head) / 2 + 1, UINT32_MAX);
    block.waits.resize((at - head) / 2 + 1);
    block.before.back() = cycles;
    block.waits.back() = reads;
    o << "L" << (at - head) / 2 << ":;\n";
  }
  // A taken branch. Inside the block it goes on there if time and the code allow, else it leaves.
  void jump(uint32_t at, uint32_t to) {
    const uint32_t k = (to - head) / 2;
    if (!known || to < head || k >= known->before.size() || known->before[k] == UINT32_MAX) {
      leave(at, false, "goto jump;");
      return;
    }
    o << "{x=" << exit(at) << "u;if(sh2_again(s,b,&exits[x],&base,pc0,to,before[" << k
      << "],longest[" << k << "],code+" << 2 * k << "," << rest(to) << "))goto L" << k
      << ";goto done;}\n";
  }
  void completed(uint32_t at, const Instruction &i, unsigned states) {
    from = at;
    last = cycles;
    cycles += states;
    loaded = i.loaded;
    inhibit = i.inhibits_interrupt;
    access = accesses(i);
    reads += access;
  }
  void instruction(uint32_t at, const Instruction &i, bool slot) {
    using E = Effect;
    const auto n = local(i.n), m = local(i.m);
    o << "/* +" << at << " " << i.form << " */{";
    if (!accesses(i)) {
      if (i.effect == E::mova)
        o << "r00=pc0+" << (((at + 4) & ~3u) + i.immediate) - head << "u;";
      else {
        std::ostringstream text;
        text.imbue(std::locale::classic());
        perform(text, i);
        const auto *w = wide(at);
        const bool restored = w && !moves(i, w->reg);
        if (restored)
          o << "const uint32_t kept=" << local(w->reg) << ";";
        if (w)
          o << local(w->reg) << "+=" << side_of(*w) << ";";
        o << in_locals(text.str());
        if (restored)
          o << local(w->reg) << "=kept;";
      }
      o << "}\n";
      completed(at, i, i.states);
      return;
    }
    if (i.effect == E::accumulate) {
      o << "s->r[" << i.n << "]=" << n << ";s->r[" << i.m << "]=" << m
        << ";s->mach=mach;s->macl=macl;s->sr=sr;const uint32_t a=" << n
        << "; (void)a;const int done=sh2_mac(s,b,pc0+" << at - head << "u,&s->r[" << i.n
        << "],&s->r[" << i.m << "]," << i.width << ");if(!done)";
      leave(at, slot, "goto out;");
      o << n << "=s->r[" << i.n << "];" << m << "=s->r[" << i.m << "];mach=s->mach;macl=s->macl;\n";
      completed(at, i, i.states);
      after(at, slot);
      return;
    }
    std::string address, value;
    const bool special = i.effect == E::read_special || i.effect == E::write_special;
    const bool write = i.effect == E::store || i.effect == E::read_special;
    const unsigned width = special ? 4 : i.effect == E::byte_test ? 1 : i.width;
    if (special)
      address = write ? n + "-4u" : n, value = in_locals(special_name(i.special));
    else if (i.effect == E::byte_test)
      address = "gbr+r00";
    else if (i.effect == E::literal)
      address = "pc0+" +
                std::to_string((width == 4 ? (at + 4) & ~3u : at + 4) + i.immediate - head) + "u";
    else {
      const auto &base = write ? n : m;
      address = i.mode == AddressMode::gbr ? "gbr" : base;
      if (i.mode == AddressMode::predecrement)
        address += "-" + std::to_string(width) + "u";
      else if (i.mode == AddressMode::indexed)
        address += "+r00";
      else if (i.mode == AddressMode::displacement || i.mode == AddressMode::gbr)
        address += "+" + std::to_string(i.immediate) + "u";
      value = m;
    }
    o << "const uint32_t a=" << address << ";";
    if (write) {
      if (special && i.special == SpecialRegister::sr)
        value = "(sr&" + std::to_string(sr_mask) + "u)";
      o << "const int done=sh2_store(s,b,pc0+" << at - head << "u,a," << width << "," << value
        << ");if(!done)";
    } else
      o << "const uint64_t got=sh2_load(s,b,pc0+" << at - head << "u,a," << width
        << ");const unsigned done=(unsigned)(got>>32);const uint32_t v=(uint32_t)got;if(!done)";
    leave(at, slot, "goto out;");
    if (special) {
      if (!write)
        o << value << "=v;";
      o << n << (write ? "-=4u;" : "+=4u;");
    } else if (i.effect == E::byte_test)
      o << "sr=(sr&~1u)|((v&" << i.immediate << "u)==0u);";
    else {
      if (!write) {
        o << n << "=v";
        if (const auto *w = wide(at))
          o << "+" << side_of(*w);
        o << ";";
      }
      const auto &base = write ? n : m;
      if (i.mode == AddressMode::predecrement)
        o << base << "-=" << width << "u;";
      if (i.mode == AddressMode::postincrement)
        o << base << "+=" << width << "u;";
    }
    completed(at, i, i.states);
    after(at, slot);
  }
  // An access to the set this code is cached in may have moved or changed the line.
  void after(uint32_t at, bool slot) {
    if (!slot && (at + 2) % 16) { // the next line is looked at anyway
      o << "if(done==2)";
      leave(at + 2, false, "goto out;");
    }
    o << "}\n";
  }

public:
  BlockWriter(const DynamicImage &i, uint32_t h, const Block *k)
      : image(i), head(h), known(k), from(h) {
    o.imbue(std::locale::classic());
  }

  std::optional<Block> write() {
    uint32_t at = head;
    size_t count = 0;
    bool open = true;
    for (; open && count < kBlockInstructions && admitted(at); ++count) {
      const auto i = decode(word(at), at, at);
      if (i.effect != Effect::transfer) {
        if (!simple(i))
          break;
        enter(at);
        fetch(at, false);
        instruction(at, i, false);
        at += 2;
        continue;
      }
      const bool conditional = i.flow == Flow::conditional;
      std::optional<Instruction> slot;
      if (i.delayed) {
        if (!admitted(at + 2))
          break;
        slot = decode(word(at + 2), at + 2, at + 2);
        if (!simple(*slot) || !slot->slot_legal || pc_relative(*slot))
          break;
      }
      enter(at);
      fetch(at, false);
      std::string target;
      if (i.register_relative)
        target = "pc0+" + std::to_string(at + 4 - head) + "u+" + local(i.n);
      else if (i.flow == Flow::ret)
        target = "pr";
      else if (i.flow == Flow::jump || i.flow == Flow::indirect_call)
        target = local(i.n);
      else
        target = "pc0+" + std::to_string(i.immediate - head) + "u";
      o << "/* +" << at << " " << i.form << " */";
      const uint32_t next = at + (i.delayed ? 4 : 2);
      if (conditional) {
        o << "take=(sr&1u)==" << i.when_t << "u;";
        // Both ways take the same slot; only their own cycles differ.
        const auto before =
            std::make_tuple(from, cycles, last, loaded, inhibit, access, reads, line);
        o << "if(take){to=" << target << ";\n";
        completed(at, i, i.taken_states);
        if (slot) {
          fetch(at + 2, true);
          instruction(at + 2, *slot, true);
        }
        jump(at, i.immediate);
        bound();
        std::tie(from, cycles, last, loaded, inhibit, access, reads, line) = before;
        o << "}\n";
        completed(at, i, i.states);
        if (slot) {
          o << "to=pc0+" << next - head << "u;";
          fetch(at + 2, true);
          instruction(at + 2, *slot, true);
          // Its line is not looked at again after an access: do that in the next block.
          if (accesses(*slot)) {
            o << "take=1;";
            leave(next, false, "goto out;");
            open = false;
          }
        }
      } else {
        o << "take=1;to=" << target << ";";
        if (i.flow == Flow::call || i.flow == Flow::indirect_call)
          o << "pr=pc0+" << at + 4 - head << "u;";
        completed(at, i, i.states);
        if (slot) {
          fetch(at + 2, true);
          instruction(at + 2, *slot, true);
        }
        if (i.flow == Flow::branch && !i.register_relative)
          jump(at, i.immediate);
        else
          leave(at, false, "goto jump;");
        open = false;
      }
      bound();
      at = next;
    }
    if (!count)
      return {};
    if (open)
      leave(at, false, "goto out;");
    bound();
    block.body = o.str();
    block.end = at - head;
    return std::move(block);
  }
  void bound() {
    block.longest = std::max(block.longest, last);
    block.reads = std::max(block.reads, reads);
  }
};

// The functions of every image, each distinct one once, and which starts where.
struct Blocks {
  std::map<std::string, size_t> known;
  std::vector<std::vector<uint32_t>>
      at; // by image and offset / 2: block + 1, and the entry in its low bits
};
constexpr unsigned kEntryBits = 7;

void emit_blocks(std::ostream &out, std::span<const DynamicImage> dynamic, Blocks &all) {
  for (const auto &image : dynamic) {
    auto &starts = all.at.emplace_back();
    uint32_t covered = 0;
    for (auto head : image.block_offsets()) {
      if (head < covered)
        continue;
      const auto plan = BlockWriter(image, head, nullptr).write();
      if (!plan)
        continue;
      const auto block = BlockWriter(image, head, &*plan).write();
      covered = head + block->end;
      std::ostringstream text;
      text.imbue(std::locale::classic());
      text << "static const sh2_exit exits[]={";
      for (const auto &e : block->exits)
        text << "{" << e.pc << "," << e.from << "," << e.cycles << "," << e.last << "," << e.loaded
             << "," << e.inhibit << "," << e.access << "},";
      text << "};\nstatic const uint8_t code[]={";
      for (uint32_t k = head; k < covered; ++k)
        text << unsigned(image.bytes[k]) << ",";
      text << "};\nstatic const uint16_t before[]={";
      for (auto c : block->before)
        text << (c == UINT32_MAX ? 0 : c) << ",";
      text << "},longest[]={";
      for (size_t k = 0; k < block->before.size(); ++k)
        text << (block->before[k] == UINT32_MAX
                     ? 0
                     : block->longest - std::min(block->longest, block->before[k]) +
                           3 * (block->reads - block->waits[k]))
             << ",";
      text << "};\nstatic const uint8_t rest[]={";
      for (uint32_t k = head; k < covered; k += 2)
        text << std::min(16 - k % 16, covered - k) << ",";
      text << "};\nif(s->cycles+b->waited+longest[entry]>=b->hard)return 0;\n"
              "const uint32_t pc0=s->pc-2u*entry;unsigned base=before[entry];"
              "uint32_t to=0;unsigned x=0;int take=0;(void)to;(void)take;\n"
              "if(!sh2_line(s,b,s->pc,code+2u*entry,rest[entry]))return 0;\n";
      std::string load, store;
      const auto uses = [&](const std::string &name) {
        return block->body.find(name) != std::string::npos;
      };
      for (unsigned k = 0; k < 16; ++k)
        if (uses(local(k))) {
          load += "uint32_t " + local(k) + "=" + reg(k) + ";";
          store += reg(k) + "=" + local(k) + ";";
        }
      for (const std::string name : {"sr", "gbr", "pr", "mach", "macl"}) {
        load += "uint32_t " + name + "=s->" + name + ";(void)" + name + ";";
        if (uses(name + "=") || uses(name + "|=") || uses(name + "&=") || uses(name + "+=") ||
            uses(name + "-=") || (name.starts_with("mac") && uses("SH2_SPLIT(")))
          store += "s->" + name + "=" + name + ";";
      }
      std::string body = block->body;
      // Comments name offsets; without them equal code at two places is one function.
      for (size_t a; (a = body.find("/* +")) != std::string::npos;)
        body.erase(a, body.find("*/", a) + 2 - a);
      text << load << "\nswitch(entry){";
      for (size_t k = 0; k < block->before.size(); ++k)
        if (block->before[k] != UINT32_MAX)
          text << "case " << k << "u:goto L" << k << ";";
      text << "default:break;}\n" << body;
      if (uses("goto jump;"))
        text << "jump:" << store << "return sh2_leave(s,b,&exits[x],base,pc0,to);\n";
      if (uses("goto done;"))
        text << "done:" << store << "s->pc=to;return 1;\n";
      if (uses("goto slot;"))
        text << "slot:" << store << "return sh2_leave_slot(s,b,&exits[x],base,pc0,to,!take);\n";
      if (uses("goto out;"))
        text << "out:" << store << "return sh2_leave(s,b,&exits[x],base,pc0,pc0+exits[x].pc);\n";
      const auto [it, fresh] = all.known.try_emplace(text.str(), all.known.size());
      if (fresh) {
        auto declaration =
            "int sh2_b" + std::to_string(it->second) + "(sh2_state *s,sh2_span *b,unsigned entry)";
        ShardUnitScope scope(out, "sh2", (uint64_t{2} << 40) + it->second, declaration, false);
        out << "static " << declaration << "{\n" << it->first << "}\n";
      }
      starts.resize(std::max<size_t>(starts.size(), covered / 2));
      for (size_t k = 0; k < block->before.size(); ++k)
        if (block->before[k] != UINT32_MAX)
          starts[head / 2 + k] = static_cast<uint32_t>((it->second + 1) << kEntryBits | k);
    }
  }
}
} // namespace
Emission emit(std::ostream &out, const ExecutableImageSet &images,
              std::span<const DynamicImage> dynamic) {
  if (images.cpu != CpuVariant::sh2 || images.images.empty())
    return {"invalid SH2 input"};
  const auto validation = validate_executable_image_set(images);
  if (!validation.ok())
    return {std::string(image_validation_error_name(validation.error))};
  Emission result;
  std::map<uint32_t, Pages> modules;
  for (const auto &image : images.images) {
    if (image.verification == ImageVerification::structural)
      return {"unsupported structural verification"};
    const auto bytes = executable_image_bytes(images, image);
    for (const auto &map : image.mappings) {
      const auto start = map.execution_base + map.first_offset;
      if (uint64_t{map.first_offset} + map.length > (uint64_t{1} << 32))
        return {"image offset overflow"};
      if ((start | map.length) & 1u)
        return {"unaligned instruction span"};
      for (uint32_t j = 0; j < map.length; j += 2) {
        const auto offset = map.first_offset + j;
        const auto word = static_cast<uint16_t>((bytes[offset] << 8) | bytes[offset + 1]);
        const auto i = decode(word, start + j, offset);
        modules[image.id.value][i.pc >> 8].push_back(i);
        ++result.candidates;
        if (i.effect != Effect::reject)
          ++result.entries;
      }
    }
  }
  bool wide = false;
  for (const auto &image : dynamic)
    for (const auto &w : image.wide) {
      if (!std::binary_search(image.offsets.begin(), image.offsets.end(), w.offset) ||
          !uses_edge(
              decode(static_cast<uint16_t>(image.bytes[w.offset] << 8 | image.bytes[w.offset + 1]),
                     w.offset, w.offset),
              w.reg) ||
          std::any_of(image.variants.begin(), image.variants.end(),
                      [&](const auto &v) { return v.first == w.offset; }))
        return {"a screen edge at an instruction that neither compares, multiplies, adds, masks, "
                "extends nor loads its register"};
      wide = true;
    }
  // Numeric constants must not depend on the caller's formatting flags.
  std::ios saved(nullptr);
  saved.copyfmt(out);
  out.imbue(std::locale::classic());
  out.flags(std::ios::dec);
  out.width(0);
  shard_begin_header(out);
  out << "#include \"segarecomp/codegen/c11/runtime/sh2_runtime.h\"\n";
  if (wide)
    out << "extern int32_t sh2_side;\n";
  shard_end_header(out);
  // Only the main unit refers to the others. Naming them there, not in the header every unit
  // includes, leaves the units a new module does not touch as they were.
  std::vector<std::string> pieces;
  for (const auto &[id, pages] : modules) {
    for (const auto &[page, rows] : pages) {
      auto declaration =
          "sh2_stop sh2_i" + std::to_string(id) + "_p" + std::to_string(page) + "(sh2_state *s)";
      ShardUnitScope scope(out, "sh2", page << 8, declaration, false);
      pieces.push_back(declaration);
      out << "static " << declaration << " {switch(s->pc){\n";
      for (const auto &i : rows)
        lower(out, i, images.images[id - 1].verification == ImageVerification::byte_identity);
      out << "default:return s->pending?SH2_MISSING_SLOT:SH2_MISSING;}}\n";
    }
  }
  // Shared bodies and the admitted offsets of every dynamic image. Only an admitted offset of
  // the selected image dispatches; the body still compares the live word before any effect.
  std::set<uint16_t> words;
  std::set<uint32_t> ids;
  for (const auto &image : dynamic) {
    if (image.id <= images.images.size() || !ids.insert(image.id).second)
      return {"invalid dynamic image id"};
    uint32_t previous = 0;
    for (size_t k = 0; k < image.offsets.size(); ++k) {
      auto offset = image.offsets[k];
      if ((offset & 1u) || uint64_t{offset} + 2 > image.bytes.size() || (k && offset <= previous))
        return {"invalid dynamic offset"};
      previous = offset;
      words.insert(static_cast<uint16_t>((image.bytes[offset] << 8) | image.bytes[offset + 1]));
      ++result.candidates;
      ++result.entries;
    }
  }
  for (const auto &image : dynamic)
    for (auto [offset, word] : image.variants) {
      if (!std::binary_search(image.offsets.begin(), image.offsets.end(), offset))
        return {"a variant of code that is not admitted"};
      words.insert(word);
    }
  for (auto word : words) {
    std::string error;
    auto body = shared_body(word, error);
    if (!body)
      return {error.empty() ? "shared body failure" : error};
    auto declaration = "sh2_stop sh2_w" + std::to_string(word) + "(sh2_state *s)";
    ShardUnitScope scope(out, "sh2", (uint64_t{1} << 40) + word, declaration, false);
    pieces.push_back(declaration);
    out << "static " << declaration << "{const uint32_t pc0=s->pc;(void)pc0;{\n" << *body << "}\n";
  }
  result.shared_bodies = words.size();
  if (sharding_active(out))
    for (const auto &piece : pieces)
      out << piece << ";\n";
  // One body table for every image: a dynamic image holds only the instruction
  // word at each admitted offset, and one bit an offset that says it is one.
  if (!dynamic.empty()) {
    out << "static sh2_stop (*const sh2_words[65536])(sh2_state *)={";
    for (auto word : words)
      out << "[" << word << "]=sh2_w" << word << ",\n";
    out << "};\n";
  }
  for (const auto &image : dynamic) {
    const size_t end = image.offsets.empty() ? 0 : image.offsets.back() / 2 + 1;
    std::vector<uint32_t> code(end), bits(end / 32 + 1);
    for (auto offset : image.offsets) {
      code[offset / 2] =
          static_cast<uint32_t>((image.bytes[offset] << 8) | image.bytes[offset + 1]);
      bits[offset / 64] |= 1u << (offset / 2 % 32);
    }
    out << "static const uint16_t sh2_d" << image.id << "_w[]={";
    for (size_t k = 0; k < end; ++k)
      out << code[k] << (k % 32 == 31 ? ",\n" : ",");
    out << "0};\nstatic const uint32_t sh2_d" << image.id << "_a[]={";
    for (auto b : bits)
      out << b << "u,";
    out << "0u};\n";
    // A comparison with a screen edge that may lie further out.
    if (!image.wide.empty()) {
      out << "static sh2_stop sh2_d" << image.id
          << "_e(sh2_state *s,uint32_t o){unsigned n,keep=1;uint32_t more;switch(o){\n";
      for (const auto &w : image.wide) {
        const auto i =
            decode(static_cast<uint16_t>(image.bytes[w.offset] << 8 | image.bytes[w.offset + 1]),
                   w.offset, w.offset);
        out << "case " << w.offset << "u:n=" << static_cast<unsigned>(w.reg)
            << ";more=" << side_of(w)
            << (loads_edge(i, w.reg) ? ";keep=2"
                : moves(i, w.reg)    ? ";keep=0"
                                     : "")
            << ";break;\n";
      }
      out << "default:return sh2_words[sh2_d" << image.id
          << "_w[o/2u]](s);}\nconst uint32_t kept=s->r[n];if(keep<2)s->r[n]+=more;const sh2_stop "
             "r=sh2_words[sh2_d"
          << image.id
          << "_w[o/2u]](s);if(keep==1||(!keep&&r!=SH2_OK))s->r[n]=kept;else "
             "if(keep==2&&r==SH2_OK)s->r[n]+=more;return r;}\n";
    }
    // A rewritten word: the body of its placed value has refused without any effect.
    if (!image.variants.empty()) {
      out << "static sh2_stop sh2_d" << image.id
          << "_v(sh2_state *s,uint32_t o){sh2_stop r=SH2_CHANGED;\n";
      for (auto [offset, word] : image.variants)
        out << "if(o==" << offset << "u&&r==SH2_CHANGED)r=sh2_words[" << word << "](s);\n";
      out << "return r;}\n";
    }
  }
  Blocks blocks;
  emit_blocks(out, dynamic, blocks);
  result.blocks = blocks.known.size();
  if (sharding_active(out))
    for (size_t k = 0; k < blocks.known.size(); ++k)
      out << "int sh2_b" << k << "(sh2_state *s,sh2_span *b,unsigned entry);\n";
  out << "static const sh2_block sh2_blocks[]={0,\n";
  for (size_t k = 0; k < blocks.known.size(); ++k)
    out << "sh2_b" << k << ",\n";
  out << "};\n";
  for (size_t k = 0; k < dynamic.size(); ++k) {
    out << "static const uint32_t sh2_d" << dynamic[k].id << "_b[]={";
    for (size_t j = 0; j < blocks.at[k].size(); ++j)
      out << blocks.at[k][j] << (j % 32 == 31 ? ",\n" : ",");
    out << "0};\n";
  }
  // The block that holds the PC, if the code is cached and placed as it was compiled.
  out << "typedef struct{const uint32_t *at;uint32_t size;}sh2_block_table;\n"
         "static inline sh2_block_table sh2_blocks_of(const sh2_state *s){static const "
         "sh2_block_table none={0,0};\n"
         "if(s->dynamic_base&15u)return none;\nswitch(s->image){\n";
  for (size_t k = 0; k < dynamic.size(); ++k)
    out << "case " << dynamic[k].id << "u:return (sh2_block_table){sh2_d" << dynamic[k].id
        << "_b,2u*(sizeof sh2_d" << dynamic[k].id << "_b/4u)};\n";
  out << "}return none;}\n";
  out << "static inline sh2_stop dispatch(sh2_state *s){switch(s->image){\n";
  for (const auto &[id, pages] : modules) {
    out << "case " << id << "u:switch(s->pc>>8){\n";
    for (const auto &p : pages)
      out << "case " << p.first << "u:return sh2_i" << id << "_p" << p.first << "(s);\n";
    out << "}break;\n";
  }
  for (const auto &image : dynamic)
    out << "case " << image.id << "u:{const uint32_t o=s->pc-s->dynamic_base;if(!(o&1u)&&o<"
        << (image.offsets.empty() ? 0 : image.offsets.back() + 2) << "u&&(sh2_d" << image.id
        << "_a[o/64u]>>(o/2u%32u)&1u))"
        << (image.variants.empty() ? "return " : "{const sh2_stop r=")
        << (image.wide.empty() ? "sh2_words[sh2_d" + std::to_string(image.id) + "_w[o/2u]](s);"
                               : "sh2_d" + std::to_string(image.id) + "_e(s,o);")
        << (image.variants.empty()
                ? ""
                : "return r==SH2_CHANGED?sh2_d" + std::to_string(image.id) + "_v(s,o):r;}")
        << "}break;\n";
  out << "}return s->pending?SH2_MISSING_SLOT:SH2_MISSING;}\n"
         "static sh2_stop step(sh2_state *s){\n"
         "sh2_stop event=sh2_boundary(s);if(event!=SH2_OK)return event;\nreturn dispatch(s);}\n"
         "sh2_stop sh2_burst(sh2_state *s,sh2_span *b){uint32_t from;\n"
         "const int "
         "blocks=b->cache&&(b->cache->ccr&1u)&&!s->load_interlock&&!s->multiplier_interlock&&"
         "!s->deadline_enabled&&!s->wait_states;const sh2_block_table table=sh2_blocks_of(s);const "
         "uint32_t image_base=s->dynamic_base;\n"
         "for(;;){if(blocks&&!s->pending&&!(b->single&&s->inhibit)){const uint32_t "
         "o=s->pc-image_base;const uint32_t "
         "k=o<table.size&&!(o&1u)&&s->pc<0x20000000u?table.at[o/2u]:0;\n"
         "if(k&&b->stop[0]-s->pc-1u>=SH2_BLOCK_BYTES&&b->stop[1]-s->pc-1u>=SH2_BLOCK_BYTES){\n"
         "const uint64_t t=s->cycles;const int whole=sh2_blocks[k>>" +
             std::to_string(kEntryBits) + "u](s,b,k&" + std::to_string((1u << kEntryBits) - 1) +
             "u);\n"
             "if(s->cycles!=t){\n"
             "if(s->cycles+b->waited>=b->until||s->pc==b->stop[0]||s->pc==b->stop[1]||(!s->pending&"
             "&s->pc<=b->from&&!sh2_turn(b)))return SH2_BUDGET;\n"
             "if(whole)continue;}}}\n"
             "from=s->pc;const uint64_t issue=s->cycles+b->waited;sh2_stop status=dispatch(s);"
             "if(status!=SH2_OK){if(status==SH2_SLEEPING)b->last=issue;return status;}"
             "b->last=issue;b->from=from;if(*b->wait){b->waited+=*b->wait;*b->wait=0;}"
             "if(b->single||s->cycles+b->waited>=b->until||s->pc==b->stop[0]||s->pc==b->stop[1]||("
             "s->pc<=from&&(s->pending||!sh2_turn(b))))return SH2_BUDGET;}}\n"
             "sh2_stop sh2_run(sh2_state *s,uint64_t budget){while(budget){sh2_stop "
             "status=step(s);if(status!=SH2_OK)return status;--budget;}return SH2_BUDGET;}\n";
  out.copyfmt(saved);
  if (!out)
    result.error = "output failure";
  return result;
}
} // namespace segarecomp::sh2
