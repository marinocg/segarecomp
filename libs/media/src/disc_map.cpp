#include "segarecomp/disc_map.hpp"

#include <array>
#include <map>
#include <set>

#include "recomp_map_reader.hpp"
#include "segarecomp/sha256.hpp"

namespace segarecomp::disc_map {
namespace {

using namespace recomp_map_reader;

constexpr std::size_t kMaxFiles = 4096;
constexpr std::uint32_t kMaxFileBytes = 0x1000000;

Map read(const Value &doc) {
  if (text(doc, "platform") != "sega-cd") fail("this is not a map of a Sega CD disc");
  closed(doc, {"format", "schema", "platform", "identity", "provenance", "sources", "code"}, "the map");
  Map map;
  const Value &identity = member(doc, "identity", Kind::object);
  closed(identity, {"disc"}, "\"identity\"");
  map.disc = digest(identity, "disc");
  const Provenance p = provenance(doc);
  map.tool = p.tool;
  map.tool_version = p.tool_version;
  map.evidence = p.evidence;
  map.human_reviewed = p.human_reviewed;

  const Value &sources = member(doc, "sources", Kind::array);
  if (sources.items.empty() || sources.items.size() > kMaxFiles) fail("a disc map has one to 4096 sources");
  std::map<std::string, std::size_t> ids;
  std::set<std::string> digests;
  for (const Value &source : sources.items) {
    closed(source, {"id", "kind", "size", "sha256"}, "a source");
    const std::string id = text(source, "id");
    if (!id_token(id)) fail("a source id is not a short lowercase token");
    if (text(source, "kind") != "disc-file") fail("source \"" + id + "\" is not a disc file");
    File file;
    file.size = hex(source, "size", "a source");
    file.sha256 = digest(source, "sha256");
    if (file.size < 2 || file.size > kMaxFileBytes) fail("source \"" + id + "\" has an unsupported size");
    if (!ids.emplace(id, map.files.size()).second || !digests.insert(file.sha256).second) fail("source \"" + id + "\" is declared twice");
    map.files.push_back(std::move(file));
  }

  const Value &code = member(doc, "code", Kind::array);
  if (code.items.size() > map.files.size()) fail("more code entries than sources");
  std::size_t total = 0;
  for (const Value &entry : code.items) {
    closed(entry, {"source", "ranges"}, "a code entry");
    const auto found = ids.find(text(entry, "source"));
    if (found == ids.end()) fail("a code entry names an undeclared source");
    File &file = map.files[found->second];
    if (!file.ranges.empty()) fail("a source has two code entries");
    const Value &ranges = member(entry, "ranges", Kind::array);
    if (ranges.items.empty()) fail("a code entry has no range");
    total += ranges.items.size();
    if (total > kMaxRoots) fail("a disc map has at most 131072 ranges");
    for (const Value &range : ranges.items) {
      if (range.kind != Kind::array || range.items.size() != 2) fail("a range is a pair of offsets");
      const std::uint32_t begin = hex(range.items[0], "a range start"), end = hex(range.items[1], "a range end");
      if (begin >= end || end > file.size || ((begin | end) & 1U) != 0U) fail("a range lies outside its source, is empty or is odd");
      if (!file.ranges.empty() && begin < file.ranges.back().second) fail("ranges are not sorted and disjoint");
      file.ranges.emplace_back(begin, end);
    }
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

std::string data_track_digest(const DiscImage &disc) {
  if (disc.tracks().empty() || disc.tracks().front().type == DiscTrackType::audio) return {};
  const DiscTrack &track = disc.tracks().front();
  Sha256Stream hash;
  std::array<std::uint8_t, kDiscUserBytes> block{};
  for (std::uint32_t i = 0; i < track.sector_count; ++i) {
    if (disc.read_user_data(track.first_lba + i, block) != DiscError::none) return {};
    hash.update(block);
  }
  return hash.finish_hex();
}

}  // namespace segarecomp::disc_map
