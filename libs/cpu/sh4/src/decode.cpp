#include "segarecomp/cpu/sh4/decode.hpp"

namespace segarecomp::sh4 {
namespace {

// SH-4 Software Manual (Renesas, ADE-602-156), section 9 and the instruction code list of appendix A.
void decode_system(Instruction &i) {
  const unsigned w = i.word, low = w & 0xff;
  const auto control = [&](Op op, Control reg, bool memory) { i.op = op, i.reg = reg, i.memory = memory; };
  if ((w >> 12) == 0) {
    if (w == 0x0038) i.op = Op::ldtlb;
    else if (w == 0x0048) i.op = Op::clrs;
    else if (w == 0x0058) i.op = Op::sets;
    else if ((low & 0x8f) == 0x82) control(Op::read_control, Control::bank, false), i.m = (w >> 4) & 7;
    else switch (low) {
      case 0x32: control(Op::read_control, Control::ssr, false); break;
      case 0x42: control(Op::read_control, Control::spc, false); break;
      case 0x3a: control(Op::read_control, Control::sgr, false); break;
      case 0xfa: control(Op::read_control, Control::dbr, false); break;
      case 0x5a: control(Op::read_control, Control::fpul, false); break;
      case 0x6a: control(Op::read_control, Control::fpscr, false); break;
      case 0x83: i.op = Op::pref; break;
      case 0x93: i.op = Op::ocbi; break;
      case 0xa3: i.op = Op::ocbp; break;
      case 0xb3: i.op = Op::ocbwb; break;
      case 0xc3: i.op = Op::movca; break;
      default: break;
    }
    return;
  }
  if ((w >> 12) != 4) return;
  if ((w & 15) == 12) i.op = Op::shad;
  else if ((w & 15) == 13) i.op = Op::shld;
  else if ((low & 0x8f) == 0x83) control(Op::read_control, Control::bank, true), i.m = (w >> 4) & 7;
  else if ((low & 0x8f) == 0x87) control(Op::write_control, Control::bank, true), i.m = (w >> 4) & 7;
  else if ((low & 0x8f) == 0x8e) control(Op::write_control, Control::bank, false), i.m = (w >> 4) & 7;
  else switch (low) {
    case 0x33: control(Op::read_control, Control::ssr, true); break;
    case 0x43: control(Op::read_control, Control::spc, true); break;
    case 0x32: control(Op::read_control, Control::sgr, true); break;
    case 0xf2: control(Op::read_control, Control::dbr, true); break;
    case 0x52: control(Op::read_control, Control::fpul, true); break;
    case 0x62: control(Op::read_control, Control::fpscr, true); break;
    case 0x37: control(Op::write_control, Control::ssr, true); break;
    case 0x47: control(Op::write_control, Control::spc, true); break;
    case 0xf6: control(Op::write_control, Control::dbr, true); break;
    case 0x56: control(Op::write_control, Control::fpul, true); break;
    case 0x66: control(Op::write_control, Control::fpscr, true); break;
    case 0x3e: control(Op::write_control, Control::ssr, false); break;
    case 0x4e: control(Op::write_control, Control::spc, false); break;
    case 0xfa: control(Op::write_control, Control::dbr, false); break;
    case 0x5a: control(Op::write_control, Control::fpul, false); break;
    case 0x6a: control(Op::write_control, Control::fpscr, false); break;
    default: break;
  }
}

void decode_float(Instruction &i) {
  const auto arithmetic = [&](Op op) { i.op = op, i.uses_pr = true; };
  const auto transfer = [&](Op op, Address mode) { i.op = op, i.mode = mode, i.uses_sz = true; };
  switch (i.word & 15) {
    case 0: arithmetic(Op::fadd); return;
    case 1: arithmetic(Op::fsub); return;
    case 2: arithmetic(Op::fmul); return;
    case 3: arithmetic(Op::fdiv); return;
    case 4: arithmetic(Op::fcmp_eq); return;
    case 5: arithmetic(Op::fcmp_gt); return;
    case 6: transfer(Op::fload, Address::indexed); return;
    case 7: transfer(Op::fstore, Address::indexed); return;
    case 8: transfer(Op::fload, Address::indirect); return;
    case 9: transfer(Op::fload, Address::postincrement); return;
    case 10: transfer(Op::fstore, Address::indirect); return;
    case 11: transfer(Op::fstore, Address::predecrement); return;
    case 12: transfer(Op::fmove, Address::indirect); return;
    case 14: i.op = Op::fmac; return;
    case 13: break;
    default: return;
  }
  switch (i.m) {
    case 0: i.op = Op::fsts; return;
    case 1: i.op = Op::flds; return;
    case 2: arithmetic(Op::float_); return;
    case 3: arithmetic(Op::ftrc); return;
    case 4: arithmetic(Op::fneg); return;
    case 5: arithmetic(Op::fabs_); return;
    case 6: arithmetic(Op::fsqrt); return;
    case 7: i.op = Op::fsrra; return;
    case 8: i.op = Op::fldi0; return;
    case 9: i.op = Op::fldi1; return;
    case 10: if (!(i.n & 1)) i.op = Op::fcnvsd; return;
    case 11: if (!(i.n & 1)) i.op = Op::fcnvds; return;
    case 14: i.op = Op::fipr, i.m = (i.n & 3) * 4, i.n &= 12; return;
    case 15:
      if (i.word == 0xfbfd) i.op = Op::frchg;
      else if (i.word == 0xf3fd) i.op = Op::fschg;
      else if ((i.n & 3) == 1) i.op = Op::ftrv, i.n &= 12;
      else if (!(i.n & 1)) i.op = Op::fsca;
      return;
    default: return;
  }
}

}  // namespace

Instruction decode(std::uint16_t word, std::uint32_t pc) {
  Instruction i;
  i.pc = pc;
  i.word = word;
  i.n = (word >> 8) & 15;
  i.m = (word >> 4) & 15;
  if ((word >> 12) == 15) {
    decode_float(i);
    return i;
  }
  i.base = sh2::decode(word, pc);
  if (i.base.encoding == sh2::Encoding::legal && i.base.effect != sh2::Effect::reject) i.op = Op::shared;
  else decode_system(i);
  return i;
}

}  // namespace segarecomp::sh4
