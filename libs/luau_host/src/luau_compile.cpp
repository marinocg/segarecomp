// SEG-137-T003 (ADR 0294): the trusted Luau compile step and the bytecode provenance check. See luau_host.hpp. The stored form and its reader are in luau_stored.cpp.
#include "luau_internal.hpp"

#include "luacode.h"

#include "Luau/Allocator.h"
#include "Luau/Ast.h"
#include "Luau/Parser.h"

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <set>

namespace segarecomp::luau {

namespace {
constexpr std::size_t kMaxMessage = 200;
}  // namespace

namespace {
// What a SOURCE can do to the compiler options the host passes (third_party/luau Compiler.cpp, compileOrThrow). The pinned compiler writes its options in exactly two places: for the header hot
// comments `--!optimize N` and `--!native`, and when ANY function, used or not, carries the `@native` (`@[native]`) attribute. Each raises or changes the optimization level, and at level 2
// builtin calls are folded into constants while compiling, which no setting of the VM reaches (`vector.create` came back although `vector` is absent). Both tests here are the compiler's own, on
// the same parser: hot comments, and AstExprFunction::hasNativeAttribute over the whole tree. Other directives (`--!strict`, `--!nolint`, ...) and attributes change nothing and stay allowed.
// A compiler update must re-read compileOrThrow for new places that write the options.
struct NativeAttribute : Luau::AstVisitor {
  const Luau::AstExprFunction *found = nullptr;
  bool visit(Luau::AstExprFunction *function) override {
    if (found == nullptr && function->hasNativeAttribute()) found = function;
    return true;
  }
};
std::optional<Diagnostic> compile_directive(std::string_view path, std::string_view source) {
  Luau::Allocator allocator;
  Luau::AstNameTable names(allocator);
  const Luau::ParseResult parsed = Luau::Parser::parse(source.data(), source.size(), names, allocator);
  for (const Luau::HotComment &comment : parsed.hotcomments)
    if (comment.header && (comment.content == "native" || comment.content.compare(0, 9, "optimize ") == 0))
      return Diagnostic{std::string(path), static_cast<unsigned>(comment.location.begin.line) + 1U, "the compile directive --!" + std::string(comment.content.compare(0, 9, "optimize ") == 0 ? "optimize" : "native") + " is not allowed"};
  if (parsed.errors.empty() && parsed.root != nullptr) {   // a source that does not parse is reported by the compiler
    NativeAttribute native;
    parsed.root->visit(&native);
    if (native.found != nullptr)
      return Diagnostic{std::string(path), static_cast<unsigned>(native.found->location.begin.line) + 1U, "the compile directive @native (a function attribute) is not allowed"};
  }
  return std::nullopt;
}

// The scripts of one mod share ONE environment, but the compiler sees one script at a time: it would run a fastcall or a specialised `ipairs`/`pairs` loop in script B although script A
// assigns `math`, `type` or `ipairs`. So every global that any script of the mod assigns is passed to the compiler as mutable. These are the three statement forms of the compiler's own value
// tracker (ValueTracking.cpp); there is no other way to write the environment (no `_G`, `getfenv` or `setfenv`). A script's own assignments take precedence in the compiler, so a
// single-script mod compiles to the same bytes with or without the list.
struct AssignedGlobals : Luau::AstVisitor {
  std::set<std::string> names;
  void add(const Luau::AstExpr *target) {
    if (const auto *global = const_cast<Luau::AstExpr *>(target)->as<Luau::AstExprGlobal>()) names.insert(global->name.value);
  }
  bool visit(Luau::AstStatAssign *node) override {
    for (std::size_t i = 0; i < node->vars.size; ++i) add(node->vars.data[i]);
    return true;
  }
  bool visit(Luau::AstStatCompoundAssign *node) override {
    add(node->var);
    return true;
  }
  bool visit(Luau::AstStatFunction *node) override {
    add(node->name);
    return true;
  }
};
void assigned_globals(std::string_view source, std::set<std::string> &out) {
  Luau::Allocator allocator;
  Luau::AstNameTable names(allocator);
  const Luau::ParseResult parsed = Luau::Parser::parse(source.data(), source.size(), names, allocator);
  if (parsed.root == nullptr) return;   // the compile of this script reports the error
  AssignedGlobals globals;
  parsed.root->visit(&globals);
  out.insert(globals.names.begin(), globals.names.end());
}
}  // namespace

SourceCompile compile_source(std::string_view path, std::string_view source, const std::set<std::string> &shared_globals) {
  SourceCompile out;
  if (std::optional<Diagnostic> directive = compile_directive(path, source)) {
    out.diagnostic = std::move(*directive);
    return out;
  }
  // Part of the restriction: a FASTCALL runs the VM's own C builtin without reading the globals, so every builtin the host removes (rawlen, `vector`, `integer`) or replaces (getmetatable,
  // tostring, math.random) is listed here. The pinned compiler honors every entry whatever the script writes (local patch, third_party/luau/PIN.txt). All other builtins keep their fastcalls.
  static const char *const disabled_builtins[] = {"getmetatable", "tostring", "math.random", "math.randomseed", "rawlen",
#define SEGARECOMP_ABSENT(lib) lib ".create", lib ".magnitude", lib ".normalize", lib ".cross", lib ".dot", lib ".floor", lib ".ceil", lib ".abs", lib ".sign", lib ".clamp", lib ".min", lib ".max", \
    lib ".lerp", lib ".add", lib ".sub", lib ".mod", lib ".mul", lib ".div", lib ".idiv", lib ".udiv", lib ".rem", lib ".urem", lib ".neg", lib ".band", lib ".bor", lib ".bxor", lib ".bnot", \
    lib ".btest", lib ".bswap", lib ".lt", lib ".le", lib ".ult", lib ".ule", lib ".gt", lib ".ge", lib ".ugt", lib ".uge", lib ".lshift", lib ".rshift", lib ".arshift", lib ".lrotate", lib ".rrotate", \
    lib ".countrz", lib ".countlz", lib ".extract", lib ".tonumber"
      SEGARECOMP_ABSENT("vector"), SEGARECOMP_ABSENT("integer"),
#undef SEGARECOMP_ABSENT
      nullptr};
  std::vector<const char *> mutable_globals;
  for (const std::string &name : shared_globals) mutable_globals.push_back(name.c_str());
  mutable_globals.push_back(nullptr);
  lua_CompileOptions options{};
  options.disabledBuiltins = disabled_builtins;
  options.mutableGlobals = mutable_globals.data();
  options.optimizationLevel = 1;
  options.debugLevel = 0;
  options.typeInfoLevel = 0;
  options.coverageLevel = 0;
  std::size_t size = 0;
  char *raw = luau_compile(source.data(), source.size(), &options, &size);
  if (raw == nullptr || size == 0) {
    std::free(raw);
    out.diagnostic = {std::string(path), 1, "the compiler produced no output"};
    return out;
  }
  if (raw[0] == 0) {   // error bytecode: 0, then ":<line>: <message>"
    std::string text(raw + 1, size - 1);
    std::free(raw);
    unsigned line = 1;
    std::string message = text;
    if (!text.empty() && text[0] == ':') {
      std::size_t i = 1;
      unsigned long v = 0;
      while (i < text.size() && text[i] >= '0' && text[i] <= '9' && i < 10) v = v * 10 + static_cast<unsigned long>(text[i++] - '0');
      if (i > 1 && i < text.size() && text[i] == ':') {
        line = static_cast<unsigned>(v);
        message = text.substr(i + 1);
        while (!message.empty() && message.front() == ' ') message.erase(message.begin());
      }
    }
    const std::size_t nl = message.find('\n');
    if (nl != std::string::npos) message.resize(nl);
    if (message.size() > kMaxMessage) message.resize(kMaxMessage);
    out.diagnostic = {std::string(path), line, message};
    return out;
  }
  out.bytecode.assign(reinterpret_cast<const std::uint8_t *>(raw), reinterpret_cast<const std::uint8_t *>(raw) + size);
  std::free(raw);
  out.ok = true;
  return out;
}

CompileResult compile_mod(const mod::Package &package) {
  CompileResult r;
  const auto started = std::chrono::steady_clock::now();
  std::vector<CompiledScript> scripts;
  std::size_t total = 0;
  std::set<std::string> shared_globals;
  for (const mod::Payload &p : package.manifest.payloads) {
    const auto it = package.files.find(p.path);
    if (p.kind == "luau-source" && it != package.files.end()) assigned_globals({reinterpret_cast<const char *>(it->second.data()), it->second.size()}, shared_globals);
  }
  for (const mod::Payload &p : package.manifest.payloads) {
    if (p.kind != "luau-source") continue;
    const auto it = package.files.find(p.path);
    if (it == package.files.end()) {
      r.rejection = {"E_LUAU_COMPILED_MISMATCH", "a luau-source payload has no bytes"};
      return r;
    }
    const std::string_view source(reinterpret_cast<const char *>(it->second.data()), it->second.size());
    SourceCompile c = compile_source(p.path, source, shared_globals);
    if (!c.ok) {
      r.rejection = {"E_LUAU_SYNTAX", c.diagnostic.text()};
      r.diagnostic = c.diagnostic;
      return r;
    }
    total += c.bytecode.size();
    if (total > kMaxBytecodeBytes) {
      r.rejection = {"E_LUAU_COMPILE_LIMIT", "the compiled bytecode of the mod exceeds the per-mod limit"};
      return r;
    }
    CompiledScript s;
    s.path = p.path;
    s.source_sha256 = p.sha256;
    s.bytecode_sha256 = digest_of(c.bytecode);
    s.bytecode = std::move(c.bytecode);
    scripts.push_back(std::move(s));
  }
  if (std::chrono::steady_clock::now() - started > std::chrono::seconds(kCompileSecondsMax)) {
    r.rejection = {"E_LUAU_COMPILE_LIMIT", "compiling the mod exceeded the per-mod time limit"};
    return r;
  }
  if (!scripts.empty()) r.compiled = CompiledAccess::make(package.identity, std::move(scripts));
  r.ok = true;
  return r;
}

CompileResult verify_compiled(const mod::Package &package, std::span<const std::uint8_t> stored, std::string_view expected_digest) {
  CompileResult r = load_stored(package.identity, stored, expected_digest);
  if (!r.ok) return r;
  const auto fail = [&r](std::string why) { r.ok = false; r.rejection = mismatch(std::move(why)); r.compiled = CompiledMod{}; return std::move(r); };
  // Exactly the package's luau-source payloads, each with its verified source digest.
  std::vector<std::pair<std::string, std::string>> expected;
  for (const mod::Payload &p : package.manifest.payloads)
    if (p.kind == "luau-source") expected.emplace_back(p.path, p.sha256);
  std::sort(expected.begin(), expected.end());
  const std::vector<CompiledScript> &scripts = r.compiled.scripts();
  if (expected.size() != scripts.size()) return fail("the compiled output does not cover the package's scripts");
  for (std::size_t i = 0; i < scripts.size(); ++i)
    if (scripts[i].path != expected[i].first || scripts[i].source_sha256 != expected[i].second) return fail("the compiled output does not match the package's scripts");
  return r;
}

}  // namespace segarecomp::luau
