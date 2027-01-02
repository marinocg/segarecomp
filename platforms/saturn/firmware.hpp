#pragma once
#include "found.hpp"
#include "headless.h"
#include "map_files.hpp"
#include "segarecomp/codegen/c11/sh2.hpp"
#include "segarecomp/codegen/c11/translation_units.hpp"
#include "segarecomp/cpu/sh2/decode.hpp"
#include "segarecomp/recomp_map.hpp"
#include "segarecomp/sha256.hpp"
#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>

namespace segarecomp::saturn {
struct FirmwareWindow {
  uint32_t start, source, size;
};
// One executable RAM declaration of a stage. Without bytes it projects the
// firmware image from offset `source`; otherwise it carries its own bytes.
struct FirmwareImage {
  uint32_t start, source, size;
  std::vector<uint8_t> bytes;
};
// A stage as both the claim arguments and a recompilation map describe it.
struct FirmwareStage {
  std::vector<FirmwareImage> images;
  std::vector<uint32_t> roots;
  std::vector<FirmwareWindow> calls, tables;
  bool entry_pending = false; // the entry lies in a derived image not supplied yet
};

inline std::optional<std::vector<uint8_t>> firmware_rom(const char *file, std::string_view digest) {
  std::vector<uint8_t> b(SAT_ROM_SIZE);
  std::ifstream input(file, std::ios::binary);
  if (!input.read(reinterpret_cast<char *>(b.data()), SAT_ROM_SIZE) || input.peek() != EOF ||
      input.bad() || sha256_hex(b) != digest)
    return {};
  return b;
}

// Parses one stage of claim arguments. The disc identity is shared by every
// stage and may be declared once.
inline bool firmware_claims(std::span<char *> roots, std::string_view &disc, FirmwareStage &stage) {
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
    FirmwareWindow w{};
    if (root.starts_with("calls@") || root.starts_with("table@")) {
      bool table = root[0] == 't';
      root.remove_prefix(6);
      if (!number(w.start, '+') || !number(w.size, 0))
        return false;
      (table ? stage.tables : stage.calls).push_back(w);
      continue;
    }
    if (root.find('@') == std::string_view::npos) {
      if (!number(w.start, 0))
        return false;
      stage.roots.push_back(w.start);
      continue;
    }
    FirmwareImage image{};
    if (root.starts_with("ram@")) {
      root.remove_prefix(4);
      if (!number(image.start, '+') || root.size() <= 65 || root[64] != '=')
        return false;
      std::ifstream ram(std::string(root.substr(65)), std::ios::binary | std::ios::ate);
      auto length = ram.tellg();
      if (length <= 0 || length > SAT_SIZE)
        return false;
      image.bytes.resize(static_cast<size_t>(length));
      ram.seekg(0);
      if (!ram.read(reinterpret_cast<char *>(image.bytes.data()), length) || ram.peek() != EOF ||
          ram.bad() || sha256_hex(image.bytes) != root.substr(0, 64))
        return false;
      image.size = static_cast<uint32_t>(length);
    } else if (!number(image.start, '@') || !number(image.source, '+') || !number(image.size, 0))
      return false;
    stage.images.push_back(std::move(image));
  }
  return true;
}

// Private reset-path producer. Only direct successors and delay slots
// become code. A dynamic target has to land on an independently known PC.
inline bool firmware_stage(const std::vector<uint8_t> &rom, std::string_view digest,
                           const FirmwareStage &stage, ExecutableImageSet &set, uint32_t entry,
                           std::ostream *why = nullptr) {
  ExecutableImage image;
  auto &b = image.bytes;
  b = rom;
  auto read = [&](unsigned i) {
    return (uint32_t{b[i]} << 24) | (uint32_t{b[i + 1]} << 16) | (uint32_t{b[i + 2]} << 8) |
           b[i + 3];
  };
  constexpr uint32_t base = 0x20000000;
  for (unsigned i : {0u, 8u})
    if (read(i) - base >= SAT_ROM_SIZE || read(i) & 1 || read(i + 4) <= SAT_HIGH ||
        read(i + 4) > SAT_HIGH + SAT_SIZE || read(i + 4) & 3)
      return false;
  using Window = FirmwareWindow;
  std::vector<Window> windows{{0, 0, SAT_ROM_SIZE}, {base, 0, SAT_ROM_SIZE}};
  // Each pending PC keeps the declared root it was reached from, so a
  // refusal can name the declaration to drop.
  std::vector<std::pair<uint32_t, uint32_t>> todo{{read(0), read(0)}, {read(8), read(8)}};
  if (entry && !stage.entry_pending)
    todo.push_back({entry, entry});
  std::vector<bool> data(b.size() / 2), used(data.size());
  for (unsigned i = 0; i < 8; i++)
    data[i] = true;
  auto refuse = [why](const char *what, uint32_t at) {
    if (why)
      *why << std::hex << what << " at 0x" << at << " refused\n" << std::dec;
    return false;
  };
  // Extra roots require independent evidence. A copy declaration only
  // projects bytes, without making the whole destination executable.
  for (auto w : stage.calls)
    if (!w.size || ((w.start | w.size) & 1) || w.size > SAT_SIZE || w.start >= 0x40000000u)
      return refuse("calls range", w.start);
  for (auto w : stage.tables)
    if (!w.size || w.size > SAT_SIZE || ((w.start | w.size) & 3))
      return refuse("table", w.start);
  for (auto root : stage.roots)
    todo.push_back({root, root});
  for (const auto &declared : stage.images) {
    Window w{declared.start, declared.source, declared.size};
    if (!declared.bytes.empty()) {
      if (w.size != declared.bytes.size() || w.size > SAT_SIZE ||
          b.size() + w.size > SAT_ROM_SIZE + 2 * SAT_SIZE)
        return refuse("image", w.start);
      w.source = static_cast<uint32_t>(b.size());
      b.insert(b.end(), declared.bytes.begin(), declared.bytes.end());
      data.resize(b.size() / 2);
      used.resize(data.size());
    } else if (!w.size || w.size > SAT_ROM_SIZE || w.source > SAT_ROM_SIZE - w.size)
      return refuse("firmware projection", w.start);
    if (((w.start | w.source | w.size) & 3) ||
        ((w.start & 0x1fffffffu) - SAT_HIGH > SAT_SIZE - w.size &&
         (w.start & 0x1fffffffu) - SAT_LOW > SAT_SIZE - w.size) ||
        w.start >= 0x40000000u)
      return refuse("misaligned or unmapped image", w.start);
    for (auto prev : windows)
      if (w.start < prev.start + prev.size && prev.start < w.start + w.size)
        return refuse("overlapping image", w.start);
    windows.push_back(w);
    w.start ^= base;
    windows.push_back(w);
  }
  const auto &calls = stage.calls;

  // Resolve tables after all projections so argument order cannot change
  // admission. Mark the backing offsets, including every mirrored address.
  for (const auto &table : stage.tables) {
    auto mapping = std::find_if(windows.begin(), windows.end(), [&](Window w) {
      return table.size <= w.size && table.start - w.start <= w.size - table.size;
    });
    if (mapping == windows.end())
      return refuse("table outside one image", table.start);
    unsigned start = mapping->source + (table.start - mapping->start);
    for (unsigned at = start; at < start + table.size; at += 4) {
      if (data[at / 2] || data[at / 2 + 1])
        return refuse("overlapping table", table.start);
      data[at / 2] = data[at / 2 + 1] = true;
      todo.push_back({read(at), read(at)});
    }
  }
  for (const auto &range : calls) {
    if (std::none_of(windows.begin(), windows.end(), [&](Window w) {
          return range.size <= w.size && range.start - w.start <= w.size - range.size;
        }))
      return refuse("calls range outside one image", range.start);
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
    auto [pc, origin] = todo.back();
    todo.pop_back();
    if (!seen.insert(pc).second)
      continue;
    auto i = admit(pc, false);
    if (!i || (i->delayed && !admit(pc + 2, true))) {
      if (why)
        *why << std::hex << "pc 0x" << pc << " from root 0x" << origin << " not admitted\n"
             << std::dec;
      return false;
    }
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
        auto next = sh2::decode(static_cast<uint16_t>((b[off] << 8) | b[off + 1]), pc + ahead, off);
        if (next.form == "jsr" || next.form == "jmp" || next.register_relative) {
          // BRAF and BSRF add the register to the branch PC plus four.
          uint32_t dest = next.register_relative ? pc + ahead + 4u + literal : literal;
          if (next.n == i->n && std::any_of(calls.begin(), calls.end(),
                                            [dest](Window w) { return dest - w.start < w.size; }))
            todo.push_back({dest, origin});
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
      todo.push_back({i->immediate, origin});
    if (i->flow == F::next || i->flow == F::conditional || i->flow == F::call ||
        i->flow == F::indirect_call)
      todo.push_back({pc + (i->delayed ? 4u : 2u), origin});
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

// Admits the code of a position-independent source from its root offsets
// (ADR 0385). Flow is followed in source-offset space: fall-through, delay
// slots and PC-relative branches; a register or literal-loaded target needs
// its own root. A word the title rewrites is code in each value it takes. PC-relative
// literals are data, assuming a word-aligned base
// (the binder binds only such bases). Data of the source is never admitted.
inline bool firmware_dynamic(std::span<const uint8_t> b, std::span<const uint32_t> roots,
                             std::span<const recomp_map::OperandVariant> variants,
                             std::vector<uint32_t> &offsets, std::ostream *why) {
  std::vector<uint8_t> state(b.size() / 2);  // 1 code, 2 data
  std::vector<uint32_t> owner(state.size()); // root whose flow set the state
  std::vector<std::pair<uint32_t, uint32_t>> todo;
  for (auto root : roots)
    todo.push_back({root, root});
  // A code/data conflict also names the other root, so a producer can tell
  // which of two proposals to drop.
  std::optional<uint32_t> other;
  const char *role = "";
  auto refuse = [&](uint32_t offset, uint32_t origin) {
    if (why) {
      *why << std::hex << "offset 0x" << offset << " from root 0x" << origin << " not admitted";
      if (other)
        *why << " (conflicts with " << role << " of root 0x" << *other << ")";
      *why << "\n" << std::dec;
    }
    return false;
  };
  uint32_t origin = 0;
  auto placed = [&](uint32_t offset) {
    return uint64_t{offset} + 2 > b.size()
               ? uint16_t{0}
               : static_cast<uint16_t>((b[offset] << 8) | b[offset + 1]);
  };
  auto admit = [&](uint32_t offset, uint16_t word, bool slot) -> std::optional<sh2::Instruction> {
    if ((offset & 1u) || uint64_t{offset} + 2 > b.size())
      return {};
    if (state[offset / 2] == 2) {
      other = owner[offset / 2];
      role = "data";
      return {};
    }
    auto i = sh2::decode(word, offset, offset);
    // Flow may reach a word that is no SH-2 instruction, on a path a title never takes (one
    // measured library holds an SH-3 shift). It is compiled as what it is: an illegal
    // instruction exception. A root or a delay slot must be an instruction.
    if ((i.effect == sh2::Effect::reject && (slot || offset == origin)) || (slot && !i.slot_legal))
      return {};
    state[offset / 2] = 1;
    owner[offset / 2] = origin;
    if (i.effect == sh2::Effect::literal) {
      uint64_t start = ((offset + 4u) & ~(i.width - 1u)) + i.immediate;
      if (start + i.width > b.size())
        return {};
      for (uint64_t j = start; j < start + i.width; j += 2) {
        if (state[j / 2] == 1) {
          other = owner[j / 2];
          role = "code";
          return {};
        }
        state[j / 2] = 2;
        owner[j / 2] = origin;
      }
    }
    return i;
  };
  std::vector<bool> seen(state.size());
  using F = sh2::Flow;
  auto leave = [&](uint32_t offset, const sh2::Instruction &i) {
    if (i.flow == F::conditional || i.flow == F::call || i.flow == F::branch)
      todo.push_back({i.immediate, origin});
    if (i.flow == F::next || i.flow == F::conditional || i.flow == F::call ||
        i.flow == F::indirect_call)
      todo.push_back({offset + (i.delayed ? 4u : 2u), origin});
  };
  while (!todo.empty()) {
    auto [offset, from] = todo.back();
    todo.pop_back();
    origin = from;
    // Flow leaving the source continues in whichever image owns the target
    // at run time; only the source's own code is admitted here.
    if (uint64_t{offset} + 2 > b.size())
      continue;
    if (seen[offset / 2])
      continue;
    auto i = admit(offset, placed(offset), false);
    if (i && i->delayed && uint64_t{offset} + 4 > b.size()) {
      state[offset / 2] = 0; // the slot lies beyond the source: not compiled here
      continue;
    }
    if (!i || (i->delayed && !admit(offset + 2, placed(offset + 2), true)))
      return refuse(offset, origin);
    seen[offset / 2] = true;
    for (const auto &v : variants)
      for (size_t k = 0; v.address == offset && k < v.values.size(); ++k) {
        const auto other_form = admit(offset, static_cast<uint16_t>(v.values[k]), false);
        if (!other_form || other_form->effect == sh2::Effect::reject ||
            (other_form->delayed && !admit(offset + 2, placed(offset + 2), true)))
          return refuse(offset, origin);
        leave(offset, *other_form);
      }
    if (i->effect != sh2::Effect::reject)
      leave(offset, *i);
  }
  for (const auto &v : variants)
    if (state[v.address / 2] != 1)
      return refuse(v.address, v.address);
  for (uint32_t k = 0; k < state.size(); ++k)
    if (state[k] == 1)
      offsets.push_back(2 * k);
  return true;
}

// Every offset that could be an instruction (ADR 0424): a legal word from which straight flow
// reaches a transfer without meeting an illegal one. `offsets` holds the found code and gains
// the rest; data that reads as code costs size, never correctness.
inline void broaden(std::span<const uint8_t> b, std::vector<uint32_t> &offsets) {
  std::vector<bool> code(b.size() / 2);
  for (auto at : offsets)
    code[at / 2] = true;
  bool holds = false;
  std::optional<sh2::Instruction> slot; // the word behind this one
  for (size_t k = b.size() / 2; k-- > 0;) {
    const auto at = static_cast<uint32_t>(2 * k);
    const auto i = sh2::decode(static_cast<uint16_t>(b[at] << 8 | b[at + 1]), at, at);
    using F = sh2::Flow;
    // A called routine may read what stands behind the call, so data can follow one.
    const bool ends = i.flow == F::branch || i.flow == F::jump || i.flow == F::ret ||
                      i.flow == F::indirect_call || i.effect == sh2::Effect::exception_return;
    holds = i.effect != sh2::Effect::reject && (ends || holds);
    if (i.delayed && !(slot && slot->effect != sh2::Effect::reject && slot->slot_legal))
      holds = false;
    if (holds)
      code[k] = true;
    if (holds && i.delayed)
      code[k + 1] = true;
    slot = i;
  }
  offsets.clear();
  for (size_t k = 0; k < code.size(); ++k)
    if (code[k])
      offsets.push_back(static_cast<uint32_t>(2 * k));
}

// What of a position-independent source is compiled: what its roots reach, or also whatever else
// could be code. A disc's boot program is small enough to be compiled whole in every mode.
enum class Breadth { roots, boot, everything };

inline bool firmware_entry(uint32_t pc) {
  return pc < 0x40000000u && !(pc & 1u) &&
         ((pc & 0x1fffffffu) - SAT_HIGH < SAT_SIZE || (pc & 0x1fffffffu) - SAT_LOW < SAT_SIZE);
}

// Emits the staged program. Every stage after the first starts at its entry.
inline bool firmware_emit(const std::vector<uint8_t> &rom, std::string_view digest,
                          std::span<const FirmwareStage> stages, std::span<const uint32_t> starts,
                          std::string_view disc, std::ostream &out, std::ostream *why = nullptr,
                          std::span<const std::vector<uint8_t>> dynamic_sources = {},
                          std::span<const recomp_map::Code> dynamic_code = {},
                          const recomp_map::Map *map = nullptr,
                          std::span<const recomp_map::ResolvedDerivation> derived = {},
                          std::span<const std::optional<uint64_t>> dynamic_track = {},
                          Breadth breadth = Breadth::roots,
                          std::span<const std::vector<uint32_t>> entered = {}) {
  ExecutableImageSet set;
  set.cpu = CpuVariant::sh2;
  set.platform_selector = true;
  if (stages.empty() || stages.size() > 8 || starts.size() != stages.size())
    return false;
  for (size_t i = 0; i < stages.size(); ++i)
    if ((i && !firmware_entry(starts[i])) ||
        !firmware_stage(rom, digest, stages[i], set, starts[i], why)) {
      if (why)
        *why << "stage " << i << " refused\n";
      return false;
    }
  std::vector<sh2::DynamicImage> dynamic;
  std::vector<bool> booting; // which code entries are the boot program
  for (const auto &code : dynamic_code)
    booting.push_back(map &&
                      std::any_of(map->sources.begin(), map->sources.end(), [&](const auto &s) {
                        return s.id == code.source && s.kind == recomp_map::SourceKind::system_area;
                      }));
  std::vector<std::optional<uint64_t>> in_track;
  for (size_t k = 0; k < dynamic_sources.size(); ++k) {
    if (dynamic_sources[k].empty())
      continue; // a derived source not supplied yet
    sh2::DynamicImage image;
    image.id = static_cast<uint32_t>(set.images.size() + 1 + dynamic.size());
    image.bytes = dynamic_sources[k];
    const auto &declared = dynamic_code[k];
    if (!(declared.roots.empty() && k < entered.size() && !entered[k].empty()) &&
        !firmware_dynamic(image.bytes, declared.roots, declared.variants, image.offsets, why)) {
      if (why)
        *why << "code entry " << k << " refused\n";
      return false;
    }
    if (k < entered.size() && !entered[k].empty()) {
      for (auto at : entered[k]) {
        const auto more = runs_from(image.bytes, at);
        image.offsets.insert(image.offsets.end(), more.begin(), more.end());
      }
      std::sort(image.offsets.begin(), image.offsets.end());
      image.offsets.erase(std::unique(image.offsets.begin(), image.offsets.end()),
                          image.offsets.end());
    }
    if (breadth == Breadth::everything || (breadth == Breadth::boot && booting[k])) {
      image.found = image.offsets;
      broaden(image.bytes, image.offsets);
    }
    for (const auto &v : declared.variants)
      for (auto value : v.values)
        image.variants.push_back({v.address, static_cast<uint16_t>(value)});
    for (const auto &w : declared.wide)
      image.wide.push_back({w.offset, w.reg, w.scale, w.per});
    dynamic.push_back(std::move(image));
    in_track.push_back(k < dynamic_track.size() ? dynamic_track[k] : std::nullopt);
  }
  std::ostringstream text;
  // A sharder publishes nothing until it is finished, so a refusal leaves no output either way.
  auto result = sh2::emit(sharding_active(out) ? out : text, set, dynamic);
  if (!result.error.empty() || !result.entries || result.entries != result.candidates)
    return false;
  out << "const unsigned sat_stage_entries[] = {" << stages.size() << "u,";
  for (size_t i = 1; i < starts.size(); ++i)
    out << starts[i] << "u,";
  out << "};\n";
  size_t edges = 0;
  for (const auto &image : dynamic)
    edges += image.wide.size();
  out << "const unsigned sat_wide_edges = " << edges << "u;\n";
  out << "const char sat_disc_digest[] = \"" << disc << "\";\n";
  // The further discs of the game (ADR 0433).
  out << "const char *const sat_more_discs[] = {";
  for (size_t k = 0; map && k < map->discs.size(); ++k)
    out << "\"" << map->discs[k] << "\",";
  out << "0};\n";
  out << "const char sat_firmware_digest[] = \"" << digest << "\";\n" << text.str();
  // Position-independent images the runtime binds by live bytes (ADR 0385).
  for (const auto &image : dynamic) {
    if (in_track[static_cast<size_t>(&image - dynamic.data())])
      continue; // the program reads a disc file from its own disc
    out << "static const uint8_t sat_dynamic_bytes" << image.id << "[]={";
    for (size_t k = 0; k < image.bytes.size(); ++k)
      out << unsigned(image.bytes[k]) << (k % 32 == 31 ? ",\n" : ",");
    out << "};\n";
  }
  out << "const unsigned sat_dynamic_count=" << dynamic.size() << "u;\n"
      << "const uint32_t sat_dynamic_ids[]={";
  for (const auto &image : dynamic)
    out << image.id << "u,";
  out << "0u};\nconst uint32_t sat_dynamic_sizes[]={";
  for (const auto &image : dynamic)
    out << image.bytes.size() << "u,";
  // The data track offset of an image that is a disc file, else all ones.
  out << "0u};\nconst uint32_t sat_dynamic_track[]={";
  for (const auto &at : in_track)
    out << (at ? static_cast<uint32_t>(*at) : UINT32_MAX) << "u,";
  out << "0u};\nconst uint8_t *const sat_dynamic_data[]={";
  for (const auto &image : dynamic)
    if (in_track[static_cast<size_t>(&image - dynamic.data())])
      out << "0,";
    else
      out << "sat_dynamic_bytes" << image.id << ",";
  out << "0};\n";
  // Isolated derivations (ADR 0386): entry, image, r0-r15, sr, gbr, output,
  // length, budget, input count, then address and length of every input.
  std::vector<uint32_t> words;
  std::vector<uint8_t> inputs;
  std::vector<std::string> digests;
  for (size_t k = 0; map && k < map->derived.size(); ++k) {
    const auto &d = map->derived[k];
    words.push_back(d.entry);
    words.push_back(d.stage + 1);
    words.insert(words.end(), d.registers.begin(), d.registers.end());
    words.insert(words.end(), {d.sr, d.gbr, d.output, d.length, d.budget,
                               static_cast<uint32_t>(derived[k].inputs.size())});
    for (const auto &[address, bytes] : derived[k].inputs) {
      words.push_back(address);
      words.push_back(static_cast<uint32_t>(bytes.size()));
      inputs.insert(inputs.end(), bytes.begin(), bytes.end());
    }
    digests.push_back(d.sha256);
  }
  out << "const unsigned sat_derivation_count=" << digests.size() << "u;\n"
      << "const uint32_t sat_derivation_words[]={";
  for (auto w : words)
    out << w << "u,";
  out << "0u};\nconst uint8_t sat_derivation_bytes[]={";
  for (size_t k = 0; k < inputs.size(); ++k)
    out << unsigned(inputs[k]) << (k % 32 == 31 ? ",\n" : ",");
  out << "0};\nconst char *const sat_derivation_digests[]={";
  for (const auto &d : digests)
    out << "\"" << d << "\",";
  const auto machine = map ? map->machine : recomp_map::Machine{};
  out << "0};\nconst unsigned sat_profile[]={" << machine.region << "u," << machine.va2_low_mirror
      << "u," << machine.defer_slot_irq << "u," << machine.analog_pad << "u," << machine.side
      << "u," << machine.ram_cartridge << "u};\nconst unsigned sat_room[]={"
      << (machine.room ? machine.room->layer + 1 : 0);
  const auto room = machine.room.value_or(recomp_map::Room{});
  out << "u," << room.position << "u," << room.left << "u," << room.right << "u};\n";
  return out.good();
}

// Stage boundaries split independent address spaces. The ROM and disc
// identities are shared. Each stage must redeclare the RAM it can execute.
inline bool firmware(const char *file, std::string_view digest, std::span<char *> roots,
                     std::ostream &out) {
  auto rom = firmware_rom(file, digest);
  if (!rom)
    return false;
  std::string_view disc;
  std::vector<FirmwareStage> stages(1);
  std::vector<uint32_t> starts{0};
  size_t start = 0;
  for (size_t i = 0; i <= roots.size(); ++i) {
    if (i < roots.size() && !std::string_view(roots[i]).starts_with("stage@"))
      continue;
    if (!firmware_claims(roots.subspan(start, i - start), disc, stages.back()))
      return false;
    if (i == roots.size())
      break;
    std::string_view arg(roots[i]);
    uint32_t pc = 0;
    auto end = arg.data() + arg.size();
    auto parsed = std::from_chars(arg.data() + 6, end, pc, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != end || stages.size() >= 8 || !firmware_entry(pc))
      return false;
    stages.emplace_back();
    starts.push_back(pc);
    start = i + 1;
  }
  return firmware_emit(*rom, digest, stages, starts, disc, out);
}

// Builds the same program from a recompilation map (ADR 0384), the firmware
// image and the disc's data track as 2048-byte blocks. Every image is
// composed from those inputs and checked against the map before admission.
inline bool firmware_map(const char *map_file, const char *rom_file, const char *track_file,
                         std::span<char *> derived_files, std::ostream &out, std::ostream &error,
                         Breadth breadth = Breadth::roots, const FoundCode &found = {},
                         std::span<const std::string> more_tracks = {}) {
  LoadedMap loaded;
  if (!load_map(map_file, rom_file, track_file, derived_files, loaded, error, more_tracks))
    return false;
  // Behind everything the map names, so the rest is generated as without them.
  std::vector<std::vector<uint32_t>> entered(loaded.map.code.size());
  for (const auto &place : found.entered)
    for (size_t k = 0; k < entered.size(); ++k)
      if (loaded.map.code[k].source == place.source)
        entered[k].push_back(place.offset);
  for (const auto &module : found.modules) {
    loaded.map.code.push_back({"found", module.roots, {}, {}});
    entered.push_back(module.entered);
    loaded.resolved.code.push_back(module.bytes);
    loaded.resolved.code_track.push_back(std::nullopt);
  }
  const auto &map = loaded.map;
  auto &resolved = loaded.resolved;
  const auto &rom = loaded.rom;
  std::vector<FirmwareStage> stages;
  std::vector<uint32_t> starts;
  for (size_t i = 0; i < map.stages.size(); ++i) {
    const auto &declared = map.stages[i];
    auto &stage = stages.emplace_back();
    starts.push_back(declared.entry.value_or(0));
    // A pending image is not compiled in this pass, nor anything that
    // lies in it. The run that reaches it supplies its bytes.
    std::vector<std::pair<uint32_t, uint32_t>> pending;
    for (const auto &image : resolved.stages[i])
      if (image.pending)
        pending.push_back({image.base & 0x1fffffffu, image.size});
    auto inside = [&](uint32_t a, uint32_t n) {
      a &= 0x1fffffffu;
      return std::any_of(pending.begin(), pending.end(),
                         [&](auto p) { return a < p.first + p.second && p.first < a + n; });
    };
    stage.entry_pending = declared.entry && inside(*declared.entry, 2);
    for (auto root : declared.roots)
      if (!inside(root, 2))
        stage.roots.push_back(root);
    // A derivation's entry is code of its stage.
    for (const auto &d : map.derived)
      if (d.stage == i && !inside(d.entry, 2) &&
          std::find(stage.roots.begin(), stage.roots.end(), d.entry) == stage.roots.end())
        stage.roots.push_back(d.entry);
    for (auto r : declared.calls)
      if (!inside(r.start, r.length))
        stage.calls.push_back({r.start, 0, r.length});
    for (auto r : declared.tables)
      if (!inside(r.start, r.length))
        stage.tables.push_back({r.start, 0, r.length});
    if (!pending.empty())
      error << "saturn-aot: stage " << i << ": " << pending.size() << " derived image(s) pending\n";
    for (auto &image : resolved.stages[i]) {
      if (image.pending)
        continue;
      auto size = static_cast<uint32_t>(image.bytes.size());
      // A projection must be word aligned in the firmware too; otherwise
      // the image carries its composed bytes like any other.
      if (image.firmware_offset && !(*image.firmware_offset & 3))
        stage.images.push_back({image.base, *image.firmware_offset, size, {}});
      else
        stage.images.push_back({image.base, 0, size, std::move(image.bytes)});
    }
  }
  std::ostringstream why;
  for (size_t k = 0; k < resolved.derived.size(); ++k)
    if (!resolved.derived[k].available)
      error << "saturn-aot: derivation " << map.derived[k].id << " pending\n";
  if (!firmware_emit(rom, map.firmware, stages, starts, map.disc, out, &why, resolved.code,
                     map.code, &map, resolved.derived, resolved.code_track, breadth, entered)) {
    error << "saturn-aot: a declared image, root or range was not admitted\n" << why.str();
    return false;
  }
  return true;
}
} // namespace segarecomp::saturn
