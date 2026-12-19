#pragma once
#include <cstdint>
#include <string_view>

namespace segarecomp::sh2 {
enum class Encoding { legal, reserved, other_variant };
enum class Flow { next, branch, conditional, call, jump, indirect_call, ret, trap, sleep };
enum class AddressMode { indirect, predecrement, postincrement, indexed, displacement, gbr };
enum class SpecialRegister { sr, gbr, vbr, mach, macl, pr };
inline constexpr uint32_t sr_mask = 0x3f3u;
enum class Effect {
  trap,
  sleep,
  exception_return,
  clrmac,
  mul_l,
  muls_w,
  mulu_w,
  dmuls_l,
  dmulu_l,
  accumulate,
  div0s,
  div0u,
  div1,
  read_special,
  write_special,
  byte_update,
  byte_test,
  test_and_set,
  reject,
  nop,
  copy,
  constant,
  load,
  store,
  literal,
  mova,
  extend,
  add,
  add_constant,
  subtract,
  bit_and,
  bit_or,
  bit_xor,
  equal,
  addc,
  addv,
  subc,
  subv,
  neg,
  negc,
  cmp_eq_imm,
  cmp_hs,
  cmp_ge,
  cmp_hi,
  cmp_gt,
  cmp_pl,
  cmp_pz,
  cmp_str,
  dt,
  movt,
  sett,
  clrt,
  swap_b,
  swap_w,
  xtrct,
  extu_b,
  extu_w,
  bit_not,
  and_imm,
  or_imm,
  xor_imm,
  tst,
  tst_imm,
  rotl,
  rotr,
  rotcl,
  rotcr,
  shll,
  shar,
  shlr,
  shift_left,
  shift_right,
  transfer
};
struct Instruction {
  uint32_t pc, offset;
  uint16_t word;
  std::string_view form;
  Encoding encoding = Encoding::legal;
  Effect effect = Effect::reject;
  Flow flow = Flow::next;
  AddressMode mode = AddressMode::indirect;
  SpecialRegister special = SpecialRegister::sr;
  // Byte update replaces x with (x & keep) ^ flip.
  unsigned keep = 255, flip = 0;
  unsigned n = 0, m = 0, width = 0;
  uint32_t immediate = 0;
  bool register_relative = false, inhibits_interrupt = false;
  bool delayed = false, when_t = false, slot_legal = false;
  // GPR masks for the basic MOV load-use profile (Hitachi §7.5).
  unsigned loaded = 0, consumers = 0;
  bool known_successor = false;
  // Fixed IF/MA profile. First or second MA accesses the multiplier.
  unsigned multiplier_access = 0, multiplier_delay = 0;
  bool multiplier_memory = false;
  // Nominal issue states only. Zero means unknown.
  unsigned states = 0, taken_states = 0;
};
Instruction decode(uint16_t word, uint32_t pc = 0, uint32_t offset = 0);
} // namespace segarecomp::sh2
