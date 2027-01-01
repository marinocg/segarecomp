// Writes the C11 of the authored ARM program of tools/arm7_oracle.py.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "segarecomp/codegen/c11/arm7.hpp"

static constexpr std::uint32_t words[] = {
#include "arm7_oracle_program.inc"
    ,  // What the oracle cannot answer, from the ARM7DI data sheet. Entered by arm7_differential_test.c.
    0xe5910001,  // ldr r0,[r1,#1]        rotated
    0xe5812006,  // str r2,[r1,#6]        to the aligned word
    0xe10f3000,  // mrs r3,cpsr
    0xe129f004,  // msr cpsr,r4           to FIQ mode, which has its own r8 to r14
    0xe3a08001,  // mov r8,#1
    0xe3a0d002,  // mov r13,#2
    0xe8c16000,  // stmia r1,{r13,r14}^   the user's
    0xe25ef004,  // subs pc,r14,#4        returns from an exception
    0xe1a05115,  // mov r5,r5,lsl r1
    0xe08f6517,  // add r6,pc,r7,lsl r5   pc is 12 ahead
    0xef000000,  // svc 0
    0xee000000,  // a coprocessor instruction
};

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  std::vector<std::uint8_t> bytes;
  for (const std::uint32_t w : words)
    for (unsigned k = 0; k < 4; ++k) bytes.push_back(static_cast<std::uint8_t>(w >> 8 * k));
  const std::string text = segarecomp::arm7::emit({bytes, 0x10000, 0, "/AUTHORED", "authored"});
  std::FILE *file = std::fopen(argv[1], "wb");
  if (file == nullptr) return 1;
  std::fwrite(text.data(), 1, text.size(), file);
  return std::fclose(file) ? 1 : 0;
}
