#pragma once
#include "headless.h"
#include "segarecomp/codegen/c11/sh2.hpp"
#include "segarecomp/cpu/sh2/decode.hpp"
#include "segarecomp/sha256.hpp"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>

namespace segarecomp::saturn {
// Private reset-path producer. Only direct successors and delay slots
// become code. A dynamic target has to land on an independently known PC.
inline bool firmware_stage(const char *file, std::string_view digest, std::span<char *> roots,
                           ExecutableImageSet &set, std::string_view &disc, uint32_t entry) {
  ExecutableImage image;
  auto &b = image.bytes;
  b.resize(SAT_ROM_SIZE);
  std::ifstream input(file, std::ios::binary);
  if (!input.read(reinterpret_cast<char *>(b.data()), SAT_ROM_SIZE) || input.peek() != EOF ||
      input.bad() || sha256_hex(b) != digest)
    return false;
  auto read = [&](unsigned i) {
    return (uint32_t{b[i]} << 24) | (uint32_t{b[i + 1]} << 16) | (uint32_t{b[i + 2]} << 8) |
           b[i + 3];
  };
  constexpr uint32_t base = 0x20000000;
  for (unsigned i : {0u, 8u})
    if (read(i) - base >= SAT_ROM_SIZE || read(i) & 1 || read(i + 4) <= SAT_HIGH ||
        read(i + 4) > SAT_HIGH + SAT_SIZE || read(i + 4) & 3)
      return false;
  struct Window {
    uint32_t start, source, size;
  };
  std::vector<Window> windows{{0, 0, SAT_ROM_SIZE}, {base, 0, SAT_ROM_SIZE}};
  std::vector<uint32_t> todo{read(0), read(8)};
  if (entry)
    todo.push_back(entry);
  std::vector<bool> data(b.size() / 2), used(data.size());
  for (unsigned i = 0; i < 8; i++)
    data[i] = true;
  // Extra roots require independent evidence. A copy declaration only
  // projects bytes, without making the whole destination executable.

  std::vector<Window> calls, tables;
  for (std::string_view root : roots) {
    if (root.starts_with("disc@")) {
      root.remove_prefix(5);
      if (!disc.empty() || root.size() != 64 ||
          root.find_first_not_of("0123456789abcdef") != std::string_view::npos)
        return false;
      disc = root;
      continue;
    }
    auto number = [&](uint32_t &value, char delimiter) {
      auto end = root.data() + root.size();
      auto result = std::from_chars(root.data(), end, value, 16);
      if (result.ec != std::errc{})
        return false;
      if (!delimiter)
        return result.ptr == end;
      if (result.ptr == end || *result.ptr != delimiter)
        return false;
      root = std::string_view(result.ptr + 1, end);
      return true;
    };
    Window w{};
    if (root.starts_with("calls@")) {
      root.remove_prefix(6);
      if (!number(w.start, '+') || !number(w.size, 0) || !w.size || ((w.start | w.size) & 1) ||
          w.size > SAT_SIZE || w.start >= 0x40000000u)
        return false;
      calls.push_back(w);
      continue;
    }
    // Explicit absolute pointer tables only. Reserve every table word as
    // data before traversing any roots, including the ROM alias.
    if (root.starts_with("table@")) {
      root.remove_prefix(6);
      if (!number(w.start, '+') || !number(w.size, 0) || !w.size || w.size > SAT_SIZE ||
          ((w.start | w.size) & 3))
        return false;
      tables.push_back(w);
      continue;
    }
    if (root.find('@') == std::string_view::npos) {
      if (!number(w.start, 0))
        return false;
      todo.push_back(w.start);
      continue;
    }
    if (root.starts_with("ram@")) {
      root.remove_prefix(4);
      if (!number(w.start, '+') || root.size() <= 65 || root[64] != '=')
        return false;
      std::ifstream ram(std::string(root.substr(65)), std::ios::binary | std::ios::ate);
      auto length = ram.tellg();
      if (length <= 0 || length > SAT_SIZE)
        return false;
      w.size = static_cast<uint32_t>(length);
      if (b.size() + w.size > SAT_ROM_SIZE + 2 * SAT_SIZE)
        return false;
      w.source = static_cast<uint32_t>(b.size());
      b.resize(b.size() + w.size);
      ram.seekg(0);
      if (!ram.read(reinterpret_cast<char *>(b.data() + w.source), w.size) || ram.peek() != EOF ||
          ram.bad() ||
          sha256_hex(std::span<const uint8_t>(b).subspan(w.source, w.size)) != root.substr(0, 64))
        return false;
      data.resize(b.size() / 2);
      used.resize(data.size());
    } else if (!number(w.start, '@') || !number(w.source, '+') || !number(w.size, 0) || !w.size ||
               w.size > SAT_ROM_SIZE || w.source > SAT_ROM_SIZE - w.size)
      return false;
    if (((w.start | w.source | w.size) & 3) ||
        ((w.start & 0x1fffffffu) - SAT_HIGH > SAT_SIZE - w.size &&
         (w.start & 0x1fffffffu) - SAT_LOW > SAT_SIZE - w.size) ||
        w.start >= 0x40000000u)
      return false;
    for (auto prev : windows)
      if (w.start < prev.start + prev.size && prev.start < w.start + w.size)
        return false;
    windows.push_back(w);
    w.start ^= base;
    windows.push_back(w);
  }

  // Resolve tables after all projections so argument order cannot change
  // admission. Mark the backing offsets, including every mirrored address.
  for (const auto &table : tables) {
    auto mapping = std::find_if(windows.begin(), windows.end(), [&](Window w) {
      return table.size <= w.size && table.start - w.start <= w.size - table.size;
    });
    if (mapping == windows.end())
      return false;
    unsigned start = mapping->source + (table.start - mapping->start);
    for (unsigned at = start; at < start + table.size; at += 4) {
      if (data[at / 2] || data[at / 2 + 1])
        return false;
      data[at / 2] = data[at / 2 + 1] = true;
      todo.push_back(read(at));
    }
  }
  for (const auto &range : calls) {
    if (std::none_of(windows.begin(), windows.end(), [&](Window w) {
          return range.size <= w.size && range.start - w.start <= w.size - range.size;
        }))
      return false;
  }
  std::map<uint32_t, uint32_t> code;
  std::set<uint32_t> seen;
  auto admit = [&](uint32_t pc, bool slot) -> std::optional<sh2::Instruction> {
    auto window = std::find_if(windows.begin(), windows.end(),
                               [pc](Window w) { return pc - w.start < w.size; });
    if (window == windows.end() || (pc & 1))
      return {};
    unsigned offset = window->source + (pc - window->start);
    auto word = static_cast<uint16_t>((b[offset] << 8) | b[offset + 1]);
    auto i = sh2::decode(word, pc, offset);
    if (data[offset / 2] || i.effect == sh2::Effect::reject || (slot && !i.slot_legal))
      return {};
    used[offset / 2] = true;
    code.emplace(pc, offset);
    if (i.effect == sh2::Effect::literal) {
      unsigned start = ((offset + 4) & ~(i.width - 1)) + i.immediate;
      if (start + i.width > window->source + window->size)
        return {};
      for (unsigned j = start; j < start + i.width; j += 2) {
        if (used[j / 2])
          return {};
        data[j / 2] = true;
      }
    }
    return i;
  };
  using F = sh2::Flow;
  while (!todo.empty()) {
    uint32_t pc = todo.back();
    todo.pop_back();
    if (!seen.insert(pc).second)
      continue;
    auto i = admit(pc, false);
    if (!i || (i->delayed && !admit(pc + 2, true)))
      return false;
    // A reachable PC-relative load can supply a jump or call target.
    // Follow only a fallthrough chain of known register-preserving
    // instructions. The reviewed range bounds destinations, never roots.
    if (!calls.empty() && i->form == "mov.l.pc") {
      uint32_t literal = read(((i->offset + 4) & ~3u) + i->immediate);
      for (unsigned ahead = 2; ahead <= 24; ahead += 2) {
        unsigned off = i->offset + ahead;
        if (off + 2 > b.size() || std::none_of(windows.begin(), windows.end(), [&](Window w) {
              return pc - w.start < w.size && pc + ahead - w.start < w.size;
            }))
          break;
        auto next =
            sh2::decode(static_cast<uint16_t>((b[off] << 8) | b[off + 1]), pc + ahead, off);
        if (next.form == "jsr" || next.form == "jmp" || next.register_relative) {
          // BRAF and BSRF add the register to the branch PC plus four.
          uint32_t dest = next.register_relative ? pc + ahead + 4u + literal : literal;
          if (next.n == i->n && std::any_of(calls.begin(), calls.end(), [dest](Window w) {
                return dest - w.start < w.size;
              }))
            todo.push_back(dest);
          break;
        }
        using E = sh2::Effect;
        if (next.effect == E::nop || next.effect == E::equal || next.flow == F::conditional ||
            (next.effect == E::store && next.mode != sh2::AddressMode::predecrement))
          continue;
        if (next.n == i->n || (next.effect != E::copy && next.effect != E::constant &&
                               next.effect != E::literal && next.effect != E::add_constant))
          break;
      }
    }
    if (i->flow == F::conditional || i->flow == F::call || i->flow == F::branch)
      todo.push_back(i->immediate);
    if (i->flow == F::next || i->flow == F::conditional || i->flow == F::call ||
        i->flow == F::indirect_call)
      todo.push_back(pc + (i->delayed ? 4u : 2u));
  }
  for (auto [pc, offset] : code) {
    if (!image.mappings.empty()) {
      auto &last = image.mappings.back();
      if (last.execution_base == pc - offset && last.first_offset + last.length == offset) {
        last.length += 2;
        continue;
      }
    }
    image.mappings.push_back({pc - offset, offset, 2});
  }
  image.id.value = static_cast<uint32_t>(set.images.size()) + 1;
  image.provenance.producer = "saturn.reset";
  image.provenance.evidence = {{"sha256", std::string(digest)}};
  image.verification = ImageVerification::byte_identity;
  set.images.push_back(std::move(image));
  return true;
}

// Stage boundaries split independent address spaces. The ROM and disc
// identities are shared. Each stage must redeclare the RAM it can execute.
inline bool firmware(const char *file, std::string_view digest, std::span<char *> roots,
                     std::ostream &out) {
  ExecutableImageSet set;
  set.cpu = CpuVariant::sh2;
  set.platform_selector = true;
  std::string_view disc;
  std::vector<uint32_t> entries{0};
  size_t start = 0;
  for (size_t i = 0; i <= roots.size(); ++i) {
    if (i < roots.size() && !std::string_view(roots[i]).starts_with("stage@"))
      continue;
    if (!firmware_stage(file, digest, roots.subspan(start, i - start), set, disc, entries.back()))
      return false;
    if (i == roots.size())
      break;
    std::string_view arg(roots[i]);
    uint32_t pc = 0;
    auto end = arg.data() + arg.size();
    auto parsed = std::from_chars(arg.data() + 6, end, pc, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != end || entries.size() >= 8 ||
        pc >= 0x40000000u || (pc & 1u) ||
        ((pc & 0x1fffffffu) - SAT_HIGH >= SAT_SIZE && (pc & 0x1fffffffu) - SAT_LOW >= SAT_SIZE))
      return false;
    entries.push_back(pc);
    start = i + 1;
  }
  std::ostringstream text;
  auto result = sh2::emit(text, set);
  if (!result.error.empty() || !result.entries || result.entries != result.candidates)
    return false;
  out << "const unsigned sat_stage_entries[] = {";
  entries[0] = static_cast<uint32_t>(entries.size());
  for (auto pc : entries)
    out << pc << "u,";
  out << "};\n";
  out << "const char sat_disc_digest[] = \"" << disc << "\";\n";
  out << "const char sat_firmware_digest[] = \"" << digest << "\";\n" << text.str();
  return out.good();
}
} // namespace segarecomp::saturn
