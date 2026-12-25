#pragma once
#include "segarecomp/recomp_map.hpp"
#include "segarecomp/sha256.hpp"
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace segarecomp::saturn {
// Static DSP profile. Unused parallel fields must be zero.
// Emit straight-line effects for each PC. The board sees no decoder.
inline bool dsp_unit(const std::vector<uint8_t> &bytes, const std::string &suffix,
                     std::ostream &out, bool compatibility) {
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
    } else if ((w >> 28) == 12) {
      bool counter = (w & 0x2000) != 0;
      unsigned endpoint = (w >> 8) & 15;
      if (endpoint > 4 || (endpoint == 4 && (w & 4096)) || (w & 0x0ffc0000) ||
          (counter ? (w & 248) != 0 : !(w & 255)) ||
          (!(w & 4096) && (w & 0x30000) && !(counter && ((w >> 15) & 7) == 2)))
        return false;
      unsigned add = (w >> 15) & 7;
      if (counter && !(w & 4096) && add == 2)
        add = 1; // Two halfwords advance the work RAM source one word.
      if (counter) {
        unsigned bank = w & 3;
        code << "d->dma_count=d->ram[" << bank << "][d->ct[" << bank
             << "]]&255u;"
                "if(!d->dma_count)d->dma_count=256;";
        if (w & 4)
          code << "d->ct[" << bank << "]=(d->ct[" << bank << "]+1)&63u;";
      } else
        code << "d->dma_count=" << (w & 255) << "u;";
      code << "d->dma_position=0;d->dma_bank=" << endpoint << "u;d->dma_write=" << ((w >> 12) & 1)
           << "u;d->dma_hold=" << ((w >> 14) & 1)
           << "u;d->dma_stride=" << (add ? 1u << (add - 1) : 0) << "u;d->dma_address=d->"
           << (w & 4096 ? "write" : "read") << "_address;";
    } else if ((w & 0xfc07ff00) == 0xd0000000 || w == 0xe8000000 || w == 0xe0000000) {
      if (slot || (w & 255) >= count)
        return false;
      if (w == 0xe0000000)
        code << "if(d->loops){--d->loops;d->delayed=1;d->target=d->top;}";
      else if (w == 0xe8000000)
        code << "if(d->loops){--d->loops;d->delayed=1;d->target=" << pc << "u;}";
      else {
        unsigned cond = (w >> 19) & 127;
        if (cond) {
          unsigned mask = cond & 15;
          if ((cond & 0x50) != 64 ||
              (mask != 1 && mask != 2 && mask != 3 && mask != 4 && mask != 8))
            return false;
          unsigned flag = mask == 8 ? 0x80000 : mask == 4 ? 0x100000 : mask << 21;
          code << "if((d->flags&" << flag << "u)" << (cond & 32 ? "!=" : "==") << "0){";
        }
        code << "d->delayed=1;d->target=" << (w & 255) << "u;";
        if (cond)
          code << "}";
      }
      slot = true;
      code << "break;}\n";
      continue;
    } else if ((w >> 30) == 2) {
      unsigned dest = (w >> 26) & 15;
      bool conditional = (w & 0x2000000) != 0;
      unsigned sign = conditional ? 0x40000 : 0x1000000;
      uint32_t value = w & (2 * sign - 1);
      if (value & sign)
        value |= ~(2 * sign - 1);
      if (conditional) {
        unsigned cond = (w >> 19) & 63, mask = cond & 15;
        if ((cond & 16) || (mask != 1 && mask != 2 && mask != 3 && mask != 4 && mask != 8))
          return false;
        unsigned flag = mask == 8 ? 0x80000 : mask == 4 ? 0x100000 : mask << 21;
        code << "if((d->flags&" << flag << "u)" << (cond & 32 ? "!=" : "==") << "0){";
      }
      if (dest < 4)
        code << "d->ram[" << dest << "][d->ct[" << dest << "]]=" << value << "u;" << "d->ct["
             << dest << "]=(d->ct[" << dest << "]+1)&63u;";
      else if (dest == 4)
        code << "d->x=" << value << "u;";
      else if (dest == 5)
        code << "d->p=" << value << "u;d->ph=" << (value >> 31 ? 65535 : 0) << "u;";
      else if (dest == 6 || dest == 7)
        code << (dest == 6 ? "d->read_address=" : "d->write_address=") << (value & 0x1ffffff)
             << "u;";
      else if (dest == 10)
        code << "d->loops=" << (value & 65535) << "u;";
      else if (dest == 12) {
        if (slot || value >= count)
          return false;
        code << "d->top=" << pc + 1 << "u;d->delayed=1;d->target=" << value << "u;";
      } else
        return false;
      if (conditional)
        code << "}";
      if (dest == 12) {
        slot = true;
        code << "break;}\n";
        continue;
      }
    } else if ((w >> 30) == 0) {
      unsigned alu = w >> 26, y = (w >> 17) & 3, bank = (w >> 14) & 7;
      unsigned x = (w >> 23) & 3, xb = (w >> 20) & 7;
      bool loadx = (w & 0x2000000) != 0, loady = (w & 0x80000) != 0;
      unsigned d1 = (w >> 12) & 3, dest = (w >> 8) & 15, source = w & 255;
      if ((alu > 6 && alu != 8 && alu != 9 && alu != 10 && alu != 11 && alu != 15) ||
          (x == 1 && (!compatibility || loadx || xb)) || (xb && !loadx && x != 3) ||
          (bank && y != 3 && !loady) || (!d1 && (w & 4095)) || d1 == 2 ||
          (d1 == 3 && source > 7 && source != 9 && source != 10) ||
          (d1 && (dest == 8 || dest == 9)))
        return false;
      // Read all sources before writing any destination. Each MC bank
      // advances at most once even when both buses select the same word.
      unsigned increment = 0;
      auto read = [&](unsigned b) {
        if (b & 4)
          increment |= 1u << (b & 3);
        auto id = std::to_string(b & 3);
        return "d->ram[" + id + "][d->ct[" + id + "]]";
      };
      if (loadx || x == 3)
        code << "uint32_t vx=" << read(xb) << ";";
      if (loady || y == 3)
        code << "uint32_t vy=" << read(bank) << ";";
      if (alu == 6) {
        code << "uint64_t sum=((uint64_t)d->ah<<32)+d->a+((uint64_t)d->ph<<32)+d->p;"
                "uint32_t r=(uint32_t)sum,h=(uint32_t)(sum>>32)&65535u;"
                "d->flags=((r|h)?0u:0x200000u)|((h>>15)<<22)|((uint32_t)(sum>>48)<<20);";
      } else {
        const char *ops[] = {"", "&", "|", "^", "+", "-"};
        code << "uint32_t h=d->ah,r=d->a";
        if (alu && alu <= 5)
          code << ops[alu] << "d->p";
        if (alu == 8)
          code << ">>1|(d->a&0x80000000u)";
        if (alu == 9)
          code << ">>1|(d->a<<31)";
        if (alu == 10)
          code << "<<1";
        if (alu == 11)
          code << "<<1|(d->a>>31)";
        if (alu == 15)
          code << "<<8|(d->a>>24)";
        code << ";";
        if (alu) {
          code << "d->flags=(r?0u:0x200000u)|((r>>31)<<22);";
          if (alu >= 8)
            code << "if(d->a&"
                 << (alu <= 9    ? 1u
                     : alu == 15 ? 0x1000000u
                                 : 0x80000000u)
                 << "u)d->flags|=0x100000u;";
          else if (alu >= 4)
            code << "if(" << (alu == 4 ? "r<d->a" : "d->a<d->p") << ")d->flags|=0x100000u;";
        }
      }
      code << "(void)r;(void)h;";
      if (d1) {
        code << "uint32_t move=";
        if (d1 == 1)
          code << ((w & 128) ? w | 0xffffff00 : w & 255) << "u";
        else if (source < 8)
          code << read(source);
        else
          code << (source == 9 ? "r" : "(h<<16)|(r>>16)");
        code << ";";
      }
      if (x == 2)
        code << "uint64_t product=(uint64_t)((int64_t)(int32_t)d->x*(int32_t)d->y);"
                "d->p=(uint32_t)product;d->ph=(uint32_t)(product>>32)&65535u;";
      if (x == 3)
        code << "d->p=vx;d->ph=(vx>>31)*65535u;";
      if (loadx)
        code << "d->x=vx;";
      if (loady)
        code << "d->y=vy;";
      if (y == 1)
        code << "d->a=d->ah=0;";
      if (y == 2)
        code << "d->a=r;d->ah=h;";
      if (y == 3)
        code << "d->a=vy;d->ah=(vy>>31)*65535u;";
      if (d1) {
        if (dest < 4)
          code << read(dest + 4) << "=move;";
        else if (dest == 4)
          code << "d->x=move;";
        else if (dest == 5)
          code << "d->p=move;d->ph=(move>>31)*65535u;";
        else if (dest == 6 || dest == 7)
          code << (dest == 6 ? "d->read_address=" : "d->write_address=") << "move&0x1ffffffu;";
        else if (dest == 10)
          code << "d->loops=move&65535u;";
        else if (dest == 11)
          code << "d->top=move&255u;";
        else {
          code << "d->ct[" << dest - 12 << "]=move&63u;";
          increment &= ~(1u << (dest - 12));
        }
      }
      for (unsigned j = 0; j < 4; j++)
        if (increment & (1u << j))
          code << "d->ct[" << j << "]=(d->ct[" << j << "]+1)&63u;";
    } else
      return false;
    slot = false;
    code << "break;}\n";
  }
  out << "static const uint32_t words" << suffix << "[]={" << data.str() << "};\nstatic void step"
      << suffix
      << "(sat_dsp *d){unsigned next=d->delayed?d->target:d->pc+1;"
         "d->delayed=0;switch(d->pc){\n"
      << code.str() << "}d->pc=next;}\n";
  return out.good();
}

inline bool dsp(const char *file, std::string_view digest, std::ostream &out,
                bool compatibility = false) {
  std::ifstream input(file, std::ios::binary | std::ios::ate);
  auto size = input.tellg();
  if (size <= 0 || size > 1024 || size % 4)
    return false;
  std::vector<uint8_t> bytes(static_cast<size_t>(size));
  if (!input.seekg(0).read(reinterpret_cast<char *>(bytes.data()), size) ||
      sha256_hex(bytes) != digest)
    return false;
  std::ostringstream unit;
  if (!dsp_unit(bytes, "", unit, compatibility))
    return false;
  out << "#include \"dsp.h\"\n"
      << unit.str() << "const sat_dsp_image sat_compiled_dsp={words," << bytes.size() / 4
      << ",step,0};\n";
  return out.good();
}

// The DSP programs of a recompilation map, tried in map order when one starts.
inline bool dsp_programs(const std::vector<recomp_map::DspProgram> &declared,
                         const std::vector<std::vector<uint8_t>> &programs, std::ostream &out,
                         std::ostream &error) {
  if (programs.empty()) {
    error << "saturn-aot: the map names no DSP program\n";
    return false;
  }
  std::ostringstream units, table;
  for (size_t k = programs.size(); k--;) {
    if (programs[k].empty() ||
        !dsp_unit(programs[k], std::to_string(k), units, declared[k].reserved_x)) {
      error << "saturn-aot: DSP program " << k
            << (programs[k].empty() ? " needs a derivation output\n"
                                    : " is outside the supported profile\n");
      return false;
    }
    table << (k ? "static const sat_dsp_image image" + std::to_string(k)
                : std::string("const sat_dsp_image sat_compiled_dsp"))
          << "={words" << k << "," << programs[k].size() / 4 << ",step" << k << ",";
    if (k + 1 < programs.size())
      table << "&image" << k + 1;
    else
      table << "0";
    table << "};\n";
  }
  out << "#include \"dsp.h\"\n" << units.str() << table.str();
  return out.good();
}
} // namespace segarecomp::saturn
