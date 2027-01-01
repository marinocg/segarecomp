#pragma once
// Finds the SH-2 code of a file without knowing anything about its title (ADR 0424).
// Every guess is a whole function: its flow is followed to the end, and one illegal word, one
// illegal delay slot, one step out of the file or one overlap of code and literals drops all of it.
// Nothing here admits code: the producer checks every root again and the generated bodies
// compare the live bytes.
#include "segarecomp/cpu/sh2/decode.hpp"
#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace segarecomp::saturn {
struct Discovery {
  std::vector<uint32_t>
      roots;               // file offsets, sorted; no root is reached from an earlier one's flow
  size_t functions = 0;    // that begin the way a compiler begins them
  size_t instructions = 0; // that the roots reach
  std::optional<uint32_t> base; // where the file's own pointers say it is loaded
  bool opens = false; // its first word begins a function that names Work RAM: a small module
};

// What runs from a place execution was seen to enter. It is code for certain, so a path that turns
// into something else only ends there: a routine may read what stands behind its call, and return
// behind that.
inline std::vector<uint32_t> runs_from(std::span<const uint8_t> b, uint32_t entry) {
  std::unordered_set<uint32_t> seen, slots;
  const auto at_word = [&](uint32_t at) {
    return sh2::decode(static_cast<uint16_t>(b[at] << 8 | b[at + 1]), at, at);
  };
  const auto inside = [&](uint64_t at) { return !(at & 1) && at + 2 <= b.size(); };
  std::vector<uint32_t> todo{entry};
  using F = sh2::Flow;
  while (!todo.empty()) {
    const uint32_t at = todo.back();
    todo.pop_back();
    if (!inside(at) || seen.count(at))
      continue;
    const auto i = at_word(at);
    if (i.effect == sh2::Effect::reject)
      continue;
    if (i.delayed) {
      if (!inside(uint64_t{at} + 2))
        continue;
      const auto slot = at_word(at + 2);
      if (slot.effect == sh2::Effect::reject || !slot.slot_legal)
        continue;
      slots.insert(at + 2);
    }
    seen.insert(at);
    if (i.flow == F::conditional || i.flow == F::call || i.flow == F::branch)
      if (!i.register_relative)
        todo.push_back(i.immediate);
    if (i.flow == F::next || i.flow == F::conditional || i.flow == F::call ||
        i.flow == F::indirect_call)
      todo.push_back(at + (i.delayed ? 4u : 2u));
  }
  seen.insert(slots.begin(), slots.end());
  std::vector<uint32_t> out(seen.begin(), seen.end());
  std::sort(out.begin(), out.end());
  return out;
}

class CodeFinder {
  std::span<const uint8_t> b;
  std::vector<uint8_t> state; // by halfword: 0 unknown, 1 code, 2 literal
  std::vector<uint8_t> flowed;
  std::vector<uint32_t> roots, pointers; // literals that look like addresses
  size_t functions = 0;
  std::optional<uint32_t> base;
  bool opens = false;

  uint16_t word(uint32_t at) const { return static_cast<uint16_t>(b[at] << 8 | b[at + 1]); }
  uint32_t wide(uint32_t at) const { return uint32_t{word(at)} << 16 | word(at + 2); }
  bool inside(uint64_t at) const { return !(at & 1) && at + 2 <= b.size(); }

  // Follows one guess to its end, or leaves everything as it was.
  bool follow(uint32_t root, size_t least) {
    if (!inside(root) || state[root / 2] == 2)
      return false;
    if (flowed[root / 2])
      return true;
    std::vector<uint32_t> todo{root}, touched, visited, found;
    bool joins = false; // reaches a function found before: a stub or another way in
    const auto undo = [&] {
      for (auto at : touched)
        state[at] = 0;
      for (auto at : visited)
        flowed[at] = 0;
      return false;
    };
    const auto mark = [&](uint32_t at, uint8_t as) {
      auto &s = state[at / 2];
      if (s && s != as)
        return false;
      if (!s)
        s = as, touched.push_back(at / 2);
      return true;
    };
    const auto take = [&](uint32_t at, bool slot) -> std::optional<sh2::Instruction> {
      if (!inside(at))
        return {};
      const auto i = sh2::decode(word(at), at, at);
      if (i.effect == sh2::Effect::reject || (slot && !i.slot_legal) || !mark(at, 1))
        return {};
      if (i.effect == sh2::Effect::literal) {
        const uint64_t from = ((at + 4u) & ~(i.width - 1u)) + i.immediate;
        if (from + i.width > b.size())
          return {};
        for (uint64_t k = from; k < from + i.width; k += 2)
          if (!mark(static_cast<uint32_t>(k), 2))
            return {};
        if (i.width == 4)
          found.push_back(wide(static_cast<uint32_t>(from)));
      }
      return i;
    };
    using F = sh2::Flow;
    while (!todo.empty()) {
      const uint32_t at = todo.back();
      todo.pop_back();
      if (!inside(at))
        return undo();
      if (flowed[at / 2]) {
        joins |= flowed[at / 2] == 1;
        continue;
      }
      const auto i = take(at, false);
      if (!i || (i->delayed && !take(at + 2, true)))
        return undo();
      flowed[at / 2] = 2; // of this guess
      visited.push_back(at / 2);
      if (i->flow == F::conditional || i->flow == F::call || i->flow == F::branch)
        if (!i->register_relative)
          todo.push_back(i->immediate);
      if (i->flow == F::next || i->flow == F::conditional || i->flow == F::call ||
          i->flow == F::indirect_call)
        todo.push_back(at + (i->delayed ? 4u : 2u));
    }
    if (visited.size() < least && !joins)
      return undo();
    for (auto at : visited)
      flowed[at] = 1;
    roots.push_back(root);
    pointers.insert(pointers.end(), found.begin(), found.end());
    return true;
  }

  bool saves(uint32_t at) const { // a compiler's first instruction: a register or PR on the stack
    return inside(at) && (word(at) == 0x4f22 || (word(at) & 0xff0f) == 0x2f06);
  }
  // Prologues whose function holds together.
  void prologues() {
    for (uint32_t at = 0; inside(at); at += 2)
      if (saves(at) && !(at >= 2 && saves(at - 2)) && !flowed[at / 2] && follow(at, 6))
        ++functions;
  }

  // Targets that code itself names: case tables, and calls relative to the program counter.
  bool named() {
    const size_t before = roots.size();
    for (uint32_t at = 0; inside(at); at += 2) {
      if (!flowed[at / 2])
        continue;
      const uint16_t w = word(at);
      if (w >> 12 == 0xd)
        relative(at, w);
      if ((w & 0xf0ff) == 0x402b || (w & 0xf0ff) == 0x0023)
        cases(at, w);
    }
    return roots.size() != before;
  }
  void relative(uint32_t at, uint16_t w) {
    const unsigned n = w >> 8 & 15;
    const uint32_t from = ((at + 4) & ~3u) + (w & 255u) * 4;
    if (uint64_t{from} + 4 > b.size())
      return;
    const uint32_t literal = wide(from);
    std::optional<uint32_t> mova;
    for (uint32_t k = at + 2; k < at + 16 && inside(k); k += 2) {
      const uint16_t y = word(k);
      std::optional<uint32_t> target;
      if (y >> 8 == 0xc7)
        mova = ((k + 4) & ~3u) + (y & 255u) * 4;
      else if (y == (0x0003 | n << 8) || y == (0x0023 | n << 8))
        target = k + 4 + literal;
      else if (mova && y == (0x300c | n << 8))
        target = *mova + literal;
      if (target) {
        follow(*target, 1);
        return;
      }
      if ((((y >> 12) == 0xd || (y >> 12) == 0xe || (y >> 12) == 9 || (y >> 12) == 6) &&
           (y >> 8 & 15) == n) ||
          y == 0x000b)
        return;
    }
  }
  // MOVA table,R0 / MOV.W or MOV.B @(R0,Rm),Rn / JMP or BRAF. The table ends at its first case.
  void cases(uint32_t at, uint16_t jump) {
    std::optional<uint32_t> table;
    unsigned width = 0;
    bool wide_entries = false;
    for (uint32_t k = at; k >= 2 && k + 20 > at;) {
      k -= 2;
      const uint16_t y = word(k);
      if (!width && (y & 0xf00f) == 0x000d)
        width = 2;
      if (!width && (y & 0xf00f) == 0x000c)
        width = 1;
      if (!width && (y & 0xf00f) == 0x000e)
        width = 4, wide_entries = true;
      if (y >> 8 == 0xc7) {
        table = ((k + 4) & ~3u) + (y & 255u) * 4;
        break;
      }
    }
    if (!table || !width)
      return;
    const uint32_t origin = (jump & 0xf0ff) == 0x0023 ? at + 4 : *table;
    uint64_t end = b.size();
    for (uint64_t k = *table; k + width <= end; k += width) {
      const auto here = static_cast<uint32_t>(k);
      if (state[here / 2] == 1)
        return;
      uint32_t target;
      if (wide_entries) {
        if (!base)
          return;
        target = wide(here) - *base;
      } else
        target = origin + (width == 2 ? static_cast<uint32_t>(static_cast<int16_t>(word(here)))
                                      : uint32_t{b[here]} * 2); // unsigned, in halfwords or bytes
      if (width == 1 && (!inside(target) || !follow(target, 1)))
        target = origin + b[here];
      if (!inside(target) || !follow(target, 1))
        return;
      if (target > *table)
        end = std::min<uint64_t>(end, target);
    }
  }

  // The load address most of the file's pointers agree on, if they do.
  void place() {
    std::vector<uint32_t> starts;
    for (uint32_t at = 0; inside(at); at += 2)
      if (saves(at) && !(at >= 2 && saves(at - 2)) && flowed[at / 2])
        starts.push_back(at);
    std::vector<uint32_t> named = pointers;
    for (uint32_t at = 0; uint64_t{at} + 4 <= b.size(); at += 4) // tables of functions
      if (!state[at / 2])
        named.push_back(wide(at));
    std::erase_if(named, [](uint32_t v) {
      const uint32_t p = v & 0x1fffffffu;
      return (v & 1) || !(p - 0x06000000u < 0x100000u || p - 0x00200000u < 0x100000u);
    });
    std::sort(named.begin(), named.end());
    named.erase(std::unique(named.begin(), named.end()), named.end());
    const auto thin = [](std::vector<uint32_t> &v, size_t most) {
      if (v.size() <= most)
        return;
      std::vector<uint32_t> kept;
      for (size_t k = 0; k < most; ++k)
        kept.push_back(v[k * v.size() / most]);
      v = std::move(kept);
    };
    thin(starts, 1500);
    thin(named, 6000);
    std::unordered_map<uint32_t, unsigned> votes;
    for (auto v : named)
      for (auto s : starts)
        if (v >= s && !((v - s) & 3))
          ++votes[v - s];
    unsigned best = 0, second = 0;
    uint32_t at = 0;
    for (auto [where, count] : votes)
      if (count > best || (count == best && where < at))
        second = best, best = count, at = where;
      else
        second = std::max(second, count);
    if (best >= 4 && best >= 2 * second)
      base = at;
  }

  // Pointers of the code, and tables of them, once the load address is known.
  bool pointed() {
    const size_t before = roots.size();
    for (size_t k = 0; k < pointers.size(); ++k) { // grows as functions are found
      const uint32_t v = (pointers[k] & 0xdfffffffu) - *base;
      if (inside(v) && !state[v / 2] && pointed_code(v))
        follow(v, 1);
    }
    std::unordered_set<uint32_t> known;
    const auto leads = [&](uint32_t at) {
      if (uint64_t{at} + 4 > b.size() || state[at / 2] == 1)
        return false;
      const uint32_t v = (wide(at) & 0xdfffffffu) - *base;
      return inside(v) && flowed[v / 2] != 0;
    };
    for (uint32_t at = 0; uint64_t{at} + 4 <= b.size(); at += 4) {
      if (state[at / 2] == 1)
        continue;
      const uint32_t v = (wide(at) & 0xdfffffffu) - *base;
      if (!inside(v) || state[v / 2] == 2 || flowed[v / 2])
        continue;
      bool near = saves(v);
      for (uint32_t k = 4; k <= 24 && !near; k += 4)
        near = (at >= k && leads(at - k)) || leads(at + k);
      if (near)
        follow(v, 2);
    }
    return roots.size() != before;
  }
  // A literal may name data. Code follows other code, or begins like a function.
  bool pointed_code(uint32_t v) const {
    if (saves(v))
      return true;
    for (uint32_t k = v; k >= 2 && k + 8 > v; k -= 2) {
      const auto before = state[(k - 2) / 2];
      if (before)
        return true;
      if (word(k - 2) != 0x0009 && word(k - 2) != 0)
        return false;
    }
    return v == 0;
  }

  // What stands between two functions and holds together as one: leaves without a prologue, and
  // parts that only a register leads to. Right behind code the shortest function counts; behind
  // literals nobody named, a longer one.
  void between() {
    // An empty function, or one that returns a small number.
    const auto stub = [&](uint32_t at) {
      return inside(at + 2) && word(at) == 0x000b &&
             (word(at + 2) == 0x0009 || word(at + 2) >> 8 == 0xe0);
    };
    for (uint32_t at = 2; inside(at); at += 2) {
      if (state[at / 2])
        continue;
      if (!state[at / 2 - 1]) { // or behind padding: a routine only another program names
        if (at >= 8 && !(at & 3) && word(at) &&
            !(word(at - 2) | word(at - 4) | word(at - 6) | word(at - 8)))
          follow(at, stub(at) ? 1 : 6);
        continue;
      }
      const bool behind_code = state[at / 2 - 1] == 1;
      uint32_t k = at;
      while (inside(k) && !state[k / 2] && (word(k) == 0x0009 || word(k) == 0))
        k += 2;
      if (!inside(k) || state[k / 2] || follow(k, behind_code || stub(k) ? 1 : 3))
        continue;
      for (k += 2; inside(k) && !state[k / 2] && k < at + 4096; k += 2)
        if (follow(k, stub(k) ? 1 : 6))
          break;
    }
  }

public:
  explicit CodeFinder(std::span<const uint8_t> bytes)
      : b(bytes), state(bytes.size() / 2 + 1), flowed(state.size()) {}

  Discovery find(std::span<const uint32_t> entries, std::optional<uint32_t> loaded = {}) {
    for (auto entry : entries)
      follow(entry, 1);
    prologues();
    base = loaded;
    // A module is entered where it begins. Without a compiler's prologue anywhere that is all there
    // is to go by, and it has to use the memory it is loaded to: data hardly ever does both.
    opens = follow(0, 3) && std::any_of(pointers.begin(), pointers.end(), [](uint32_t v) {
              const uint32_t p = v & 0xdfffffffu;
              return p - 0x06000000u < 0x100000u || p - 0x00200000u < 0x100000u;
            });
    if (!functions && entries.empty() && !opens)
      return {};
    for (int again = 1; again && again < 32; ++again) {
      if (!base)
        place();
      const bool more = named();
      if (!(base && pointed()) && !more)
        break;
    }
    for (int again = 0; again < 4; ++again) {
      const size_t before = roots.size();
      between();
      named();
      if (base)
        pointed();
      if (roots.size() == before)
        break;
    }
    return result();
  }

  bool is_code(uint32_t at) const { return inside(at) && state[at / 2] == 1; }
  // A place execution was seen to enter.
  Discovery entered(uint32_t at) {
    follow(at, 1);
    named();
    if (base)
      pointed();
    return result();
  }

  // The addresses this file's code takes from its literals.
  const std::vector<uint32_t> &named_addresses() const { return pointers; }

  // Functions of this file that others name by address. Without a load address there are none.
  Discovery called_from(std::span<const uint32_t> addresses) {
    if (base)
      for (auto address : addresses) {
        const uint32_t v = (address & 0xdfffffffu) - *base;
        if (inside(v) && !state[v / 2] && pointed_code(v))
          follow(v, 4);
      }
    if (base)
      pointed();
    named();
    return result();
  }

private:
  Discovery result() {
    Discovery out;
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    out.roots = roots;
    out.functions = functions;
    out.base = base;
    out.opens = opens;
    out.instructions = static_cast<size_t>(std::count(flowed.begin(), flowed.end(), 1));
    return out;
  }
};
} // namespace segarecomp::saturn
