#include "segarecomp/s32x_map.hpp"

#include "recomp_map_reader.hpp"

namespace segarecomp::s32x_map {
namespace {

using namespace recomp_map_reader;

constexpr std::size_t kMaxSpaces = 256, kMaxSounds = 16, kMaxParts = 1024;
constexpr std::uint32_t kSoundBytes = 0x2000;

bool even(std::uint32_t a, std::uint32_t b) { return ((a | b) & 1U) == 0U; }

// A part of the cartridge: not empty and inside it.
void inside(const Map &map, std::uint32_t rom, std::uint32_t length, const char *what) {
  if (length == 0 || rom > map.size || length > map.size - rom) fail(std::string(what) + " lies outside the cartridge");
}

// The 68000 sees the cartridge at 0, its first 512 KiB at 0x880000 and one of its megabytes at 0x900000; anything else it runs is a copy in work RAM.
bool placed(const MainSpace &s) {
  const std::uint64_t end = std::uint64_t{s.address} + s.size;
  if (s.address >= 0xff0000U) return end <= 0x1000000U;
  if (s.address >= 0x900000U) return end <= 0xa00000U && (s.rom & 0xfffffU) == s.address - 0x900000U;
  if (s.address >= 0x880000U) return end <= 0x900000U && s.rom == s.address - 0x880000U;
  return end <= kMaxCartridgeBytes && s.rom == s.address;
}

MainSpace main_space(const Value &v, const Map &map) {
  closed(v, {"address", "offset", "length", "roots"}, "a main entry");
  MainSpace s{hex(v, "address", "a main address"), hex(v, "offset", "a main offset"), hex(v, "length", "a main length"), {}};
  inside(map, s.rom, s.size, "a main entry");
  if (!even(s.address, s.rom | s.size) || !placed(s)) fail("the 68000 does not see the cartridge where a main entry says");
  for (const Value &root : member(v, "roots", Kind::array).items) {
    const std::uint32_t at = hex(root, "a main root");
    if (at < s.address || at - s.address >= s.size || (at & 1U) != 0U) fail("a main root lies outside its entry or is odd");
    if (!s.roots.empty() && at <= s.roots.back()) fail("main roots are not sorted and unique");
    s.roots.push_back(at);
  }
  if (s.roots.empty()) fail("a main entry has no root");
  return s;
}

SubCode sub_code(const Value &v, const Map &map) {
  closed(v, {"offset", "length", "ranges", "patched"}, "a sub entry");
  SubCode s{hex(v, "offset", "a sub offset"), hex(v, "length", "a sub length"), {}, {}};
  inside(map, s.rom, s.size, "a sub entry");
  if (!even(s.rom, s.size)) fail("a sub entry is odd");
  // Offsets and lengths alternate.
  const auto &numbers = member(v, "ranges", Kind::array).items;
  if (numbers.empty() || numbers.size() % 2 != 0) fail("a sub entry has no whole ranges");
  std::uint32_t end = 0;
  for (std::size_t i = 0; i < numbers.size(); i += 2) {
    const std::uint32_t at = hex(numbers[i], "a range"), length = hex(numbers[i + 1], "a range");
    if (!even(at, length) || length == 0 || at < end || at > s.size || length > s.size - at) fail("a range is odd, empty, unsorted or outside its entry");
    s.ranges.push_back({at, length});
    end = at + length;
  }
  if (v.find("patched") != nullptr)
    for (const Value &item : member(v, "patched", Kind::array).items) {
      const std::uint32_t at = hex(item, "a patched offset");
      const bool code = std::any_of(s.ranges.begin(), s.ranges.end(), [&](const auto &r) { return at >= r.first && at - r.first < r.second; });
      if ((at & 1U) != 0U || !code) fail("a patched offset is odd or outside the ranges");
      if (!s.patched.empty() && at <= s.patched.back()) fail("patched offsets are not sorted and unique");
      s.patched.push_back(at);
    }
  return s;
}

std::vector<SoundPart> sound_image(const Value &v, const Map &map) {
  closed(v, {"parts"}, "a sound entry");
  const auto &parts = member(v, "parts", Kind::array).items;
  if (parts.empty() || parts.size() > kMaxParts) fail("a sound entry has one to 1024 parts");
  std::vector<SoundPart> out;
  std::uint32_t end = 0;
  for (const Value &part : parts) {
    closed(part, {"address", "length", "offset", "value"}, "a sound part");
    SoundPart p;
    p.address = hex(part, "address", "a sound address");
    p.length = hex(part, "length", "a sound length");
    if (p.length == 0 || p.address < end || p.address > kSoundBytes || p.length > kSoundBytes - p.address) fail("a sound part is empty, unsorted or outside the sound memory");
    end = p.address + p.length;
    if ((part.find("offset") != nullptr) == (part.find("value") != nullptr)) fail("a sound part has either an offset or a value");
    if (part.find("offset") != nullptr) {
      p.rom = hex(part, "offset", "a sound offset");
      inside(map, *p.rom, p.length, "a sound part");
    } else {
      const std::uint32_t value = hex(part, "value", "a sound value");
      if (value > 0xffU) fail("a sound value is not a byte");
      p.value = static_cast<std::uint8_t>(value);
    }
    out.push_back(p);
  }
  return out;
}

Map read(const Value &doc) {
  Map map;
  if (text(doc, "platform") != "32x") fail("this is not a map of a 32X cartridge");
  closed(doc, {"format", "schema", "platform", "identity", "provenance", "sources", "main", "jumps", "sub", "sound"}, "the map");
  const Value &identity = member(doc, "identity", Kind::object);
  closed(identity, {"cartridge"}, "\"identity\"");
  map.cartridge = digest(identity, "cartridge");
  const Provenance p = provenance(doc);
  map.tool = p.tool, map.tool_version = p.tool_version, map.evidence = p.evidence, map.human_reviewed = p.human_reviewed;

  const Value &sources = member(doc, "sources", Kind::array);
  if (sources.items.size() != 1) fail("a cartridge map has exactly one source");
  const Value &source = sources.items[0];
  closed(source, {"id", "kind", "size", "sha256"}, "a source");
  if (!id_token(text(source, "id")) || text(source, "kind") != "cartridge") fail("the source is not a cartridge");
  map.size = hex(source, "size", "a source");
  if (map.size < kMinCartridgeBytes || map.size > kMaxCartridgeBytes || (map.size & 1U) != 0U) fail("the cartridge has an unsupported size");
  if (digest(source, "sha256") != map.cartridge) fail("the source is not the cartridge the map is for");

  const auto list = [&](const char *key, std::size_t most) -> const std::vector<Value> & {
    const auto &items = member(doc, key, Kind::array).items;
    if (items.size() > most) fail(std::string("\"") + key + "\" has too many entries");
    return items;
  };
  for (const Value &v : list("main", kMaxSpaces)) map.main.push_back(main_space(v, map));
  for (const Value &v : list("sub", kMaxSpaces)) map.sub.push_back(sub_code(v, map));
  for (const Value &v : list("sound", kMaxSounds)) map.sound.push_back(sound_image(v, map));
  for (const Value &v : list("jumps", kMaxSpaces)) {
    const std::uint32_t at = hex(v, "a jump");
    if (at < 0xff0000U || at > 0xfffffaU || (at & 1U) != 0U) fail("a jump lies outside work RAM or is odd");
    if (!map.jumps.empty() && at <= map.jumps.back()) fail("jumps are not sorted and unique");
    map.jumps.push_back(at);
  }
  if (map.main.empty() || map.sub.empty()) fail("the map names no code for the 68000 or for the SH-2");
  return map;
}

}  // namespace

ParseResult parse(std::string_view source) {
  ParseResult result;
  try {
    result.map = read(document(source));
  } catch (const Failure &f) {
    result.error = f.text;
  }
  return result;
}

}  // namespace segarecomp::s32x_map
