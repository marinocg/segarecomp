// SEG-144-T002: the targets and their synthetic seeds (fuzz_targets.hpp). Every target feeds ONE untrusted-input reader through its public entry point; the invariants checked on an accepted
// input are properties the product relies on, not a second parser.
#include "fuzz_targets.hpp"
#include "fuzz_zip.hpp"

#include "patch_archive.hpp"   // libs/media/src: the bounded ZIP and closed-JSON readers
#include "segarecomp/disc.hpp"
#include "segarecomp/luau_host.hpp"
#include "segarecomp/mod.hpp"
#include "segarecomp/mod_set.hpp"
#include "segarecomp/patch.hpp"
#include "segarecomp/rom.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>

namespace segarecomp::fuzz {
namespace {

bool g_accepted = false;

[[noreturn]] void fail_invariant(const char *what) {
  std::fprintf(stderr, "FUZZ INVARIANT BROKEN: %s\n", what);
  std::abort();
}
void require(bool condition, const char *what) {
  if (!condition) fail_invariant(what);
}

Bytes bytes_of(std::string_view text) { return Bytes(text.begin(), text.end()); }
std::string_view text_of(std::span<const std::uint8_t> data) { return {reinterpret_cast<const char *>(data.data()), data.size()}; }

// ---- the synthetic projects every package-shaped seed comes from: the SDK example projects (fabricated fixtures, checked in as source) ----
struct Sample {
  std::string name;
  mod::Manifest manifest;
  std::map<std::string, Bytes> files;
  Bytes package;
};
const std::vector<Sample> &samples(const std::filesystem::path &root) {
  static std::vector<Sample> out;
  static bool loaded = false;
  if (loaded) return out;
  loaded = true;
  std::vector<std::filesystem::path> dirs;
  std::error_code ec;
  for (const char *platform : {"genesis", "master-system", "sega-cd"}) {
    for (std::filesystem::recursive_directory_iterator it(root / "platforms" / platform / "sdk" / "examples", ec), end; !ec && it != end; it.increment(ec))
      if (it->path().filename() == "mod.toml") dirs.push_back(it->path().parent_path());
    ec.clear();
  }
  std::sort(dirs.begin(), dirs.end());
  for (const auto &dir : dirs) {
    mod::Checked checked = mod::check_project(dir);
    if (!checked.ok) continue;   // an example that needs a user's own digest (a template) is not a seed
    out.push_back({std::filesystem::relative(dir, root).generic_string(), checked.reread.manifest, checked.reread.files, checked.package});
  }
  return out;
}

// ---- 1. the bounded ZIP / DEFLATE reader under the strictest and the widest policy ----
bool any_name(const std::string &name) { return !name.empty() && name.size() <= 128; }
void run_archive(std::span<const std::uint8_t> data) {
  patch::detail::ZipPolicy policy;
  policy.name_ok = any_name;
  policy.max_entries = 256;
  policy.entry_limit = 1U << 20U;
  policy.manifest_limit = 64U << 10U;
  policy.total_limit = 4U << 20U;
  policy.max_ratio = 256;
  policy.fold_case_duplicates = true;
  std::map<std::string, patch::detail::ZipEntry> entries;
  std::string error;
  const char *code = nullptr;
  g_accepted = patch::detail::read_zip(data, policy, entries, error, &code);
  if (!g_accepted) return;
  std::size_t total = 0;
  for (const auto &[name, entry] : entries) {
    require(any_name(name), "an accepted entry name passed the policy");
    require(entry.data.size() == entry.usize && entry.data.size() <= policy.entry_limit, "an accepted entry has its declared, bounded size");
    total += entry.data.size();
  }
  require(entries.size() <= policy.max_entries && total <= policy.total_limit, "an accepted archive stays inside the entry and expansion limits");
}

void put16(Bytes &out, std::uint32_t v) { out.push_back(static_cast<std::uint8_t>(v)); out.push_back(static_cast<std::uint8_t>(v >> 8U)); }
void put32(Bytes &out, std::uint32_t v) { put16(out, v); put16(out, v >> 16U); }

// A raw DEFLATE stream of one final fixed-Huffman block holding literals only (RFC 1951 section 3.2.6): enough to seed the inflater's Huffman paths without a compressor.
Bytes fixed_huffman_literals(std::string_view text) {
  Bytes out;
  unsigned buffer = 0, count = 0;
  const auto bit = [&](unsigned b) {
    buffer |= (b & 1U) << count;
    if (++count == 8) { out.push_back(static_cast<std::uint8_t>(buffer)); buffer = 0; count = 0; }
  };
  const auto code = [&](unsigned value, unsigned bits) { for (unsigned i = bits; i-- > 0;) bit(value >> i); };   // Huffman codes go most significant bit first
  bit(1); bit(1); bit(0);
  for (const char c : text) {
    const unsigned v = static_cast<unsigned char>(c);
    if (v < 144) code(0x30 + v, 8); else code(0x190 + (v - 144), 9);
  }
  code(0, 7);
  if (count != 0) out.push_back(static_cast<std::uint8_t>(buffer));
  return out;
}

std::vector<Bytes> seeds_archive(const std::filesystem::path &root) {
  std::vector<Bytes> out;
  for (const Sample &s : samples(root)) out.push_back(s.package);
  const std::string text = "synthetic synthetic synthetic archive text";
  const Bytes plain = bytes_of(text);
  out.push_back(stored_zip({{"manifest.json", plain}, {"a/b.bin", plain}}));
  out.push_back(raw_zip({{"manifest.json", fixed_huffman_literals(text), 8, static_cast<std::uint32_t>(plain.size()), patch::crc32(plain)}}));
  Bytes stored_block{1};
  put16(stored_block, static_cast<std::uint32_t>(plain.size()));
  put16(stored_block, static_cast<std::uint32_t>(~plain.size()));
  stored_block.insert(stored_block.end(), plain.begin(), plain.end());
  out.push_back(raw_zip({{"manifest.json", stored_block, 8, static_cast<std::uint32_t>(plain.size()), patch::crc32(plain)}}));
  return out;
}

// An accepted schema 3 package must survive the canonical packer: re-packing its manifest and files gives a package that is accepted with an equal manifest.
void check_repack(const mod::Package &package) {
  const Bytes packed = mod::pack_package(package.manifest, package.files);
  const mod::Package again = mod::read_package(packed);
  if (!again.ok) std::fprintf(stderr, "re-pack refused: %s %s\n", again.rejection.code.c_str(), again.rejection.message.c_str());
  require(again.ok, "the canonical re-pack of an accepted package is accepted");
  require(again.manifest == package.manifest, "the canonical re-pack keeps the manifest");
  require(again.content_digest == package.content_digest, "the canonical re-pack keeps the content digest");
}

// What the product does with an accepted package before any compiler or guest sees it.
void use_package(const mod::Package &package) {
  (void)mod::trust_class(package.manifest);
  (void)mod::check_adapter(package.manifest);
  if (const mod::Adapter *adapter = mod::find_adapter(package.manifest.platform)) (void)mod::check_native_sources(package.manifest, package.files, *adapter);
  (void)mod::check_audio_interface(package.manifest);
}

// ---- 2. the schema 3 package reader (archive + manifest + payloads) and the schema 1/2 reader, on a whole archive ----
void run_package(std::span<const std::uint8_t> data) {
  const patch::Package legacy = patch::read_package(data);
  const mod::Package package = mod::read_package(data);
  g_accepted = package.ok || legacy.ok;
  require(package.ok || !package.rejection.code.empty(), "a refused package carries a stable class");
  require(legacy.ok || !legacy.error.empty(), "a refused legacy package carries a message");
  if (package.ok) {
    require(data.size() <= mod::kMaxDiscArchiveBytes, "an accepted package is inside the archive cap");
    check_repack(package);
    use_package(package);
  }
}

Bytes legacy_patch_package(unsigned schema, bool native) {
  Bytes source(512, 0), target(512, 0);
  for (std::size_t i = 0; i < source.size(); ++i) source[i] = target[i] = static_cast<std::uint8_t>(i * 7);
  target[100] ^= 0x5A;
  const patch::BpsResult bps = patch::build_bps(source, target);
  const Bytes provider = bytes_of("#include <stdint.h>\nint provider(void) { return 0; }\n");
  std::string manifest = "{\"format\":\"segarecomp-patch\",\"schema_version\":" + std::to_string(schema) +
                         ",\"id\":\"fuzz-seed\",\"version\":\"1.0.0\",\"name\":\"Fuzz seed\",\"platform\":\"genesis\",\"purpose\":\"widescreen\",\"source_sha256\":\"" + sha256_hex(source) + "\",";
  if (schema >= 2) manifest += "\"author\":\"tests\",\"license\":\"CC0-1.0\",";
  manifest += "\"payloads\":{\"rom\":{\"format\":\"bps\",\"file\":\"p.bps\",\"sha256\":\"" + sha256_hex(bps.output) + "\",\"target_sha256\":\"" + sha256_hex(target) + "\"}";
  if (native) manifest += ",\"native\":{\"format\":\"c11-source\",\"file\":\"provider.c\",\"sha256\":\"" + sha256_hex(provider) + "\",\"abi\":1,\"capabilities\":[\"overlay.rgba\"],\"executable\":\"yes\"}";
  manifest += "}}";
  std::vector<std::pair<std::string, Bytes>> entries{{"manifest.json", bytes_of(manifest)}, {"p.bps", bps.output}};
  if (native) entries.push_back({"provider.c", provider});
  return stored_zip(entries);
}

std::vector<Bytes> seeds_package(const std::filesystem::path &root) {
  std::vector<Bytes> out;
  for (const Sample &s : samples(root)) out.push_back(s.package);
  out.push_back(legacy_patch_package(1, false));
  out.push_back(legacy_patch_package(2, true));
  return out;
}

// ---- 3. the manifest alone: byte 0 selects which sample's payload files accompany it (so a mutated manifest reaches payload verification, not only the archive CRC) ----
std::filesystem::path &repo_root_storage() {
  static std::filesystem::path root;
  return root;
}

void run_manifest(std::span<const std::uint8_t> data) {
  const auto &all = samples(repo_root_storage());
  require(!all.empty(), "the manifest target has samples (set the repository root)");
  g_accepted = false;
  if (data.empty()) return;
  const Sample &s = all[data[0] % all.size()];
  std::vector<std::pair<std::string, Bytes>> entries{{"manifest.json", Bytes(data.begin() + 1, data.end())}};
  for (const auto &[path, bytes] : s.files) entries.push_back({path, bytes});
  run_package(stored_zip(entries));
}

std::vector<Bytes> seeds_manifest(const std::filesystem::path &root) {
  std::vector<Bytes> out;
  const auto &all = samples(root);
  for (std::size_t i = 0; i < all.size() && i < 256; ++i) {
    const std::string manifest = mod::serialize_manifest(all[i].manifest);
    Bytes seed{static_cast<std::uint8_t>(i)};
    seed.insert(seed.end(), manifest.begin(), manifest.end());
    out.push_back(std::move(seed));
  }
  return out;
}

// ---- 4. mod.toml: the project parser over a project tree held in memory (it reads only what the reader callback gives it) ----
struct Tree {
  std::map<std::string, Bytes> files;
};
std::optional<Bytes> read_from_tree(void *context, const std::string &path, std::size_t limit) {
  const std::string framed = "/" + path + "/";   // whole segments: `main..luau` is a legal file name, `..` is not a segment the parser may ask for
  require(!path.empty() && path.front() != '/' && path.find('\\') == std::string::npos && framed.find("/../") == std::string::npos && framed.find("/./") == std::string::npos &&
              framed.find("//") == std::string::npos,
          "the project parser asks only for project-relative paths");
  const auto &files = static_cast<Tree *>(context)->files;
  const auto it = files.find(path);
  Bytes out = it != files.end() ? it->second : bytes_of("-- synthetic\n");
  if (out.size() > limit + 1) out.resize(limit + 1);
  return out;
}
const Tree &example_tree(const std::filesystem::path &root) {
  static Tree tree;
  if (tree.files.empty())
    for (const Sample &s : samples(root)) tree.files.insert(s.files.begin(), s.files.end());
  return tree;
}

void run_project(std::span<const std::uint8_t> data) {
  Tree tree = example_tree(repo_root_storage());
  const mod::Project project = mod::parse_project(text_of(data), read_from_tree, &tree);
  g_accepted = project.ok;
  require(project.ok || !project.rejection.code.empty(), "a refused project carries a stable class");
  if (!project.ok || mod::check_adapter(project.manifest)) return;
  const Bytes packed = mod::pack_package(project.manifest, project.files);
  const mod::Package package = mod::read_package(packed);
  if (!package.ok) return;   // `mod check` reports this refusal; it is not an invariant
  require(package.manifest == project.manifest, "a packed project reads back as the same manifest (check_project's consistency rule)");
  use_package(package);
}

std::vector<Bytes> seeds_project(const std::filesystem::path &root) {
  std::vector<Bytes> out;
  for (const Sample &s : samples(root)) {
    std::FILE *f = std::fopen((root / s.name / "mod.toml").string().c_str(), "rb");
    if (f == nullptr) continue;
    Bytes text(64U << 10U);
    text.resize(std::fread(text.data(), 1, text.size(), f));
    std::fclose(f);
    out.push_back(std::move(text));
  }
  for (const char *platform : {"genesis", "master-system", "sega-cd"}) out.push_back(bytes_of(mod::init_project_text(platform, "fuzz-seed")));
  std::string cartridge = mod::init_project_text("genesis", "fuzz-seed");   // a field of the other source kind: refused, never dropped
  cartridge.insert(cartridge.find("platform = \"genesis\"\n") + 21, "disc_identity = \"ec3e0826\"\n");
  out.push_back(bytes_of(cartridge));
  return out;
}

// ---- 5. BPS: apply (raw, and with the two input checksums repaired so a mutated command stream is executed) and the writer round trip ----
const Bytes &bps_source() {
  static const Bytes source = [] {
    Bytes s(2048);
    for (std::size_t i = 0; i < s.size(); ++i) s[i] = static_cast<std::uint8_t>((i * 13) ^ (i >> 5U));
    return s;
  }();
  return source;
}
void run_bps(std::span<const std::uint8_t> data) {
  constexpr std::size_t limit = 64U << 10U;
  const patch::BpsResult raw = patch::apply_bps(data, bps_source(), limit);
  require(raw.output.size() <= limit, "BPS output never exceeds the allowed size");
  g_accepted = raw.ok;
  if (data.size() >= 16) {
    Bytes repaired(data.begin(), data.end() - 12);
    put32(repaired, patch::crc32(bps_source()));
    repaired.insert(repaired.end(), data.end() - 8, data.end() - 4);
    put32(repaired, patch::crc32(repaired));
    require(patch::apply_bps(repaired, bps_source(), limit).output.size() <= limit, "BPS output never exceeds the allowed size (repaired checksums)");
  }
  const std::size_t half = data.size() / 2;
  const std::span<const std::uint8_t> from = data.first(half), to = data.subspan(half);
  const patch::BpsResult built = patch::build_bps(from, to);
  if (built.ok) {
    const patch::BpsResult back = patch::apply_bps(built.output, from);
    require(back.ok && std::equal(back.output.begin(), back.output.end(), to.begin(), to.end()), "a built BPS applies back to its target");
  }
}
std::vector<Bytes> seeds_bps(const std::filesystem::path &) {
  Bytes target = bps_source();
  target[10] ^= 1;
  for (std::size_t i = 500; i < 560; ++i) target[i] = static_cast<std::uint8_t>(i);
  Bytes shorter(target.begin(), target.begin() + 777);
  return {patch::build_bps(bps_source(), target).output, patch::build_bps(bps_source(), shorter).output};
}

// ---- 6. typed ROM edits, symbol hints and the injected guest assembler (the text that decides what bytes reach the recompiler) ----
const mod::Manifest &edit_manifest(unsigned platform) {
  static const std::array<mod::Manifest, 2> manifests = [] {
    std::array<mod::Manifest, 2> m;
    for (unsigned p = 0; p < 2; ++p) {
      m[p].platform = p == 0 ? "genesis" : "master-system";
      m[p].source_kind = "cartridge-image";
      mod::Revision revision;
      revision.label = "rev-a";
      revision.sha256 = std::string(64, 'a');
      if (p == 1) revision.mapper = "sega";
      m[p].revisions.push_back(revision);
    }
    return m;
  }();
  return manifests[platform];
}
void run_rom_edits(std::span<const std::uint8_t> data) {
  g_accepted = false;
  for (unsigned p = 0; p < 2; ++p) {
    const mod::Manifest &m = edit_manifest(p);
    const mod::RomEditSet parsed = mod::parse_rom_edit_set(data, m);
    g_accepted = g_accepted || parsed.ok;
    require(parsed.ok || !parsed.rejection.code.empty(), "a refused edit set carries a stable class");
    require(parsed.edits.size() <= mod::kMaxRomEdits || !parsed.ok, "an accepted edit set is inside the edit count");
    (void)mod::check_rom_edit_set(m, data, static_cast<unsigned>(parsed.edits.size()));
    (void)mod::rom_edit_ranges(m, data, "rev-a");
    const Bytes original(4096, 0);
    const mod::EditedImage edited = mod::apply_rom_edits(m, data, "rev-a", original);
    require(!edited.ok || edited.image.size() == original.size(), "typed edits never change the image size");
    (void)mod::parse_symbol_hints(text_of(data), "rev-a");
  }
}
std::vector<Bytes> seeds_rom_edits(const std::filesystem::path &) {
  return {bytes_of("# synthetic\n* u8 0x10 0x00 0x01\nrev-a u16 0x20 0x0000 0x1234\nrev-a bytes 0x40 00000000 deadbeef\n"),
          bytes_of("rev-a u32be 0x100 0x00000000 0x4e714e71\n"), bytes_of("name,address\nplayer_x,0xff0010\n\"quoted\",16\n")};
}

void run_guest_asm(std::span<const std::uint8_t> data) {
  g_accepted = false;
  for (unsigned p = 0; p < 2; ++p) {
    const auto rejection = mod::check_guest_asm(edit_manifest(p), p == 0 ? "m68k" : "z80", data, {});
    g_accepted = g_accepted || !rejection;
    require(!rejection || !rejection->code.empty(), "refused guest code carries a stable class");
  }
}
std::vector<Bytes> seeds_guest_asm(const std::filesystem::path &) {
  return {bytes_of("free rev-a 0x800 0x40 0xff\norg rev-a 0x800\nstart: move.w #1, d0\n  add.w d0, d1\n  bne.s start\n  rts\ndata\n  dc.b 1, 2\n  even\n"),
          bytes_of("free rev-a 0x7000 0x40 0xff\norg rev-a 0x7000\nstart: ld a, 1\n  inc a\n  jr nz, start\n  ret\ndata\n  db 1, 2\n  dw 0x1234\n")};
}

// ---- 7. native C11 sources: the include policy that stands between a package and the host C compiler ----
void run_native_source(std::span<const std::uint8_t> data) {
  mod::Manifest m = edit_manifest(0);
  mod::Payload payload;
  payload.kind = "native-c11";
  payload.path = "src/main.c";
  m.payloads.push_back(payload);
  const std::map<std::string, Bytes> files{{"src/main.c", Bytes(data.begin(), data.end())}};
  g_accepted = true;
  for (const mod::Adapter &adapter : mod::adapters()) {
    const auto rejection = mod::check_native_sources(m, files, adapter);
    g_accepted = g_accepted && !rejection;
    require(!rejection || !rejection->code.empty(), "a refused native source carries a stable class");
  }
  // The property the policy exists for: an accepted source has no plain `#include <header>` line outside the SDK allowlist. (This is a deliberately naive second reader: it only looks at
  // directives that start a line, so it can only find sources the policy wrongly accepted.)
  if (!g_accepted) return;
  const std::string text(data.begin(), data.end());
  for (std::size_t at = 0; at < text.size();) {
    std::size_t end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    const std::string line = text.substr(at, end - at);
    at = end + 1;
    if (line.rfind("#include <", 0) != 0) continue;
    const std::size_t close = line.find('>');
    if (close == std::string::npos) continue;
    const std::string name = line.substr(10, close - 10);
    require(name == "stdint.h" || name == "stddef.h" || name.rfind("segarecomp_", 0) == 0, "an accepted source includes only SDK and freestanding headers");
  }
}
std::vector<Bytes> seeds_native_source(const std::filesystem::path &root) {
  std::vector<Bytes> out{bytes_of("#include <stdint.h>\n#include \"src/main.c\"\n/* c */ static uint32_t x = 1; // y\n"), bytes_of("#include <stdio.h>\n"),
                         bytes_of("#define H <stddef.h>\n#include H\n")};
  for (const Sample &s : samples(root))
    for (const auto &[path, bytes] : s.files)
      if (path.size() > 2 && path.compare(path.size() - 2, 2, ".c") == 0) out.push_back(bytes);
  return out;
}

// ---- 8. mod-set definitions, stored variant records, version ranges ----
void run_set_definition(std::span<const std::uint8_t> data) {
  const mod::SetDefinitionResult parsed = mod::parse_set_definition(text_of(data));
  g_accepted = parsed.ok;
  if (parsed.ok) require(mod::serialize_set_definition(parsed.definition) == text_of(data), "a set definition is canonical text");
  const auto components = mod::parse_components(text_of(data));
  if (!components.empty()) require(mod::parse_components(mod::serialize_components(components)) == components, "variant components round-trip");
  const std::string range(text_of(data));
  if (mod::version_range_ok(range)) (void)mod::version_satisfies("1.2.3", range);
  (void)mod::set_name_ok(range);
  (void)mod::symbol_name_ok(range);
}
std::vector<Bytes> seeds_set_definition(const std::filesystem::path &) {
  return {bytes_of("segarecomp-modset=1\nplatform=genesis\nmember=" + std::string(64, 'a') + "\nmember=" + std::string(64, 'b') + "\n"), bytes_of("original_image=abc\nabi=2.6\n"),
          bytes_of(">=1.0.0 <2.0.0")};
}

// ---- 9. audio assets (WAV) ----
void run_wav(std::span<const std::uint8_t> data) {
  const mod::Wav wav = mod::parse_wav_pcm_s16le(data);
  g_accepted = wav.ok;
  if (wav.ok) {
    require(wav.data.data() >= data.data() && wav.data.data() + wav.data.size() <= data.data() + data.size(), "WAV sample data stays inside the input");
    require(mod::convert_pcm_u8_mono(wav).size() <= wav.data.size(), "the PCM conversion never grows the samples");
  }
  const mod::CddaSamples cdda = mod::convert_cdda(wav);
  require(!cdda.ok || cdda.bytes.size() == static_cast<std::size_t>(cdda.sectors) * 2352U, "CD-DA conversion yields whole sectors");
}
std::vector<Bytes> seeds_wav(const std::filesystem::path &) {
  const auto wav = [](std::uint32_t rate, std::uint32_t channels, std::uint32_t frames) {
    Bytes out = bytes_of("RIFF");
    const std::uint32_t data = frames * channels * 2;
    put32(out, 36 + data);
    for (const char c : std::string("WAVEfmt ")) out.push_back(static_cast<std::uint8_t>(c));
    put32(out, 16); put16(out, 1); put16(out, channels); put32(out, rate); put32(out, rate * channels * 2); put16(out, channels * 2); put16(out, 16);
    for (const char c : std::string("data")) out.push_back(static_cast<std::uint8_t>(c));
    put32(out, data);
    for (std::uint32_t i = 0; i < data; ++i) out.push_back(static_cast<std::uint8_t>(i * 3));
    return out;
  };
  return {wav(8000, 1, 64), wav(44100, 2, 588)};
}

// ---- 10. Luau source into the trusted compiler (in process, as `compile_mod` runs inside the bounded child) ----
void run_luau_source(std::span<const std::uint8_t> data) {
  const luau::SourceCompile compiled = luau::compile_source("scripts/main.luau", text_of(data));
  g_accepted = compiled.ok;
  if (compiled.ok) require(!compiled.bytecode.empty(), "a successful compile yields bytecode");
  else require(!compiled.diagnostic.text().empty(), "a failed compile yields a diagnostic");
}
std::vector<Bytes> seeds_luau_source(const std::filesystem::path &root) {
  std::vector<Bytes> out{bytes_of("local t = {}\nfor i = 1, 10 do t[i] = `v{i}` end\nfunction frame_begin() return t end\n")};
  out.push_back(bytes_of("local a, b = 0xffffffffffffffff, 0b1111111111111111111111111111111111111111111111111111111111111111\n")); // rounds to 2^64 as a double
  for (const Sample &s : samples(root))
    for (const auto &[path, bytes] : s.files)
      if (path.size() > 5 && path.compare(path.size() - 5, 5, ".luau") == 0) out.push_back(bytes);
  return out;
}

// ---- 11. the stored compiled form (what a build keeps beside the program): only the compiler's own output may load ----
const Sample *luau_sample(const std::filesystem::path &root) {
  for (const Sample &s : samples(root))
    if (mod::trust_class(s.manifest) == "luau") return &s;
  return nullptr;
}
void run_luau_stored(std::span<const std::uint8_t> data) {
  const Sample *s = luau_sample(repo_root_storage());
  require(s != nullptr, "there is a Luau sample");
  static std::unique_ptr<luau::CompileResult> reference;
  static mod::Package package;
  if (!reference) {
    package = mod::read_package(s->package);
    reference = std::make_unique<luau::CompileResult>(luau::compile_mod(package));
    require(reference->ok, "the Luau sample compiles");
  }
  const std::string recorded = reference->compiled.digest();
  const luau::CompileResult verified = luau::verify_compiled(package, data, recorded);
  const luau::CompileResult loaded = luau::load_stored(package.identity, data, recorded);
  g_accepted = verified.ok;
  const Bytes genuine = reference->compiled.serialize();
  const bool is_genuine = data.size() == genuine.size() && std::equal(data.begin(), data.end(), genuine.begin());
  require(!verified.ok || is_genuine, "verify_compiled accepts only the compiler's own output");
  require(!loaded.ok || is_genuine, "load_stored accepts only the compiler's own output");
  (void)luau::stored_digest(data);
}
std::vector<Bytes> seeds_luau_stored(const std::filesystem::path &root) {
  const Sample *s = luau_sample(root);
  if (s == nullptr) return {};
  const mod::Package package = mod::read_package(s->package);
  return {luau::compile_mod(package).compiled.serialize()};
}

// ---- 12. the mod state blob of a save state (a save-state file is untrusted input; load_state is its only parser) ----
void run_luau_state(std::span<const std::uint8_t> data) {
  const std::string identity(64, 'a');
  auto vm = luau::Vm::create(identity, luau::policy_limits());
  require(vm != nullptr, "the VM is created");
  const luau::SourceCompile ignored = luau::compile_source("scripts/main.luau", "local v = nil function load(x) v = x end function save() return v end");
  require(ignored.ok, "the state script compiles");
  static std::unique_ptr<luau::CompileResult> script;
  if (!script) {
    mod::Manifest m = edit_manifest(0);
    m.id = "fuzz-state";
    m.version = "1.0.0";
    m.name = "fuzz";
    const std::string source = "local v = nil\nfunction load(x) v = x end\nfunction save() return v end\n";
    mod::Payload payload;
    payload.kind = "luau-source";
    payload.path = "scripts/main.luau";
    payload.role = "script";
    payload.size = source.size();
    payload.sha256 = sha256_hex(bytes_of(source));
    mod::Package package;
    package.ok = true;
    package.manifest = m;
    package.manifest.payloads.push_back(payload);
    package.identity = identity;
    package.files["scripts/main.luau"] = bytes_of(source);
    script = std::make_unique<luau::CompileResult>(luau::compile_mod(package));
    require(script->ok, "the state package compiles");
  }
  require(vm->load(script->compiled).ok, "the state script loads");
  const luau::CallResult loaded = vm->load_state(data);
  g_accepted = loaded.ok;
  if (loaded.ok && !data.empty()) {
    const luau::StateResult saved = vm->save_state();
    require(saved.ok, "an accepted state can be saved again");
    require(saved.blob.size() <= luau::kStateBytesMax, "a saved state is inside the cap");
    auto second = luau::Vm::create(identity, luau::policy_limits());
    require(second->load(script->compiled).ok && second->load_state(saved.blob).ok, "a saved state loads");
    require(second->save_state().blob == saved.blob, "the state encoding is canonical");
  }
  require(vm->close() == 0, "VM teardown is leak free");
}
std::vector<Bytes> seeds_luau_state(const std::filesystem::path &) {
  const std::string identity(64, 'a');
  std::vector<Bytes> out;
  for (const char *value : {"return { score = 1, name = 'x', flags = { true, false } }", "return 42", "return { { { 'deep' } } }"}) {
    const std::string source = std::string("function save() ") + value + " end\n";
    mod::Package package;
    package.ok = true;
    package.manifest = edit_manifest(0);
    mod::Payload payload;
    payload.kind = "luau-source";
    payload.path = "scripts/main.luau";
    payload.role = "script";
    payload.size = source.size();
    payload.sha256 = sha256_hex(bytes_of(source));
    package.manifest.payloads.push_back(payload);
    package.identity = identity;
    package.files["scripts/main.luau"] = bytes_of(source);
    const luau::CompileResult compiled = luau::compile_mod(package);
    auto vm = luau::Vm::create(identity, luau::policy_limits());
    if (compiled.ok && vm && vm->load(compiled.compiled).ok) out.push_back(vm->save_state().blob);
  }
  return out;
}

// ---- 13. cartridge and disc header readers (the product reads these from user-selected files) ----
void run_headers(std::span<const std::uint8_t> data) {
  const std::span<const std::uint8_t> rom = data;
  const RomInfo info = inspect_rom(rom);
  (void)info;
  (void)genesis_region_hint(rom);
  (void)analyze_genesis_reset_image(rom);
  const SegaCdBootResult boot = parse_sega_cd_system_area(rom);
  (void)boot;
  (void)mod::genesis_header_verifies(rom);
  (void)mod::sms_header_verifies(rom);
  if (data.size() >= 4) (void)mod::genesis_checksum(rom, static_cast<std::uint32_t>(rom.size()));
  g_accepted = true;
}
std::vector<Bytes> seeds_headers(const std::filesystem::path &) {
  Bytes genesis(1024, 0);
  const std::string title = "SEGA MEGA DRIVE ";
  std::copy(title.begin(), title.end(), genesis.begin() + 0x100);
  genesis[1] = 0xFF; genesis[3] = 0x00; genesis[6] = 0x02;
  Bytes sms(0x8000, 0);
  const std::string tmr = "TMR SEGA";
  std::copy(tmr.begin(), tmr.end(), sms.begin() + 0x7FF0);
  sms[0x7FFF] = 0x4C;
  Bytes disc(0x8000, 0);
  const std::string id = "SEGADISCSYSTEM  ";
  std::copy(id.begin(), id.end(), disc.begin());
  return {genesis, sms, disc};
}

constexpr std::array<Target, 13> kTargets{{
    {"archive", run_archive, seeds_archive, 64U << 10U},
    {"package", run_package, seeds_package, 64U << 10U},
    {"manifest", run_manifest, seeds_manifest, 16U << 10U},
    {"project", run_project, seeds_project, 16U << 10U},
    {"bps", run_bps, seeds_bps, 16U << 10U},
    {"rom-edits", run_rom_edits, seeds_rom_edits, 16U << 10U},
    {"guest-asm", run_guest_asm, seeds_guest_asm, 8U << 10U},
    {"native-source", run_native_source, seeds_native_source, 16U << 10U},
    {"set-definition", run_set_definition, seeds_set_definition, 4U << 10U},
    {"wav", run_wav, seeds_wav, 16U << 10U},
    {"luau-source", run_luau_source, seeds_luau_source, 8U << 10U},
    {"luau-stored", run_luau_stored, seeds_luau_stored, 64U << 10U},
    {"luau-state", run_luau_state, seeds_luau_state, 8U << 10U},
}};

}  // namespace

std::span<const Target> targets() {
  static const std::array<Target, kTargets.size() + 1> all = [] {
    std::array<Target, kTargets.size() + 1> a{};
    std::copy(kTargets.begin(), kTargets.end(), a.begin());
    a.back() = {"headers", run_headers, seeds_headers, 64U << 10U};
    return a;
  }();
  return all;
}
const Target *find_target(std::string_view name) {
  for (const Target &t : targets())
    if (name == t.name) return &t;
  return nullptr;
}
bool last_accepted() { return g_accepted; }
void set_repo_root(const std::filesystem::path &root) { repo_root_storage() = root; }

}  // namespace segarecomp::fuzz
