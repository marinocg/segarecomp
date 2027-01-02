#include "../platforms/saturn/disc.hpp"
#include "segarecomp/codegen/c11/sh2.hpp"
#include "segarecomp/codegen/c11/translation_units.hpp"
#include "segarecomp/cpu/sh2/decode.hpp"
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
using namespace segarecomp;
using namespace segarecomp::sh2;
namespace {
void require(bool ok) {
  if (!ok)
    throw std::runtime_error("SH2 fixture invariant");
}
void add(ExecutableImageSet &set, uint32_t base, const std::vector<uint16_t> &words,
         bool guard = false) {
  ExecutableImage image;
  image.id.value = static_cast<uint32_t>(set.images.size() + 1);
  image.provenance.producer = "fixture";
  image.verification = guard ? ImageVerification::byte_identity : ImageVerification::none;
  for (auto word : words) {
    image.bytes.push_back(static_cast<uint8_t>(word >> 8));
    image.bytes.push_back(static_cast<uint8_t>(word));
  }
  image.mappings.push_back({base, 0, static_cast<uint32_t>(image.bytes.size())});
  set.images.push_back(std::move(image));
}
void writer(ExecutableImageSet &set) {
  // Stream pairs of longwords (address, value) from RAM as word writes.
  // R3 = stream, R4 = count. Interrupts return through the common RTE.
  add(set, 0xa000,
      {0x6136, 0x6236, 0x2121, 0x4410, 0x8bfa, 0x001b, 0xaffd, 0x0009, 0x002b, 0x7901});
}
void catalog() {
  const auto b = decode(0x8d80, 0x1000, 4);
  require(b.flow == Flow::conditional && b.delayed && b.when_t && b.immediate == 0xf04 &&
          b.offset == 4);
  require(decode(0xaffd, 0).immediate == 0xfffffffe && decode(0x4f0b).flow == Flow::indirect_call);
  auto load = decode(0x6ab2);
  require(load.width == 4 && load.n == 10 && load.m == 11 && load.effect == Effect::load);
  const auto store = decode(0x813f);
  require(store.n == 3 && store.m == 0 && store.width == 2 && store.immediate == 30);
  const auto gbr = decode(0xc6ff);
  require(gbr.mode == AddressMode::gbr && gbr.n == 0 && gbr.immediate == 1020);
  require(decode(0x2ff6).mode == AddressMode::predecrement);
  require(decode(0x6ff6).mode == AddressMode::indirect);
  require(decode(0x8880).immediate == 0xffffff80u && decode(0x8880).n == 0);
  require(decode(0xcb80).immediate == 128 && decode(0xcb80).n == 0);
  require(decode(0x4f29).immediate == 16 && decode(0x4f29).n == 15);
  const auto pop = decode(0x4f27);
  require(pop.special == SpecialRegister::vbr && pop.mode == AddressMode::postincrement &&
          pop.n == 15 && pop.states == 3 && pop.effect == Effect::write_special);
  const auto update = decode(0xcf81);
  require(update.mode == AddressMode::gbr && update.keep == 126 && update.flip == 129);
  const auto mac = decode(0x4abf);
  require(mac.effect == Effect::accumulate && mac.mode == AddressMode::postincrement &&
          mac.width == 2 && mac.n == 10 && mac.m == 11 && mac.states == 3);
  require(decode(0x3ff4).effect == Effect::div1 && decode(0x312d).effect == Effect::dmuls_l);
  require(decode(0x0123).register_relative && decode(0x0103).flow == Flow::indirect_call);
  require(decode(0xc3ff).immediate == 255 && decode(0x002b).delayed);
  require(decode(0x4f07).inhibits_interrupt && !decode(0x0009).inhibits_interrupt);
  for (unsigned w = 0; w < 65536; ++w) {
    const auto i = decode(static_cast<uint16_t>(w));
    std::cout << (i.encoding == Encoding::legal      ? i.form
                  : i.encoding == Encoding::reserved ? "reserved"
                                                     : "variant")
              << " " << i.slot_legal << " " << (i.effect != Effect::reject) << " " << i.states
              << " " << i.taken_states << "\n";
  }
}
// Fixed 16-byte debugger rows. Admit only the producer, spacing and
// successor. The literal at +12 and trailing padding are never compiled.
void timing_rows(ExecutableImageSet &set, const std::filesystem::path &directory) {
  constexpr uint32_t base = 0x06040000;
  add(set, base, {});
  auto &image = set.images.back();
  image.mappings.clear();
  auto row = [&](int producer, int successor, unsigned gap) {
    auto offset = static_cast<uint32_t>(image.bytes.size());
    image.mappings.push_back({base, offset, 2 * (gap + 2)});
    for (unsigned j = 0; j < 8; ++j) {
      int word = 9;
      if (j == 0)
        word = producer;
      else if (j == gap + 1)
        word = successor;
      else if (j >= 6)
        word = j == 6 ? 4 : 0;
      image.bytes.push_back(static_cast<uint8_t>(word >> 8));
      image.bytes.push_back(static_cast<uint8_t>(word));
    }
  };
  // MOV @R0,R1 and PC-relative loads. Test source, destination,
  // unrelated register, shift, RMW, store, address and load overwrite.
  for (auto load : {0x6100, 0x6101, 0x6102, 0x9104, 0xd102})
    for (auto use :
         {0x3218, 0x6123, 0x323c, 0x4100, 0x211a, 0x2212, 0x6212, 0x6102, 0x3120, 0x7120})
      for (unsigned gap = 0; gap <= 2; ++gap)
        row(load, use, gap);
  // MULS/U.W, MUL.L, DMULS/U.L, MAC.W/L. Use separate address
  // registers for the second MAC to avoid a pointer dependency.
  for (auto product : {0x212f, 0x212e, 0x0127, 0x312d, 0x3125, 0x412f, 0x012f})
    for (auto use : {0x050a, 0x051a, 0x450a, 0x451a, 0x0028, 0x234f, 0x334d, 0x434f, 0x034f})
      for (unsigned gap = 0; gap <= 3; ++gap)
        row(product, use, gap);
  std::ofstream out(directory / "sh2-timing.bin", std::ios::binary);
  for (auto byte : image.bytes)
    out.put(static_cast<char>(byte));
  out.close();
  require(out.good());
}
void fixture(ExecutableImageSet &set, const char *path) {
  // Load, store and compare. Call +16 and return through the slot to an indirect jump.
  add(set, 0x06000000,
      {0xe1fe, 0x2312, 0x6232, 0x3120, 0x8b00, 0xb001, 0x7101, 0x442b, 0x7203, 0x000b, 0x7201});
  // At +14 the JMP slot at +16 also serves as the subroutine's first instruction.
  add(set, 0x06000000, {0xe107, 0x0009}, true);
  // A competing entry at the JMP slot, plus a disjoint RAM target in another native page.
  set.images.back().mappings.push_back({0x06000010, 0, 2});
  set.images.back().mappings.push_back({0x06020100, 0, 2});
  std::ifstream in(path);
  std::vector<uint16_t> words;
  uint16_t w = 0;
  while (in >> std::hex >> w)
    words.push_back(w);
  require(in.eof() && !words.empty() && words.size() % 2 == 0);
  add(set, 0x06010000, words);
  add(set, 0x1000,
      {0xa001, 0x9101, 0x0009, 0x0009, 0x8d04, 0xd100, 0x0009, 0x0009, 0xa000, 0x000b, 0xa000,
       0x001b, 0xa000, 0x6132, 0x0000, 0xa000});
  // Stack self-store in a slot, pop to R0, indexed/displacement/GBR faults,
  // then MOVA at both alignments and in conditional slots.
  add(set, 0x2000,
      {0xa000, 0x2ff6, 0x60f6, 0x013e, 0x513f, 0xc6ff, 0xc700, 0xc7ff, 0x8d04, 0xc701, 0x2004,
       0x6004});
  // ADDC, SUBC, ROTCL/ROTCR, SHAR, CMP/STR, DT, CMP/EQ #imm, SWAP.B, AND, TST twice.
  add(set, 0x3000,
      {0x312e, 0x312a, 0x4124, 0x4125, 0x4121, 0x212c, 0x4110, 0x8880, 0x6128, 0xc980, 0xc880,
       0xc880});
  // BRA with TAS slot, TAS, XOR.B, TST.B, push/pop SR and PR.
  // BSR with STS PR slot, RTS with LDS PR slot, BT/S with LDC SR slot.
  add(set, 0x4000,
      {0xa000, 0x431b, 0x431b, 0xceff, 0xcc80, 0x4f03, 0x4f07, 0x4f22, 0x4f26, 0xb000, 0x012a,
       0x000b, 0x412a, 0x8d02, 0x410e});
  // Word and long MAC, aliased MAC, signed and unsigned products, delayed MAC.
  add(set, 0x5000,
      {0x412f, 0x012f, 0x411f, 0x011f, 0x212f, 0x212e, 0x312d, 0x3125, 0xa000, 0x012f, 0x0028,
       0x0127, 0x2127, 0x0019});
  // Relative jumps, trap, sleep, handler (RTE with STC SR), illegal
  // instruction, illegal conditional slot, LDC SR and a deferred increment.
  add(set, 0x6000,
      {0x0123, 0x7101, 0x0103, 0x022a, 0xc3ff, 0x001b, 0x7301, 0x0009, 0x002b, 0x0202, 0x0000,
       0x8d02, 0x000b, 0x410e, 0x7301, 0x0009, 0x8f02, 0x0000, 0x0009, 0x0009,
       // Equal successors. A taken slot still stacks the target, not the slot PC.
       0x8d00, 0x0000, 0x8f00, 0x0000, 0x8d00, 0x000b, 0x8f00, 0x000b, 0x8d00, 0x6132, 0x8f00,
       0x6132, 0x8d00, 0x001b, 0x8f00, 0x001b});
  // MOV.W @R0,R1 then ADD R1,R2, with and without a separating NOP.
  // Follow with independent ADD, unsupported dependency, BT, BF, BT/S and BF/S.
  add(set, 0x7000,
      {0x6101, 0x321c, 0x6101, 0x0009, 0x321c, 0x0009, 0x6101, 0x323c, 0x6101, 0x000b, 0x8900,
       0x8b00, 0x8d00, 0x0009, 0x8f00, 0x0009, 0x6101, 0x6101});
  // Same execution base, distinct image IDs. A posts 41 in a BRA slot
  // and reads the reply. B increments the request and replies in its slot.
  add(set, 0x8000, {0xe129, 0xa000, 0x2312, 0x6242, 0x001b});
  add(set, 0x8000, {0x6132, 0x7101, 0xa000, 0x2412, 0x001b});
  auto invalid = set;
  invalid.platform_selector = false;
  require(!emit(std::cout, invalid).error.empty());
  invalid = set;
  invalid.images[0].mappings[0].length--;
  require(!emit(std::cout, invalid).error.empty());
  invalid = set;
  invalid.images[1].verification = ImageVerification::structural;
  require(!emit(std::cout, invalid).error.empty());
}
} // namespace
int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--catalog") {
    catalog();
    return 0;
  }
  // Every SH-2 word has one position-independent body (ADR 0385); odd or
  // duplicate offsets and a reused image id are refused.
  if (argc == 2 && std::string_view(argv[1]) == "--shared") {
    ExecutableImageSet none;
    none.cpu = CpuVariant::sh2;
    ExecutableImage nop;
    nop.id.value = 1;
    nop.bytes = {0x00, 0x09};
    nop.provenance.producer = "fixture";
    nop.verification = ImageVerification::byte_identity;
    nop.mappings.push_back({0x6000000, 0, 2});
    none.images.push_back(nop);
    segarecomp::sh2::DynamicImage all;
    all.id = 2;
    for (uint32_t w = 0; w < 65536; ++w) {
      all.bytes.push_back(static_cast<uint8_t>(w >> 8));
      all.bytes.push_back(static_cast<uint8_t>(w));
      all.offsets.push_back(2 * w);
    }
    std::ostringstream text;
    auto result = segarecomp::sh2::emit(text, none, std::span(&all, 1));
    std::cout << result.shared_bodies << " " << result.entries - 1 << " " << result.error << "\n";
    auto bad = all;
    bad.offsets = {1};
    require(!segarecomp::sh2::emit(text, none, std::span(&bad, 1)).error.empty());
    bad.offsets = {2, 2};
    require(!segarecomp::sh2::emit(text, none, std::span(&bad, 1)).error.empty());
    segarecomp::sh2::DynamicImage twice[2] = {all, all};
    twice[0].offsets = twice[1].offsets = {0};
    require(!segarecomp::sh2::emit(text, none, twice).error.empty());
    return 0;
  }
  if (argc == 2 && std::string_view(argv[1]) == "--blocks") {
    // A random program for sh2_blocks.c: any instruction, with branches that mostly stay near.
    ExecutableImageSet none;
    none.cpu = CpuVariant::sh2;
    ExecutableImage nop;
    nop.id.value = 1;
    nop.bytes = {0x00, 0x09};
    nop.provenance.producer = "fixture";
    nop.verification = ImageVerification::byte_identity;
    nop.mappings.push_back({0x6000000, 0, 2});
    none.images.push_back(nop);
    segarecomp::sh2::DynamicImage code;
    code.id = 2;
    uint64_t state = 0x9e3779b97f4a7c15u;
    const auto next = [&] {
      state ^= state << 13, state ^= state >> 7, state ^= state << 17;
      return static_cast<uint32_t>(state >> 32);
    };
    // Few distinct words, so that it compiles in seconds.
    std::vector<uint16_t> pool, slots;
    while (pool.size() < 1500) {
      auto w = static_cast<uint16_t>(next());
      if ((w >> 12) == 8 && (w >> 8 & 9) == 9)
        w = static_cast<uint16_t>((w & 0xff00) | ((next() % 40 - 24) & 255));
      if ((w >> 13) == 5)
        w = static_cast<uint16_t>((w & 0xf000) | ((next() % 64 - 40) & 0xfff));
      const auto i = segarecomp::sh2::decode(w);
      using segarecomp::sh2::Effect;
      if (i.effect == Effect::reject || (i.effect == Effect::transfer && next() % 2))
        continue;
      pool.push_back(w);
      if (i.slot_legal && i.effect != Effect::transfer && !i.delayed)
        slots.push_back(w);
    }
    bool slot = false;
    for (unsigned k = 0; k < 4096; ++k) {
      const auto w = slot        ? slots[next() % slots.size()]
                     : k == 4095 ? uint16_t{9}
                                 : pool[next() % pool.size()];
      slot = !slot && segarecomp::sh2::decode(w).delayed;
      code.bytes.push_back(static_cast<uint8_t>(w >> 8));
      code.bytes.push_back(static_cast<uint8_t>(w));
      code.offsets.push_back(2 * k);
    }
    // Every other comparison reads its register further out (ADR 0401), and so do additions
    // (ADR 0404) and loads (ADR 0434), some of them in whole steps.
    for (uint32_t at = 0; at < code.bytes.size(); at += 4) {
      using segarecomp::sh2::Effect;
      const auto i =
          segarecomp::sh2::decode(static_cast<uint16_t>(code.bytes[at] << 8 | code.bytes[at + 1]));
      const bool two = i.effect == Effect::cmp_hs || i.effect == Effect::cmp_hi ||
                       i.effect == Effect::cmp_ge || i.effect == Effect::cmp_gt ||
                       i.effect == Effect::mul_l || i.effect == Effect::muls_w ||
                       i.effect == Effect::dmulu_l ||
                       ((i.effect == Effect::add || i.effect == Effect::subtract ||
                         i.effect == Effect::bit_and) &&
                        i.n != i.m);
      if (two || i.effect == Effect::cmp_pl || i.effect == Effect::cmp_pz ||
          i.effect == Effect::add_constant || i.effect == Effect::extu_w ||
          ((i.effect == Effect::load || i.effect == Effect::literal) && i.width > 1))
        code.wide.push_back(
            {at, static_cast<uint8_t>((two && at % 8) || i.effect == Effect::extu_w ? i.m : i.n),
             at % 16 ? 1 : -65536, at % 24 ? 1u : 32u});
    }
    auto result = segarecomp::sh2::emit(std::cout, none, std::span(&code, 1));
    require(result.error.empty() && result.blocks > 100);
    std::cout << "extern const unsigned char program[8192];\nconst unsigned char program[8192]={";
    for (auto b : code.bytes)
      std::cout << unsigned(b) << ",";
    std::cout << "};\n";
    return 0;
  }
  require(argc == 3 || argc == 4);
  ExecutableImageSet set;
  set.cpu = CpuVariant::sh2;
  set.platform_selector = true;
  if (std::string_view(argv[2]) == "--saturn") {
    // Shared RTS / ADD #1,R8 at +32 in both read-only views.
    auto program = [&](std::vector<uint16_t> words) {
      words.resize(16, 0x0009);
      words.insert(words.end(), {0x000b, 0x7801});
      add(set, 0x8000, words);
    };
    // BSR shared, post 41, poll R4 until 42. Slave polls R3 then replies.
    program({0xb00e, 0xe129, 0x2312, 0x6042, 0x882a, 0x8bfc, 0x001b});
    program({0xb00e, 0x0009, 0x6032, 0x8829, 0x8bfc, 0x7001, 0x2402, 0x001b});
    // IRQ programs share entry and vector PCs. Resume from RTE into SLEEP.
    // R5 points at the peer capture port. R6 supplies the initial SMPC command.
    add(set, 0x9000, {0x2760, 0xe129, 0x2312, 0x2511, 0x001b, 0x001b, 0x6042, 0x002b, 0x7901});
    add(set, 0x9000,
        {0x001b, 0x001b, 0x0009, 0x0009, 0x0009, 0x0009, 0x6032, 0x7001, 0x2402, 0x2501, 0x002b,
         0x7901});
    add(set, 0x06000000, {0xa000, 0x7101, 0x001b}, true);
    set.images.back().mappings.push_back({0x00200000, 0, 6});
    add(set, 0x06000000, {0xa000, 0x7102, 0x001b}, true);
    writer(set);
    // TAS.B, three GBR byte updates, TRAPA #32 and RTE with a slot.
    add(set, 0xb000,
        {0x431b, 0xcd0f, 0xce03, 0xcf40, 0xc320, 0x001b, 0x002b, 0x7401, 0x412f, 0x012f, 0x411f,
         0x011f, 0x001b, 0x0009});
    if (argc == 4) {
      std::ifstream code(argv[3]);
      for (unsigned i = 0; i < 37; ++i) {
        std::vector<uint16_t> words(16);
        for (auto &word : words)
          require(bool(code >> std::hex >> word));
        add(set, 0x060ff800, words);
      }
    }
    // Guarded overlays sharing an entry PC with different first words.
    add(set, 0x060fc000, {0x0009, 0x001b}, true);
    add(set, 0x060fc000, {0x0008, 0x001b}, true);
  } else if (argc == 4 && std::string_view(argv[2]) == "--disc") {
    const auto loaded = load_cue_disc(argv[3]);
    if (!loaded.disc)
      return 2;
    std::vector<saturn::Claim> claims;
    for (unsigned i : {1u, 2u}) {
      // Expected MOV #i,R1 / ADD #4,R1 / SLEEP / NOP, authored independently of media.
      const std::array<uint8_t, 8> bytes{0xe1, static_cast<uint8_t>(i), 0x71, 4, 0, 0x1b, 0, 9};
      claims.push_back({i == 1 ? "BOOT.BIN;1" : "NEXT.BIN;1", sha256_hex(bytes), 0x06000000});
    }
    auto boot = saturn::inspect(*loaded.disc, claims);
    if (!boot)
      return 2;
    std::ofstream header(std::filesystem::path(argv[1]) / "modules.h");
    header << "static const sat_module modules[] = {\n";
    for (const auto &module : boot->modules) {
      const auto &image = module.image;
      const auto &bytes = image.bytes;
      set.images.push_back(image);
      header << "{" << image.id.value << "," << module.block << "," << module.claim.address << ","
             << bytes.size() << ",(const uint8_t[]){";
      for (auto byte : bytes)
        header << unsigned(byte) << ",";
      header << "}},\n";
      std::cout << module.block << " " << module.claim.address << " " << bytes.size() << " "
                << module.claim.digest << "\n";
    }
    header << "};\n";
    require(header.good());
    writer(set);
  } else if (argc == 3) {
    fixture(set, argv[2]);
    timing_rows(set, argv[1]);
    // Load in the BRA slot, then switch to an independently compiled consumer.
    add(set, 0x7100, {0xa000, 0x6102});
    add(set, 0x7104, {0x3218});
    add(set, 0x7200, {0x312d, 0x4512, 0x051a, 0x325c});
  } else {
    // Unknown register jump and its mandatory slot. First eighth is certified code.
    const unsigned size = static_cast<unsigned>(std::stoul(argv[3]));
    require(size >= 64 && size <= 65536 && size % 16 == 0);
    std::vector<uint16_t> words(size / 2, 0x0009);
    words[0] = 0x432b;
    add(set, 0x06000000, words);
    const std::string_view mode = argv[2];
    require(mode == "reach" || mode == "broad" || mode == "hybrid");
    set.images[0].mappings[0].length = mode == "reach" ? 4 : mode == "hybrid" ? size / 8 : size;
  }
  TranslationUnitSharder units(argv[1], "native", {{"sh2", 4, 8}});
  auto result = emit(units.stream(), set);
  require(result.error.empty() && units.finish().empty());
  std::cout << result.candidates << " " << result.entries << "\n";
}
