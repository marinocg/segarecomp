// SEG-144-T003: an adversarial suite written to BREAK the Luau restrictions of docs/architecture/luau-trust-policy.md (SEG-133-T005), not to demonstrate them. Every case names the rule it
// attacks; the rule table below is the policy's rule list, and the program fails when a case fails OR when a rule has no case (and no named owning test), so the matrix it prints cannot
// silently lose a rule. Synthetic scripts only. It also runs under ASan/UBSan (CI job `luau-sanitizers`).
//
// usage: luau_adversarial_test <repo-root>
#include "segarecomp/luau_api.hpp"
#include "segarecomp/luau_host.hpp"
#include "segarecomp/luau_phase_provider.hpp"
#include "segarecomp/sha256.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace segarecomp;

namespace {

// ---------------------------------------------------------------- the policy rules (id -> statement) and the cases that attacked each of them
struct Rule {
  const char *id, *statement;
  const char *delegated;   // a rule this program cannot attack in process names the CTest suite that does; nullptr = needs a case here
};
constexpr Rule kRules[] = {
    {"2.1", "packages carry source only; no bytecode is accepted from a package", nullptr},
    {"2.2", "a luau-source with control bytes or DEL is refused (E_LUAU_BYTECODE)", nullptr},
    {"2.3", "no JIT and no runtime code loading", nullptr},
    {"2.4-source", "source and bytecode size limits; hostile source ends in a diagnostic", nullptr},
    {"2.4-process", "the compile child is killed at 5 s and 256 MiB", "mod_luau_test"},
    {"2.5", "the compile output is deterministic", nullptr},
    {"3-vm", "one VM per mod: nothing is shared between mods", nullptr},
    {"3-state", "state lives only in the value save() returns", nullptr},
    {"3-whitelist", "only the named base functions and library members exist", nullptr},
    {"3-disallowed", "disallowed names are unreachable, including through compiler fastcalls", nullptr},
    {"3-readonly", "libraries and the host table are read-only; the string metatable is unreachable", nullptr},
    {"3-shared-environment", "the scripts of one mod see each other's current globals and overrides, and loading runs no script code through imports", nullptr},
    {"3-random", "math.random is seeded from identity, frame and callback index; no host RNG or clock", nullptr},
    {"3-address", "no host address is observable, so no run depends on one", nullptr},
    {"3-faults", "a fault disables the mod and pcall cannot clear it", nullptr},
    {"4-memory", "hard memory quota; the host stays usable", nullptr},
    {"4-budget", "per-callback and per-frame instruction budgets", nullptr},
    {"4-depth", "call depth limit", nullptr},
    {"4-watchdog", "a watchdog fault marks the session non-deterministic", nullptr},
    {"4-log", "sega.log is bounded per line and per callback", nullptr},
    {"4-bulk-read", "no binding returns more than 4096 bytes in one transfer", nullptr},
    {"4-state", "saved state is at most 64 KiB and 8 levels, with no unserializable value", nullptr},
    {"4-request", "a package may lower limits, never raise them", nullptr},
    {"5-capability", "an ungranted binding is a capability fault", nullptr},
    {"5-copy", "values cross by copy; only numbers, strings and plain state tables", nullptr},
    {"5-render", "render is read-only (here: the VM's own phase gates; writes, input and audio are refused by the mod scheduler, luau_phase_scheduler_test)", "luau_phase_scheduler_test"},
    {"5-validation", "every argument is type and range checked", nullptr},
    {"5-ambient", "no filesystem, network, process, clock or environment access", nullptr},
    {"6-classes", "data, luau and native trust classes are distinct", nullptr},
    {"6-sheet", "the install sheet states each class and binds consent to the identity", "mod_luau_api_test"},
    {"7-claims", "user documentation promises only what is tested and never calls Luau safe", nullptr},
};

std::string g_root;   // the repository root (argv[1])
std::map<std::string, std::pair<unsigned, unsigned>> g_results;   // rule -> (passed, failed)
std::string g_rule;
void rule(const char *id) {
  bool known = false;
  for (const Rule &r : kRules) known = known || std::strcmp(r.id, id) == 0;
  if (!known) { std::fprintf(stderr, "unknown rule id %s\n", id); std::exit(2); }
  g_rule = id;
}
void check(bool ok, const std::string &what) {
  auto &r = g_results[g_rule];
  if (ok) { ++r.first; return; }
  ++r.second;
  std::fprintf(stderr, "FAIL [rule %s]: %s\n", g_rule.c_str(), what.c_str());
}

std::vector<std::uint8_t> bytes_of(const std::string &s) { return {s.begin(), s.end()}; }

mod::Manifest manifest_for(const std::map<std::string, std::string> &scripts) {
  mod::Manifest m;
  m.id = "adversary";
  m.version = "1.0.0";
  m.name = "Adversary";
  m.platform = "genesis";
  m.source_kind = "cartridge-image";
  m.revisions.push_back({"rev-a", std::string(64, 'a'), ""});
  m.capabilities = {"host.log"};
  for (const auto &[path, text] : scripts) {
    mod::Payload p;
    p.kind = "luau-source";
    p.path = path;
    p.size = text.size();
    p.sha256 = sha256_hex(bytes_of(text));
    p.role = "script";
    m.payloads.push_back(p);
  }
  return m;
}
// The package exactly as the product would read it: packed, then re-read by the schema 3 reader.
mod::Package package_of(const std::map<std::string, std::string> &scripts) {
  std::map<std::string, std::vector<std::uint8_t>> files;
  for (const auto &[path, text] : scripts) files[path] = bytes_of(text);
  return mod::read_package(mod::pack_package(manifest_for(scripts), files));
}

luau::Limits deterministic_limits() {   // the deterministic limits decide; the watchdog has its own case (sanitizer builds are slow)
  luau::Limits l;
  l.callback_watchdog_ms = 0;
  l.frame_watchdog_ms = 0;
  return l;
}

struct Run {
  bool compiled = false;
  std::string compile_error;
  std::unique_ptr<luau::Vm> vm;
  luau::CallResult result;
  std::string global(const char *name = "R") const { return vm ? vm->describe_global(name) : "no-vm"; }
};
Run run(const std::string &source, const luau::Limits &limits = deterministic_limits(), const luau::HostConfig *host = nullptr) {
  Run r;
  const mod::Package p = package_of({{"scripts/main.luau", source}});
  if (!p.ok) { r.compile_error = p.rejection.code + " " + p.rejection.message; return r; }
  const luau::CompileResult c = luau::compile_mod(p);
  if (!c.ok) { r.compile_error = c.rejection.code + " " + c.rejection.message; return r; }
  r.compiled = true;
  r.vm = host != nullptr ? luau::Vm::create(p.identity, limits, *host) : luau::Vm::create(p.identity, limits);
  r.result = r.vm->load(c.compiled);
  return r;
}
void expect_value(const std::string &source, const std::string &value, const std::string &what) {
  const Run r = run(source);
  check(r.compiled && r.result.ok && r.global() == value, what + ": got " + (r.compiled ? r.global() + " " + r.result.message : r.compile_error));
}
void expect_fault(const std::string &source, luau::Fault fault, const std::string &what, const luau::Limits &limits = deterministic_limits()) {
  const Run r = run(source, limits);
  check(r.compiled && !r.result.ok && r.result.fault == fault && r.vm->disabled(),
        what + ": got " + (r.compiled ? std::string(luau::fault_name(r.result.fault)) + " " + r.result.message : r.compile_error));
}

// A host with recorded services: the guest "memory" is a counter of calls, so a script that reaches a service it must not reach is visible.
struct Fake {
  unsigned reads = 0, writes = 0, input_sets = 0, commands = 0;
};
luau::HostServices services(Fake &f) {
  luau::HostServices s;
  s.ctx = &f;
  s.read = [](void *c, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t *v) { ++static_cast<Fake *>(c)->reads; *v = 7; return 0; };
  s.write = [](void *c, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) { ++static_cast<Fake *>(c)->writes; return 0; };
  s.input_get = [](void *, std::uint32_t, std::uint32_t *v) { *v = 3; return 0; };
  s.input_set = [](void *c, std::uint32_t, std::uint32_t) { ++static_cast<Fake *>(c)->input_sets; return 0; };
  s.audio_command = [](void *c, int, const char *) { ++static_cast<Fake *>(c)->commands; return 0; };
  s.audio_event = [](void *, const char *, char out[33]) { std::strcpy(out, "jump"); return 0; };
  return s;
}
const std::vector<std::string> kAllCapabilities = {"host.log", "overlay.rgba", "frame.work_ram", "memory.read.m68k.work_ram", "memory.write.m68k.work_ram", "input.read", "input.intercept",
                                                   "state.mod", "audio.command.send", "audio.event.read"};

struct Callback {
  luau::CallResult result;
  luau::Output out;
  Fake fake;
};
Callback callback(const std::string &body, const char *name, const std::vector<std::string> &capabilities = kAllCapabilities) {
  Callback c;
  luau::HostConfig host;
  host.capabilities = capabilities;
  Run r = run(std::string("function ") + name + "(frame)\n" + body + "\nend\n", deterministic_limits(), &host);
  if (!r.compiled || !r.result.ok) {
    c.result = r.result;
    c.result.ok = false;
    c.result.message = r.compile_error + r.result.message;
    return c;
  }
  const luau::HostServices s = services(c.fake);
  luau::FrameInput in;
  in.number = 5;
  in.values = {{"score", 10}};
  in.services = &s;
  c.result = r.vm->run_callback(name, in, 1, c.out);
  return c;
}
void expect_callback_fault(const std::string &body, const char *name, luau::Fault fault, const std::string &what, const std::vector<std::string> &capabilities = kAllCapabilities) {
  const Callback c = callback(body, name, capabilities);
  check(!c.result.ok && c.result.fault == fault && c.out.log.empty() && c.out.overlay.empty() && c.fake.writes == 0 && c.fake.input_sets == 0 && c.fake.commands == 0,
        what + ": got " + std::string(luau::fault_name(c.result.fault)) + " " + c.result.message);
}

// A mod of several scripts shares one environment. Its scripts load in path order, then `frame_begin` and `frame_end` run for two frames; `R` is what the last reader stored.
std::string multi_script(const std::map<std::string, std::string> &scripts) {
  const mod::Package p = package_of(scripts);
  if (!p.ok) return "package " + p.rejection.code;
  const luau::CompileResult c = luau::compile_mod(p);
  if (!c.ok) return "compile " + c.rejection.message;
  luau::HostConfig host;
  host.capabilities = kAllCapabilities;
  auto vm = luau::Vm::create(p.identity, deterministic_limits(), host);
  const luau::CallResult loaded = vm->load(c.compiled);
  if (!loaded.ok) return "load " + loaded.message;
  Fake fake;
  const luau::HostServices s = services(fake);
  for (unsigned frame = 1; frame <= 2; ++frame)
    for (const char *name : {"frame_begin", "frame_end"}) {
      luau::FrameInput in;
      in.number = frame;
      in.services = &s;
      luau::Output out;
      const luau::CallResult r = vm->run_callback(name, in, frame, out);
      if (!r.ok) return "callback " + r.message;
    }
  return vm->describe_global("R");
}

// ---------------------------------------------------------------- section 2: the compiler boundary
void compiler_rules() {
  rule("2.1");
  {
    const std::string bytecode("\x03\x03\x00\x01", 4);
    const mod::Package p = package_of({{"scripts/main.luau", bytecode}});
    check(!p.ok && p.rejection.code == "E_LUAU_BYTECODE", "a bytecode header in a package is refused: " + p.rejection.code);
    // Stored compiled bytes are accepted only against the digest the build recorded: a byte flipped anywhere is refused.
    const mod::Package good = package_of({{"scripts/main.luau", "R = 1"}});
    const luau::CompileResult c = luau::compile_mod(good);
    check(good.ok && c.ok, "the reference package compiles");
    const std::vector<std::uint8_t> stored = c.compiled.serialize();
    check(luau::load_stored(good.identity, stored, c.compiled.digest()).ok, "the compiler's own output loads");
    unsigned accepted = 0;
    for (std::size_t i = 0; i < stored.size(); ++i) {
      std::vector<std::uint8_t> bad = stored;
      bad[i] ^= 1;
      accepted += luau::load_stored(good.identity, bad, c.compiled.digest()).ok ? 1U : 0U;
    }
    check(accepted == 0, "no single flipped byte of the stored form is loadable (" + std::to_string(accepted) + " were)");
    std::vector<std::uint8_t> longer = stored;
    longer.push_back(0);
    check(!luau::load_stored(good.identity, longer, c.compiled.digest()).ok, "trailing bytes are refused");
    check(!luau::load_stored(std::string(64, 'b'), stored, c.compiled.digest()).ok, "another package's identity is refused");
    // The SAME content in another encoding is not the compiler's output either (found by the `luau-stored` fuzz target: a script length written `0806` loaded). The digest is computed over the
    // parsed scripts, sorted by path, so it cannot see how they were written down.
    const mod::Package two = package_of({{"scripts/a.luau", "A = 1"}, {"scripts/b.luau", "B = 2"}});
    const luau::CompileResult both = luau::compile_mod(two);
    check(two.ok && both.ok && both.compiled.scripts().size() == 2, "the two-script package compiles");
    if (both.ok) {
      const std::vector<std::uint8_t> genuine = both.compiled.serialize();
      const std::string text(genuine.begin(), genuine.end());
      const auto refused = [&](const std::string &variant, const char *what) {
        check(variant != text && !luau::load_stored(two.identity, bytes_of(variant), both.compiled.digest()).ok && !luau::verify_compiled(two, bytes_of(variant), both.compiled.digest()).ok, what);
      };
      const std::size_t first = text.find("script scripts/a.luau "), second = text.find("script scripts/b.luau ");
      check(luau::load_stored(two.identity, genuine, both.compiled.digest()).ok && first != std::string::npos && second != std::string::npos && first < second, "the genuine two-script form loads");
      if (first != std::string::npos && second != std::string::npos && first < second) {
        refused(text.substr(0, first) + text.substr(second) + text.substr(first, second - first), "reordered script entries are refused");
        const std::size_t size_at = text.rfind(' ', text.find('\n', first)) + 1;
        refused(text.substr(0, size_at) + "0" + text.substr(size_at), "a script length with a leading zero is refused");
        const std::size_t count_at = text.find("scripts 2\n") + 8;
        refused(text.substr(0, count_at) + "0" + text.substr(count_at), "a script count with a leading zero is refused");
      }
    }
  }
  rule("2.2");
  {
    unsigned wrongly_accepted = 0, refused = 0;
    for (unsigned byte = 0; byte < 0x80; ++byte) {
      if (byte == '\t' || byte == '\n' || byte == '\r' || (byte >= 0x20 && byte < 0x7F)) continue;
      const std::string source = std::string("R = 1 -- ") + static_cast<char>(byte) + "\n";
      const mod::Package p = package_of({{"scripts/main.luau", source}});
      wrongly_accepted += p.ok ? 1U : 0U;
      refused += !p.ok && p.rejection.code == "E_LUAU_BYTECODE" ? 1U : 0U;
    }
    check(wrongly_accepted == 0 && refused == 30, "every control byte and DEL is refused even inside a comment (" + std::to_string(wrongly_accepted) + " accepted)");
    // Bytes of 0x80 and above are accepted as UTF-8 text (policy section 2.2); they cannot form a bytecode header, whose first byte is a small version number.
    expect_value("R = 'caf\xc3\xa9'", "string:caf\xc3\xa9", "UTF-8 text is ordinary source");
  }
  rule("2.3");
  {
    static_assert(SEGARECOMP_LUAU_CODEGEN == 0);
    expect_value("R = type(load) .. type(loadstring) .. type(dofile) .. type(loadfile) .. type(require)", "string:nilnilnilnilnil", "no loader exists");
    expect_fault("require('x')", luau::Fault::error, "calling require is an ordinary script error");
  }
  rule("2.4-source");
  {
    const mod::Package big = package_of({{"scripts/main.luau", "R = 1\n" + std::string(128U << 10U, ' ')}});
    check(!big.ok, "a source file over 128 KiB is refused: " + big.rejection.code);
    std::map<std::string, std::string> many;
    for (int i = 0; i < 9; ++i) many["scripts/s" + std::to_string(i) + ".luau"] = "-- " + std::string(127U << 10U, 'x') + "\n";
    const mod::Package total = package_of(many);
    check(!total.ok, "sources over 1 MiB in total are refused: " + total.rejection.code);
    // 1 MiB of source can compile to more than the 512 KiB bytecode cap: short statements are the densest source.
    std::map<std::string, std::string> dense;
    for (int file = 0; file < 8; ++file) {
      std::string body = "local t = {}\n";
      for (int i = 0; body.size() < (120U << 10U); ++i) {
        if (i % 150 == 0) body += std::string(i == 0 ? "" : "end\n") + "function f" + std::to_string(file) + "_" + std::to_string(i) + "()\n";
        body += "t[#t]=#t..#t\n";
      }
      dense["scripts/d" + std::to_string(file) + ".luau"] = body + "end\n";
    }
    const mod::Package heavy = package_of(dense);
    const luau::CompileResult compiled = heavy.ok ? luau::compile_mod(heavy) : luau::CompileResult{};
    check(heavy.ok && !compiled.ok && compiled.rejection.code == "E_LUAU_COMPILE_LIMIT", "compiled bytecode over 512 KiB is refused: " + compiled.rejection.code + compiled.rejection.message);
    for (const std::string &hostile : {"R = " + std::string(60000, '(') + "1" + std::string(60000, ')'), "R = " + std::string(40000, '{') + std::string(40000, '}'),
                                       std::string("R = 1") + [] { std::string s; for (int i = 0; i < 30000; ++i) s += " .. 'a'"; return s; }(),
                                       [] { std::string s; for (int i = 0; i < 5000; ++i) s += "if true then "; for (int i = 0; i < 5000; ++i) s += "end "; return s; }(),
                                       std::string("--[[") + std::string(100000, '[') , std::string("R = \"") + std::string(100000, '\\')}) {
      const luau::SourceCompile c = luau::compile_source("scripts/main.luau", hostile);
      check(c.ok || (!c.diagnostic.message.empty() && c.diagnostic.message.size() <= 200 && c.diagnostic.line >= 1), "hostile source ends in a bounded diagnostic or compiles");
    }
  }
  rule("2.5");
  {
    const std::map<std::string, std::string> scripts{{"scripts/b.luau", "x = `{1}`"}, {"scripts/a.luau", "local t = {} for i = 1, 3 do t[i] = i end"}};
    const luau::CompileResult a = luau::compile_mod(package_of(scripts)), b = luau::compile_mod(package_of(scripts));
    check(a.ok && b.ok && a.compiled.digest() == b.compiled.digest() && a.compiled.serialize() == b.compiled.serialize(), "equal packages compile to equal bytes");
    // The list of globals assigned across a mod's scripts changes nothing for a mod with one script: its own assignments already tell the compiler.
    const std::string one = "total = 0 math = math function add(v) total += math.floor(v) for _, x in ipairs({ v }) do total += x end end";
    const luau::CompileResult single = luau::compile_mod(package_of({{"scripts/main.luau", one}}));
    check(single.ok && single.compiled.scripts()[0].bytecode == luau::compile_source("scripts/main.luau", one).bytecode, "a single-script mod's bytes do not depend on the shared-global list");
  }
}

// ---------------------------------------------------------------- section 3: the VM surface
std::string members_of(const char *library) {
  return std::string("local names = {} for k in pairs(") + library + ") do names[#names + 1] = k end table.sort(names) R = table.concat(names, ' ')";
}

void surface_rules() {
  rule("3-whitelist");
  expect_value("local present = {} for _, f in {assert, error, ipairs, next, pairs, pcall, rawequal, rawget, rawset, select, setmetatable, getmetatable, tonumber, tostring, type, typeof, unpack} do "
               "present[#present + 1] = type(f) end R = #present",
               "number:17", "every allowed base function exists");
  // The exact members of every library of the pinned release. A compiler or VM update that adds a member fails here and has to be reviewed.
  expect_value(members_of("math"),
               "string:abs acos asin atan atan2 ceil clamp cos cosh deg e exp floor fmod frexp huge isfinite isinf isnan ldexp lerp log log10 map max min modf nan noise phi pi pow rad random randomseed round sign sin "
               "sinh sqrt sqrt2 tan tanh tau",
               "math members");
  expect_value(members_of("table"), "string:clear clone concat create find foreach foreachi freeze getn insert isfrozen maxn move pack remove sort unpack", "table members");
  expect_value(members_of("bit32"), "string:arshift band bnot bor btest bxor byteswap countlz countrz extract lrotate lshift replace rrotate rshift", "bit32 members");
  expect_value(members_of("utf8"), "string:char charpattern codepoint codes len offset", "utf8 members");
  {
    const Run strings = run(members_of("string"));
    check(strings.result.ok && strings.global().find("dump") == std::string::npos, "string has no dump: " + strings.global());
    const Run buffers = run(members_of("buffer"));
    check(buffers.result.ok && buffers.global().rfind("string:", 0) == 0, "buffer members are listed: " + buffers.global());
  }

  rule("3-disallowed");
  for (const char *name : {"_G", "_VERSION", "os", "io", "debug", "package", "require", "load", "loadstring", "loadfile", "dofile", "getfenv", "setfenv", "collectgarbage", "gcinfo", "newproxy", "print",
                           "coroutine", "tick", "time", "wait", "spawn", "delay", "rawlen", "vector", "integer", "xpcall", "game", "workspace", "script", "shared", "loadlib", "module", "elapsedTime",
                           "settings", "stats", "version", "warn", "Instance", "task", "luau", "ffi", "jit"}) {
    expect_value(std::string("R = type(") + name + ")", "string:nil", std::string(name) + " is absent");
  }
  // The compiler turns known builtins into fastcalls that never look at the globals. A removed or replaced builtin must not be one (found by this suite: rawlen and vector.create ran).
  expect_fault("local t = {1,2,3} R = rawlen(t)", luau::Fault::error, "rawlen cannot be called through a fastcall");
  expect_fault("R = typeof(vector.create(1, 2, 3))", luau::Fault::error, "vector.create cannot be called through a fastcall");
  for (const char *call : {"vector.magnitude(x)", "vector.dot(x, x)", "vector.cross(x, x)", "vector.floor(x)", "vector.min(x, x)", "vector.normalize(x)", "integer.create(1)", "integer.add(x, x)",
                           "integer.tonumber(x)", "integer.extract(x, 1)", "integer.countlz(x)"})
    expect_fault(std::string("local x = 1 R = ") + call, luau::Fault::error, std::string(call) + " is unreachable");
  expect_value("local ok = pcall(function() local mt = getmetatable('x') return mt.__index end) R = tostring(getmetatable('abc'))", "string:nil", "the restricted getmetatable is the one a fastcall would reach");
  // Independent validation of 03f9d789, P1: the compiler's disabled-builtin list is not a boundary. For a `library.method` entry it silently does nothing when the script writes a GLOBAL named like
  // the METHOD, even in code that never runs. Every absent or replaced builtin is attacked with that write.
  for (const char *method : {"create", "magnitude", "normalize", "cross", "dot", "floor", "ceil", "abs", "sign", "clamp", "min", "max", "lerp"}) {
    const std::string name = method;
    for (const std::string &preamble : {name + " = false ", "local function never() " + name + " = 1 end "}) {
      // The error must be the ABSENCE itself ("index nil"): a builtin that ran and rejected these numbers would also be an error.
      for (const std::string &call : {"R = typeof(vector." + name + "(1, 2, 3))", "local x = 1 local v = vector R = typeof(v." + name + "(x, x, x))"}) {
        const Run r = run(preamble + call);
        check(r.compiled && !r.result.ok && r.result.message.find("index nil") != std::string::npos, "vector." + name + " stays absent: " + preamble + call + " -> " + r.global() + " " + r.result.message);
      }
    }
  }
  for (const char *name : {"rawlen", "tostring", "getmetatable", "random", "randomseed", "format", "len", "create", "extract", "insert", "type", "assert", "select", "unpack", "rawget"}) {
    const std::string preamble = std::string("local function never() ") + name + " = 1 end ";
    expect_value(preamble + "R = type(vector) .. type(integer) .. type(rawlen)", "string:nilnilnil", std::string("absent names stay absent beside a write to ") + name);
  }
  expect_value("local function never() random = 1 randomseed = 1 end local a = math.random(1000000) R = tostring(a == a)", "string:true", "math.random is still the host's");
  expect_fault("local function never() randomseed = 1 end math.randomseed(1)", luau::Fault::error, "randomseed stays refused");
  expect_value("local function never() tostring = 1 getmetatable = 1 end local f, g = math.abs, buffer.create(1) R = `{ {} }|{f}|{g}`", "string:table|function|buffer", "no address after a write to a replaced name");
  // Re-validation of 1557bba, P1: `--!optimize 2` and `--!native` in the SOURCE override the host's compile options. Level 2 folds builtin calls into constants at compile time, which no VM setting
  // reaches: `vector.create(...)` came back as a vector although `vector` is nil. The compile step refuses every directive that changes compilation.
  {
    const std::string body = "\nif false then create = 1 end\nlocal v = vector.create(4, 5, 6)\nR = typeof(v)\n";
    for (const char *directive : {"--!native", "--!optimize 2", "--!optimize 1", "--!optimize 0", "--!optimize 99", "--!strict\n--!native", "--!nonstrict\n--!optimize 2", "\n\n--!native",
                                  "-- a comment first\n--!native", "--[[ block ]]\n--!optimize 2", "--!native\r"}) {
      const Run r = run(directive + body);
      check(!r.compiled && r.compile_error.find("E_LUAU_SYNTAX") != std::string::npos && r.compile_error.find("directive") != std::string::npos,
            std::string("a compile directive is refused: ") + directive + " -> " + (r.compiled ? "compiled: " + r.global() : r.compile_error));
    }
    for (const char *harmless : {"--!strict", "--!nonstrict", "--!nocheck", "--!nolint", "-- !native", "--! native", "--!Native", "--!optimize2", "local x = 1\n--!native", "R0 = [[\n--!native\n]]"}) {
      const Run r = run(harmless + body);
      check(r.compiled && !r.result.ok && r.result.message.find("index nil") != std::string::npos, std::string("an ignored comment stays harmless, and vector stays absent: ") + harmless + " -> " + r.global() + " " + r.compile_error + r.result.message);
    }
  }
  // Third validation (0904c51), P1: a `@native` attribute on ANY function, used or not, raises the whole script to level 2 as the hot comments do.
  {
    const std::string tail = "\nlocal v = vector.create(4, 5, 6)\nR = typeof(v)\n";
    for (const char *attribute : {"create = 1\n@native local function dummy() end", "create = 1\n@[native] local function dummy() end", "create = 1\n@native function dummy() end",
                                  "create = 1\nlocal d = @native function() end", "create = 1\nlocal function outer() local t = { f = @native function() end } return t end",
                                  "create = 1\n@checked @native local function dummy() end", "create = 1\n@[deprecated, native] local function dummy() end",
                                  "create = 1\nif false then @native local function dummy() end end", "--!strict\ncreate = 1\n\n@native\nlocal function dummy() end",
                                  "create = 1\nlocal x = { { function() return @native function() end end } }", "create = 1\nlocal y = `{(@native function() end)}`"}) {
      const Run r = run(attribute + tail);
      // Refused by name, or (a spelling this Luau does not accept) not compiled at all: never compiled and run.
      check(!r.compiled && r.compile_error.find("E_LUAU_SYNTAX") != std::string::npos, std::string("a native attribute never compiles: ") + attribute + " -> " + (r.compiled ? "compiled: " + r.global() + " " + r.result.message : r.compile_error));
    }
    const Run named = run("create = 1\n@native local function dummy() end" + tail);
    check(named.compile_error.find("@native") != std::string::npos, "the refusal names the directive: " + named.compile_error);
    expect_value("local native = 1 local function checked() return native end R = checked()", "number:1", "the word native is an ordinary name");
    expect_value("@checked local function f() return 2 end R = f()", "number:2", "another attribute stays allowed");
  }
  // A script's own global of a builtin's name wins, exactly as the globals say: nothing runs "underneath" it.
  expect_value("local real = type type = function() return 'mine' end R = type(1)", "string:mine", "calls follow the globals, not a compiler fastcall");

  // Completeness, read from the pinned compiler's OWN table: fastcalls are on, so every name it can turn into a builtin and that the script environment does not have must stay uncallable. A
  // compiler update that adds a builtin of an absent library fails here until the disabled list (luau_compile.cpp) covers it.
  {
    std::ifstream in(g_root + "/third_party/luau/Compiler/src/Builtins.cpp", std::ios::binary);
    std::string table((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::size_t begin = table.find("static int getBuiltinFunctionId"), end = table.find("struct BuiltinVisitor");
    check(begin != std::string::npos && end != std::string::npos && begin < end, "the compiler's builtin table is found");
    std::set<std::pair<std::string, std::string>> known;   // (library or "", name)
    std::string library;
    const auto quoted = [](const std::string &line, std::size_t at) {
      const std::size_t open = line.find('"', at), close = open == std::string::npos ? open : line.find('"', open + 1);
      return close == std::string::npos ? std::string() : line.substr(open + 1, close - open - 1);
    };
    for (std::size_t at = begin; at < end && at != std::string::npos;) {
      const std::size_t next = table.find('\n', at);
      const std::string line = table.substr(at, next - at);
      at = next == std::string::npos ? next : next + 1;
      if (const std::size_t o = line.find("builtin.object == \""); o != std::string::npos) library = quoted(line, o);
      for (std::size_t m = line.find("builtin.method == \""); m != std::string::npos; m = line.find("builtin.method == \"", m + 1)) known.insert({library, quoted(line, m)});
      for (std::size_t g = line.find("isGlobal(\""); g != std::string::npos; g = line.find("isGlobal(\"", g + 1)) known.insert({"", quoted(line, g)});
    }
    unsigned absent = 0;
    for (const auto &[lib, name] : known) {
      const std::string probe = lib.empty() ? "R = type(" + name + ")" : "R = if type(" + lib + ") == 'table' then type(" + lib + "." + name + ") else 'nil'";
      const Run present = run(probe);
      if (!present.compiled || !present.result.ok || present.global() != "string:nil") continue;
      ++absent;
      const std::string expression = lib.empty() ? name : lib + "." + name;
      const std::string source = "local function never() " + name + " = 1 end local x = 1 local r = " + expression + "(x, x, x) R = typeof(r)";
      const Run called = run(source);
      check(called.compiled && !called.result.ok && (called.result.message.find("index nil") != std::string::npos || called.result.message.find("call a nil value") != std::string::npos),
            "an absent builtin has no fastcall: " + expression + " -> " + called.global() + " " + called.result.message);
    }
    check(known.size() > 100 && absent >= 10, "the table was read (" + std::to_string(known.size()) + " builtins, " + std::to_string(absent) + " absent)");
  }
  // The compiler folds a constant `bit32.extract` into an unchecked fastcall. Upstream converted any constant to int and added field and width: undefined behaviour INSIDE the compile step, which
  // package source reaches (and which the sanitized runs of this suite and the `luau-source` fuzz target check). Hostile constants compile cleanly, and ordinary invalid ones still raise at run time.
  for (const char *hostile : {"1, 2147483647", "2147483647, 2147483647", "2147483646, 4294967295", "1e300, 1", "0, 1e300", "0/0, 1", "-1/0, -2147483648"})
    check(luau::compile_source("scripts/main.luau", std::string("local x = 5 R = bit32.extract(x, ") + hostile + ")").ok, std::string("hostile extract constants compile: ") + hostile);
  // At run time only in-range numbers are used: an out-of-range one reaches the upstream casts of the run-time fastcall (lbuiltins.cpp), a known, UNSUPPRESSED finding that stops a sanitized
  // run (docs/testing/input-security.md, open findings).
  for (const char *invalid : {"0, 33", "32, 1", "-1, 1", "0, 0"})
    expect_fault(std::string("local x = 5 R = bit32.extract(x, ") + invalid + ")", luau::Fault::error, std::string("invalid constant extract raises: ") + invalid);
  expect_value("local x = 0xF0 R = bit32.extract(x, 4, 4) + bit32.extract(x, 7, 1) + bit32.extract(x, 0, 32)", "number:256", "valid constant extracts are unchanged");

  rule("3-readonly");
  for (const char *attack : {"string.len = nil", "math.pi = 3", "math.random = nil", "string.format = nil", "table.insert = function() end", "bit32.band = nil", "utf8.char = nil", "buffer.create = nil",
                             "rawset(math, 'pi', 3)", "rawset(string, 'x', 1)", "setmetatable(string, {})", "setmetatable(math, {__index = {}})", "table.clear(math)", "table.insert(string, 1)",
                             "rawset(('x').rep and string, 'rep', 1)", "table.move({1}, 1, 1, 1, math)"})
    expect_fault(attack, luau::Fault::error, std::string("read-only: ") + attack);
  expect_value("local mt = getmetatable('') R = type(mt)", "string:nil", "the string metatable is unreachable");
  expect_value("local before = string.len  string = nil  R = type(before)", "string:function", "overwriting a library name affects only the script's own global");

  rule("3-random");
  {
    const std::string source = "R = string.format('%.17g %d %d', math.random(), math.random(100), math.random(-5, 5))";
    const Run a = run(source), b = run(source);
    check(a.result.ok && b.result.ok && a.global() == b.global(), "two VMs of one package draw the same numbers: " + a.global() + " / " + b.global());
    expect_fault("math.randomseed(1)", luau::Fault::error, "randomseed is refused");
    const Run other = [&] {
      const mod::Package p = package_of({{"scripts/other.luau", source}});
      Run r;
      const luau::CompileResult c = luau::compile_mod(p);
      r.compiled = c.ok;
      r.vm = luau::Vm::create(p.identity, deterministic_limits());
      r.result = r.vm->load(c.compiled);
      return r;
    }();
    check(other.result.ok && other.global() != a.global(), "another package draws another sequence");
  }

  rule("3-address");
  {
    // Every way a script can turn a value into text. Found by this suite: `%*` and string interpolation printed `table: 0x<heap address>`, which differs from run to run.
    const char *kValues = "local values = {{}, function() end, print or math.abs, buffer.create(1), string, setmetatable({}, {})}\n";
    for (const char *render : {"out = out .. string.format('%*|', v)", "out = out .. `{v}|`", "out = out .. ('%*|'):format(v)", "local f = string.format out = out .. f('a%%b%*|', v)",
                               "out = out .. string.format('%5.2d %s %*|', 1, 'x', v)", "out = out .. tostring(v) .. '|'", "local ok, e = pcall(string.format, '%d', v) out = out .. e",
                               "local ok, e = pcall(string.format, '%s', v) out = out .. tostring(e)", "local ok, e = pcall(error, v) out = out .. tostring(e)",
                               "local ok, e = pcall(function() return v + 1 end) out = out .. tostring(e)", "local ok, e = pcall(function() local x = v.a.b.c end) out = out .. tostring(e)",
                               "local ok, e = pcall(function() return #v < v end) out = out .. tostring(e)", "local ok, e = pcall(table.concat, {v}) out = out .. tostring(e)",
                               "local ok, e = pcall(string.rep, v, 2) out = out .. tostring(e)", "local ok, e = pcall(string.gsub, 'a', '.', {a = v}) out = out .. tostring(e)",
                               "local ok, e = pcall(tonumber, v) out = out .. tostring(e)", "local ok, e = pcall(assert, false, v) out = out .. tostring(e)"}) {
      const std::string source = std::string(kValues) + "local out = '' for _, v in values do " + render + " end R = out";
      const Run a = run(source), b = run(source);
      check(a.result.ok && a.global().find("0x") == std::string::npos && a.global() == b.global(), std::string("no address through: ") + render + " -> " + a.global().substr(0, 160) + a.result.message);
    }
    expect_value("R = `{ {} }/{math.abs}/{buffer.create(1)}`", "string:table/function/buffer", "interpolation renders the type name");
    expect_value("R = string.format('%*', setmetatable({}, {__tostring = function() return 'mine' end}))", "string:mine", "a script's own __tostring still decides");
    expect_value("R = string.format('%*,%*,%*,%*', nil, true, 1.5, 'x') .. string.format(' %5.1f|%%|%-4d|%q', 2.25, 7, 'q')", "string:nil,true,1.5,x   2.2|%|7   |\"q\"", "ordinary formatting is unchanged");
    expect_fault("R = string.format('%d', {})", luau::Fault::error, "a numeric conversion still refuses a table");
    // ---- metamethod mutation DURING a formatting call (independent review of f38da578, finding 1). A check made before the first conversion says nothing about the later ones: a
    // __tostring is script code and can change what a later argument converts to. `a`'s conversion runs first, then `b`'s. Every route that formats two values is attacked.
    {
      const char *kRoutes[] = {"R = string.format('%*|%*', a, b)", "R = ('%*|%*'):format(a, b)", "local f = string.format R = f('%*|%*', a, b)",
                               "local s = '%*|%*' R = s:format(a, b)", "R = `{a}|{b}`", "local _, v = pcall(string.format, '%*|%*', a, b) R = v"};
      // removal: `b` starts WITH a __tostring that `a`'s conversion takes away, in four different ways
      for (const char *removal : {"rawset(mtb, '__tostring', nil)", "mtb.__tostring = nil", "setmetatable(b, nil)", "setmetatable(b, {})", "table.clear(mtb)"}) {
        for (const char *route : kRoutes) {
          const std::string source = std::string("local mtb = { __tostring = function() return 'B' end }\nlocal b = setmetatable({}, mtb)\n") +
                                     "local a = setmetatable({}, { __tostring = function() " + removal + " return 'A' end })\n" + route;
          const Run r = run(source);
          check(r.compiled && r.result.ok && r.global() == "string:A|table",
                std::string("removed during conversion [") + removal + "] via " + route + " -> " + r.global().substr(0, 120) + " " + r.result.message + r.compile_error);
        }
      }
      // addition: `b` starts without one and `a`'s conversion installs it. The conversions happen in argument order, so the new one decides.
      for (const char *addition : {"rawset(mtb, '__tostring', function() return 'late' end)", "setmetatable(b, { __tostring = function() return 'late' end })"}) {
        for (const char *route : kRoutes) {
          const std::string source = std::string("local mtb = {}\nlocal b = setmetatable({}, mtb)\nlocal a = setmetatable({}, { __tostring = function() ") + addition + " return 'A' end })\n" + route;
          const Run r = run(source);
          check(r.compiled && r.result.ok && r.global() == "string:A|late",
                std::string("added during conversion [") + addition + "] via " + route + " -> " + r.global().substr(0, 120) + " " + r.result.message + r.compile_error);
        }
      }
      // functions have no per-value metatable and buffers cannot be given one: after a mutation they still render as their type
      expect_value("local mt = { __tostring = function() return 'x' end } local b = setmetatable({}, mt) local a = setmetatable({}, { __tostring = function() mt.__tostring = nil return 'A' end }) "
                   "R = `{a}|{b}|{math.abs}|{buffer.create(1)}`",
                   "string:A|table|function|buffer", "a mutation never exposes a later value of any type");
      // each conversion happens once, in argument order, interleaved with nothing else
      expect_value("local order = {} local function named(n) return setmetatable({}, { __tostring = function() order[#order + 1] = n return n end }) end "
                   "local s = string.format('%*,%d,%*,%*', named('one'), 2, named('three'), named('four')) R = s .. ' / ' .. table.concat(order, ' ')",
                   "string:one,2,three,four / one three four", "custom __tostring runs once per argument, in order");
      // a numeric conversion between two custom ones, mutated from the first, still refuses a table and never renders it
      expect_fault("local mtb = { __tostring = function() return 'B' end } local b = setmetatable({}, mtb) local a = setmetatable({}, { __tostring = function() mtb.__tostring = nil return 'A' end }) "
                   "R = string.format('%*%d', a, b)",
                   luau::Fault::error, "a numeric conversion after a mutation");
      // faults and limits inside a conversion are unchanged and deterministic
      expect_fault("local a = setmetatable({}, { __tostring = function() while true do end end }) R = `{a}{ {} }`", luau::Fault::budget, "a spinning conversion exhausts the budget");
      expect_fault("local a = setmetatable({}, { __tostring = function() return string.rep('x', 1e9) end }) R = string.format('%*', a)", luau::Fault::memory, "a huge conversion exhausts the quota");
      expect_fault("local a a = setmetatable({}, { __tostring = function() return `{a}` end }) R = `{a}`", luau::Fault::stack, "a self-formatting conversion is stopped");
      expect_fault("local a = setmetatable({}, { __tostring = function() return {} end }) R = string.format('%*', a)", luau::Fault::error, "a __tostring must return a string");
      for (const char *failing : {"local a = setmetatable({}, { __tostring = function() error({}) end }) R = `{a}`",
                                  "local a = setmetatable({}, { __tostring = {} }) R = `{a}`", "local a = setmetatable({}, { __tostring = 'text' }) R = tostring(a)"}) {
        const Run first = run(failing), second = run(failing);
        check(!first.result.ok && first.result.message == second.result.message && first.result.message.find("0x") == std::string::npos,
              std::string("a broken conversion fails the same way twice, without an address: ") + failing + " -> " + first.result.message);
      }
    }
    // An uncaught error value that is not a string must not be rendered with its address in the host diagnostic.
    for (const char *thrown : {"error({})", "error(function() end)", "error(setmetatable({}, {__tostring = function() return `{ {} }` end}))", "error(`{ {} }`)"}) {
      const Run r = run(thrown);
      check(!r.result.ok && r.result.message.find("0x") == std::string::npos && r.result.message.size() <= 200, std::string("clean diagnostic for ") + thrown + ": " + r.result.message);
    }
  }

  rule("3-vm");
  {
    Run a = run("shared_value = 1 R = 'a'");
    const Run b = run("R = type(shared_value)");
    check(b.result.ok && b.global() == "string:nil", "a global of one VM is not visible in another");
    expect_fault("getmetatable = nil string.rep = nil", luau::Fault::error, "no VM can change a library another could see");
  }

  rule("3-faults");
  for (const char *source : {"while true do pcall(function() while true do end end) end", "pcall(function() local t = {} while true do t[#t + 1] = string.rep('x', 1000) .. #t end end) R = 'survived'",
                             "local function f() pcall(f) f() end pcall(f) R = 'survived'", "for i = 1, 10 do pcall(string.rep, 'x', 1e9) end R = 'survived' while true do end"}) {
    Run r = run(source);
    // The script may run on to its next safepoint after pcall returns; what matters is that the callback fails, its output is discarded (the host callbacks below) and the mod never runs again.
    check(r.compiled && !r.result.ok && r.result.fault != luau::Fault::none && r.vm->disabled(), std::string("sticky: ") + source + " -> " + luau::fault_name(r.result.fault));
    const luau::CallResult again = r.vm->call("anything", 2, 0);
    check(!again.ok && again.fault == r.result.fault, "a disabled mod stays disabled with its first fault");
  }
  expect_callback_fault("pcall(sega.mem.write, 'm68k.work_ram', 0/0, 1, 1) sega.log('after the swallowed fault')", "frame_end", luau::Fault::range, "a swallowed binding fault still discards the callback's output");
}

// ---------------------------------------------------------------- section 4: limits
void limit_rules() {
  rule("4-memory");
  {
    // A restore that hits the quota is a `state` fault (the restore contract) AND marks the session non-deterministic like any memory fault.
    const mod::Package p = package_of({{"scripts/main.luau", "kept = nil function load(v) kept = v end function save() local t = {} for i = 1, 1500 do t[i] = 'entry ' .. i end return t end"}});
    const luau::CompileResult c = luau::compile_mod(p);
    auto source = luau::Vm::create(p.identity, deterministic_limits());
    (void)source->load(c.compiled);
    const luau::StateResult saved = source->save_state();
    unsigned hit = 0, unmarked = 0;
    for (std::uint64_t quota = 24U << 10U; quota <= (512U << 10U); quota += 512) {
      luau::Limits l = deterministic_limits();
      l.memory_bytes = quota;
      auto vm = luau::Vm::create(p.identity, l);
      if (!vm || !vm->load(c.compiled).ok) continue;
      const luau::CallResult r = vm->load_state(saved.blob);
      if (r.ok || r.message.find("memory") == std::string::npos) continue;
      ++hit;
      unmarked += vm->nondeterministic() ? 0U : 1U;
    }
    check(saved.ok && hit != 0 && unmarked == 0, "every restore that hits the quota is marked non-deterministic: hit " + std::to_string(hit) + " unmarked " + std::to_string(unmarked));
  }
  rule("3-shared-environment");
  {
    // Independent validation of 7d14dae (blocker): imports cached at load time and per-script compiler assumptions gave other scripts STALE values. Both load orders are covered by the names.
    const auto expect = [](const std::map<std::string, std::string> &scripts, const std::string &value, const std::string &what) {
      const std::string got = multi_script(scripts);
      check(got == value, what + ": got " + got);
    };
    expect({{"scripts/a.luau", "phase = 'boot' score = 0 function frame_begin(f) phase = 'frame' .. f score += 1 end"},
            {"scripts/b.luau", "function frame_end(f) R = phase .. ' ' .. score end"}}, "string:frame2 2", "a rebound global is read live by another script");
    expect({{"scripts/a.luau", "state = { hp = 100 } function frame_begin(f) state.hp -= 1 end"},
            {"scripts/b.luau", "function frame_end(f) local t = state R = state.hp .. ' ' .. t.hp end"}}, "string:98 98", "a table changed in place is read live");
    expect({{"scripts/a.luau", "config = { speed = { v = 1 } } function frame_begin(f) config = { speed = { v = 10 * f } } end"},
            {"scripts/b.luau", "function frame_end(f) R = config.speed.v end"}}, "number:20", "a replaced nested table is read live");
    // A script's own global that has a builtin's name wins in EVERY script, whether the writer loads before or after the user, also for the loop forms the compiler specialises.
    const std::string writer = "math = { floor = function() return 42 end } type = function() return 'mine' end "
                               "ipairs = function(t) local done = false return function() if not done then done = true return 1, 'override' end end, t, 0 end "
                               "pairs = ipairs";
    const std::string user = "local m = math function frame_end(f) local seen = '' for _, v in ipairs({ 'a', 'b' }) do seen ..= v end for _, v in pairs({ 'c' }) do seen ..= v end "
                             "R = math.floor(1.5) .. ' ' .. m.floor(1.5) .. ' ' .. type(1) .. ' ' .. seen end";
    expect({{"scripts/a.luau", writer}, {"scripts/b.luau", user}}, "string:42 42 mine overrideoverride", "an earlier script's override applies");
    // Here the local `m` was bound before the writer ran, so it correctly still holds the stock library.
    expect({{"scripts/a.luau", user}, {"scripts/b.luau", writer}}, "string:42 1 mine overrideoverride", "a later script's override applies");
    expect({{"scripts/a.luau", "function frame_begin(f) if f == 2 then function type() return 'late' end end end"},
            {"scripts/b.luau", "function frame_end(f) R = type(1) end"}}, "string:late", "an override made inside a callback applies in another script");
    // A second load into the same VM is a second chunk in the same environment: it reads the current values too.
    {
      const mod::Package p = package_of({{"scripts/main.luau", "total = (total_seen and total_seen.n or 0) total_seen = total_seen or { n = 0 } total_seen.n += 1 R = total_seen.n"}});
      const luau::CompileResult c = luau::compile_mod(p);
      auto vm = luau::Vm::create(p.identity, deterministic_limits());
      check(vm->load(c.compiled).ok && vm->load(c.compiled).ok && vm->describe_global("R") == "number:2", "a repeated load sees current values: " + vm->describe_global("R"));
    }
    // Loading runs no script code through cached imports (upstream resolved them at load time, outside the instruction budget).
    expect({{"scripts/a.luau", "calls = 0 trap = setmetatable({}, { __index = function() calls += 1 return nil end })"},
            {"scripts/b.luau", "local function never() return trap.missing.deeper end function frame_end(f) R = calls end"}}, "number:0", "load runs no __index of dead code");
  }
  rule("4-memory");
  for (const char *bomb : {"R = string.rep('a', 1e9)", "local x = buffer.create(1e9)", "local t = {} while true do t[#t + 1] = {} end", "local s = 'a' while true do s = s .. s end",
                           "local t = table.create(60000, string.rep('x', 60000)) R = table.concat(t)", "local t = {} for i = 1, 1e9 do t[i] = tostring(i) .. string.rep('y', 200) end",
                           "R = string.format(string.rep('%099d', 100000), 1)", "R = (string.rep('x', 1000000):gsub('x', string.rep('y', 100)))",
                           "local keep = {} local function f(n) keep[n] = buffer.create(100000) return f(n + 1) end f(1)"}) {
    Run r = run(bomb);
    check(r.compiled && !r.result.ok && (r.result.fault == luau::Fault::memory || r.result.fault == luau::Fault::budget || r.result.fault == luau::Fault::error),
          std::string("bounded: ") + bomb + " -> " + luau::fault_name(r.result.fault) + " " + r.result.message);
    check(r.vm->memory_in_use() <= luau::policy_limits().memory_bytes, "the quota is never exceeded");
    check(r.vm->close() == 0, "teardown after a bomb is leak free");
  }
  expect_value("R = 1", "number:1", "the host is healthy after the bombs");
  {
    // The collector paces itself by host time (upstream), so a memory fault cannot be replay-certified: the session is marked, as for the watchdog.
    const Run r = run("local t = {} while true do t[#t + 1] = string.rep('x', 10000) .. #t end");
    check(!r.result.ok && r.result.fault == luau::Fault::memory && r.vm->nondeterministic(), std::string("a memory fault marks the session non-deterministic: ") + luau::fault_name(r.result.fault));
    const Run clean = run("error('x')");
    check(!clean.vm->nondeterministic(), "a script error does not");
  }
  // Independent validation of 03f9d789, P1: at the edge of the quota, work done by the HOST after the protected call (turning a non-string error object into a message, growing the stack while
  // serializing a state) allocated inside the VM with nothing to catch the failure, and ended the whole process. Sweep the quota byte by byte-steps across every host entry point.
  {
    const std::string source =
        "local deep = { { { { { { { 1 } } } } } } }\n"
        "function frame_end(f) error(-1.2345678901234567e-300, 0) end\n"
        "function fail() error(-1.2345678901234567e-300, 0) end\n"
        "function odd() error({}) end\n"
        "function save() return deep end\n"
        "function load(v) deep = v end\n";
    const mod::Package p = package_of({{"scripts/main.luau", source}});
    const luau::CompileResult c = luau::compile_mod(p);
    luau::HostConfig host;
    host.capabilities = {"host.log"};
    unsigned escaped = 0, quotas = 0, reached = 0;
    std::vector<std::uint8_t> state;
    {
      auto vm = luau::Vm::create(p.identity, deterministic_limits(), host);
      check(c.ok && vm && vm->load(c.compiled).ok, "the quota-edge script loads");
      state = vm->save_state().blob;
    }
    std::uint64_t loaded_size = 0;
    {
      auto vm = luau::Vm::create(p.identity, deterministic_limits(), host);
      (void)vm->load(c.compiled);
      loaded_size = vm->memory_in_use();
    }
    for (std::uint64_t quota = loaded_size > 24000 ? loaded_size - 24000 : 1; quota < loaded_size + 12000; quota += 8) {
      for (int entry = 0; entry < 5; ++entry) {
        luau::Limits l = deterministic_limits();
        l.memory_bytes = quota;
        ++quotas;
        try {
          auto vm = luau::Vm::create(p.identity, l, host);
          if (!vm || !vm->load(c.compiled).ok) continue;
          ++reached;
          if (entry == 0) (void)vm->call("fail", 1, 0);
          if (entry == 1) (void)vm->call("odd", 1, 0);
          if (entry == 2) { luau::Output out; luau::FrameInput in; in.number = 1; (void)vm->run_callback("frame_end", in, 0, out); }
          if (entry == 3) (void)vm->save_state();
          if (entry == 4) (void)vm->load_state(state);
          (void)vm->describe_global("deep");
          (void)vm->close();
        } catch (...) {
          ++escaped;
        }
      }
    }
    check(reached > 1000, "the sweep reaches the host entry points under quotas just above the loaded size (" + std::to_string(reached) + " of " + std::to_string(quotas) + ")");
    check(escaped == 0, "no exception ever leaves the host API at the edge of the quota (" + std::to_string(escaped) + " did)");
  }
  // Re-validation of 1557bba, P2: the phase provider looks up the script's callbacks after loading; a quota failure in that lookup (it interns the callback names) left a provider that reported
  // success, registered NO phase and was therefore never called and never reported. A provider that exists has not faulted and knows its callbacks. The window is a few bytes above the smallest
  // quota at which loading succeeds, so that quota is searched first (it depends on the build).
  {
    luau::HostConfig host;
    host.capabilities = {"host.log", "overlay.rgba"};
    unsigned made = 0, silent = 0, refused = 0;
    for (int count = 1; count <= 80; ++count) {
      const std::string source = "local k = table.create(" + std::to_string(count) + ") for i = 1, " + std::to_string(count) + " do k[i] = string.format('%07d', i) end G = k function render(f) end";
      const mod::Package p = package_of({{"scripts/main.luau", source}});
      const luau::CompileResult c = luau::compile_mod(p);
      if (!c.ok) continue;
      const auto limits = [](std::uint64_t quota) {
        luau::Limits l = deterministic_limits();
        l.memory_bytes = quota;
        return l;
      };
      std::uint64_t low = 1000, high = 4000000;
      while (low < high) {
        const std::uint64_t middle = (low + high) / 2;
        auto vm = luau::Vm::create(p.identity, limits(middle), host);
        if (vm && vm->load(c.compiled).ok) high = middle; else low = middle + 1;
      }
      for (std::uint64_t quota = low > 8 ? low - 8 : low; quota < low + 200; ++quota) {
        std::string error;
        auto provider = luau::PhaseProvider::create(p.identity, c.compiled, limits(quota), host, [](const char *) {}, error);
        if (!provider) {
          ++refused;
          if (error.empty()) ++silent;
          continue;
        }
        ++made;
        if (provider->fault() != luau::Fault::none || provider->phase_mask() == 0) ++silent;
      }
    }
    check(made > 0 && refused > 0, "the quota sweep crosses the point where the provider can be created (" + std::to_string(made) + " made, " + std::to_string(refused) + " refused)");
    check(silent == 0, "no provider is created in a faulted or empty state, and every refusal says why (" + std::to_string(silent) + " were)");
  }

  rule("4-budget");
  for (const char *spin : {"while true do end", "repeat until false", "for i = 1, math.huge do end", "local function f() end while true do f() end",
                           "local function a(n) for i = 1, n do for j = 1, n do for k = 1, n do end end end end a(1000)", "local t = setmetatable({}, {__index = function() return 0 end}) while true do local _ = t.x end",
                           "goto = 1 while goto == 1 do if false then break end end", "for i = 1, 1e9, 1 do continue end"})
    expect_fault(spin, luau::Fault::budget, spin);
  expect_fault("local m = setmetatable({}, {__tostring = function() while true do end end}) R = tostring(m)", luau::Fault::budget, "a metamethod is inside the budget");
  expect_fault("local t = {} for i = 1, 3000 do t[i] = i % 7 end table.sort(t, function(a, b) while true do end end)", luau::Fault::budget, "a sort comparator is inside the budget");
  {
    luau::Limits small = deterministic_limits();
    small.callback_units = 100;
    expect_fault("for i = 1, 1000 do end", luau::Fault::budget, "a lowered budget decides", small);
    // The frame budget spans callbacks of one frame.
    const mod::Package p = package_of({{"scripts/main.luau", "function work() for i = 1, 90000 do end end"}});
    const luau::CompileResult c = luau::compile_mod(p);
    auto vm = luau::Vm::create(p.identity, deterministic_limits());
    check(c.ok && vm->load(c.compiled).ok, "the frame-budget script loads");
    unsigned ran = 0;
    luau::CallResult last;
    for (int i = 0; i < 10; ++i) {
      last = vm->call("work", 7, static_cast<std::uint32_t>(i));
      if (!last.ok) break;
      ++ran;
    }
    check(ran >= 1 && ran < 10 && last.fault == luau::Fault::budget, "the per-frame budget stops repeated callbacks of one frame (" + std::to_string(ran) + " ran)");
  }

  // Fastcalls cost no budget unit (as on main): disabling them made every library call a safepoint and faulted honest loops.
  expect_value("local s = 0 for i = 1, 60000 do s = s + math.floor(i / 3) end R = s", "number:599990000" , "a math-heavy loop fits the callback budget");

  rule("4-depth");
  expect_fault("local function f(n) return 1 + f(n + 1) end f(1)", luau::Fault::stack, "deep recursion");
  expect_fault("local a, b function a(n) return 1 + b(n) end function b(n) return 1 + a(n) end a(1)", luau::Fault::stack, "mutual recursion");
  {
    const Run r = run("local t = setmetatable({}, {__index = function(t, k) return t[k] end}) R = t.x");
    check(!r.result.ok && r.vm->disabled(), std::string("recursion through __index ends: ") + luau::fault_name(r.result.fault));
  }

  rule("4-watchdog");
  {
    luau::Limits l = deterministic_limits();
    l.callback_units = 100000;
    l.frame_units = 100000000;
    l.callback_watchdog_ms = 1;
    l.frame_watchdog_ms = 1;
    // Work that is expensive between safepoints: the budget does not see inside a C function, so the host-time backstop has to.
    const Run r = run("local s = string.rep('a', 200000) for i = 1, 100000 do local _ = string.find(s, 'b', 1, true) end R = 'done'", l);
    check(!r.result.ok && r.result.fault == luau::Fault::watchdog && r.vm->nondeterministic(), std::string("watchdog marks the session: ") + luau::fault_name(r.result.fault));
    const Run pattern = run("R = string.find(string.rep('a', 3000000), 'a*a*a*a*a*a*a*b')", l);
    check(!pattern.result.ok && pattern.vm->disabled(), std::string("a backtracking pattern is stopped: ") + luau::fault_name(pattern.result.fault));
    const Run clean = run("while true do end");
    check(!clean.vm->nondeterministic(), "a budget fault is deterministic");
  }

  rule("4-request");
  {
    mod::Manifest m = manifest_for({{"scripts/main.luau", "R = 1"}});
    m.has_limits = true;
    m.luau_memory_bytes = mod::kLuauMemoryPolicyMax + 1;
    mod::Package over = mod::read_package(mod::pack_package(m, {{"scripts/main.luau", bytes_of("R = 1")}}));
    check(!over.ok && over.rejection.code == "E_LIMIT_EXCEEDS_POLICY", "memory above policy is refused: " + over.rejection.code);
    m.luau_memory_bytes = 0;
    m.luau_budget_units = mod::kLuauBudgetPolicyMax + 1;
    over = mod::read_package(mod::pack_package(m, {{"scripts/main.luau", bytes_of("R = 1")}}));
    check(!over.ok && over.rejection.code == "E_LIMIT_EXCEEDS_POLICY", "budget above policy is refused: " + over.rejection.code);
    m.luau_memory_bytes = 200000;
    m.luau_budget_units = 10;
    const luau::Limits lowered = luau::limits_for(m);
    check(lowered.memory_bytes == 200000 && lowered.callback_units == 10, "lower values are honoured");
    m.luau_memory_bytes = ~0ULL;
    m.luau_budget_units = ~0ULL;
    const luau::Limits clamped = luau::limits_for(m);
    check(clamped.memory_bytes == mod::kLuauMemoryPolicyMax && clamped.callback_units == mod::kLuauBudgetPolicyMax, "limits_for never raises a limit");
  }

  rule("4-log");
  {
    const Callback longline = callback("sega.log(string.rep('x', 100000))", "frame_end");
    check(longline.result.ok && longline.out.log.size() == 1 && longline.out.log[0].size() <= luau::kLogLineBytes, "a long line is cut to 256 bytes");
    const Callback control = callback("sega.log('a\\0\\27[31m\\n\\r\\200b')", "frame_end");
    check(control.result.ok && control.out.log.size() == 1 && std::all_of(control.out.log[0].begin(), control.out.log[0].end(), [](char ch) { return ch >= 0x20 && ch < 0x7F; }),
          "control and non-ASCII bytes never reach the log");
    expect_callback_fault("for i = 1, 17 do sega.log('l') end", "frame_end", luau::Fault::budget, "the 17th line is a fault");
  }

  rule("4-bulk-read");
  {
    // No Luau binding returns bulk memory: every read is a number of at most 4 bytes, and the only strings (`audio.event`) are names of at most 32 characters.
    unsigned strings = 0;
    for (const luau::ApiEntry &e : luau::api_entries())
      if (e.returns == "string" || e.returns == "string?") {
        ++strings;
        check(e.name == "sega.audio.event", std::string("only the audio event name returns a string, not ") + std::string(e.name));
      }
    check(strings == 1, "the API has exactly one string result");
  }

  rule("4-state");
  {
    const auto save = [](const std::string &body) {
      const mod::Package p = package_of({{"scripts/main.luau", "function save() " + body + " end"}});
      const luau::CompileResult c = luau::compile_mod(p);
      auto vm = luau::Vm::create(p.identity, deterministic_limits());
      if (!c.ok || !vm->load(c.compiled).ok) return luau::StateResult{};
      return vm->save_state();
    };
    for (const char *bad : {"return { f = function() end }", "return function() end", "return buffer.create(4)", "local t = {} t.t = t return t", "return 0/0", "return math.huge", "return { [true] = 1 }",
                            "return { [{}] = 1 }", "return string.rep('x', 70000)", "local t = {} for i = 1, 20000 do t[i] = i end return t",
                            "local t = 1 for i = 1, 9 do t = { t } end return t", "local t = {} t[1] = t return { a = { b = t } }", "return setmetatable({ x = function() end }, {})",
                            "local s = {} local x = { s, s, s } for i = 1, 5 do x = { x, x, x, x, x, x, x, x } end return x"}) {
      const luau::StateResult r = save(bad);
      check(!r.ok && r.fault != luau::Fault::none && r.blob.empty(), std::string("unserializable: ") + bad + " -> " + r.message);
    }
    const luau::StateResult hidden = save("return setmetatable({ a = 1 }, { __index = function() while true do end end, __iter = function() while true do end end })");
    check(hidden.ok && hidden.blob.size() <= luau::kStateBytesMax, "serialization ignores metamethods (no script code runs inside it): " + hidden.message);
    // A save-state file is untrusted input: a number key outside the int range is a legal key and must load.
    const luau::StateResult huge_key = save("return { [1e159] = 1, [-1e300] = 2, [2^31] = 3, [0.5] = 4 }");
    check(huge_key.ok, "extreme number keys serialize: " + huge_key.message);
  }
}

// ---------------------------------------------------------------- section 3 state: only save()/load() survives a rebuild
void state_rules() {
  rule("3-state");
  const std::string source =
      "local hidden = 0\nvisible = 0\nlocal kept = 0\nfunction step() hidden += 1 visible += 1 kept += 1 R = `{hidden} {visible} {kept}` end\n"
      "function save() return kept end\nfunction load(v) kept = v end\n";
  const mod::Package p = package_of({{"scripts/main.luau", source}});
  const luau::CompileResult c = luau::compile_mod(p);
  auto first = luau::Vm::create(p.identity, deterministic_limits());
  check(c.ok && first->load(c.compiled).ok && first->call("step", 1, 0).ok && first->call("step", 2, 0).ok, "the first VM runs");
  const luau::StateResult saved = first->save_state();
  auto rebuilt = luau::Vm::create(p.identity, deterministic_limits());
  check(saved.ok && rebuilt->load(c.compiled).ok && rebuilt->load_state(saved.blob).ok && rebuilt->call("step", 3, 0).ok, "the rebuilt VM restores");
  check(rebuilt->describe_global("R") == "string:1 1 3", "only the saved value survives a rebuild: " + rebuilt->describe_global("R"));
}

// ---------------------------------------------------------------- section 5: host bindings
void binding_rules() {
  rule("5-capability");
  for (const char *call : {"sega.mem.read('m68k.work_ram', 0, 1)", "sega.mem.write('m68k.work_ram', 0, 1, 1)", "sega.input.get(1)", "sega.input.set(1, 1)", "sega.overlay.rect(0,0,1,1,0)",
                           "sega.frame.value('score')", "sega.audio.play_sfx('x')", "sega.audio.event('x')", "sega.sprite.add('authored','above_all',0,0,1,1,0,0,0)", "sega.scene('a')",
                           "local m = sega.mem local r = m.read", "local ok = pcall(function() return sega.mem.write end) sega.log('after')"})
    expect_callback_fault(call, "frame_end", luau::Fault::capability, std::string("ungranted: ") + call, {});
  expect_callback_fault("sega.mem.write('m68k.work_ram', 0, 1, 1)", "frame_end", luau::Fault::capability, "a read grant is not a write grant", {"memory.read.m68k.work_ram"});
  {
    const Callback escalate = callback("local mt = getmetatable(sega) sega.log(tostring(mt))", "frame_end", {"host.log"});
    check(escalate.result.ok && escalate.out.log.size() == 1 && escalate.out.log[0] == "locked", "the host metatable is protected");
  }
  for (const char *tamper : {"rawset(sega, 'mem', {})", "sega.mem = {}", "sega.log = nil", "rawset(sega.mem, 'write', function() end)", "setmetatable(sega, nil)", "setmetatable(sega.mem, {})",
                             "table.clear(sega)", "sega.extra = 1"})
    expect_callback_fault(tamper, "frame_end", luau::Fault::error, std::string("read-only host table: ") + tamper);

  rule("5-validation");
  for (const char *call : {"sega.mem.read('m68k.work_ram', 0/0, 1)", "sega.mem.read('m68k.work_ram', -1, 1)", "sega.mem.read('m68k.work_ram', 1.5, 1)", "sega.mem.read('m68k.work_ram', math.huge, 1)",
                           "sega.mem.read('m68k.work_ram', 2^32, 1)", "sega.mem.read('m68k.work_ram', 0, -1)", "sega.mem.read('m68k.work_ram', '0', 1)", "sega.mem.read(1, 0, 1)",
                           "sega.mem.read({}, 0, 1)", "sega.mem.read('m68k.work_ram', 0)", "sega.mem.read('m68k.work_ram', 0, 1, 2)", "sega.mem.write('m68k.work_ram', 0, 1, -1)",
                           "sega.mem.write('m68k.work_ram', 0, 1, 2^32)", "sega.mem.write('m68k.work_ram', 0, 1, 0/0)", "sega.input.get(-1)", "sega.input.get(1e9)", "sega.log(1)", "sega.log({})",
                           "sega.log()", "sega.log(setmetatable({}, {__tostring = function() return 'x' end}))"})
    expect_callback_fault(call, "frame_end", luau::Fault::range, std::string("argument: ") + call);
  for (const char *call : {"sega.overlay.rect(0/0, 0, 1, 1, 0)", "sega.overlay.rect(0, 0, -1, 1, 0)", "sega.overlay.rect(0, 0, 1, 1, -1)", "sega.overlay.rect(0, 0, 1, 1, 2^32)",
                           "sega.overlay.text(0, 0, 5, 0)", "sega.overlay.layer(5, 'top_left', 'picture', 0, 0, 1, 1, 0)", "sega.scene(string.rep('a', 100))", "sega.scene('A b')"}) {
    const Callback c = callback(call, "render");
    check(!c.result.ok && c.result.fault == luau::Fault::range && c.out.overlay.empty(), std::string("argument: ") + call + " -> " + luau::fault_name(c.result.fault) + " " + c.result.message);
  }
  expect_callback_fault("for i = 1, 1000 do sega.mem.read('m68k.work_ram', 0, 1) end sega.log(sega.nothing.at.all)", "frame_end", luau::Fault::error, "an unknown path is a plain script error");

  rule("5-render");
  // What the VM itself enforces. Every mutating service (memory write, input set, audio command) is the scheduler's decision, for scripts and native providers alike, so the host answers "phase":
  // luau_phase_scheduler_test runs that matrix against the real scheduler. A fake host here could only test the fake.
  expect_callback_fault("sega.mem.read('m68k.work_ram', 0, 1)", "render", luau::Fault::phase, "sega.mem.read in render");
  for (const char *call : {"sega.overlay.rect(0,0,1,1,0)", "sega.overlay.text(0,0,'a',0)", "sega.scene('a')", "sega.sprite.add('authored','above_all',0,0,1,1,0,0,0)", "sega.frame.value('score')"})
    expect_callback_fault(call, "frame_end", luau::Fault::phase, std::string("outside render: ") + call);
  {
    // A function captured in a local carries no extra authority.
    const Callback captured = callback("local r = sega.mem.read r('m68k.work_ram', 0, 1)", "render");
    check(!captured.result.ok && captured.result.fault == luau::Fault::phase && captured.fake.reads == 0, "an aliased binding keeps its phase rule");
  }
  expect_fault("sega.log('x')", luau::Fault::error, "a VM without a host has no sega table at all");

  rule("5-copy");
  {
    const Callback reads = callback("sega.log(typeof(sega.mem.read('m68k.work_ram', 0, 4)) .. typeof(sega.audio.event('m')))", "frame_end");
    check(reads.result.ok && reads.out.log.size() == 1 && reads.out.log[0] == "numberstring", "results are plain values: " + reads.result.message);
    const Callback value = callback("sega.log(typeof(sega.frame.value('score')))", "render");
    check(value.result.ok && value.out.log.size() == 1 && value.out.log[0] == "number", "a frame value is a number: " + value.result.message);
    for (const luau::ApiEntry &e : luau::api_entries()) {
      const std::string returns(e.returns);
      check(returns.empty() || returns == "number" || returns == "number?" || returns == "string?" || returns == "string" || returns == "boolean",
            std::string("no binding returns a table, function or userdata: ") + std::string(e.name) + " -> " + returns);
    }
  }

  rule("5-ambient");
  {
    // The whole reachable host surface is the API list: walk the installed `sega` table (all capabilities) and find nothing else.
    const Callback walk = callback(
        "local found = {} for ns, v in pairs(sega) do if type(v) == 'table' then for k in pairs(v) do found[#found + 1] = ns .. '.' .. k end else found[#found + 1] = ns end end "
        "table.sort(found) for i = 1, #found, 6 do sega.log(table.concat(found, ' ', i, math.min(i + 5, #found))) end",
        "frame_end");
    check(walk.result.ok && !walk.out.log.empty(), "the host table is walkable: " + walk.result.message);
    for (const std::string &line : walk.out.log) {
      for (std::size_t at = 0; at < line.size();) {
        std::size_t end = line.find(' ', at);
        if (end == std::string::npos) end = line.size();
        const std::string name = "sega." + line.substr(at, end - at);
        at = end + 1;
        check(luau::find_api(name) != nullptr || name == "sega.overlay.width" || name == "sega.overlay.height", "every installed binding is in the published API list: " + name);
      }
    }
    for (const char *name : {"os", "io", "debug", "require", "load"}) expect_value(std::string("R = type(") + name + ")", "string:nil", std::string("no ambient ") + name);
  }
}

// ---------------------------------------------------------------- sections 6 and 7
void trust_rules(const std::string &root) {
  rule("6-classes");
  {
    mod::Manifest data;
    mod::Payload edit;
    edit.kind = "rom-edit-set";
    data.payloads = {edit};
    mod::Manifest script = manifest_for({{"scripts/main.luau", ""}});
    mod::Manifest mixed = script;
    mod::Payload native;
    native.kind = "native-c11";
    mixed.payloads.push_back(native);
    check(mod::trust_class(data) == "data" && mod::trust_class(script) == "luau" && mod::trust_class(mixed) == "native", "a package with any native source is native");
  }
  rule("7-claims");
  for (const char *doc : {"docs/product/luau-scripting.md", "docs/architecture/luau-trust-policy.md"}) {
    std::ifstream in(root + "/" + doc, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::transform(text.begin(), text.end(), text.begin(), [](char ch) { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; });
    check(!text.empty() && text.find("restricted") != std::string::npos, std::string(doc) + " calls the scripts restricted");
    for (const char *claim : {"luau is safe", "scripts are safe", "luau-only mods are safe", "is fully sandboxed", "securely sandboxed", "is virus-free", "guaranteed safe"})
      check(text.find(claim) == std::string::npos, std::string(doc) + " does not claim: " + claim);
  }
}

}  // namespace

int main(int argc, char **argv) {
  if (argc != 2) { std::fprintf(stderr, "usage: luau_adversarial_test <repo-root>\n"); return 2; }
  g_root = argv[1];
  compiler_rules();
  surface_rules();
  limit_rules();
  state_rules();
  binding_rules();
  trust_rules(argv[1]);
  unsigned failed = 0, uncovered = 0;
  std::printf("rule           result      cases  statement\n");
  for (const Rule &r : kRules) {
    const auto it = g_results.find(r.id);
    const unsigned passed = it == g_results.end() ? 0 : it->second.first, bad = it == g_results.end() ? 0 : it->second.second;
    std::string status = bad != 0 ? "FAIL" : passed != 0 ? "PASS" : r.delegated != nullptr ? "DELEGATED" : "UNCOVERED";
    if (status == "UNCOVERED") ++uncovered;
    failed += bad;
    std::printf("%-14s %-10s %6u  %s%s%s\n", r.id, status.c_str(), passed + bad, r.statement, r.delegated != nullptr ? "  -> " : "", r.delegated != nullptr ? r.delegated : "");
  }
  if (failed != 0 || uncovered != 0) {
    std::fprintf(stderr, "luau_adversarial_test: %u failed checks, %u uncovered rules\n", failed, uncovered);
    return 1;
  }
  std::printf("luau_adversarial_test: ok\n");
  return 0;
}
