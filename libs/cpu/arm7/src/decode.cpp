#include "segarecomp/cpu/arm7/decode.hpp"

#include <bit>

namespace segarecomp::arm7 {

bool Instruction::leaves() const {
  switch (op) {
    case Op::undefined: case Op::branch: case Op::software_interrupt: case Op::write_status: return true;
    case Op::data: return d == 15 && (code < 8 || code > 11);
    case Op::transfer: return load && d == 15;
    case Op::block: return load && (value >> 15U & 1U);
    default: return false;
  }
}

Instruction decode(std::uint32_t pc, std::uint32_t w) {
  Instruction i;
  const auto bit = [w](unsigned n) { return (w >> n & 1U) != 0U; };
  i.pc = pc, i.word = w;
  i.condition = w >> 28U;
  i.n = w >> 16U & 15U, i.d = w >> 12U & 15U, i.s = w >> 8U & 15U, i.m = w & 15U;
  const auto shifter = [&] {
    i.shift = w >> 5U & 3U;
    i.shift_by_register = bit(4);
    i.amount = w >> 7U & 31U;
  };
  switch (w >> 25U & 7U) {
    case 0:
      if ((w & 0xf0U) == 0x90U) {
        if ((w & 0x0fc00000U) == 0) {
          i.op = Op::multiply;  // Rd and Rn have changed places
          i.d = w >> 16U & 15U, i.n = w >> 12U & 15U;
          i.accumulate = bit(21), i.set_flags = bit(20);
          if (i.d == 15 || i.m == 15 || i.s == 15 || i.n == 15) i.op = Op::undefined;
        } else if ((w & 0x0fb00f00U) == 0x01000000U && i.n != 15 && i.d != 15 && i.m != 15) i.op = Op::swap, i.byte = bit(22);
        return i;
      }
      if ((w & 0x90U) == 0x90U) return i;
      if ((w & 0x01900000U) == 0x01000000U) {  // TST to CMN without flags: the status registers
        if ((w & 0x0fbf0fffU) == 0x010f0000U && i.d != 15) i.op = Op::read_status, i.saved = bit(22);
        else if ((w & 0x0fb0fff0U) == 0x0120f000U && i.m != 15) i.op = Op::write_status, i.saved = bit(22), i.fields = w >> 16U & 9U;
        return i;
      }
      shifter();
      if (i.shift_by_register && i.s == 15) return i;
      break;
    case 1:
      i.immediate = true;
      i.value = std::rotr(w & 0xffU, static_cast<int>(2 * i.s));
      i.rotated = i.s != 0;
      if ((w & 0x01900000U) == 0x01000000U) {
        if ((w & 0x0fb0f000U) == 0x0320f000U) i.op = Op::write_status, i.saved = bit(22), i.fields = w >> 16U & 9U;
        return i;
      }
      break;
    case 2: case 3:
      i.immediate = !bit(25);
      if (!i.immediate) {
        if (bit(4) || i.m == 15) return i;
        shifter();
      } else i.value = w & 0xfffU;
      i.pre = bit(24), i.up = bit(23), i.byte = bit(22), i.load = bit(20);
      i.user = !i.pre && bit(21);
      i.writeback = !i.pre || bit(21);
      if ((i.writeback && i.n == 15) || (i.byte && i.d == 15)) return i;
      i.op = Op::transfer;
      return i;
    case 4:
      i.pre = bit(24), i.up = bit(23), i.user = bit(22), i.writeback = bit(21), i.load = bit(20);
      i.value = w & 0xffffU;
      if (i.value && i.n != 15) i.op = Op::block;
      return i;
    case 5:
      i.op = Op::branch, i.link = bit(24);
      i.value = pc + 8 + (static_cast<std::uint32_t>(static_cast<std::int32_t>(w << 8U) >> 8U) << 2U);
      return i;
    case 7:
      if (bit(24)) i.op = Op::software_interrupt;
      return i;
    default: return i;
  }
  i.op = Op::data;
  i.code = w >> 21U & 15U, i.set_flags = bit(20);
  return i;
}

}  // namespace segarecomp::arm7
