#pragma once

// Recompilation map (ADR 0376, docs/product/recompilation-map.md): the byte-free description of where a title's
// executable images come from and which code they hold. A map names content only by source, offset, length and
// SHA-256; the bytes are always rebuilt from the player's own disc and firmware, and every image digest is
// checked before any code is generated. A map carries no executable authority of its own: the platform's
// producer admits every root again and the generated bodies still verify the live bytes at their PC.

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace segarecomp::recomp_map {

inline constexpr std::size_t kMaxMapBytes = 16U * 1024U * 1024U;
inline constexpr std::size_t kMaxSources = 4096;
inline constexpr std::size_t kMaxStages = 8;
inline constexpr std::size_t kMaxImages = 4096;   // per stage
inline constexpr std::size_t kMaxSegments = 65536;  // per image
inline constexpr std::size_t kMaxRoots = 131072;  // per stage
inline constexpr std::size_t kMaxRanges = 4096;   // calls or tables, per stage
inline constexpr std::uint32_t kMaxSourceBytes = 1U << 20;  // larger than any image the target can hold

enum class SourceKind { iso_file, system_area, firmware };

struct Source {
  std::string id;
  SourceKind kind{};
  std::string path;  // iso_file only: absolute ISO 9660 path as recorded, e.g. "/A.BIN;1"
  std::uint32_t size{};
  std::string sha256;  // of the whole source
};

enum class SegmentKind { source, zero, materialized };

struct Segment {
  SegmentKind kind{};
  std::string source;  // SegmentKind::source only
  std::uint32_t offset{}, length{};
};

struct Image {
  std::uint32_t base{};
  std::vector<Segment> segments;
  std::string sha256;  // of the composed bytes
};

struct Range {
  std::uint32_t start{}, length{};
};

struct Stage {
  std::optional<std::uint32_t> entry;  // absent only for the first stage (reset)
  std::vector<Image> images;
  std::vector<std::uint32_t> roots;
  std::vector<Range> calls, tables;
};

// Position-independent code of one source (ADR 0377): the source is compiled
// without a guest base from these offsets and bound at run time wherever live
// memory is an exact copy of it. Data of the source is never compiled.
struct Code {
  std::string source;
  std::vector<std::uint32_t> roots;  // source offsets, sorted and unique
};

enum class Evidence { static_proven, runtime_observed, decompiler_proposed, mixed };

struct Map {
  std::string platform;  // "saturn"
  std::string disc;      // SHA-256 of the data track's 2048-byte user blocks
  std::string firmware;  // SHA-256 of the firmware image the stages were produced for
  std::string tool, tool_version;
  bool human_reviewed{};
  Evidence evidence{};
  std::vector<Source> sources;
  std::vector<Stage> stages;
  std::vector<Code> code;
};

struct ParseResult {
  std::optional<Map> map;
  std::string error;  // empty on success
};

// Parses and structurally validates a map document. Every refusal is a readable error; nothing is guessed.
[[nodiscard]] ParseResult parse(std::string_view text);

// Locates `length` bytes at guest `address` in one memory dump of a run, or returns null.
using DumpView = const std::uint8_t *(*)(std::span<const std::uint8_t> dump, std::uint32_t address, std::uint32_t length);

// The inputs a map is resolved against: the data track as 2048-byte user blocks, the firmware image and,
// for materialized segments, memory dumps of runs of the program built so far.
struct Media {
  std::span<const std::uint8_t> track;
  std::span<const std::uint8_t> firmware;
  std::vector<std::span<const std::uint8_t>> dumps;
  DumpView view = nullptr;
};

struct ResolvedImage {
  std::uint32_t base{}, size{};
  // Set when the image is exactly one firmware segment: a projection of the firmware image itself.
  std::optional<std::uint32_t> firmware_offset;
  // An image with materialized segments that no dump supplies with the declared digest. It is not compiled
  // yet; a run of the program built without it supplies the bytes.
  bool pending{};
  std::vector<std::uint8_t> bytes;
};

struct ResolveResult {
  std::vector<std::vector<ResolvedImage>> stages;  // parallel to Map::stages
  std::vector<std::vector<std::uint8_t>> code;     // the bytes of each Map::code source
  std::string error;
};

// Checks both identities, locates every source, checks every source digest and size, composes every image and
// checks its digest. Fails closed on the first mismatch.
[[nodiscard]] ResolveResult resolve(const Map &map, const Media &media);

}  // namespace segarecomp::recomp_map
