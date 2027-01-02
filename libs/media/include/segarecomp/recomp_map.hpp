#pragma once

// Recompilation map (ADR 0384, docs/product/recompilation-map.md): the byte-free description of where a title's
// executable images come from and which code they hold. A map names content only by source, offset, length and
// SHA-256; the bytes are always rebuilt from the player's own disc and firmware, and every image digest is
// checked before any code is generated. A map carries no executable authority of its own: the platform's
// producer admits every root again and the generated bodies still verify the live bytes at their PC.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace segarecomp::recomp_map {

inline constexpr std::size_t kMaxMapBytes = std::size_t{16} << 20U;   // for callers that read the file; the reader enforces the shared limit
inline constexpr std::size_t kMaxSources = 4096;
inline constexpr std::size_t kMaxDiscs = 8;    // of one game
inline constexpr std::size_t kMaxStages = 8;
inline constexpr std::size_t kMaxImages = 4096;   // per stage
inline constexpr std::size_t kMaxSegments = 65536;  // per image
inline constexpr std::size_t kMaxRoots = 131072;  // per stage
inline constexpr std::size_t kMaxRanges = 4096;   // calls or tables, per stage
inline constexpr std::uint32_t kMaxSourceBytes = 1U << 20;  // larger than any image the target can hold
inline constexpr std::size_t kMaxDerivations = 64;
inline constexpr std::size_t kMaxInputs = 64;     // per derivation
inline constexpr std::size_t kMaxVariants = 16;    // rewritten words of a sound program, and values of one word
inline constexpr std::size_t kMaxCodeVariants = 256;   // rewritten words of a code entry
inline constexpr std::size_t kMaxPrograms = 8;    // sound programs, and DSP programs
inline constexpr std::size_t kMaxSoundWords = 64;   // literal words, per sound program
inline constexpr std::uint32_t kSoundRamBytes = 512U * 1024U;
inline constexpr std::size_t kMaxWords = 4096;    // literal input words, per derivation

enum class SourceKind { iso_file, system_area, firmware };

struct Source {
  std::string id;
  SourceKind kind{};
  std::string path;  // iso_file only: absolute ISO 9660 path as recorded, e.g. "/A.BIN;1"
  std::uint32_t size{};
  std::string sha256;  // of the whole source
  std::uint32_t disc{1};  // which disc of the game holds it; not for the firmware
};

enum class SegmentKind { source, zero };

struct Segment {
  SegmentKind kind{};
  std::string source;  // SegmentKind::source only: a declared or derived source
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

// A word a program rewrites in its own code: every value it takes beside the placed one.
struct OperandVariant {
  std::uint32_t address{};
  std::vector<std::uint32_t> values;  // 16-bit, sorted and unique
};

// A comparison with the edge of the screen, or a multiplication by it (ADR 0401). For a wider picture the register reads there, and only there, as
// its value plus `scale` times the dots shown beside the picture on one side.
struct ScreenEdge {
  std::uint32_t offset{};
  std::uint8_t reg{};
  std::int32_t scale{};
  std::uint32_t per{1}; // dots a step stands for: a program that counts blocks of the map (ADR 0404)
};

// Position-independent code of one source (ADR 0385): the source is compiled
// without a guest base from these offsets and bound at run time wherever live
// memory is an exact copy of it. Data of the source is never compiled.
struct Code {
  std::string source;
  std::vector<std::uint32_t> roots;  // source offsets, sorted and unique
  // Instruction words the title rewrites in this code; `address` is a source offset.
  std::vector<OperandVariant> variants;
  std::vector<ScreenEdge> wide;  // sorted by offset
};

// Bytes the guest computes before running them (ADR 0386): one isolated call of
// compiled code on a blank machine with only the firmware, the declared inputs and
// its own writes. Any device access or read of undeclared memory refuses it. The
// output is a source named `id`, checked against `sha256`.
struct Input {
  std::uint32_t address{};
  std::string source;  // a declared source range, or empty for literal words
  std::uint32_t offset{}, length{};
  std::vector<std::uint32_t> words;  // big-endian 32-bit words when `source` is empty
};

struct Derivation {
  std::string id;
  std::uint32_t stage{};  // the stage whose code runs it
  std::uint32_t entry{};
  std::array<std::uint32_t, 16> registers{};
  std::uint32_t sr{}, gbr{};
  std::vector<Input> inputs;
  std::uint32_t output{}, length{};
  std::uint32_t budget{};  // instructions
  std::string sha256;      // of the output
};

// A program of the sound processor (ADR 0387): what the guest uploads to sound RAM, by source. The rest
// of the image is zero. `roots` are the targets of its computed jumps; its reset vector is always a root.
struct Placement {
  std::uint32_t address{};
  std::string source;  // a declared or derived source range, or empty for literal words
  std::uint32_t offset{}, length{};
  std::vector<std::uint32_t> words;  // what the guest writes itself: a reset vector, or no-operation patches; never code of the title
};

struct SoundProgram {
  std::vector<Placement> segments;   // sorted, disjoint, inside sound RAM
  std::vector<OperandVariant> variants;  // sorted by address
  std::vector<std::uint32_t> roots;  // even, sorted and unique
};

// A program of the SCU DSP (ADR 0387): 1 to 256 32-bit words of a source.
struct DspProgram {
  std::string source;
  std::uint32_t offset{}, length{};
  bool reserved_x{};  // the program uses the reserved X-bus selector, taken to leave P unchanged (not hardware-qualified)
};

// The console the title is run on: the area it reports, and the runtime's two opt-in assumptions (neither is
// hardware-qualified) when the title needs them.
// Where the title keeps the room it shows (ADR 0434): 16-bit numbers in work RAM, in dots.
struct Room {
  std::uint32_t layer{}; // the scroll screen that shows it, 0 to 3
  std::uint32_t position{}, left{}, right{};
};

struct Machine {
  std::uint32_t region{};  // SMPC area code, 1 to 15; 0 = not stated
  bool va2_low_mirror{}, defer_slot_irq{};
  bool analog_pad{}; // the title reads the 3D Control Pad
  bool ram_cartridge{}; // the title uses the 4 MiB Extended RAM Cartridge
  std::uint32_t side{}; // dots beside the picture the title can fill at most; 0 = not stated
  std::optional<Room> room; // what lies beyond its ends is not shown beside the picture
};

enum class Evidence { static_proven, runtime_observed, decompiler_proposed, mixed };

struct Map {
  std::string platform;  // "saturn"
  std::string disc;      // SHA-256 of the data track's 2048-byte user blocks
  std::vector<std::string> discs;  // the same of the game's second and later discs, in order (ADR 0433)
  std::string firmware;  // SHA-256 of the firmware image the stages were produced for
  std::string tool, tool_version;
  bool human_reviewed{};
  Evidence evidence{};
  std::vector<Source> sources;
  std::vector<Stage> stages;
  std::vector<Code> code;
  std::vector<Derivation> derived;
  std::vector<SoundProgram> sound;
  std::vector<DspProgram> dsp;
  Machine machine;
};

struct ParseResult {
  std::optional<Map> map;
  std::string error;  // empty on success
};

// Parses and structurally validates a map document. Every refusal is a readable error; nothing is guessed.
[[nodiscard]] ParseResult parse(std::string_view text);

// The inputs a map is resolved against: the data track as 2048-byte user blocks, the firmware image and
// the outputs of derivations run so far (each matched by its digest).
struct Media {
  std::span<const std::uint8_t> track;
  std::span<const std::uint8_t> firmware;
  std::vector<std::span<const std::uint8_t>> derived;
  std::vector<std::span<const std::uint8_t>> discs;  // the data tracks of Map::discs
};

struct ResolvedDerivation {
  std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> inputs;  // address, bytes
  bool available{};  // its output was supplied
};

struct ResolvedImage {
  std::uint32_t base{}, size{};
  // Set when the image is exactly one firmware segment: a projection of the firmware image itself.
  std::optional<std::uint32_t> firmware_offset;
  // An image that uses a derived source whose output was not supplied. It is not compiled yet; the
  // derivation run of the program built without it supplies the bytes.
  bool pending{};
  std::vector<std::uint8_t> bytes;
};

struct ResolveResult {
  std::vector<std::vector<ResolvedImage>> stages;  // parallel to Map::stages
  std::vector<std::vector<std::uint8_t>> code;     // the bytes of each Map::code source, empty while pending
  std::vector<std::optional<std::uint64_t>> code_track;  // where a code source that is a file or the system area of the first disc lies in its data track
  std::vector<std::vector<std::uint8_t>> sound;    // each Map::sound program as a whole sound RAM image, empty while pending
  std::vector<std::vector<std::uint8_t>> dsp;      // the words of each Map::dsp program, empty while pending
  std::vector<ResolvedDerivation> derived;          // parallel to Map::derived
  std::string error;
};

// The same map for a disc whose files were edited by verified mods (ADR 0435): `text` with the digests of the track, of every changed file and of every image composed of them replaced. `original` resolves `map`;
// `edited` is its first disc's track afterwards. Nothing but digests changes, so every offset of the map must still mean what it did: a mod edits data, and code it edits is compiled as edited.
struct Retargeted {
  std::string text, error;
};
[[nodiscard]] Retargeted retarget(std::string_view text, const Map &map, const Media &original, std::span<const std::uint8_t> edited);

// Checks both identities, locates every source, checks every source digest and size, composes every image and
// checks its digest. Fails closed on the first mismatch.
[[nodiscard]] ResolveResult resolve(const Map &map, const Media &media);

}  // namespace segarecomp::recomp_map
