#pragma once
// Makes a recompilation map for a disc nobody has made one for (ADR 0424): the firmware's part
// comes from a profile of that firmware, the rest from the disc itself. The result is an ordinary
// map, checked and built like any other. Nothing in it is particular to a title.
#include "discover.hpp"
#include "firmware.hpp"
#include "found.hpp"
#include "segarecomp/cpu/m68k/control_successors.hpp"
#include "segarecomp/cpu/m68k/decode.hpp"
#include "segarecomp/cpu/m68k/ir.hpp"
#include "segarecomp/iso9660.hpp"
#include <functional>
#include <map>
#include <memory>

namespace segarecomp::saturn {
namespace automap {
struct File {
  std::string path;
  std::span<const uint8_t> bytes;
};

inline uint32_t be32(std::span<const uint8_t> b, size_t at) {
  return uint32_t{b[at]} << 24 | uint32_t{b[at + 1]} << 16 | uint32_t{b[at + 2]} << 8 | b[at + 3];
}
inline std::string number(uint32_t v) {
  char text[16];
  auto end = std::to_chars(text, text + sizeof text, v, 16).ptr;
  return "\"0x" + std::string(text, end) + "\"";
}

// The files of the first track in the order of its directories.
inline std::vector<File> files(std::span<const uint8_t> track, std::string &error) {
  const auto blocks = static_cast<uint32_t>(track.size() / kIso9660BlockBytes);
  const Iso9660BlockReader read = [&](uint32_t block, std::span<uint8_t, kIso9660BlockBytes> out) {
    if (block >= blocks)
      return false;
    std::copy_n(track.begin() + std::ptrdiff_t{block} * kIso9660BlockBytes, kIso9660BlockBytes,
                out.begin());
    return true;
  };
  std::vector<File> out;
  auto volume = read_iso9660_volume(read, 360000);
  if (!volume.volume) {
    error =
        std::string("the disc has no readable file system: ") + iso9660_error_name(volume.error);
    return out;
  }
  volume.volume->list_interleaved = true;
  std::vector<std::pair<std::string, Iso9660Extent>> folders{{"/", volume.volume->root}};
  for (size_t k = 0; k < folders.size() && k < 4096; ++k) {
    const auto [path, extent] = folders[k];
    const auto list = list_iso9660_directory(read, *volume.volume, extent);
    if (list.error != Iso9660Error::none) {
      if (!k)
        error =
            std::string("the disc's root folder cannot be read: ") + iso9660_error_name(list.error);
      continue;
    }
    for (const auto &entry : list.entries) {
      // The names go into the map as they are.
      if (std::any_of(entry.identifier.begin(), entry.identifier.end(),
                      [](char c) { return c < 0x21 || c > 0x7e || c == '"' || c == '\\'; }))
        continue;
      if (entry.directory)
        folders.push_back({path + entry.identifier + "/", entry.extent});
      else if (!entry.interleaved && entry.extent.size && entry.extent.block < blocks &&
               (entry.extent.size + 2047ull) / 2048 <= blocks - entry.extent.block)
        out.push_back({path + entry.identifier,
                       track.subspan(size_t{entry.extent.block} * 2048, entry.extent.size)});
    }
  }
  return out;
}

// Whether a program of the sound processor begins here: a vector table whose handlers, and
// everything they lead to, are MC68000 code. `reach` receives how far that code goes.
inline bool sound_driver(std::span<const uint8_t> b, uint32_t *reach = nullptr) {
  if (b.size() < 0x400)
    return false;
  const uint32_t stack = be32(b, 0), entry = be32(b, 4);
  const auto limit = static_cast<uint32_t>(std::min<size_t>(b.size(), recomp_map::kSoundRamBytes));
  if (stack < 0x100 || stack > recomp_map::kSoundRamBytes || (stack & 1) || entry < 0x40 ||
      entry >= limit || (entry & 1))
    return false;
  std::vector<uint32_t> todo{entry};
  unsigned handlers = 0;
  for (uint32_t at = 8; at < 0x80; at += 4) {
    const uint32_t v = be32(b, at);
    if (v == 0 && at >= 0x30)
      continue; // the reserved ones
    if ((v & 1) || v >= limit)
      return false;
    if (v >= 0x40)
      todo.push_back(v), ++handlers;
  }
  if (handlers < 7) // errors, and the interrupts of the sound chip
    return false;
  std::set<uint32_t> seen;
  bool returns = false; // a handler ends in RTE
  size_t strays = 0;    // calls that never come back have data behind them
  while (!todo.empty() && seen.size() < 4000) {
    const uint32_t pc = todo.back();
    todo.pop_back();
    if (pc + 2 > limit || (pc & 1) || !(b[pc] | b[pc + 1])) { // zeros are data
      ++strays;
      continue;
    }
    returns |= b[pc] == 0x4e && b[pc + 1] == 0x73;
    if (!seen.insert(pc).second)
      continue;
    auto decoded = decode_m68k_instruction(
        b.first(limit), {CpuVariant::mc68000, {TargetAddressSpace::m68k_program, pc}, {pc}},
        M68kDecodeProfile::general_startup);
    const auto *instruction = std::get_if<M68kDecodedInstruction>(&decoded);
    if (!instruction) {
      ++strays;
      continue;
    }
    const auto edges = m68k_control_successors(lift_m68k_instruction(*instruction));
    for (auto edge : edges.successors)
      todo.push_back(edge.target);
    if (edges.stacked == M68kStackedContinuationKind::call_continuation)
      todo.push_back(edges.stacked_address);
  }
  if (reach && !seen.empty())
    *reach = *seen.rbegin() + 10;
  return returns && seen.size() >= 200 && 50 * strays <= seen.size();
}

// Words a program writes over its own code, by their offset.
using Patches = std::map<uint32_t, std::set<uint16_t>>;
inline std::vector<recomp_map::OperandVariant> variants_of(const Patches &patches) {
  std::vector<recomp_map::OperandVariant> out;
  for (const auto &[offset, values] : patches)
    out.push_back({offset, {values.begin(), values.end()}});
  return out;
}
// Where in `file` the memory around `at` comes from, when it is that file but for a few words.
inline std::optional<uint32_t> placed_in(std::span<const uint8_t> file,
                                         std::span<const uint8_t> memory, uint32_t at) {
  constexpr uint32_t kPiece = 16, kAround = 512;
  unsigned tries = 0;
  for (uint32_t k = 2; k < 40 && tries < 12; ++k) {
    const uint64_t from = (uint64_t{at} & ~3ull) + ((k & 1) ? k / 2 * kPiece : 0u);
    const uint64_t back = (k & 1) ? 0 : k / 2 * kPiece;
    if (from < back || from - back + kPiece > memory.size())
      continue;
    const auto piece = memory.subspan(from - back, kPiece);
    if (std::set<uint8_t>(piece.begin(), piece.end()).size() < 6)
      continue;
    ++tries;
    const auto p = std::search(file.begin(), file.end(), piece.begin(), piece.end());
    if (p == file.end())
      continue;
    const int64_t here = (p - file.begin()) + int64_t{at} - static_cast<int64_t>(from - back);
    if (here < 0 || (here & 1) || here + 2 > static_cast<int64_t>(file.size()))
      continue;
    const auto offset = static_cast<uint32_t>(here);
    const uint32_t before = std::min({kAround, offset, at});
    const auto length = static_cast<uint32_t>(
        std::min<size_t>({before + size_t{kAround}, file.size() - (offset - before),
                          memory.size() - (at - before)}));
    uint32_t same = 0;
    for (uint32_t n = 0; n < length; ++n)
      same += file[offset - before + n] == memory[at - before + n];
    if (length >= 128 && 10 * same >= 9 * length)
      return offset;
  }
  return {};
}

inline std::string json(const recomp_map::Map &m) {
  std::ostringstream o;
  const auto list = [&](const std::vector<uint32_t> &v) {
    o << "[";
    for (size_t k = 0; k < v.size(); ++k)
      o << (k ? "," : "") << number(v[k]);
    o << "]";
  };
  const auto variants = [&](const std::vector<recomp_map::OperandVariant> &v, const char *key) {
    if (v.empty())
      return;
    o << ",\"variants\":[";
    for (size_t k = 0; k < v.size(); ++k) {
      o << (k ? "," : "") << "{\"" << key << "\":" << number(v[k].address) << ",\"values\":";
      list(v[k].values);
      o << "}";
    }
    o << "]";
  };
  o << "{\"format\":\"segarecomp-recompilation-map\",\"schema\":1,\"platform\":\"saturn\","
       "\"identity\":{\"disc\":\""
    << m.disc << "\",";
  for (size_t k = 0; k < m.discs.size(); ++k)
    o << (k ? "," : "\"discs\":[") << "{\"sha256\":\"" << m.discs[k] << "\"}"
      << (k + 1 == m.discs.size() ? "]," : "");
  o << "\"firmware\":\"" << m.firmware << "\"},\"provenance\":{\"tool\":\"" << m.tool
    << "\",\"tool_version\":\"" << m.tool_version
    << "\",\"human_reviewed\":false,\"evidence\":\"static-proven\"},\"sources\":[";
  for (size_t k = 0; k < m.sources.size(); ++k) {
    const auto &s = m.sources[k];
    using K = recomp_map::SourceKind;
    o << (k ? "," : "") << "\n{\"id\":\"" << s.id << "\",\"kind\":\""
      << (s.kind == K::iso_file      ? "iso-file"
          : s.kind == K::system_area ? "system-area"
                                     : "firmware")
      << "\"";
    if (s.kind == K::iso_file)
      o << ",\"path\":\"" << s.path << "\"";
    if (s.disc > 1)
      o << ",\"disc\":" << s.disc;
    o << ",\"size\":" << number(s.size) << ",\"sha256\":\"" << s.sha256 << "\"}";
  }
  o << "],\"stages\":[";
  for (size_t k = 0; k < m.stages.size(); ++k) {
    const auto &s = m.stages[k];
    o << (k ? "," : "") << "\n{";
    if (s.entry)
      o << "\"entry\":" << number(*s.entry) << ",";
    o << "\"images\":[";
    for (size_t j = 0; j < s.images.size(); ++j) {
      const auto &image = s.images[j];
      o << (j ? "," : "") << "{\"base\":" << number(image.base) << ",\"sha256\":\"" << image.sha256
        << "\",\"segments\":[";
      for (size_t i = 0; i < image.segments.size(); ++i) {
        const auto &g = image.segments[i];
        o << (i ? "," : "");
        if (g.kind == recomp_map::SegmentKind::zero)
          o << "{\"zero\":" << number(g.length) << "}";
        else
          o << "{\"source\":\"" << g.source << "\",\"offset\":" << number(g.offset)
            << ",\"length\":" << number(g.length) << "}";
      }
      o << "]}";
    }
    o << "],\"roots\":";
    list(s.roots);
    o << "}";
  }
  o << "],\"code\":[";
  for (size_t k = 0; k < m.code.size(); ++k) {
    o << (k ? "," : "") << "\n{\"source\":\"" << m.code[k].source << "\",\"roots\":";
    list(m.code[k].roots);
    variants(m.code[k].variants, "offset");
    o << "}";
  }
  o << "],\"derived\":[";
  for (size_t k = 0; k < m.derived.size(); ++k) {
    const auto &d = m.derived[k];
    o << (k ? "," : "") << "\n{\"id\":\"" << d.id << "\",\"stage\":" << d.stage
      << ",\"entry\":" << number(d.entry) << ",\"registers\":";
    list({d.registers.begin(), d.registers.end()});
    o << ",\"sr\":" << number(d.sr) << ",\"gbr\":" << number(d.gbr) << ",\"inputs\":[";
    for (size_t j = 0; j < d.inputs.size(); ++j) {
      const auto &i = d.inputs[j];
      o << (j ? "," : "") << "{\"address\":" << number(i.address);
      if (i.source.empty()) {
        o << ",\"words\":";
        list(i.words);
      } else
        o << ",\"source\":\"" << i.source << "\",\"offset\":" << number(i.offset)
          << ",\"length\":" << number(i.length);
      o << "}";
    }
    o << "],\"output\":{\"address\":" << number(d.output) << ",\"length\":" << number(d.length)
      << "},\"budget\":" << number(d.budget) << ",\"sha256\":\"" << d.sha256 << "\"}";
  }
  o << "],\"sound\":[";
  for (size_t k = 0; k < m.sound.size(); ++k) {
    o << (k ? "," : "") << "\n{\"segments\":[";
    for (size_t j = 0; j < m.sound[k].segments.size(); ++j) {
      const auto &p = m.sound[k].segments[j];
      o << (j ? "," : "") << "{\"address\":" << number(p.address);
      if (p.source.empty()) {
        o << ",\"words\":";
        list(p.words);
      } else
        o << ",\"source\":\"" << p.source << "\",\"offset\":" << number(p.offset)
          << ",\"length\":" << number(p.length);
      o << "}";
    }
    o << "],\"roots\":";
    list(m.sound[k].roots);
    variants(m.sound[k].variants, "address");
    o << "}";
  }
  o << "],\"dsp\":[";
  for (size_t k = 0; k < m.dsp.size(); ++k)
    o << (k ? "," : "") << "{\"source\":\"" << m.dsp[k].source
      << "\",\"offset\":" << number(m.dsp[k].offset) << ",\"length\":" << number(m.dsp[k].length)
      << ",\"reserved_x\":" << (m.dsp[k].reserved_x ? "true" : "false") << "}";
  o << "],\"machine\":{\"region\":" << number(m.machine.region)
    << ",\"va2_low_mirror\":" << (m.machine.va2_low_mirror ? "true" : "false")
    << ",\"defer_slot_irq\":" << (m.machine.defer_slot_irq ? "true" : "false")
    << ",\"analog_pad\":" << (m.machine.analog_pad ? "true" : "false")
    << ",\"ram_cartridge\":" << (m.machine.ram_cartridge ? "true" : "false") << "}}\n";
  return o.str();
}
} // namespace automap

// The area code of a console whose letter the disc names, or 0.
inline bool area_fits(std::string_view areas, uint32_t region) {
  constexpr std::string_view letters = " JT UBK   A EL";
  return region && region < letters.size() && letters[region] != ' ' &&
         areas.find(letters[region]) != std::string_view::npos;
}

// `profile` is the map of the firmware alone: one stage, its unpacked programs, its sound driver.
inline std::optional<std::string> automatic_map(std::span<const uint8_t> track,
                                                std::span<const uint8_t> rom,
                                                const recomp_map::Map &profile, std::string &error,
                                                std::ostream &log, std::span<const Found> met = {},
                                                FoundCode *extra = nullptr) {
  using namespace automap;
  using recomp_map::SourceKind;
  const auto say = [&](std::string text) {
    error = std::move(text);
    return std::nullopt;
  };
  if (track.size() < 0x8000 + 2048)
    return say("the disc's first track is too short");
  const std::string_view head(reinterpret_cast<const char *>(track.data()), 0x100);
  if (!head.starts_with("SEGA SEGASATURN "))
    return say("this is not a Saturn disc");
  if (!area_fits(head.substr(0x40, 10), profile.machine.region))
    return say("the disc is for another area than this BIOS");
  auto listed = files(track, error);
  if (!error.empty())
    return std::nullopt;
  // The firmware reads the first file of the root folder to the address in the header.
  const auto first = std::find_if(listed.begin(), listed.end(), [](const File &f) {
    return f.path.find('/', 1) == std::string::npos;
  });
  const uint32_t load = be32(track, 0xf0) & 0x0fffffffu;
  if (first == listed.end() || !firmware_entry(load) || (load & 3))
    return say("the disc names no program to start");

  recomp_map::Map map = profile;
  map.disc = sha256_hex(track);
  map.tool = "segarecomp-automatic";
  map.tool_version = "1";
  const auto digest = [](std::span<const uint8_t> b) { return sha256_hex(b); };
  map.sources.push_back({"ip", SourceKind::system_area, {}, 0x8000, digest(track.first(0x8000))});

  // Every file that holds functions. Those that say where they are loaded lend each other their
  // pointers: a program calls into its modules and they call back.
  struct Module {
    const File *file;
    std::unique_ptr<CodeFinder> finder;
    Discovery found;
    std::string id;
    Patches patched{}; // words the program writes over its own code
  };
  std::vector<Module> modules;
  std::set<std::string> known;
  size_t skipped = 0;
  for (const auto &file : listed) {
    const bool main = &file == &*first;
    if ((!main && file.bytes.size() < 64) || file.bytes.size() > recomp_map::kMaxSourceBytes) {
      skipped += file.bytes.size() > recomp_map::kMaxSourceBytes;
      if (main)
        return say("the disc's first program is too large");
      continue;
    }
    Module m{&file, std::make_unique<CodeFinder>(file.bytes), {}, {}};
    const uint32_t start[] = {0};
    m.found = main ? m.finder->find(start, load) : m.finder->find({});
    if (!main && !m.found.opens && (m.found.functions < 2 || m.found.instructions < 200))
      continue;
    if (!known.insert(digest(file.bytes)).second)
      continue;
    m.id = main ? "main" : "f" + std::to_string(modules.size());
    modules.push_back(std::move(m));
  }
  for (int again = 0; again < 3; ++again) {
    std::vector<uint32_t> pointers;
    for (const auto &m : modules)
      pointers.insert(pointers.end(), m.finder->named_addresses().begin(),
                      m.finder->named_addresses().end());
    std::sort(pointers.begin(), pointers.end());
    pointers.erase(std::unique(pointers.begin(), pointers.end()), pointers.end());
    for (auto &m : modules)
      m.found = m.finder->called_from(pointers);
  }
  // A program that names both the cartridge's memory and the port that identifies it uses it.
  const auto names = [&](uint32_t from, uint32_t size) {
    return std::any_of(modules.begin(), modules.end(), [&](const auto &m) {
      const auto &v = m.finder->named_addresses();
      return std::any_of(v.begin(), v.end(), [&](uint32_t a) {
        return a < 0x40000000u && (a & 0x1fffffffu) - from < size;
      });
    });
  };
  map.machine.ram_cartridge = names(SAT_EXPANSION, SAT_EXPANSION_SIZE) && names(0x04ffffff, 1);
  if (map.machine.ram_cartridge)
    log << "the disc uses the Extended RAM Cartridge\n";

  // What a run of the title met without a translation: a place of a known program nobody found, or
  // a program of no file.
  if (extra) {
    KnownCode known_code;
    for (const auto &m : modules)
      known_code.add(m.file->bytes);
    known_code.add(track.first(0x8000));
    known_code.add(rom);
    for (const auto &one : met) {
      if (one.sound)
        continue;
      const uint32_t at = one.pc - one.base;
      const auto live =
          std::span(one.bytes).subspan(at, std::min<size_t>(64, one.bytes.size() - at));
      for (auto &m : modules) {
        const auto b = m.file->bytes;
        for (auto p = b.begin(); p != b.end() && live.size() == 64;) {
          p = std::search(p, b.end(), std::boyer_moore_horspool_searcher(live.begin(), live.end()));
          if (p == b.end())
            break;
          const auto offset = static_cast<uint32_t>(p - b.begin());
          if (!(offset & 1)) {
            m.found = m.finder->entered(offset);
            extra->entered.push_back({m.id, offset});
          }
          ++p;
        }
      }
    }
    for (const auto &one : met) {
      if (one.sound)
        continue;
      const uint32_t at = one.pc - one.base;
      // A stop on a known file that is not as it was on the disc: the words the program changed in
      // its code, there and nearby, may have either value from now on.
      bool patched = false;
      for (auto &m : modules) {
        const auto b = m.file->bytes;
        const auto here = placed_in(b, one.bytes, at);
        if (!here)
          continue;
        for (uint32_t o = *here > 4096 ? *here - 4096 : 0;
             o < *here + 4096 && uint64_t{o} + 2 <= b.size(); o += 2) {
          const uint64_t live_at = uint64_t{at} + o - *here;
          if (uint64_t{at} + o < *here || live_at + 2 > one.bytes.size() || !m.finder->is_code(o))
            continue;
          const auto is = static_cast<uint16_t>(one.bytes[live_at] << 8 | one.bytes[live_at + 1]);
          if (is == static_cast<uint16_t>(b[o] << 8 | b[o + 1]))
            continue;
          auto next = m.patched;
          next[o].insert(is);
          std::vector<uint32_t> admitted;
          if (next.size() > recomp_map::kMaxCodeVariants ||
              next[o].size() > recomp_map::kMaxVariants ||
              !firmware_dynamic(b, m.found.roots, variants_of(next), admitted, nullptr))
            continue;
          m.patched = std::move(next);
          patched = true;
        }
      }
      if (patched)
        continue;
      if (auto module = known_code.module(one)) {
        known_code.add(module->bytes);
        log << "found while running: a program of " << module->bytes.size() << " bytes at 0x"
            << std::hex << module->base << std::dec << "\n";
        extra->modules.push_back(std::move(*module));
      }
    }
  }
  const auto source = [&](const std::string &id, const File &file) {
    if (std::none_of(map.sources.begin(), map.sources.end(),
                     [&](const auto &s) { return s.id == id; }))
      map.sources.push_back({id, SourceKind::iso_file, file.path,
                             static_cast<uint32_t>(file.bytes.size()), digest(file.bytes)});
  };
  CodeFinder boot(track.first(0x8000));
  const uint32_t begin[] = {0x100};
  map.code.push_back({"ip", boot.find(begin, 0x6002000).roots, {}, {}});
  for (const auto &m : modules) {
    source(m.id, *m.file);
    auto variants = variants_of(m.patched);
    if (!variants.empty())
      log << m.file->path << ": " << variants.size() << " words the program changes\n";
    map.code.push_back({m.id, m.found.roots, std::move(variants), {}});
    log << m.file->path << ": " << m.found.functions << " functions, " << m.found.instructions
        << " instructions, loaded at 0x" << std::hex << m.found.base.value_or(0) << std::dec
        << "\n";
  }
  if (skipped)
    log << skipped << " files are too large to be programs\n";

  // The later stages: the firmware's resident code, and the disc's first two programs.
  const auto image = [&](uint32_t base, std::string id, uint32_t offset,
                         std::span<const uint8_t> bytes) {
    recomp_map::Image i{base, {}, digest(bytes)};
    i.segments.push_back({recomp_map::SegmentKind::source, std::move(id), offset,
                          static_cast<uint32_t>(bytes.size())});
    return i;
  };
  recomp_map::Stage resident;
  for (const auto &i : map.stages[0].images)
    if (i.base < 0x6002000 && i.segments.size() == 1) {
      const auto &g = i.segments[0];
      const uint32_t length = std::min(g.length, 0x6002000 - i.base);
      resident.images.push_back(image(i.base, g.source, g.offset, rom.subspan(g.offset, length)));
    }
  for (auto root : map.stages[0].roots)
    if ((root & 0x1fffffffu) < SAT_ROM_SIZE ||
        std::any_of(resident.images.begin(), resident.images.end(), [&](const auto &i) {
          return root >= i.base && root - i.base < i.segments[0].length;
        }))
      resident.roots.push_back(root);
  const auto begins = [&](recomp_map::Stage stage, uint32_t entry, recomp_map::Image program) {
    stage.entry = entry;
    stage.images.push_back(std::move(program));
    if (std::find(stage.roots.begin(), stage.roots.end(), entry) == stage.roots.end())
      stage.roots.insert(std::lower_bound(stage.roots.begin(), stage.roots.end(), entry), entry);
    map.stages.push_back(std::move(stage));
  };
  begins(resident, 0x6002100, image(0x6002000, "ip", 0, track.first(0x1800)));
  const uint32_t room = SAT_SIZE - (load & (SAT_SIZE - 1)); // both Work RAMs are 1 MiB, aligned
  const auto fits = std::min<uint32_t>(room, static_cast<uint32_t>(first->bytes.size())) & ~3u;
  // Some begin with padding and are entered elsewhere: wherever that is, `code` has it.
  if (std::any_of(modules.begin(), modules.end(), [](const auto &m) {
        return m.id == "main" && !m.found.roots.empty() && m.found.roots.front() == 0;
      }))
    begins(resident, load, image(load, "main", 0, first->bytes.first(fits)));

  // The boot program parks the sound CPU in a loop of two instructions; then come the drivers.
  if (map.sound.size() < recomp_map::kMaxPrograms) {
    recomp_map::SoundProgram parked;
    parked.segments.push_back({0, "", 0, 8, {0x7fffc, 0x400}});
    parked.segments.push_back({0x400, "", 0, 4, {0x4e7160fc}});
    map.sound.push_back(std::move(parked));
  }
  std::set<std::string> drivers;
  const auto driver = [&](const std::string &id, const File &file, uint32_t at) {
    const auto rest = file.bytes.subspan(at);
    if (map.sound.size() >= recomp_map::kMaxPrograms || !sound_driver(rest))
      return false;
    // The same driver may stand beside other data.
    if (!drivers.insert(digest(rest.first(std::min<size_t>(rest.size(), 0x2000)))).second)
      return true;
    source(id, file);
    recomp_map::SoundProgram program;
    const auto length =
        static_cast<uint32_t>(std::min<size_t>(rest.size(), recomp_map::kSoundRamBytes));
    program.segments.push_back({0, id, at, length, {}});
    map.sound.push_back(std::move(program));
    log << file.path << "+0x" << std::hex << at << std::dec << ": a sound driver\n";
    return true;
  };
  const auto name = [&](const File &file) {
    for (const auto &m : modules)
      if (m.file == &file)
        return m.id;
    return "s" + std::to_string(&file - listed.data());
  };
  // Most stand at the start of a file, some inside a program or a container.
  std::set<const File *> whole;
  for (const auto &file : listed)
    if (file.bytes.size() <= recomp_map::kMaxSourceBytes && driver(name(file), file, 0))
      whole.insert(&file);
  for (const auto &file : listed)
    for (uint32_t at = whole.count(&file) ? 0x1000 : 4;
         file.bytes.size() <= recomp_map::kMaxSourceBytes && at + 0x400 <= file.bytes.size();
         at += 4)
      if (driver(name(file), file, at))
        at += 0x1000;
  for (const auto &one : met) {
    uint32_t reach = 0;
    if (!extra || !one.sound || !sound_driver(one.bytes, &reach) ||
        !drivers.insert(digest(std::span(one.bytes).first(0x2000))).second)
      continue;
    log << "found while running: a sound driver\n";
    extra->sound.push_back({one.bytes, std::max(reach, one.pc)});
  }
  return json(map);
}

// One map for a game on several discs (ADR 0433): what each disc's own map names, once. `maps` are
// automatic maps of the same firmware, the first disc's first; `extra` are their found programs.
inline std::optional<std::string> join_maps(std::span<const std::string> maps,
                                            std::span<const FoundCode> extra, std::string &error,
                                            FoundCode *found = nullptr) {
  std::optional<recomp_map::Map> whole;
  std::map<std::string, size_t> codes; // by what is in it
  std::set<std::string> programs;
  FoundCode all;
  for (size_t d = 0; d < maps.size(); ++d) {
    auto parsed = recomp_map::parse(maps[d]);
    if (!parsed.map) {
      error = "the map of disc " + std::to_string(d + 1) + " was refused: " + parsed.error;
      return std::nullopt;
    }
    auto &m = *parsed.map;
    std::map<std::string, std::string> names; // of this disc's sources in the whole map
    for (const auto &one : m.derived)         // the firmware's, the same for every disc
      names[one.id] = one.id;
    if (!whole) {
      whole = m;
      whole->code.clear();
      for (const auto &s : m.sources)
        names[s.id] = s.id;
    } else {
      if (m.firmware != whole->firmware || m.stages.size() != whole->stages.size()) {
        error = "the discs are not of one game";
        return std::nullopt;
      }
      whole->discs.push_back(m.disc);
      for (auto s : m.sources) {
        const auto same = std::find_if(whole->sources.begin(), whole->sources.end(),
                                       [&](const auto &o) { return o.sha256 == s.sha256; });
        if (same != whole->sources.end()) {
          names[s.id] = same->id;
          continue;
        }
        const std::string id = "d" + std::to_string(d + 1) + "-" + s.id;
        names[s.id] = id;
        s.id = id;
        s.disc = static_cast<uint32_t>(d + 1);
        whole->sources.push_back(std::move(s));
      }
      whole->machine.ram_cartridge |= m.machine.ram_cartridge;
      whole->machine.analog_pad |= m.machine.analog_pad;
    }
    for (auto c : m.code) {
      c.source = names.at(c.source);
      const auto [at, added] = codes.emplace(c.source, whole->code.size());
      if (added) {
        whole->code.push_back(std::move(c));
        continue;
      }
      auto &to = whole->code[at->second];
      to.roots.insert(to.roots.end(), c.roots.begin(), c.roots.end());
      std::sort(to.roots.begin(), to.roots.end());
      to.roots.erase(std::unique(to.roots.begin(), to.roots.end()), to.roots.end());
      if (to.variants.empty())
        to.variants = std::move(c.variants);
    }
    if (d < extra.size()) {
      for (const auto &place : extra[d].entered)
        all.entered.push_back({names.at(place.source), place.offset});
      for (const auto &one : extra[d].modules)
        if (programs.insert(sha256_hex(one.bytes)).second)
          all.modules.push_back(one);
      for (const auto &one : extra[d].sound)
        if (programs.insert(sha256_hex(one.bytes)).second)
          all.sound.push_back(one);
    }
  }
  if (!whole) {
    error = "there is no disc";
    return std::nullopt;
  }
  if (found)
    *found = std::move(all);
  return automap::json(*whole);
}
} // namespace segarecomp::saturn
