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
  closed(doc, {"format", "schema", "platform", "identity", "provenance", "sources", "stages", "code"}, "the map");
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
        } else if (seg.kind == Kind::object && seg.find("materialized") != nullptr) {
          closed(seg, {"materialized"}, "a materialized segment");
          segment.kind = SegmentKind::materialized;
          segment.length = hex(seg.at("materialized"), "a materialized segment");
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
  for (const Source &source : map.sources) {
    std::vector<std::uint8_t> data;
    switch (source.kind) {
      case SourceKind::firmware:
        data.assign(media.firmware.begin(), media.firmware.end());
        break;
      case SourceKind::system_area:
        if (source.size > media.track.size()) return refuse("the system area is larger than the disc");
        data.assign(media.track.begin(), media.track.begin() + source.size);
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
        break;
      }
    }
    if (data.size() != source.size || sha256_hex(data) != source.sha256) return refuse("source \"" + source.id + "\" differs from the map");
    bytes.emplace(source.id, std::move(data));
  }
  for (const Code &code : map.code) result.code.push_back(bytes.at(code.source));
  for (const Stage &stage : map.stages) {
    auto &out = result.stages.emplace_back();
    for (const Image &image : stage.images) {
      ResolvedImage resolved{image.base, 0, {}, false, {}};
      bool materialized = std::any_of(image.segments.begin(), image.segments.end(),
                                      [](const Segment &s) { return s.kind == SegmentKind::materialized; });
      // Without materialized segments there is exactly one composition; otherwise one per dump.
      std::size_t tries = materialized ? media.dumps.size() : 1;
      bool found = false;
      for (std::size_t dump = 0; dump < tries && !found; ++dump) {
        resolved.bytes.clear();
        bool complete = true;
        for (const Segment &segment : image.segments) {
          auto at = static_cast<std::uint32_t>(image.base + resolved.bytes.size());
          if (segment.kind == SegmentKind::zero) {
            resolved.bytes.insert(resolved.bytes.end(), segment.length, 0);
          } else if (segment.kind == SegmentKind::materialized) {
            const std::uint8_t *live = media.view ? media.view(media.dumps[dump], at, segment.length) : nullptr;
            if (live == nullptr) {
              complete = false;
              break;
            }
            resolved.bytes.insert(resolved.bytes.end(), live, live + segment.length);
          } else {
            const auto &data = bytes.at(segment.source);
            auto first = data.begin() + segment.offset;
            resolved.bytes.insert(resolved.bytes.end(), first, first + segment.length);
          }
        }
        found = complete && sha256_hex(resolved.bytes) == image.sha256;
      }
      std::uint64_t size = 0;
      for (const Segment &segment : image.segments) size += segment.length;
      resolved.size = static_cast<std::uint32_t>(size);
      if (!found) {
        if (!materialized) return refuse("an image composed from the disc differs from the map");
        resolved.bytes.clear();
        resolved.pending = true;
      }
      if (image.segments.size() == 1 && image.segments[0].kind == SegmentKind::source) {
        auto source = std::find_if(map.sources.begin(), map.sources.end(), [&](const Source &s) { return s.id == image.segments[0].source; });
        if (source->kind == SourceKind::firmware) resolved.firmware_offset = image.segments[0].offset;
      }
      out.push_back(std::move(resolved));
    }
  }
  return result;
}

}  // namespace segarecomp::recomp_map
