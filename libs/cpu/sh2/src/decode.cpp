#include "segarecomp/cpu/sh2/decode.hpp"

namespace segarecomp::sh2 {
namespace {
// SH7604 instruction summary, indexed by encoding field (docs/references/sh2.md).
using Name = std::string_view;
Name classify(unsigned w) {
  const unsigned low = w & 15, byte = w & 255;
  static constexpr Name zero[] = {
      "", "", "", "", "mov.b.index_store", "mov.w.index_store", "mov.l.index_store", "mul.l",
      "", "", "", "", "mov.b.index_load",  "mov.w.index_load",  "mov.l.index_load",  "mac.l"};
  static constexpr Name two[] = {"mov.b.store", "mov.w.store", "mov.l.store", "",
                                 "mov.b.pre",   "mov.w.pre",   "mov.l.pre",   "div0s",
                                 "tst",         "and",         "xor",         "or",
                                 "cmp/str",     "xtrct",       "mulu.w",      "muls.w"};
  static constexpr Name three[] = {"cmp/eq", "",        "cmp/hs", "cmp/ge", "div1", "dmulu.l",
                                   "cmp/hi", "cmp/gt",  "sub",    "",       "subc", "subv",
                                   "add",    "dmuls.l", "addc",   "addv"};
  static constexpr Name six[] = {"mov.b.load", "mov.w.load", "mov.l.load", "mov",
                                 "mov.b.post", "mov.w.post", "mov.l.post", "not",
                                 "swap.b",     "swap.w",     "negc",       "neg",
                                 "extu.b",     "extu.w",     "exts.b",     "exts.w"};
  static constexpr Name eight[] = {"mov.b.disp_store",
                                   "mov.w.disp_store",
                                   "",
                                   "",
                                   "mov.b.disp_load",
                                   "mov.w.disp_load",
                                   "",
                                   "",
                                   "cmp/eq.imm",
                                   "bt",
                                   "",
                                   "bf",
                                   "",
                                   "bt/s",
                                   "",
                                   "bf/s"};
  static constexpr Name c[] = {"mov.b.gbr_store", "mov.w.gbr_store", "mov.l.gbr_store", "trapa",
                               "mov.b.gbr_load",  "mov.w.gbr_load",  "mov.l.gbr_load",  "mova",
                               "tst.imm",         "and.imm",         "xor.imm",         "or.imm",
                               "tst.b",           "and.b",           "xor.b",           "or.b"};
  static constexpr Name four[][16] = {
      {"shll", "shlr", "sts.l.mach", "stc.l.sr", "rotl", "rotr", "lds.l.mach", "ldc.l.sr", "shll2",
       "shlr2", "lds.mach", "jsr", "", "", "ldc.sr", "mac.w"},
      {"dt", "cmp/pz", "sts.l.macl", "stc.l.gbr", "", "cmp/pl", "lds.l.macl", "ldc.l.gbr", "shll8",
       "shlr8", "lds.macl", "tas.b", "", "", "ldc.gbr", "mac.w"},
      {"shal", "shar", "sts.l.pr", "stc.l.vbr", "rotcl", "rotcr", "lds.l.pr", "ldc.l.vbr", "shll16",
       "shlr16", "lds.pr", "jmp", "", "", "ldc.vbr", "mac.w"}};
  switch (w >> 12) {
  case 0:
    switch (w) {
    case 8:
      return "clrt";
    case 9:
      return "nop";
    case 11:
      return "rts";
    case 24:
      return "sett";
    case 25:
      return "div0u";
    case 27:
      return "sleep";
    case 40:
      return "clrmac";
    case 43:
      return "rte";
    }
    switch (byte) {
    case 2:
      return "stc.sr";
    case 18:
      return "stc.gbr";
    case 34:
      return "stc.vbr";
    case 3:
      return "bsrf";
    case 35:
      return "braf";
    case 41:
      return "movt";
    case 10:
      return "sts.mach";
    case 26:
      return "sts.macl";
    case 42:
      return "sts.pr";
    default:
      return zero[low];
    }
  case 1:
    return "mov.l.disp_store";
  case 2:
    return two[low];
  case 3:
    return three[low];
  case 4:
    return byte < 48 ? four[byte >> 4][low] : low == 15 ? "mac.w" : "";
  case 5:
    return "mov.l.disp_load";
  case 6:
    return six[low];
  case 7:
    return "add.imm";
  case 8:
    return eight[(w >> 8) & 15];
  case 9:
    return "mov.w.pc";
  case 10:
    return "bra";
  case 11:
    return "bsr";
  case 12:
    return c[(w >> 8) & 15];
  case 13:
    return "mov.l.pc";
  case 14:
    return "mov.imm";
  default:
    return "";
  }
}
// Only fixed shifts use a count. Immediate comparisons sign-extend, logic zero-extends.
void decode_register_alu(Instruction &i) {
  struct Row {
    Name form;
    Effect effect;
    unsigned count = 0;
  };
  static constexpr Row rows[] = {{"addc", Effect::addc},
                                 {"addv", Effect::addv},
                                 {"subc", Effect::subc},
                                 {"subv", Effect::subv},
                                 {"neg", Effect::neg},
                                 {"negc", Effect::negc},
                                 {"cmp/eq.imm", Effect::cmp_eq_imm},
                                 {"cmp/hs", Effect::cmp_hs},
                                 {"cmp/ge", Effect::cmp_ge},
                                 {"cmp/hi", Effect::cmp_hi},
                                 {"cmp/gt", Effect::cmp_gt},
                                 {"cmp/pl", Effect::cmp_pl},
                                 {"cmp/pz", Effect::cmp_pz},
                                 {"cmp/str", Effect::cmp_str},
                                 {"dt", Effect::dt},
                                 {"movt", Effect::movt},
                                 {"sett", Effect::sett},
                                 {"clrt", Effect::clrt},
                                 {"swap.b", Effect::swap_b},
                                 {"swap.w", Effect::swap_w},
                                 {"xtrct", Effect::xtrct},
                                 {"extu.b", Effect::extu_b},
                                 {"extu.w", Effect::extu_w},
                                 {"not", Effect::bit_not},
                                 {"and.imm", Effect::and_imm},
                                 {"or.imm", Effect::or_imm},
                                 {"xor.imm", Effect::xor_imm},
                                 {"tst", Effect::tst},
                                 {"tst.imm", Effect::tst_imm},
                                 {"rotl", Effect::rotl},
                                 {"rotr", Effect::rotr},
                                 {"rotcl", Effect::rotcl},
                                 {"rotcr", Effect::rotcr},
                                 {"shal", Effect::shll},
                                 {"shar", Effect::shar},
                                 {"shll", Effect::shll},
                                 {"shlr", Effect::shlr},
                                 {"shll2", Effect::shift_left, 2},
                                 {"shll8", Effect::shift_left, 8},
                                 {"shll16", Effect::shift_left, 16},
                                 {"shlr2", Effect::shift_right, 2},
                                 {"shlr8", Effect::shift_right, 8},
                                 {"shlr16", Effect::shift_right, 16}};
  for (const auto &row : rows) {
    if (i.form != row.form)
      continue;
    i.effect = row.effect;
    if (row.count)
      i.immediate = row.count;
    if (i.form.ends_with(".imm")) {
      i.n = 0;
      if (i.effect != Effect::cmp_eq_imm)
        i.immediate = i.word & 255u;
    }
    return;
  }
}
// Only reached after the SH7604 form table has admitted a system transfer.
void decode_special(Instruction &i) {
  using R = SpecialRegister;
  static constexpr R control[] = {R::sr, R::gbr, R::vbr};
  static constexpr R system[] = {R::mach, R::macl, R::pr};
  const bool to_special = i.form.starts_with("ld");
  const bool is_control = i.form.starts_with("ldc.") || i.form.starts_with("stc.");
  i.inhibits_interrupt = true;
  i.special = is_control ? control[i.m] : system[i.m];
  i.effect = to_special ? Effect::write_special : Effect::read_special;
  i.width = 4;
  if (i.form.substr(3).starts_with(".l.")) {
    i.mode = to_special ? AddressMode::postincrement : AddressMode::predecrement;
    if (is_control)
      i.states = to_special ? 3 : 2;
  }
}
uint32_t extend(unsigned value, unsigned sign) { return (value ^ sign) - sign; }
} // namespace
Instruction decode(uint16_t word, uint32_t pc, uint32_t offset) {
  const unsigned w = word;
  const Name f = classify(w);
  Instruction i{pc, offset, word, f};
  if (f.empty()) {
    // Named counterexamples: SH-4 FADD, SH-2A JSR/N and RTS/N. All holes are illegal here.
    i.encoding = ((w & 0xf00f) == 0xf000 || (w & 0xf0ff) == 0x404b || w == 0x006b)
                     ? Encoding::other_variant
                     : Encoding::reserved;
    return i;
  }
  i.n = (w >> 8) & 15;
  i.m = (w >> 4) & 15;
  i.immediate = extend(w & 255, 128);
  using E = Effect;
  using F = Flow;
  if (f == "nop")
    i.effect = E::nop;
  else if (f == "mov")
    i.effect = E::copy;
  else if (f == "mov.imm")
    i.effect = E::constant;
  else if (f.ends_with(".load") || f.ends_with(".store")) {
    i.effect = f.ends_with(".load") ? E::load : E::store;
    i.width = 1u << (w & 3);
  } else if (f.ends_with(".pre") || f.ends_with(".post")) {
    const bool pre = f.ends_with(".pre");
    i.effect = pre ? E::store : E::load;
    i.width = 1u << (w & 3);
    // When the loaded register is also the address register the loaded value wins.
    if (pre)
      i.mode = AddressMode::predecrement;
    else if (i.n != i.m)
      i.mode = AddressMode::postincrement;
  } else if (f.ends_with("_store") || f.ends_with("_load")) {
    // Normalize R0 implicit operands. For stores n is the base, m is data.
    // For loads m is the base, n is the destination. GBR uses neither base field.
    const bool store = f.ends_with("_store");
    i.effect = store ? E::store : E::load;
    i.width = f.starts_with("mov.b") ? 1u : f.starts_with("mov.w") ? 2u : 4u;
    if ((w >> 12) == 0) {
      i.mode = AddressMode::indexed;
    } else if ((w >> 12) == 12) {
      i.mode = AddressMode::gbr;
      i.m = i.n = 0;
      i.immediate = (w & 255) * i.width;
    } else {
      i.mode = AddressMode::displacement;
      if (i.width != 4) {
        i.n = store ? i.m : 0;
        if (store)
          i.m = 0;
      }
      i.immediate = (w & 15) * i.width;
    }
  } else if (f == "mova") {
    i.effect = E::mova;
    i.n = 0;
    i.immediate = (w & 255) * 4;
  } else if (f.ends_with(".pc")) {
    i.effect = E::literal;
    i.width = f == "mov.l.pc" ? 4 : 2;
    i.immediate = (w & 255) * i.width;
  } else if (f == "exts.b" || f == "exts.w") {
    i.effect = E::extend;
    i.width = f == "exts.b" ? 1 : 2;
  } else if (f == "add")
    i.effect = E::add;
  else if (f == "add.imm")
    i.effect = E::add_constant;
  else if (f == "sub")
    i.effect = E::subtract;
  else if (f == "and")
    i.effect = E::bit_and;
  else if (f == "or")
    i.effect = E::bit_or;
  else if (f == "xor")
    i.effect = E::bit_xor;
  else if (f == "cmp/eq")
    i.effect = E::equal;
  else if (f.starts_with("ldc.") || f.starts_with("lds.") || f.starts_with("stc.") ||
           f.starts_with("sts.")) {
    decode_special(i);
  } else if (f == "tas.b") {
    i.effect = E::test_and_set;
    i.width = 1;
    i.keep = 0x7f;
    i.flip = 0x80;
    i.states = 4;
  } else if (f == "and.b" || f == "or.b" || f == "xor.b" || f == "tst.b") {
    i.effect = f == "tst.b" ? E::byte_test : E::byte_update;
    i.mode = AddressMode::gbr;
    i.n = 0;
    i.width = 1;
    i.immediate = w & 255;
    if (f == "and.b")
      i.keep = i.immediate;
    if (f == "or.b")
      i.keep = 255 ^ i.immediate;
    if (f == "or.b" || f == "xor.b")
      i.flip = i.immediate;
    i.states = 3;
  } else if (f == "mac.w" || f == "mac.l") {
    i.effect = E::accumulate;
    i.mode = AddressMode::postincrement;
    i.width = f == "mac.w" ? 2 : 4;
    i.states = 3;
  } else if (f == "mul.l" || f == "dmuls.l" || f == "dmulu.l") {
    i.effect = f == "mul.l" ? E::mul_l : f == "dmuls.l" ? E::dmuls_l : E::dmulu_l;
    i.width = 4;
    i.states = 2;
  } else if (f == "muls.w" || f == "mulu.w") {
    i.effect = f == "muls.w" ? E::muls_w : E::mulu_w;
    i.width = 2;
  } else if (f == "clrmac")
    i.effect = E::clrmac;
  else if (f == "div0s")
    i.effect = E::div0s;
  else if (f == "div0u")
    i.effect = E::div0u;
  else if (f == "div1")
    i.effect = E::div1;
  else if (f == "sleep") {
    i.flow = F::sleep;
    i.effect = E::sleep;
    i.states = 3;
  } else if (f == "trapa") {
    i.flow = F::trap;
    i.effect = E::trap;
    i.immediate = w & 255;
    i.states = 8;
  } else if (f == "bt" || f == "bf" || f == "bt/s" || f == "bf/s") {
    i.flow = F::conditional;
    i.delayed = f.ends_with("/s");
    i.when_t = f[1] == 't';
    i.immediate = pc + 4 + 2 * i.immediate;
    i.effect = E::transfer;
  } else if (f == "bra" || f == "bsr") {
    i.flow = f == "bra" ? F::branch : F::call;
    i.delayed = true;
    i.immediate = pc + 4 + 2 * extend(w & 4095, 2048);
    i.effect = E::transfer;
  } else if (f == "jmp" || f == "jsr" || f == "rts" || f == "rte" || f == "braf" || f == "bsrf") {
    i.delayed = true;
    i.register_relative = f == "braf" || f == "bsrf";
    i.flow = (f == "jmp" || f == "braf")   ? F::jump
             : (f == "jsr" || f == "bsrf") ? F::indirect_call
                                           : F::ret;
    i.effect = f == "rte" ? E::exception_return : E::transfer;
    if (f == "rte")
      i.states = 4;
  } else
    decode_register_alu(i);
  // Only model the documented one-state IF/MA case. Reject other
  // successors of a load in this profile rather than assuming no stall.
  switch (i.effect) {
  case E::load:
  case E::literal:
    i.loaded = 1u << i.n;
    if (i.effect == E::load) {
      if (i.mode != AddressMode::gbr)
        i.consumers = 1u << i.m;
      if (i.mode == AddressMode::indexed)
        i.consumers |= 1u;
    }
    i.known_successor = true;
    break;
  case E::store:
    i.consumers = 1u << i.m;
    if (i.mode != AddressMode::gbr)
      i.consumers |= 1u << i.n;
    if (i.mode == AddressMode::indexed)
      i.consumers |= 1u;
    i.known_successor = true;
    break;
  case E::subtract:
  case E::bit_and:
  case E::bit_or:
  case E::bit_xor:
  case E::equal:
  case E::addc:
  case E::addv:
  case E::subc:
  case E::subv:
  case E::neg:
  case E::negc:
  case E::cmp_hs:
  case E::cmp_ge:
  case E::cmp_hi:
  case E::cmp_gt:
  case E::cmp_str:
  case E::swap_b:
  case E::swap_w:
  case E::xtrct:
  case E::extend:
  case E::extu_b:
  case E::extu_w:
  case E::bit_not:
  case E::tst:
  case E::add:
  case E::copy:
    i.consumers = (1u << i.n) | (1u << i.m);
    i.known_successor = true;
    break;
  case E::cmp_eq_imm:
  case E::cmp_pl:
  case E::cmp_pz:
  case E::dt:
  case E::movt:
  case E::and_imm:
  case E::or_imm:
  case E::xor_imm:
  case E::tst_imm:
  case E::rotl:
  case E::rotr:
  case E::rotcl:
  case E::rotcr:
  case E::shll:
  case E::shar:
  case E::shlr:
  case E::shift_left:
  case E::shift_right:
  case E::constant:
  case E::add_constant:
    i.consumers = 1u << i.n;
    i.known_successor = true;
    break;
  case E::muls_w:
  case E::mulu_w:
  case E::mul_l:
  case E::dmuls_l:
  case E::dmulu_l:
  case E::accumulate:
    // SH-2 diagrams 7.23, 7.34, 7.53 and 7.63. Word products
    // occupy mm for two cycles, long products for four.
    i.multiplier_access = i.effect == E::accumulate || i.width == 4 ? 2 : 1;
    i.multiplier_delay = i.width == 4 ? 3 : 1;
    break;
  case E::read_special:
  case E::write_special:
    if (i.special == SpecialRegister::mach || i.special == SpecialRegister::macl) {
      i.multiplier_access = 1;
      i.multiplier_memory = i.mode != AddressMode::indirect;
      if (i.effect == E::read_special && !i.multiplier_memory)
        i.loaded = 1u << i.n;
    }
    break;
  case E::clrmac:
    i.multiplier_access = 1;
    break;
  case E::sett:
  case E::clrt:
  case E::nop:
    i.known_successor = true;
    break;
  default:
    break;
  }
  i.slot_legal = i.flow == F::next || i.flow == F::sleep;
  if (i.effect != E::reject) {
    if (!i.states)
      i.states = i.delayed && i.flow != F::conditional ? 2 : 1;
    i.taken_states = i.flow == F::conditional ? (i.delayed ? 2 : 3) : i.states;
  }
  return i;
}
} // namespace segarecomp::sh2
