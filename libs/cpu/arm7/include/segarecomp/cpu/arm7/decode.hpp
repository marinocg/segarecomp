#pragma once

// The ARM7DI's instructions (ARM7DI data sheet, 1994): 32-bit ARM state, no Thumb, no long multiply, no halfword transfers.

#include <cstdint>

namespace segarecomp::arm7 {

enum class Op : std::uint8_t {
  undefined,  // also what belongs to later cores and to coprocessors
  data,       // AND EOR SUB RSB ADD ADC SBC RSC TST TEQ CMP CMN ORR MOV BIC MVN
  multiply, swap, transfer, block, branch, software_interrupt, read_status, write_status
};

struct Instruction {
  std::uint32_t pc{}, word{};
  Op op{Op::undefined};
  unsigned condition{};              // 0 EQ ... 14 AL, 15 never
  unsigned code{};                   // of a data instruction
  unsigned n{}, d{}, s{}, m{};       // register fields
  bool set_flags{};                  // data, multiply
  bool immediate{};                  // the second operand or the offset is `value`
  bool shift_by_register{};          // by the low byte of Rs, otherwise by `amount`
  unsigned shift{}, amount{};        // 0 LSL, 1 LSR, 2 ASR, 3 ROR
  std::uint32_t value{};             // immediate; where a branch goes; the register list of a block
  bool rotated{};                    // the immediate was rotated, which gives the shifter's carry
  bool pre{}, up{}, byte{}, writeback{}, load{}, link{};
  bool user{};                       // block: the S bit. Single transfer: the T form
  bool saved{}, accumulate{};        // status: SPSR. multiply: MLA
  unsigned fields{};                 // write_status: bit 0 control, bit 3 flags

  // The instruction does not always go on to the next one.
  [[nodiscard]] bool leaves() const;
};

[[nodiscard]] Instruction decode(std::uint32_t pc, std::uint32_t word);

}  // namespace segarecomp::arm7
