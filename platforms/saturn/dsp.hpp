#pragma once
#include "segarecomp/sha256.hpp"
#include <fstream>
#include <sstream>
#include <vector>

namespace segarecomp::saturn {
// Static, low-32-bit DSP profile. Unused parallel fields must be zero.
// Emit straight-line effects for each PC. The board sees no decoder.
inline bool dsp(const char *file, std::string_view digest, std::ostream &out) {
  std::ifstream input(file, std::ios::binary | std::ios::ate);
  auto size = input.tellg();
  if (size <= 0 || size > 1024 || size % 4)
    return false;
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  if (!input.seekg(0).read(reinterpret_cast<char *>(bytes.data()), size) ||
      sha256_hex(bytes) != digest)
    return false;
  std::ostringstream data, code;
  const unsigned count = static_cast<unsigned>(bytes.size() / 4);
  bool slot = false;
  for (unsigned pc = 0; pc < count; ++pc) {
    uint32_t w = 0;
    for (unsigned j = 0; j < 4; ++j)
      w = (w << 8) | bytes[pc * 4 + j];
    data << w << "u,";
    code << "case " << pc << ":{\n";
    if (pc + 1 == count) {
      if (slot || (w != 0xf0000000 && w != 0xf8000000))
        return false;
      code << "d->due=0;";
      if (w == 0xf8000000)
        code << "d->pending=1;d->flags|=0x40000u;";
    } else if ((w & 0xffffff00) == 0xd0000000 || w == 0xe8000000) {
      if (slot || (w & 255) >= count)
        return false;
      if (w == 0xe8000000)
        code << "if(d->loops){--d->loops;d->delayed=1;d->target=" << pc << "u;}";
      else
        code << "d->delayed=1;d->target=" << (w & 255) << "u;";
      slot = true;
      code << "break;}\n";
      continue;
    } else if ((w >> 30) == 2 && !(w & 0x02000000)) {
      unsigned dest = (w >> 26) & 15;
      uint32_t value = w & 0x1ffffff;
      if (value & 0x1000000)
        value |= 0xfe000000;
      if (dest < 4)
        code << "d->ram[" << dest << "][d->ct[" << dest << "]]=" << value << "u;"
             << "d->ct[" << dest << "]=(d->ct[" << dest << "]+1)&63u;";
      else if (dest == 4 || dest == 5)
        code << (dest == 4 ? "d->x=" : "d->p=") << value << "u;";
      else if (dest == 10)
        code << "d->loops=" << (value & 65535) << "u;";
      else
        return false;
    } else if ((w >> 30) == 0) {
      unsigned alu = w >> 26, y = (w >> 17) & 3, bank = (w >> 14) & 7;
      unsigned d1 = (w >> 12) & 3, dest = (w >> 8) & 15;
      if (alu > 5 || (w & 0x03f80000) || (bank && y != 3) || bank > 3 || (!d1 && (w & 0xfff)) ||
          d1 == 2 || (d1 == 3 && (w & 255) != 9) || (d1 && dest >= 4 && dest < 12))
        return false;
      const char *ops[] = {"", "&", "|", "^", "+", "-"};
      code << "uint32_t r=d->a";
      if (alu)
        code << ops[alu] << "d->p";
      code << ";(void)r;";
      if (alu) {
        code << "d->flags=(r?0u:0x200000u)|((r>>31)<<22);";
        if (alu >= 4)
          code << "if(" << (alu == 4 ? "r<d->a" : "d->a<d->p") << ")d->flags|=0x100000u;";
      }
      if (y == 1)
        code << "d->a=0;";
      if (y == 2)
        code << "d->a=r;";
      if (y == 3)
        code << "d->a=d->ram[" << bank << "][d->ct[" << bank << "]];";
      if (d1) {
        auto src =
            d1 == 3 ? std::string("r") : std::to_string((w & 128) ? w | 0xffffff00 : w & 255) + "u";
        if (dest < 4)
          code << "d->ram[" << dest << "][d->ct[" << dest << "]]=" << src << ";"
               << "d->ct[" << dest << "]=(d->ct[" << dest << "]+1)&63u;";
        else
          code << "d->ct[" << dest - 12 << "]=" << src << "&63u;";
      }
    } else
      return false;
    slot = false;
    code << "break;}\n";
  }
  out << "#include \"dsp.h\"\nstatic const uint32_t words[]={" << data.str()
      << "};\nstatic void step(sat_dsp *d){unsigned next=d->delayed?d->target:d->pc+1;"
         "d->delayed=0;switch(d->pc){\n"
      << code.str() << "}d->pc=next;}\nconst sat_dsp_image sat_compiled_dsp={words," << count
      << ",step};\n";
  return out.good();
}
} // namespace segarecomp::saturn
