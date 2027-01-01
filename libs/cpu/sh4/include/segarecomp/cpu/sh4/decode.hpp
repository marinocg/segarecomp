#pragma once

// SH-4 (SH7091/SH7750) instruction decoding. The forms the SH-4 shares with the SH-2 come from the SH-2 decoder; this adds the
// others. An encoding that is neither is illegal. What a floating-point word does depends on FPSCR.PR and FPSCR.SZ, which a
// decoder does not know: `Instruction` says which of them matter, and the code generator makes one body for each case.

#include <cstdint>
#include <string_view>

#include "segarecomp/cpu/sh2/decode.hpp"

namespace segarecomp::sh4 {

enum class Op : std::uint8_t {
  shared,  // as the SH-2: see Instruction::base
  illegal,
  shad, shld, clrs, sets, ldtlb, movca, ocbi, ocbp, ocbwb, pref,
  read_control, write_control,  // `reg` names the register; `memory` for the pushing and popping forms
  fadd, fsub, fmul, fdiv, fcmp_eq, fcmp_gt, fmac,
  fload, fstore, fmove,  // `mode` is the address form
  flds, fsts, float_, ftrc, fneg, fabs_, fsqrt, fsrra, fldi0, fldi1, fcnvsd, fcnvds, fsca, fipr, ftrv, frchg, fschg,
};

enum class Control : std::uint8_t { ssr, spc, sgr, dbr, bank, fpul, fpscr };
enum class Address : std::uint8_t { indirect, postincrement, predecrement, indexed };

struct Instruction {
  std::uint32_t pc{};
  std::uint16_t word{};
  Op op = Op::illegal;
  sh2::Instruction base;  // when op is shared
  unsigned n{}, m{};
  Control reg{};
  Address mode{};
  bool memory{};
  bool uses_pr{}, uses_sz{};  // the result depends on this bit of FPSCR

  [[nodiscard]] sh2::Flow flow() const { return op == Op::shared ? base.flow : sh2::Flow::next; }
  [[nodiscard]] bool legal() const { return op != Op::illegal; }
};

[[nodiscard]] Instruction decode(std::uint16_t word, std::uint32_t pc);

}  // namespace segarecomp::sh4
