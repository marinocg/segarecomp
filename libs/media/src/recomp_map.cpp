#include "segarecomp/recomp_map.hpp"

#include "patch_archive.hpp"
#include "segarecomp/iso9660.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <array>
#include <map>

namespace segarecomp::recomp_map {
namespace {

using patch::detail::Value;
using Kind = Value::Kind;

constexpr std::uint32_t kMaxVolumeBlocks = 360000;  // 80 minutes of sectors

struct Failure {
  std::string text;
};

[[noreturn]] void fail(std::string text) { throw Failure{std::move(text)}; }

const Value &member(const Value &object, const char *key, Kind kind) {
  const Value *v = object.find(key);
  if (v == nullptr) fail(std::string("missing \"") + key + "\"");
  if (v->kind != kind) fail(std::string("\"") + key + "\" has the wrong type");
  return *v;
}

void closed(const Value &object, std::initializer_list<const char *> keys, const char *what) {
  if (object.kind != Kind::object) fail(std::string(what) + " is not an object");
  for (const std::string &key : object.keys)
    if (std::none_of(keys.begin(), keys.end(), [&](const char *k) { return key == k; })) fail(std::string(what) + " has an unknown member \"" + key + "\"");
}

const std::string &text(const Value &object, const char *key) { return member(object, key, Kind::string).text; }

// Canonical lowercase hexadecimal: "0x0" or "0x" followed by up to eight digits without a leading zero.
std::uint32_t hex(const Value &v, const char *what) {
  if (v.kind != Kind::string) fail(std::string(what) + " is not a hexadecimal string");
  const std::string &s = v.text;
  bool ok = s.size() >= 3 && s.size() <= 10 && s[0] == '0' && s[1] == 'x' && (s.size() == 3 || s[2] != '0');
  std::uint32_t value = 0;
  for (std::size_t i = 2; ok && i < s.size(); ++i) {
    char c = s[i];
    if (c >= '0' && c <= '9') value = value << 4 | static_cast<std::uint32_t>(c - '0');
    else if (c >= 'a' && c <= 'f') value = value << 4 | static_cast<std::uint32_t>(c - 'a' + 10);
    else ok = false;
  }
  if (!ok) fail(std::string(what) + " is not canonical hexadecimal (\"0x\", lowercase, no leading zero)");
  return value;
}

std::uint32_t hex(const Value &object, const char *key, const char *what) {
  const Value *v = object.find(key);
  if (v == nullptr) fail(std::string(what) + " has no \"" + key + "\"");
  return hex(*v, what);
}

std::string digest(const Value &object, const char *key) {
  const std::string &s = text(object, key);
  if (!patch::detail::is_hex64(s)) fail(std::string("\"") + key + "\" is not a lowercase SHA-256");
  return s;
}

bool id_token(const std::string &s) {
  if (s.empty() || s.size() > 32) return false;
  return std::all_of(s.begin(), s.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_'; });
}

bool iso_path(const std::string &s) {
  if (s.size() < 2 || s.size() > 255 || s[0] != '/' || s.back() == '/') return false;
  for (std::size_t i = 0; i < s.size(); ++i) {
    char c = s[i];
    bool allowed = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ';' || c == '/';
    if (!allowed || (c == '/' && i + 1 < s.size() && s[i + 1] == '/')) return false;
  }
  return true;
}

std::vector<Range> ranges(const Value &stage, const char *key) {
  std::vector<Range> out;
  const Value *list = stage.find(key);
  if (list == nullptr) return out;
  if (list->kind != Kind::array || list->items.size() > kMaxRanges) fail(std::string("\"") + key + "\" is not a bounded array");
  for (const Value &item : list->items) {
    closed(item, {"start", "length"}, key);
    Range r{hex(item, "start", key), hex(item, "length", key)};
    if (r.length == 0 || r.start > UINT32_MAX - r.length) fail(std::string("an empty or wrapping range in \"") + key + "\"");
    if (!out.empty() && r.start < out.back().start + out.back().length) fail(std::string("\"") + key + "\" is not sorted and disjoint");
    out.push_back(r);
  }
  return out;
}

Map read(const Value &doc) {
  closed(doc, {"format", "schema", "platform", "identity", "provenance", "sources", "stages", "code", "derived", "sound", "dsp", "machine"}, "the map");
  if (text(doc, "format") != "segarecomp-recompilation-map") fail("not a recompilation map");
  if (member(doc, "schema", Kind::number).number != 1) fail("unsupported schema (this product reads schema 1)");
  Map map;
  map.platform = text(doc, "platform");
  if (map.platform != "saturn") fail("unsupported platform");

  const Value &identity = member(doc, "identity", Kind::object);
  closed(identity, {"disc", "firmware"}, "\"identity\"");
  map.disc = digest(identity, "disc");
  map.firmware = digest(identity, "firmware");

  const Value &provenance = member(doc, "provenance", Kind::object);
  closed(provenance, {"tool", "tool_version", "human_reviewed", "evidence"}, "\"provenance\"");
  map.tool = text(provenance, "tool");
  map.tool_version = text(provenance, "tool_version");
  if (!patch::detail::token(map.tool, 64, true) || !patch::detail::token(map.tool_version, 64, true)) fail("\"provenance\" names an invalid tool");
  map.human_reviewed = member(provenance, "human_reviewed", Kind::boolean).flag;
  const std::string &evidence = text(provenance, "evidence");
  if (evidence == "static-proven") map.evidence = Evidence::static_proven;
  else if (evidence == "runtime-observed") map.evidence = Evidence::runtime_observed;
  else if (evidence == "decompiler-proposed") map.evidence = Evidence::decompiler_proposed;
  else if (evidence == "mixed") map.evidence = Evidence::mixed;
  else fail("unknown evidence class");

  const Value &sources = member(doc, "sources", Kind::array);
  if (sources.items.size() > kMaxSources) fail("too many sources");
  std::map<std::string, std::uint32_t> sizes;
  bool system_area = false, firmware = false;
  for (const Value &item : sources.items) {
    closed(item, {"id", "kind", "path", "size", "sha256"}, "a source");
    Source s;
    s.id = text(item, "id");
    if (!id_token(s.id)) fail("a source id is not a short lowercase token");
    const std::string &kind = text(item, "kind");
    s.size = hex(item, "size", "a source");
    s.sha256 = digest(item, "sha256");
    if (s.size == 0 || s.size > kMaxSourceBytes) fail("source \"" + s.id + "\" has an unsupported size");
    if (kind == "iso-file") {
      s.kind = SourceKind::iso_file;
      s.path = text(item, "path");
      if (!iso_path(s.path)) fail("source \"" + s.id + "\" has an invalid ISO 9660 path");
    } else {
      if (item.find("path") != nullptr) fail("source \"" + s.id + "\" has a path but is not an ISO file");
      if (kind == "system-area") {
        if (system_area || s.size > 16U * kIso9660BlockBytes) fail("an invalid or repeated system-area source");
        s.kind = SourceKind::system_area;
        system_area = true;
      } else if (kind == "firmware") {
        if (firmware || s.sha256 != map.firmware) fail("a firmware source must be unique and match the identity");
        s.kind = SourceKind::firmware;
        firmware = true;
      } else {
        fail("source \"" + s.id + "\" has an unknown kind");
      }
    }
    if (!sizes.emplace(s.id, s.size).second) fail("source \"" + s.id + "\" is declared twice");
    map.sources.push_back(std::move(s));
  }

  // Work RAM only: the low and high megabytes, through either address space.
  auto work_ram = [](std::uint32_t a, std::uint32_t n) {
    a &= 0x1fffffffU;
    return n <= 0x100000U && ((a >= 0x200000U && a - 0x200000U <= 0x100000U - n) || (a >= 0x6000000U && a - 0x6000000U <= 0x100000U - n));
  };
  if (const Value *derived = doc.find("derived")) {
    if (derived->kind != Kind::array || derived->items.size() > kMaxDerivations) fail("\"derived\" is not a bounded array");
    for (const Value &item : derived->items) {
      closed(item, {"id", "stage", "entry", "registers", "sr", "gbr", "inputs", "output", "budget", "sha256"}, "a derivation");
      Derivation d;
      d.id = text(item, "id");
      if (!id_token(d.id)) fail("a derivation id is not a short lowercase token");
      d.stage = static_cast<std::uint32_t>(member(item, "stage", Kind::number).number);
      if (member(item, "stage", Kind::number).number != d.stage || d.stage >= kMaxStages) fail("a derivation names an invalid stage");
      d.entry = hex(item, "entry", "a derivation");
      if (d.entry & 1U) fail("a derivation entry is odd");
      const Value &registers = member(item, "registers", Kind::array);
      if (registers.items.size() != 16) fail("a derivation declares sixteen registers");
      for (std::size_t i = 0; i < 16; ++i) d.registers[i] = hex(registers.items[i], "a register");
      d.sr = hex(item, "sr", "a derivation");
      d.gbr = hex(item, "gbr", "a derivation");
      if (d.sr & ~0x3f3U) fail("a derivation sr sets reserved bits");
      const Value &output = member(item, "output", Kind::object);
      closed(output, {"address", "length"}, "a derivation output");
      d.output = hex(output, "address", "a derivation output");
      d.length = hex(output, "length", "a derivation output");
      if (!d.length || ((d.output | d.length) & 3U) || !work_ram(d.output, d.length)) fail("a derivation output is not word-aligned Work RAM");
      d.budget = hex(item, "budget", "a derivation");
      if (!d.budget) fail("a derivation has no instruction budget");
      d.sha256 = digest(item, "sha256");
      const Value &inputs = member(item, "inputs", Kind::array);
      if (inputs.items.size() > kMaxInputs) fail("a derivation has too many inputs");
      std::size_t words = 0;
      std::vector<std::pair<std::uint32_t, std::uint32_t>> spans;
      for (const Value &in : inputs.items) {
        Input input;
        if (in.kind == Kind::object && in.find("words") != nullptr) {
          closed(in, {"address", "words"}, "a derivation input");
          input.address = hex(in, "address", "a derivation input");
          const Value &list = member(in, "words", Kind::array);
          if (list.items.empty()) fail("an empty derivation input");
          for (const Value &w : list.items) input.words.push_back(hex(w, "an input word"));
          words += input.words.size();
          input.length = static_cast<std::uint32_t>(input.words.size() * 4);
        } else {
          closed(in, {"address", "source", "offset", "length"}, "a derivation input");
          input.address = hex(in, "address", "a derivation input");
          input.source = text(in, "source");
          input.offset = hex(in, "offset", "a derivation input");
          input.length = hex(in, "length", "a derivation input");
          auto found = sizes.find(input.source);
          if (found == sizes.end()) fail("a derivation input names an undeclared source");
          if (!input.length || input.offset > found->second || input.length > found->second - input.offset) fail("a derivation input lies outside its source");
        }
        if (words > kMaxWords) fail("a derivation has too many input words");
        if ((input.address & 3U) || !work_ram(input.address, input.length)) fail("a derivation input is not word-aligned Work RAM");
        std::uint32_t a = input.address & 0x1fffffffU;
        for (auto [b, n] : spans)
          if (a < b + n && b < a + input.length) fail("derivation inputs overlap");
        spans.push_back({a, input.length});
        d.inputs.push_back(std::move(input));
      }
      if (!sizes.emplace(d.id, d.length).second) fail("derived source \"" + d.id + "\" reuses an id");
      map.derived.push_back(std::move(d));
    }
  }

  if (const Value *code = doc.find("code")) {
    if (code->kind != Kind::array || code->items.size() > kMaxSources) fail("\"code\" is not a bounded array");
    for (const Value &item : code->items) {
      closed(item, {"source", "roots"}, "a code entry");
      Code entry;
      entry.source = text(item, "source");
      auto found = sizes.find(entry.source);
      if (found == sizes.end()) fail("a code entry names an undeclared source");
      for (const Code &prior : map.code)
        if (prior.source == entry.source) fail("a source has two code entries");
      const Value &roots = member(item, "roots", Kind::array);
      if (roots.items.empty() || roots.items.size() > kMaxRoots) fail("a code entry has one to 131072 roots");
      for (const Value &root : roots.items) {
        std::uint32_t offset = hex(root, "a code root");
        if (offset >= found->second || (offset & 1U)) fail("a code root lies outside its source or is odd");
        if (!entry.roots.empty() && offset <= entry.roots.back()) fail("code roots are not sorted and unique");
        entry.roots.push_back(offset);
      }
      map.code.push_back(std::move(entry));
    }
  }

  auto range_of = [&](const Value &item, const char *what, std::string &source, std::uint32_t &offset, std::uint32_t &length) {
    source = text(item, "source");
    offset = hex(item, "offset", what);
    length = hex(item, "length", what);
    auto found = sizes.find(source);
    if (found == sizes.end()) fail(std::string(what) + " names an undeclared source");
    if (!length || offset > found->second || length > found->second - offset) fail(std::string(what) + " is empty or lies outside its source");
  };
  if (const Value *sound = doc.find("sound")) {
    if (sound->kind != Kind::array || sound->items.size() > kMaxPrograms) fail("\"sound\" is not an array of at most eight programs");
    for (const Value &item : sound->items) {
      closed(item, {"segments", "roots", "variants"}, "a sound program");
      SoundProgram program;
      const Value &segments = member(item, "segments", Kind::array);
      if (segments.items.empty() || segments.items.size() > kMaxRanges) fail("a sound program has one to 4096 segments");
      std::uint32_t end = 0;
      std::size_t words = 0;
      for (const Value &seg : segments.items) {
        Placement p;
        if (seg.kind == Kind::object && seg.find("words") != nullptr) {
          closed(seg, {"address", "words"}, "a sound segment");
          for (const Value &w : member(seg, "words", Kind::array).items) p.words.push_back(hex(w, "a sound word"));
          words += p.words.size();
          if (p.words.empty() || words > kMaxSoundWords) fail("a sound program has at most 64 literal words");
          p.length = static_cast<std::uint32_t>(p.words.size() * 4);
        } else {
          closed(seg, {"address", "source", "offset", "length"}, "a sound segment");
          range_of(seg, "a sound segment", p.source, p.offset, p.length);
        }
        p.address = hex(seg, "address", "a sound segment");
        if (p.address < end || p.address > kSoundRamBytes || p.length > kSoundRamBytes - p.address) fail("sound segments are not sorted, disjoint and inside sound RAM");
        end = p.address + p.length;
        program.segments.push_back(std::move(p));
      }
      const Value &roots = member(item, "roots", Kind::array);
      if (roots.items.size() > kMaxRanges) fail("a sound program has at most 4096 roots");
      for (const Value &root : roots.items) {
        std::uint32_t pc = hex(root, "a sound root");
        if (pc < 8 || pc >= kSoundRamBytes || (pc & 1U)) fail("a sound root is odd or outside sound RAM");
        if (!program.roots.empty() && pc <= program.roots.back()) fail("sound roots are not sorted and unique");
        program.roots.push_back(pc);
      }
      if (const Value *variants = item.find("variants")) {
        if (variants->kind != Kind::array || variants->items.size() > kMaxVariants) fail("a sound program has at most 16 operand variants");
        for (const Value &v : variants->items) {
          closed(v, {"address", "values"}, "an operand variant");
          OperandVariant variant;
          variant.address = hex(v, "address", "an operand variant");
          if (variant.address < 8 || variant.address > kSoundRamBytes - 2 || (variant.address & 1U) || (!program.variants.empty() && variant.address <= program.variants.back().address)) fail("operand variants are not even, sorted and inside sound RAM");
          const Value &values = member(v, "values", Kind::array);
          if (values.items.empty() || values.items.size() > kMaxVariants) fail("an operand variant has one to 16 values");
          for (const Value &w : values.items) {
            variant.values.push_back(hex(w, "an operand value"));
            if (variant.values.back() > 0xffffU || (variant.values.size() > 1 && variant.values[variant.values.size() - 2] >= variant.values.back())) fail("operand values are not sorted, unique 16-bit words");
          }
          program.variants.push_back(std::move(variant));
        }
      }
      map.sound.push_back(std::move(program));
    }
  }
  if (const Value *machine = doc.find("machine")) {
    closed(*machine, {"region", "va2_low_mirror", "defer_slot_irq"}, "\"machine\"");
    map.machine.region = hex(*machine, "region", "the machine region");
    if (!map.machine.region || map.machine.region > 15) fail("the machine region is not 0x1 to 0xf");
    if (machine->find("va2_low_mirror") != nullptr) map.machine.va2_low_mirror = member(*machine, "va2_low_mirror", Kind::boolean).flag;
    if (machine->find("defer_slot_irq") != nullptr) map.machine.defer_slot_irq = member(*machine, "defer_slot_irq", Kind::boolean).flag;
  }
  if (const Value *dsp = doc.find("dsp")) {
    if (dsp->kind != Kind::array || dsp->items.size() > kMaxPrograms) fail("\"dsp\" is not an array of at most eight programs");
    for (const Value &item : dsp->items) {
      closed(item, {"source", "offset", "length", "reserved_x"}, "a DSP program");
      DspProgram program;
      range_of(item, "a DSP program", program.source, program.offset, program.length);
      if (program.length > 1024 || (program.length & 3U)) fail("a DSP program is 1 to 256 words");
      if (item.find("reserved_x") != nullptr) program.reserved_x = member(item, "reserved_x", Kind::boolean).flag;
      map.dsp.push_back(std::move(program));
    }
  }

  const Value &stages = member(doc, "stages", Kind::array);
  if (stages.items.empty() || stages.items.size() > kMaxStages) fail("a map has one to eight stages");
  for (const Value &item : stages.items) {
    closed(item, {"entry", "images", "roots", "calls", "tables"}, "a stage");
    Stage stage;
    if (const Value *entry = item.find("entry")) stage.entry = hex(*entry, "a stage entry");
    if (map.stages.empty() == stage.entry.has_value()) fail("only every stage after the first has an entry");
    const Value &images = member(item, "images", Kind::array);
    if (images.items.size() > kMaxImages) fail("a stage has too many images");
    for (const Value &image_value : images.items) {
      closed(image_value, {"base", "segments", "sha256"}, "an image");
      Image image;
      image.base = hex(image_value, "base", "an image");
      image.sha256 = digest(image_value, "sha256");
      const Value &segments = member(image_value, "segments", Kind::array);
      if (segments.items.empty() || segments.items.size() > kMaxSegments) fail("an image has one to 65536 segments");
      std::uint64_t total = 0;
      for (const Value &seg : segments.items) {
        Segment segment;
        if (seg.kind == Kind::object && seg.find("zero") != nullptr) {
          closed(seg, {"zero"}, "a zero segment");
          segment.kind = SegmentKind::zero;
          segment.length = hex(seg.at("zero"), "a zero segment");
        } else {
          closed(seg, {"source", "offset", "length"}, "a segment");
          segment.source = text(seg, "source");
          segment.offset = hex(seg, "offset", "a segment");
          segment.length = hex(seg, "length", "a segment");
          auto found = sizes.find(segment.source);
          if (found == sizes.end()) fail("a segment names an undeclared source");
          if (segment.offset > found->second || segment.length > found->second - segment.offset) fail("a segment lies outside its source");
        }
        if (segment.length == 0) fail("an empty segment");
        total += segment.length;
        image.segments.push_back(std::move(segment));
      }
      if (total > kMaxSourceBytes || image.base > UINT32_MAX - total) fail("an image is too large or wraps");
      stage.images.push_back(std::move(image));
    }
    if (const Value *roots = item.find("roots")) {
      if (roots->kind != Kind::array || roots->items.size() > kMaxRoots) fail("\"roots\" is not a bounded array");
      for (const Value &root : roots->items) {
        std::uint32_t pc = hex(root, "a root");
        if (!stage.roots.empty() && pc <= stage.roots.back()) fail("\"roots\" is not sorted and unique");
        stage.roots.push_back(pc);
      }
    }
    stage.calls = ranges(item, "calls");
    stage.tables = ranges(item, "tables");
    map.stages.push_back(std::move(stage));
  }
  for (const Derivation &d : map.derived)
    if (d.stage >= map.stages.size()) fail("a derivation names an undeclared stage");
  return map;
}

}  // namespace

ParseResult parse(std::string_view text) {
  ParseResult result;
  if (text.size() > kMaxMapBytes) {
    result.error = "the map is larger than 16 MiB";
    return result;
  }
  patch::detail::JsonLimits limits;
  limits.max_items = kMaxRoots;
  limits.max_members = 16;
  limits.max_string = 255;
  limits.max_depth = 8;
  limits.allow_booleans = true;
  Value doc;
  std::string error;
  if (!patch::detail::parse_json(text, limits, doc, error)) {
    result.error = error.empty() ? "the map is not valid JSON within its limits" : error;
    return result;
  }
  try {
    result.map = read(doc);
  } catch (const Failure &f) {
    result.error = f.text;
  }
  return result;
}

ResolveResult resolve(const Map &map, const Media &media) {
  ResolveResult result;
  auto refuse = [&](std::string text) {
    result.stages.clear();
    result.error = std::move(text);
    return result;
  };
  if (media.track.empty() || media.track.size() % kIso9660BlockBytes) return refuse("the data track is not whole 2048-byte blocks");
  if (sha256_hex(media.track) != map.disc) return refuse("the disc is not the one this map describes");
  if (sha256_hex(media.firmware) != map.firmware) return refuse("the firmware is not the one this map describes");

  const auto blocks = static_cast<std::uint32_t>(media.track.size() / kIso9660BlockBytes);
  Iso9660BlockReader read = [&](std::uint32_t block, std::span<std::uint8_t, kIso9660BlockBytes> out) {
    if (block >= blocks) return false;
    std::copy_n(media.track.begin() + static_cast<std::ptrdiff_t>(block) * kIso9660BlockBytes, kIso9660BlockBytes, out.begin());
    return true;
  };
  std::optional<Iso9660Volume> volume;
  std::map<std::string, std::vector<std::uint8_t>> bytes;
  std::map<std::string, std::uint64_t> in_track;
  for (const Source &source : map.sources) {
    std::vector<std::uint8_t> data;
    switch (source.kind) {
      case SourceKind::firmware:
        data.assign(media.firmware.begin(), media.firmware.end());
        break;
      case SourceKind::system_area:
        if (source.size > media.track.size()) return refuse("the system area is larger than the disc");
        data.assign(media.track.begin(), media.track.begin() + source.size);
        in_track[source.id] = 0;
        break;
      case SourceKind::iso_file: {
        if (!volume) {
          // Mixed-mode pressings may count the audio tracks in the volume; every block the
          // lookup reads, and every file extent below, must still lie inside the data track.
          auto found = read_iso9660_volume(read, kMaxVolumeBlocks);
          if (!found.volume) return refuse("the disc has no readable ISO 9660 volume");
          volume = found.volume;
        }
        auto extent = lookup_iso9660_file(read, *volume, source.path);
        if (!extent.extent) return refuse("the disc has no file " + source.path);
        auto [block, size] = *extent.extent;
        if (size != source.size || block >= blocks || (size + 2047ULL) / 2048 > blocks - block)
          return refuse("file " + source.path + " has another size or lies outside the track");
        auto first = media.track.begin() + static_cast<std::ptrdiff_t>(block) * kIso9660BlockBytes;
        data.assign(first, first + size);
        in_track[source.id] = std::uint64_t{block} * kIso9660BlockBytes;
        break;
      }
    }
    if (data.size() != source.size || sha256_hex(data) != source.sha256) return refuse("source \"" + source.id + "\" differs from the map");
    bytes.emplace(source.id, std::move(data));
  }
  // A derivation's inputs come from declared sources or words; its output is usable only when supplied.
  std::map<std::string, bool> missing;
  for (const Derivation &d : map.derived) {
    auto &out = result.derived.emplace_back();
    for (const Input &input : d.inputs) {
      std::vector<std::uint8_t> data;
      if (input.source.empty()) {
        for (std::uint32_t w : input.words)
          for (int shift = 24; shift >= 0; shift -= 8) data.push_back(static_cast<std::uint8_t>(w >> shift));
      } else {
        auto found = bytes.find(input.source);
        if (found == bytes.end()) return refuse("derivation \"" + d.id + "\" reads a derived source");
        data.assign(found->second.begin() + input.offset, found->second.begin() + input.offset + input.length);
      }
      out.inputs.push_back({input.address, std::move(data)});
    }
    for (const auto &blob : media.derived)
      if (blob.size() == d.length && sha256_hex(blob) == d.sha256) {
        bytes.emplace(d.id, std::vector<std::uint8_t>(blob.begin(), blob.end()));
        out.available = true;
        break;
      }
    if (!out.available) missing[d.id] = true;
  }
  for (const Code &code : map.code) {
    result.code.push_back(missing.count(code.source) ? std::vector<std::uint8_t>{} : bytes.at(code.source));
    const auto at = in_track.find(code.source);
    result.code_track.push_back(at == in_track.end() ? std::nullopt : std::optional(at->second));
  }
  for (const SoundProgram &program : map.sound) {
    auto &image = result.sound.emplace_back();
    if (std::any_of(program.segments.begin(), program.segments.end(), [&](const Placement &p) { return missing.count(p.source) != 0; })) continue;
    image.resize(kSoundRamBytes);
    for (const Placement &p : program.segments) {
      if (!p.source.empty()) std::copy_n(bytes.at(p.source).begin() + p.offset, p.length, image.begin() + p.address);
      for (std::size_t i = 0; i < p.length && p.source.empty(); ++i) image[p.address + i] = static_cast<std::uint8_t>(p.words[i / 4] >> (24 - 8 * (i % 4)));
    }
  }
  for (const DspProgram &program : map.dsp) {
    auto &words = result.dsp.emplace_back();
    if (missing.count(program.source)) continue;
    auto first = bytes.at(program.source).begin() + program.offset;
    words.assign(first, first + program.length);
  }
  for (const Stage &stage : map.stages) {
    auto &out = result.stages.emplace_back();
    for (const Image &image : stage.images) {
      ResolvedImage resolved{image.base, 0, {}, false, {}};
      for (const Segment &segment : image.segments) {
        resolved.size += segment.length;
        if (segment.kind == SegmentKind::source && missing.count(segment.source)) resolved.pending = true;
      }
      if (!resolved.pending) {
        for (const Segment &segment : image.segments) {
          if (segment.kind == SegmentKind::zero) {
            resolved.bytes.insert(resolved.bytes.end(), segment.length, 0);
          } else {
            const auto &data = bytes.at(segment.source);
            auto first = data.begin() + segment.offset;
            resolved.bytes.insert(resolved.bytes.end(), first, first + segment.length);
          }
        }
        if (sha256_hex(resolved.bytes) != image.sha256) return refuse("an image composed from the disc differs from the map");
      }
      if (image.segments.size() == 1 && image.segments[0].kind == SegmentKind::source) {
        auto source = std::find_if(map.sources.begin(), map.sources.end(), [&](const Source &s) { return s.id == image.segments[0].source; });
        if (source != map.sources.end() && source->kind == SourceKind::firmware) resolved.firmware_offset = image.segments[0].offset;
      }
      out.push_back(std::move(resolved));
    }
  }
  return result;
}

}  // namespace segarecomp::recomp_map
