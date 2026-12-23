#include "segarecomp/cartridge_map.hpp"

#include "recomp_map_reader.hpp"

namespace segarecomp::cartridge_map {
namespace {

using namespace recomp_map_reader;

constexpr std::uint32_t kMinCartridgeBytes = 0x200, kMaxCartridgeBytes = 0x800000;

Map read(const Value &doc) {
  Map map;
  map.platform = text(doc, "platform");
  if (map.platform != "genesis") fail("this is not a map of a Genesis cartridge");
  closed(doc, {"format", "schema", "platform", "identity", "provenance", "sources", "code"}, "the map");
  const Value &identity = member(doc, "identity", Kind::object);
  closed(identity, {"cartridge"}, "\"identity\"");
  map.cartridge = digest(identity, "cartridge");
  const Provenance p = provenance(doc);
  map.tool = p.tool;
  map.tool_version = p.tool_version;
  map.evidence = p.evidence;
  map.human_reviewed = p.human_reviewed;

  const Value &sources = member(doc, "sources", Kind::array);
  if (sources.items.size() != 1) fail("a cartridge map has exactly one source");
  const Value &source = sources.items[0];
  closed(source, {"id", "kind", "size", "sha256"}, "a source");
  const std::string id = text(source, "id");
  if (!id_token(id)) fail("a source id is not a short lowercase token");
  if (text(source, "kind") != "cartridge") fail("source \"" + id + "\" is not a cartridge");
  map.size = hex(source, "size", "a source");
  if (map.size < kMinCartridgeBytes || map.size > kMaxCartridgeBytes || (map.size & 1U) != 0U) fail("source \"" + id + "\" has an unsupported size");
  if (digest(source, "sha256") != map.cartridge) fail("source \"" + id + "\" is not the cartridge the map is for");

  const Value &code = member(doc, "code", Kind::array);
  if (code.items.size() != 1) fail("a cartridge map has exactly one code entry");
  closed(code.items[0], {"source", "roots"}, "a code entry");
  if (text(code.items[0], "source") != id) fail("a code entry names an undeclared source");
  const Value &roots = member(code.items[0], "roots", Kind::array);
  if (roots.items.empty() || roots.items.size() > kMaxRoots) fail("a code entry has one to 131072 roots");
  map.roots.reserve(roots.items.size());
  for (const Value &root : roots.items) {
    const std::uint32_t offset = hex(root, "a code root");
    if (offset >= map.size || (offset & 1U) != 0U) fail("a code root lies outside its source or is odd");
    if (!map.roots.empty() && offset <= map.roots.back()) fail("code roots are not sorted and unique");
    map.roots.push_back(offset);
  }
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

}  // namespace segarecomp::cartridge_map
