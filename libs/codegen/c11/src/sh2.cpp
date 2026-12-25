#include "segarecomp/codegen/c11/sh2.hpp"
#include "segarecomp/codegen/c11/source_relative.hpp"
#include "segarecomp/codegen/c11/translation_units.hpp"
#include "segarecomp/cpu/sh2/decode.hpp"
#include <algorithm>
#include <array>
#include <locale>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace segarecomp::sh2 {
namespace {
using Pages = std::map<uint32_t, std::vector<Instruction>>;
std::string reg(unsigned index) { return "s->r[" + std::to_string(index) + "]"; }
std::string special_name(SpecialRegister reg) {
  switch (reg) {
  case SpecialRegister::sr:
    return "s->sr";
  case SpecialRegister::gbr:
    return "s->gbr";
  case SpecialRegister::vbr:
    return "s->vbr";
  case SpecialRegister::mach:
    return "s->mach";
  case SpecialRegister::macl:
    return "s->macl";
  case SpecialRegister::pr:
    return "s->pr";
  }
  throw std::logic_error("invalid SH-2 register");
}
void lower(std::ostream &o, const Instruction &i, bool guarded) {
  using E = Effect;
  const auto n = reg(i.n), m = reg(i.m), imm = std::to_string(i.immediate) + "u";
  o << "case " << i.pc << "u: { /* +" << i.offset << " " << i.form << " */\n";
  if (guarded)
    o << "if(!s->matches || s->matches(s->ctx,s->image,s->pc," << i.word
      << "u)!=1) return SH2_CHANGED;\n";
  if (!i.slot_legal)
    o << "if(s->pending) return sh2_enter(s,6,s->target,0,SH2_ILLEGAL_SLOT,8);\n";
  if (i.effect == E::reject) {
    o << (i.encoding == Encoding::legal
              ? "return s->pending ? SH2_UNSUPPORTED_SLOT : SH2_UNSUPPORTED;"
              : "return sh2_enter(s,4,s->pc,0,SH2_ILLEGAL,8);")
      << "}\n";
    return;
  }
  if (i.effect == E::trap) {
    o << "return sh2_enter(s," << imm << ",s->pc+2u,0,SH2_FRAME_ERROR," << i.states << "u); }\n";
    return;
  }
  const bool conditional = i.flow == Flow::conditional;
  if (conditional)
    o << "const int take=(s->sr&1u)==" << i.when_t << "u;\n";
  if (!i.known_successor)
    o << "if(s->load_interlock && s->previous_load) return SH2_TIMING_UNAVAILABLE;\n";
  o << "unsigned stall=s->load_interlock && (s->previous_load & " << i.consumers << "u);\n";
  if (i.multiplier_memory)
    o << "if(s->multiplier_interlock && s->multiplier_busy) return SH2_TIMING_UNAVAILABLE;\n";
  else if (i.multiplier_access)
    o << "if(s->multiplier_interlock && s->multiplier_busy > " << i.multiplier_access - 1
      << "u) stall=s->multiplier_busy-" << i.multiplier_access - 1 << "u;\n";
  o << "uint64_t total;\nsh2_stop timing=sh2_reserve(s,";
  if (conditional)
    o << "take ? " << i.taken_states << "u : ";
  if (i.effect == E::accumulate)
    o << "s->multiplier_interlock ? 2u : ";
  o << i.states << "u,stall,&total);\nif(timing!=SH2_OK) return timing;\n";
  const auto set_t = [&](const std::string &bit) { o << "s->sr=(s->sr&~1u)|(" << bit << ");"; };
  switch (i.effect) {
  case E::clrmac:
    o << "s->mach=s->macl=0u;";
    break;
  case E::mul_l:
    o << "s->macl=" << n << "*" << m << ";";
    break;
  case E::mulu_w:
    o << "s->macl=(" << n << "&65535u)*(" << m << "&65535u);";
    break;
  case E::muls_w:
    o << "s->macl=(uint32_t)(sh2_signed(" << n << ",2)*sh2_signed(" << m << ",2));";
    break;
  case E::dmuls_l:
    o << "sh2_split(s,(uint64_t)(sh2_signed(" << n << ",4)*sh2_signed(" << m << ",4)));";
    break;
  case E::dmulu_l:
    o << "sh2_split(s,(uint64_t)" << n << "*" << m << ");";
    break;
  case E::accumulate:
    o << "sh2_stop status=sh2_accumulate(s,&" << n << ",&" << m << "," << i.width
      << ");\nif(status!=SH2_OK) return status;\n";
    break;
  case E::div0u:
    o << "s->sr&=~0x301u;";
    break;
  case E::div0s:
    o << "uint32_t q=" << n << ">>31, m=" << m
      << ">>31;\n"
         "s->sr=(s->sr&~0x301u)|(q<<8)|(m<<9)|(q^m);";
    break;
  case E::div1:
    // The shift is visible to the divisor read when the registers alias.
    o << "uint32_t q=s->sr>>8&1u, m=s->sr>>9&1u, sign=" << n << ">>31;\n"
      << "uint32_t shifted=(" << n << "<<1)|(s->sr&1u);\n"
      << n << "=shifted;\n"
      << "uint32_t result=q==m ? shifted-" << m << " : shifted+" << m
      << ";\n"
         "uint32_t wrap=q==m ? result>shifted : result<shifted;\n"
         "q=sign^m^wrap;\n"
      << n << "=result;\ns->sr=(s->sr&~0x101u)|(q<<8)|(q==m);";
    break;
  case E::byte_test:
    o << "uint32_t value=0;\nsh2_stop status=sh2_access(s,s->gbr+s->r[0],1,0,&value);\n"
         "if(status!=SH2_OK) return status;\n";
    set_t("(value&" + imm + ")==0u");
    break;
  case E::byte_update:
  case E::test_and_set: {
    const bool locked = i.effect == E::test_and_set;
    o << "if(!s->update_byte) return SH2_UPDATE_UNAVAILABLE;\n"
         "uint8_t old=0;\nsh2_stop status=s->update_byte(s->ctx,"
      << (locked ? n : "s->gbr+s->r[0]") << "," << i.keep << "u," << i.flip << "u,"
      << (locked ? 1 : 0)
      << ",&old);\n"
         "if(status==SH2_UPDATE_UNAVAILABLE) return status;\n"
         "if(status!=SH2_OK) return SH2_BUS_ERROR;\n";
    if (locked)
      set_t("old==0u");
    break;
  }
  case E::read_special:
  case E::write_special: {
    const bool load = i.effect == E::write_special;
    const auto special = special_name(i.special);
    const auto mask = i.special == SpecialRegister::sr ? "&" + std::to_string(sr_mask) + "u" : "";
    if (i.mode == AddressMode::indirect) {
      o << (load ? special : n) << "=" << (load ? n : special) << mask << ";";
    } else {
      o << "uint32_t value=" << (load ? "0u" : special + mask)
        << ";\n"
           "sh2_stop status=sh2_access(s,"
        << n << (load ? ",4,0" : "-4u,4,1")
        << ",&value);\n"
           "if(status!=SH2_OK) return status;\n";
      if (load)
        o << special << "=value" << mask << ";";
      o << n << (load ? "+=4u;" : "-=4u;");
    }
    break;
  }
  case E::nop:
    break;
  case E::copy:
    o << n << "=" << m << ";";
    break;
  case E::constant:
    o << n << "=" << imm << ";";
    break;
  case E::extend:
    o << n << "=sh2_extend(" << m << "," << i.width << ");";
    break;
  case E::add:
    o << n << "+=" << m << ";";
    break;
  case E::add_constant:
    o << n << "+=" << imm << ";";
    break;
  case E::subtract:
    o << n << "-=" << m << ";";
    break;
  case E::bit_and:
    o << n << "&=" << m << ";";
    break;
  case E::bit_or:
    o << n << "|=" << m << ";";
    break;
  case E::bit_xor:
    o << n << "^=" << m << ";";
    break;
  case E::equal:
    o << "s->sr=(s->sr&~1u)|(" << n << "==" << m << ");";
    break;
  case E::addc:
  case E::subc:
  case E::negc: {
    // Capture both operands and incoming T before either output changes.
    const bool add = i.effect == E::addc;
    o << "const uint64_t wide=(uint64_t)" << (i.effect == E::negc ? "0u" : n) << (add ? "+" : "-")
      << m << (add ? "+" : "-") << "(s->sr&1u);" << n << "=(uint32_t)wide;";
    set_t("wide>UINT32_MAX");
    break;
  }
  case E::addv:
  case E::subv: {
    const bool add = i.effect == E::addv;
    o << "const uint32_t a=" << n << ",b=" << m << ";" << n << "=a" << (add ? "+" : "-") << "b;";
    set_t(std::string(add ? "(~(a^b)" : "((a^b)") + "&(a^" + n + "))>>31");
    break;
  }
  case E::neg:
    o << n << "=0u-" << m << ";";
    break;
  case E::cmp_eq_imm:
    set_t(n + "==" + imm);
    break;
  case E::cmp_hs:
    set_t(n + ">=" + m);
    break;
  case E::cmp_hi:
    set_t(n + ">" + m);
    break;
  case E::cmp_ge:
  case E::cmp_gt:
    // Bias sign bits to compare signed values without converting to signed C integers.
    set_t("(" + n + "^0x80000000u)" + (i.effect == E::cmp_ge ? ">=" : ">") + "(" + m +
          "^0x80000000u)");
    break;
  case E::cmp_pl:
    set_t(n + "!=0u && " + n + "<0x80000000u");
    break;
  case E::cmp_pz:
    set_t(n + "<0x80000000u");
    break;
  case E::cmp_str:
    o << "const uint32_t diff=" << n << "^" << m << ";";
    set_t("!(diff&0xffu)||!(diff&0xff00u)||!(diff&0xff0000u)||!(diff&0xff000000u)");
    break;
  case E::dt:
    o << n << "-=1u;";
    set_t(n + "==0u");
    break;
  case E::movt:
    o << n << "=s->sr&1u;";
    break;
  case E::sett:
    o << "s->sr|=1u;";
    break;
  case E::clrt:
    o << "s->sr&=~1u;";
    break;
  case E::swap_b:
    o << n << "=(" << m << "&0xffff0000u)|((" << m << "&255u)<<8)|((" << m << ">>8)&255u);";
    break;
  case E::swap_w:
    o << n << "=(" << m << "<<16)|(" << m << ">>16);";
    break;
  case E::xtrct:
    o << n << "=(" << m << "<<16)|(" << n << ">>16);";
    break;
  case E::extu_b:
    o << n << "=" << m << "&255u;";
    break;
  case E::extu_w:
    o << n << "=" << m << "&65535u;";
    break;
  case E::bit_not:
    o << n << "=~" << m << ";";
    break;
  case E::and_imm:
    o << n << "&=" << imm << ";";
    break;
  case E::or_imm:
    o << n << "|=" << imm << ";";
    break;
  case E::xor_imm:
    o << n << "^=" << imm << ";";
    break;
  case E::tst:
  case E::tst_imm:
    set_t("(" + n + "&" + (i.effect == E::tst ? m : imm) + ")==0u");
    break;
  case E::shift_left:
    o << n << "<<=" << imm << ";";
    break;
  case E::shift_right:
    o << n << ">>=" << imm << ";";
    break;
  case E::shll:
  case E::rotl:
  case E::rotcl:
    o << "const uint32_t out=" << n << ">>31;" << n << "=(" << n << "<<1)";
    if (i.effect == E::rotl)
      o << "|out";
    if (i.effect == E::rotcl)
      o << "|(s->sr&1u)";
    o << ";";
    set_t("out");
    break;
  case E::shlr:
  case E::shar:
  case E::rotr:
  case E::rotcr:
    o << "const uint32_t out=" << n << "&1u;" << n << "=(" << n << ">>1)";
    if (i.effect == E::rotr)
      o << "|(out<<31)";
    if (i.effect == E::rotcr)
      o << "|((s->sr&1u)<<31)";
    if (i.effect == E::shar)
      o << "|(" << n << "&0x80000000u)";
    o << ";";
    set_t("out");
    break;
  case E::mova:
    o << "s->r[0]=((s->pending?s->target+2u:s->pc+4u)&~3u)+" << imm << ";";
    break;
  case E::load:
  case E::store:
  case E::literal: {
    const bool write = i.effect == E::store;
    const auto &base = write ? n : m;
    o << "sh2_stop status=sh2_access(s,";
    if (i.effect == E::literal) {
      o << "((s->pending?s->target+2u:s->pc+4u)";
      if (i.width == 4)
        o << "&~3u";
      o << ")+" << imm;
    } else {
      o << (i.mode == AddressMode::gbr ? "s->gbr" : base);
      switch (i.mode) {
      case AddressMode::indirect:
      case AddressMode::postincrement:
        break;
      case AddressMode::predecrement:
        o << "-" << i.width << "u";
        break;
      case AddressMode::indexed:
        o << "+s->r[0]";
        break;
      case AddressMode::displacement:
      case AddressMode::gbr:
        o << "+" << imm;
        break;
      }
    }
    o << "," << i.width << "," << (write ? 1 : 0) << ",&" << (write ? m : n)
      << ");\nif(status!=SH2_OK) return status;\n";
    // Commit address updates only after the access succeeds. Self-stores read the old value.
    if (i.mode == AddressMode::predecrement)
      o << base << "-=" << i.width << "u;";
    if (i.mode == AddressMode::postincrement)
      o << base << "+=" << i.width << "u;";
    break;
  }
  case E::sleep:
    o << "if(s->pending) return SH2_UNSUPPORTED_SLOT;\ns->sleeping=1;";
    break;
  case E::exception_return:
    o << "sh2_stop status=sh2_return(s);\nif(status!=SH2_OK) return status;\n";
    break;
  case E::transfer: {
    o << (i.delayed ? "s->target=" : "s->pc=");
    if (conditional)
      o << "take?" << imm << ":" << (i.pc + (i.delayed ? 4u : 2u)) << "u";
    else if (i.register_relative)
      o << "s->pc+4u+" << n;
    else if (i.flow == Flow::ret)
      o << "s->pr";
    else if (i.flow == Flow::jump || i.flow == Flow::indirect_call)
      o << n;
    else
      o << imm;
    o << ";";
    if (i.flow == Flow::call || i.flow == Flow::indirect_call)
      o << "s->pr=s->pc+4u;";
    break;
  }
  case E::trap:
  case E::reject:
    return;
  }
  o << "\ns->inhibit=" << i.inhibits_interrupt << ";";
  if (i.delayed)
    o << "s->untaken=" << (conditional ? "!take" : "0")
      << ";s->pending=1;s->pc+=2u;s->slot_image=s->image;s->slot_pc=s->pc;";
  else if (i.effect != E::transfer)
    o << "\nif(s->pending){s->pc=s->target;sh2_clear_slot(s);}else{s->pc+=2u;}";
  o << "\nsh2_commit(s,total," << i.loaded << "u," << i.multiplier_delay << "u);return "
    << (i.effect == E::sleep ? "SH2_SLEEPING" : "SH2_OK") << ";}\n";
}
// One body per instruction word, valid at every PC: the guarded lowering at three PCs with every
// PC-derived literal rewritten relative to the instruction's own runtime address (ADR 0207's
// derivation, unchanged). The case line is dropped; the comment carries no offset.
std::optional<std::string> shared_body(uint16_t word, std::string &error) {
  const std::array<uint32_t, 3> pcs{0x00100000u, 0x00200000u, 0x00300004u};
  std::array<std::string, 3> texts;
  for (size_t k = 0; k < 3; ++k) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    lower(o, decode(word, pcs[k], 0), true);
    auto text = o.str();
    auto line = text.find('\n');
    if (line == std::string::npos)
      return {};
    texts[k] = text.substr(line + 1);
  }
  auto derived = derive_source_relative_text(texts, pcs, "pc0");
  if (derived.status != SourceRelativeStatus::ok) {
    error = std::string("shared body refused: ") + source_relative_status_name(derived.status);
    return {};
  }
  return derived.text;
}
} // namespace
Emission emit(std::ostream &out, const ExecutableImageSet &images,
              std::span<const DynamicImage> dynamic) {
  if (images.cpu != CpuVariant::sh2 || images.images.empty())
    return {"invalid SH2 input"};
  const auto validation = validate_executable_image_set(images);
  if (!validation.ok())
    return {std::string(image_validation_error_name(validation.error))};
  Emission result;
  std::map<uint32_t, Pages> modules;
  for (const auto &image : images.images) {
    if (image.verification == ImageVerification::structural)
      return {"unsupported structural verification"};
    const auto bytes = executable_image_bytes(images, image);
    for (const auto &map : image.mappings) {
      const auto start = map.execution_base + map.first_offset;
      if (uint64_t{map.first_offset} + map.length > (uint64_t{1} << 32))
        return {"image offset overflow"};
      if ((start | map.length) & 1u)
        return {"unaligned instruction span"};
      for (uint32_t j = 0; j < map.length; j += 2) {
        const auto offset = map.first_offset + j;
        const auto word = static_cast<uint16_t>((bytes[offset] << 8) | bytes[offset + 1]);
        const auto i = decode(word, start + j, offset);
        modules[image.id.value][i.pc >> 8].push_back(i);
        ++result.candidates;
        if (i.effect != Effect::reject)
          ++result.entries;
      }
    }
  }
  // Numeric constants must not depend on the caller's formatting flags.
  std::ios saved(nullptr);
  saved.copyfmt(out);
  out.imbue(std::locale::classic());
  out.flags(std::ios::dec);
  out.width(0);
  shard_begin_header(out);
  out << "#include \"segarecomp/codegen/c11/runtime/sh2_runtime.h\"\n";
  shard_end_header(out);
  for (const auto &[id, pages] : modules) {
    for (const auto &[page, rows] : pages) {
      auto declaration =
          "sh2_stop sh2_i" + std::to_string(id) + "_p" + std::to_string(page) + "(sh2_state *s)";
      ShardUnitScope scope(out, "sh2", page << 8, declaration);
      out << "static " << declaration << " {switch(s->pc){\n";
      for (const auto &i : rows)
        lower(out, i, images.images[id - 1].verification == ImageVerification::byte_identity);
      out << "default:return s->pending?SH2_MISSING_SLOT:SH2_MISSING;}}\n";
    }
  }
  // Shared bodies and the admitted offsets of every dynamic image. Only an admitted offset of
  // the selected image dispatches; the body still compares the live word before any effect.
  std::set<uint16_t> words;
  std::set<uint32_t> ids;
  for (const auto &image : dynamic) {
    if (image.id <= images.images.size() || !ids.insert(image.id).second)
      return {"invalid dynamic image id"};
    uint32_t previous = 0;
    for (size_t k = 0; k < image.offsets.size(); ++k) {
      auto offset = image.offsets[k];
      if ((offset & 1u) || uint64_t{offset} + 2 > image.bytes.size() || (k && offset <= previous))
        return {"invalid dynamic offset"};
      previous = offset;
      words.insert(static_cast<uint16_t>((image.bytes[offset] << 8) | image.bytes[offset + 1]));
      ++result.candidates;
      ++result.entries;
    }
  }
  for (const auto &image : dynamic)
    for (auto [offset, word] : image.variants) {
      if (!std::binary_search(image.offsets.begin(), image.offsets.end(), offset))
        return {"a variant of code that is not admitted"};
      words.insert(word);
    }
  for (auto word : words) {
    std::string error;
    auto body = shared_body(word, error);
    if (!body)
      return {error.empty() ? "shared body failure" : error};
    auto declaration = "sh2_stop sh2_w" + std::to_string(word) + "(sh2_state *s)";
    ShardUnitScope scope(out, "sh2", (uint64_t{1} << 40) + word, declaration);
    out << "static " << declaration << "{const uint32_t pc0=s->pc;(void)pc0;{\n" << *body << "}\n";
  }
  result.shared_bodies = words.size();
  // One body table for every image: a dynamic image holds only the instruction
  // word at each admitted offset, and one bit an offset that says it is one.
  if (!dynamic.empty()) {
    out << "static sh2_stop (*const sh2_words[65536])(sh2_state *)={";
    for (auto word : words)
      out << "[" << word << "]=sh2_w" << word << ",\n";
    out << "};\n";
  }
  for (const auto &image : dynamic) {
    const size_t end = image.offsets.empty() ? 0 : image.offsets.back() / 2 + 1;
    std::vector<uint32_t> code(end), bits(end / 32 + 1);
    for (auto offset : image.offsets) {
      code[offset / 2] = static_cast<uint32_t>((image.bytes[offset] << 8) | image.bytes[offset + 1]);
      bits[offset / 64] |= 1u << (offset / 2 % 32);
    }
    out << "static const uint16_t sh2_d" << image.id << "_w[]={";
    for (size_t k = 0; k < end; ++k)
      out << code[k] << (k % 32 == 31 ? ",\n" : ",");
    out << "0};\nstatic const uint32_t sh2_d" << image.id << "_a[]={";
    for (auto b : bits)
      out << b << "u,";
    out << "0u};\n";
    // A rewritten word: the body of its placed value has refused without any effect.
    if (!image.variants.empty()) {
      out << "static sh2_stop sh2_d" << image.id << "_v(sh2_state *s,uint32_t o){sh2_stop r=SH2_CHANGED;\n";
      for (auto [offset, word] : image.variants)
        out << "if(o==" << offset << "u&&r==SH2_CHANGED)r=sh2_words[" << word << "](s);\n";
      out << "return r;}\n";
    }
  }
  out << "static inline sh2_stop dispatch(sh2_state *s){switch(s->image){\n";
  for (const auto &[id, pages] : modules) {
    out << "case " << id << "u:switch(s->pc>>8){\n";
    for (const auto &p : pages)
      out << "case " << p.first << "u:return sh2_i" << id << "_p" << p.first << "(s);\n";
    out << "}break;\n";
  }
  for (const auto &image : dynamic)
    out << "case " << image.id << "u:{const uint32_t o=s->pc-s->dynamic_base;if(!(o&1u)&&o<"
        << (image.offsets.empty() ? 0 : image.offsets.back() + 2) << "u&&(sh2_d" << image.id
        << "_a[o/64u]>>(o/2u%32u)&1u))"
        << (image.variants.empty() ? "return " : "{const sh2_stop r=") << "sh2_words[sh2_d" << image.id
        << "_w[o/2u]](s);"
        << (image.variants.empty() ? ""
                                   : "return r==SH2_CHANGED?sh2_d" + std::to_string(image.id) + "_v(s,o):r;}")
        << "}break;\n";
  out << "}return s->pending?SH2_MISSING_SLOT:SH2_MISSING;}\n"
         "static sh2_stop step(sh2_state *s){\n"
         "sh2_stop event=sh2_boundary(s);if(event!=SH2_OK)return event;\nreturn dispatch(s);}\n"
         "sh2_stop sh2_burst(sh2_state *s,sh2_span *b){uint32_t from;do{from=s->pc;"
         "const uint64_t issue=s->cycles+b->waited;sh2_stop status=dispatch(s);"
         "if(status!=SH2_OK){if(status==SH2_SLEEPING)b->last=issue;return status;}"
         "b->last=issue;b->from=from;if(*b->wait){b->waited+=*b->wait;*b->wait=0;}}while(s->cycles+b->waited<b->until&&s->pc>from&&s->pc!=b->stop[0]&&s->pc!=b->stop[1]);"
         "return SH2_BUDGET;}\n"
         "sh2_stop sh2_run(sh2_state *s,uint64_t budget){while(budget){sh2_stop "
         "status=step(s);if(status!=SH2_OK)return status;--budget;}return SH2_BUDGET;}\n";
  out.copyfmt(saved);
  if (!out)
    result.error = "output failure";
  return result;
}
} // namespace segarecomp::sh2
