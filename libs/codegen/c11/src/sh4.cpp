#include "segarecomp/codegen/c11/sh4.hpp"

#include <algorithm>
#include <bitset>
#include <cstdio>
#include <map>
#include <optional>
#include <set>

#include "segarecomp/cpu/sh4/decode.hpp"

namespace segarecomp::sh4 {
namespace {

using sh2::AddressMode;
using sh2::Effect;
using sh2::Flow;

constexpr unsigned kMaxBlock = 64;  // instructions; longer runs are cut, so that events are not late
constexpr std::uint32_t kPr = 1U << 19U, kSz = 1U << 20U;

std::string hex(std::uint32_t v) {
  char text[16];
  std::snprintf(text, sizeof text, "0x%xu", static_cast<unsigned>(v));
  return text;
}
std::string num(unsigned v) { return std::to_string(v); }
std::string r(unsigned n) { return "r" + num(n); }
std::string f(unsigned n) { return "f" + num(n & 15U); }

struct Block {
  std::vector<Instruction> body;       // the delay slot is the last one, after its branch
  std::vector<std::uint32_t> next;     // blocks of the same function
  bool open = false;                   // runs on into the instruction after it
  std::uint32_t end{};
};

class Translator {
 public:
  Translator(const Image &image, unsigned units) : image_(image), units_(std::max(units, 1U)) {}

  Output run(std::span<const std::uint32_t> roots, bool guess) {
    for (const std::uint32_t root : roots) explore(root, false);
    if (guess) {
      for (std::uint32_t at = 0; at + 4 <= size(); at += 4) {
        const std::uint32_t word = word32(image_.base + at) & 0xdfffffffU;  // code is also called through the uncached mirror
        if ((word & 1U) || !inside(word, 2) || leaders_.contains(word)) continue;
        ++out_.candidates;
        if (!explore(word, true)) ++out_.rejected;
        // What a guess calls is a guess of its own: one that fails does not take its callers along.
        while (!called_.empty()) {
          const std::uint32_t callee = called_.back();
          called_.pop_back();
          if (!leaders_.contains(callee)) explore(callee, true);
        }
      }
    }
    build_blocks();
    write();
    return std::move(out_);
  }

 private:
  std::uint32_t size() const { return static_cast<std::uint32_t>(image_.bytes.size()); }
  static bool within(std::uint32_t pc, std::uint32_t n, std::uint32_t base, std::uint32_t bytes) { return pc >= base && pc - base <= bytes && bytes - (pc - base) >= n; }
  bool inside(std::uint32_t pc, std::uint32_t n) const {
    return within(pc, n, image_.base, size()) || std::any_of(image_.copies.begin(), image_.copies.end(), [&](const Copy &c) { return within(pc, n, c.base, c.size); });
  }
  // Where the byte at `pc` is in the image.
  std::size_t place(std::uint32_t pc) const {
    for (const Copy &c : image_.copies) if (within(pc, 1, c.base, c.size)) return pc - c.base + c.source - image_.base;
    return pc - image_.base;
  }
  std::uint16_t word16(std::uint32_t pc) const {
    const std::size_t at = place(pc);
    return static_cast<std::uint16_t>(image_.bytes[at] | image_.bytes[at + 1] << 8);
  }
  std::uint32_t word32(std::uint32_t pc) const { return word16(pc) | static_cast<std::uint32_t>(word16(pc + 2)) << 16U; }
  Instruction at(std::uint32_t pc) const { return inside(pc, 2) ? decode(word16(pc), pc) : Instruction{}; }

  static std::uint32_t literal_address(const Instruction &i) {
    return (i.base.width == 2 && i.base.effect == Effect::literal ? i.pc : i.pc & ~3U) + 4 + i.base.immediate;
  }

  // The value an earlier instruction of the same straight run loaded from the constants, if it is still in `reg`.
  std::optional<std::uint32_t> constant(std::uint32_t pc, unsigned reg) const {
    for (unsigned k = 1; k <= 24 && inside(pc - 2 * k, 2); ++k) {
      const Instruction i = at(pc - 2 * k);
      if (i.op != Op::shared) continue;
      if (i.flow() != Flow::next && i.flow() != Flow::conditional) return {};
      if (i.base.effect == Effect::literal && i.base.n == reg) {
        const std::uint32_t from = literal_address(i);
        if (!inside(from, i.base.width)) return {};
        return i.base.width == 4 ? word32(from) : static_cast<std::uint32_t>(static_cast<std::int16_t>(word16(from)));
      }
      if (writes_general(i, reg)) return {};
    }
    return {};
  }
  static bool writes_general(const Instruction &i, unsigned reg) {
    switch (i.base.effect) {
      case Effect::store: return i.base.mode == AddressMode::predecrement && i.base.n == reg;
      case Effect::load: return i.base.n == reg || (i.base.mode == AddressMode::postincrement && i.base.m == reg);
      case Effect::equal: case Effect::cmp_eq_imm: case Effect::cmp_hs: case Effect::cmp_ge: case Effect::cmp_hi: case Effect::cmp_gt:
      case Effect::cmp_pl: case Effect::cmp_pz: case Effect::cmp_str: case Effect::tst: case Effect::tst_imm: case Effect::nop:
      case Effect::transfer: return false;
      default: return i.base.n == reg;
    }
  }

  // The targets of BRAF through a table of offsets: MOVA or a constant, an indexed load, and sometimes a shift or a zero extension.
  std::vector<std::uint32_t> switch_targets(const Instruction &branch) const {
    std::optional<std::uint32_t> table;
    unsigned width = 0, scale = 1, base = 0;
    bool zero = false;
    for (unsigned k = 1; k <= 10 && inside(branch.pc - 2 * k, 2); ++k) {
      const Instruction i = at(branch.pc - 2 * k);
      if (i.op != Op::shared) continue;
      if (i.base.effect == Effect::mova) { table = literal_address(i); break; }
      // Or the table's address is a constant; it follows the branch.
      if (width && i.base.effect == Effect::literal && i.base.width == 4 && (i.base.n == 0 || i.base.n == base)) {
        const std::uint32_t from = literal_address(i);
        if (const std::uint32_t value = inside(from, 4) ? word32(from) : 0; value > branch.pc && value - branch.pc < 0x100U) { table = value; break; }
      }
      if (!width && i.base.effect == Effect::load && i.base.mode == AddressMode::indexed) width = i.base.width, base = i.base.m;
      if (!width && i.base.effect == Effect::extu_b) zero = true;
      if (!width && i.base.effect == Effect::extu_w) zero = true;
      if (!width && (i.base.effect == Effect::shll || (i.base.effect == Effect::add && i.base.n == i.base.m))) scale = 2;
    }
    std::vector<std::uint32_t> targets;
    if (!table || !width) return targets;
    std::uint32_t lowest = 0xffffffffU;
    for (std::uint32_t at = *table; inside(at, width) && at < lowest && targets.size() < 1024; at += width) {
      std::uint32_t value = width == 4 ? word32(at) : width == 2 ? word16(at) : image_.bytes[place(at)];
      if (!zero && width < 4) value = width == 2 ? static_cast<std::uint32_t>(static_cast<std::int16_t>(value)) : static_cast<std::uint32_t>(static_cast<std::int8_t>(value));
      const std::uint32_t target = branch.pc + 4 + value * scale;
      if ((target & 1U) || !inside(target, 2) || !at_legal(target)) break;
      if (target > branch.pc && target < at + width) break;  // inside the table: padding after its last entry
      if (target > *table) lowest = std::min(lowest, target);
      targets.push_back(target);
    }
    return targets;
  }
  bool at_legal(std::uint32_t pc) const { return at(pc).legal(); }

  // Follows code from `root`. A guess that meets something which is no code is forgotten whole.
  bool explore(std::uint32_t root, bool guess) {
    if (!inside(root, 2) || (root & 1U)) return false;
    std::vector<std::uint32_t> work{root}, calls;
    std::set<std::uint32_t> leaders, seen;
    std::map<std::uint32_t, std::vector<std::uint32_t>> tables;
    bool good = true;
    while (!work.empty() && good) {
      std::uint32_t pc = work.back();
      work.pop_back();
      if (leaders_.contains(pc) || !leaders.insert(pc).second) continue;
      while (good) {
        if (seen_.contains(pc)) break;
        if (!seen.insert(pc).second) break;
        const Instruction i = at(pc);
        if (!i.legal()) { good = !guess; break; }
        if (i.flow() == Flow::next) {
          // Two zero words are no instructions anybody writes; the encoding itself is illegal and was refused above.
          pc += 2;
          continue;
        }
        if (i.base.delayed) {
          const Instruction slot = at(pc + 2);
          if (!slot.legal() || slot.flow() != Flow::next) { good = !guess; break; }
        }
        const std::uint32_t after = pc + (i.base.delayed ? 4 : 2);
        switch (i.flow()) {
          case Flow::branch: work.push_back(i.base.immediate); break;
          case Flow::conditional: work.push_back(i.base.immediate), work.push_back(after); break;
          case Flow::call: (guess ? calls : work).push_back(i.base.immediate), work.push_back(after); break;
          case Flow::indirect_call:
            work.push_back(after);
            if (const auto to = constant(pc, i.base.n)) {
              const std::uint32_t target = (i.base.register_relative ? pc + 4 + *to : *to) & 0xdfffffffU;
              if (inside(target, 2) && !(target & 1U)) (guess ? calls : work).push_back(target);
            }
            break;
          case Flow::jump:
            if (i.base.register_relative) {
              auto targets = switch_targets(i);
              if (targets.empty())
                if (const auto to = constant(pc, i.base.n)) targets.push_back(pc + 4 + *to);
              for (const std::uint32_t t : targets) work.push_back(t);
              tables[pc] = std::move(targets);
            } else if (const auto to = constant(pc, i.base.n); to && inside(*to & 0xdfffffffU, 2)) work.push_back(*to & 0xdfffffffU);
            break;
          case Flow::trap: case Flow::sleep: work.push_back(after); break;
          default: break;
        }
        break;
      }
      if (guess && !work.empty() && !inside(work.back(), 2)) good = false;
    }
    if (!good) return false;
    leaders_.merge(leaders);
    seen_.merge(seen);
    tables_.merge(tables);
    called_.insert(called_.end(), calls.begin(), calls.end());
    return true;
  }

  static bool ends_block(const Instruction &i) {
    if (i.flow() != Flow::next) return true;
    if (i.op == Op::write_control && i.reg == Control::fpscr) return true;
    return i.op == Op::shared && i.base.effect == Effect::write_special && i.base.special == sh2::SpecialRegister::sr;
  }

  void build_blocks() {
    // A word whose address the code takes may be one it also writes: no constant.
    for (const std::uint32_t pc : seen_)
      if (const Instruction i = at(pc); i.op == Op::shared) {
        if (i.base.effect == Effect::mova) addressed_.insert(literal_address(i));
        if (i.base.effect == Effect::literal && i.base.width == 4 && inside(literal_address(i), 4)) addressed_.insert(word32(literal_address(i)) & 0xdffffffcU);
      }
    for (auto it = leaders_.begin(); it != leaders_.end(); ++it) {
      Block b;
      std::uint32_t pc = *it;
      for (;;) {
        Instruction i = at(pc);
        b.body.push_back(i);
        pc += 2;
        if (!i.legal()) break;
        if (i.flow() != Flow::next) {
          const std::uint32_t after = pc + (i.base.delayed ? 2 : 0);
          if (i.base.delayed) b.body.push_back(at(pc));
          if (i.flow() == Flow::branch || i.flow() == Flow::conditional) b.next.push_back(i.base.immediate);
          if (i.flow() == Flow::conditional) b.next.push_back(after);
          if (i.flow() == Flow::jump && tables_.contains(i.pc)) b.next = tables_[i.pc];
          pc = after;
          break;
        }
        const bool cut = ends_block(i) || b.body.size() == kMaxBlock;
        if (cut || leaders_.contains(pc)) {
          if (cut) leaders_.insert(pc);  // visited later: it is greater
          b.open = true;
          b.next.push_back(pc);
          break;
        }
      }
      b.end = pc;
      blocks_[*it] = std::move(b);
    }
    // A function is what jumps, not calls, connect.
    std::map<std::uint32_t, std::uint32_t> parent;
    for (const auto &[pc, b] : blocks_) parent[pc] = pc;
    const auto find = [&](std::uint32_t x) {
      while (parent[x] != x) x = parent[x] = parent[parent[x]];
      return x;
    };
    for (auto &[pc, b] : blocks_) {
      std::erase_if(b.next, [&](std::uint32_t to) { return !blocks_.contains(to); });
      for (const std::uint32_t to : b.next) {
        const std::uint32_t x = find(pc), y = find(to);
        parent[std::max(x, y)] = std::min(x, y);
      }
    }
    for (const auto &[pc, b] : blocks_) functions_[find(pc)].push_back(pc);
  }

  // --- Writing -----------------------------------------------------------------------------------------------------------

  std::string load_all() const {
    std::string s;
    for (unsigned n = 0; n < 16; ++n) if (general_[n]) s += r(n) + "=c->r[" + num(n) + "];";
    for (unsigned n = 0; n < 16; ++n) if (floats_[n]) s += f(n) + "=c->fr[" + num(n) + "];";
    return s + "t=c->sr&1u;";
  }
  std::string save_all() const {
    std::string s;
    for (unsigned n = 0; n < 16; ++n) if (general_[n]) s += "c->r[" + num(n) + "]=" + r(n) + ";";
    for (unsigned n = 0; n < 16; ++n) if (floats_[n]) s += "c->fr[" + num(n) + "]=" + f(n) + ";";
    return s + "c->sr=(c->sr&~1u)|t;";
  }
  std::string go(std::uint32_t to, std::uint32_t from) const {  // to another block
    if (!members_.contains(to)) return "{pc=" + hex(to) + ";goto out;}";
    char label[32];
    std::snprintf(label, sizeof label, "L%x", static_cast<unsigned>(to));
    if (to > from) return std::string("{goto ") + label + ";}";
    return "{if(c->left<0){pc=" + hex(to) + ";goto out;}goto " + label + ";}";
  }

  static std::string address(const Instruction &i, bool store) {
    const auto &b = i.base;
    const std::string base = r(store ? b.n : b.m);
    switch (b.mode) {
      case AddressMode::indexed: return base + "+r0";
      case AddressMode::displacement: return base + "+" + num(b.immediate);
      case AddressMode::gbr: return "c->gbr+" + num(b.immediate);
      default: return base;
    }
  }

  std::string shared(const Instruction &i) {
    const auto &b = i.base;
    const std::string n = r(b.n), m = r(b.m), imm = hex(b.immediate), bits = num(b.width * 8);
    const auto compare = [&](const std::string &what) { return "t=" + what + ";"; };
    static constexpr const char *kSpecial[] = {"sr", "gbr", "vbr", "mach", "macl", "pr"};
    switch (b.effect) {
      case Effect::nop: return "";
      case Effect::copy: return n + "=" + m + ";";
      case Effect::constant: return n + "=" + imm + ";";
      case Effect::literal: {
        const std::uint32_t from = literal_address(i);
        if (!inside(from, b.width) || addressed_.contains(from & ~3U)) return n + "=sh4_r" + bits + "(" + hex(from) + ");";
        constants_[from] = b.width;
        return n + "=" + hex(b.width == 4 ? word32(from) : static_cast<std::uint32_t>(static_cast<std::int16_t>(word16(from)))) + ";";
      }
      case Effect::mova: return "r0=" + hex(literal_address(i)) + ";";
      case Effect::load: {
        const std::string get = "sh4_r" + bits + "(" + address(i, false) + ")";
        if (b.mode == AddressMode::postincrement) return "{const uint32_t v=" + get + ";" + m + "+=" + num(b.width) + ";" + n + "=v;}";
        return n + "=" + get + ";";
      }
      case Effect::store:
        if (b.mode == AddressMode::predecrement) return "{const uint32_t a=" + n + "-" + num(b.width) + ";sh4_w" + bits + "(a," + m + ");" + n + "=a;}";
        return "sh4_w" + bits + "(" + address(i, true) + "," + m + ");";
      case Effect::extend: return n + "=(uint32_t)(int32_t)(int" + bits + "_t)" + m + ";";
      case Effect::extu_b: return n + "=" + m + "&255u;";
      case Effect::extu_w: return n + "=" + m + "&65535u;";
      case Effect::add: return n + "+=" + m + ";";
      case Effect::add_constant: return n + "+=" + imm + ";";
      case Effect::subtract: return n + "-=" + m + ";";
      case Effect::bit_and: return n + "&=" + m + ";";
      case Effect::bit_or: return n + "|=" + m + ";";
      case Effect::bit_xor: return n + "^=" + m + ";";
      case Effect::bit_not: return n + "=~" + m + ";";
      case Effect::and_imm: return "r0&=" + imm + ";";
      case Effect::or_imm: return "r0|=" + imm + ";";
      case Effect::xor_imm: return "r0^=" + imm + ";";
      case Effect::neg: return n + "=0u-" + m + ";";
      case Effect::negc: return "{const uint32_t a=0u-" + m + ",v=a-t;t=(a!=0u)|(a<v);" + n + "=v;}";
      case Effect::addc: return "{const uint32_t a=" + n + "+" + m + ",v=a+t;t=(a<" + n + ")|(v<a);" + n + "=v;}";
      case Effect::subc: return "{const uint32_t a=" + n + "-" + m + ",v=a-t;t=(a>" + n + ")|(v>a);" + n + "=v;}";
      case Effect::addv: return "{const uint32_t v=" + n + "+" + m + ";t=((v^" + n + ")&(v^" + m + "))>>31;" + n + "=v;}";
      case Effect::subv: return "{const uint32_t v=" + n + "-" + m + ";t=((" + n + "^" + m + ")&(v^" + n + "))>>31;" + n + "=v;}";
      case Effect::equal: return compare(n + "==" + m);
      case Effect::cmp_eq_imm: return compare("r0==" + imm);
      case Effect::cmp_hs: return compare(n + ">=" + m);
      case Effect::cmp_hi: return compare(n + ">" + m);
      case Effect::cmp_ge: return compare("(int32_t)" + n + ">=(int32_t)" + m);
      case Effect::cmp_gt: return compare("(int32_t)" + n + ">(int32_t)" + m);
      case Effect::cmp_pl: return compare("(int32_t)" + n + ">0");
      case Effect::cmp_pz: return compare("(int32_t)" + n + ">=0");
      case Effect::cmp_str: return compare("sh4_has_equal_byte(" + n + "," + m + ")");
      case Effect::tst: return compare("(" + n + "&" + m + ")==0u");
      case Effect::tst_imm: return compare("(r0&" + imm + ")==0u");
      case Effect::dt: return n + "-=1u;t=" + n + "==0u;";
      case Effect::movt: return n + "=t;";
      case Effect::sett: return "t=1u;";
      case Effect::clrt: return "t=0u;";
      case Effect::swap_b: return n + "=(" + m + "&0xffff0000u)|(" + m + "&255u)<<8|(" + m + ">>8&255u);";
      case Effect::swap_w: return n + "=" + m + "<<16|" + m + ">>16;";
      case Effect::xtrct: return n + "=" + m + "<<16|" + n + ">>16;";
      case Effect::rotl: return "t=" + n + ">>31;" + n + "=" + n + "<<1|t;";
      case Effect::rotr: return "t=" + n + "&1u;" + n + "=" + n + ">>1|t<<31;";
      case Effect::rotcl: return "{const uint32_t v=" + n + ">>31;" + n + "=" + n + "<<1|t;t=v;}";
      case Effect::rotcr: return "{const uint32_t v=" + n + "&1u;" + n + "=" + n + ">>1|t<<31;t=v;}";
      case Effect::shll: return "t=" + n + ">>31;" + n + "<<=1;";
      case Effect::shlr: return "t=" + n + "&1u;" + n + ">>=1;";
      case Effect::shar: return "t=" + n + "&1u;" + n + "=sh4_sar(" + n + ",1);";
      case Effect::shift_left: return n + "<<=" + num(b.immediate) + ";";
      case Effect::shift_right: return n + ">>=" + num(b.immediate) + ";";
      case Effect::clrmac: return "c->mach=c->macl=0;";
      case Effect::mul_l: return "c->macl=" + n + "*" + m + ";";
      case Effect::muls_w: return "c->macl=(uint32_t)((int32_t)(int16_t)" + n + "*(int16_t)" + m + ");";
      case Effect::mulu_w: return "c->macl=(" + n + "&65535u)*(" + m + "&65535u);";
      case Effect::dmuls_l: return "{const uint64_t v=(uint64_t)((int64_t)(int32_t)" + n + "*(int32_t)" + m + ");c->mach=(uint32_t)(v>>32);c->macl=(uint32_t)v;}";
      case Effect::dmulu_l: return "{const uint64_t v=(uint64_t)" + n + "*" + m + ";c->mach=(uint32_t)(v>>32);c->macl=(uint32_t)v;}";
      case Effect::accumulate:
        return "{const uint32_t a=sh4_r" + bits + "(" + n + ");" + n + "+=" + num(b.width) + ";const uint32_t b=sh4_r" + bits + "(" + m + ");" + m + "+=" + num(b.width) +
               ";sh4_mac_" + (b.width == 2 ? "w" : "l") + "(c,a,b);}";
      case Effect::div0u: return "c->sr&=~0x300u;t=0u;";
      case Effect::div0s: return "c->sr=(c->sr&~0x300u)|(" + n + ">>31)<<8|(" + m + ">>31)<<9;t=(" + n + "^" + m + ")>>31;";
      case Effect::div1: return "t=sh4_div1(&c->sr,&" + n + "," + m + ",t);";
      case Effect::byte_test: return "t=(sh4_r8(c->gbr+r0)&" + imm + ")==0u;";
      case Effect::byte_update: return "{const uint32_t a=c->gbr+r0;sh4_w8(a,(sh4_r8(a)&" + num(b.keep) + "u)^" + num(b.flip) + "u);}";
      case Effect::test_and_set: return "{const uint32_t v=sh4_r8(" + n + ");t=(v&255u)==0u;sh4_w8(" + n + ",v|128u);}";
      case Effect::read_special: {
        const std::string value = b.special == sh2::SpecialRegister::sr ? "((c->sr&~1u)|t)" : std::string("c->") + kSpecial[static_cast<unsigned>(b.special)];
        return b.mode == AddressMode::predecrement ? "{const uint32_t a=" + n + "-4u;sh4_w32(a," + value + ");" + n + "=a;}" : n + "=" + value + ";";
      }
      case Effect::write_special: {
        const bool memory = b.mode == AddressMode::postincrement;
        const std::string get = memory ? "sh4_r32(" + n + ")" : n, step = memory ? n + "+=4u;" : "";
        if (b.special == sh2::SpecialRegister::sr) return "{const uint32_t v=" + get + ";" + step + save_all() + "sh4_set_sr(c,v);" + load_all() + "}";
        return std::string("c->") + kSpecial[static_cast<unsigned>(b.special)] + "=" + get + ";" + step;
      }
      default: return "sh4_fail(SH4_ILLEGAL," + hex(i.pc) + ");";
    }
  }

  // `pr` and `sz` are FPSCR's, known for this body.
  std::string other(const Instruction &i, bool pr, bool &sz) {
    const std::string n = r(i.n), m = r(i.m), fn = f(i.n), fm = f(i.m), fn1 = f(i.n + 1), fm1 = f(i.m + 1);
    const std::string dn = "sh4_d(" + fn + "," + fn1 + ")", dm = "sh4_d(" + fm + "," + fm1 + ")";
    const auto put = [&](const std::string &value) { return "SH4_PUT_D(" + fn + "," + fn1 + "," + value + ");"; };
    const std::string illegal = "sh4_fail(SH4_ILLEGAL," + hex(i.pc) + ");";
    const auto arithmetic = [&](const char *op) {
      if (!pr) return fn + "=" + fn + op + fm + ";";
      return (i.n | i.m) & 1U ? illegal : put(dn + op + dm);
    };
    static constexpr const char *kControl[] = {"ssr", "spc", "sgr", "dbr", "", "fpul", "fpscr"};
    switch (i.op) {
      case Op::shad: return n + "=sh4_shad(" + n + "," + m + ");";
      case Op::shld: return n + "=sh4_shld(" + n + "," + m + ");";
      case Op::clrs: return "c->sr&=~2u;";
      case Op::sets: return "c->sr|=2u;";
      case Op::movca: return "sh4_w32(" + n + ",r0);";
      case Op::ocbi: case Op::ocbp: case Op::ocbwb: return "";  // memory is always what the cache would hold
      case Op::pref: return "if((" + n + ">>26)==56u)sh4_prefetch(" + n + ");";
      case Op::read_control: {
        const std::string value = i.reg == Control::bank ? "c->bank[" + num(i.m) + "]" : std::string("c->") + kControl[static_cast<unsigned>(i.reg)];
        return i.memory ? "{const uint32_t a=" + n + "-4u;sh4_w32(a," + value + ");" + n + "=a;}" : n + "=" + value + ";";
      }
      case Op::write_control: {
        const std::string get = i.memory ? "sh4_r32(" + n + ")" : n, step = i.memory ? n + "+=4u;" : "";
        if (i.reg == Control::fpscr) return "{const uint32_t v=" + get + ";" + step + save_all() + "sh4_set_fpscr(c,v);" + load_all() + "}";
        const std::string to = i.reg == Control::bank ? "c->bank[" + num(i.m) + "]" : std::string("c->") + kControl[static_cast<unsigned>(i.reg)];
        return to + "=" + get + ";" + step;
      }
      case Op::fadd: return arithmetic("+");
      case Op::fsub: return arithmetic("-");
      case Op::fmul: return arithmetic("*");
      case Op::fdiv: return arithmetic("/");
      case Op::fcmp_eq: return "t=" + (pr ? dn + "==" + dm : fn + "==" + fm) + ";";
      case Op::fcmp_gt: return "t=" + (pr ? dn + ">" + dm : fn + ">" + fm) + ";";
      case Op::fmac: return fn + "=sh4_fmac(f0," + fm + "," + fn + ");";
      case Op::fload: {
        const std::string a = i.mode == Address::indexed ? m + "+r0" : m, step = i.mode == Address::postincrement ? m + (sz ? "+=8u;" : "+=4u;") : "";
        if (!sz) return fn + "=sh4_f(sh4_r32(" + a + "));" + step;
        return "{const uint32_t a=" + a + ";" + pair(i.n, 0) + "=sh4_f(sh4_r32(a));" + pair(i.n, 1) + "=sh4_f(sh4_r32(a+4u));" + step + "}";
      }
      case Op::fstore: {
        const unsigned width = sz ? 8 : 4;
        const std::string a = i.mode == Address::indexed ? n + "+r0" : i.mode == Address::predecrement ? n + "-" + num(width) + "u" : n;
        const std::string step = i.mode == Address::predecrement ? n + "=a;" : "";
        if (!sz) return "{const uint32_t a=" + a + ";sh4_w32(a,sh4_u(" + fm + "));" + step + "}";
        return "{const uint32_t a=" + a + ";sh4_w32(a,sh4_u(" + pair(i.m, 0) + "));sh4_w32(a+4u,sh4_u(" + pair(i.m, 1) + "));" + step + "}";
      }
      case Op::fmove:
        if (!sz) return fn + "=" + fm + ";";
        return "{const float a=" + pair(i.m, 0) + ",b=" + pair(i.m, 1) + ";" + pair(i.n, 0) + "=a;" + pair(i.n, 1) + "=b;}";
      case Op::flds: return "c->fpul=sh4_u(" + fn + ");";
      case Op::fsts: return fn + "=sh4_f(c->fpul);";
      case Op::float_: return pr ? i.n & 1U ? illegal : put("(double)(int32_t)c->fpul") : fn + "=(float)(int32_t)c->fpul;";
      case Op::ftrc: return "c->fpul=sh4_to_int(" + (pr ? dn : fn) + ");";
      case Op::fneg: return fn + "=sh4_f(sh4_u(" + fn + ")^0x80000000u);";
      case Op::fabs_: return fn + "=sh4_f(sh4_u(" + fn + ")&0x7fffffffu);";
      case Op::fsqrt: return pr ? i.n & 1U ? illegal : put("sqrt(" + dn + ")") : fn + "=sqrtf(" + fn + ");";
      case Op::fsrra: return fn + "=(float)(1.0/sqrt((double)" + fn + "));";
      case Op::fldi0: return fn + "=0.0f;";
      case Op::fldi1: return fn + "=1.0f;";
      case Op::fcnvsd: return put("(double)sh4_f(c->fpul)");
      case Op::fcnvds: return "c->fpul=sh4_u((float)" + dn + ");";
      case Op::fsca: return "sh4_sincos(c->fpul,&" + fn + ",&" + fn1 + ");";
      case Op::fipr:
        return "{const float a[4]={" + f(i.n) + "," + f(i.n + 1) + "," + f(i.n + 2) + "," + f(i.n + 3) + "},b[4]={" + f(i.m) + "," + f(i.m + 1) + "," + f(i.m + 2) + "," + f(i.m + 3) +
               "};" + f(i.n + 3) + "=sh4_fipr(a,b);}";
      case Op::ftrv: {
        std::string s = "{const float a[4]={" + f(i.n) + "," + f(i.n + 1) + "," + f(i.n + 2) + "," + f(i.n + 3) + "};";
        for (unsigned k = 0; k < 4; ++k) {
          const std::string col = "{const float b[4]={c->xf[" + num(k) + "],c->xf[" + num(k + 4) + "],c->xf[" + num(k + 8) + "],c->xf[" + num(k + 12) + "]};";
          s += col + f(i.n + k) + "=sh4_fipr(a,b);}";
        }
        return s + "}";
      }
      case Op::frchg: {
        std::string s = "{float v;";
        for (unsigned k = 0; k < 16; ++k) s += "v=" + f(k) + ";" + f(k) + "=c->xf[" + num(k) + "];c->xf[" + num(k) + "]=v;";
        return s + "c->fpscr^=0x200000u;}";
      }
      case Op::fschg: sz = !sz; return "c->fpscr^=0x100000u;";
      default: return illegal;
    }
  }
  static std::string pair(unsigned n, unsigned half) { return n & 1U ? "c->xf[" + num((n & 14U) + half) + "]" : f((n & 14U) + half); }

  std::string plain(const Instruction &i, bool pr, bool &sz) { return i.op == Op::shared ? shared(i) : other(i, pr, sz); }

  // The registers an emitted text names, so that the function keeps exactly those in variables.
  static void note(const std::string &text, std::bitset<16> &general, std::bitset<16> &floats) {
    const auto word = [](char ch) { return ch == '_' || (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); };
    for (std::size_t at = 0; at + 1 < text.size(); ++at) {
      if ((text[at] != 'r' && text[at] != 'f') || (at && word(text[at - 1])) || (at > 1 && text[at - 2] == '-' && text[at - 1] == '>')) continue;
      std::size_t end = at + 1;
      unsigned n = 0;
      while (end < text.size() && text[end] >= '0' && text[end] <= '9') n = n * 10 + static_cast<unsigned>(text[end++] - '0');
      if (end == at + 1 || n > 15 || (end < text.size() && word(text[end]))) continue;
      (text[at] == 'r' ? general : floats)[n] = true;
    }
  }

  std::string body(const Block &b, bool pr, bool sz) {
    std::string s;
    const std::size_t count = b.body.size();
    for (std::size_t k = 0; k < count; ++k) {
      const Instruction &i = b.body[k];
      if (!i.legal()) return s + "sh4_fail(SH4_ILLEGAL," + hex(i.pc) + ");\n";
      if (i.flow() == Flow::next) {
        s += plain(i, pr, sz) + "\n";
        continue;
      }
      const auto &x = i.base;
      const std::uint32_t after = i.pc + (x.delayed ? 4 : 2);
      const auto slot = [&]() -> std::string {
        if (!x.delayed) return "";
        const Instruction &d = b.body[k + 1];
        if (!d.legal() || d.flow() != Flow::next || (d.op == Op::shared && (d.base.effect == Effect::literal || d.base.effect == Effect::mova))) return "sh4_fail(SH4_ILLEGAL," + hex(d.pc) + ");";
        return plain(d, pr, sz);
      };
      switch (x.flow) {
        case Flow::branch: return s + slot() + go(x.immediate, i.pc) + "\n";
        case Flow::conditional: {
          const std::string test = x.when_t ? "t" : "!t";
          if (!x.delayed) return s + "if(" + test + ")" + go(x.immediate, i.pc) + go(after, i.pc) + "\n";
          return s + "{const uint32_t taken=" + test + ";" + slot() + "if(taken)" + go(x.immediate, i.pc) + "}" + go(after, i.pc) + "\n";
        }
        case Flow::call: return s + "c->pr=" + hex(after) + ";" + slot() + "pc=" + hex(x.immediate) + ";goto out;\n";
        case Flow::indirect_call: case Flow::jump: {
          s += "{const uint32_t to=" + r(x.n) + (x.register_relative ? "+" + hex(i.pc + 4) : "") + ";";
          if (x.flow == Flow::indirect_call) s += "c->pr=" + hex(after) + ";";
          s += slot();
          if (x.flow == Flow::jump && !b.next.empty()) {
            s += "switch(to){";
            for (const std::uint32_t to : std::set<std::uint32_t>(b.next.begin(), b.next.end())) s += "case " + hex(to) + ":" + go(to, i.pc) + "break;";
            s += "default:break;}";
          }
          return s + "pc=to;goto out;}\n";
        }
        case Flow::ret:
          if (x.effect == Effect::exception_return) return s + "pc=c->spc;" + save_all() + "sh4_set_sr(c,c->ssr);" + load_all() + slot() + "goto out;\n";
          return s + "{const uint32_t to=c->pr;" + slot() + "pc=to;goto out;}\n";
        case Flow::trap: return s + save_all() + "c->pc=" + hex(after) + ";sh4_trap(c," + num(x.immediate) + ");return;\n";
        case Flow::sleep: return s + "c->sleeping=1;pc=" + hex(after) + ";goto out;\n";
        default: break;
      }
    }
    const Instruction &last = b.body.back();
    // Loading SR may let an interrupt in: leave, so that it is looked at.
    if (last.op == Op::shared && last.base.effect == Effect::write_special && last.base.special == sh2::SpecialRegister::sr) return s + "pc=" + hex(b.end) + ";goto out;\n";
    return s + go(b.end, last.pc) + "\n";
  }

  std::string function(std::uint32_t home, const std::vector<std::uint32_t> &blocks) {
    members_ = std::set<std::uint32_t>(blocks.begin(), blocks.end());
    std::string text;
    // Twice: saving and loading name every register the function uses, which the first pass finds.
    general_.reset(), floats_.reset();
    for (int pass = 0; pass < 2; ++pass) {
      text.clear();
      for (const std::uint32_t pc : blocks) {
        const Block &b = blocks_[pc];
        const bool by_pr = std::any_of(b.body.begin(), b.body.end(), [](const Instruction &i) { return i.uses_pr; });
        const bool by_sz = std::any_of(b.body.begin(), b.body.end(), [](const Instruction &i) { return i.uses_sz; });
        char label[32];
        std::snprintf(label, sizeof label, "L%x:", static_cast<unsigned>(pc));
        text += std::string(label) + "c->left-=" + num(static_cast<unsigned>(b.body.size())) + ";\n";
        if (!by_pr && !by_sz) {
          text += body(b, false, false);
          continue;
        }
        const std::uint32_t mask = (by_pr ? kPr : 0) | (by_sz ? kSz : 0);
        text += "switch(c->fpscr&" + hex(mask) + "){\n";
        for (const bool pr : {false, true}) {
          for (const bool sz : {false, true}) {
            if ((pr && !by_pr) || (sz && !by_sz)) continue;
            const std::uint32_t value = (pr ? kPr : 0) | (sz ? kSz : 0);
            text += (value == mask ? "default:\n" : "case " + hex(value) + ":\n") + body(b, pr, sz);  // the last one: every value of the mask has its case
          }
        }
        text += "}\n";
      }
      if (!pass) note(text, general_, floats_);
    }
    const bool leaves = text.find("goto out") != std::string::npos;  // not when every path stops
    char name[48];
    std::snprintf(name, sizeof name, "sh4_f_%08x", static_cast<unsigned>(home));
    std::string s = std::string("void ") + name + "(sh4_cpu *restrict c,unsigned at);\nvoid " + name + "(sh4_cpu *restrict c,unsigned at){\nuint32_t " + (leaves ? "pc," : "") + "t";
    for (unsigned n = 0; n < 16; ++n) if (general_[n]) s += "," + r(n);
    s += ";\n";
    std::string declared;
    for (unsigned n = 0; n < 16; ++n) if (floats_[n]) declared += (declared.empty() ? "float " : ",") + f(n);
    if (!declared.empty()) s += declared + ";\n";
    s += load_all() + "\nswitch(at){\n";
    for (std::size_t k = 0; k < blocks.size(); ++k) {
      std::snprintf(name, sizeof name, "case %zu:goto L%x;\n", k, static_cast<unsigned>(blocks[k]));
      s += name;
    }
    s += "default:return;}\n" + text;
    return s + (leaves ? "out:;" + save_all() + "c->pc=pc;\n}\n" : "(void)t;\n}\n");
  }

  void write() {
    const std::string head = "// Generated by segarecomp from an SH-4 image. Do not edit.\n#include \"segarecomp/codegen/c11/runtime/sh4_runtime.h\"\n";
    out_.files.assign(units_ + 1, head);
    std::string names, entries, table;
    unsigned index = 0;
    for (const auto &[home, blocks] : functions_) {
      // The least filled file next, for an even compile.
      auto file = std::min_element(out_.files.begin(), out_.files.end() - 1, [](const auto &a, const auto &b) { return a.size() < b.size(); });
      *file += function(home, blocks);
      char text[96];
      std::snprintf(text, sizeof text, "void sh4_f_%08x(sh4_cpu *restrict,unsigned);\n", static_cast<unsigned>(home));
      names += text;
      std::snprintf(text, sizeof text, "sh4_f_%08x,\n", static_cast<unsigned>(home));
      table += text;
      for (std::size_t k = 0; k < blocks.size(); ++k) {
        std::snprintf(text, sizeof text, "{0x%xu,%u,%zu},\n", static_cast<unsigned>(blocks[k]), index, k);
        entries += text;
        out_.instructions += blocks_[blocks[k]].body.size();
      }
      ++index;
      out_.blocks += blocks.size();
    }
    out_.functions = functions_.size();
    std::map<std::uint32_t, std::uint32_t> ranges;  // start to end
    for (const auto &[pc, b] : blocks_) ranges[pc] = std::max(ranges[pc], b.end);
    for (const auto &[pc, width] : constants_) ranges[pc] = std::max(ranges[pc], pc + width);
    std::string covered;
    std::uint32_t start = 0, end = 0;
    const auto flush = [&] { if (end > start) covered += "{" + hex(start) + "," + hex(end) + "},\n"; };
    for (const auto &[from, to] : ranges) {
      if (from > end) flush(), start = from, end = to;
      else end = std::max(end, to);
    }
    flush();
    std::string copies;
    for (const Copy &c : image_.copies) copies += "{" + hex(c.base) + "," + hex(c.source) + "," + hex(c.size) + "},\n";
    out_.files.back() += names + "static const sh4_function functions[]={\n" + table + "};\nstatic const sh4_entry entries[]={\n" + entries + "};\nstatic const sh4_range ranges[]={\n" + covered +
                         "};\nstatic const sh4_copy copies[]={\n" + copies + "{0,0,0}};\nconst sh4_program sh4_image={" + hex(image_.base) + "," + hex(size()) + ",\"" + image_.sha256 +
                         "\",functions,entries,sizeof entries/sizeof*entries,ranges,sizeof ranges/sizeof*ranges,copies,sizeof copies/sizeof*copies-1};\n";
  }

  Image image_;
  unsigned units_;
  Output out_;
  std::set<std::uint32_t> leaders_, seen_, members_, addressed_;
  std::vector<std::uint32_t> called_;
  std::map<std::uint32_t, std::vector<std::uint32_t>> tables_;
  std::map<std::uint32_t, Block> blocks_;
  std::map<std::uint32_t, std::vector<std::uint32_t>> functions_;
  std::map<std::uint32_t, unsigned> constants_;
  std::bitset<16> general_, floats_;
};

}  // namespace

Output emit(const Image &image, std::span<const std::uint32_t> roots, bool guess, unsigned units) { return Translator(image, units).run(roots, guess); }

}  // namespace segarecomp::sh4
