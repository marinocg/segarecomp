#include "segarecomp/dreamcast_map.hpp"

#include <charconv>

#include "recomp_map_reader.hpp"

namespace segarecomp::dreamcast_map {
namespace {

using namespace recomp_map_reader;

constexpr std::size_t kMaxCopies = 256;
constexpr std::uint32_t kMainMemory = 0x8c000000U, kMainBytes = 0x1000000U, kSoundBytes = 0x200000U, kLargestFile = 0xff0000U, kPage = 0x400U;

File file(const Value &v) {
  closed(v, {"id", "kind", "path", "size", "sha256"}, "a source");
  File f{text(v, "id"), text(v, "path"), hex(v, "size", "a source"), digest(v, "sha256")};
  if (!id_token(f.id) || text(v, "kind") != "iso-file") fail("a source is not a file of the disc");
  const bool plain = std::all_of(f.path.begin(), f.path.end(), [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || std::string_view("/._-;!").find(c) != std::string_view::npos; });
  if (f.path.size() < 2 || f.path[0] != '/' || !plain) fail("a source has an invalid path");
  if (f.size == 0 || f.size > kLargestFile) fail("a source has an unsupported size");
  return f;
}

bool inside(std::uint32_t at, std::uint32_t start, std::uint32_t length) { return at >= start && at - start < length; }

Map read(const Value &doc) {
  Map map;
  if (text(doc, "platform") != "dreamcast") fail("this is not a map of a Dreamcast disc");
  closed(doc, {"format", "schema", "platform", "identity", "provenance", "sources", "main", "sound"}, "the map");
  const Value &identity = member(doc, "identity", Kind::object);
  closed(identity, {"disc"}, "\"identity\"");
  map.disc = digest(identity, "disc");
  const Provenance p = provenance(doc);
  map.tool = p.tool, map.tool_version = p.tool_version, map.evidence = p.evidence, map.human_reviewed = p.human_reviewed;

  std::vector<File> files;
  for (const Value &v : member(doc, "sources", Kind::array).items) {
    files.push_back(file(v));
    if (files.size() > 2 || (files.size() == 2 && (files[0].id == files[1].id || files[0].path == files[1].path))) fail("the sources are the program and, if there is one, the sound driver");
  }
  std::size_t used = 0;
  const auto named = [&](const Value &v) {
    const std::string &id = text(v, "source");
    for (const File &f : files)
      if (f.id == id) return ++used, f;
    fail("an entry names an unknown source");
  };

  const auto &main = member(doc, "main", Kind::array).items;
  if (main.size() != 1) fail("a disc has one boot program");
  closed(main[0], {"source", "address", "roots", "copies"}, "the main entry");
  map.program = named(main[0]);
  const std::uint32_t size = map.program.size;
  if (hex(main[0], "address", "the main address") != kProgramAddress) fail("the boot program is loaded at 0x8c010000");
  const auto &copies = member(main[0], "copies", Kind::array).items;
  if (copies.size() > kMaxCopies) fail("too many copies");
  for (const Value &v : copies) {
    closed(v, {"address", "offset", "length"}, "a copy");
    const Copy c{hex(v, "address", "a copy's address"), hex(v, "offset", "a copy's offset"), hex(v, "length", "a copy's length")};
    if (((c.address | c.offset | c.length) & 3U) != 0U || c.length == 0 || c.offset > size || c.length > size - c.offset) fail("a copy is empty, odd or outside the program");
    if (c.address < kMainMemory || c.length > kMainBytes || c.address - kMainMemory > kMainBytes - c.length) fail("a copy lies outside main memory");
    if (c.address < kProgramAddress + size && kProgramAddress < c.address + c.length) fail("a copy lies over the program");
    if (!map.copies.empty() && c.address < map.copies.back().address + map.copies.back().length) fail("copies are not sorted or overlap");
    map.copies.push_back(c);
  }
  for (const Value &v : member(main[0], "roots", Kind::array).items) {
    const std::uint32_t at = hex(v, "a root");
    const bool known = inside(at, kProgramAddress, size) || std::any_of(map.copies.begin(), map.copies.end(), [&](const Copy &c) { return inside(at, c.address, c.length); });
    if ((at & 1U) != 0U || !known) fail("a root is odd or outside the program");
    if (!map.roots.empty() && at <= map.roots.back()) fail("roots are not sorted and unique");
    map.roots.push_back(at);
  }

  const auto &sound = member(doc, "sound", Kind::array).items;
  if (sound.size() > 1) fail("a disc has at most one sound driver");
  if (!sound.empty()) {
    closed(sound[0], {"source", "offset", "length", "address"}, "the sound entry");
    Sound s{named(sound[0]), hex(sound[0], "offset", "the sound offset"), hex(sound[0], "length", "the sound length"), hex(sound[0], "address", "the sound address")};
    if (s.length == 0 || (s.length & 3U) != 0U || s.offset > s.file.size || s.length > s.file.size - s.offset) fail("the sound driver is empty, odd or outside its file");
    if (s.address % kPage != 0 || s.length > kSoundBytes || s.address > kSoundBytes - s.length) fail("the sound driver lies outside sound memory or off a multiple of 1024");
    map.sound = std::move(s);
  }
  if (used != files.size()) fail("a source is not used");
  return map;
}

std::string number(std::uint32_t n) {
  char digits[8];
  return "\"0x" + std::string(digits, std::to_chars(digits, digits + sizeof digits, n, 16).ptr) + "\"";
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

std::string write(const Map &map) {
  const auto source = [](const File &f) { return "{\"id\":\"" + f.id + "\",\"kind\":\"iso-file\",\"path\":\"" + f.path + "\",\"size\":" + number(f.size) + ",\"sha256\":\"" + f.sha256 + "\"}"; };
  std::string out = std::string("{\"format\":\"") + kFormat + "\",\"schema\":1,\"platform\":\"dreamcast\",\"identity\":{\"disc\":\"" + map.disc + "\"},\"provenance\":{\"tool\":\"" + map.tool +
                    "\",\"tool_version\":\"" + map.tool_version + "\",\"human_reviewed\":" + (map.human_reviewed ? "true" : "false") + ",\"evidence\":\"" + map.evidence + "\"},\"sources\":[" + source(map.program);
  if (map.sound) out += "," + source(map.sound->file);
  out += "],\"main\":[{\"source\":\"" + map.program.id + "\",\"address\":" + number(kProgramAddress) + ",\"roots\":[";
  for (std::size_t k = 0; k < map.roots.size(); ++k) out += (k ? "," : "") + number(map.roots[k]);
  out += "],\"copies\":[";
  for (std::size_t k = 0; k < map.copies.size(); ++k)
    out += std::string(k ? "," : "") + "{\"address\":" + number(map.copies[k].address) + ",\"offset\":" + number(map.copies[k].offset) + ",\"length\":" + number(map.copies[k].length) + "}";
  out += "]}],\"sound\":[";
  if (map.sound) out += "{\"source\":\"" + map.sound->file.id + "\",\"offset\":" + number(map.sound->offset) + ",\"length\":" + number(map.sound->length) + ",\"address\":" + number(map.sound->address) + "}";
  return out + "]}\n";
}

}  // namespace segarecomp::dreamcast_map
